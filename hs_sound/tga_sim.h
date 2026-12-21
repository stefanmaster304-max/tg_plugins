/* The Steam Audio simulator: listener frame, reflection slots, sources on
 * demand, the reflection-effect pool and the threads.
 *
 * NOTHING UP FRONT. While sound_reflections is false nothing exists. The
 * first sound_reflections = true builds the simulator; IPLSources and
 * reflection effects are then created ON DEMAND, only for sounds that win a
 * reflection slot, and released again once they have been unused for a while
 * - legacy_sound's cost model (it builds them only for sounds the game puts
 * into an environment). Switching reflections off releases everything as
 * soon as the last tail has rung out. The cap (sound_reflection_sources) is
 * Steam Audio's maxNumSources and the number of slots; it is never
 * preallocated.
 *
 * THREE KINDS OF THREAD.
 *   game thread        tga_sim_update(), once per frame from tga_update and
 *                      once per call from tga_render: scene commit, source
 *                      creation and retirement, simulator commit, the
 *                      nearest-N selection, the effect pool, publishing each
 *                      slot's position; and the steam direct path's own
 *                      simulator (inputs, iplSimulatorRunDirect, the prime
 *                      at attach - THE STEAM DIRECT PATH below).
 *   reflection thread  tga_sim_thread_main(): reads the published slots and
 *                      the listener atomics, sets its own REFLECTIONS source
 *                      and shared inputs, then iplSimulatorRunReflections.
 *   mixer thread       each sound's DSP pushes its input into its pool entry;
 *                      the world DSP (tga_dsp.h, tga_refl_dunya) runs every
 *                      active entry, mixes their order-2 fields and decodes
 *                      once for the listener.
 * Steam Audio forbids iplSimulatorCommit and iplSimulatorSetScene while ANY
 * simulation runs, and the scene's meshes are traced inside a run. So every
 * structural change to the reflection simulator - SetScene, iplSourceAdd/
 * Remove, iplSimulatorCommit - happens on the game thread while it holds
 * g_tga_sim_gate, and the reflection thread holds the same gate for the whole
 * of each run. The scene itself is never edited under a simulator at all:
 * edits are queued, the worker builds and commits a NEW scene generation, and
 * the game thread adopts it (tga_scene.h; tga_scene_adim below). The direct
 * simulators switch to it at adoption, the reflection simulator at its next
 * gated update; a generation is freed only once neither uses it.
 *
 * REFLECTION INPUTS NEVER WAIT FOR THE GATE. Positions and owners are
 * published per slot through atomics every frame, and the reflection thread
 * hands them to Steam Audio itself right before each run (phonon.h: each
 * thread sets the inputs of its own simulation flag).
 *
 * THE GAME THREAD NEVER WAITS ON A RUN. tga_update only try_locks the gate.
 * When that fails and a commit is pending, it raises g_tga_sim_hold; the
 * reflection thread starts no run while the flag is set, so the very next
 * frame gets the gate. tga_render (offline tests only) does lock and wait,
 * which keeps an offline render deterministic about when a commit lands. The
 * thread sleeps on a condition variable while it has nothing to do.
 *
 * SLOT GENERATIONS. Every assignment or release of a slot takes a new number
 * from one monotonic counter (g_tga_slot_gen). The thread records the number
 * it saw for each slot when it set that slot's inputs and, after the run,
 * publishes it as the generation the slot's outputs belong to
 * (g_tga_slot_out). The mixer thread trusts a slot's outputs only when the two
 * are equal - a sound that gets the SAME slot back, or a reused snapshot
 * address, can never be mistaken for the previous owner.
 *
 * THE MIXER THREAD AND RELEASES. The mixer thread brackets every access to a
 * source, a pool entry or the world buffers with an enter/leave pair: it
 * counts itself in and then checks g_tga_sim_live. There are TWO counters. A
 * sound's DSP feeding its entry (tga_refl_besle) holds g_tga_sim_besle for
 * the few microseconds of one push; the world DSP holds g_tga_sim_inuse for
 * its whole frame (every entry's effect and the decode, milliseconds).
 * Whatever the game thread releases, it first unpublishes (null pointer,
 * bumped generation, a cleared entry index, or live = false), then waits for
 * the counters that can still hold it to reach zero, and only then releases.
 * Unhooking a sound from its entry - every one-shot that ends - waits on the
 * feed counter only (tga_sim_quiesce_besle), so it never waits out a world
 * frame; freeing an entry, a source or everything waits on both
 * (tga_sim_quiesce). Offline the mixer runs on the game thread itself, so the
 * counts are already zero. All of it seq_cst, so a callback that counted
 * itself in after the wait sees the unpublished state.
 *
 * WORLD FRAME: raw game coordinates times sound_scene_scale, z up, right-
 * handed, the same frame tga_scene.h builds the geometry in. Steam Audio only
 * needs the listener basis to be orthonormal and right-handed. */

#pragma once
#include <phonon.h>
/* SDL3 is the output backend only off Windows. On Windows the
 * output is WASAPI direct (core/hs_wasapi.h) and Steam Audio is
 * the spatial brain, so SDL3 is not compiled into the audio
 * path at all: no SDL init, callback, resample or event poll
 * can touch a moving listener there (2026-12-21). */
#if !defined(_WIN32)
#define HS_CORE_WITH_SDL3
#endif
#include "core/hs_core.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif
#include "tga_engine.h"
#include "tga_phonon.h"
#include "tga_scene.h"
#include "tga_space.h"

static const int TGA_SIM_SLOTS = 64;
/* The effect pool's array size: the largest cap plus half of it. The live
ceiling follows the cap (tga_refl_havuz_siniri): cap + cap / 2, so 24 entries
at the default 16 - every slot holder plus 8 still ringing out. */
static const int TGA_REFL_HAVUZ = TGA_SIM_SLOTS + TGA_SIM_SLOTS / 2;
/* Per-entry input ring, samples. A power of two, several frames deep. */
static const unsigned int TGA_REFL_HALKA = 4096;
/* Unused sources and pool entries are released after this long, seconds.
Longer than any convolution tail, so a released source is never one a tail
still convolves with (and if it were, the source generation makes that
entry fade out rather than read a released IR). Script-visible so a test
need not wait 5 s: sound_reflection_idle_release, 0.05..60. */
static std::atomic<float> g_tga_sim_bos_sure{5.0f};
static float tga_get_reflection_idle_release() { return g_tga_sim_bos_sure.load(std::memory_order_relaxed); }
static void tga_set_reflection_idle_release(float v) {
	if (!std::isfinite(v)) return;
	g_tga_sim_bos_sure.store(v < 0.05f ? 0.05f : (v > 60.0f ? 60.0f : v), std::memory_order_relaxed);
}

/* The sound that owns a registered spatialiser, so the registry can re-read
its route (tga_sound.h): a bus or mixer change after play() moves the sound
and must move its reflections with it. */
struct tga_sound;
static int tga_sound_kok_bus(const tga_sound* s);
/* Bumped by every routing change (a sound's bus or mixer, a mixer's bus or
parent); the registry re-reads every sound's root bus when it moves. */
static unsigned int g_tga_yol_nesil = 0;
static unsigned int g_tga_yol_gorulen = 0;
static void tga_yol_degisti() { g_tga_yol_nesil++; }

struct tga_sim_entry {
	std::shared_ptr<tga_space_snapshot> space;
	/* The channel the spatialiser sits on. FMOD channel handles are checked
	handles, so a dead one answers with an error rather than crashing. */
	HS_CHANNEL* ch = nullptr;
	/* Valid while registered: a sound leaves the registry (stop, close,
	engine shutdown) before it can be deleted. */
	const tga_sound* ses = nullptr;
	int slot = -1;
	float d2 = 0.0f;
	/* The steam direct path's source for this sound (game thread only), and
	whether its inputs currently ask for a direct simulation. */
	IPLSource dsrc = nullptr;
	bool dsrc_on = false;
	bool d_ister = false;
	/* The last direct simulation of this sound: the position it was made at
	and the global stamp (listener pose, scene, settings) it was made under.
	While both are unchanged its published values still hold and it is not
	re-simulated (tga_dsim_update). d_simule: simulated this frame. */
	bool d_gecerli = false;
	bool d_simule = false;
	float d_x = 0.0f, d_y = 0.0f, d_z = 0.0f;
	uint64_t d_damga = 0;
};

/* ---- the reflection-effect pool ----
 *
 * One entry per reflecting sound, created on the game thread when a sound
 * first needs one and kept for reuse. The sound's DSP writes (L+R)/2 of its
 * input into the ring; the world DSP reads it, runs the entry's effect with
 * the sound's simulated reflections and keeps running it after the sound is
 * gone (sahipsiz) until the tail has rung out, then hands the entry back
 * (durum 2). So a one-shot's reflections outlive its channel. */
struct tga_refl_giris {
	IPLReflectionEffect fx = nullptr;
	IPLAudioBuffer in{};
	IPLAudioBuffer amb{};
	int ir_boy = 0;
	float halka[TGA_REFL_HALKA];
	std::atomic<unsigned int> yaz{0};
	std::atomic<unsigned int> oku{0};
	/* 0 free (game thread owns it), 1 active (the world DSP runs it),
	2 rung out (the world DSP hands it back). */
	std::atomic<int> durum{0};
	/* The sound has let go (slot lost, stopped, ended): its input ramps out
	over 25 ms. The sound keeps feeding the entry during that ramp - cutting
	the input first and ramping silence afterwards was a click on every
	switch-off - and the world DSP raises kesildi once the ramp is done, after
	which the game thread unhooks the sound. */
	std::atomic<bool> sahipsiz{false};
	std::atomic<bool> kesildi{false};
	/* The sound is out of range: its input ramps out. */
	std::atomic<bool> sessiz{false};
	/* Evicted: the pool is at its ceiling and a slot holder needs an entry,
	so this ring-out (the oldest) fades out over 25 ms and is handed back. */
	std::atomic<bool> atil{false};
	/* No input since the effect was made or last reset. Taking an entry
	resets it only when this is false: a reset of a long convolution was
	MEASURED at up to 1.4 ms on the game thread, and the usual way back - rung
	out - already reset it on the mixer thread. */
	std::atomic<bool> temiz{true};
	/* Game thread: when the sound let go, to find the oldest ring-out. */
	std::chrono::steady_clock::time_point sahipsiz_zaman;
	std::atomic<tga_space_snapshot*> sp{nullptr};
	/* Game thread: keeps the snapshot alive while the world DSP reads it. */
	std::shared_ptr<tga_space_snapshot> space;
	std::chrono::steady_clock::time_point bos_zaman;
	/* World DSP only. */
	bool basladi = false;
	float kazanc = 0.0f;
	float solma = 1.0f;
	int bitis = 0;
	bool son_var = false;
	IPLReflectionEffectParams son{};
	int son_slot = -1;
	unsigned int son_nesil = 0;
	/* Samples since the input ramp reached 0. */
	int sessiz_ornek = 0;
	/* The bus gain the world DSP applied to the last frame (-1: none yet).
	The bus itself is read from the sound's snapshot every frame, so a route
	change after play() reaches the reflections too. */
	float bus_g = -1.0f;
};

static IPLSimulator g_tga_sim = nullptr;
/* Sources, created on demand per slot. Atomic: the mixer thread reads them.
g_tga_src_nesil[slot] is bumped whenever a slot's source is released, so an
IR the world DSP kept from it is known to be gone. */
static std::atomic<IPLSource> g_tga_sim_src[TGA_SIM_SLOTS];
static std::atomic<unsigned int> g_tga_src_nesil[TGA_SIM_SLOTS];
/* Game thread, under the gate. bekle: added, waiting for a commit. ekli: in
the simulator's committed set, so inputs may be given to it and its outputs
mean something. The reflection thread reads ekli under the same gate. */
static bool g_tga_src_bekle[TGA_SIM_SLOTS] = {};
static bool g_tga_src_ekli[TGA_SIM_SLOTS] = {};
static std::chrono::steady_clock::time_point g_tga_src_bos[TGA_SIM_SLOTS];
static std::vector<IPLSource> g_tga_src_birak;
/* Per slot, published by the game thread for the reflection thread: position
in game units (scaled by the thread), whether an owner holds it, and the
generation of its current assignment. Position first, generation last
(release), so a thread that reads the generation (acquire) sees at least
that assignment's position. */
static std::atomic<float> g_tga_slot_x[TGA_SIM_SLOTS];
static std::atomic<float> g_tga_slot_y[TGA_SIM_SLOTS];
static std::atomic<float> g_tga_slot_z[TGA_SIM_SLOTS];
static std::atomic<bool> g_tga_slot_on[TGA_SIM_SLOTS];
static std::atomic<uint64_t> g_tga_slot_gen[TGA_SIM_SLOTS];
/* The generation the slot's simulated outputs belong to (reflection thread). */
static std::atomic<uint64_t> g_tga_slot_out[TGA_SIM_SLOTS];
/* Game thread: the monotonic generation counter and who holds each slot. */
static uint64_t g_tga_slot_next = 0;
static tga_space_snapshot* g_tga_sim_owner[TGA_SIM_SLOTS] = {};
static std::vector<tga_sim_entry> g_tga_sim_reg;
static std::vector<int> g_tga_sim_order;
static int g_tga_sim_count = 0;

static std::atomic<tga_refl_giris*> g_tga_havuz[TGA_REFL_HAVUZ];
static std::vector<int> g_tga_havuz_bos;
/* Entries handed to sounds and not yet back. The world DSP reads it to know
whether it has anything to do. */
static std::atomic<int> g_tga_havuz_aktif{0};
/* REFLECTIONS FOLLOW THE BUSES. The world DSP sits on the diegetic bus, so
the diegetic fader already scales the reflections; the child buses (world,
ambience, voice) do not, because the reflections never pass through them.
tga_bus_uygula (tga_dsp.h) publishes each bus's volume x duck here whenever
it writes it to FMOD - every step of a duck ramp included - and the world DSP
scales each entry by its sound's bus, ramped across the frame. */
static const int TGA_REFL_BUS_MAX = 16;
static std::atomic<float> g_tga_refl_bus_kazanc[TGA_REFL_BUS_MAX];
struct tga_refl_bus_baslat {
	tga_refl_bus_baslat() { for (int i = 0; i < TGA_REFL_BUS_MAX; i++) g_tga_refl_bus_kazanc[i].store(1.0f); }
};
static tga_refl_bus_baslat g_tga_refl_bus_baslat;
static inline float tga_refl_bus_kazanci(int bus) {
	/* 0 is the diegetic bus itself, whose fader is downstream of the world
	DSP already. */
	if (bus <= 0 || bus >= TGA_REFL_BUS_MAX) return 1.0f;
	return g_tga_refl_bus_kazanc[bus].load(std::memory_order_relaxed);
}
/* World-level objects, built with the simulator: the convolution mixer (when
used), one decode effect and the frame buffers. */
static IPLReflectionMixer g_tga_refl_mixer = nullptr;
static IPLAmbisonicsDecodeEffect g_tga_refl_dec = nullptr;
static IPLAudioBuffer g_tga_refl_toplam{};
static IPLAudioBuffer g_tga_refl_karisim{};
static IPLAudioBuffer g_tga_refl_cikis{};

static std::mutex g_tga_sim_gate;
static std::mutex g_tga_sim_cv_m;
static std::condition_variable g_tga_sim_cv;
static std::atomic<bool> g_tga_sim_hold{false};
static std::atomic<bool> g_tga_sim_quit{false};
/* Set once SetScene and a simulator commit have happened. */
static std::atomic<bool> g_tga_sim_ready{false};
static std::atomic<bool> g_tga_sim_live{false};
static std::atomic<int> g_tga_sim_inuse{0};
/* The feed's own counter; see THE MIXER THREAD AND RELEASES above. */
static std::atomic<int> g_tga_sim_besle{0};
/* Bumped by every build, so the world DSP resets its state for a new pool. */
static std::atomic<unsigned int> g_tga_sim_epoch{0};
/* A teardown asks the world DSP to fade its output out first (real-time
engines only; offline the mixer does not run while the game thread waits). */
static std::atomic<bool> g_tga_refl_sondur{false};
static std::atomic<bool> g_tga_refl_sondu{false};
/* Whether the world DSP is producing output (it clears this once silent). */
static std::atomic<bool> g_tga_refl_dunya_aktif{false};
/* Completed reflection runs. Monotonic across engine restarts. */
static std::atomic<uint64_t> g_tga_sim_runs{0};
static std::atomic<unsigned int> g_tga_sim_run_us{0};
static unsigned int tga_sim_reflection_run_us() { return g_tga_sim_run_us.load(std::memory_order_relaxed); }
static std::thread g_tga_sim_thread;
/* The scene generation the reflection simulator was last committed with
(game thread, under the gate); the reflection thread traces only this one. */
static tga_scene_nesil* g_tga_sim_nesil = nullptr;
static bool g_tga_sim_needs_commit = false;
static std::atomic<float> g_tga_sim_scale{1.0f};

