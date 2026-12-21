/* The Steam Audio scene: axis-aligned boxes with acoustic materials.
 *
 * This is the geometry reflections and Steam Audio occlusion are traced
 * against. The game describes its map as boxes addressed by an int id. Ids are
 * any int: darkness_and_dead object ids run to about 1e9 for static objects
 * with dynamic ids above that, and -5 is as valid as 5.
 *
 * ONLY THE GEOMETRY AROUND THE LISTENER, IN A FEW MESHES. MEASURED (tg's real
 * maps, every map loaded, 5006 boxes, 16 reflecting sounds, offline): with
 * every box its own IPLStaticMesh in one DEFAULT scene a reflection run took
 * 21-28 s - Steam Audio's default scene tests every mesh against every ray -
 * so reflections moved once every ~20 s on a big map. So the scene the
 * simulators trace now holds only the boxes intersecting the cube of half-size
 * sound_scene_radius (game units, 60; 0 = every box) around the listener, and
 * those boxes are merged into one mesh per CHUNK: a square of
 * sound_scene_chunk game units in x and y (full z) that a box belongs to by
 * its centre, with per-triangle materials (0 = one mesh per box, the old
 * layout, kept for comparison). The numbers after the change are in
 * RADIUS AND CHUNKS below the builder. The store still keeps every box; only
 * what the builder puts into a generation is culled. A sound outside the
 * radius is simply not occluded or reflected by geometry outside it - distance
 * attenuation has made it faint by then.
 *
 * The listener is followed with hysteresis: the game thread hands the builder
 * a new centre only once the listener is more than a quarter of the radius
 * away from the last one, and the builder rebuilds only the chunks whose
 * members changed. A door that opens or closes rebuilds its own chunk; a chunk
 * whose members and geometry are unchanged keeps its mesh across generations.
 *
 * SCENE UPDATES OFF THE GAME THREAD. MEASURED (tg's real maps, a real-time engine, master muted), with every
 * edit committed on the game thread inside tga_update: the first fill of the
 * main map (2715 boxes) 12-14 ms in one frame, a door toggle at 5429 boxes
 * 8-13 ms (it grew with the box count: the commit, the lookup grid and the
 * removal are all linear in it), a map change (reset of 5429 boxes and the
 * refill) 171 ms in one frame. So the scene now works in three layers:
 *
 * 1. THE STORE (game thread). The definitions (game units, acoustic name,
 *    the scale) and a queue of edits. An edit is a map lookup and a push onto
 *    the queue - no Steam Audio call, microseconds. An identical re-add is a
 *    no-op here already, so a game that re-sends its whole map every frame
 *    queues nothing. A reset hands the old definitions to the builder to free.
 *    The store lives whether or not Steam Audio exists: a map can load before
 *    the audio engine comes up, and an engine restart replays the whole store
 *    to the new context.
 *
 * 2. THE BUILDER (the worker thread in real time, tga_isci in tga_sim.h; the
 *    game thread itself offline, see below). It takes the queue in one swap
 *    with the centre the game thread asks for, applies it to its own mirror of
 *    the boxes, works out each chunk's members inside the radius, rebuilds the
 *    mesh of every chunk whose members or their geometry changed (scale and
 *    acoustic changes mark the chunks they touch), and if anything changed puts
 *    EVERY live chunk mesh into a NEW IPLScene, commits it and publishes it as
 *    a GENERATION with its lookup grid. A reset is lazy: a box that comes back
 *    identical keeps its chunk mesh, so reloading the same map builds nothing.
 *    Meshes are created against a private factory scene that
 *    no simulator ever sees, so nothing a simulator traces is touched while it
 *    is built.
 *
 * 3. GENERATIONS ARE IMMUTABLE. Once published, a generation's scene is
 *    never edited again; it holds its own reference (iplStaticMeshRetain) to
 *    every mesh in it. The game thread ADOPTS the newest one (tga_scene_adim,
 *    tga_sim.h) with one atomic exchange: the steam direct simulator and the
 *    prime switch to it at once (both run on the game thread, so neither is
 *    inside a run), the reflection simulator switches under its gate at its
 *    next gated update. A generation is freed (scene first, then its mesh
 *    references) only once it is neither the adopted one nor the one the
 *    reflection simulator was committed with - so no mesh is released while
 *    any run can trace it, and RunDirect, the prime and RunReflections only
 *    ever see a fully committed scene. Freeing runs on the worker in real time.
 *    Meshes are shared between generations, which DEFAULT scenes allow (a
 *    static mesh is an immutable BVH; a scene holds a list of them).
 *
 * OFFLINE (tga_render, no tga_reflection_realtime_paths) the builder runs
 * inline in tga_sim_update and the generation is adopted in the same call, so
 * an edit made before a render is committed before its first block, exactly as
 * before. tga_scene_generation() is the adopted generation's number: it rises
 * by one per published generation and never falls, not even across an engine
 * restart.
 *
 * SCALE is applied by the builder, when vertices are built. Changing it
 * rebuilds every chunk. Redefining an acoustic rebuilds the chunks holding a
 * box that uses that name, which also covers a box that named an acoustic
 * before it was defined:
 * it is built as generic first and picks the real values up once the name
 * arrives.
 *
 * LOCKS. g_tga_scene_mutex guards the store and its queue (game thread, and
 * the builder for one swap). g_tga_scene_kur_m guards the builder's mirror and
 * every mesh reference count (the builder, freeing a generation, the context
 * release). Order: kur_m before the store mutex, never the other way. The
 * adopted generation and the retired list are the game thread's alone. */

#pragma once
#include <phonon.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <cstdint>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "tga_phonon.h"

struct tga_scene_tanim {
	float minx = 0, maxx = 0, miny = 0, maxy = 0, minz = 0, maxz = 0;
	std::string acoustic;
};
static bool tga_scene_tanim_esit(const tga_scene_tanim& a, const tga_scene_tanim& b) {
	return a.minx == b.minx && a.maxx == b.maxx && a.miny == b.miny && a.maxy == b.maxy
		&& a.minz == b.minz && a.maxz == b.maxz && a.acoustic == b.acoustic;
}
static bool tga_scene_malzeme_esit(const IPLMaterial& o, const IPLMaterial& m) {
	return o.absorption[0] == m.absorption[0] && o.absorption[1] == m.absorption[1] && o.absorption[2] == m.absorption[2]
		&& o.scattering == m.scattering && o.transmission[0] == m.transmission[0]
		&& o.transmission[1] == m.transmission[1] && o.transmission[2] == m.transmission[2];
}

/* ---- the store (game thread) ---- */

typedef std::unordered_map<int, tga_scene_tanim> tga_scene_kutu_haritasi;
static std::mutex g_tga_scene_mutex;
static tga_scene_kutu_haritasi g_tga_scene_boxes;
static std::unordered_map<std::string, IPLMaterial> g_tga_scene_acoustics;
static float g_tga_scene_scale = 1.0f;

