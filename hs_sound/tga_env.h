/* Occlusion: how much material sits between the listener and a source.
 *
 * THE MODEL comes from STW (includes/map.nvgt occlusion_factors, values in
 * includes/tile.nvgt), with one deliberate change.
 *
 *   base 20000 Hz, reduction ceiling 19850 so the cutoff floors at 150 Hz,
 *   volume reduction ceiling 60 dB, nothing below 2 units of distance, and at
 *   zero reduction the caller is told to switch the filter OFF rather than
 *   park it near Nyquist - which the old engine had to learn: a biquad's
 *   coefficients degrade there and the filter rings at its own resonance.
 *
 * THE CHANGE IS HOW THICKNESS ACCUMULATES. STW and City of Division walk a
 * cell grid and charge each occluding CELL, which makes a 45 degree crossing
 * cost twice a head-on one - where the path through the material is only 1.41
 * times as long. Here the ray's LENGTH inside each box is charged, so
 * thickness is exact: 1.0 head-on, 1.41 at 45 degrees, and less than either
 * when the path only clips a corner. Material values are therefore PER UNIT OF
 * LENGTH, not per wall.
 *
 * Length also settles the double-count the game documented
 * (extra_functions.nvgt:205). A hole shares a border with the wall it sits in,
 * and a ray CROSSING that border used to hit both boxes and pay each in full,
 * which collapsed the cutoff to a third level nobody asked for. Paying for
 * distance actually spent inside each box sums to the real thickness instead.
 *
 * THE REMAINING CASE is a ray running ALONG a shared face, which axis-aligned
 * maps produce constantly - a path at exactly y=5 where one box ends and the
 * next begins is inside both for its whole crossing. So the charge is over the
 * UNION of the intervals, taking the strongest material where boxes overlap.
 * Every unit of path is charged exactly once, structurally rather than by
 * special case.
 *
 * THE ENGINE DEFINES NO MATERIALS. Names and values come from the script,
 * because the game already keeps them there and a material list baked in here
 * would be a second source of truth.
 */

#pragma once
#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

/* Per unit of path length, all of them. */
struct tga_env_material {
	/* OCTAVES taken off the cutoff per unit of path, not Hz.

	Measured with Hz: one tile of stone read 2.40 octaves and two tiles read
	7.06 - the floor - with the third and fourth adding nothing, while a fence
	stepped evenly at 0.63 / 0.89 / 1.20 / 1.60 because its value was small
	against the range. Subtracting from a fixed budget makes "one tile matters"
	and "tiles keep counting" compete, and no scale satisfies both.

	Multiplying removes the competition: every unit of path costs the same
	number of octaves, so the ladder is even at any strength. It is also the
	physics, since attenuation through material falls exponentially with path
	length rather than linearly. */
	float freq_per_unit = 0.0f;
	float vol_per_unit = 0.0f;    /* dB taken off the level */
	/* The level is left alone until the cutoff has already dropped this far.
	STW uses it so that water muffles long before it also quietens. */
	float vol_start = 0.0f;
	/* Octaves per unit of the path REMAINING after the first occluder, which
	is what makes occlusion depend on how deep behind the barrier the listener
	is rather than only on the barrier. The game's complaint that "the lowpass
	seemed to be applied independently of distance" was partly this missing. */
	float rolloff_freq = 0.0f;
	float rolloff_vol = 0.0f;
};

struct tga_env_wall {
	float minx = 0, maxx = 0, miny = 0, maxy = 0, minz = 0, maxz = 0;
	int id = -1;
	tga_env_material mat;
};

/* ALT SISTEM BIR KEZ ACILDI MI -- "geometri var mi" DEGIL.
 *
 * king'in sozlesmesi bu ve referans testi 16 onu acikca olcuyor: ilk duvarla
 * aciliyor ve reset() onu KAPATMIYOR ("reset() clears the geometry but leaves
 * the subsystem running"). Once bizde sound_environment_active "duvar sayisi
 * > 0" demekti; o soru kayboluyor degil, ZATEN daha dogru bir yerde var:
 * sound_environment_walls_total(). Yani mandali almak bilgi kaybettirmiyor,
 * sadece king'e karsi yazilmis bir script'in bekledigi anlami veriyor.
 *
 * Oyun bu simgeyi hic kullanmiyor (arandi), yani anlam degisikliginin oyun
 * tarafinda bir karsiligi yok. */