static std::atomic<bool> g_tga_reflections{false};
static std::atomic<float> g_tga_reflection_gain{1.0f};

/* ---- the reflection settings ----
 *
 * MEASURED, not taken from the plan; the comparison of the ways of rendering
 * (convolution per sound, convolution through a mixer, hybrid, parametric)
 * at 1..64 reflecting sounds is in the Task 3 follow-up report. In short, on
 * this machine, per reflecting sound at 1.0 s:
 *   convolution  ~17 MB, ~6 ms of simulation, ~0.9 ms of mixer per block
 *                (the mixer object saves almost nothing)
 *   hybrid       ~15 MB, ~10 ms, ~0.25 ms - the simulator keeps a full-length
 *                IR per source even for hybrid
 *   parametric   ~0.7 MB, ~2 ms, ~0.09 ms - but no direction at all, and a
 *                tail even with no geometry (39_yansima (b) and (d) fail)
 * Memory and simulation scale with the duration; the tail does too, even
 * for parametric (its reverb times come from a duration-long energy field).
 * DEFAULT (the user's ruling): hybrid, 1.0 s with a 0.15 s convolution part,
 * at most 16 reflecting sounds - every 39_yansima check passes; at the cap the
 * numbers are in the Task 3 report (~160 ms a run, ~4 ms of mixer per 10.7 ms
 * block, ~240 MB). Caves wanting a
 * longer tail raise the duration (memory and simulation grow with it) or use
 * parametric.
 * TYPE: 0 convolution, 1 parametric, 2 hybrid (Steam Audio's enum).
 * All are script properties so the values can be tuned by ear. Out-of-range
 * values are clamped; every setting except bounces rebuilds the simulator. */
static std::atomic<int> g_tga_refl_type{2};
static std::atomic<int> g_tga_refl_rays{1024};
static std::atomic<int> g_tga_refl_bounces{16};
static std::atomic<float> g_tga_refl_duration{1.0f};
static std::atomic<float> g_tga_refl_hybrid{0.15f};
static std::atomic<bool> g_tga_refl_mixer_on{true};
static std::atomic<int> g_tga_refl_sources{16};
/* What the live simulator was built with; the threads read only these. */
static std::atomic<int> g_tga_sim_built_type{2};
static std::atomic<int> g_tga_sim_built_rays{0};
static std::atomic<float> g_tga_sim_built_duration{0.0f};
static std::atomic<float> g_tga_sim_built_hybrid{0.0f};
static std::atomic<int> g_tga_sim_cap{0};

/* ---- REAL TIME ----
 *
 * MEASURED LIVE (an Intel N100, four cores, the F5 menu's cycle with 16
 * looping sounds in a brick room, master muted), before this section:
 *   setter (convolution 0.5..2 s)  72..360 ms on the game thread: the 25 ms
 *                                  output fade waited out (up to 89 ms with a
 *                                  slow mixer), the join on the reflection
 *                                  run in progress (up to 170 ms), freeing
 *                                  the old objects (20..40 ms), the build
 *   the next tga_update            57..298 ms: sixteen sources (~12 ms each at
 *                                  2 s) and effects (~4.5 ms) created inline
 *   world DSP per 10.7 ms block    6.3 / 13.1 / 21.8 / 32.5 ms at 0.5 / 1 /
 *                                  1.5 / 2 s - about 0.9 ms per reflecting
 *                                  sound and second of IR; the mixer fell to
 *                                  72 / 44 / 30 blocks a second: crackle
 * Steady game frames were no worse than with reflections off once the
 * transients were gone; the stutter and the ping were the transients.
 *
 * So a real-time engine (tga_sim_async) gets three guarantees:
 *   1. A SETTER NEVER BLOCKS. It records the change; tga_sim_update drives a
 *      rebuild across frames (tga_sim_yk_adim) and the heavy work - building
 *      the simulator and the first sources and effects, freeing the old ones
 *      - runs on a worker thread (tga_isci). Sources and effects a new
 *      reflecting sound needs later come from the worker too (spares); until
 *      they arrive the sound simply has no reflections yet.
 *   2. THE WORLD DSP KEEPS A BUDGET, sound_reflection_budget of a block
 *      (0.75: 0.6 MEASURED capping the default hybrid to 13 of 16 under
 *      load, at 0.3..0.5 ms a sound; 8 ms of a 10.7 ms block still leaves
 *      the rest of the mix its room). It measures its own cost per entry it
 *      runs; the game thread
 *      turns that into the number of entries that fit (g_tga_butce_n) and
 *      caps the reflecting sounds (nearest first) and the ring-outs by it.
 *   3. THE SIMULATION YIELDS. The reflection thread, the worker and Steam
 *      Audio's own simulation threads run below normal priority.
 * The offline engine keeps the synchronous paths: its mixer runs on the game
 * thread with no deadline, and every earlier test relies on a setter having
 * taken effect when it returns. tga_reflection_realtime_paths(true) runs the
 * real-time paths offline anyway, for the tests of these guarantees. */
static std::atomic<bool> g_tga_rt_zorla{false};
static bool tga_sim_async() { return !g_tga_nrt || g_tga_rt_zorla.load(std::memory_order_relaxed); }
static void tga_reflection_realtime_paths(bool v) { g_tga_rt_zorla.store(v, std::memory_order_relaxed); }

/* Game thread: the longest reflection update since the last reset, us. */
static std::atomic<unsigned int> g_tga_refl_guncel_us_max{0};

/* The rebuild state (game thread). 0 none, 1 stopping the run and fading
the output, 2 waiting for the mixer to let go, 3 building on the worker. */
static int g_tga_yk_evre = 0;
static std::chrono::steady_clock::time_point g_tga_yk_t0;
/* Bumped by every setting that needs a new simulator; the live one was built
from g_tga_kurulan_nesil, and a failed build is not retried until the
settings change again. */
static std::atomic<unsigned int> g_tga_ayar_nesil{1};
static unsigned int g_tga_kurulan_nesil = 0;
static unsigned int g_tga_basarisiz_nesil = 0;
/* Set by the reflection thread as it ends, so the join never waits. */
static std::atomic<bool> g_tga_sim_thread_bitti{false};

/* ---- the budget ---- */
static std::atomic<float> g_tga_refl_butce{0.75f};
static float tga_get_reflection_budget() { return g_tga_refl_butce.load(std::memory_order_relaxed); }
static void tga_set_reflection_budget(float v) {
	if (!std::isfinite(v)) return;
	g_tga_refl_butce.store(v < 0.05f ? 0.05f : (v > 0.95f ? 0.95f : v), std::memory_order_relaxed);
}
/* Published by the world DSP: its smoothed cost per entry it ran, ns, the
epoch that average belongs to and how many frames it holds. */
static std::atomic<float> g_tga_refl_giris_ns{0.0f};
static std::atomic<unsigned int> g_tga_refl_giris_devir{~0u};
static std::atomic<unsigned int> g_tga_refl_giris_ornek{0};
/* Game thread. ns per IR sample per entry, learned from the last measured
build and used to size a new one before it has run; the start is the
measured N100 hybrid figure (~0.3 ms for 7200 samples), which overestimates
convolution (~20 ns), so a first guess errs on the safe side. */
static float g_tga_butce_ns_ornek = 40.0f;
static int g_tga_butce_n = 0;
static std::chrono::steady_clock::time_point g_tga_butce_artis;
static std::atomic<int> g_tga_butce_n_pub{-1};
static int tga_reflection_budget_sources() { return g_tga_butce_n_pub.load(std::memory_order_relaxed); }
/* Diagnostic: the world DSP's measured cost per entry, us (0 before any). */
static double tga_reflection_entry_us() { return (double)g_tga_refl_giris_ns.load(std::memory_order_relaxed) / 1000.0; }
static double tga_refl_blok_ns() {
	const int rate = tga_phonon_sample_rate();
	return rate > 0 ? 1e9 * (double)tga_phonon_frame_size() / (double)rate : 0.0;
}
static double tga_reflection_budget_us() {
	return (double)g_tga_refl_butce.load(std::memory_order_relaxed) * tga_refl_blok_ns() / 1000.0;
}
/* How many entries of `per_ns` each fit the budget, 1..TGA_REFL_HAVUZ. */
static int tga_refl_butce_hesap(double per_ns) {
	if (!(per_ns > 0.0)) return TGA_REFL_HAVUZ;
	const double n = (double)g_tga_refl_butce.load(std::memory_order_relaxed) * tga_refl_blok_ns() / per_ns;
	if (!(n >= 1.0)) return 1;
	return n >= (double)TGA_REFL_HAVUZ ? TGA_REFL_HAVUZ : (int)n;
}
static double tga_refl_giris_tahmin(int ir) {
	const int f = tga_phonon_frame_size();
	return (double)g_tga_butce_ns_ornek * (double)(ir > f ? ir : f);
}

/* ---- thread priority ---- */
static void tga_thread_dusuk() {
#ifdef _WIN32
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}
#ifdef _WIN32
static void tga_thread_kimlikleri(std::vector<DWORD>& v) {
	v.clear();
	HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (h == INVALID_HANDLE_VALUE) return;
	const DWORD pid = GetCurrentProcessId();
	THREADENTRY32 te{};
	te.dwSize = sizeof(te);
	if (Thread32First(h, &te)) {
		do { if (te.th32OwnerProcessID == pid) v.push_back(te.th32ThreadID); } while (Thread32Next(h, &te));
	}
	CloseHandle(h);
}
/* Steam Audio starts its simulation threads inside iplSimulatorCreate and
offers no priority setting: the threads that appeared across the call are
those, and they go below normal like the reflection thread. */
static void tga_yeni_threadler_dusuk(const std::vector<DWORD>& once) {
	std::vector<DWORD> sonra;
	tga_thread_kimlikleri(sonra);
	for (size_t i = 0; i < sonra.size(); i++) {
		if (std::find(once.begin(), once.end(), sonra[i]) != once.end()) continue;
		HANDLE t = OpenThread(THREAD_SET_LIMITED_INFORMATION, false, sonra[i]);
		if (!t) continue;
		SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
		CloseHandle(t);
	}
}
#endif

/* ---- the worker ----
 *
 * One thread, one FIFO queue, started on first use and joined by the engine
 * shutdown after it has run everything queued. FIFO is what the release
 * order rests on: a spare made for a simulator is queued before that
 * simulator's release, so it is freed before it. */
static std::thread g_tga_isci;
static std::mutex g_tga_isci_m;
static std::condition_variable g_tga_isci_cv;
static std::deque<std::function<void()>> g_tga_isci_kuyruk;
static bool g_tga_isci_dur = false;

static void tga_isci_main() {
	tga_thread_dusuk();
	for (;;) {
		std::function<void()> is;
		{
			std::unique_lock<std::mutex> l(g_tga_isci_m);
			g_tga_isci_cv.wait(l, [] { return g_tga_isci_dur || !g_tga_isci_kuyruk.empty(); });
			if (g_tga_isci_kuyruk.empty()) return;
			is = std::move(g_tga_isci_kuyruk.front());
			g_tga_isci_kuyruk.pop_front();
		}
		is();
	}
}
/* Queues a job; a thread that cannot be started runs it here instead. */
static void tga_isci_ekle(std::function<void()> is) {
	bool satirda = false;
	{
		std::lock_guard<std::mutex> l(g_tga_isci_m);
		if (!g_tga_isci.joinable()) {
			g_tga_isci_dur = false;
			try { g_tga_isci = std::thread(tga_isci_main); } catch (...) { satirda = true; }
		}
		if (!satirda) g_tga_isci_kuyruk.push_back(std::move(is));
	}
	if (satirda) { is(); return; }
	g_tga_isci_cv.notify_one();
}
/* Runs everything queued, then ends the thread. */
static void tga_isci_bitir() {
	{
		std::lock_guard<std::mutex> l(g_tga_isci_m);
		g_tga_isci_dur = true;
	}
	g_tga_isci_cv.notify_all();
	if (g_tga_isci.joinable()) g_tga_isci.join();
	g_tga_isci_dur = false;
}

/* ---- listener frame ---- */

/* The listener basis in the world frame, for rotation `rot`: ahead =
(sin rot, cos rot, 0), up = (0, 0, 1), right = ahead x up = (cos rot,
-sin rot, 0). It ROTATES - legacy kept right = {1,0,0}, which is orthogonal
to ahead only at rot 0 and puts every reflection on the wrong side once the
player turns. A non-finite rotation is read as 0 rather than producing a NaN
basis, which would poison the simulation. */
static void tga_listener_frame(float rot, float& rx, float& ry, float& rz, float& ax, float& ay, float& az) {
	if (!std::isfinite(rot)) rot = 0.0f;
	const float s = sinf(rot), c = cosf(rot);
	ax = s; ay = c; az = 0.0f;
	rx = c; ry = -s; rz = 0.0f;
}

/* Diagnostic: unit lengths, right . ahead == 0 and right == ahead x up, each
within 1e-5. */
static bool tga_listener_frame_check(float rot) {
	float rx, ry, rz, ax, ay, az;
	tga_listener_frame(rot, rx, ry, rz, ax, ay, az);
	const double e = 1e-5;
	const double lr = std::sqrt((double)rx * rx + (double)ry * ry + (double)rz * rz);
	const double la = std::sqrt((double)ax * ax + (double)ay * ay + (double)az * az);
	const double dot = (double)rx * ax + (double)ry * ay + (double)rz * az;
	/* ahead x up with up = (0, 0, 1). */
	const double cx = (double)ay, cy = -(double)ax, cz = 0.0;
	return std::fabs(lr - 1.0) < e && std::fabs(la - 1.0) < e && std::fabs(dot) < e
		&& std::fabs(cx - rx) < e && std::fabs(cy - ry) < e && std::fabs(cz - rz) < e;
}

static IPLCoordinateSpace3 tga_sim_listener_space(float k) {
	IPLCoordinateSpace3 cs{};
	float rx, ry, rz, ax, ay, az;
	tga_listener_frame(g_tga_lrot.load(std::memory_order_relaxed), rx, ry, rz, ax, ay, az);
	cs.right = IPLVector3{rx, ry, rz};
	cs.up = IPLVector3{0.0f, 0.0f, 1.0f};
	cs.ahead = IPLVector3{ax, ay, az};
	float x = g_tga_lx.load(std::memory_order_relaxed);
	float y = g_tga_ly.load(std::memory_order_relaxed);
	float z = g_tga_lz.load(std::memory_order_relaxed);
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) x = y = z = 0.0f;
	cs.origin = IPLVector3{x * k, y * k, z * k};
	return cs;
}

/* ---- the condition variable ---- */

/* Called after any change to what the thread waits for. Taking the mutex
before notifying closes the window in which the thread has checked the
predicate but not yet slept. */
static void tga_sim_wake() {
	{ std::lock_guard<std::mutex> l(g_tga_sim_cv_m); }
	g_tga_sim_cv.notify_all();
}

/* ---- mixer-thread access ---- */

static inline bool tga_sim_enter() {
	g_tga_sim_inuse.fetch_add(1, std::memory_order_seq_cst);
	if (!g_tga_sim_live.load(std::memory_order_seq_cst)) {
		g_tga_sim_inuse.fetch_sub(1, std::memory_order_seq_cst);
		return false;
	}
	return true;
}
static inline void tga_sim_leave() { g_tga_sim_inuse.fetch_sub(1, std::memory_order_seq_cst); }
/* The same for a sound's DSP pushing one block into its entry. */
static inline bool tga_sim_besle_enter() {
	g_tga_sim_besle.fetch_add(1, std::memory_order_seq_cst);
	if (!g_tga_sim_live.load(std::memory_order_seq_cst)) {
		g_tga_sim_besle.fetch_sub(1, std::memory_order_seq_cst);
		return false;
	}
	return true;
}
static inline void tga_sim_besle_leave() { g_tga_sim_besle.fetch_sub(1, std::memory_order_seq_cst); }

/* Game thread: after unhooking a sound from its entry, wait for a feed that
might still be pushing into it - microseconds, never a world frame. */
static void tga_sim_quiesce_besle() {
	while (g_tga_sim_besle.load(std::memory_order_seq_cst) != 0) std::this_thread::yield();
}
/* Game thread: after unpublishing an entry, a source or everything, wait for
every mixer callback that might still hold it. */
static void tga_sim_quiesce() {
	while (g_tga_sim_inuse.load(std::memory_order_seq_cst) != 0) std::this_thread::yield();
	tga_sim_quiesce_besle();
}