/* One queued edit. EKLE carries the box (id, t), SIL the id, AKUSTIK the
name (in t.acoustic) and the material, OLCEK the scale. */
enum { TGA_SCENE_EKLE, TGA_SCENE_SIL, TGA_SCENE_SIFIRLA, TGA_SCENE_AKUSTIK, TGA_SCENE_OLCEK };
struct tga_scene_islem {
	int tur = TGA_SCENE_EKLE;
	int id = 0;
	tga_scene_tanim t;
	IPLMaterial m{};
	float k = 1.0f;
};
/* THE QUEUE: fixed blocks of edits that are never moved and never freed. A
vector's reallocation at 4096 queued edits MEASURED 0.8 ms in one call, and
MSVC's deque allocates once per edit of this size; here a push is a move into
a slot, a block is allocated only when the queue first grows past its size,
clear() keeps every block (and each slot's string buffer) for the next fill,
and the builder takes the whole queue in one O(1) swap. */
struct tga_scene_kuyruk {
	static const size_t BLOK = 256;
	std::vector<std::unique_ptr<tga_scene_islem[]>> bloklar;
	size_t n = 0;
	size_t size() const { return n; }
	tga_scene_islem& operator[](size_t i) { return bloklar[i / BLOK][i % BLOK]; }
	void push_back(tga_scene_islem op) {
		if (n == bloklar.size() * BLOK) bloklar.emplace_back(new tga_scene_islem[BLOK]);
		(*this)[n++] = std::move(op);
	}
	void clear() { n = 0; }
	void swap(tga_scene_kuyruk& o) {
		bloklar.swap(o.bloklar);
		std::swap(n, o.n);
	}
};
static tga_scene_kuyruk g_tga_scene_islemler;
/* The store's buckets, reserved before the first box: a rehash of a few
thousand boxes inside one add is a fraction of a millisecond on the game
thread. Both games' largest maps (tg's 5429) stay below it. */
static const size_t TGA_SCENE_KOVA = 16384;
/* Definitions a reset took out of the store; the builder frees them. */
static std::vector<tga_scene_kutu_haritasi> g_tga_scene_cop;
/* An edit is queued that no build has taken yet. */
static std::atomic<bool> g_tga_scene_kirli{false};
/* The store's box count, readable without the mutex: the game thread asks
for a re-centre only while there is geometry to cull. */
static std::atomic<int> g_tga_scene_kutu_n{0};

/* ---- radius and chunks (script properties, game thread) ---- */

/* Half-size of the cube around the listener whose boxes go into the scene,
game units; 0 = every box. */
static std::atomic<float> g_tga_scene_yaricap{60.0f};
/* Chunk side in x and y, game units; 0 = one mesh per box. */
static std::atomic<float> g_tga_scene_parca_boy{16.0f};

/* What a build is asked to cull to: the centre, the radius and the chunk
side. The game thread fills one per build (tga_scene_adim, tga_sim.h), so the
worker never reads the listener itself and an offline build is deterministic. */
struct tga_scene_istek {
	float x = 0, y = 0, z = 0;
	float r = 0;
	float parca = 0;
};
static bool tga_scene_istek_esit(const tga_scene_istek& a, const tga_scene_istek& b) {
	return a.x == b.x && a.y == b.y && a.z == b.z && a.r == b.r && a.parca == b.parca;
}
/* Game thread: the request the culling follows (moved only past the
hysteresis), and the one handed to the last build started. */
static tga_scene_istek g_tga_scene_istek;
static bool g_tga_scene_istek_var = false;
static tga_scene_istek g_tga_scene_gonderilen;
static bool g_tga_scene_gonderilen_var = false;

/* Caller holds the store mutex. Replaces the queue by the store's whole
state: a reset, the scale, every acoustic and every box. */
static void tga_scene_islem_sikistir() {
	g_tga_scene_islemler.clear();
	tga_scene_islem r;
	r.tur = TGA_SCENE_SIFIRLA;
	g_tga_scene_islemler.push_back(r);
	tga_scene_islem s;
	s.tur = TGA_SCENE_OLCEK;
	s.k = g_tga_scene_scale;
	g_tga_scene_islemler.push_back(s);
	for (const auto& kv : g_tga_scene_acoustics) {
		tga_scene_islem a;
		a.tur = TGA_SCENE_AKUSTIK;
		a.t.acoustic = kv.first;
		a.m = kv.second;
		g_tga_scene_islemler.push_back(std::move(a));
	}
	for (const auto& kv : g_tga_scene_boxes) {
		tga_scene_islem e;
		e.tur = TGA_SCENE_EKLE;
		e.id = kv.first;
		e.t = kv.second;
		g_tga_scene_islemler.push_back(std::move(e));
	}
}

/* Caller holds the store mutex. A queue no build drains (no engine yet, or a
stalled worker) cannot grow without bound: past four edits per stored item it
is replaced by the store's state, which costs one pass over the store per that
many edits - amortised constant per edit. The builder's lazy reset turns that
state back into no work for boxes it already has. */
static void tga_scene_islem_ekle(tga_scene_islem&& op) {
	g_tga_scene_islemler.push_back(std::move(op));
	g_tga_scene_kirli.store(true, std::memory_order_release);
	const size_t tavan = 4 * (g_tga_scene_boxes.size() + g_tga_scene_acoustics.size()) + 1024;
	if (g_tga_scene_islemler.size() > tavan) tga_scene_islem_sikistir();
}

/* ---- generations ---- */

/* A published generation: a committed scene that is never edited again, a
reference to every mesh in it, the scale it was built at and its boxes for
point lookups (tga_scene_kutudan_cikar), in game units. Boxes are bucketed into
a 2D grid of TGA_SCENE_HUCRE game units, so a lookup checks only the boxes in
the source's own cell; a box spanning more than TGA_SCENE_BUYUK cells (a floor,
a map-wide slab) goes on a short list that is checked for every lookup instead
of filling thousands of cells. */
struct tga_scene_aabb { float x0, x1, y0, y1, z0, z1; };
static const float TGA_SCENE_HUCRE = 4.0f;
static const long long TGA_SCENE_BUYUK = 64;
struct tga_scene_nesil {
	IPLScene scene = nullptr;
	uint64_t no = 0;
	float k = 1.0f;
	std::vector<IPLStaticMesh> meshes;
	std::vector<tga_scene_aabb> kutular;
	std::unordered_map<long long, std::vector<int>> izgara;
	std::vector<int> buyuk;
};

/* The newest published generation not yet adopted (builder -> game thread). */
static std::atomic<tga_scene_nesil*> g_tga_scene_hazir{nullptr};
/* Game thread: the adopted generation, and generations nothing uses any more
waiting to be freed (tga_scene_adim, tga_sim.h). */
static tga_scene_nesil* g_tga_scene_cur = nullptr;
static std::vector<tga_scene_nesil*> g_tga_scene_emekli;
/* The adopted generation's number (0 before the first). */
static std::atomic<uint64_t> g_tga_scene_gen{0};
/* A build is queued on the worker or running. */
static std::atomic<bool> g_tga_scene_yolda{false};
/* Diagnostics: generations alive, the last build's duration. */
static std::atomic<int> g_tga_scene_canli{0};
static std::atomic<unsigned int> g_tga_scene_kur_us{0};
/* Diagnostic: the longest the game thread spent on scene work in one update
(the scene step and the reflection simulator's switch), us. */
static std::atomic<unsigned int> g_tga_scene_oyun_us_max{0};
static unsigned int g_tga_scene_oyun_us_bu = 0;
static void tga_scene_oyun_us(std::chrono::steady_clock::time_point t0) {
	g_tga_scene_oyun_us_bu += (unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - t0).count();
}
/* End of an update: its scene work against the longest so far. */
static void tga_scene_oyun_bitir() {
	if (g_tga_scene_oyun_us_bu > g_tga_scene_oyun_us_max.load(std::memory_order_relaxed))
		g_tga_scene_oyun_us_max.store(g_tga_scene_oyun_us_bu, std::memory_order_relaxed);
	g_tga_scene_oyun_us_bu = 0;
}