static bool g_tga_env_acildi = false;

static std::mutex g_tga_env_mutex;
static std::vector<tga_env_wall> g_tga_env_walls;
/* Bumped on every geometry/material/model change. Occlusion is
 * computed in set_position, so a wall that appears (or a door
 * that closes) while listener and source stand still would
 * otherwise never reach a playing sound: the pool caches the
 * last position it sent and does not re-send an unchanged one.
 * tga_occlusion_refresh (tga_uyum.h) watches this counter in
 * the per-frame update and re-queries only when it moves.
 * Measured 2026-12-21: wall present, query said 11.4 dB drop,
 * capture identical to the no-wall reference. */
static std::atomic<unsigned int> g_tga_env_version{0};
static void tga_env_bump() {
	g_tga_env_version.fetch_add(1, std::memory_order_relaxed);
}
static std::unordered_map<std::string, tga_env_material> g_tga_env_materials;

/* STW's numbers. The script can move them; these are what a game that says
nothing gets, and they are chosen to match a shipped game rather than to be
round. */
static float g_tga_env_base = 20000.0f;
static float g_tga_env_floor = 150.0f;
/* The most a cutoff can fall, in octaves: log2(base / floor). Derived rather
 * than stored as a separate number, because a Hz ceiling had to be kept in
 * sync with the pair by hand and silently stopped reaching the floor whenever
 * the base moved. */
static float g_tga_env_oct_ceiling = 7.0589f;
static float g_tga_env_vol_ceiling = 60.0f;
/* Below this there is no occlusion at all: at a unit or two the listener is
effectively on top of the source and a wall between them is a geometry
accident, not something to hear. STW gates the same way. */
static float g_tga_env_min_distance = 2.0f;
/* Zero means no upper gate. A game should set this to its audible range -
computing occlusion for a source that is already silent is work for nothing. */
static float g_tga_env_max_distance = 0.0f;

/* Whether set_position works occlusion out for itself.
 *
 * ON is right for a game that only hands the engine walls. But tg now computes
 * it from the MAP's spatial index, where the geometry already lives and a walk
 * costs 70 ns a cell against this list's 14 us at 1371 boxes - and it writes
 * the answer to sound.occlusion_cutoff directly. Leaving the auto query on
 * would then do that work twice and throw one answer away.
 *
 * The wall list stays registered regardless, because env_wall_blame reads it
 * and that diagnostic is what found both the world shell and the sea's edge. */
static bool g_tga_auto_occ = true;
static void tga_set_auto_occlusion(bool a) { g_tga_auto_occ = a; tga_env_bump(); }
static bool tga_get_auto_occlusion() { return g_tga_auto_occ; }

struct tga_occ_result {
	/* Hz off the base, converted from the octaves the model accumulates, so
	callers and tests keep speaking in frequencies. 0 still means NO FILTER AT
	ALL rather than a cutoff that happens to equal the base. */
	float freq_drop = 0.0f;
	float oktav = 0.0f;       /* what the model actually accumulated */
	float vol_drop = 0.0f;    /* dB off the level */
	int wall_count = 0;
};

/* Slab test, returning the segment's entry and exit along the ray.
 *
 * The interval is what the model needs, not a yes/no: a ray clipping a corner
 * gets a short interval and so pays little, which is the whole point of
 * charging length. */
