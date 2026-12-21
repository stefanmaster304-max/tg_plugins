#pragma once

/* COMPATIBILITY LAYER: the rest of the API the game compiles against.
 *
 * Found by compiling the game, not by reading it. That is the whole value of
 * the stub-first plan the user set: one compile produced thirty distinct
 * missing symbols in four clean groups, where reading 208 files would have
 * missed some and invented others.
 *
 * REAL, because the behaviour maps cleanly onto what the engine already does:
 *   set_position with nine arguments  -- king takes the listener AND the
 *     source in one call; tga has them separate, so this sets both. The game
 *     calls it on every moving source, every frame, so a stub here would mean
 *     nothing moves.
 *   master volume -- the master bus exists; this is its gain.
 *   loaded_filename -- the sound already keeps its path.
 *
 * STUBS, because they need a design of their own:
 *   sound_environment_*  walls, materials and occlusion. The game's rooms,
 *     doors and submaps all feed this, so until it is written the world will
 *     sound open everywhere - audible as a missing feature, not as a fault.
 *
 * DIAGNOSTIC COUNTERS, which are a different thing again: king_peak_seen,
 * king_iraksama_*, king_clamped_*, king_nonfinite_*, king_hrtf_*_peak and the
 * rest exist only to feed the measurement tools written during the old
 * engine's crackle hunt (ses_izleme.nvgt, ses_ab.nvgt, client/tools/zz_*).
 * They are not game features. They answer with zeros so those tools compile
 * and run, and they are NOT counted as stubs - a counter nobody promised to
 * implement would otherwise sit in the stub report forever, making the report
 * useless for the question it exists to answer. */

#include <string>

/* ---- master volume: real, and a PERCENTAGE not decibels ----
 *
 * king_microphone.h:43 states the scale: "0 = silent, 100 = normal, 200 = 2x
 * amplified", clamped to 0..100 with gain = v / 100. It is NOT dB, unlike the
 * per-sound volume on the same engine - an inconsistency that belongs to the
 * old API, but the game was written against it and the game is what has to
 * keep working.
 *
 * Reading it as dB is what made the menu sounds explode: the game holds
 * game_volume = 100 (client_globals.nvgt:26) and calls this every frame from
 * the main loop (mainloop.nvgt:155), so the master bus was being set to
 * 10^(100/20) = 100000x gain. The getter returns the percentage too, because
 * the game reads it back, subtracts one and writes it again
 * (mainloop.nvgt:777) - a getter in the wrong unit would walk the volume away
 * on every keypress.
 *
 * The clamp is the part that matters. king cannot amplify through here, and
 * neither can this. */
static float g_tga_master_pct = 100.0f;

static float tga_get_master_volume() { return g_tga_master_pct; }
static void tga_set_master_volume(float pct) {
	if (pct < 0.0f) pct = 0.0f;
	if (pct > 100.0f) pct = 100.0f;
	g_tga_master_pct = pct;
	if (!g_tga_system) return;
	HS_CHANNELGROUP* master = nullptr;
	if (HS_System_GetMasterChannelGroup(g_tga_system, &master) != HS_OK || !master) return;
	HS_ChannelGroup_SetVolume(master, pct / 100.0f);
}

/* ---- set_position with listener and source: real ----
 *
 * pan_step and volume_step are ignored on purpose. They are the old pool's
 * manual panning controls, and this engine positions by HRTF - stepping a pan
 * value on top of a binaural image is what the previous engine did and what
 * this one was written to replace. Counted, so if the game turns out to depend
 * on them it shows up rather than being silently dropped. */
/* ROTATION ARRIVES IN DEGREES. king takes degrees and converts internally
 * (king_sound.h:393, `float rad = deg2rad(rotation)`), while this engine works
 * in radians, so the adapter converts and the engine keeps its own unit - the
 * twenty-two tests are written in radians and the game is written in degrees,
 * and neither should have to change for the other.
 *
 * MEASURED BY THE USER: facing 315, a source that should have been in front
 * fell to his hard left. 315 read as radians is 315 - 50*2pi = 0.841 rad =
 * 48 degrees, so the listener faced 48 instead of 315 and a source at 315
 * landed 267 degrees round - which is hard left. The arithmetic matches the
 * report exactly, which is what made it worth fixing before measuring
 * anything else.
 *
 * The axis convention needed no change: king builds its ahead vector as
 * {sin(rad), cos(rad), 0} with up {0,0,1}, which is identical to this
 * engine's. Only the unit differed - and getting the unit right while
 * leaving the handedness wrong would have looked like a fix and not been one. */