/* Clamped before the cast: a huge finite (or NaN) coordinate must not be an
out-of-range float-to-integer conversion. */
static inline long long tga_scene_hucre(float v, float boy = TGA_SCENE_HUCRE) {
	const float c = v / boy;
	if (!(c > -1.0e12f)) return -1000000000000LL;
	if (!(c < 1.0e12f)) return 1000000000000LL;
	return (long long)std::floor(c);
}
static inline long long tga_scene_anahtar(long long ix, long long iy) {
	return (ix << 32) ^ (iy & 0xffffffffLL);
}

static void tga_scene_izgara_ekle(tga_scene_nesil& n, const tga_scene_tanim& b) {
	const int i = (int)n.kutular.size();
	n.kutular.push_back(tga_scene_aabb{b.minx, b.maxx, b.miny, b.maxy, b.minz, b.maxz});
	const long long x0 = tga_scene_hucre(b.minx), x1 = tga_scene_hucre(b.maxx);
	const long long y0 = tga_scene_hucre(b.miny), y1 = tga_scene_hucre(b.maxy);
	/* Each span against the limit first: the product of two huge spans would
	overflow, and a cell loop over them would never end. */
	const long long sx = x1 - x0 + 1, sy = y1 - y0 + 1;
	if (sx > TGA_SCENE_BUYUK || sy > TGA_SCENE_BUYUK || sx * sy > TGA_SCENE_BUYUK) {
		n.buyuk.push_back(i);
		return;
	}
	for (long long x = x0; x <= x1; x++)
		for (long long y = y0; y <= y1; y++)
			n.izgara[tga_scene_anahtar(x, y)].push_back(i);
}

/* A SOUND INSIDE A BOX IS NOT OCCLUDED BY IT. A door's own sound plays in the
door's cell, which the closed door's box fills; a source in a wall, or a
player stuck in one, is the same case. Traced from inside, the ray to the
listener crosses the box's face and the box muffles its own sound. So the
position handed to the simulators is moved, along the segment to the listener,
to just past (eps game units) the point where that segment has left EVERY box
that contains the sound's own position - its own boxes, and only those.

Only the original position's boxes count. The point moved out lands where it
lands: if that is inside another box (a wall abutting the door, a slab under
the floor), that box is real material between the sound and the listener and
occludes it like any other. The earlier rule hopped on out of whatever box the
moved point landed in, up to four times, which walked a sound through a chain
of abutting or overlapping boxes (sea water, a gravel bank, a stone core, a
rock cap) all the way into the listener's own box, where nothing at all lay
between them any more: the deep sea heard through an island as if in the open.

The exit on the segment toward the listener (rather than, say, the nearest
face) keeps the direction the simulators see unchanged and the point
continuous as the listener moves. Each containing box is convex, so once the
segment leaves it it never re-enters: the furthest of their exits leaves them
all. A box that also contains the listener has no face between the two and is
not left (the segment never leaves it). Game thread, against the adopted
generation - the geometry the direct path traces; costs one grid lookup when
the point is in no box. */
static void tga_scene_kutudan_cikar(float& px, float& py, float& pz, float lx, float ly, float lz, float eps) {
const tga_scene_nesil* n = g_tga_scene_cur;
if (!n || n->kutular.empty()) return;
const float d[3] = {lx - px, ly - py, lz - pz};
const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
if (!(len > 0.0f)) return;
const float p[3] = {px, py, pz};
const std::vector<int>* listeler[2] = {nullptr, &n->buyuk};
auto it = n->izgara.find(tga_scene_anahtar(tga_scene_hucre(px), tga_scene_hucre(py)));
if (it != n->izgara.end()) listeler[0] = &it->second;
float cikis = -1.0f;
for (int li = 0; li < 2; li++) {
if (!listeler[li]) continue;
for (int i : *listeler[li]) {
const tga_scene_aabb& k = n->kutular[i];
if (px < k.x0 || px > k.x1 || py < k.y0 || py > k.y1 || pz < k.z0 || pz > k.z1) continue;
if (lx >= k.x0 && lx <= k.x1 && ly >= k.y0 && ly <= k.y1 && lz >= k.z0 && lz <= k.z1) continue;
const float lo[3] = {k.x0, k.y0, k.z0}, hi[3] = {k.x1, k.y1, k.z1};
float t = INFINITY;
for (int a = 0; a < 3; a++) {
if (d[a] > 0.0f) t = std::fmin(t, (hi[a] - p[a]) / d[a]);
else if (d[a] < 0.0f) t = std::fmin(t, (lo[a] - p[a]) / d[a]);
}
if (t < 1.0f && t > cikis) cikis = t;
}
}
if (cikis < 0.0f) return;
float t = cikis + eps / len;
if (t > 1.0f) t = 1.0f;
px += d[0] * t;
py += d[1] * t;
pz += d[2] * t;
}

/* ---- the builder (worker in real time, game thread offline) ---- */

/* Steam Audio's own "generic" material, used for an unknown acoustic name. An
unknown name is accepted rather than refused because the game's type tables
and the acoustic table are filled separately; a refused box would be a hole in
the wall, which is a worse failure than a wall of the wrong material. */
static const IPLMaterial g_tga_scene_generic = {{0.10f, 0.20f, 0.30f}, 0.05f, {0.100f, 0.050f, 0.030f}};

/* 12 outward-wound triangles over the 8 corners below, two per face, in face
order minz, maxz, miny, maxy, minx, maxx. Outward means the normal
cross(v1 - v0, v2 - v0) points out of the box: transmission is applied by which
side of a face a ray crosses, and a wall wound inward is one a listener inside
it never hears. */
static const IPLTriangle g_tga_scene_box_tris[12] = {
	{{0, 2, 1}}, {{0, 3, 2}},
	{{4, 5, 6}}, {{4, 6, 7}},
	{{0, 1, 5}}, {{0, 5, 4}},
	{{3, 7, 6}}, {{3, 6, 2}},
	{{0, 4, 7}}, {{0, 7, 3}},
	{{1, 2, 6}}, {{1, 6, 5}},
};

static bool tga_scene_unit(float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; }