static bool tga_env_ray_box(float ox, float oy, float oz,
	float dx, float dy, float dz, const tga_env_wall& w, float maxt,
	float& t0, float& t1) {
	float tn = 0.0f, tf = maxt;
	const float o[3] = { ox, oy, oz };
	const float d[3] = { dx, dy, dz };
	const float mn[3] = { w.minx, w.miny, w.minz };
	const float mx[3] = { w.maxx, w.maxy, w.maxz };
	for (int i = 0; i < 3; i++) {
		if (fabsf(d[i]) < 1e-9f) {
			/* Parallel to this slab, and the bound is HALF-OPEN: min counts as
			inside, max does not.
			
			MEASURED IN THE GAME. The sea in the_deep_sea is a box spanning
			z -100..0, and the player and a bear both stood at z=0 - on its top
			face, with the sound travelling through the AIR above the surface.
			With closed bounds 0 <= 0 put the whole ray "inside the water": 11
			units of it, 15.5 octaves, clamped to 150 Hz, and a bear 25 units
			away was inaudible. A surface is not a volume.
			
			Half-open bounds also make adjacent boxes tile with neither gap nor
			overlap, which is what the game works around by hand with a 0.99
			shave on x and y (map.nvgt:200 explains why) - and its z still gets
			a flat +1, which is why z is the axis this surfaced on. */
			if (o[i] < mn[i] || o[i] >= mx[i]) return false;
			continue;
		}
		const float inv = 1.0f / d[i];
		float a = (mn[i] - o[i]) * inv;
		float b = (mx[i] - o[i]) * inv;
		if (a > b) std::swap(a, b);
		if (a > tn) tn = a;
		if (b < tf) tf = b;
		if (tn > tf) return false;
	}
	if (tf <= 0.0f) return false;
	t0 = tn;
	t1 = tf;
	return true;
}

/* One occlusion query along the straight segment from listener to source.
 *
 * The union is built by sorting every interval boundary and charging each
 * elementary span once, at the strongest material covering it. That is O(n^2)
 * in the number of INTERSECTING walls, which is a handful even on a dense map -
 * and it is obviously correct, which matters more here than a sweep that is
 * harder to read. */