/* One auto-occlusion query, shared by set_position and by the
 * geometry-change refresh below, so the two can never disagree
 * about the formula. Zero drop means no occlusion, and then the
 * cutoff is left at zero so the DSP bypasses the filter entirely
 * rather than opening it up - which is both cheaper and keeps it
 * away from the one place a biquad is not worth trusting. */
static void tga_apply_auto_occlusion(tga_sound* s,
		float lx, float ly, float lz, float sx, float sy, float sz) {
	if (!s || !s->space) return;
	if (g_tga_auto_occ && tga_env_walls_total() > 0) {
		const tga_occ_result occ = tga_env_query(lx, ly, lz, sx, sy, sz);
		s->space->occ_cutoff.store(
			(occ.freq_drop > 0.0f) ? (g_tga_env_base - occ.freq_drop) : 0.0f,
			std::memory_order_relaxed);
		s->space->occ_gain.store(
			(occ.vol_drop > 0.0f) ? powf(10.0f, -occ.vol_drop / 20.0f) : 1.0f,
			std::memory_order_relaxed);
	} else {
		s->space->occ_cutoff.store(0.0f, std::memory_order_relaxed);
		s->space->occ_gain.store(1.0f, std::memory_order_relaxed);
	}
}

/* GEOMETRY MOVED UNDER A PLAYING SOUND. set_position computes
 * occlusion, but a wall added afterwards (a door closing, the
 * acoustic sync landing a batch) reaches no sound whose position
 * did not change - and the game's pool deliberately does not
 * re-send an unchanged position. Measured 2026-12-21 in the
 * robot's wall scenario: wall present between listener and
 * source, the query answered an 11.4 dB drop, and the capture
 * was sample-identical in level to the no-wall reference.
 * The environment bumps a version counter on every change;
 * this runs per frame and re-queries positioned sounds only
 * when that counter moved, so a still scene costs one load. */
static void tga_occlusion_refresh() {
	static unsigned int seen_version = 0;
	const unsigned int version =
		g_tga_env_version.load(std::memory_order_relaxed);
	if (version == seen_version) return;
	seen_version = version;
	if (!g_tga_auto_occ) return;
	const float lx = (float)tga_listener_x();
	const float ly = (float)tga_listener_y();
	const float lz = (float)tga_listener_z();
	for (tga_sound* s : g_tga_all_sounds) {
		if (!s || !s->space) continue;
		if (!s->space->positioned.load(std::memory_order_relaxed))
			continue;
		tga_apply_auto_occlusion(s, lx, ly, lz,
			s->space->x.load(std::memory_order_relaxed),
			s->space->y.load(std::memory_order_relaxed),
			s->space->z.load(std::memory_order_relaxed));
	}
}

static bool tga_sound_set_position9(tga_sound* s,
	float lx, float ly, float lz, float sx, float sy, float sz,
	float rotation, float pan_step, float volume_step) {
	if (!s) return false;
	tga_set_listener(lx, ly, lz, rotation * 0.01745329251994329577);
	s->set_position(sx, sy, sz);
	/* Stored before the position would be read by the mixer anyway, but the
	order matters for a sound that is already playing: the DSP reads both from
	the same snapshot, so writing the scalars after the position means one
	block can see the new place with the old law. A block is 10.7 ms and the
	law is continuous either way, so this is a seam rather than a step - noted
	because it is the kind of thing that is invisible until it is not. */
	if (s->space) {
		s->space->pan_step.store(pan_step, std::memory_order_relaxed);
		s->space->volume_step.store(volume_step, std::memory_order_relaxed);
		/* OCCLUSION IS THE ENGINE'S JOB. The game adds walls and moves things;
		working out what is in the way belongs here, and the old engine's API
		assumed the same (its env_apply_occlusion ran from set_position).

		The empty-list early-out keeps this free for a game that never adds a
		wall, which is every caller until one does. */
		tga_apply_auto_occlusion(s, lx, ly, lz, sx, sy, sz);
	}
	return true;
}

/* The occlusion cutoff a sound should settle at, in Hz. Zero switches the
 * filter off. Per sound, because occlusion is per path. */