/* The builder's mirror of one box: its definition, the chunk it belongs to
and the batch bookkeeping. yerlesik: in its chunk's list. yeni_tanim: its
geometry changed since its chunk's mesh was last built, so the chunk rebuilds
even when its member list comes out the same. */
struct tga_scene_ayna_kutu {
	tga_scene_tanim t;
	long long parca = 0;
	bool var = true;
	bool yerlesik = false;
	bool degisti = true;
	bool yeni_tanim = true;
	bool dokundu = false;
};
/* One chunk: every mirror box whose centre lies in it (kutular, any order),
their bounds, the ones inside the current cube (uyeler, sorted: the member
list a mesh was built from) and the mirror's references to that mesh.
Normally one mesh; if Steam Audio refuses the merged one, one per member box
it accepts, so one bad box cannot make a hole of its whole chunk. A chunk whose
build was tried keeps its result until its members or their geometry change. */
struct tga_scene_parca {
	std::vector<int> kutular;
	std::vector<int> uyeler;
	tga_scene_aabb sinir{0, 0, 0, 0, 0, 0};
	std::vector<IPLStaticMesh> meshes;
	bool kirli = true;
	bool zorla = true;
	bool listede = false;
};
static std::mutex g_tga_scene_kur_m;
static std::unordered_map<int, tga_scene_ayna_kutu> g_tga_scene_ayna;
static std::unordered_map<long long, tga_scene_parca> g_tga_scene_parcalar;
/* Chunks touched by this build, each once (listede). */
static std::vector<long long> g_tga_scene_kirli_parca;
static std::unordered_map<std::string, IPLMaterial> g_tga_scene_ayna_akustik;
static float g_tga_scene_ayna_olcek = 1.0f;
/* The request the mirror's memberships were last worked out for. */
static tga_scene_istek g_tga_scene_kur_istek;
static bool g_tga_scene_kur_istek_var = false;
/* Meshes are created against this scene, which is never committed and never
handed to a simulator. */
static IPLScene g_tga_scene_fabrika = nullptr;
static tga_scene_kuyruk g_tga_scene_kur_islem;
static std::vector<int> g_tga_scene_dokunulan;
static std::vector<std::string> g_tga_scene_degisen_akustik;
static uint64_t g_tga_scene_no = 0;
/* A built change that could not be published (no scene could be made): the
next build publishes even with an empty queue. */
static bool g_tga_scene_yayinla = false;
/* Diagnostics, monotonic: chunk meshes built, and builds that worked the
memberships out again for a new centre, radius or chunk side. */
static std::atomic<uint64_t> g_tga_scene_parca_kurulan{0};
static std::atomic<uint64_t> g_tga_scene_merkez_n{0};
/* The merged mesh's arrays, reused build after build (kur_m). */
static std::vector<IPLVector3> g_tga_scene_v;
static std::vector<IPLTriangle> g_tga_scene_tri;
static std::vector<IPLint32> g_tga_scene_mi;
static std::vector<IPLMaterial> g_tga_scene_mat;
static std::vector<const std::string*> g_tga_scene_mat_ad;
static std::vector<int> g_tga_scene_uye_tmp;