static tga_occ_result tga_env_query(float lx, float ly, float lz,
	float sx, float sy, float sz) {
	tga_occ_result r;
	float dx = sx - lx, dy = sy - ly, dz = sz - lz;
	const float len = sqrtf(dx * dx + dy * dy + dz * dz);
	if (!(len > 0.0f)) return r;
	if (len < g_tga_env_min_distance) return r;
	if (g_tga_env_max_distance > 0.0f && len > g_tga_env_max_distance) return r;

	const float inv = 1.0f / len;
	dx *= inv; dy *= inv; dz *= inv;

	struct aralik { float t0, t1; const tga_env_material* mat; };
	std::vector<aralik> araliklar;
	std::vector<float> sinirlar;

	{
		std::lock_guard<std::mutex> lock(g_tga_env_mutex);
		araliklar.reserve(g_tga_env_walls.size());
		for (const auto& w : g_tga_env_walls) {
			/* A BOX CONTAINING EITHER ENDPOINT WAS NEVER CROSSED.
			
			The game's maps open with a world shell (mainmap.dat line 1):
			    wall:-100000:100000:-100000:100000:-100000:100000:walls
			Clipped to the segment, such a box is entered at t=0 and left at
			t=len, so the WHOLE distance counts as path through material -
			measured at 7.06 octaves, the floor, for a source 30 units away in
			completely open air, and growing with distance so that simply
			moving changed the muffling. The user heard it as the sound going
			strange on camera movement.
			
			king guarded this and this engine did not. The game's own comment
			says such shells "never sit between a listener and a source in
			practice" - true BECAUSE king skipped them, so it recorded the
			conclusion rather than the mechanism.
			
			A convex box containing both ends contains the entire segment, so
			there is no crossing to charge for: this is not an approximation. */
			/* Half-open, for the same reason as the slab test: standing ON a
			box's top face is not being inside it. */
			const bool l_ic = (lx >= w.minx && lx < w.maxx &&
			                   ly >= w.miny && ly < w.maxy &&
			                   lz >= w.minz && lz < w.maxz);
			const bool s_ic = (sx >= w.minx && sx < w.maxx &&
			                   sy >= w.miny && sy < w.maxy &&
			                   sz >= w.minz && sz < w.maxz);
			if (l_ic || s_ic) continue;
			float t0, t1;
			if (!tga_env_ray_box(lx, ly, lz, dx, dy, dz, w, len, t0, t1)) continue;
			if (t0 < 0.0f) t0 = 0.0f;
			if (t1 > len) t1 = len;
			if (t1 <= t0) continue;
			araliklar.push_back({ t0, t1, &w.mat });
			sinirlar.push_back(t0);
			sinirlar.push_back(t1);
			r.wall_count++;
		}
		if (araliklar.empty()) return r;

		std::sort(sinirlar.begin(), sinirlar.end());
		float ilk_giris = araliklar[0].t0;
		float en_guclu_rolloff_f = 0.0f, en_guclu_rolloff_v = 0.0f;
		float en_guclu_vol_start = 0.0f;
		for (const auto& a : araliklar) {
			if (a.t0 < ilk_giris) ilk_giris = a.t0;
			if (a.mat->rolloff_freq > en_guclu_rolloff_f) en_guclu_rolloff_f = a.mat->rolloff_freq;
			if (a.mat->rolloff_vol > en_guclu_rolloff_v) en_guclu_rolloff_v = a.mat->rolloff_vol;
			if (a.mat->vol_start > en_guclu_vol_start) en_guclu_vol_start = a.mat->vol_start;
		}

		for (size_t i = 0; i + 1 < sinirlar.size(); i++) {
			const float a = sinirlar[i], b = sinirlar[i + 1];
			const float boy = b - a;
			if (boy <= 1e-6f) continue;
			/* The midpoint decides which boxes cover this elementary span, so
			a span is charged once however many boxes share it. */
			const float orta = 0.5f * (a + b);
			float en_f = 0.0f, en_v = 0.0f;
			for (const auto& ar : araliklar) {
				if (orta < ar.t0 || orta > ar.t1) continue;
				if (ar.mat->freq_per_unit > en_f) en_f = ar.mat->freq_per_unit;
				if (ar.mat->vol_per_unit > en_v) en_v = ar.mat->vol_per_unit;
			}
			r.oktav += en_f * boy;
			r.vol_drop += en_v * boy;
		}

		/* The rolloff is charged over the path left after the first occluder,
		so standing just behind a wall and standing far behind it differ. */
		const float kalan = len - ilk_giris;
		if (kalan > 0.0f && r.oktav > 0.0f) {
			r.oktav += en_guclu_rolloff_f * kalan;
			r.vol_drop += en_guclu_rolloff_v * kalan;
		}
		/* The level is left alone until the cutoff has dropped past the
		material's threshold, which is in octaves like everything else. */
		if (r.oktav < en_guclu_vol_start) r.vol_drop = 0.0f;
	}

	if (r.oktav > g_tga_env_oct_ceiling) r.oktav = g_tga_env_oct_ceiling;
	if (r.oktav < 0.0f) r.oktav = 0.0f;
	if (r.vol_drop > g_tga_env_vol_ceiling) r.vol_drop = g_tga_env_vol_ceiling;
	if (r.vol_drop < 0.0f) r.vol_drop = 0.0f;
	/* Octaves to Hz once, here, so nothing downstream has to know the model.
	Zero octaves stays zero Hz: the caller reads that as "no filter" and
	bypasses it, which is not the same as a cutoff that equals the base. */
	if (r.oktav > 0.0f) {
		const float kesim = g_tga_env_base * powf(2.0f, -r.oktav);
		r.freq_drop = g_tga_env_base - kesim;
	}
	return r;
}

/* ---- script face ---- */

static void tga_env_reset() {
	{
		std::lock_guard<std::mutex> lock(g_tga_env_mutex);
		g_tga_env_walls.clear();
	}
	tga_env_bump();
}

