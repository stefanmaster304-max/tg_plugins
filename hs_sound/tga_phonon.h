/* Steam Audio context and HRTF ownership.
 *
 * This file knows nothing about FMOD. It owns the phonon objects and the audio
 * settings that every effect is created with.
 *
 * The frame size and sampling rate come from the engine's real values, never
 * from a constant. Every effect is built for exactly these two numbers, so a
 * guessed value would mean every effect in the engine is built for the wrong
 * frame length or the wrong rate - and that failure is silent. It does not
 * return an error; it produces wrong audio. 06_phonon_init pins both
 * equalities for that reason.
 */

#pragma once
#include <phonon.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

IPLContext g_tga_ipl = nullptr;
/* Atomic because a SOFA profile swap (below) replaces the HRTF while the
 * mixer thread is reading it every block. Readers load() once per block;
 * the retired object is released only after a grace period, so a block
 * that loaded the old pointer just before the swap never touches freed
 * memory. */
static std::atomic<IPLHRTF> g_tga_hrtf{nullptr};
IPLAudioSettings g_tga_ipl_settings{};

/* HRTF volume normalisation.
 *
 * MEASURED with a listener rotating in place - distance unchanged, nothing
 * moving, so only the balance should change. Total energy across both ears,
 * over the steady middle of the rotation:
 *
 *     440 Hz tone    NONE 1.49 dB    RMS 1.53 dB
 *     pink noise     NONE 3.43 dB    RMS 2.18 dB
 *
 * So for a tone the level is near enough constant and the whole effect is a
 * trade between the two ears; for a broadband source there is 3.4 dB of
 * direction-dependent total energy and RMS normalisation recovers about half
 * of it. Some swing is correct in any case - a real head does attenuate the
 * far ear more than it boosts the near one - so this is a preference, not a
 * defect being patched.
 *
 * A FIRST MEASUREMENT HERE REPORTED 5.52 dB AND WAS WRONG: the analysis
 * window ran past the end of the rotation and into the master fade-out that
 * shutdown performs, so a deliberate fade to silence was being counted as
 * direction-dependent level. The numbers above exclude the first 350 ms (the
 * file's fade-in and the direct effect's gain ramp) and the last 500 ms (the
 * shutdown fade). Anything measuring LEVEL across a render has to exclude
 * both ends; a balance measurement does not, because a fade attenuates both
 * channels equally and the ratio survives it.
 *
 * The trade is real either way: the level differences between directions are
 * themselves a direction cue, and flattening them removes the cue along with
 * the variation. legacy_sound, which sounded clean in this game, uses NONE,
 * so that is the default and the decision belongs to the ear.
 *
 * Read at init: the HRTF object is built once, so a change takes effect on
 * the next engine init. */
static bool g_tga_hrtf_rms = false;

static void tga_set_hrtf_rms(bool rms) { g_tga_hrtf_rms = rms; }
static bool tga_get_hrtf_rms() { return g_tga_hrtf_rms; }

static std::string g_tga_phonon_error;
static bool tga_phonon_init(int rate, int frame) {
	if (g_tga_ipl) return true;
	if (rate <= 0 || frame <= 0) {
		g_tga_phonon_error = "bad rate/frame";
		return false;
	}

	IPLContextSettings cs{};
	cs.version = STEAMAUDIO_VERSION;
	auto ipl_r = iplContextCreate(&cs, &g_tga_ipl);
	if (ipl_r != IPL_STATUS_SUCCESS) {
		g_tga_ipl = nullptr;
		g_tga_phonon_error = "iplContextCreate status="
			+ std::to_string((int)ipl_r);
		return false;
	}

	g_tga_ipl_settings.samplingRate = rate;
	g_tga_ipl_settings.frameSize = frame;

	IPLHRTFSettings hs{};
	hs.type = IPL_HRTFTYPE_DEFAULT;
	hs.volume = 1.0f;
	hs.normType = g_tga_hrtf_rms ? IPL_HRTFNORMTYPE_RMS : IPL_HRTFNORMTYPE_NONE;
	IPLHRTF h = nullptr;
	ipl_r = iplHRTFCreate(g_tga_ipl, &g_tga_ipl_settings, &hs, &h);
	if (ipl_r != IPL_STATUS_SUCCESS) {
		g_tga_phonon_error = "iplHRTFCreate status="
			+ std::to_string((int)ipl_r);
		iplContextRelease(&g_tga_ipl);
		g_tga_ipl = nullptr;
		g_tga_hrtf.store(nullptr);
		g_tga_ipl_settings = IPLAudioSettings{};
		return false;
	}
	g_tga_hrtf.store(h);
	return true;
}