/* Appends one box to the merged mesh's arrays at the mirror's scale: its 8
corners and the triangles of every face with area, all with the box's own
material. A face whose two spanning axes are not both positive has zero area
and is left out: a flat floor (minz == maxz) keeps its two coincident,
opposite faces - a proper two-sided plane - and drops the four degenerate side
faces rather than handing the ray tracer zero-area triangles. A box with no
face adds nothing. Caller holds kur_m. */
static void tga_scene_kutu_ekle(const tga_scene_tanim& b) {
	const float k = g_tga_scene_ayna_olcek;
	const float x0 = b.minx * k, x1 = b.maxx * k;
	const float y0 = b.miny * k, y1 = b.maxy * k;
	const float z0 = b.minz * k, z1 = b.maxz * k;
	const bool dx = x1 > x0, dy = y1 > y0, dz = z1 > z0;
	const bool face[6] = {dx && dy, dx && dy, dx && dz, dx && dz, dy && dz, dy && dz};
	if (!face[0] && !face[2] && !face[4]) return;
	/* The chunk's materials are few: a linear search by name. */
	IPLint32 mi = -1;
	for (size_t i = 0; i < g_tga_scene_mat_ad.size(); i++)
		if (*g_tga_scene_mat_ad[i] == b.acoustic) { mi = (IPLint32)i; break; }
	if (mi < 0) {
		auto it = g_tga_scene_ayna_akustik.find(b.acoustic);
		mi = (IPLint32)g_tga_scene_mat.size();
		g_tga_scene_mat.push_back(it != g_tga_scene_ayna_akustik.end() ? it->second : g_tga_scene_generic);
		g_tga_scene_mat_ad.push_back(&b.acoustic);
	}
	const IPLint32 v0 = (IPLint32)g_tga_scene_v.size();
	const IPLVector3 verts[8] = {
		{x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
		{x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
	};
	g_tga_scene_v.insert(g_tga_scene_v.end(), verts, verts + 8);
	for (int f = 0; f < 12; f++) {
		if (!face[f / 2]) continue;
		const IPLTriangle& t = g_tga_scene_box_tris[f];
		g_tga_scene_tri.push_back(IPLTriangle{{v0 + t.indices[0], v0 + t.indices[1], v0 + t.indices[2]}});
		g_tga_scene_mi.push_back(mi);
	}
}

/* Builds a mesh from what tga_scene_kutu_ekle collected, or nullptr when it is
empty or Steam Audio refuses it. iplStaticMeshCreate copies everything. The
arrays are left empty for the next mesh. Caller holds kur_m. */
static IPLStaticMesh tga_scene_mesh_yap() {
	IPLStaticMesh mesh = nullptr;
	if (!g_tga_scene_tri.empty() && g_tga_scene_fabrika) {
		IPLStaticMeshSettings ms{};
		ms.numVertices = (IPLint32)g_tga_scene_v.size();
		ms.numTriangles = (IPLint32)g_tga_scene_tri.size();
		ms.numMaterials = (IPLint32)g_tga_scene_mat.size();
		ms.vertices = g_tga_scene_v.data();
		ms.triangles = g_tga_scene_tri.data();
		ms.materialIndices = g_tga_scene_mi.data();
		ms.materials = g_tga_scene_mat.data();
		if (iplStaticMeshCreate(g_tga_scene_fabrika, &ms, &mesh) != IPL_STATUS_SUCCESS) mesh = nullptr;
	}
	g_tga_scene_v.clear();
	g_tga_scene_tri.clear();
	g_tga_scene_mi.clear();
	g_tga_scene_mat.clear();
	g_tga_scene_mat_ad.clear();
	return mesh;
}

static void tga_scene_parca_birak(tga_scene_parca& p) {
	for (size_t i = 0; i < p.meshes.size(); i++) iplStaticMeshRelease(&p.meshes[i]);
	p.meshes.clear();
}

/* The chunk's mesh from its members: one merged mesh, or - when Steam Audio
refuses that - one mesh per member it accepts. Caller holds kur_m. */
static void tga_scene_parca_insa(tga_scene_parca& p) {
	tga_scene_parca_birak(p);
	if (p.uyeler.empty()) return;
	for (size_t i = 0; i < p.uyeler.size(); i++) tga_scene_kutu_ekle(g_tga_scene_ayna[p.uyeler[i]].t);
	const bool bos = g_tga_scene_tri.empty();
	IPLStaticMesh m = tga_scene_mesh_yap();
	g_tga_scene_parca_kurulan.fetch_add(1, std::memory_order_relaxed);
	if (m) { p.meshes.push_back(m); return; }
	if (bos || p.uyeler.size() == 1) return;
	for (size_t i = 0; i < p.uyeler.size(); i++) {
		tga_scene_kutu_ekle(g_tga_scene_ayna[p.uyeler[i]].t);
		IPLStaticMesh t = tga_scene_mesh_yap();
		if (t) p.meshes.push_back(t);
	}
}

/* Whether box b intersects the cube of half-size q.r around q's centre
(touching counts). */
static inline bool tga_scene_kupte(const tga_scene_aabb& b, const tga_scene_istek& q) {
	return b.x1 >= q.x - q.r && b.x0 <= q.x + q.r && b.y1 >= q.y - q.r && b.y0 <= q.y + q.r
		&& b.z1 >= q.z - q.r && b.z0 <= q.z + q.r;
}
static inline tga_scene_aabb tga_scene_kutu_aabb(const tga_scene_tanim& t) {
	return tga_scene_aabb{t.minx, t.maxx, t.miny, t.maxy, t.minz, t.maxz};
}

/* The chunk a box belongs to: the chunk holding its centre, or, with a chunk
side of 0, a chunk of its own (keyed by its id; the map is cleared whenever
the side changes, so the two kinds of key never meet). */
static long long tga_scene_parca_anahtar(int id, const tga_scene_tanim& t, float boy) {
	if (!(boy > 0.0f)) return (long long)id;
	/* Halved first: the sum of two huge coordinates would overflow. */
	return tga_scene_anahtar(tga_scene_hucre(t.minx * 0.5f + t.maxx * 0.5f, boy),
		tga_scene_hucre(t.miny * 0.5f + t.maxy * 0.5f, boy));
}

/* Marks chunk `key` for this build's pass. Caller holds kur_m. */
static tga_scene_parca& tga_scene_parca_isaretle(long long key, bool zorla) {
	tga_scene_parca& p = g_tga_scene_parcalar[key];
	p.kirli = true;
	if (zorla) p.zorla = true;
	if (!p.listede) {
		p.listede = true;
		g_tga_scene_kirli_parca.push_back(key);
	}
	return p;
}

/* Box `id` leaves its chunk's list. Caller holds kur_m. */
static void tga_scene_parcadan_cikar(int id, tga_scene_ayna_kutu& b) {
	if (!b.yerlesik) return;
	b.yerlesik = false;
	tga_scene_parca& p = tga_scene_parca_isaretle(b.parca, false);
	for (size_t i = 0; i < p.kutular.size(); i++) {
		if (p.kutular[i] != id) continue;
		p.kutular[i] = p.kutular.back();
		p.kutular.pop_back();
		break;
	}
}

/* Box `id` joins the chunk of its current definition. Caller holds kur_m. */
static void tga_scene_parcaya_koy(int id, tga_scene_ayna_kutu& b, float boy) {
	b.parca = tga_scene_parca_anahtar(id, b.t, boy);
	b.yerlesik = true;
	b.degisti = false;
	tga_scene_parca_isaretle(b.parca, false).kutular.push_back(id);
}

/* Works the chunk's members out for request q into `out`, sorted. Bounds
first: a chunk wholly outside the cube costs one test, one wholly inside it
none per box. Caller holds kur_m. */
static void tga_scene_parca_uyeler(const tga_scene_parca& p, const tga_scene_istek& q, std::vector<int>& out) {
	out.clear();
	if (p.kutular.empty()) return;
	if (q.r > 0.0f) {
		if (!tga_scene_kupte(p.sinir, q)) return;
		const bool hepsi = p.sinir.x0 >= q.x - q.r && p.sinir.x1 <= q.x + q.r && p.sinir.y0 >= q.y - q.r
			&& p.sinir.y1 <= q.y + q.r && p.sinir.z0 >= q.z - q.r && p.sinir.z1 <= q.z + q.r;
		if (!hepsi) {
			for (size_t i = 0; i < p.kutular.size(); i++)
				if (tga_scene_kupte(tga_scene_kutu_aabb(g_tga_scene_ayna[p.kutular[i]].t), q)) out.push_back(p.kutular[i]);
			std::sort(out.begin(), out.end());
			return;
		}
	}
	out = p.kutular;
	std::sort(out.begin(), out.end());
}

/* Caller holds kur_m. The scene first, then the generation's mesh references:
a mesh no other generation or the mirror holds goes with them. */
static void tga_scene_nesil_sil_kilitli(tga_scene_nesil* n) {
	if (!n) return;
	if (n->scene) iplSceneRelease(&n->scene);
	for (size_t i = 0; i < n->meshes.size(); i++) iplStaticMeshRelease(&n->meshes[i]);
	delete n;
	g_tga_scene_canli.fetch_sub(1, std::memory_order_relaxed);
}
/* Any thread: a generation nothing can trace any more. */
static void tga_scene_nesil_sil(tga_scene_nesil* n) {
	if (!n) return;
	std::lock_guard<std::mutex> l(g_tga_scene_kur_m);
	tga_scene_nesil_sil_kilitli(n);
}

static void tga_scene_dokun(int id, tga_scene_ayna_kutu& b) {
	if (b.dokundu) return;
	b.dokundu = true;
	g_tga_scene_dokunulan.push_back(id);
}

/* One build: takes the queue, applies it to the mirror, works out the
members of every chunk that may have changed for request q, rebuilds the
chunks whose members or their geometry changed and, when anything did,
publishes a new generation. Runs on the worker in real time and inline
offline; needs a live context (the worker is joined before the context goes,
tga_phonon_shutdown). */
static void tga_scene_insa(const tga_scene_istek& q) {
	std::lock_guard<std::mutex> kl(g_tga_scene_kur_m);
	if (!tga_phonon_ready()) return;
	const auto t0 = std::chrono::steady_clock::now();
	tga_scene_kuyruk& ops = g_tga_scene_kur_islem;
	std::vector<tga_scene_kutu_haritasi> cop;
	{
		std::lock_guard<std::mutex> l(g_tga_scene_mutex);
		ops.swap(g_tga_scene_islemler);
		cop.swap(g_tga_scene_cop);
		g_tga_scene_kirli.store(false, std::memory_order_release);
	}
	/* The definitions a reset dropped are freed here, off the game thread. */
	cop.clear();
	if (!g_tga_scene_fabrika) {
		IPLSceneSettings ss{};
		ss.type = IPL_SCENETYPE_DEFAULT;
		if (iplSceneCreate(g_tga_ipl, &ss, &g_tga_scene_fabrika) != IPL_STATUS_SUCCESS) g_tga_scene_fabrika = nullptr;
	}
	/* A new chunk side re-sorts every box into new chunks; a new centre or
	radius works every chunk's members out again. */
	const bool parcala = !g_tga_scene_kur_istek_var || q.parca != g_tga_scene_kur_istek.parca;
	const bool merkez = parcala || q.r != g_tga_scene_kur_istek.r
		|| (q.r > 0.0f && (q.x != g_tga_scene_kur_istek.x || q.y != g_tga_scene_kur_istek.y || q.z != g_tga_scene_kur_istek.z));
	if (parcala) {
		for (auto& kv : g_tga_scene_parcalar) tga_scene_parca_birak(kv.second);
		g_tga_scene_parcalar.clear();
		g_tga_scene_kirli_parca.clear();
		for (auto& kv : g_tga_scene_ayna) kv.second.yerlesik = false;
		/* Every chunk mesh just went: the next generation must be published
		even if it comes out empty. */
		if (!g_tga_scene_ayna.empty()) g_tga_scene_yayinla = true;
	}
	if (merkez && g_tga_scene_kur_istek_var) g_tga_scene_merkez_n.fetch_add(1, std::memory_order_relaxed);
	g_tga_scene_kur_istek = q;
	g_tga_scene_kur_istek_var = true;
	bool tum = parcala, olcek = false;
	g_tga_scene_degisen_akustik.clear();
	for (size_t i = 0; i < ops.size(); i++) {
		tga_scene_islem& op = ops[i];
		if (op.tur == TGA_SCENE_EKLE) {
			auto ins = g_tga_scene_ayna.try_emplace(op.id);
			tga_scene_ayna_kutu& b = ins.first->second;
			if (ins.second || !tga_scene_tanim_esit(b.t, op.t)) {
				b.t = std::move(op.t);
				b.degisti = true;
			}
			b.var = true;
			tga_scene_dokun(op.id, b);
		} else if (op.tur == TGA_SCENE_SIL) {
			auto it = g_tga_scene_ayna.find(op.id);
			if (it == g_tga_scene_ayna.end()) continue;
			it->second.var = false;
			tga_scene_dokun(op.id, it->second);
		} else if (op.tur == TGA_SCENE_SIFIRLA) {
			/* Lazy: every box is gone unless the rest of the queue brings it back. */
			for (auto& kv : g_tga_scene_ayna) kv.second.var = false;
			tum = true;
		} else if (op.tur == TGA_SCENE_AKUSTIK) {
			auto it = g_tga_scene_ayna_akustik.find(op.t.acoustic);
			if (it != g_tga_scene_ayna_akustik.end() && tga_scene_malzeme_esit(it->second, op.m)) continue;
			g_tga_scene_ayna_akustik[op.t.acoustic] = op.m;
			g_tga_scene_degisen_akustik.push_back(op.t.acoustic);
		} else if (op.tur == TGA_SCENE_OLCEK) {
			if (op.k == g_tga_scene_ayna_olcek) continue;
			g_tga_scene_ayna_olcek = op.k;
			olcek = true;
		}
	}
	ops.clear();
	/* The mirror: a box that is gone leaves its chunk, a new or changed one
	moves into the chunk of its definition (its old and new chunk are both
	marked), an unchanged one stays where it is. */
	auto coz = [&](int id, tga_scene_ayna_kutu& b) -> bool {
		b.dokundu = false;
		if (!b.var) {
			tga_scene_parcadan_cikar(id, b);
			return false;
		}
		if (b.degisti || !b.yerlesik) {
			if (b.degisti) b.yeni_tanim = true;
			tga_scene_parcadan_cikar(id, b);
			tga_scene_parcaya_koy(id, b, q.parca);
		}
		return true;
	};
	if (tum) {
		for (auto it = g_tga_scene_ayna.begin(); it != g_tga_scene_ayna.end();) {
			if (coz(it->first, it->second)) ++it;
			else it = g_tga_scene_ayna.erase(it);
		}
	} else {
		for (size_t i = 0; i < g_tga_scene_dokunulan.size(); i++) {
			auto it = g_tga_scene_ayna.find(g_tga_scene_dokunulan[i]);
			if (it != g_tga_scene_ayna.end() && !coz(it->first, it->second)) g_tga_scene_ayna.erase(it);
		}
	}
	g_tga_scene_dokunulan.clear();
	/* A new scale rebuilds every chunk, a redefined acoustic every chunk
	holding a box that names it. */
	if (olcek) {
		for (auto& kv : g_tga_scene_parcalar) tga_scene_parca_isaretle(kv.first, true);
	} else if (!g_tga_scene_degisen_akustik.empty()) {
		for (const auto& kv : g_tga_scene_ayna) {
			if (!kv.second.yerlesik) continue;
			for (size_t i = 0; i < g_tga_scene_degisen_akustik.size(); i++) {
				if (kv.second.t.acoustic != g_tga_scene_degisen_akustik[i]) continue;
				tga_scene_parca_isaretle(kv.second.parca, true);
				break;
			}
		}
	}
	/* The chunks: members for q, and a new mesh where the members, their
	geometry or their materials changed. A new centre visits every chunk (a
	bounds test each for most); otherwise only the marked ones. */
	bool degisti = g_tga_scene_yayinla;
	std::vector<int>& yeni = g_tga_scene_uye_tmp;
	auto isle = [&](tga_scene_parca& p) {
		if (p.kirli) {
			/* Bounds of every box in the chunk, members or not. */
			for (size_t i = 0; i < p.kutular.size(); i++) {
				const tga_scene_aabb a = tga_scene_kutu_aabb(g_tga_scene_ayna[p.kutular[i]].t);
				if (i == 0) { p.sinir = a; continue; }
				p.sinir.x0 = std::fmin(p.sinir.x0, a.x0); p.sinir.x1 = std::fmax(p.sinir.x1, a.x1);
				p.sinir.y0 = std::fmin(p.sinir.y0, a.y0); p.sinir.y1 = std::fmax(p.sinir.y1, a.y1);
				p.sinir.z0 = std::fmin(p.sinir.z0, a.z0); p.sinir.z1 = std::fmax(p.sinir.z1, a.z1);
			}
		}
		tga_scene_parca_uyeler(p, q, yeni);
		bool yap = p.zorla || yeni != p.uyeler;
		/* Same members: rebuilt only when one of them changed shape. */
		for (size_t i = 0; !yap && p.kirli && i < yeni.size(); i++)
			if (g_tga_scene_ayna[yeni[i]].yeni_tanim) yap = true;
		if (p.kirli)
			for (size_t i = 0; i < p.kutular.size(); i++) g_tga_scene_ayna[p.kutular[i]].yeni_tanim = false;
		p.kirli = false;
		p.zorla = false;
		p.listede = false;
		if (!yap) return;
		p.uyeler.swap(yeni);
		const bool vardi = !p.meshes.empty();
		tga_scene_parca_insa(p);
		if (vardi || !p.meshes.empty()) degisti = true;
	};
	if (merkez) {
		for (auto it = g_tga_scene_parcalar.begin(); it != g_tga_scene_parcalar.end();) {
			isle(it->second);
			if (it->second.kutular.empty()) it = g_tga_scene_parcalar.erase(it);
			else ++it;
		}
	} else {
		for (size_t i = 0; i < g_tga_scene_kirli_parca.size(); i++) {
			auto it = g_tga_scene_parcalar.find(g_tga_scene_kirli_parca[i]);
			if (it == g_tga_scene_parcalar.end()) continue;
			isle(it->second);
			if (it->second.kutular.empty()) g_tga_scene_parcalar.erase(it);
		}
	}
	g_tga_scene_kirli_parca.clear();
	if (!degisti) return;
	tga_scene_nesil* n = new (std::nothrow) tga_scene_nesil();
	IPLSceneSettings ss{};
	ss.type = IPL_SCENETYPE_DEFAULT;
	if (!n || iplSceneCreate(g_tga_ipl, &ss, &n->scene) != IPL_STATUS_SUCCESS) {
		/* Retried by the next update: the mirror is right, only the
		generation is missing. */
		delete n;
		g_tga_scene_yayinla = true;
		g_tga_scene_kirli.store(true, std::memory_order_release);
		return;
	}
	g_tga_scene_yayinla = false;
	g_tga_scene_canli.fetch_add(1, std::memory_order_relaxed);
	n->k = g_tga_scene_ayna_olcek;
	/* Every chunk mesh, and the members of every chunk that has one for the
	inside-box lookup: exactly the boxes the simulators trace. (A member Steam
	Audio refused in a per-box fallback stays in the lookup; moving a source
	out of a box that is missing is harmless.) */
	for (const auto& kv : g_tga_scene_parcalar) {
		const tga_scene_parca& p = kv.second;
		if (p.meshes.empty()) continue;
		for (size_t i = 0; i < p.meshes.size(); i++) {
			iplStaticMeshAdd(p.meshes[i], n->scene);
			n->meshes.push_back(iplStaticMeshRetain(p.meshes[i]));
		}
		for (size_t i = 0; i < p.uyeler.size(); i++) tga_scene_izgara_ekle(*n, g_tga_scene_ayna[p.uyeler[i]].t);
	}
	iplSceneCommit(n->scene);
	n->no = ++g_tga_scene_no;
	/* A generation the game thread never took was never handed to a
	simulator: it goes at once. */
	tga_scene_nesil_sil_kilitli(g_tga_scene_hazir.exchange(n, std::memory_order_acq_rel));
	g_tga_scene_kur_us.store((unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
}

/* ---- RADIUS AND CHUNKS, MEASURED ----
 *
 * tg's real maps (main + 7 public maps, 5429 boxes), 16 looping reflecting
 * sounds 3-9 units around the listener, steam direct on, default hybrid
 * reflections, this machine:
 *                          reflection run   direct path/frame   door build
 *   before (no culling,    1.1-1.3 s        5-11 ms             6-9 ms
 *     one mesh per box)
 *   radius 0, chunk 16     365-440 ms       1.5-2.3 ms          5-9 ms
 *   radius 60, chunk 0     100-137 ms       0.1-0.28 ms         0.3-0.4 ms
 *   radius 60, chunk 8     95-125 ms        0.03-0.11 ms        0.26-0.5 ms
 *   radius 60, chunk 16    88-132 ms        0.03-0.18 ms        0.24-0.28 ms
 *   radius 60, chunk 32    88-124 ms        0.02-0.45 ms        0.20-0.24 ms
 * (offline and real time, master muted, agree.) At radius 60 the cube holds
 * ~145 boxes in 37 chunks of 16; a re-centre after walking 20 units builds
 * ~5 chunks in 0.35 ms on the worker; the game thread's scene work stays at
 * 0.01-0.04 ms a frame. 8, 16 and 32 trace alike here; 16 is the default: a
 * door rebuilds a smaller chunk than at 32 in a dense town, with half the
 * meshes of 8. What remains of a run at radius 60 is the simulation itself,
 * not the scene. Larger radii, chunk 16: 90 -> 125 ms, 120 -> 128 ms, 180 ->
 * 150 ms, 240 -> 175 ms, 360 -> 190-235 ms, 500 -> 215-237 ms, so a radius
 * up to ~300 stays well inside 250 ms a run on these maps. */

/* ---- C++ interface (game thread) ---- */

static uint64_t tga_scene_generation() { return g_tga_scene_gen.load(std::memory_order_acquire); }

/* The adopted generation's scene, else nullptr (the steam direct path,
tga_sim.h, traces only a committed scene). */
static IPLScene tga_scene_committed() { return g_tga_scene_cur ? g_tga_scene_cur->scene : nullptr; }

/* The scale the adopted geometry was built at; the store's before the first
generation. Source positions are scaled by it, so they always match the
geometry they are traced against. */
static float tga_scene_olcek() { return g_tga_scene_cur ? g_tga_scene_cur->k : g_tga_scene_scale; }

/* True while an edit is not yet in the adopted generation. */
static bool tga_scene_bekliyor() {
	return g_tga_scene_kirli.load(std::memory_order_acquire) || g_tga_scene_yolda.load(std::memory_order_acquire)
		|| g_tga_scene_hazir.load(std::memory_order_acquire) != nullptr;
}
static int tga_scene_generations_alive() { return g_tga_scene_canli.load(std::memory_order_relaxed); }
static unsigned int tga_scene_build_us() { return g_tga_scene_kur_us.load(std::memory_order_relaxed); }
static double tga_scene_step_us_max() { return (double)g_tga_scene_oyun_us_max.load(std::memory_order_relaxed); }
static void tga_scene_step_us_reset() { g_tga_scene_oyun_us_max.store(0, std::memory_order_relaxed); }

/* Game thread: generation n is no longer adopted or no longer the reflection
simulator's; it is freed once it is neither (`diger` is the other holder). */
static void tga_scene_birakildi(tga_scene_nesil* n, const tga_scene_nesil* diger) {
	if (n && n != diger) g_tga_scene_emekli.push_back(n);
}

/* Called from tga_phonon_shutdown before the context goes, after the
simulators and the worker are gone (tga_sim_stop). Every generation, the
mirror and the factory are released; the store stays and is queued whole, so
the next context rebuilds the same scene on its first build. */
static void tga_scene_release_phonon() {
	std::lock_guard<std::mutex> kl(g_tga_scene_kur_m);
	tga_scene_nesil_sil_kilitli(g_tga_scene_hazir.exchange(nullptr, std::memory_order_acq_rel));
	tga_scene_nesil_sil_kilitli(g_tga_scene_cur);
	g_tga_scene_cur = nullptr;
	for (size_t i = 0; i < g_tga_scene_emekli.size(); i++) tga_scene_nesil_sil_kilitli(g_tga_scene_emekli[i]);
	g_tga_scene_emekli.clear();
	for (auto& kv : g_tga_scene_parcalar) tga_scene_parca_birak(kv.second);
	g_tga_scene_parcalar.clear();
	g_tga_scene_kirli_parca.clear();
	g_tga_scene_kur_istek_var = false;
	g_tga_scene_ayna.clear();
	g_tga_scene_ayna_akustik.clear();
	g_tga_scene_ayna_olcek = 1.0f;
	g_tga_scene_kur_islem.clear();
	g_tga_scene_dokunulan.clear();
	g_tga_scene_yayinla = false;
	g_tga_scene_gonderilen_var = false;
	g_tga_scene_yolda.store(false, std::memory_order_release);
	if (g_tga_scene_fabrika) iplSceneRelease(&g_tga_scene_fabrika);
	g_tga_scene_fabrika = nullptr;
	std::lock_guard<std::mutex> l(g_tga_scene_mutex);
	g_tga_scene_cop.clear();
	tga_scene_islem_sikistir();
	/* Only boxes need a build: with none, the next context gets a scene when
	the first box arrives, not an empty one at its first update (an empty
	committed scene would build the steam direct simulator for nothing). */
	g_tga_scene_kirli.store(!g_tga_scene_boxes.empty(), std::memory_order_release);
}

/* ---- script interface ---- */

static bool tga_scene_add_acoustic(const std::string& name, float abs_low, float abs_mid, float abs_high,
	float scattering, float trans_low, float trans_mid, float trans_high) {
	if (name.empty()) return false;
	if (!tga_scene_unit(abs_low) || !tga_scene_unit(abs_mid) || !tga_scene_unit(abs_high)) return false;
	if (!tga_scene_unit(scattering)) return false;
	if (!tga_scene_unit(trans_low) || !tga_scene_unit(trans_mid) || !tga_scene_unit(trans_high)) return false;
	const IPLMaterial m = {{abs_low, abs_mid, abs_high}, scattering, {trans_low, trans_mid, trans_high}};
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	auto it = g_tga_scene_acoustics.find(name);
	if (it != g_tga_scene_acoustics.end()) {
		if (tga_scene_malzeme_esit(it->second, m)) return true;
		it->second = m;
	} else {
		g_tga_scene_acoustics.emplace(name, m);
	}
	/* New or changed values: the builder rebuilds every box that names this
	acoustic, including one built as generic while the name was unknown. */
	tga_scene_islem op;
	op.tur = TGA_SCENE_AKUSTIK;
	op.t.acoustic = name;
	op.m = m;
	tga_scene_islem_ekle(std::move(op));
	return true;
}

/* Same id replaces. An identical re-add is a no-op, so a game that re-sends
its whole map every frame costs a lookup per box and queues nothing. */
static bool tga_scene_add_box(int id, float minx, float maxx, float miny, float maxy,
	float minz, float maxz, const std::string& acoustic) {
	if (!std::isfinite(minx) || !std::isfinite(maxx) || !std::isfinite(miny) || !std::isfinite(maxy)
		|| !std::isfinite(minz) || !std::isfinite(maxz)) return false;
	if (maxx < minx || maxy < miny || maxz < minz) return false;
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	if (g_tga_scene_boxes.empty() && g_tga_scene_boxes.bucket_count() < TGA_SCENE_KOVA) g_tga_scene_boxes.reserve(TGA_SCENE_KOVA);
	auto ins = g_tga_scene_boxes.try_emplace(id);
	tga_scene_tanim& b = ins.first->second;
	if (ins.second) g_tga_scene_kutu_n.store((int)g_tga_scene_boxes.size(), std::memory_order_relaxed);
	if (!ins.second && b.minx == minx && b.maxx == maxx && b.miny == miny && b.maxy == maxy
		&& b.minz == minz && b.maxz == maxz && b.acoustic == acoustic) return true;
	b.minx = minx; b.maxx = maxx;
	b.miny = miny; b.maxy = maxy;
	b.minz = minz; b.maxz = maxz;
	b.acoustic = acoustic;
	tga_scene_islem op;
	op.tur = TGA_SCENE_EKLE;
	op.id = id;
	op.t = b;
	tga_scene_islem_ekle(std::move(op));
	return true;
}

static bool tga_scene_remove_box(int id) {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	auto it = g_tga_scene_boxes.find(id);
	if (it == g_tga_scene_boxes.end()) return false;
	g_tga_scene_boxes.erase(it);
	g_tga_scene_kutu_n.store((int)g_tga_scene_boxes.size(), std::memory_order_relaxed);
	tga_scene_islem op;
	op.tur = TGA_SCENE_SIL;
	op.id = id;
	tga_scene_islem_ekle(std::move(op));
	return true;
}

/* Removes every box and keeps the acoustics: a map change brings new walls,
not new materials. With a context the old definitions are handed to the
builder to free (thousands of nodes are a fraction of a millisecond the game
thread need not spend); the new map starts with room for as many. */
static void tga_scene_reset() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	if (g_tga_scene_boxes.empty()) return;
	const size_t n = g_tga_scene_boxes.size();
	if (tga_phonon_ready()) {
		g_tga_scene_cop.emplace_back();
		g_tga_scene_cop.back().swap(g_tga_scene_boxes);
	} else {
		g_tga_scene_boxes.clear();
	}
	g_tga_scene_boxes.reserve(n > TGA_SCENE_KOVA ? n : TGA_SCENE_KOVA);
	g_tga_scene_kutu_n.store(0, std::memory_order_relaxed);
	tga_scene_islem op;
	op.tur = TGA_SCENE_SIFIRLA;
	tga_scene_islem_ekle(std::move(op));
}

static int tga_scene_box_count() {
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	return (int)g_tga_scene_boxes.size();
}

static float tga_scene_get_scale() { return g_tga_scene_scale; }

/* Zero, negative or non-finite is ignored and the property reads back
unchanged, the same contract as mixer.bus. */
static void tga_scene_set_scale(float k) {
	if (!std::isfinite(k) || k <= 0.0f) return;
	std::lock_guard<std::mutex> lock(g_tga_scene_mutex);
	if (k == g_tga_scene_scale) return;
	g_tga_scene_scale = k;
	tga_scene_islem op;
	op.tur = TGA_SCENE_OLCEK;
	op.k = k;
	tga_scene_islem_ekle(std::move(op));
}

/* sound_scene_radius and sound_scene_chunk, game units. Negative or
non-finite is ignored and the property reads back unchanged; 0 turns the
culling off (radius) or gives every box its own mesh (chunk). The next update
hands the builder the new values (tga_scene_adim). */
static float tga_scene_get_radius() { return g_tga_scene_yaricap.load(std::memory_order_relaxed); }
static void tga_scene_set_radius(float r) {
	if (!std::isfinite(r) || r < 0.0f) return;
	g_tga_scene_yaricap.store(r, std::memory_order_relaxed);
}
static float tga_scene_get_chunk() { return g_tga_scene_parca_boy.load(std::memory_order_relaxed); }
static void tga_scene_set_chunk(float c) {
	if (!std::isfinite(c) || c < 0.0f) return;
	g_tga_scene_parca_boy.store(c, std::memory_order_relaxed);
}

/* Diagnostics (game thread): the adopted generation's meshes and boxes, the
chunk meshes built so far and the builds that re-centred. */
static int tga_scene_mesh_count() { return g_tga_scene_cur ? (int)g_tga_scene_cur->meshes.size() : 0; }
static int tga_scene_culled_box_count() { return g_tga_scene_cur ? (int)g_tga_scene_cur->kutular.size() : 0; }
static uint64_t tga_scene_chunks_built() { return g_tga_scene_parca_kurulan.load(std::memory_order_relaxed); }
static uint64_t tga_scene_recentres() { return g_tga_scene_merkez_n.load(std::memory_order_relaxed); }