static void tga_sound_set_occlusion(tga_sound* s, double hz) {
	if (s && s->space) {
		s->space->occ_cutoff.store((float)((hz > 0.0) ? hz : 0.0),
			std::memory_order_relaxed);
	}
}
/* The occlusion LEVEL drop in dB, kept apart from the game's own volume so
 * the two cannot fight: the game restores its value on every update, and an
 * engine that wrote there would see its reduction flicker.
 *
 * This exists because the cutoff alone cannot express submersion. Measured in
 * game, a listener at z=-24 under water had a cutoff of 150 Hz - the floor -
 * and the sound was still not muffled enough, which is the right answer from a
 * filter that has run out of range. Water does not only filter, it blocks. */
/* WORLD OR INTERFACE, set by the script. The engine cannot tell them apart:
tg plays its own footsteps and its menu clicks through the same pool and the
same stationary call, so the only thing that knows is the caller.

The game decides it by whether an environment fx list was supplied - world
calls pass fx_at(me.x,me.y,me.z) and interface calls pass null - which is a
convention already in that code rather than one invented here. */
/* NOW AN ALIAS FOR THE ui BUS rather than a second mechanism. The game writes
this one line and nothing else (`interface_sound = (@fx == null)`), so it has
to keep working unchanged while the engine underneath grew five more
destinations. */
static void tga_sound_set_bus_id(tga_sound* s, int bus) {
	if (!s || bus < 0 || bus >= TGA_BUS_SAYI) return;
	if (s->bus == bus) return;
	s->bus = bus;
	/* Its reflections follow it (tga_sim.h). */
	tga_yol_degisti();
	/* With a mixer attached the mixer owns the channel's group: moving the
	channel here would tear the sound out of it. The request is still
	recorded, because detaching the mixer returns the sound to this bus. */
	if (s->mikser) return;
	/* A sound already on a channel is moved, so the assignment works after
	play() as well as before it. */
	if (s->channel) {
		HS_CHANNELGROUP* grup = tga_bus_group(bus);
		if (grup) HS_Channel_SetChannelGroup(s->channel, grup);
	}
}

static void tga_sound_set_interface(tga_sound* s, bool v) {
	tga_sound_set_bus_id(s, v ? TGA_BUS_UI : TGA_BUS_WORLD);
}
static bool tga_sound_get_interface(tga_sound* s) {
	return s ? (s->bus == TGA_BUS_UI) : false;
}

/* BY NAME from the script, because the game speaks in names: ambpool gets
"ambience", the voice chat gets "voice", the sleep sound gets "state". An
unknown name leaves the sound where it was - a typo must not make a sound
inaudible, which is what silently routing it to a bus nobody mixes would do. */
static void tga_sound_set_bus(tga_sound* s, const std::string& ad) {
	if (!s) return;
	const int i = tga_bus_bul(ad);
	if (i < 0) return;
	tga_sound_set_bus_id(s, i);
}
static std::string tga_sound_get_bus(tga_sound* s) {
	if (!s || s->bus < 0 || s->bus >= TGA_BUS_SAYI) return std::string();
	return std::string(g_tga_bus[s->bus].ad);
}

static void tga_sound_set_occlusion_db(tga_sound* s, double db) {
	if (!s || !s->space) return;
	float g = 1.0f;
	if (db > 0.0) {
		if (db > 80.0) db = 80.0;
		g = powf(10.0f, (float)(-db) / 20.0f);
	}
	s->space->occ_gain.store(g, std::memory_order_relaxed);
}
static double tga_sound_get_occlusion_db(tga_sound* s) {
	if (!s || !s->space) return 0.0;
	const float g = s->space->occ_gain.load(std::memory_order_relaxed);
	return (g > 0.0f && g < 1.0f) ? (double)(-20.0f * log10f(g)) : 0.0;
}

static double tga_sound_get_occlusion(tga_sound* s) {
	return (s && s->space)
		? (double)s->space->occ_cutoff.load(std::memory_order_relaxed) : 0.0;
}

static std::string tga_sound_loaded_filename(tga_sound* s) {
	return (s && !s->olu()) ? s->path : std::string();
}

/* ---- sound environment: real, see tga_env.h ----
 *
 * These were stubs until now, and they were the biggest gap left: the game
 * calls add_material, add_wall, reset and set_strength_model on every run, so
 * doors and walls did nothing to the sound at all.
 *
 * The signatures changed with the model. Materials used to be an absorption /
 * scattering / transmission triplet plus a strength, which suited the old
 * engine's multiplicative-transmission approach; the model here charges the
 * ray's LENGTH inside each box, so a material is a set of PER-UNIT rates. The
 * game's env_mat wrapper is updated to match - there is no value in keeping a
 * signature whose arguments the engine would have to invent meanings for. */