/* Between tga_sim_enter and tga_sim_leave only. The slot's reflection
parameters, when its outputs belong to its current assignment. */
static inline bool tga_sim_slot_params(int slot, IPLReflectionEffectParams& p) {
	if (slot < 0 || slot >= TGA_SIM_SLOTS) return false;
	IPLSource src = g_tga_sim_src[slot].load(std::memory_order_seq_cst);
	if (!src) return false;
	const uint64_t g = g_tga_slot_gen[slot].load(std::memory_order_acquire);
	if (g == 0 || g_tga_slot_out[slot].load(std::memory_order_acquire) != g) return false;
	IPLSimulationOutputs o{};
	iplSourceGetOutputs(src, IPL_SIMULATIONFLAGS_REFLECTIONS, &o);
	p = o.reflections;
	return true;
}

/* Diagnostic (game thread): the sound holds a slot and a run has covered its
current assignment. */
static bool tga_sim_slot_ready(const tga_space_snapshot* sp) {
	if (!sp || !g_tga_sim) return false;
	const int slot = sp->refl_slot.load(std::memory_order_relaxed);
	if (slot < 0 || slot >= TGA_SIM_SLOTS) return false;
	if (!g_tga_sim_src[slot].load(std::memory_order_relaxed)) return false;
	const uint64_t g = g_tga_slot_gen[slot].load(std::memory_order_acquire);
	return g != 0 && g_tga_slot_out[slot].load(std::memory_order_acquire) == g;
}

/* ---- script settings ---- */

static void tga_sim_build();
static void tga_sim_rebuild();

/* A setting that needs a new simulator changed. Offline it rebuilds here;
in real time tga_sim_update notices the new generation and rebuilds across
frames (REAL TIME). */
static void tga_sim_ayar_degisti() {
	g_tga_ayar_nesil.fetch_add(1, std::memory_order_relaxed);
	if (!tga_sim_async()) tga_sim_rebuild();
}

static bool tga_get_reflections() { return g_tga_reflections.load(std::memory_order_relaxed); }
/* true builds the simulator if the engine is up (in real time the next
update starts that build on the worker); engine init builds it otherwise.
false lets tga_sim_update release everything once the tails have rung out. */
static void tga_set_reflections(bool v) {
	g_tga_reflections.store(v, std::memory_order_relaxed);
	if (v && !g_tga_sim && tga_phonon_ready() && !tga_sim_async()) tga_sim_build();
	tga_sim_wake();
}
static float tga_get_reflection_gain() { return g_tga_reflection_gain.load(std::memory_order_relaxed); }
/* Negative or non-finite is ignored, the same contract as sound_scene_scale. */
static void tga_set_reflection_gain(float g) {
	if (!std::isfinite(g) || g < 0.0f) return;
	g_tga_reflection_gain.store(g, std::memory_order_relaxed);
}

static int tga_get_reflection_type() { return g_tga_refl_type.load(std::memory_order_relaxed); }
static void tga_set_reflection_type(int v) {
	v = v < 0 ? 0 : (v > 2 ? 2 : v);
	if (g_tga_refl_type.exchange(v) != v) tga_sim_ayar_degisti();
}
static int tga_get_reflection_rays() { return g_tga_refl_rays.load(std::memory_order_relaxed); }
static void tga_set_reflection_rays(int v) {
	v = v < 64 ? 64 : (v > 8192 ? 8192 : v);
	if (g_tga_refl_rays.exchange(v) != v) tga_sim_ayar_degisti();
}
static int tga_get_reflection_bounces() { return g_tga_refl_bounces.load(std::memory_order_relaxed); }
static void tga_set_reflection_bounces(int v) {
	g_tga_refl_bounces.store(v < 1 ? 1 : (v > 64 ? 64 : v), std::memory_order_relaxed);
}
static float tga_get_reflection_duration() { return g_tga_refl_duration.load(std::memory_order_relaxed); }
static void tga_set_reflection_duration(float v) {
	if (!std::isfinite(v)) return;
	v = v < 0.1f ? 0.1f : (v > 2.0f ? 2.0f : v);
	if (g_tga_refl_duration.exchange(v) != v) tga_sim_ayar_degisti();
}
static float tga_get_reflection_hybrid_time() { return g_tga_refl_hybrid.load(std::memory_order_relaxed); }
static void tga_set_reflection_hybrid_time(float v) {
	if (!std::isfinite(v)) return;
	v = v < 0.05f ? 0.05f : (v > 1.0f ? 1.0f : v);
	if (g_tga_refl_hybrid.exchange(v) != v) tga_sim_ayar_degisti();
}
static bool tga_get_reflection_mixer() { return g_tga_refl_mixer_on.load(std::memory_order_relaxed); }
static void tga_set_reflection_mixer(bool v) {
	if (g_tga_refl_mixer_on.exchange(v) != v) tga_sim_ayar_degisti();
}
static int tga_get_reflection_sources() { return g_tga_refl_sources.load(std::memory_order_relaxed); }
static void tga_set_reflection_sources(int v) {
	v = v < 1 ? 1 : (v > TGA_SIM_SLOTS ? TGA_SIM_SLOTS : v);
	if (g_tga_refl_sources.exchange(v) != v) tga_sim_ayar_degisti();
}

static int tga_reflection_built_type() { return g_tga_sim_built_type.load(std::memory_order_relaxed); }
static float tga_reflection_built_duration() { return g_tga_sim_built_duration.load(std::memory_order_relaxed); }
static bool tga_reflection_rebuilding() { return g_tga_yk_evre != 0; }
static double tga_reflection_update_us_max() { return (double)g_tga_refl_guncel_us_max.load(std::memory_order_relaxed); }
static void tga_reflection_update_us_reset() { g_tga_refl_guncel_us_max.store(0, std::memory_order_relaxed); }

static int tga_reflection_source_count() { return g_tga_sim_count; }
static uint64_t tga_sim_reflection_runs() { return g_tga_sim_runs.load(std::memory_order_acquire); }
static bool tga_sim_exists() { return g_tga_sim != nullptr; }
/* Diagnostics: live sources and pool entries. */
static int tga_sim_source_objects() {
	int n = 0;
	for (int i = 0; i < TGA_SIM_SLOTS; i++) if (g_tga_sim_src[i].load(std::memory_order_relaxed)) n++;
	return n;
}
static int tga_reflection_pool_size() {
	int n = 0;
	for (int i = 0; i < TGA_REFL_HAVUZ; i++) if (g_tga_havuz[i].load(std::memory_order_relaxed)) n++;
	return n;
}
static int tga_reflection_pool_active() { return g_tga_havuz_aktif.load(std::memory_order_relaxed); }

/* Diagnostic: this process's private bytes, MB. */
static double tga_private_mb() {
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS_EX pmc{};
	pmc.cb = sizeof(pmc);
	if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)))
		return (double)pmc.PrivateUsage / (1024.0 * 1024.0);
#endif
	return 0.0;
}

