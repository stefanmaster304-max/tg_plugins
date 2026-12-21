/* Offline rendering for tests.
 *
 * FMOD's WAVWRITER_NRT output does not touch the sound card: the mixer only
 * advances when update() is called, and the master output is written to a wav
 * file. That makes a test deterministic - the same script produces the same
 * samples - which is what lets a test assert on direction and attenuation
 * instead of only asserting that nothing crashed.
 *
 * This matters more than it looks. Three detectors were written against this
 * game's crackle and none of them measured what was audible; the one thing
 * that kept being wrong was the measurement, not the hypothesis. A rendered
 * file that is byte-identical across runs removes that whole class of error
 * from every test below.
 */

#pragma once
#include <string>
#include "tga_engine.h"
#include "tga_scene.h"
#include "tga_sim.h"

/* Held in a static so the pointer handed to HS_System_Init stays valid for
the duration of the call. */
static std::string g_tga_render_path;

static bool tga_engine_init_offline(const std::string& yol) {
	g_tga_render_path = yol;
	return tga_engine_init_ex(HS_OUTPUTTYPE_WAVWRITER_NRT, g_tga_render_path.c_str());
}

/* The per-frame hook the game calls. Separate from tga_render because
rendering only exists offline; this one is what a device needs. */
static void tga_update() {
	tga_system_update();
	tga_drain_pending(false);
	tga_hrtf_housekeeping();
	/* AKIS SAGLIGI YOKLAMASI KALDIRILDI. HS_Sound_GetOpenState'in starving
	ve percentbuffered alanlari yerel dosya akislarinda KOR -- kirmaya
	calisarak olculdu (40 akis, 1 ms tampon, 5.6 MB ogg, senkron besleme
	kapali: 0 ve %100). Yani kare basina her canli akis icin bir FMOD cagrisi
	odeyip hicbir sey ogrenmiyordu. Defter duruyor, cunku sound_stream_live()
	dogrulandi ve birakilmis bir tutamacin defterde kalmadiginin kaniti o. */
	/* The capture's ring buffer is emptied here, on the GAME thread. The mixer
	callback only ever copies into it; all conversion and file I/O happens on
	this side, because blocking the mixer would create the very dropouts the
	capture exists to find. A game that stops calling update() therefore stops
	draining and the capture reports dropped frames rather than stalling
	anything. */
	tga_capture_drain();
	/* Bus duck ramps. Timed off the DSP clock rather than off this call, so a
	400 ms duck lasts 400 ms whether update runs once per frame on a device or
	once per block in an offline render. */
	tga_bus_update();
	tga_occlusion_refresh();
	/* Kaydirmalar. Bus rampalariyla ayni yerde ve ayni sebeple: zamani DSP
	saatinden aliyorlar, ama birinin onlari ADIMLAMASI gerekiyor -- yoksa
	deger yalniz soran biri oldugunda degisir ve fade duyulmaz. */
	tga_kaydirma_update();
	/* Scene edits made this frame start one scene build on the worker and a
	finished one is adopted (tga_scene.h), then the simulator's frame:
	selection, inputs, direct simulation. Never waits on a reflection run or a
	scene build; see tga_sim.h. */
	tga_sim_update(false);
}

/* sim false is tga_render_mix: the blocks are mixed with no simulator frame
before them, as on a device, where the mixer runs on between two game frames
and a sound played mid-frame meets its first blocks before the next
tga_update. That is the window a sound's onset must already be right in. */
static void tga_render_bloklar(int ms, bool sim) {
	if (!g_tga_system || ms <= 0 || g_tga_block <= 0 || g_tga_rate <= 0) return;
	/* One update() advances the mixer by one block. The loop count is derived
	from the real block size and rate rather than assumed. */
	const double blok_ms = 1000.0 * (double)g_tga_block / (double)g_tga_rate;
	int adim = (int)((double)ms / blok_ms + 0.5);
	if (adim < 1) adim = 1;
	/* Once per call, as tga_update does once per frame: edits made before the
	render are committed before its first block. Offline, it waits for a
	reflection run in progress, so the commit lands deterministically. */
	if (sim) tga_sim_update(true);
	for (int i = 0; i < adim; i++) {
		/* BEFORE the block is mixed, so the gain this step computed applies to
		the samples it was computed for. This loop does not go through
		tga_update - it drives FMOD directly - so anything that has to advance
		per block has to be named here as well. A duck ramp was written and
		passed its in-script check while never reaching the audio at all for
		exactly this reason: the script read the engine's own interpolation and
		the group's volume was never written. The rendered file is what caught
		it. */
		tga_bus_update();
		tga_kaydirma_update();
		HS_System_Update(g_tga_system);
	}
	/* Sounds whose fade has finished can now be released. */
	tga_drain_pending(false);
	/* Offline too: capturing an NRT render alongside the wavwriter is how the
	capture path itself gets checked, since the wavwriter output is known
	good. A capture that cannot reproduce it is broken as an instrument. */
	tga_capture_drain();
}

static void tga_render(int ms) { tga_render_bloklar(ms, true); }
static void tga_render_mix(int ms) { tga_render_bloklar(ms, false); }