/* ARTIK SAPLAMA DEGIL: bir platform, DUVARIN KENDISI.
 *
 * Onceki surum reddediyordu ve gerekcesi "zemini duymak dikey durumu ve
 * yansimayi ister, bu ayri bir is" idi. Gerekcenin yarisi dogru ama SONUCU
 * yanlisti: okluzyon sorgusu dogrudan yolun HER kutuyla kesisimini
 * yukluyor, yani
 *   - araya giren bir zemin (bir kat asagidaki kaynak) yuklenmeli ve
 *     reddetmek onu HIC engellenmemis birakiyordu, ki bu daha buyuk hata;
 *   - uzerinde DURDUGUN zemin zaten bedava, cunku yol onu kesmiyor.
 * Yani ismi ayri tutmanin modelde bir karsiligi yok. king de birebir
 * add_wall'a yonlendiriyor (king_environment.h script_env_add_platform).
 *
 * Yansima HALA YOK: zeminin asil duyulur katkisi (ayak sesi, ambiyansin
 * sekmesi) bu motorda modellenmiyor. Eski yorumun gercekten isaret ettigi
 * sey oydu ve o is hala duruyor -- ama okluzyonu reddetmek onu getirmiyordu. */
static bool tga_env_add_platform(float minx, float maxx, float miny, float maxy,
	float minz, float maxz, const std::string& tip, int id) {
	return tga_env_add_wall(minx, maxx, miny, maxy, minz, maxz, tip, id);
}
/* HICBIR SEY ERTELENMIYOR: duvar eklendigi anda canli, materyal yazildigi anda
 * tabloda. Yani bu no-op EKSIK bir uygulama degil, SOZLESMENIN KENDISI -- king
 * de boyle ve referans testi 16 bunu acikca belgeliyor: "sound_environment_
 * commit() is currently a no-op -- walls take effect as soon as they are
 * added -- but call it anyway after a batch of geometry changes, so your code
 * keeps working if staging is ever reintroduced."
 *
 * SAPLAMA SAYACINDAN CIKARILDI (2026-10-14). Defterin isi tga_stub.h'de yazili:
 * oyunun ULASTIGI ve UYGULANMAMIS olani bulmak ("filling in a stub nothing
 * ever calls would be work for nobody"). Bu cagri ikisinin de disinda --
 * uygulanmamis degil, ve oyun onu HIC cagirmiyor (arandi: oyun kaynagindaki
 * butun "commit" gecisleri git commit'lerine atif). Sayacta durmasi defteri
 * YANILTICI yapiyordu: eksik olmayan bir sey eksik gorunuyordu, ve kalan tek
 * satir oydu.
 *
 * ESKI YORUMUN IKI IDDIASI DA BAYATTI: "oyunun cagri yeri degismesin diye
 * tutuldu" -- oyle bir cagri yeri yok; "commit gerektigini sanan bir cagiran
 * bunu ogrensin" -- bir log satiri bunu ogretmiyor, OLCUM ogretiyor. O iddia
 * artik t_ortam'da pin: geometri commit OLMADAN etki ediyor, ve commit
 * cagirmak hicbir seyi degistirmiyor.
 *
 * Kayitli kaliyor (king'in API'si; ona karsi yazilmis bir script cagirabilir)
 * ve ilerisi icin dogru yer: bir gun gercekten evreleme ya da sorgu indeksi
 * gerekirse "geometri degisiklikleri bitti" demenin yeri burasi. */