/* Defined in tga_scene.h and tga_sim.h, which include this file. */
static void tga_scene_release_phonon();
static void tga_sim_stop();

/* ---- HRTF profiles (SOFA) -------------------------------------------
 *
 * The player can pick among several measured HRTF sets (different head/
 * ear "thickness") instead of only Steam Audio's built-in one. Loading a
 * SOFA set takes 0.3-2.5 s measured (SADIE D1/D2 are 36 MB, 8802
 * directions), so it never happens on the game thread: a worker builds
 * the new IPLHRTF and swaps the atomic pointer; every DSP block reads
 * the pointer once, so a sound playing through the swap keeps playing,
 * with the new ears from the next block. Measured click at the swap is
 * the same order as an abrupt direction change (max sample step 0.005-
 * 0.058 at the test level), no dropout.
 *
 * Failure keeps the old HRTF and reports status 2: a missing or corrupt
 * profile file must never mute or mirror the game. Empty path means the
 * built-in default, which is also the state at init, so a player who
 * never touches the option hears exactly what they heard before.
 *
 * gain_db is the per-set recalibration measured against the default
 * (sets differ by up to +27 dB raw, and one set needs -80.84 dB); it
 * becomes IPLHRTFSettings.volume. Clamped to [-90, +40] dB so a bad
 * caller cannot blast audio, while a set that is genuinely that hot
 * is attenuated inside the HRTF itself - never by a pool fader, which
 * would also bury flat sounds that never pass through the HRTF and
 * would land at the wrong moment while the old set is still sounding.
 *
 * Synchronisation (2026-12-21 freeze): the old code stored status 0/2
 * BEFORE checking the pending queue and joined the worker while
 * holding g_tga_hrtf_mu. A request arriving in that window joined a
 * worker that still had a pending load to run: the game thread froze
 * for the whole load, then deadlocked when the worker tried to take
 * the mutex the joining thread held. Now status leaves 1 only inside
 * the same lock that finds the queue empty, the join never happens
 * under the mutex, and a request for the set that is already current,
 * loading or pending is a no-op - the game applies a profile twice
 * (Settings arrow + settings signature) and that used to load every
 * SOFA twice (FABIAN measured 16.3 s once, 34.6 s twice).
 *
 * The last two retired sets stay cached, keyed by path+gain, so
 * arrowing back to a profile just heard is instant instead of
 * another multi-second load. Eviction still respects the 2 s grace.
 * The worker runs below normal priority so a 36-43 MB load cannot
 * starve the menu/UI thread or the output thread.
 */
static std::mutex g_tga_hrtf_mu;
static std::thread g_tga_hrtf_worker;
static std::atomic<int> g_tga_hrtf_status{0}; /* 0 applied, 1 loading, 2 failed (old kept) */
static std::string g_tga_hrtf_current_path;   /* guarded by g_tga_hrtf_mu */
static double g_tga_hrtf_current_gain = 0.0;  /* guarded by g_tga_hrtf_mu */
static std::string g_tga_hrtf_loading_path;   /* guarded by g_tga_hrtf_mu */
static double g_tga_hrtf_loading_gain = 0.0;  /* guarded by g_tga_hrtf_mu */
static std::string g_tga_hrtf_pending_path;   /* latest request while loading */
static double g_tga_hrtf_pending_gain = 0.0;
static bool g_tga_hrtf_has_pending = false;
struct TgaHrtfCached {
	IPLHRTF h;
	std::string path;
	double gain;
	std::chrono::steady_clock::time_point retired_at;
};
static std::vector<TgaHrtfCached> g_tga_hrtf_cache; /* guarded by g_tga_hrtf_mu, newest last, max 2 */