/* Diagnostic: this process's CPU time (user + kernel, every thread), ms. A
phase's delta over its wall time is how many cores the process kept busy. */
static double tga_process_cpu_ms() {
#ifdef _WIN32
	FILETIME c, x, k, u;
	if (GetProcessTimes(GetCurrentProcess(), &c, &x, &k, &u)) {
		const uint64_t kk = ((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime;
		const uint64_t uu = ((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime;
		return (double)(kk + uu) / 10000.0;
	}
#endif
	return 0.0;
}

/* Diagnostic: this process's thread count (Steam Audio's simulation workers
included). */
static int tga_process_threads() {
#ifdef _WIN32
	HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (h == INVALID_HANDLE_VALUE) return 0;
	const DWORD pid = GetCurrentProcessId();
	THREADENTRY32 te{};
	te.dwSize = sizeof(te);
	int n = 0;
	if (Thread32First(h, &te)) {
		do { if (te.th32OwnerProcessID == pid) n++; } while (Thread32Next(h, &te));
	}
	CloseHandle(h);
	return n;
#else
	return 0;
#endif
}

/* Whether slots are handed out at all. The steam direct path does not need
slots: it has its own simulator (THE STEAM DIRECT PATH below). */
static bool tga_sim_wanted() { return g_tga_sim && g_tga_reflections.load(std::memory_order_relaxed); }

/* ---- the pool (game thread) ---- */

/* The IR length an entry's effect (and the mixer) is built for, samples: the
whole duration for convolution, the convolution part for hybrid, nothing
worth the name for parametric. */
static int tga_refl_ir_boyu_icin(int t, float sure, float hibrit) {
	if (t == IPL_REFLECTIONEFFECTTYPE_PARAMETRIC) return tga_phonon_frame_size();
	const float s = (t == IPL_REFLECTIONEFFECTTYPE_HYBRID) ? hibrit : sure;
	return (int)ceilf(s * (float)tga_phonon_sample_rate());
}
static int tga_refl_ir_boyu() {
	return tga_refl_ir_boyu_icin(g_tga_sim_built_type.load(std::memory_order_relaxed),
		g_tga_sim_built_duration.load(std::memory_order_relaxed),
		g_tga_sim_built_hybrid.load(std::memory_order_relaxed));
}

static void tga_refl_giris_sil(tga_refl_giris* e) {
	if (!e) return;
	if (e->in.data) iplAudioBufferFree(g_tga_ipl, &e->in);
	if (e->amb.data) iplAudioBufferFree(g_tga_ipl, &e->amb);
	if (e->fx) iplReflectionEffectRelease(&e->fx);
	delete e;
}

/* Any thread: it touches nothing but the context. */
static tga_refl_giris* tga_refl_giris_yap_icin(int tip, int ir) {
	tga_refl_giris* e = new (std::nothrow) tga_refl_giris();
	if (!e) return nullptr;
	IPLReflectionEffectSettings rs{};
	rs.type = (IPLReflectionEffectType)tip;
	rs.irSize = ir;
	/* Parametric runs as the omni channel alone (tga_dsp.h, tga_refl_dunya_kare). */
	rs.numChannels = (rs.type == IPL_REFLECTIONEFFECTTYPE_PARAMETRIC) ? 1 : 9;
	if (iplReflectionEffectCreate(g_tga_ipl, &g_tga_ipl_settings, &rs, &e->fx) != IPL_STATUS_SUCCESS) {
		e->fx = nullptr;
		tga_refl_giris_sil(e);
		return nullptr;
	}
	const int frame = tga_phonon_frame_size();
	iplAudioBufferAllocate(g_tga_ipl, 1, frame, &e->in);
	iplAudioBufferAllocate(g_tga_ipl, 9, frame, &e->amb);
	if (!e->in.data || !e->amb.data) {
		tga_refl_giris_sil(e);
		return nullptr;
	}
	/* A parametric effect need not write every ambisonic channel; the ones it
	leaves must read as silence, not as whatever the allocation held. */
	for (int c = 0; c < 9; c++)
		for (int k = 0; k < frame; k++) e->amb.data[c][k] = 0.0f;
	e->ir_boy = rs.irSize;
	return e;
}
static tga_refl_giris* tga_refl_giris_yap() {
	return tga_refl_giris_yap_icin(g_tga_sim_built_type.load(std::memory_order_relaxed), tga_refl_ir_boyu());
}

/* ---- spares (REAL TIME) ----
 *
 * Sources and effects made by the worker for the live build, tagged with its
 * epoch (g_tga_yedek_etiket, 0 while none is live). The game thread takes
 * them instead of creating inline; when the list is empty it asks for as
 * many as are missing (yolda: asked for, not yet delivered). A spare made
 * for a build that is gone is freed on the worker, before that build's
 * simulator (FIFO, see the worker). */
static std::mutex g_tga_yedek_m;
static std::vector<IPLSource> g_tga_yedek_src;
static std::vector<tga_refl_giris*> g_tga_yedek_giris;
static std::atomic<unsigned int> g_tga_yedek_etiket{0};
static std::atomic<int> g_tga_yedek_src_yolda{0};
static std::atomic<int> g_tga_yedek_giris_yolda{0};

static IPLSource tga_yedek_src_al() {
	std::lock_guard<std::mutex> l(g_tga_yedek_m);
	if (g_tga_yedek_src.empty()) return nullptr;
	IPLSource s = g_tga_yedek_src.back();
	g_tga_yedek_src.pop_back();
	return s;
}
static tga_refl_giris* tga_yedek_giris_al() {
	std::lock_guard<std::mutex> l(g_tga_yedek_m);
	if (g_tga_yedek_giris.empty()) return nullptr;
	tga_refl_giris* e = g_tga_yedek_giris.back();
	g_tga_yedek_giris.pop_back();
	return e;
}
/* `eksik` sources are wanted and none is on hand: ask for what is not on
its way already. A source job holds the gate while it creates, since the
reflection thread may be inside a run on the same simulator. */
static void tga_yedek_src_iste(int eksik) {
	const unsigned int etiket = g_tga_yedek_etiket.load(std::memory_order_relaxed);
	IPLSimulator sim = g_tga_sim;
	if (!etiket || !sim) return;
	for (int k = g_tga_yedek_src_yolda.load(std::memory_order_relaxed); k < eksik; k++) {
		g_tga_yedek_src_yolda.fetch_add(1, std::memory_order_relaxed);
		tga_isci_ekle([sim, etiket] {
			IPLSource s = nullptr;
			if (g_tga_yedek_etiket.load(std::memory_order_acquire) == etiket) {
				std::lock_guard<std::mutex> g(g_tga_sim_gate);
				IPLSourceSettings srs{};
				srs.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
				if (iplSourceCreate(sim, &srs, &s) != IPL_STATUS_SUCCESS) s = nullptr;
			}
			if (s) {
				std::unique_lock<std::mutex> l(g_tga_yedek_m);
				if (g_tga_yedek_etiket.load(std::memory_order_acquire) == etiket) { g_tga_yedek_src.push_back(s); s = nullptr; }
			}
			if (s) iplSourceRelease(&s);
			g_tga_yedek_src_yolda.fetch_sub(1, std::memory_order_relaxed);
		});
	}
}
static void tga_yedek_giris_iste(int eksik) {
	const unsigned int etiket = g_tga_yedek_etiket.load(std::memory_order_relaxed);
	if (!etiket) return;
	const int tip = g_tga_sim_built_type.load(std::memory_order_relaxed);
	const int ir = tga_refl_ir_boyu();
	for (int k = g_tga_yedek_giris_yolda.load(std::memory_order_relaxed); k < eksik; k++) {
		g_tga_yedek_giris_yolda.fetch_add(1, std::memory_order_relaxed);
		tga_isci_ekle([tip, ir, etiket] {
			tga_refl_giris* e = nullptr;
			if (g_tga_yedek_etiket.load(std::memory_order_acquire) == etiket) e = tga_refl_giris_yap_icin(tip, ir);
			if (e) {
				std::unique_lock<std::mutex> l(g_tga_yedek_m);
				if (g_tga_yedek_etiket.load(std::memory_order_acquire) == etiket) { g_tga_yedek_giris.push_back(e); e = nullptr; }
			}
			if (e) tga_refl_giris_sil(e);
			g_tga_yedek_giris_yolda.fetch_sub(1, std::memory_order_relaxed);
		});
	}
}
/* Any thread, once nothing can make or take a spare for the build they were
made for: frees them, sources first (before their simulator). */
static void tga_yedekleri_sil() {
	std::vector<IPLSource> s;
	std::vector<tga_refl_giris*> e;
	{
		std::lock_guard<std::mutex> l(g_tga_yedek_m);
		s.swap(g_tga_yedek_src);
		e.swap(g_tga_yedek_giris);
	}
	for (size_t i = 0; i < s.size(); i++) iplSourceRelease(&s[i]);
	for (size_t i = 0; i < e.size(); i++) tga_refl_giris_sil(e[i]);
}

/* Whether no mixer callback is inside the reflection state right now. Read
AFTER unpublishing something: a callback that could still hold it entered
before and is counted, so a zero means it is gone; one that enters later
cannot see it. Lets the game thread poll instead of waiting out a frame. */
static bool tga_sim_serbest() {
	return g_tga_sim_inuse.load(std::memory_order_seq_cst) == 0
		&& g_tga_sim_besle.load(std::memory_order_seq_cst) == 0;
}
/* Unpublished pool entries waiting for that zero (game thread). */
static std::vector<tga_refl_giris*> g_tga_giris_ertele;
/* Frees an unpublished entry: on the worker in real time (a long IR is
milliseconds of freeing), here offline. */
static void tga_refl_giris_birak_sil(tga_refl_giris* e) {
	if (tga_sim_async()) tga_isci_ekle([e] { tga_refl_giris_sil(e); });
	else tga_refl_giris_sil(e);
}

/* Live entries the budget allows (REAL TIME); unlimited offline. */
static int tga_refl_butce_siniri() {
	return tga_sim_async() ? (g_tga_butce_n < 1 ? 1 : g_tga_butce_n) : TGA_REFL_HAVUZ;
}

/* The live ceiling of the pool: every slot holder plus half as many again
still ringing out, and never more than the budget. Beyond it the oldest
ring-out is evicted (tga_refl_havuz_tahliye) rather than another effect
allocated, so a stream of one-shots costs what the cap costs, not what the
churn would. */
static int tga_refl_havuz_siniri() {
	const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
	int n = cap + cap / 2;
	const int b = tga_refl_butce_siniri();
	if (n > b) n = b;
	return n < 1 ? 1 : (n > TGA_REFL_HAVUZ ? TGA_REFL_HAVUZ : n);
}

/* A free entry for a sound that just won a slot; -1: the pool is at its
ceiling (a ring-out gets evicted), -2: waiting for the worker's spare, or
creation failed. Either way that sound simply has no reflections yet. */
static int tga_refl_giris_al(const std::shared_ptr<tga_space_snapshot>& sp) {
	int i = -1;
	/* Entries fading out still run, so they count against the ceiling until
	they are back. Offline this never fires: the pool never grows past the
	ceiling, and a free entry means one fewer active. */
	if (g_tga_havuz_aktif.load(std::memory_order_relaxed) >= tga_refl_havuz_siniri()) return -1;
	if (!g_tga_havuz_bos.empty()) {
		i = g_tga_havuz_bos.back();
		g_tga_havuz_bos.pop_back();
	} else {
		if (tga_reflection_pool_size() >= tga_refl_havuz_siniri()) return -1;
		for (int k = 0; k < TGA_REFL_HAVUZ; k++) {
			if (g_tga_havuz[k].load(std::memory_order_relaxed)) continue;
			tga_refl_giris* e = tga_sim_async() ? tga_yedek_giris_al() : tga_refl_giris_yap();
			if (!e) return -2;
			g_tga_havuz[k].store(e, std::memory_order_seq_cst);
			i = k;
			break;
		}
		if (i < 0) return -1;
	}
	tga_refl_giris* e = g_tga_havuz[i].load(std::memory_order_relaxed);
	e->space = sp;
	e->yaz.store(0, std::memory_order_relaxed);
	e->oku.store(0, std::memory_order_relaxed);
	e->sahipsiz.store(false, std::memory_order_relaxed);
	e->kesildi.store(false, std::memory_order_relaxed);
	e->sessiz.store(false, std::memory_order_relaxed);
	e->atil.store(false, std::memory_order_relaxed);
	e->sp.store(sp.get(), std::memory_order_relaxed);
	e->bus_g = -1.0f;
	e->basladi = false;
	e->kazanc = 0.0f;
	e->solma = 1.0f;
	e->bitis = 0;
	e->son_var = false;
	e->son_slot = -1;
	e->sessiz_ornek = 0;
	if (!e->temiz.load(std::memory_order_acquire)) iplReflectionEffectReset(e->fx);
	e->temiz.store(false, std::memory_order_relaxed);
	g_tga_havuz_aktif.fetch_add(1, std::memory_order_relaxed);
	e->durum.store(1, std::memory_order_seq_cst);
	return i;
}

/* The sound lets go of its entry; the world DSP ramps its input out (the
sound keeps feeding it meanwhile) and rings it out. The sound stays hooked
to the entry until the ramp is done (tga_refl_havuz_topla unhooks it), so it
gets a new entry only after that. */
static void tga_refl_giris_birak(tga_space_snapshot* sp) {
	const int i = sp->refl_giris.load(std::memory_order_relaxed);
	if (i < 0 || i >= TGA_REFL_HAVUZ) return;
	tga_refl_giris* e = g_tga_havuz[i].load(std::memory_order_relaxed);
	if (e) {
		if (!e->sahipsiz.load(std::memory_order_relaxed)) e->sahipsiz_zaman = std::chrono::steady_clock::now();
		e->sahipsiz.store(true, std::memory_order_release);
	}
	else sp->refl_giris.store(-1, std::memory_order_relaxed);
}

/* The pool is at its ceiling and `eksik` slot holders are waiting for an
entry: evict the oldest ring-outs, as many as are not already on their way
out. An evicted entry fades out over 25 ms in the world DSP and comes back
through tga_refl_havuz_topla like any rung-out entry. */
static void tga_refl_havuz_tahliye(int eksik) {
	if (eksik <= 0) return;
	int yolda = 0;
	for (int i = 0; i < TGA_REFL_HAVUZ; i++) {
		tga_refl_giris* e = g_tga_havuz[i].load(std::memory_order_relaxed);
		if (e && e->durum.load(std::memory_order_acquire) == 1 && e->atil.load(std::memory_order_relaxed)) yolda++;
	}
	while (yolda < eksik) {
		tga_refl_giris* en = nullptr;
		for (int i = 0; i < TGA_REFL_HAVUZ; i++) {
			tga_refl_giris* e = g_tga_havuz[i].load(std::memory_order_relaxed);
			if (!e || e->durum.load(std::memory_order_acquire) != 1) continue;
			if (!e->sahipsiz.load(std::memory_order_relaxed) || e->atil.load(std::memory_order_relaxed)) continue;
			if (!en || e->sahipsiz_zaman < en->sahipsiz_zaman) en = e;
		}
		if (!en) return;
		en->atil.store(true, std::memory_order_release);
		yolda++;
	}
}

/* Unhooks entry i's sound once its input has ramped out. Returns whether it
did, so the caller can wait out a DSP callback still feeding it. */
static bool tga_refl_giris_coz(int i, tga_refl_giris* e) {
	if (!e->space) return false;
	int beklenen = i;
	return e->space->refl_giris.compare_exchange_strong(beklenen, -1, std::memory_order_acq_rel);
}

/* Entries the world DSP has handed back become free; free ones unused for
g_tga_sim_bos_sure are released. */
static void tga_refl_havuz_topla() {
	const auto simdi = std::chrono::steady_clock::now();
	if (!g_tga_giris_ertele.empty() && tga_sim_serbest()) {
		for (size_t i = 0; i < g_tga_giris_ertele.size(); i++) tga_refl_giris_birak_sil(g_tga_giris_ertele[i]);
		g_tga_giris_ertele.clear();
	}
	bool cozuldu = false;
	for (int i = 0; i < TGA_REFL_HAVUZ; i++) {
		tga_refl_giris* e = g_tga_havuz[i].load(std::memory_order_relaxed);
		if (!e) continue;
		const int d = e->durum.load(std::memory_order_acquire);
		if (d != 0 && (d == 2 || e->kesildi.load(std::memory_order_acquire)))
			if (tga_refl_giris_coz(i, e)) cozuldu = true;
	}
	/* A DSP callback that read the old index may still be pushing one block;
	it must be done before an entry is handed to someone else. The feed's own
	counter, so this never waits out a world frame. */
	if (cozuldu) tga_sim_quiesce_besle();
	const double bos_sure = (double)g_tga_sim_bos_sure.load(std::memory_order_relaxed);
	for (int i = 0; i < TGA_REFL_HAVUZ; i++) {
		tga_refl_giris* e = g_tga_havuz[i].load(std::memory_order_relaxed);
		if (!e) continue;
		const int d = e->durum.load(std::memory_order_acquire);
		if (d == 2) {
			e->space.reset();
			e->sp.store(nullptr, std::memory_order_relaxed);
			e->atil.store(false, std::memory_order_relaxed);
			e->durum.store(0, std::memory_order_release);
			e->bos_zaman = simdi;
			g_tga_havuz_bos.push_back(i);
			g_tga_havuz_aktif.fetch_sub(1, std::memory_order_relaxed);
		} else if (d == 0 && std::chrono::duration<double>(simdi - e->bos_zaman).count() > bos_sure) {
			/* Unpublished; freed once no world frame can still hold it - now,
			or by a later update rather than waiting a frame out here. */
			g_tga_havuz[i].store(nullptr, std::memory_order_seq_cst);
			if (tga_sim_serbest()) tga_refl_giris_birak_sil(e);
			else g_tga_giris_ertele.push_back(e);
			g_tga_havuz_bos.erase(std::remove(g_tga_havuz_bos.begin(), g_tga_havuz_bos.end(), i), g_tga_havuz_bos.end());
		}
	}
}

/* ---- registry (game thread) ---- */

static void tga_dsim_hazirla(tga_space_snapshot* sp);

/* Called when a sound's spatialiser is attached: the sound is positioned and
has a live channel - still paused when play() is the caller. Costs a push,
and in steam mode the one-ray prime of its direct values (tga_dsim_hazirla),
so its first block is already occluded. */
static void tga_sim_attach(const std::shared_ptr<tga_space_snapshot>& sp, HS_CHANNEL* ch, const tga_sound* ses) {
	if (!sp || sp->sim_reg >= 0) return;
	sp->sim_reg = (int)g_tga_sim_reg.size();
	tga_sim_entry e;
	e.space = sp;
	e.ch = ch;
	e.ses = ses;
	if (ses) sp->bus.store(tga_sound_kok_bus(ses), std::memory_order_relaxed);
	g_tga_sim_reg.push_back(std::move(e));
	tga_dsim_hazirla(sp.get());
}

/* A routing change since the last frame: every registered sound re-reads
its root bus, so its reflections follow it (and a sound moved off the
diegetic buses loses its slot in the selection). */
static void tga_sim_yol_yenile() {
	if (g_tga_yol_gorulen == g_tga_yol_nesil) return;
	g_tga_yol_gorulen = g_tga_yol_nesil;
	for (size_t i = 0; i < g_tga_sim_reg.size(); i++)
		if (g_tga_sim_reg[i].ses)
			g_tga_sim_reg[i].space->bus.store(tga_sound_kok_bus(g_tga_sim_reg[i].ses), std::memory_order_relaxed);
}

/* REFLECTIONS ARE DIEGETIC. They are mixed and returned by the world DSP on
the diegetic bus, so only a sound whose root bus is the diegetic bus or one
of its children (world 1, ambience 2, voice 3, radio 4 - tga_dsp.h's bus
tree, where every diegetic child comes before the first master child) may hold
an entry. A positioned interface or music sound never reflects; music a thing in
the world plays goes on radio. */
static inline bool tga_sim_diegetik(int bus) { return bus >= 0 && bus <= 4; }

static void tga_sim_free_slot(tga_sim_entry& e) {
	if (e.slot < 0) return;
	tga_refl_giris_birak(e.space.get());
	g_tga_sim_owner[e.slot] = nullptr;
	g_tga_slot_on[e.slot].store(false, std::memory_order_relaxed);
	g_tga_slot_gen[e.slot].store(++g_tga_slot_next, std::memory_order_release);
	g_tga_src_bos[e.slot] = std::chrono::steady_clock::now();
	e.slot = -1;
	e.space->refl_slot.store(-1, std::memory_order_relaxed);
	g_tga_sim_count--;
}

static void tga_dsim_kaynak_birak(tga_sim_entry& e);

/* Called wherever the sound's spatialiser leaves its channel (stop, close, a
dead engine). Swap-remove, O(1). Its pool entry rings out on its own. */
static void tga_sim_detach(const std::shared_ptr<tga_space_snapshot>& sp) {
	if (!sp || sp->sim_reg < 0) return;
	const size_t i = (size_t)sp->sim_reg;
	if (i >= g_tga_sim_reg.size() || g_tga_sim_reg[i].space.get() != sp.get()) { sp->sim_reg = -1; return; }
	tga_sim_free_slot(g_tga_sim_reg[i]);
	tga_dsim_kaynak_birak(g_tga_sim_reg[i]);
	sp->sim_reg = -1;
	if (i + 1 != g_tga_sim_reg.size()) {
		g_tga_sim_reg[i] = std::move(g_tga_sim_reg.back());
		g_tga_sim_reg[i].space->sim_reg = (int)i;
	}
	g_tga_sim_reg.pop_back();
}

/* The source position the simulators get, game units: the sound's own,
moved out of a scene box it sits inside (tga_scene_kutudan_cikar) toward the
listener, so a box never occludes or swallows its own sound. 1 cm past the
face, in metres. */
static void tga_sim_kaynak_konum(const tga_space_snapshot* sp, float& x, float& y, float& z) {
	x = sp->x.load(std::memory_order_relaxed);
	y = sp->y.load(std::memory_order_relaxed);
	z = sp->z.load(std::memory_order_relaxed);
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
	const float lx = g_tga_lx.load(std::memory_order_relaxed);
	const float ly = g_tga_ly.load(std::memory_order_relaxed);
	const float lz = g_tga_lz.load(std::memory_order_relaxed);
	if (!std::isfinite(lx) || !std::isfinite(ly) || !std::isfinite(lz)) return;
	tga_scene_kutudan_cikar(x, y, z, lx, ly, lz, 0.01f / tga_scene_olcek());
}

static void tga_sim_publish(int slot, const tga_space_snapshot* sp) {
	float x, y, z;
	tga_sim_kaynak_konum(sp, x, y, z);
	g_tga_slot_x[slot].store(x, std::memory_order_relaxed);
	g_tga_slot_y[slot].store(y, std::memory_order_relaxed);
	g_tga_slot_z[slot].store(z, std::memory_order_relaxed);
}

/* The nearest g_tga_sim_cap registered sounds get a slot, and every slot
holder a pool entry. No Steam Audio call except creating an entry's effect
the first time the pool grows to that size.

A sound already holding a slot competes at 0.9 of its distance, so two
sounds at nearly the same range do not trade a slot every frame - each trade
costs the new owner a run before its reflections are its own. A non-finite
position never gets a slot. */
static void tga_sim_select(bool on) {
	const size_t n = g_tga_sim_reg.size();
	if (!on) {
		for (size_t i = 0; i < n; i++) tga_sim_free_slot(g_tga_sim_reg[i]);
		return;
	}
	/* Slots exist up to the cap; how many may be held at once is the cap or
	the budget, whichever is smaller (REAL TIME). */
	const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
	const int b = tga_refl_butce_siniri();
	const int tut = cap < b ? cap : b;
	const float lx = g_tga_lx.load(std::memory_order_relaxed);
	const float ly = g_tga_ly.load(std::memory_order_relaxed);
	const float lz = g_tga_lz.load(std::memory_order_relaxed);
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		/* Only a sounding channel competes. A one-shot that ended by itself
		keeps its spatialiser until the script stops, replays or closes it,
		and a paused one keeps its channel - neither may hold a slot a playing
		sound could use. Their reflections ring out in the pool. */
		HS_BOOL playing = 0, paused = 0;
		if (!tga_sim_diegetik(e.space->bus.load(std::memory_order_relaxed))
			|| !e.ch || HS_Channel_IsPlaying(e.ch, &playing) != HS_OK || !playing
			|| HS_Channel_GetPaused(e.ch, &paused) != HS_OK || paused) {
			e.d2 = INFINITY;
			continue;
		}
		const float dx = e.space->x.load(std::memory_order_relaxed) - lx;
		const float dy = e.space->y.load(std::memory_order_relaxed) - ly;
		const float dz = e.space->z.load(std::memory_order_relaxed) - lz;
		float d2 = dx * dx + dy * dy + dz * dz;
		if (!std::isfinite(d2)) d2 = INFINITY;
		else if (e.slot >= 0) d2 *= 0.81f;
		e.d2 = d2;
	}
	float limit = INFINITY;
	bool cut = false;
	if (n > (size_t)tut) {
		g_tga_sim_order.resize(n);
		for (size_t i = 0; i < n; i++) g_tga_sim_order[i] = (int)i;
		std::nth_element(g_tga_sim_order.begin(), g_tga_sim_order.begin() + (tut - 1), g_tga_sim_order.end(),
			[](int a, int b) { return g_tga_sim_reg[a].d2 < g_tga_sim_reg[b].d2; });
		limit = g_tga_sim_reg[g_tga_sim_order[tut - 1]].d2;
		cut = true;
	}
	/* Holders tied at the limit could keep more slots than may be held (the
	budget fell with two sounds at the same distance): the extra ones go. */
	int kalan = 0;
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		const bool win = std::isfinite(e.d2) && (!cut || e.d2 <= limit);
		if (!win) tga_sim_free_slot(e);
		else if (e.slot >= 0 && ++kalan > tut) tga_sim_free_slot(e);
	}
	int next_free = 0;
	int eksik = 0;
	int bekleyen = 0;
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		if (e.slot < 0) {
			const bool win = std::isfinite(e.d2) && (!cut || e.d2 <= limit);
			if (!win) continue;
			/* Ties at the limit could admit more than may be held. */
			if (g_tga_sim_count >= tut) continue;
			while (next_free < cap && g_tga_sim_owner[next_free]) next_free++;
			if (next_free >= cap) continue;
			e.slot = next_free;
			g_tga_sim_owner[next_free] = e.space.get();
			tga_sim_publish(next_free, e.space.get());
			g_tga_slot_on[next_free].store(true, std::memory_order_relaxed);
			g_tga_slot_gen[next_free].store(++g_tga_slot_next, std::memory_order_release);
			e.space->refl_slot.store(next_free, std::memory_order_relaxed);
			g_tga_sim_count++;
		}
		/* Every slot holder has a pool entry, created on demand. */
		if (e.space->refl_giris.load(std::memory_order_relaxed) < 0) {
			const int gi = tga_refl_giris_al(e.space);
			if (gi >= 0) e.space->refl_giris.store(gi, std::memory_order_release);
			else if (gi == -1) eksik++;
			else bekleyen++;
		}
	}
	/* Entries over the ceiling (the budget fell) are evicted like the ones in
	a newcomer's way: oldest ring-out first, slot holders never - those the
	budget no longer allows lost their slot above and are ring-outs now. */
	const int fazla = g_tga_havuz_aktif.load(std::memory_order_relaxed) - tga_refl_havuz_siniri();
	tga_refl_havuz_tahliye(eksik + (fazla > 0 ? fazla : 0));
	if (bekleyen > 0) tga_yedek_giris_iste(bekleyen);
}

/* ---- source inputs ---- */

/* Direct: occlusion, transmission and air absorption only. Distance
attenuation stays tg_audio's own curve in both direct modes. */
static void tga_sim_fill_inputs(IPLSimulationInputs& in, bool on, float x, float y, float z, float k) {
	in = IPLSimulationInputs{};
	in.directFlags = IPLDirectSimulationFlags(IPL_DIRECTSIMULATIONFLAGS_OCCLUSION
		| IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION | IPL_DIRECTSIMULATIONFLAGS_AIRABSORPTION);
	in.distanceAttenuationModel.type = IPL_DISTANCEATTENUATIONTYPE_DEFAULT;
	in.airAbsorptionModel.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
	in.occlusionType = IPL_OCCLUSIONTYPE_RAYCAST;
	in.numTransmissionRays = 2;
	in.reverbScale[0] = in.reverbScale[1] = in.reverbScale[2] = 1.0f;
	in.hybridReverbTransitionTime = g_tga_sim_built_hybrid.load(std::memory_order_relaxed);
	in.hybridReverbOverlapPercent = 0.25f;
	in.source.right = IPLVector3{1.0f, 0.0f, 0.0f};
	in.source.up = IPLVector3{0.0f, 0.0f, 1.0f};
	in.source.ahead = IPLVector3{0.0f, 1.0f, 0.0f};
	if (!on || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
	in.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
	in.source.origin = IPLVector3{x * k, y * k, z * k};
}

/* ---- reflection thread ---- */

static void tga_sim_thread_main() {
	/* Below normal: a run may take hundreds of ms and must yield to the game
	thread (REAL TIME). */
	tga_thread_dusuk();
	struct bitti_isaretle { ~bitti_isaretle() { g_tga_sim_thread_bitti.store(true, std::memory_order_release); } } bitti;
	uint64_t seen[TGA_SIM_SLOTS];
	bool set[TGA_SIM_SLOTS];
	IPLSimulationInputs in;
	for (;;) {
		{
			std::unique_lock<std::mutex> l(g_tga_sim_cv_m);
			g_tga_sim_cv.wait(l, [] {
				return g_tga_sim_quit.load(std::memory_order_acquire)
					|| (g_tga_reflections.load(std::memory_order_relaxed)
						&& g_tga_sim_ready.load(std::memory_order_acquire)
						&& !g_tga_sim_hold.load(std::memory_order_acquire));
			});
		}
		if (g_tga_sim_quit.load(std::memory_order_acquire)) break;
		{
			std::lock_guard<std::mutex> lock(g_tga_sim_gate);
			if (g_tga_sim_quit.load(std::memory_order_acquire)) break;
			if (!g_tga_sim_hold.load(std::memory_order_acquire) && g_tga_sim_ready.load(std::memory_order_acquire)) {
				const float k = g_tga_sim_scale.load(std::memory_order_relaxed);
				const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
				/* REFLECTIONS inputs, this thread's own, for every committed
				source. The generation is read before the position, so the
				position is at least that assignment's. */
				for (int i = 0; i < cap; i++) {
					set[i] = g_tga_src_ekli[i];
					if (!set[i]) continue;
					seen[i] = g_tga_slot_gen[i].load(std::memory_order_acquire);
					tga_sim_fill_inputs(in, g_tga_slot_on[i].load(std::memory_order_relaxed),
						g_tga_slot_x[i].load(std::memory_order_relaxed),
						g_tga_slot_y[i].load(std::memory_order_relaxed),
						g_tga_slot_z[i].load(std::memory_order_relaxed), k);
					iplSourceSetInputs(g_tga_sim_src[i].load(std::memory_order_relaxed), IPL_SIMULATIONFLAGS_REFLECTIONS, &in);
				}
				IPLSimulationSharedInputs si{};
				si.listener = tga_sim_listener_space(k);
				si.numRays = g_tga_sim_built_rays.load(std::memory_order_relaxed);
				si.numBounces = g_tga_refl_bounces.load(std::memory_order_relaxed);
				si.duration = g_tga_sim_built_duration.load(std::memory_order_relaxed);
				si.order = 2;
				si.irradianceMinDistance = 1.0f;
				iplSimulatorSetSharedInputs(g_tga_sim, IPL_SIMULATIONFLAGS_REFLECTIONS, &si);
				const auto t0 = std::chrono::steady_clock::now();
				iplSimulatorRunReflections(g_tga_sim);
				g_tga_sim_run_us.store((unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
				for (int i = 0; i < cap; i++)
					if (set[i]) g_tga_slot_out[i].store(seen[i], std::memory_order_release);
				g_tga_sim_runs.fetch_add(1, std::memory_order_acq_rel);
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
}

/* ---- lifetime ---- */

/* Retired sources unpublished while a mixer callback was inside; removed by a
later gated update once tga_sim_serbest (game thread). */
static std::vector<IPLSource> g_tga_src_ertele;

/* Everything one simulator owns, taken out of the globals so it can be freed
anywhere - here offline, on the worker in real time. */
struct tga_sim_cop {
	IPLSimulator sim = nullptr;
	IPLReflectionMixer mixer = nullptr;
	IPLAmbisonicsDecodeEffect dec = nullptr;
	IPLAudioBuffer toplam{}, karisim{}, cikis{};
	/* In the simulator (removed before release), and already out of it. */
	std::vector<IPLSource> ekli, serbest;
	std::vector<tga_refl_giris*> giris;
};

/* Game thread, with nothing simulating or mixing: moves the live objects
into `c` and leaves the globals empty. */
static void tga_sim_cop_topla(tga_sim_cop& c) {
	for (int i = 0; i < TGA_REFL_HAVUZ; i++) {
		tga_refl_giris* e = g_tga_havuz[i].exchange(nullptr);
		if (e) c.giris.push_back(e);
	}
	for (size_t i = 0; i < g_tga_giris_ertele.size(); i++) c.giris.push_back(g_tga_giris_ertele[i]);
	g_tga_giris_ertele.clear();
	g_tga_havuz_bos.clear();
	g_tga_havuz_aktif.store(0, std::memory_order_relaxed);
	for (int i = 0; i < TGA_SIM_SLOTS; i++) {
		IPLSource s = g_tga_sim_src[i].exchange(nullptr);
		if (s) {
			c.ekli.push_back(s);
			g_tga_src_nesil[i].fetch_add(1, std::memory_order_relaxed);
		}
		g_tga_src_ekli[i] = false;
		g_tga_src_bekle[i] = false;
	}
	for (size_t i = 0; i < g_tga_src_ertele.size(); i++) c.ekli.push_back(g_tga_src_ertele[i]);
	g_tga_src_ertele.clear();
	c.serbest.swap(g_tga_src_birak);
	g_tga_src_birak.clear();
	c.mixer = g_tga_refl_mixer;
	c.dec = g_tga_refl_dec;
	c.toplam = g_tga_refl_toplam;
	c.karisim = g_tga_refl_karisim;
	c.cikis = g_tga_refl_cikis;
	c.sim = g_tga_sim;
	g_tga_refl_mixer = nullptr;
	g_tga_refl_dec = nullptr;
	g_tga_refl_toplam = IPLAudioBuffer{};
	g_tga_refl_karisim = IPLAudioBuffer{};
	g_tga_refl_cikis = IPLAudioBuffer{};
	g_tga_sim = nullptr;
}

/* Any thread. Spares first: they belong to this simulator. */
static void tga_sim_cop_sil(tga_sim_cop& c) {
	tga_yedekleri_sil();
	for (size_t i = 0; i < c.giris.size(); i++) tga_refl_giris_sil(c.giris[i]);
	for (size_t i = 0; i < c.ekli.size(); i++) {
		if (c.sim) iplSourceRemove(c.ekli[i], c.sim);
		iplSourceRelease(&c.ekli[i]);
	}
	for (size_t i = 0; i < c.serbest.size(); i++) iplSourceRelease(&c.serbest[i]);
	if (c.mixer) iplReflectionMixerRelease(&c.mixer);
	if (c.dec) iplAmbisonicsDecodeEffectRelease(&c.dec);
	if (c.toplam.data) iplAudioBufferFree(g_tga_ipl, &c.toplam);
	if (c.karisim.data) iplAudioBufferFree(g_tga_ipl, &c.karisim);
	if (c.cikis.data) iplAudioBufferFree(g_tga_ipl, &c.cikis);
	if (c.sim) iplSimulatorRelease(&c.sim);
	c = tga_sim_cop{};
}

static void tga_sim_release_objects() {
	tga_sim_cop c;
	tga_sim_cop_topla(c);
	tga_sim_cop_sil(c);
}

/* Game thread, with the thread gone and the mixer shut out: frees every
slot and unhooks every entry. keep_registry: a rebuild or a switch-off keeps
the registered sounds (their channels are alive); an engine shutdown drops
them with FMOD. */
static void tga_sim_defter_sok(bool keep_registry) {
	for (size_t i = 0; i < g_tga_sim_reg.size(); i++) {
		tga_sim_free_slot(g_tga_sim_reg[i]);
		g_tga_sim_reg[i].space->refl_giris.store(-1, std::memory_order_relaxed);
	}
	/* A sound that already left the registry may still be hooked to an entry
	that is ringing out (it is unhooked only once the input ramp is done).
	The pool goes now, so unhook every entry's sound too: otherwise it would
	keep the old index across the rebuild, never get a new entry and push
	into whichever sound's entry reuses that index. */
	for (int i = 0; i < TGA_REFL_HAVUZ; i++) {
		tga_refl_giris* e = g_tga_havuz[i].load(std::memory_order_relaxed);
		if (e && e->space) {
			int beklenen = i;
			e->space->refl_giris.compare_exchange_strong(beklenen, -1, std::memory_order_acq_rel);
		}
	}
	if (!keep_registry) {
		for (size_t i = 0; i < g_tga_sim_reg.size(); i++) g_tga_sim_reg[i].space->sim_reg = -1;
		g_tga_sim_reg.clear();
	}
	g_tga_sim_count = 0;
	for (int i = 0; i < TGA_SIM_SLOTS; i++) {
		g_tga_sim_owner[i] = nullptr;
		g_tga_slot_on[i].store(false, std::memory_order_relaxed);
		g_tga_slot_gen[i].store(++g_tga_slot_next, std::memory_order_release);
	}
	/* No spare may be made or taken for this build any more. */
	g_tga_yedek_etiket.store(0, std::memory_order_release);
}

/* After the objects went: nothing is live. */
static void tga_sim_bayrak_sifirla() {
	g_tga_refl_sondur.store(false, std::memory_order_release);
	g_tga_refl_dunya_aktif.store(false, std::memory_order_release);
	g_tga_sim_ready.store(false, std::memory_order_release);
	g_tga_sim_hold.store(false, std::memory_order_release);
	g_tga_sim_cap.store(0, std::memory_order_relaxed);
	tga_scene_birakildi(g_tga_sim_nesil, g_tga_scene_cur);
	g_tga_sim_nesil = nullptr;
	g_tga_sim_needs_commit = false;
	g_tga_butce_n_pub.store(-1, std::memory_order_relaxed);
}

/* Joins the thread, fades the world output (real-time engines), shuts the
mixer thread out, frees every slot and releases everything, all before it
returns: the offline rebuild and the engine shutdown. A real-time rebuild
goes through tga_sim_yk_adim instead. */
static void tga_sim_teardown(bool keep_registry) {
	if (g_tga_sim && !g_tga_nrt && g_tga_system && g_tga_refl_dunya_aktif.load(std::memory_order_acquire)) {
		/* The world DSP ramps its output to silence over 25 ms and says so;
		bounded, in case the mixer is not running. */
		g_tga_refl_sondu.store(false, std::memory_order_release);
		g_tga_refl_sondur.store(true, std::memory_order_release);
		const auto t0 = std::chrono::steady_clock::now();
		while (!g_tga_refl_sondu.load(std::memory_order_acquire)
			&& std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(200))
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	if (g_tga_sim_thread.joinable()) {
		g_tga_sim_quit.store(true, std::memory_order_release);
		tga_sim_wake();
		g_tga_sim_thread.join();
	}
	g_tga_sim_quit.store(false, std::memory_order_release);
	g_tga_sim_live.store(false, std::memory_order_seq_cst);
	tga_sim_quiesce();
	tga_sim_defter_sok(keep_registry);
	tga_sim_release_objects();
	tga_sim_bayrak_sifirla();
}

/* One build: the settings it was made from, the simulator, the world-level
objects and, for a real-time rebuild, the first sources (already added to the
simulator) and pool entries, so the update that installs it creates nothing. */
struct tga_sim_kurulum {
	int type = 2, rays = 0, cap = 0;
	float dur = 0.0f, hyb = 0.0f;
	bool mixer_on = true;
	unsigned int ayar_nesil = 0;
	int on_kaynak = 0;
	bool ok = false;
	tga_sim_cop c;
};

/* Game thread: the settings as they are now. */
static void tga_sim_kurulum_oku(tga_sim_kurulum& k) {
	k.ayar_nesil = g_tga_ayar_nesil.load(std::memory_order_relaxed);
	k.type = g_tga_refl_type.load(std::memory_order_relaxed);
	k.rays = g_tga_refl_rays.load(std::memory_order_relaxed);
	k.dur = g_tga_refl_duration.load(std::memory_order_relaxed);
	k.hyb = g_tga_refl_hybrid.load(std::memory_order_relaxed);
	if (k.hyb > k.dur) k.hyb = k.dur;
	k.cap = g_tga_refl_sources.load(std::memory_order_relaxed);
	k.mixer_on = g_tga_refl_mixer_on.load(std::memory_order_relaxed);
}

/* Any thread: makes everything a build owns, touching no global. On failure
frees what it made and leaves ok false. */
static void tga_sim_kurulum_yap(tga_sim_kurulum& k) {
	k.ok = false;
	tga_sim_cop& c = k.c;
	IPLSimulationSettings ss{};
	/* Reflections only: the direct path has its own simulator (THE STEAM
	DIRECT PATH below), so nothing runs RunDirect on this one. */
	ss.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
	ss.sceneType = IPL_SCENETYPE_DEFAULT;
	ss.reflectionType = (IPLReflectionEffectType)k.type;
	ss.maxNumRays = k.rays;
	ss.numDiffuseSamples = 128;
	ss.maxDuration = k.dur;
	ss.maxOrder = 2;
	ss.maxNumSources = k.cap;
	/* Half the cores, 1..8, below normal priority (REAL TIME): the
	reflection run must not starve the game or the mixer. */
	unsigned int hw = std::thread::hardware_concurrency() / 2;
	ss.numThreads = (int)(hw < 1 ? 1 : (hw > 8 ? 8 : hw));
	ss.samplingRate = tga_phonon_sample_rate();
	ss.frameSize = tga_phonon_frame_size();
#ifdef _WIN32
	std::vector<DWORD> once;
	tga_thread_kimlikleri(once);
#endif
	if (iplSimulatorCreate(g_tga_ipl, &ss, &c.sim) != IPL_STATUS_SUCCESS) {
		c.sim = nullptr;
		return;
	}
#ifdef _WIN32
	tga_yeni_threadler_dusuk(once);
#endif
	const int frame = tga_phonon_frame_size();
	const int ir = tga_refl_ir_boyu_icin(k.type, k.dur, k.hyb);
	if (k.type == IPL_REFLECTIONEFFECTTYPE_CONVOLUTION && k.mixer_on) {
		IPLReflectionEffectSettings rs{};
		rs.type = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
		rs.irSize = ir;
		rs.numChannels = 9;
		if (iplReflectionMixerCreate(g_tga_ipl, &g_tga_ipl_settings, &rs, &c.mixer) != IPL_STATUS_SUCCESS)
			c.mixer = nullptr;
	}
	IPLAmbisonicsDecodeEffectSettings ds{};
	ds.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
	ds.hrtf = g_tga_hrtf.load(std::memory_order_relaxed);
	ds.maxOrder = 2;
	if (iplAmbisonicsDecodeEffectCreate(g_tga_ipl, &g_tga_ipl_settings, &ds, &c.dec) != IPL_STATUS_SUCCESS)
		c.dec = nullptr;
	iplAudioBufferAllocate(g_tga_ipl, 9, frame, &c.toplam);
	iplAudioBufferAllocate(g_tga_ipl, 9, frame, &c.karisim);
	iplAudioBufferAllocate(g_tga_ipl, 2, frame, &c.cikis);
	if (!c.dec || !c.toplam.data || !c.karisim.data || !c.cikis.data) {
		tga_sim_cop_sil(c);
		return;
	}
	/* The first sources and entries; a failure here only means fewer. The
	simulator is nobody else's yet, so adding needs no gate. */
	for (int i = 0; i < k.on_kaynak && i < k.cap; i++) {
		IPLSourceSettings srs{};
		srs.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
		IPLSource s = nullptr;
		if (iplSourceCreate(c.sim, &srs, &s) != IPL_STATUS_SUCCESS) break;
		iplSourceAdd(s, c.sim);
		c.ekli.push_back(s);
	}
	for (int i = 0; i < k.on_kaynak && i < k.cap; i++) {
		tga_refl_giris* e = tga_refl_giris_yap_icin(k.type, ir);
		if (!e) break;
		c.giris.push_back(e);
	}
	k.ok = true;
}

/* Game thread, nothing live: installs a finished build and starts its
reflection thread. */
static void tga_sim_kurulum_kur(tga_sim_kurulum& k) {
	tga_sim_cop& c = k.c;
	g_tga_sim = c.sim;
	g_tga_refl_mixer = c.mixer;
	g_tga_refl_dec = c.dec;
	g_tga_refl_toplam = c.toplam;
	g_tga_refl_karisim = c.karisim;
	g_tga_refl_cikis = c.cikis;
	g_tga_sim_built_type.store(k.type, std::memory_order_relaxed);
	g_tga_sim_built_rays.store(k.rays, std::memory_order_relaxed);
	g_tga_sim_built_duration.store(k.dur, std::memory_order_relaxed);
	g_tga_sim_built_hybrid.store(k.hyb, std::memory_order_relaxed);
	g_tga_sim_cap.store(k.cap, std::memory_order_relaxed);
	const auto simdi = std::chrono::steady_clock::now();
	for (size_t i = 0; i < c.ekli.size(); i++) {
		g_tga_sim_src[i].store(c.ekli[i], std::memory_order_seq_cst);
		g_tga_src_bekle[i] = true;
		g_tga_src_ekli[i] = false;
		g_tga_src_bos[i] = simdi;
	}
	for (size_t i = 0; i < c.giris.size(); i++) {
		c.giris[i]->bos_zaman = simdi;
		g_tga_havuz[i].store(c.giris[i], std::memory_order_seq_cst);
		g_tga_havuz_bos.push_back((int)(c.giris.size() - 1 - i));
	}
	c = tga_sim_cop{};
	g_tga_kurulan_nesil = k.ayar_nesil;
	tga_scene_birakildi(g_tga_sim_nesil, g_tga_scene_cur);
	g_tga_sim_nesil = nullptr;
	g_tga_sim_needs_commit = true;
	g_tga_sim_ready.store(false, std::memory_order_release);
	g_tga_sim_hold.store(false, std::memory_order_release);
	g_tga_sim_quit.store(false, std::memory_order_release);
	g_tga_sim_thread_bitti.store(false, std::memory_order_release);
	try {
		g_tga_sim_thread = std::thread(tga_sim_thread_main);
	} catch (...) {
		tga_sim_release_objects();
		g_tga_sim_cap.store(0, std::memory_order_relaxed);
		return;
	}
	const unsigned int ep = g_tga_sim_epoch.fetch_add(1, std::memory_order_relaxed) + 1;
	/* The budget starts from the learned cost (REAL TIME); spares may be made
	for this build from now on. */
	if (tga_sim_async()) {
		g_tga_butce_n = tga_refl_butce_hesap(tga_refl_giris_tahmin(tga_refl_ir_boyu()));
		g_tga_butce_artis = std::chrono::steady_clock::now();
		g_tga_butce_n_pub.store(g_tga_butce_n, std::memory_order_relaxed);
		g_tga_yedek_etiket.store(ep ? ep : 1, std::memory_order_release);
	}
	g_tga_sim_live.store(true, std::memory_order_seq_cst);
}

/* Game thread, engine up. Builds the simulator and the world-level objects
only - no source, no pool entry. A simulator that cannot be built leaves the
engine working without reflections: never a failure. */
static void tga_sim_build() {
	if (g_tga_sim || !tga_phonon_ready()) return;
	tga_sim_kurulum k;
	tga_sim_kurulum_oku(k);
	tga_sim_kurulum_yap(k);
	if (k.ok) tga_sim_kurulum_kur(k);
}

/* A setting changed: rebuild with it, keeping the registered sounds. Blocks
for at most the run in progress plus the 25 ms output fade. */
static void tga_sim_rebuild() {
	if (!g_tga_sim) return;
	tga_sim_teardown(true);
	/* Alive only for a ring-out while reflections are off: nothing wants a new
	simulator then. */
	if (g_tga_reflections.load(std::memory_order_relaxed)) tga_sim_build();
}

/* Engine init: builds only when reflections are already wanted. */
static void tga_sim_start() {
	if (g_tga_reflections.load(std::memory_order_relaxed)) tga_sim_build();
}

/* Called before tga_scene_release_phonon, after HS_System_Close: nothing
simulates or mixes while everything goes. */
static void tga_dsim_teardown();
static std::atomic<tga_sim_kurulum*> g_tga_yk_hazir{nullptr};
static void tga_sim_stop() {
	/* The direct simulator first: its sources hang off registry entries that
	the reflection teardown is about to drop. */
	tga_dsim_teardown();
	/* A real-time rebuild in progress ends here: no spare is made any more,
	the worker runs what is queued (releases, a build) and stops, and a build
	that finished but was never installed is freed. */
	g_tga_yedek_etiket.store(0, std::memory_order_release);
	tga_isci_bitir();
	tga_sim_kurulum* k = g_tga_yk_hazir.exchange(nullptr);
	if (k) {
		tga_sim_cop_sil(k->c);
		delete k;
	}
	g_tga_yk_evre = 0;
	tga_sim_teardown(false);
	g_tga_rt_zorla.store(false, std::memory_order_relaxed);
}

/* A PROCESS THAT EXITS WITH THE ENGINE STILL UP. A game may call exit()
without tga_engine_shutdown. The workers must be STOPPED AND JOINED here,
not detached: measured 2026-12-21, detaching left the worker waiting on
g_tga_isci_cv while the static destructors destroyed that condition
variable, and pthread_cond_destroy then blocked forever - the process
never exited (scene built + one tga_update was enough; the robot's
850 s shutdown hang). The HRTF profile worker had the same class of bug
the other way: still joinable at exit, its destructor called
std::terminate (measured abort after a SOFA profile load).
Order matters: reflection thread first (it holds the gate the worker's
source jobs take), then the worker (queued jobs run out: scene builds
and releases are bounded), then the HRTF loader (pending request
dropped, current load finishes). All three objects and their mutexes
are declared before this guard, so they are destroyed after it.
THIS COVERS PROCESS EXIT ONLY. A FreeLibrary of the plugin with the
engine still up is not covered: joining under the loader lock can
deadlock against a worker needing that lock to leave, and detaching
would leave it running code that is being unmapped. NVGT never unloads
a plugin before exit, and tga_engine_shutdown joins everything
properly; that shutdown is the contract for unloading. */
struct tga_sim_exit_guard {
	~tga_sim_exit_guard() {
		const std::thread::id self = std::this_thread::get_id();
		if (g_tga_sim_thread.joinable()) {
			g_tga_sim_quit.store(true, std::memory_order_release);
			tga_sim_wake();
			if (g_tga_sim_thread.get_id() == self)
				g_tga_sim_thread.detach();
			else
				g_tga_sim_thread.join();
		}
		if (g_tga_isci.joinable() && g_tga_isci.get_id() == self)
			g_tga_isci.detach();
		else
			tga_isci_bitir();
		if (g_tga_hrtf_worker.joinable()) {
			{
				std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
				g_tga_hrtf_has_pending = false;
			}
			if (g_tga_hrtf_worker.get_id() == self)
				g_tga_hrtf_worker.detach();
			else
				g_tga_hrtf_worker.join();
		}
	}
};
static tga_sim_exit_guard g_tga_sim_exit_guard;

/* ---- per-frame update (game thread) ---- */

/* Gated: a source for every slot holder that has none, and retirement of
sources unused for TGA_SIM_BOS_SURE. Returns whether the simulator's source
set changed. */
static bool tga_sim_sources_gated() {
	bool degisti = false;
	const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
	const auto simdi = std::chrono::steady_clock::now();
	const bool async = tga_sim_async();
	if (!g_tga_src_ertele.empty() && tga_sim_serbest()) {
		for (size_t i = 0; i < g_tga_src_ertele.size(); i++) {
			iplSourceRemove(g_tga_src_ertele[i], g_tga_sim);
			g_tga_src_birak.push_back(g_tga_src_ertele[i]);
		}
		g_tga_src_ertele.clear();
		degisti = true;
	}
	int eksik = 0;
	for (int i = 0; i < cap; i++) {
		IPLSource s = g_tga_sim_src[i].load(std::memory_order_relaxed);
		if (g_tga_sim_owner[i] && !s) {
			if (async) {
				/* A spare from the worker, or none yet (REAL TIME). */
				s = tga_yedek_src_al();
				if (!s) { eksik++; continue; }
			} else {
				IPLSourceSettings srs{};
				srs.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
				if (iplSourceCreate(g_tga_sim, &srs, &s) != IPL_STATUS_SUCCESS) continue;
			}
			iplSourceAdd(s, g_tga_sim);
			g_tga_sim_src[i].store(s, std::memory_order_seq_cst);
			g_tga_src_bekle[i] = true;
			degisti = true;
		} else if (s && !g_tga_sim_owner[i]
			&& std::chrono::duration<double>(simdi - g_tga_src_bos[i]).count()
				> (double)g_tga_sim_bos_sure.load(std::memory_order_relaxed)) {
			/* Unpublish; once no mixer callback can still hold it (now, or a
			later update - never a wait here), take it out; the object itself
			goes after the commit. */
			g_tga_src_nesil[i].fetch_add(1, std::memory_order_seq_cst);
			g_tga_sim_src[i].store(nullptr, std::memory_order_seq_cst);
			g_tga_src_ekli[i] = false;
			g_tga_src_bekle[i] = false;
			if (tga_sim_serbest()) {
				iplSourceRemove(s, g_tga_sim);
				g_tga_src_birak.push_back(s);
				degisti = true;
			} else {
				g_tga_src_ertele.push_back(s);
			}
		}
	}
	if (eksik > 0) tga_yedek_src_iste(eksik);
	return degisti;
}

/* Released sources, after the commit that took them out: on the worker in
real time (a full-length IR each), here offline. */
static void tga_sim_birak_serbest() {
	if (g_tga_src_birak.empty()) return;
	if (tga_sim_async()) {
		std::vector<IPLSource> v;
		v.swap(g_tga_src_birak);
		tga_isci_ekle([v]() mutable { for (size_t i = 0; i < v.size(); i++) iplSourceRelease(&v[i]); });
	} else {
		for (size_t i = 0; i < g_tga_src_birak.size(); i++) iplSourceRelease(&g_tga_src_birak[i]);
	}
	g_tga_src_birak.clear();
}

/* ---- the budget (game thread, REAL TIME) ----
 *
 * Every update: the world DSP's measured cost per entry for this build, once
 * it holds 16 frames, else the learned estimate, becomes the number of
 * entries the budget fits. A fall applies at once; a rise one step (a
 * quarter, at least one) per 250 ms, so a noisy measurement cannot make the
 * reflecting set swing. */
static void tga_refl_butce_guncelle() {
	if (!tga_sim_async() || !g_tga_sim) return;
	const unsigned int ep = g_tga_sim_epoch.load(std::memory_order_relaxed);
	const int ir = tga_refl_ir_boyu();
	double per;
	if (g_tga_refl_giris_devir.load(std::memory_order_acquire) == ep
		&& g_tga_refl_giris_ornek.load(std::memory_order_relaxed) >= 16) {
		per = (double)g_tga_refl_giris_ns.load(std::memory_order_relaxed);
		const int f = tga_phonon_frame_size();
		if (per > 0.0) g_tga_butce_ns_ornek = (float)(per / (double)(ir > f ? ir : f));
	} else {
		per = tga_refl_giris_tahmin(ir);
	}
	const int hedef = tga_refl_butce_hesap(per);
	const auto simdi = std::chrono::steady_clock::now();
	if (hedef < g_tga_butce_n) {
		g_tga_butce_n = hedef;
		g_tga_butce_artis = simdi;
	} else if (hedef > g_tga_butce_n && simdi - g_tga_butce_artis >= std::chrono::milliseconds(250)) {
		const int adim = g_tga_butce_n / 4 > 1 ? g_tga_butce_n / 4 : 1;
		g_tga_butce_n = (g_tga_butce_n + adim < hedef) ? g_tga_butce_n + adim : hedef;
		g_tga_butce_artis = simdi;
	}
	g_tga_butce_n_pub.store(g_tga_butce_n, std::memory_order_relaxed);
}

/* ---- the real-time rebuild (game thread) ----
 *
 * A new simulator is wanted (a setting changed) or the old one is done with
 * (switched off, tails rung out). Across updates, never waiting:
 *   1  the world output fades (25 ms) and the reflection thread is asked to
 *      end after its run; nothing structural happens meanwhile
 *   2  the thread has ended (joined at once) and the mixer is shut out; once
 *      no callback is inside, the slots are freed and everything the old
 *      simulator owns goes to the worker to be freed
 *   3  the worker builds the new one with as many sources and entries as
 *      there were reflecting sounds (within the cap and the budget); the
 *      update that finds it done installs it.
 * Returns whether the rebuild owns this update (the normal work skips it). A
 * setting changed meanwhile simply makes the next one. */
static void tga_sim_yk_kur_baslat(int tutan) {
	tga_sim_kurulum* k = new (std::nothrow) tga_sim_kurulum();
	if (!k) return;
	tga_sim_kurulum_oku(*k);
	int on = tutan < k->cap ? tutan : k->cap;
	const int b = tga_refl_butce_hesap(tga_refl_giris_tahmin(tga_refl_ir_boyu_icin(k->type, k->dur, k->hyb)));
	if (on > b) on = b;
	k->on_kaynak = on < 0 ? 0 : on;
	g_tga_yk_evre = 3;
	tga_isci_ekle([k] {
		tga_sim_kurulum_yap(*k);
		g_tga_yk_hazir.store(k, std::memory_order_release);
	});
}

static bool tga_sim_yk_adim() {
	if (g_tga_yk_evre == 0) {
		if (!g_tga_sim) {
			const unsigned int n = g_tga_ayar_nesil.load(std::memory_order_relaxed);
			if (!g_tga_reflections.load(std::memory_order_relaxed) || !tga_phonon_ready()
				|| n == g_tga_basarisiz_nesil) return false;
			tga_sim_yk_kur_baslat((int)g_tga_sim_reg.size());
			return true;
		}
		const bool degisti = g_tga_ayar_nesil.load(std::memory_order_relaxed) != g_tga_kurulan_nesil;
		const bool bitti = !g_tga_reflections.load(std::memory_order_relaxed)
			&& g_tga_havuz_aktif.load(std::memory_order_relaxed) == 0
			&& !g_tga_refl_dunya_aktif.load(std::memory_order_acquire);
		if (!degisti && !bitti) return false;
		if (!g_tga_nrt && g_tga_system && g_tga_refl_dunya_aktif.load(std::memory_order_acquire)) {
			g_tga_refl_sondu.store(false, std::memory_order_release);
			g_tga_refl_sondur.store(true, std::memory_order_release);
		}
		g_tga_sim_quit.store(true, std::memory_order_release);
		tga_sim_wake();
		g_tga_yk_t0 = std::chrono::steady_clock::now();
		g_tga_yk_evre = 1;
	}
	if (g_tga_yk_evre == 1) {
		/* The fade is bounded, in case the mixer is not running. */
		const bool soldu = !g_tga_refl_sondur.load(std::memory_order_acquire)
			|| g_tga_refl_sondu.load(std::memory_order_acquire)
			|| !g_tga_refl_dunya_aktif.load(std::memory_order_acquire)
			|| std::chrono::steady_clock::now() - g_tga_yk_t0 > std::chrono::milliseconds(200);
		const bool durdu = !g_tga_sim_thread.joinable() || g_tga_sim_thread_bitti.load(std::memory_order_acquire);
		if (!soldu || !durdu) return true;
		if (g_tga_sim_thread.joinable()) g_tga_sim_thread.join();
		g_tga_sim_quit.store(false, std::memory_order_release);
		g_tga_sim_live.store(false, std::memory_order_seq_cst);
		g_tga_yk_evre = 2;
	}
	if (g_tga_yk_evre == 2) {
		if (!tga_sim_serbest()) return true;
		const int tutan = g_tga_sim_count;
		tga_sim_defter_sok(true);
		tga_sim_cop* c = new (std::nothrow) tga_sim_cop();
		if (c) {
			tga_sim_cop_topla(*c);
			tga_isci_ekle([c] { tga_sim_cop_sil(*c); delete c; });
		} else {
			tga_sim_release_objects();
		}
		tga_sim_bayrak_sifirla();
		g_tga_yk_evre = 0;
		if (g_tga_reflections.load(std::memory_order_relaxed)) tga_sim_yk_kur_baslat(tutan);
		return true;
	}
	/* 3: building. */
	tga_sim_kurulum* k = g_tga_yk_hazir.exchange(nullptr, std::memory_order_acq_rel);
	if (!k) return true;
	g_tga_yk_evre = 0;
	if (k->ok) tga_sim_kurulum_kur(*k);
	else g_tga_basarisiz_nesil = k->ayar_nesil;
	if (!g_tga_sim) tga_sim_cop_sil(k->c);
	delete k;
	return true;
}

/* The reflection half of tga_sim_update. wait = false from tga_update (never
blocks on a run), true from tga_render (offline, deterministic). */
static void tga_sim_update_refl(bool wait) {
	if (tga_sim_async()) {
		if (tga_sim_yk_adim()) return;
		tga_refl_butce_guncelle();
	}
	if (!g_tga_sim) return;
	const bool wanted = tga_sim_wanted();
	tga_sim_select(wanted);
	tga_refl_havuz_topla();
	/* Switched off and every tail has rung out: give it all back. The steam
	direct path has its own simulator, so it never keeps this one alive. */
	if (!wanted && g_tga_havuz_aktif.load(std::memory_order_relaxed) == 0
		&& !g_tga_refl_dunya_aktif.load(std::memory_order_acquire)) {
		tga_sim_teardown(true);
		return;
	}
	const int cap = g_tga_sim_cap.load(std::memory_order_relaxed);
	for (int i = 0; i < cap; i++)
		if (g_tga_sim_owner[i]) tga_sim_publish(i, g_tga_sim_owner[i]);

	std::unique_lock<std::mutex> gate(g_tga_sim_gate, std::defer_lock);
	if (wait) gate.lock();
	else (void)gate.try_lock();
	if (gate.owns_lock()) {
		const bool was_held = g_tga_sim_hold.exchange(false, std::memory_order_acq_rel);
		bool commit = g_tga_sim_needs_commit;
		if (tga_sim_sources_gated()) commit = true;
		/* The adopted generation, already committed by the builder: switching
		to it is a SetScene, never a scene edit. */
		tga_scene_nesil* eski = nullptr;
		const auto ts = std::chrono::steady_clock::now();
		if (g_tga_scene_cur && g_tga_scene_cur != g_tga_sim_nesil) {
			iplSimulatorSetScene(g_tga_sim, g_tga_scene_cur->scene);
			eski = g_tga_sim_nesil;
			g_tga_sim_nesil = g_tga_scene_cur;
			g_tga_sim_scale.store(g_tga_sim_nesil->k, std::memory_order_relaxed);
			commit = true;
		}
		/* ONE simulator commit per update, whatever changed. Sources added
		before it join the committed set with it. */
		bool now_ready = false;
		if (commit && g_tga_sim_nesil) {
			iplSimulatorCommit(g_tga_sim);
			g_tga_sim_needs_commit = false;
			now_ready = !g_tga_sim_ready.exchange(true, std::memory_order_acq_rel);
			for (int i = 0; i < cap; i++) {
				if (g_tga_src_bekle[i]) { g_tga_src_ekli[i] = true; g_tga_src_bekle[i] = false; }
			}
			tga_sim_birak_serbest();
			/* The previous generation: no run can trace it after this commit. */
			if (eski || now_ready) tga_scene_oyun_us(ts);
			tga_scene_birakildi(eski, g_tga_scene_cur);
		} else if (commit) {
			g_tga_sim_needs_commit = true;
		}
		gate.unlock();
		if (was_held || now_ready) tga_sim_wake();
	} else {
		bool bekleyen = g_tga_sim_needs_commit || g_tga_scene_cur != g_tga_sim_nesil;
		for (int i = 0; i < cap && !bekleyen; i++)
			if (g_tga_sim_owner[i] && !g_tga_sim_src[i].load(std::memory_order_relaxed)) bekleyen = true;
		if (bekleyen) g_tga_sim_hold.store(true, std::memory_order_release);
	}
	/* No direct run on this simulator: the steam direct path has its own
	(tga_dsim_update), which covers every positioned sound, not only the
	reflection slots. */
}

/* ---- THE STEAM DIRECT PATH ----
 *
 * king_phonon_propagation chooses the dry path's direct model. false is
 * `hand`: tg_audio's distance curve and the script's occlusion (cutoff and
 * dB), exactly the chain before this existed. true is `steam`: the distance
 * curve stays ours, the script's occlusion is ignored, and Steam Audio's
 * occlusion, transmission and air absorption are applied instead, smoothed
 * per block (tga_dsp.h, tga_steam_adim).
 *
 * ITS OWN SIMULATOR, DIRECT ONLY. Not the reflection simulator: that one is
 * built with reflections, rebuilt by every reflection setting and released
 * when reflections go off, and its sources carry a full-length IR each (MBs).
 * This one is created with IPL_SIMULATIONFLAGS_DIRECT alone, so neither it
 * nor its sources allocate any reflection state - a direct source is a few
 * KB (measured in 40b_steam_dogrudan). It exists only while steam is on AND a
 * committed scene exists: with no geometry there is nothing to occlude, and
 * air absorption needs no simulator (the DSP computes it from the distance).
 *
 * EVERY POSITIONED SOUND gets a source - every registered spatialiser - not
 * the nearest N. Sources are pooled: a sound that leaves hands its source
 * back with its inputs switched off, the next sound takes it without a
 * simulator commit, and one unused for sound_reflection_idle_release seconds
 * is removed. A sound that is not sounding (ended, paused) or is out of range
 * keeps its source but is not simulated, so the frame costs what is audible.
 * Only DIEGETIC sounds (tga_sim_diegetik: the diegetic bus, world, ambience,
 * voice, radio) are simulated at all; a positioned interface or music sound keeps
 * the hand chain in either mode (tga_dsp.h, tga_steam_bu_ses).
 *
 * NOTHING MOVED, NOTHING SIMULATED. Every audible diegetic sound is simulated
 * every frame, with no budget, EXCEPT one for which nothing at all changed
 * since its last simulation: its position, the listener's pose, the scene
 * generation, the scale and the occlusion samples. Its published values are
 * then still exact. The global part is one stamp (g_tga_dsim_damga) that
 * rises whenever any of those changes; a skipped source has its inputs
 * switched off for the frame, which Steam Audio's RunDirect passes over
 * without a ray.
 *
 * THE PRIME. A sound played between two updates would otherwise meet its
 * first blocks with no simulated values - a gunshot behind a wall would play
 * its attack unoccluded. So tga_sim_attach, still on the game thread and with
 * the channel still paused, simulates that one sound at once on a separate
 * one-source simulator sharing the committed scene (one ray plus the
 * transmission rays), and the DSP's first block adopts those values. The
 * next update simulates it normally and the DSP glides to that.
 *
 * ALL ON THE GAME THREAD, in tga_sim_update (and the prime, in attach):
 * source assignment, commit, inputs, iplSimulatorRunDirect and publishing
 * each sound's occlusion and transmission into its snapshot. No gate is
 * needed: nothing runs these simulators anywhere else, scene commits happen
 * on this thread too, and tracing a committed scene from here while the
 * reflection thread traces it is what Steam Audio allows for RunDirect beside
 * RunReflections. */
static std::atomic<bool> g_tga_steam_direct{false};
static IPLSimulator g_tga_dsim = nullptr;
static IPLScene g_tga_dsim_scene = nullptr;
static uint64_t g_tga_dsim_scene_gen = 0;
/* The stamp and what it was last computed from. */
static uint64_t g_tga_dsim_damga = 1;
static IPLCoordinateSpace3 g_tga_dsim_son_dinleyici{};
static float g_tga_dsim_son_k = 0.0f;
static int g_tga_dsim_son_ornek = 0;
/* The prime: a one-source simulator, its source, and the scene it was last
committed with. */
static IPLSimulator g_tga_psim = nullptr;
static IPLSource g_tga_psrc = nullptr;
static IPLScene g_tga_psim_scene = nullptr;
static uint64_t g_tga_psim_gen = 0;
struct tga_dsim_bos {
	IPLSource s;
	std::chrono::steady_clock::time_point t;
};
/* Free sources: in the committed set, inputs off. */
static std::vector<tga_dsim_bos> g_tga_dsim_bos;
/* Removed, released after the next commit. */
static std::vector<IPLSource> g_tga_dsim_birak;
static int g_tga_dsim_kaynak = 0;
static int g_tga_dsim_aktif = 0;
static std::atomic<unsigned int> g_tga_dsim_us{0};

/* OCCLUSION SAMPLES, script-visible (sound_occlusion_samples, 1..16): 1 is
a single ray (raycast occlusion, 0 or 1, smoothed by the DSP's glide); more
makes the source a sphere of TGA_DSIM_YARICAP metres sampled at that many
points (volumetric), so a sound passing a door frame or a wall's end fades
by geometry rather than only by the glide. The game thread pays per sample
and per sound every frame - measured in 40b_steam_dogrudan, numbers in the
Task 4 report. Read per frame; the simulator is built for the maximum. */
static const float TGA_DSIM_YARICAP = 0.5f;
static const int TGA_DSIM_ORNEK = 16;
static std::atomic<int> g_tga_dsim_ornek{1};
static int tga_get_occlusion_samples() { return g_tga_dsim_ornek.load(std::memory_order_relaxed); }
static void tga_set_occlusion_samples(int v) {
	g_tga_dsim_ornek.store(v < 1 ? 1 : (v > TGA_DSIM_ORNEK ? TGA_DSIM_ORNEK : v), std::memory_order_relaxed);
}
/* Surfaces whose transmission counts, nearest the listener first: a box
wall is two faces, so two walls are four. */
static const int TGA_DSIM_GECIRIM = 4;

static bool tga_get_steam_direct() { return g_tga_steam_direct.load(std::memory_order_relaxed); }
static void tga_dsim_teardown();
/* Game thread. On: built lazily by the next update that finds a committed
scene. Off: released at once - the DSP never touches the simulator, it only
reads the snapshot values, which are marked stale here. */
static void tga_set_steam_direct(bool v) {
	g_tga_steam_direct.store(v, std::memory_order_relaxed);
	if (!v && (g_tga_dsim || g_tga_psim)) tga_dsim_teardown();
}
static bool tga_direct_sim_exists() { return g_tga_dsim != nullptr; }
static int tga_direct_source_objects() { return g_tga_dsim_kaynak; }
static int tga_direct_sources_active() { return g_tga_dsim_aktif; }
static unsigned int tga_direct_run_us() { return g_tga_dsim_us.load(std::memory_order_relaxed); }

/* The sound leaves: its source goes back to the free list with its inputs
off. ITS SNAPSHOT KEEPS ITS VALUES. stop() detaches before its 10 ms fade,
and the DSP keeps running through that fade: with the values cleared it would
glide toward "unoccluded" and the fade of a sound behind a wall would tick
through it. The next attach overwrites them (tga_dsim_hazirla) or clears
them, so a replay never inherits the previous play's. */
static void tga_dsim_kaynak_birak(tga_sim_entry& e) {
	e.d_gecerli = false;
	if (!e.dsrc) return;
	if (e.dsrc_on && g_tga_dsim) {
		IPLSimulationInputs in{};
		iplSourceSetInputs(e.dsrc, IPL_SIMULATIONFLAGS_DIRECT, &in);
	}
	g_tga_dsim_bos.push_back(tga_dsim_bos{e.dsrc, std::chrono::steady_clock::now()});
	e.dsrc = nullptr;
	e.dsrc_on = false;
}

static void tga_dsim_teardown() {
	for (size_t i = 0; i < g_tga_sim_reg.size(); i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		e.space->steam_ok.store(false, std::memory_order_release);
		if (e.dsrc) {
			if (g_tga_dsim) iplSourceRemove(e.dsrc, g_tga_dsim);
			iplSourceRelease(&e.dsrc);
		}
		e.dsrc = nullptr;
		e.dsrc_on = false;
		e.d_gecerli = false;
	}
	for (size_t i = 0; i < g_tga_dsim_bos.size(); i++) {
		if (g_tga_dsim) iplSourceRemove(g_tga_dsim_bos[i].s, g_tga_dsim);
		iplSourceRelease(&g_tga_dsim_bos[i].s);
	}
	g_tga_dsim_bos.clear();
	for (size_t i = 0; i < g_tga_dsim_birak.size(); i++) iplSourceRelease(&g_tga_dsim_birak[i]);
	g_tga_dsim_birak.clear();
	if (g_tga_dsim) iplSimulatorRelease(&g_tga_dsim);
	g_tga_dsim = nullptr;
	g_tga_dsim_scene = nullptr;
	g_tga_dsim_scene_gen = 0;
	g_tga_dsim_kaynak = 0;
	g_tga_dsim_aktif = 0;
	g_tga_dsim_damga++;
	if (g_tga_psrc) {
		if (g_tga_psim) iplSourceRemove(g_tga_psrc, g_tga_psim);
		iplSourceRelease(&g_tga_psrc);
	}
	g_tga_psrc = nullptr;
	if (g_tga_psim) iplSimulatorRelease(&g_tga_psim);
	g_tga_psim = nullptr;
	g_tga_psim_scene = nullptr;
	g_tga_psim_gen = 0;
}

static void tga_dsim_build() {
	if (g_tga_dsim || !tga_phonon_ready()) return;
	IPLSimulationSettings ss{};
	ss.flags = IPL_SIMULATIONFLAGS_DIRECT;
	ss.sceneType = IPL_SCENETYPE_DEFAULT;
	ss.maxNumOcclusionSamples = TGA_DSIM_ORNEK;
	ss.samplingRate = tga_phonon_sample_rate();
	ss.frameSize = tga_phonon_frame_size();
	ss.numThreads = 1;
	if (iplSimulatorCreate(g_tga_ipl, &ss, &g_tga_dsim) != IPL_STATUS_SUCCESS) g_tga_dsim = nullptr;
	g_tga_dsim_scene = nullptr;
	g_tga_dsim_scene_gen = 0;
}

/* x, y, z: the source position in game units, already moved out of any box
it sits in (tga_sim_kaynak_konum). */
static void tga_dsim_fill_inputs(IPLSimulationInputs& in, float x, float y, float z, int ornek, float k) {
	in = IPLSimulationInputs{};
	in.flags = IPL_SIMULATIONFLAGS_DIRECT;
	in.directFlags = IPLDirectSimulationFlags(IPL_DIRECTSIMULATIONFLAGS_OCCLUSION | IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION);
	in.distanceAttenuationModel.type = IPL_DISTANCEATTENUATIONTYPE_DEFAULT;
	in.airAbsorptionModel.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
	in.occlusionType = ornek > 1 ? IPL_OCCLUSIONTYPE_VOLUMETRIC : IPL_OCCLUSIONTYPE_RAYCAST;
	in.occlusionRadius = TGA_DSIM_YARICAP;
	in.numOcclusionSamples = ornek;
	in.numTransmissionRays = TGA_DSIM_GECIRIM;
	in.source.right = IPLVector3{1.0f, 0.0f, 0.0f};
	in.source.up = IPLVector3{0.0f, 0.0f, 1.0f};
	in.source.ahead = IPLVector3{0.0f, 1.0f, 0.0f};
	in.source.origin = IPLVector3{x * k, y * k, z * k};
}

/* A source's outputs into its snapshot: values first, steam_ok last. */
static void tga_dsim_yayinla(tga_space_snapshot* sp, IPLSource src) {
	IPLSimulationOutputs o{};
	iplSourceGetOutputs(src, IPL_SIMULATIONFLAGS_DIRECT, &o);
	sp->steam_occ.store(std::isfinite(o.direct.occlusion) ? o.direct.occlusion : 1.0f, std::memory_order_relaxed);
	sp->steam_tr0.store(std::isfinite(o.direct.transmission[0]) ? o.direct.transmission[0] : 1.0f, std::memory_order_relaxed);
	sp->steam_tr1.store(std::isfinite(o.direct.transmission[1]) ? o.direct.transmission[1] : 1.0f, std::memory_order_relaxed);
	sp->steam_tr2.store(std::isfinite(o.direct.transmission[2]) ? o.direct.transmission[2] : 1.0f, std::memory_order_relaxed);
	sp->steam_ok.store(true, std::memory_order_release);
}

/* Defined in tga_dsp.h (included after this file). */
static float tga_attenuation_for(float sx, float sy, float sz, float volume_step);

/* THE PRIME (see the section comment): at attach, the sound's direct values
from one ray on the one-source simulator, so its first block is right. With
steam off, a non-diegetic bus, no committed scene or no finite position it
writes nothing and clears steam_ok instead - the previous play's values never
reach a replay. Game thread. */
static void tga_dsim_hazirla(tga_space_snapshot* sp) {
	sp->steam_ok.store(false, std::memory_order_release);
	if (!g_tga_steam_direct.load(std::memory_order_relaxed)
		|| !tga_sim_diegetik(sp->bus.load(std::memory_order_relaxed)) || !tga_phonon_ready()) return;
	IPLScene sc = tga_scene_committed();
	if (!sc) return;
	const float k = tga_scene_olcek();
	float x, y, z;
	tga_sim_kaynak_konum(sp, x, y, z);
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
	if (!g_tga_psim) {
		IPLSimulationSettings ss{};
		ss.flags = IPL_SIMULATIONFLAGS_DIRECT;
		ss.sceneType = IPL_SCENETYPE_DEFAULT;
		ss.maxNumOcclusionSamples = 1;
		ss.samplingRate = tga_phonon_sample_rate();
		ss.frameSize = tga_phonon_frame_size();
		ss.numThreads = 1;
		if (iplSimulatorCreate(g_tga_ipl, &ss, &g_tga_psim) != IPL_STATUS_SUCCESS) { g_tga_psim = nullptr; return; }
		IPLSourceSettings srs{};
		srs.flags = IPL_SIMULATIONFLAGS_DIRECT;
		if (iplSourceCreate(g_tga_psim, &srs, &g_tga_psrc) != IPL_STATUS_SUCCESS) {
			g_tga_psrc = nullptr;
			iplSimulatorRelease(&g_tga_psim);
			g_tga_psim = nullptr;
			return;
		}
		iplSourceAdd(g_tga_psrc, g_tga_psim);
		g_tga_psim_scene = nullptr;
		g_tga_psim_gen = 0;
	}
	const uint64_t gen = tga_scene_generation();
	if (sc != g_tga_psim_scene || gen != g_tga_psim_gen) {
		if (sc != g_tga_psim_scene) iplSimulatorSetScene(g_tga_psim, sc);
		g_tga_psim_scene = sc;
		g_tga_psim_gen = gen;
		iplSimulatorCommit(g_tga_psim);
	}
	IPLSimulationInputs in;
	tga_dsim_fill_inputs(in, x, y, z, 1, k);
	iplSourceSetInputs(g_tga_psrc, IPL_SIMULATIONFLAGS_DIRECT, &in);
	IPLSimulationSharedInputs si{};
	si.listener = tga_sim_listener_space(k);
	iplSimulatorSetSharedInputs(g_tga_psim, IPL_SIMULATIONFLAGS_DIRECT, &si);
	iplSimulatorRunDirect(g_tga_psim);
	tga_dsim_yayinla(sp, g_tga_psrc);
}

static void tga_dsim_update(float k) {
	if (!g_tga_steam_direct.load(std::memory_order_relaxed)) {
		if (g_tga_dsim || g_tga_psim) tga_dsim_teardown();
		g_tga_dsim_aktif = 0;
		g_tga_dsim_us.store(0, std::memory_order_relaxed);
		return;
	}
	IPLScene sc = tga_scene_committed();
	if (!sc) {
		g_tga_dsim_aktif = 0;
		g_tga_dsim_us.store(0, std::memory_order_relaxed);
		return;
	}
	const auto t0 = std::chrono::steady_clock::now();
	if (!g_tga_dsim) {
		tga_dsim_build();
		if (!g_tga_dsim) return;
		g_tga_dsim_damga++;
	}
	bool commit = false;
	if (sc != g_tga_dsim_scene) {
		iplSimulatorSetScene(g_tga_dsim, sc);
		g_tga_dsim_scene = sc;
		commit = true;
		g_tga_dsim_damga++;
	}
	const uint64_t gen = tga_scene_generation();
	if (gen != g_tga_dsim_scene_gen) {
		g_tga_dsim_scene_gen = gen;
		commit = true;
		g_tga_dsim_damga++;
	}
	/* The rest of the stamp: the listener's pose, the scale, the samples. */
	const IPLCoordinateSpace3 dinleyici = tga_sim_listener_space(k);
	const int ornek = g_tga_dsim_ornek.load(std::memory_order_relaxed);
	if (std::memcmp(&dinleyici, &g_tga_dsim_son_dinleyici, sizeof(dinleyici)) != 0
		|| k != g_tga_dsim_son_k || ornek != g_tga_dsim_son_ornek) {
		g_tga_dsim_son_dinleyici = dinleyici;
		g_tga_dsim_son_k = k;
		g_tga_dsim_son_ornek = ornek;
		g_tga_dsim_damga++;
	}
	/* Who is simulated this frame: diegetic, sounding, finite, in range -
	and of those, only a sound for which something changed. */
	const size_t n = g_tga_sim_reg.size();
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		const tga_space_snapshot* sp = e.space.get();
		const float x = sp->x.load(std::memory_order_relaxed);
		const float y = sp->y.load(std::memory_order_relaxed);
		const float z = sp->z.load(std::memory_order_relaxed);
		HS_BOOL playing = 0, paused = 0;
		bool ister = tga_sim_diegetik(sp->bus.load(std::memory_order_relaxed))
			&& e.ch && HS_Channel_IsPlaying(e.ch, &playing) == HS_OK && playing
			&& HS_Channel_GetPaused(e.ch, &paused) == HS_OK && !paused
			&& std::isfinite(x) && std::isfinite(y) && std::isfinite(z)
			&& tga_attenuation_for(x, y, z, sp->volume_step.load(std::memory_order_relaxed)) > 0.0f;
		e.d_ister = ister;
		if (ister && !e.dsrc) {
			e.d_gecerli = false;
			if (!g_tga_dsim_bos.empty()) {
				e.dsrc = g_tga_dsim_bos.back().s;
				g_tga_dsim_bos.pop_back();
			} else {
				IPLSourceSettings srs{};
				srs.flags = IPL_SIMULATIONFLAGS_DIRECT;
				IPLSource s = nullptr;
				if (iplSourceCreate(g_tga_dsim, &srs, &s) == IPL_STATUS_SUCCESS) {
					iplSourceAdd(s, g_tga_dsim);
					e.dsrc = s;
					g_tga_dsim_kaynak++;
					commit = true;
				} else {
					e.d_ister = false;
				}
			}
		}
		e.d_simule = e.d_ister && e.dsrc && (!e.d_gecerli || e.d_damga != g_tga_dsim_damga
			|| x != e.d_x || y != e.d_y || z != e.d_z);
		if (e.d_simule) {
			e.d_x = x;
			e.d_y = y;
			e.d_z = z;
		} else if (e.dsrc && e.dsrc_on) {
			/* Not this frame: RunDirect passes a source with no direct flags. */
			IPLSimulationInputs off{};
			iplSourceSetInputs(e.dsrc, IPL_SIMULATIONFLAGS_DIRECT, &off);
			e.dsrc_on = false;
		}
	}
	/* Free sources unused for the idle time go. */
	const auto simdi = std::chrono::steady_clock::now();
	const double bos_sure = (double)g_tga_sim_bos_sure.load(std::memory_order_relaxed);
	for (size_t i = 0; i < g_tga_dsim_bos.size();) {
		if (std::chrono::duration<double>(simdi - g_tga_dsim_bos[i].t).count() > bos_sure) {
			iplSourceRemove(g_tga_dsim_bos[i].s, g_tga_dsim);
			g_tga_dsim_birak.push_back(g_tga_dsim_bos[i].s);
			g_tga_dsim_bos[i] = g_tga_dsim_bos.back();
			g_tga_dsim_bos.pop_back();
			g_tga_dsim_kaynak--;
			commit = true;
		} else {
			i++;
		}
	}
	if (commit) {
		iplSimulatorCommit(g_tga_dsim);
		for (size_t i = 0; i < g_tga_dsim_birak.size(); i++) iplSourceRelease(&g_tga_dsim_birak[i]);
		g_tga_dsim_birak.clear();
	}
	IPLSimulationInputs in;
	int aktif = 0;
	for (size_t i = 0; i < n; i++) {
		tga_sim_entry& e = g_tga_sim_reg[i];
		if (!e.d_simule) continue;
		float x, y, z;
		tga_sim_kaynak_konum(e.space.get(), x, y, z);
		tga_dsim_fill_inputs(in, x, y, z, ornek, k);
		iplSourceSetInputs(e.dsrc, IPL_SIMULATIONFLAGS_DIRECT, &in);
		e.dsrc_on = true;
		aktif++;
	}
	g_tga_dsim_aktif = aktif;
	if (aktif > 0) {
		IPLSimulationSharedInputs si{};
		si.listener = dinleyici;
		iplSimulatorSetSharedInputs(g_tga_dsim, IPL_SIMULATIONFLAGS_DIRECT, &si);
		iplSimulatorRunDirect(g_tga_dsim);
		for (size_t i = 0; i < n; i++) {
			tga_sim_entry& e = g_tga_sim_reg[i];
			if (!e.d_simule) continue;
			tga_dsim_yayinla(e.space.get(), e.dsrc);
			e.d_gecerli = true;
			e.d_damga = g_tga_dsim_damga;
		}
	}
	g_tga_dsim_us.store((unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
}

/* Game thread, at adoption: the steam direct simulator and the prime move to
the new generation at once. Both run only on this thread, so neither is inside
a run; after this nothing but the reflection simulator can still hold the
previous generation. */
static void tga_dsim_sahne(const tga_scene_nesil* n) {
	if (g_tga_dsim && g_tga_dsim_scene != n->scene) {
		iplSimulatorSetScene(g_tga_dsim, n->scene);
		iplSimulatorCommit(g_tga_dsim);
		for (size_t i = 0; i < g_tga_dsim_birak.size(); i++) iplSourceRelease(&g_tga_dsim_birak[i]);
		g_tga_dsim_birak.clear();
		g_tga_dsim_scene = n->scene;
		g_tga_dsim_scene_gen = n->no;
		g_tga_dsim_damga++;
	}
	if (g_tga_psim && g_tga_psim_scene != n->scene) {
		iplSimulatorSetScene(g_tga_psim, n->scene);
		iplSimulatorCommit(g_tga_psim);
		g_tga_psim_scene = n->scene;
		g_tga_psim_gen = n->no;
	}
}

/* THE SCENE STEP (game thread), first in every tga_sim_update. Queued edits
start a build - on the worker in real time (one at a time; edits made during
it start the next), inline offline - and a published generation is adopted
with one exchange. Retired generations are freed on the worker in real time.
No scene work here is proportional to the scene's size. */
/* The culling request follows the listener with hysteresis: a new centre
only once the listener is more than a quarter of the radius from the last one
on any axis, so a walking player re-centres every few steps and a player
standing still never. A new radius or chunk side is taken at once. A
non-finite listener keeps the last centre. A few float comparisons. */
static void tga_scene_istek_guncelle() {
	const float r = g_tga_scene_yaricap.load(std::memory_order_relaxed);
	const float c = g_tga_scene_parca_boy.load(std::memory_order_relaxed);
	const float lx = g_tga_lx.load(std::memory_order_relaxed);
	const float ly = g_tga_ly.load(std::memory_order_relaxed);
	const float lz = g_tga_lz.load(std::memory_order_relaxed);
	const bool sonlu = std::isfinite(lx) && std::isfinite(ly) && std::isfinite(lz);
	tga_scene_istek& q = g_tga_scene_istek;
	if (!g_tga_scene_istek_var || q.r != r || q.parca != c) {
		q.r = r;
		q.parca = c;
		if (sonlu || !g_tga_scene_istek_var) {
			q.x = sonlu ? lx : 0.0f;
			q.y = sonlu ? ly : 0.0f;
			q.z = sonlu ? lz : 0.0f;
		}
		g_tga_scene_istek_var = true;
		return;
	}
	if (!(r > 0.0f) || !sonlu) return;
	const float h = r * 0.25f;
	if (std::fabs(lx - q.x) > h || std::fabs(ly - q.y) > h || std::fabs(lz - q.z) > h) {
		q.x = lx;
		q.y = ly;
		q.z = lz;
	}
}

static void tga_scene_adim() {
	const auto t0 = std::chrono::steady_clock::now();
	struct olc { std::chrono::steady_clock::time_point t; ~olc() { tga_scene_oyun_us(t); } } o{t0};
	const bool async = tga_sim_async();
	/* A build starts for queued edits, or for a new request while there are
	boxes to cull. One at a time in real time: a request made during a build
	waits for the next update, and the build takes the latest. */
	if (tga_phonon_ready() && (!async || !g_tga_scene_yolda.load(std::memory_order_acquire))) {
		tga_scene_istek_guncelle();
		const bool yeni_istek = !g_tga_scene_gonderilen_var || !tga_scene_istek_esit(g_tga_scene_istek, g_tga_scene_gonderilen);
		if (g_tga_scene_kirli.load(std::memory_order_acquire)
			|| (yeni_istek && g_tga_scene_kutu_n.load(std::memory_order_relaxed) > 0)) {
			g_tga_scene_gonderilen = g_tga_scene_istek;
			g_tga_scene_gonderilen_var = true;
			if (!async) tga_scene_insa(g_tga_scene_gonderilen);
			else {
				g_tga_scene_yolda.store(true, std::memory_order_release);
				const tga_scene_istek q = g_tga_scene_gonderilen;
				tga_isci_ekle([q] {
					tga_scene_insa(q);
					g_tga_scene_yolda.store(false, std::memory_order_release);
				});
			}
		}
	}
	tga_scene_nesil* n = g_tga_scene_hazir.exchange(nullptr, std::memory_order_acq_rel);
	if (n) {
		tga_scene_nesil* eski = g_tga_scene_cur;
		g_tga_scene_cur = n;
		g_tga_scene_gen.store(n->no, std::memory_order_release);
		tga_dsim_sahne(n);
		tga_scene_birakildi(eski, g_tga_sim_nesil);
	}
	if (g_tga_scene_emekli.empty()) return;
	if (async) {
		std::vector<tga_scene_nesil*> v;
		v.swap(g_tga_scene_emekli);
		tga_isci_ekle([v] { for (size_t i = 0; i < v.size(); i++) tga_scene_nesil_sil(v[i]); });
	} else {
		for (size_t i = 0; i < g_tga_scene_emekli.size(); i++) tga_scene_nesil_sil(g_tga_scene_emekli[i]);
		g_tga_scene_emekli.clear();
	}
}

/* Diagnostic: the generation the reflection simulator traces (0: none). */
static uint64_t tga_scene_reflection_generation() { return g_tga_sim_nesil ? g_tga_sim_nesil->no : 0; }

/* Once per frame from tga_update, once per call from tga_render: routes,
the scene step, then reflections, then the steam direct path on the adopted
generation. */
static void tga_sim_update(bool wait) {
	tga_sim_yol_yenile();
	const auto t0 = std::chrono::steady_clock::now();
	tga_scene_adim();
	const float k = tga_scene_olcek();
	tga_sim_update_refl(wait);
	const unsigned int us = (unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - t0).count();
	if (us > g_tga_refl_guncel_us_max.load(std::memory_order_relaxed)) g_tga_refl_guncel_us_max.store(us, std::memory_order_relaxed);
	tga_scene_oyun_bitir();
	tga_dsim_update(k);
}

/* The air absorption the DSP applies, against Steam Audio's own
iplAirAbsorptionCalculate over a range of distances: the largest difference.
Game thread, diagnostic. */
static double tga_air_absorption_error();