static void tga_env_commit() {
}
/* Mandal, duvar sayisi DEGIL: gerekcesi tga_env.h'de (king sozlesmesi,
referans testi 16 olcuyor, ve "geometri var mi" sorusu walls_total'da). */
static bool tga_env_active() { return g_tga_env_acildi; }
static int tga_env_check_wall(float lx, float ly, float lz,
	float sx, float sy, float sz) {
	/* Superseded by wall_count, which is the same question asked plainly. */
	return tga_env_wall_count(lx, ly, lz, sx, sy, sz);
}
static std::string tga_env_occlusion_info(float lx, float ly, float lz,
	float sx, float sy, float sz) {
	const tga_occ_result r = tga_env_query(lx, ly, lz, sx, sy, sz);
	char buf[256];
	const float kesim = (r.freq_drop > 0.0f)
		? (g_tga_env_base - r.freq_drop) : 0.0f;
	snprintf(buf, sizeof(buf),
		"duvar %d  %.2f oktav  kesim %.0f Hz%s  ses -%.1f dB",
		r.wall_count, r.oktav, kesim,
		(r.freq_drop > 0.0f) ? "" : " (SUZGEC KAPALI)", r.vol_drop);
	return std::string(buf);
}
static std::string tga_env_sounds_debug() {
	char buf[128];
	snprintf(buf, sizeof(buf), "kayitli duvar %d", tga_env_walls_total());
	return std::string(buf);
}
static std::string tga_env_debug() {
	char buf[192];
	snprintf(buf, sizeof(buf),
		"taban %.0f Hz  zemin %.0f Hz  tavan %.2f oktav  kapi %.1f..%.1f birim",
		g_tga_env_base, g_tga_env_floor, g_tga_env_oct_ceiling,
		g_tga_env_min_distance, g_tga_env_max_distance);
	return std::string(buf);
}

/* ---- the old engine's diagnostic counters ----
 *
 * Deliberately NOT counted as stubs; see the note at the top. Settable ones
 * keep their value so a tool that writes and reads back does not see its own
 * write vanish. */

static bool g_tgu_hrtf_valve = false;
static bool g_tgu_occlusion_resonant = false;

static float g_tgu_near_radius = 0.0f;
static float g_tgu_raw_peak = 0.0f;
static float g_tgu_in_peak = 0.0f;
static float g_tgu_out_peak = 0.0f;
static float g_tgu_peak_seen = 0.0f;

/* WIRED THROUGH, not stored and ignored. This flag chooses between two
 * distance models that differ by 12 dB at 25 units, so a stub here would mean
 * a script could ask for one model and get the other. */
static bool tgu_get_realistic_distance() { return tga_get_realistic_distance(); }
static void tgu_set_realistic_distance(bool v) { tga_set_realistic_distance(v); }
static bool tgu_get_hrtf_valve() { return g_tgu_hrtf_valve; }
static void tgu_set_hrtf_valve(bool v) { g_tgu_hrtf_valve = v; }
static bool tgu_get_occlusion_resonant() { return g_tgu_occlusion_resonant; }
static void tgu_set_occlusion_resonant(bool v) { g_tgu_occlusion_resonant = v; }
/* WIRED THROUGH, not stored and ignored: it chooses between legacy's stepped
 * distance and a continuous one, which is audible. */
static bool tgu_get_distance_quantize() { return tga_get_distance_quantize(); }
static void tgu_set_distance_quantize(bool v) { tga_set_distance_quantize(v); }
/* WIRED THROUGH: the dry path's direct model. false is `hand` (tg_audio's
distance curve and the script's occlusion), true is `steam` (the same
distance curve, Steam Audio's occlusion, transmission and air absorption
instead of the script's occlusion). tga_sim.h, THE STEAM DIRECT PATH. */
static bool tgu_get_phonon_propagation() { return tga_get_steam_direct(); }
static void tgu_set_phonon_propagation(bool v) { tga_set_steam_direct(v); }
static float tgu_get_near_radius() { return g_tgu_near_radius; }
static void tgu_set_near_radius(float v) { g_tgu_near_radius = v; }
static float tgu_get_raw_peak() { return g_tgu_raw_peak; }
static void tgu_set_raw_peak(float v) { g_tgu_raw_peak = v; }
static float tgu_get_in_peak() { return g_tgu_in_peak; }
static void tgu_set_in_peak(float v) { g_tgu_in_peak = v; }
static float tgu_get_out_peak() { return g_tgu_out_peak; }
static void tgu_set_out_peak(float v) { g_tgu_out_peak = v; }
static float tgu_get_peak_seen() { return g_tgu_peak_seen; }
static void tgu_set_peak_seen(float v) { g_tgu_peak_seen = v; }

static double tgu_zero_d() { return 0.0; }
static float tgu_zero_f() { return 0.0f; }
static std::string tgu_empty_s() { return std::string(); }
/* The one with a real answer: tg_audio knows how many channels are playing. */
static int tgu_playing_channels() { return tga_playing_channels(); }
static int tgu_frame_size() { return g_tga_block; }