static bool tga_env_add_material(const std::string& ad, float freq_per_unit,
	float vol_per_unit, float vol_start, float rolloff_freq, float rolloff_vol) {
	if (ad.empty()) return false;
	g_tga_env_acildi = true;
	tga_env_material m;
	m.freq_per_unit = freq_per_unit;
	m.vol_per_unit = vol_per_unit;
	m.vol_start = vol_start;
	m.rolloff_freq = rolloff_freq;
	m.rolloff_vol = rolloff_vol;
	{
		std::lock_guard<std::mutex> lock(g_tga_env_mutex);
		g_tga_env_materials[ad] = m;
	}
	tga_env_bump();
	return true;
}

/* KING'IN MATERYAL BICIMI (Steam Audio duzeni): sogurma[3], dagilim,
 * gecirgenlik[3], arti istege bagli guc. Oyunun kendi sarmalayicisi bizim
 * per-unit bicimini kullaniyor; bu bicim king'e karsi yazilmis script'ler ve
 * referans testi 16 icin var.
 *
 * ESLEME GECIRGENLIKTEN, VE king'in KENDI FORMULUNDEN:
 *     lowpass = 200 + ortalama(gecirgenlik) * 21800   (Hz)
 * Bu formul king_environment.h'de yazili ve referans testinin kendi olcumu
 * onu DOGRULUYOR: testin thick_stone'u icin ortalama gecirgenlik 0.0133,
 * formul 490 Hz veriyor, ve testin yorumu "behind the wall the cutoff settles
 * at 491 Hz" diyor. Yani sayiyi uydurmuyoruz, eslemeyi olculebilir bir yere
 * oturtuyoruz.
 *
 * Bizim modelimiz Hz DEGIL BIRIM YOL BASINA OKTAV (bu dosyanin basligindaki
 * olculmus gerekce), o yuzden king'in mutlak Hz'i oktava cevriliyor:
 *     freq_per_unit = log2(base / lowpass)
 * Sonuc: king'de bir duvar kalinligindan BAGIMSIZ olarak 490 Hz verirken
 * bizde 1 birim 490 Hz, 2 birim tavana (150 Hz) kadar iniyor. Bu fark
 * kasitli ve gerekcesi basligin "THE CHANGE IS HOW THICKNESS ACCUMULATES"
 * bolumunde.
 *
 * SOGURMA, DAGILIM VE GUC KABUL EDILIP KULLANILMIYOR, VE BU SESSIZ DEGIL:
 *   - sogurma/dagilim yalnizca YANSIMA icin anlamli ve bu motorda geometriden
 *     beslenen bir yansima yolu YOK. Onlari seviye dusumune cevirmek de
 *     yanlis olurdu: okluzyon bir SUZGEC, seviye degisikligi degil (referans
 *     testinin kendi cercevesi de boyle soyluyor). king de okluzyonda
 *     sogurmayi kullanmiyor.
 *   - guc, king'in DOGRUSAL model'i icin: sabit bir butceden cikarma. Bu
 *     dosyanin basligi tam o modeli OLCUMLE eliyor ("bir karo onemli" ile
 *     "karolar saymaya devam ediyor" birbiriyle yarisiyor ve hicbir olcek
 *     ikisini birden saglamiyor).
 * Yani ayni sogurmayla ama farkli gecirgenlikle iki materyal AYRI, ayni
 * gecirgenlikle ama farkli sogurmayla iki materyal AYNI davranir. t_ortam
 * ikisini de olcuyor. */
static bool tga_env_add_material_sa(const std::string& ad,
	float abs_low, float abs_mid, float abs_high, float dagilim,
	float trans_low, float trans_mid, float trans_high, float guc) {
	(void)abs_low; (void)abs_mid; (void)abs_high; (void)dagilim; (void)guc;
	if (ad.empty()) return false;
	g_tga_env_acildi = true;
	float trans = (trans_low + trans_mid + trans_high) / 3.0f;
	if (trans < 0.0f) trans = 0.0f;
	if (trans > 1.0f) trans = 1.0f;
	const float lowpass = 200.0f + trans * 21800.0f;
	tga_env_material m;
	/* Gecirgenlik tam ise lowpass base'in ustune cikar ve okluzyon YOK
	demektir -- negatif oktav uretmek yerine sifir. */
	if (lowpass < g_tga_env_base) m.freq_per_unit = log2f(g_tga_env_base / lowpass);
	/* Seviyeye dokunulmuyor: bkz. yukaridaki not. */
	{
		std::lock_guard<std::mutex> lock(g_tga_env_mutex);
		g_tga_env_materials[ad] = m;
	}
	tga_env_bump();
	return true;
}