static void tga_hrtf_retire(IPLHRTF h, const std::string& path, double gain) {
	if (!h) return;
	std::vector<IPLHRTF> dead;
	{
		std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
		g_tga_hrtf_cache.push_back({h, path, gain, std::chrono::steady_clock::now()});
		auto now = std::chrono::steady_clock::now();
		while (g_tga_hrtf_cache.size() > 2
			&& now - g_tga_hrtf_cache.front().retired_at > std::chrono::seconds(2)) {
			dead.push_back(g_tga_hrtf_cache.front().h);
			g_tga_hrtf_cache.erase(g_tga_hrtf_cache.begin());
		}
	}
	/* Only sets past the 2 s grace are evicted here; younger ones
	 * stay until housekeeping finds them old enough, so a mixer
	 * block that loaded the pointer just before a swap never
	 * touches freed memory even when cached swaps come fast. */
	for (IPLHRTF d : dead) iplHRTFRelease(&d);
}

/* Release cached sets past the 2 s grace only when they fall out of
 * the cache (see retire); housekeeping itself just drops entries
 * whose grace expired AND that are beyond the two newest. Called
 * from the autopump and tga_update; cheap when the cache is small. */
static void tga_hrtf_housekeeping() {
	std::vector<IPLHRTF> dead;
	{
		std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
		auto now = std::chrono::steady_clock::now();
		while (g_tga_hrtf_cache.size() > 2
			&& now - g_tga_hrtf_cache.front().retired_at > std::chrono::seconds(2)) {
			dead.push_back(g_tga_hrtf_cache.front().h);
			g_tga_hrtf_cache.erase(g_tga_hrtf_cache.begin());
		}
	}
	for (IPLHRTF h : dead) iplHRTFRelease(&h);
}

static void tga_hrtf_worker_main(std::string path, double gain_db) {
#if defined(_WIN32)
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
	/* Best effort: a SOFA load is seconds of CPU and must not
	 * compete with the UI or output threads. */
	struct sched_param sp{};
	(void)pthread_setschedparam(pthread_self(), SCHED_BATCH, &sp);
#endif
	for (;;) {
		/* Cache hit: swap instantly, no load at all. */
		IPLHRTF h = nullptr;
		{
			std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
			for (size_t i = 0; i < g_tga_hrtf_cache.size(); i++) {
				if (g_tga_hrtf_cache[i].path == path
					&& g_tga_hrtf_cache[i].gain == gain_db) {
					h = g_tga_hrtf_cache[i].h;
					g_tga_hrtf_cache.erase(g_tga_hrtf_cache.begin() + i);
					break;
				}
			}
		}
		IPLerror e = IPL_STATUS_SUCCESS;
		if (!h) {
			IPLHRTFSettings hs{};
			hs.type = path.empty() ? IPL_HRTFTYPE_DEFAULT : IPL_HRTFTYPE_SOFA;
			hs.sofaFileName = path.empty() ? nullptr : path.c_str();
			double g = gain_db;
			if (g < -90.0) g = -90.0;
			if (g > 40.0) g = 40.0;
			hs.volume = (float)std::pow(10.0, g / 20.0);
			hs.normType = g_tga_hrtf_rms ? IPL_HRTFNORMTYPE_RMS : IPL_HRTFNORMTYPE_NONE;
			e = iplHRTFCreate(g_tga_ipl, &g_tga_ipl_settings, &hs, &h);
		}
		bool ok = (e == IPL_STATUS_SUCCESS && h);
		std::string old_path;
		double old_gain = 0.0;
		IPLHRTF old = nullptr;
		if (ok) {
			old = g_tga_hrtf.exchange(h);
			std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
			old_path = g_tga_hrtf_current_path;
			old_gain = g_tga_hrtf_current_gain;
			g_tga_hrtf_current_path = path;
			g_tga_hrtf_current_gain = gain_db;
		} else if (h) {
			iplHRTFRelease(&h);
		}
		if (old) tga_hrtf_retire(old, old_path, old_gain);
		{
			std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
			if (g_tga_hrtf_has_pending) {
				path = g_tga_hrtf_pending_path;
				gain_db = g_tga_hrtf_pending_gain;
				g_tga_hrtf_has_pending = false;
				g_tga_hrtf_loading_path = path;
				g_tga_hrtf_loading_gain = gain_db;
				g_tga_hrtf_status.store(1);
				continue;
			}
			g_tga_hrtf_loading_path.clear();
			/* Status leaves 1 only here, with the queue known
			 * empty under the same lock: no window in which a
			 * caller sees "done" while a load is still queued. */
			g_tga_hrtf_status.store(ok ? 0 : 2);
			return;
		}
	}
}

/* Ask for a profile. Returns false only when the engine is not up yet;
 * the load itself is asynchronous (poll tga_hrtf_status). Asking again
 * while loading replaces the pending request, latest wins. Asking for
 * the set already current, loading or pending does nothing. */
static bool tga_set_hrtf_sofa(const std::string& path, double gain_db) {
	if (!g_tga_ipl || !g_tga_hrtf.load()) return false;
	std::thread finished;
	{
		std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
		if (g_tga_hrtf_status.load() == 1) {
			if ((path == g_tga_hrtf_loading_path && gain_db == g_tga_hrtf_loading_gain)
				|| (g_tga_hrtf_has_pending && path == g_tga_hrtf_pending_path
					&& gain_db == g_tga_hrtf_pending_gain))
				return true;
			g_tga_hrtf_pending_path = path;
			g_tga_hrtf_pending_gain = gain_db;
			g_tga_hrtf_has_pending = true;
			return true;
		}
		if (path == g_tga_hrtf_current_path && gain_db == g_tga_hrtf_current_gain
			&& g_tga_hrtf_status.load() == 0)
			return true;
		if (g_tga_hrtf_worker.joinable())
			finished = std::move(g_tga_hrtf_worker);
		g_tga_hrtf_loading_path = path;
		g_tga_hrtf_loading_gain = gain_db;
		g_tga_hrtf_status.store(1);
		g_tga_hrtf_worker = std::thread(tga_hrtf_worker_main, path, gain_db);
	}
	/* Join outside the mutex: the finishing worker needs it. */
	if (finished.joinable()) finished.join();
	return true;
}

static int tga_hrtf_status() { return g_tga_hrtf_status.load(); }
static std::string tga_hrtf_current() {
	std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
	return g_tga_hrtf_current_path;
}

static void tga_phonon_shutdown() {
	/* Join the profile worker first: it creates HRTFs on this context. */
	if (g_tga_hrtf_worker.joinable()) g_tga_hrtf_worker.join();
	{
		std::lock_guard<std::mutex> lk(g_tga_hrtf_mu);
		g_tga_hrtf_has_pending = false;
		g_tga_hrtf_current_path.clear();
		g_tga_hrtf_loading_path.clear();
		for (auto& r : g_tga_hrtf_cache) iplHRTFRelease(&r.h);
		g_tga_hrtf_cache.clear();
	}
	g_tga_hrtf_status.store(0);
	/* The reflection thread is joined and the simulator released before the
	scene: a run traces the scene's meshes. tga_engine_shutdown already did
	this; repeated here so no path can release the scene under a live thread. */
	tga_sim_stop();
	/* The scene and its meshes belong to the context, so they go next. The
	box definitions survive for the next context. */
	tga_scene_release_phonon();
	IPLHRTF cur = g_tga_hrtf.exchange(nullptr);
	if (cur) iplHRTFRelease(&cur);
	if (g_tga_ipl) iplContextRelease(&g_tga_ipl);
	g_tga_ipl = nullptr;
	/* Cleared so a stale frame size cannot be read after shutdown and so a
	second init rebuilds from the engine's real values rather than inheriting
	the first session's. */
	g_tga_ipl_settings = IPLAudioSettings{};
}

static bool tga_phonon_ready() { return g_tga_ipl != nullptr && g_tga_hrtf.load() != nullptr; }
static int tga_phonon_frame_size() { return g_tga_ipl_settings.frameSize; }
static int tga_phonon_sample_rate() { return g_tga_ipl_settings.samplingRate; }