static bool tga_env_add_wall(float minx, float maxx, float miny, float maxy,
	float minz, float maxz, const std::string& tip, int id) {
	g_tga_env_acildi = true;
	tga_env_wall w;
	w.minx = std::min(minx, maxx); w.maxx = std::max(minx, maxx);
	w.miny = std::min(miny, maxy); w.maxy = std::max(miny, maxy);
	w.minz = std::min(minz, maxz); w.maxz = std::max(minz, maxz);
	w.id = id;
	std::lock_guard<std::mutex> lock(g_tga_env_mutex);
	auto it = g_tga_env_materials.find(tip);
	/* An unknown material is not silently treated as air: it would make a wall
	that the map clearly placed do nothing, and that reads as an engine bug
	rather than as the missing definition it is. */
	if (it == g_tga_env_materials.end()) return false;
	w.mat = it->second;
	/* An id'd wall REPLACES its previous copy. The game's own wrapper learned
	this the hard way: writing the same door three times multiplied its
	transmission three times and dragged the cutoff from 800 Hz to 201 Hz. */
	if (id >= 0) {
		for (auto& e : g_tga_env_walls) {
			if (e.id == id) { e = w; tga_env_bump(); return true; }
		}
	}
	g_tga_env_walls.push_back(w);
	tga_env_bump();
	return true;
}

static bool tga_env_remove_wall(int id) {
	if (id < 0) return false;
	std::lock_guard<std::mutex> lock(g_tga_env_mutex);
	for (size_t i = 0; i < g_tga_env_walls.size(); i++) {
		if (g_tga_env_walls[i].id == id) {
			g_tga_env_walls.erase(g_tga_env_walls.begin() + i);
			tga_env_bump();
			return true;
		}
	}
	return false;
}

static void tga_env_strength_model(float base, float floor_hz) {
	if (base > 0.0f) g_tga_env_base = base;
	if (floor_hz > 0.0f && floor_hz < g_tga_env_base) g_tga_env_floor = floor_hz;
	/* The ceiling follows the pair, in octaves: the most a cutoff can fall is
	log2(base / floor). Derived, so moving the base cannot leave a ceiling
	behind that no longer reaches the floor. */
	g_tga_env_oct_ceiling = log2f(g_tga_env_base / g_tga_env_floor);
	tga_env_bump();
}

static void tga_env_set_distance_gate(float en_az, float en_cok) {
	if (en_az >= 0.0f) g_tga_env_min_distance = en_az;
	if (en_cok >= 0.0f) g_tga_env_max_distance = en_cok;
	tga_env_bump();
}

static double tga_env_occlusion_freq(double lx, double ly, double lz,
	double sx, double sy, double sz) {
	return (double)tga_env_query((float)lx, (float)ly, (float)lz,
		(float)sx, (float)sy, (float)sz).freq_drop;
}

static double tga_env_occlusion_db(double lx, double ly, double lz,
	double sx, double sy, double sz) {
	return (double)tga_env_query((float)lx, (float)ly, (float)lz,
		(float)sx, (float)sy, (float)sz).vol_drop;
}

static double tga_env_occlusion_oct(double lx, double ly, double lz,
	double sx, double sy, double sz) {
	return (double)tga_env_query((float)lx, (float)ly, (float)lz,
		(float)sx, (float)sy, (float)sz).oktav;
}

static int tga_env_wall_count(double lx, double ly, double lz,
	double sx, double sy, double sz) {
	return tga_env_query((float)lx, (float)ly, (float)lz,
		(float)sx, (float)sy, (float)sz).wall_count;
}

static int tga_env_walls_total() {
	std::lock_guard<std::mutex> lock(g_tga_env_mutex);
	return (int)g_tga_env_walls.size();
}
