/* Per-sound DSP: mono downmix, then the binaural effect.
 *
 * WHY THE DSP IS HERE AND NOT IN THE GAME: the game updates positions on its
 * own thread and only when something changed - measured in this game, a walk
 * past a source ticked the sound pool 636 times and reached the engine 19
 * times, once per footstep. The DSP runs every mixer block. Anything that has
 * to change smoothly over time has to live here, because out there it simply
 * is not called.
 *
 * WHAT IS DELIBERATELY ABSENT: no distance curve of our own, no occlusion
 * filter of our own, no blend smoothing, no threshold bypass, no ring buffer.
 * Each of those existed in the previous engine and each was either eliminated
 * as a suspect or found guilty. Steam Audio owns these jobs.
 *
 * The input is downmixed to mono because that is what the chain feeds the
 * binaural effect, matching legacy_sound/sound.cpp:232 - the implementation
 * that sounded clean in this game.
 *
 * EXCEPT FOR STEREO FILES, which no longer are: they keep both channels to
 * the binaural effect (tga_dsp_stereo_isle), as legacy does, so the file's
 * own stereo survives where the listener stands on the source. Mono files take
 * the chain above unchanged, byte for byte - tests/40_stereo_kaynak.nvgt says
 * how that was checked.
 *
 * STATE OWNERSHIP: FMOD's DSP create callback takes no user argument, so the
 * state cannot be handed to it. The state is therefore built in
 * tga_dsp_create and attached with HS_DSP_SetUserData; the callbacks read
 * it back with HS_DSP_GETUSERDATA. There is no create callback at all.
 */

#pragma once
/* SDL3 is the output backend only off Windows. On Windows the
 * output is WASAPI direct (core/hs_wasapi.h) and Steam Audio is
 * the spatial brain, so SDL3 is not compiled into the audio
 * path at all: no SDL init, callback, resample or event poll
 * can touch a moving listener there (2026-12-21). */
#if !defined(_WIN32)
#define HS_CORE_WITH_SDL3
#endif
#include "core/hs_core.h"
#include <string.h>
#include <atomic>
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif
#include "tga_phonon.h"
#include "tga_space.h"
#include "tga_sim.h"

/* How many blocks took the pass-through branch.
 *
 * The pass-through is a safety net, not a mode: a positioned sound that keeps
 * landing there is playing with no direction at all. That exact failure
 * already happened once - a mono source gave FMOD a 1-channel chain, the
 * branch fired on every block, and the sound played dead centre while every
 * other test passed. A counter turns that silent degradation into something a
 * test can assert on. */
static std::atomic<unsigned int> g_tga_passthrough{0};
/* WHICH leg of the pass-through condition fired, counted separately.
 *
 * The aggregate counter proves a sound went dry but not why, and the condition
 * has six legs. The user described the artefact as the sound "coming to the
 * centre and going back", which is what a dry block sounds like next to a
 * binaural one - so the leg that fires is the whole diagnosis, and guessing
 * between six would be exactly the mistake this project keeps paying for.
 *
 * en_uzun_blok records the largest block FMOD ever asked for, against the
 * frame the HRTF was built for: if FMOD's block length varies above that
 * frame, the dry/binaural switch oscillates with it. */
static std::atomic<unsigned int> g_tga_pt_durum{0};
static std::atomic<unsigned int> g_tga_pt_binaural{0};
static std::atomic<unsigned int> g_tga_pt_hrtf{0};
static std::atomic<unsigned int> g_tga_pt_tampon{0};
static std::atomic<unsigned int> g_tga_pt_kanal{0};
static std::atomic<unsigned int> g_tga_pt_uzunluk{0};
static std::atomic<unsigned int> g_tga_en_uzun_blok{0};
/* PARTIAL BLOCKS, which the arithmetic says are the mechanism behind the
 * 32-sample stream shift.
 *
 * MEASURED: stopping a single source - even one that is out of range and
 * already silent - delays a surviving sound's stream by exactly 32 samples
 * from the next block onward, bit-identical at that lag. The release was ruled
 * out by disabling the drain entirely; the shift persisted.
 *
 * 10 ms of fade at 48 kHz is 480 samples and the block is 512. To end a fade
 * sample-accurately FMOD has to split that block at 480, which leaves 32:
 * 512 - 480 = 32, the shift exactly. A DSP handed 480 and then 32 samples
 * while Steam Audio advances by its own frame would drift by that remainder.
 *
 * So the distinct lengths are recorded rather than argued about. If 480 and 32
 * appear at the event, the mechanism is established without changing any
 * behaviour. */
static std::atomic<unsigned int> g_tga_en_kisa_blok{0xFFFFFFFFu};
static std::atomic<unsigned int> g_tga_kismi_sayi{0};
static std::atomic<unsigned int> g_tga_kismi_son{0};
static std::atomic<unsigned int> g_tga_kismi_onceki{0};
static std::atomic<int> g_tga_son_kare{0};
/* How many times the read callback ran, and how many frames it processed.
 *
 * The question this answers: at 100 and at 800 sources only 64 channels are
 * real, yet DSP load climbed from 26% to 107%. If our callback is being run
 * for virtual channels too, that is pure waste and FMOD has a hook to skip
 * it. The comparison is decisive without any assumption: hold the real
 * channel count fixed at 64 and double the sources - if the callback only
 * runs on real channels the count stays put, if it runs on all of them it
 * doubles. */
static std::atomic<unsigned long long> g_tga_read_calls{0};
static std::atomic<unsigned long long> g_tga_read_frames{0};
/* Blocks the silent short circuit skipped entirely. */
static std::atomic<unsigned long long> g_tga_skipped{0};
/* Blocks that took the stereo-source chain (tga_dsp_stereo_isle). A test
asserts on it: a stereo file that silently fell back to the mono chain would
still render, centred, and pass every level check. */
static std::atomic<unsigned long long> g_tga_stereo_blok{0};

static double tga_read_calls() { return (double)g_tga_read_calls.load(std::memory_order_relaxed); }
static double tga_read_frames() { return (double)g_tga_read_frames.load(std::memory_order_relaxed); }
static double tga_skipped() { return (double)g_tga_skipped.load(std::memory_order_relaxed); }
static double tga_stereo_blocks() { return (double)g_tga_stereo_blok.load(std::memory_order_relaxed); }

static void tga_read_stats_reset() {
	g_tga_read_calls.store(0, std::memory_order_relaxed);
	g_tga_read_frames.store(0, std::memory_order_relaxed);
	g_tga_skipped.store(0, std::memory_order_relaxed);
	g_tga_stereo_blok.store(0, std::memory_order_relaxed);
}

/* COST OF CREATING A SPATIALISER, measured rather than assumed.
 *
 * Every play() of a positioned sound builds a binaural effect, a direct
 * effect and three audio buffers. That happens on the game thread, so it is
 * not a correctness problem - but in this game footsteps and animal voices
 * retrigger several times a second, and with a hundred sources the cost per
 * frame is what decides whether "it stutters" gets blamed on the effects
 * later. The review flagged it as worth measuring BEFORE the game is
 * connected, not after: once a hundred sources are live, a stutter cannot be
 * attributed to a layer.
 *
 * Accumulated in microseconds with a steady clock. Counted separately so the
 * average is derivable and so a growing average - which would mean the cost
 * is not constant - is visible. */
static std::atomic<unsigned int> g_tga_dsp_created{0};
static std::atomic<unsigned long long> g_tga_dsp_us{0};
static std::atomic<unsigned int> g_tga_dsp_us_max{0};
/* Per-stage worst case, because the total does not say WHERE the time went.
A spike spread across all three stages is the thread being preempted and
nothing to fix here; a spike concentrated in one call is that call. */
static std::atomic<unsigned int> g_tga_us_binaural{0};
static std::atomic<unsigned int> g_tga_us_direct{0};
static std::atomic<unsigned int> g_tga_us_fmod{0};

/* WHICH THREAD RUNS THE DSP RELEASE CALLBACK?
 *
 * This decides the design of the effect pool. If the callback always runs on
 * the thread that called HS_DSP_Release - the game thread, from the drain -
 * then the pool is touched by one thread only and needs no synchronisation at
 * all. If FMOD can defer the release to the mixer thread, the pool must never
 * be written from the callback, because the audio thread must not wait on a
 * lock the game thread holds.
 *
 * Measured rather than assumed: the drain only releases a DSP after
 * HS_Channel_IsPlaying reports its channel finished, so the DSP is idle and
 * a synchronous release is plausible - but plausible is not measured, and the
 * three blockers the review found were all in this area. */
static std::atomic<unsigned long long> g_tga_release_thread{0};
static std::atomic<unsigned long long> g_tga_game_thread{0};
static std::atomic<unsigned int> g_tga_release_other{0};
/* Releases actually completed. Compared against creations: anything that was
created and never released is leaked Steam Audio state - a binaural effect, a
direct effect and three buffers per play(). */
static std::atomic<unsigned int> g_tga_dsp_released{0};

/* WALL TIME AGAINST CPU CYCLES, for the worst binaural creation.
 *
 * The spike was attributed to iplBinauralEffectCreate because that is where
 * the elapsed time landed. That reasoning has a hole: the binaural call is
 * about 90% of the total, so a thread descheduled at a random moment lands
 * inside it almost every time, purely by probability. "The time is there"
 * is not "the work is there".
 *
 * QueryThreadCycleTime gives the cycles this thread actually burned, at high
 * resolution - unlike GetThreadTimes, which only updates on the scheduler
 * tick and is useless for a 70 us call. Comparing the two separates the two
 * explanations: normal cycles with high wall time means the thread was off
 * the CPU; high cycles means the work really took that long. */
static std::atomic<unsigned long long> g_tga_worst_wall_us{0};
static std::atomic<unsigned long long> g_tga_worst_cycles{0};
static std::atomic<unsigned long long> g_tga_typ_cycles{0};
static std::atomic<unsigned int> g_tga_typ_count{0};

static unsigned long long tga_cycles_now() {
#ifdef _WIN32
	ULONG64 c = 0;
	if (QueryThreadCycleTime(GetCurrentThread(), &c)) return (unsigned long long)c;
#endif
	return 0;
}
/* The calling thread's own CPU cycles, for scripts. An NRT render mixes on
the thread that calls tga_render, so the difference across a render is the
chain's cost with other processes' time excluded - the wall clock is not:
measured with the game running beside the suite, best-of-five wall clock put
128 mono sources ABOVE 128 stereo ones. Zero where the counter is missing. */
static double tga_thread_cycles() { return (double)tga_cycles_now(); }
static double tga_worst_wall_us() { return (double)g_tga_worst_wall_us.load(std::memory_order_relaxed); }
static double tga_worst_cycles() { return (double)g_tga_worst_cycles.load(std::memory_order_relaxed); }
static double tga_typ_cycles() {
	const unsigned int n = g_tga_typ_count.load(std::memory_order_relaxed);
	if (!n) return 0.0;
	return (double)g_tga_typ_cycles.load(std::memory_order_relaxed) / (double)n;
}

static unsigned long long tga_bu_iplik() {
	return (unsigned long long)std::hash<std::thread::id>{}(std::this_thread::get_id());
}
static double tga_release_thread_id() { return (double)g_tga_release_thread.load(std::memory_order_relaxed); }
static double tga_game_thread_id() { return (double)g_tga_game_thread.load(std::memory_order_relaxed); }
static unsigned int tga_release_other_thread() { return g_tga_release_other.load(std::memory_order_relaxed); }
static unsigned int tga_dsp_released() { return g_tga_dsp_released.load(std::memory_order_relaxed); }

static void tga_en_buyuk(std::atomic<unsigned int>& hedef, unsigned int v) {
	unsigned int eski = hedef.load(std::memory_order_relaxed);
	while (v > eski && !hedef.compare_exchange_weak(eski, v, std::memory_order_relaxed)) {}
}
static double tga_us_binaural() { return (double)g_tga_us_binaural.load(std::memory_order_relaxed); }
static double tga_us_direct() { return (double)g_tga_us_direct.load(std::memory_order_relaxed); }
static double tga_us_fmod() { return (double)g_tga_us_fmod.load(std::memory_order_relaxed); }

static unsigned int tga_dsp_created() {
	return g_tga_dsp_created.load(std::memory_order_relaxed);
}
static double tga_dsp_create_us_total() {
	return (double)g_tga_dsp_us.load(std::memory_order_relaxed);
}
static double tga_dsp_create_us_avg() {
	const unsigned int n = g_tga_dsp_created.load(std::memory_order_relaxed);
	if (!n) return 0.0;
	return (double)g_tga_dsp_us.load(std::memory_order_relaxed) / (double)n;
}
static double tga_dsp_create_us_max() {
	return (double)g_tga_dsp_us_max.load(std::memory_order_relaxed);
}
static void tga_dsp_stats_reset() {
	g_tga_dsp_created.store(0, std::memory_order_relaxed);
	g_tga_dsp_us.store(0, std::memory_order_relaxed);
	g_tga_dsp_us_max.store(0, std::memory_order_relaxed);
	g_tga_us_binaural.store(0, std::memory_order_relaxed);
	g_tga_us_direct.store(0, std::memory_order_relaxed);
	g_tga_us_fmod.store(0, std::memory_order_relaxed);
	g_tga_dsp_released.store(0, std::memory_order_relaxed);
	g_tga_worst_wall_us.store(0, std::memory_order_relaxed);
	g_tga_worst_cycles.store(0, std::memory_order_relaxed);
	g_tga_typ_cycles.store(0, std::memory_order_relaxed);
	g_tga_typ_count.store(0, std::memory_order_relaxed);
}

/* Reference distance for the inverse-distance model: no attenuation closer
than this, inverse falloff beyond it.
 *
 * NO SIMULATOR. Steam Audio's simulator exists to serve occlusion and
 * reflections, which belong to the geometry layer and are not in this phase.
 * Bringing it up now would add a source registry, a commit step, a mutex and
 * a per-frame simulate() call that nothing here needs, and the one
 * architectural rule of this engine is not to add a layer before there is a
 * reason for it. iplDistanceAttenuationCalculate answers the only question
 * this phase asks, with no state at all. The geometry layer will bring the
 * simulator and fill these same IPLDirectEffectParams from it; the shape of
 * the chain does not change. */
static std::atomic<float> g_tga_rolloff_ref{15.0f};

/* Distance at which a sound is silent.
 *
 * MEASURED: the normalised 1/r law never reaches zero. At 500 units it is
 * still -30 dB, at 1000 units -36 dB, at 100000 units -76 dB. Alone that is
 * faint; across a map full of sources it accumulates, and in a game where
 * distance is the primary cue a sound that can be heard from anywhere is a
 * defect, not a subtlety. The user asked for exactly this: does anything leak
 * in from beyond the audible range.
 *
 * 220 is the previous engine's audible range, kept so the game's sense of
 * scale carries over. */
/* 125, which is the legacy model's range and therefore the game's.
 *
 * It was 220, carried over from the 1/r model where it was the point the
 * curve was pulled down to zero. The legacy model reaches zero on its own at
 * max_dist, so this value IS the audible range rather than a cutoff bolted
 * onto one. */
static std::atomic<float> g_tga_max_distance{125.0f};

/* WHICH distance model, defaulting to false exactly as king does
 * (king_common.h:887). The game never sets it - the line that would is
 * commented out (mainloop.nvgt:200) - so false is what the game has always
 * run on, and a default that disagreed with king would quietly change how
 * every distance in the game feels. */
static std::atomic<bool> g_tga_realistic_distance{false};

/* Floors the distance before the law is applied, which is what legacy does
 * (legacy_sound/sound.cpp:173) and what makes its gain step in whole units.
 * Default OFF, matching king (g_distance_quantize = false): turning it on
 * coarsens the sense of distance, and in a game played entirely by ear that
 * is a real trade rather than a detail. */
static std::atomic<bool> g_tga_distance_quantize{false};

/* The distance at which a source is FULLY spatialised. Below it the binaural
 * image is mixed with the unprocessed signal, because a source at the
 * listener has no meaningful direction - measured, a source 0.01 units away
 * can point anywhere on the sphere, and a hundredth of a unit of movement
 * swings it 180 degrees.
 *
 * 3 units, which is what legacy and king both use. */
/* HOW THE DISTANCE GAIN IS APPLIED.
 *
 *   0 EFEKT   iplDirectEffect owns it, with Steam Audio's own interpolation
 *   1 DUZ     a flat multiply, no interpolation at all (diagnostic)
 *   2 RAMPA   a flat multiply with a per-sample ramp across one block
 *
 * MEASURED, source moving outward at 2 units/s on 110 Hz material, largest
 * sample-to-sample jump as a multiple of the signal's own per-sample slope:
 *
 *     EFEKT + continuous distance   1.02
 *     EFEKT + floored distance      1.02
 *     DUZ   + continuous distance   1.10
 *     DUZ   + floored distance      5.06     <- legacy's exact method
 *
 * The material is 110 Hz on purpose. A gain step displaces the waveform by a
 * fraction of the local amplitude while the signal's own largest motion is
 * A*2*pi*f/r, so the same step reads 1.5 at 440 Hz and 6.7 at 110 Hz. Judging
 * this on 440 Hz returns a clean verdict on a click that bass content exposes.
 *
 * EFEKT costs what this whole investigation started from: its interpolation is
 * a 355 ms glide, so the chain's output does not reach true zero for 363 ms
 * after the gain does, and the out-of-range short circuit has to wait out 64
 * blocks - 683 ms of full downmix, direct effect and binaural convolution per
 * source, to produce digital silence. Measured at 300 sources, a block inside
 * that grace period costs 7.05 ms against 6.98 ms for the same sources in
 * range, and 0.75 ms once the short circuit engages.
 *
 * DUZ with a floored distance is what legacy does (sound.cpp:220, the !s.env
 * branch) and it has no glide at all - but the floor makes the gain jump 0.8 dB
 * at every integer crossing, 1/125 of the range, and a flat multiply puts that
 * jump in one sample.
 *
 * RAMPA keeps legacy's gain values and spreads each jump across the block it
 * belongs to. One multiply-add per sample, against a 355 ms tail. */
static const int TGA_KAZANC_EFEKT = 0;
static const int TGA_KAZANC_DUZ = 1;
static const int TGA_KAZANC_RAMPA = 2;
static std::atomic<int> g_tga_gain_mode{TGA_KAZANC_RAMPA};

/* HOW LONG THE OUT-OF-RANGE SHORT CIRCUIT WAITS, in blocks, per gain mode.
 *
 * The chain keeps emitting a decaying signal for a while after the gain
 * reaches zero, and cutting to hard zeros before it finishes leaves a step at
 * the moment the source becomes audible again - measured once at 0.0653
 * against a signal maximum of 0.0144. So the skip waits out the tail.
 *
 * MEASURED tail, gain to last non-zero sample:
 *     EFEKT   363.2 ms   34.1 blocks
 *     DUZ       8.0 ms    0.7 blocks
 *     RAMPA    18.2 ms    1.7 blocks
 * and 18.2 is arithmetic: one block of ramp plus the HRTF's 8 ms tail.
 *
 * A single constant had to be sized for the worst of these, so every mode paid
 * EFEKT's bill: 64 blocks of full convolution per source leaving the range, to
 * produce silence. Offline at 300 sources that block costs 7.05 ms - the same
 * 6.98 ms the sources cost IN RANGE - against 0.75 ms once skipping starts. */
static int tga_lutuf_blok() {
	switch (g_tga_gain_mode.load(std::memory_order_relaxed)) {
	case TGA_KAZANC_DUZ: return 3;
	case TGA_KAZANC_RAMPA: return 4;
	default: return 64;
	}
}
static void tga_set_gain_mode(int m) {
	if (m >= 0 && m <= 2) g_tga_gain_mode.store(m, std::memory_order_relaxed);
}
static int tga_get_gain_mode() { return g_tga_gain_mode.load(std::memory_order_relaxed); }

/* OUR OWN LOWPASS. See the measurements in the commit that added this: FMOD's
 * biquad breaks when its cutoff moves (9.89 against the signal's own slope,
 * 606 discontinuities in one sweep) while BASS's reads 1.00 at the same Q, and
 * the old engine's fix of lowering Q from 1.0 to 0.707 changed nothing because
 * Q was never the cause.
 *
 * RBJ cookbook lowpass - the same formula BASS_BFX_BQF implements - in DIRECT
 * FORM I. The form is the whole point: DF-I's state is input and output
 * history, which does not depend on the coefficients, so swapping them between
 * blocks leaves nothing behind that is wrong for the new filter. DF-II keeps
 * coefficient-dependent intermediate state, which is the standard explanation
 * for a filter transienting when its coefficients move. */
/* How close to the sample rate the cutoff may get, as a fraction.
 *
 * 0.45, and this is a TIDINESS bound rather than a stability one - the first
 * version of this comment claimed otherwise and the measurement disagreed.
 *
 * The claim was that at exactly 0.5 the poles land on the unit circle (alpha
 * goes to zero, so the denominator becomes 1 + 2z^-1 + z^-2) and the filter
 * rings indefinitely. MEASURED: 0.50 is stable. A 0.5 amplitude tone comes out
 * at 0.5077 and stays there, and 0.49 and below come out at 0.5000 exactly.
 *
 * The arithmetic was half finished. With alpha = 0 the NUMERATOR is also
 * 1 + 2z^-1 + z^-2, so the double pole at z = -1 is cancelled exactly by a
 * double zero there and H(z) = 1 - a pass-through, not an oscillator. The
 * poles were visible and the zeros were not.
 *
 * So 0.45 is kept only because a cutoff that high does nothing audible anyway
 * and it avoids the 1.5% gain error measured at 0.50. The old engine's ringing
 * at 22000 Hz of a 24000 Nyquist was FMOD's implementation, measured at 9.89
 * against the signal's own slope while BASS read 1.04 at the same Q - not
 * anything about proximity to Nyquist. */
static float g_tga_nyq_clamp = 0.45f;
static void tga_set_nyquist_clamp(double f) {
	if (f > 0.05 && f <= 0.5) g_tga_nyq_clamp = (float)f;
}
static double tga_get_nyquist_clamp() { return (double)g_tga_nyq_clamp; }

struct tga_biquad {
	float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
	float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;

	void kur(float fc, float q, float sr) {
		if (!(sr > 0.0f) || !(q > 0.0f)) return;
		/* Kept a little clear of Nyquist - see g_tga_nyq_clamp, which also
		records that the stability reason first given here was wrong: 0.50
		measured stable, because at Nyquist the numerator and denominator
		coincide and the filter degenerates into a pass-through rather than an
		oscillator. The bound remains because that pass-through carries a 1.5%
		gain error and a cutoff up there is inaudible anyway. */
		const float en_cok = sr * g_tga_nyq_clamp;
		if (fc > en_cok) fc = en_cok;
		if (fc < 10.0f) fc = 10.0f;
		const float w0 = 6.283185307179586f * fc / sr;
		const float cw = cosf(w0);
		const float alpha = sinf(w0) / (2.0f * q);
		const float a0 = 1.0f + alpha;
		const float inv = 1.0f / a0;
		b0 = ((1.0f - cw) * 0.5f) * inv;
		b1 = (1.0f - cw) * inv;
		b2 = b0;
		a1 = (-2.0f * cw) * inv;
		a2 = (1.0f - alpha) * inv;
	}

	/* RBJ high shelf, same DF-I state as the lowpass above, so its
	 * coefficients can move between blocks (profile presence and the
	 * HF-weighted ILD below) without a state transient. Unity gain
	 * at DC, gain_db at the top; fc is where the shelf turns. */
	void kur_ust_raf(float gain_db, float fc, float q, float sr) {
		if (!(sr > 0.0f) || !(q > 0.0f)) return;
		const float en_cok = sr * g_tga_nyq_clamp;
		if (fc > en_cok) fc = en_cok;
		if (fc < 10.0f) fc = 10.0f;
		const float A = powf(10.0f, gain_db / 40.0f);
		const float w0 = 6.283185307179586f * fc / sr;
		const float cw = cosf(w0);
		const float alpha = sinf(w0) / (2.0f * q);
		const float sq = 2.0f * sqrtf(A) * alpha;
		const float a0 = (A + 1.0f) - (A - 1.0f) * cw + sq;
		const float inv = 1.0f / a0;
		b0 = A * ((A + 1.0f) + (A - 1.0f) * cw + sq) * inv;
		b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw) * inv;
		b2 = A * ((A + 1.0f) + (A - 1.0f) * cw - sq) * inv;
		a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cw) * inv;
		a2 = ((A + 1.0f) - (A - 1.0f) * cw - sq) * inv;
	}

	inline float isle(float x) {
		const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
		x2 = x1; x1 = x;
		y2 = y1; y1 = y;
		return y;
	}

	/* One block in place while the coefficients move linearly, sample by
	sample, from eski's to this filter's own. Used only across a switch of the
	direct mode (tga_dsp_state::okluzyon_kayan): a cutoff gliding down from
	near Nyquist changes the coefficients most per block exactly there, and a
	per-block step of them measured as a kink in 40b's toggle with script
	occlusion. The hand chain never takes this path. */
	void isle_kayarak(float* buf, unsigned int n, const tga_biquad& eski) {
		if (n == 0) return;
		const float inv = 1.0f / (float)n;
		const float db0 = (b0 - eski.b0) * inv, db1 = (b1 - eski.b1) * inv, db2 = (b2 - eski.b2) * inv;
		const float da1 = (a1 - eski.a1) * inv, da2 = (a2 - eski.a2) * inv;
		float c0 = eski.b0, c1 = eski.b1, c2 = eski.b2, d1 = eski.a1, d2 = eski.a2;
		for (unsigned int i = 0; i < n; i++) {
			c0 += db0; c1 += db1; c2 += db2; d1 += da1; d2 += da2;
			const float x = buf[i];
			const float y = c0 * x + c1 * x1 + c2 * x2 - d1 * y1 - d2 * y2;
			x2 = x1; x1 = x;
			y2 = y1; y1 = y;
			buf[i] = y;
		}
	}

	/* Seeded from the signal, NOT zeroed.
	
	Zeroing the history mid-cycle makes the output jump, and it did: measured
	5.21 against the signal's own slope in a single burst at the exact moment
	occlusion engaged, identical under both glide settings because both reset
	once at the same instant. It even reproduced the artefact's one-channel
	signature, because a mono discontinuity reaches the two ears through
	different HRTF responses.
	
	A lowpass has unity DC gain, so its steady-state output for a constant
	input v IS v. Seeding every state with the current sample therefore makes
	the filter behave as though it had been seeing that value forever, and the
	first filtered sample continues the waveform instead of stepping off it. */
	void tohumla(float v) { x1 = x2 = y1 = y2 = v; }
};

/* Runs the biquad on a tone it generates itself and writes a 32-bit float
 * wav: no FMOD, no HRTF, no distance gain, so what comes out IS the filter.
 *
 * This exists because the filter's 1.05 against BASS's 1.00 was attributed to
 * the surrounding chain without being measured. An independent implementation
 * of the same RBJ formula can now be compared to this sample for sample, which
 * checks the coefficients AND the Direct Form I state update - the latter
 * being the whole reason for choosing DF-I, and the part a coefficient
 * comparison would miss. */
/* Four parameters, and the sample rate is fixed at 48000 inside: a six
parameter registration whose first argument was a string reference left the
script engine reporting an invalid configuration, and the rate was never a
variable worth spending an argument on. */
static bool tga_biquad_dump(const std::string& yol, double fc, double q, double ton_hz) {
	const double saniye = 0.5;
	const double sr = 48000.0;
	const int n = (int)(saniye * sr);
	if (n <= 0 || sr <= 0.0) return false;
	tga_biquad bq;
	bq.kur((float)fc, (float)q, (float)sr);
	/* Seeded the way the DSP seeds it, so the very first sample is produced
	under the same rule the engine uses. */
	const float ilk = (float)(0.5 * sin(0.0));
	bq.tohumla(ilk);
	std::vector<float> cik((size_t)n);
	for (int i = 0; i < n; i++) {
		const float x = (float)(0.5 * sin(6.283185307179586 * ton_hz * i / sr));
		cik[(size_t)i] = bq.isle(x);
	}
	/* std::fopen, NOT fopen_s: the latter is a Microsoft extension and the
	macOS/Android builds fail on it with "use of undeclared identifier"
	(measured on a macos-14 runner). tga_capture.h already opens its wav this
	way, so this is the portable pattern the file next door uses. */
	FILE* f = std::fopen(yol.c_str(), "wb");
	if (!f) return false;
	const unsigned int veri = (unsigned int)(n * 4);
	const unsigned int oran = (unsigned int)sr;
	const unsigned short kanal = 1, bit = 32, bicim = 3; /* IEEE float */
	const unsigned int bayt_sn = oran * 4;
	const unsigned short blok = 4;
	fwrite("RIFF", 1, 4, f);
	unsigned int boy = 36 + veri; fwrite(&boy, 4, 1, f);
	fwrite("WAVEfmt ", 1, 8, f);
	unsigned int fmt = 16; fwrite(&fmt, 4, 1, f);
	fwrite(&bicim, 2, 1, f); fwrite(&kanal, 2, 1, f);
	fwrite(&oran, 4, 1, f); fwrite(&bayt_sn, 4, 1, f);
	fwrite(&blok, 2, 1, f); fwrite(&bit, 2, 1, f);
	fwrite("data", 1, 4, f); fwrite(&veri, 4, 1, f);
	fwrite(cik.data(), 4, (size_t)n, f);
	fclose(f);
	return true;
}

/* Q for the occlusion filter. 0.3 rather than a Butterworth 0.707 because 0.3
 * is what STW has shipped for years (legacy_sound/sound.cpp:1647 passes it
 * straight to BASS_BFX_BQF) - an over-damped filter with no resonance peak at
 * all. Settable because the right value is a listening question. */
static std::atomic<float> g_tga_occ_q{0.3f};

/* THE LISTENER'S OWN MEDIUM: one value for every world sound, because it is a
property of the EARS rather than of any path. Submerged, a sound beside the
listener is muffled although the path to it is zero units long, and no amount
of walking that path can produce the number.

Separate from the occlusion filter on purpose. Charged through it instead, the
medium ate the whole cutoff range and every submerged sound read the floor -
near and far became indistinguishable, which is what the user reported. With
its own filter the path keeps its range and the two are heard apart.

350 Hz and Q 0.5 are STW's measured values (includes/stw.nvgt:5305,
"$slp:lowpass:350:0:0.5"), and the game writes them rather than the engine
choosing: materials belong to the script in this project. Zero is OFF, and
then the filter is bypassed rather than opened to Nyquist. */
static std::atomic<float> g_tga_medium_cutoff{0.0f};
static std::atomic<float> g_tga_medium_q{0.5f};
/* Per BLOCK, like the occlusion glide and for the same reason: a coefficient
change can then never land mid-buffer. 0.19 puts the transition at about
390 ms, which is what STW's staged ramp takes end to end (4 stages at 25 ms,
14 at 10, 3 at 50). The target is glided in Hz, not in octaves, because STW's
stages are linear in Hz too. */
static std::atomic<float> g_tga_medium_glide{0.19f};

/* WHERE THE GLIDE IS, published by the bus filter for the D-key dump and for
tests. The filter owns the value; this is a copy nobody steers by.

It was briefly the other way round - shared state that every per-sound filter
read and one of them advanced - and that only existed because the filter was
per sound. A test refused that arrangement first: every playing sound's filter
opened on the same block when the listener submerged, and an opening filter
starts AT its target, so crossing the surface was a step for all of them. The
bus has one filter, so there is nothing to coordinate.

Negative means it has not run yet. */
static std::atomic<float> g_tga_medium_now{-1.0f};

/* The free value: where the filter sits when there is no medium. Not Nyquist -
a biquad degrades exactly there, which is the mistake the old engine made with
22000 against a 24000 Nyquist. */
static inline float tga_medium_serbest() { return (float)g_tga_rate * 0.45f; }


static void tga_set_listener_medium(double cutoff_hz, double q) {
	float c = (float)cutoff_hz;
	if (!(c > 0.0f)) c = 0.0f;
	g_tga_medium_cutoff.store(c, std::memory_order_relaxed);
	float qq = (float)q;
	/* RBJ resonance starts at the flat value; below it the design degenerates.
	The old engine passed 0.3 to FMOD, which clamped it silently. */
	if (!(qq >= 0.1f)) qq = 0.1f;
	g_tga_medium_q.store(qq, std::memory_order_relaxed);
}
static double tga_get_listener_medium_cutoff() {
	return (double)g_tga_medium_cutoff.load(std::memory_order_relaxed);
}
static double tga_get_listener_medium_q() {
	return (double)g_tga_medium_q.load(std::memory_order_relaxed);
}
static void tga_set_listener_medium_glide(double g) {
	float v = (float)g;
	if (!(v > 0.0f)) v = 0.0f;
	if (v > 1.0f) v = 1.0f;
	g_tga_medium_glide.store(v, std::memory_order_relaxed);
}
/* WHERE THE GLIDE IS RIGHT NOW, for diagnosis and for tests. Negative means
it has not run yet. Added because the transition envelope showed the sweep
still moving after 900 ms and modelling the tone back to a cutoff was a guess;
the engine knows the number, so it says it. */
static double tga_get_listener_medium_now() {
	return (double)g_tga_medium_now.load(std::memory_order_relaxed);
}
static double tga_get_listener_medium_glide() {
	return (double)g_tga_medium_glide.load(std::memory_order_relaxed);
}
static void tga_set_occlusion_q(double q) {
	if (q > 0.05 && q < 10.0) g_tga_occ_q.store((float)q, std::memory_order_relaxed);
}
static double tga_get_occlusion_q() { return (double)g_tga_occ_q.load(std::memory_order_relaxed); }

/* How fast the cutoff moves toward its target, as a fraction of the remaining
 * gap PER BLOCK. Per block, not per call: the old engine advanced one step per
 * set_position and sound_pool skips that call when nothing moves, so its sweep
 * froze halfway and then crept on with every step the player took - muffling
 * that changed regardless of direction. A rate owned by the mixer cannot do
 * that whatever the game's update pattern. */
static std::atomic<float> g_tga_occ_glide{0.08f};
static void tga_set_occlusion_glide(double g) {
	if (g > 0.0 && g <= 1.0) g_tga_occ_glide.store((float)g, std::memory_order_relaxed);
}
static double tga_get_occlusion_glide() { return (double)g_tga_occ_glide.load(std::memory_order_relaxed); }

/* HRTF ON/OFF, global. The binaural path stays the default; false sends
every sound through the flat stereo path (amplitude pan law) in the DSP
below. Not an optimisation - HRTF costs 0.023 ms per source per block,
measured - but a player preference: some listeners want plain stereo. */
/* FLAT PATH GAIN: ONE CONSTANT, AND THE REASON IS A MEASUREMENT THAT
 * KILLED THE FANCIER VERSION.
 *
 * Constant power keeps gl^2+gr^2 = 1 at every angle, so this path has a
 * flat level by construction. The binaural path does NOT: Steam Audio's
 * output varies with angle, and - this is the part that decided the
 * design - it varies DIFFERENTLY at different frequencies. Measured with
 * per-channel peaks, binaural level relative to its own centre:
 *
 *     broadband ambience, 90 deg out   3.8 dB QUIETER than centre
 *     1 kHz tone,         60 deg out   1.7 dB LOUDER  than centre
 *
 * An angular gain profile was written first (1.608 ahead falling to 1.0
 * at the sides, fitted to the broadband numbers). It matched the centre
 * to 0.002 dB and then missed the tone at 60 degrees by 3.9 dB, because
 * it was fitting a frequency-dependent curve with a frequency-independent
 * law. A flat 1.608 is within 0.9 dB on the tone and 2.3 dB on the
 * broadband material - worse at one point, better everywhere else, and
 * honest about what a pan law can do.
 *
 * 1.608 (+4.12 dB) is measured: constant power alone came out 4.12 dB
 * quiet against the binaural path, because Steam Audio does not
 * normalise its binaural output to the same convention. The number
 * belongs to the HRTF data it ships; if that changes, t_duz_stereo says
 * so rather than someone noticing by ear a year later. */
static const float TGA_DUZ_KAZANC = 1.608f;
static std::atomic<bool> g_tga_hrtf_acik{true};
static void tga_set_hrtf_acik(bool v) { g_tga_hrtf_acik.store(v, std::memory_order_relaxed); }
static bool tga_get_hrtf_acik() { return g_tga_hrtf_acik.load(std::memory_order_relaxed); }

static std::atomic<float> g_tga_blend_distance{3.0f};
static void tga_set_blend_distance(double d) {
	float v = (float)d;
	if (!(v >= 0.0f)) v = 0.0f;
	g_tga_blend_distance.store(v, std::memory_order_relaxed);
}
static double tga_get_blend_distance() {
	return (double)g_tga_blend_distance.load(std::memory_order_relaxed);
}

/* ILD REINFORCEMENT (Jardel 2026-12-21): measured offline with
 * pink noise at distance 5, the default HRTF gives only about
 * 2.1 dB of interaural level difference at the side, which is
 * why left/right felt weak next to King Audio. This adds ear
 * gains on top of the binaural image: half the boost up on the
 * near ear, half down on the far ear, following sin(azimuth)
 * and the near-field blend, smoothed per sample so crossing
 * the centreline never clicks. 6 dB at the side by default;
 * 0 restores the raw HRTF exactly. Front/back and up/down
 * cues are the game's directional shelf (sound_pool). */
static std::atomic<float> g_tga_ild_boost_db{6.0f};
static void tga_set_ild_boost_db(double db) {
	float v = (float)db;
	if (!(v >= 0.0f)) v = 0.0f;
	if (v > 24.0f) v = 24.0f;
	g_tga_ild_boost_db.store(v, std::memory_order_relaxed);
}
static double tga_get_ild_boost_db() {
	return (double)g_tga_ild_boost_db.load(std::memory_order_relaxed);
}

/* PER-PROFILE PRESENCE (Jardel 2026-12-21, sharper/clearer in every
 * profile): measured offline with the same pink noise in front at
 * 3 tiles, the 21 HRTF sets span spectral centroids from 1668 Hz
 * (profile 4) to 7058 Hz (profile 16) - some heads sound muffled,
 * 15/16/17 sound harsh, at the same renormalised volume. The game
 * hands this stage a high-shelf trim per profile (3.5 kHz,
 * Q 0.707), fitted as 4*log2(4300/centroid) dB and capped by the
 * table itself (+5.5 dB dullest, -2.9 dB brightest), plus a makeup
 * gain that holds the pink-noise RMS of that profile exactly where
 * it was, so clarity moves and volume does not. Both scale with
 * the near-field blend: a dry centred sound never passes the HRTF
 * and is never shelved. 0/0 is the raw profile, sample for sample
 * apart from the ILD shelf below. Clamped here so a bad caller
 * cannot blast or bury the top end. */
static std::atomic<float> g_tga_hrtf_presence_db{0.0f};
static std::atomic<float> g_tga_hrtf_presence_makeup_db{0.0f};
static void tga_set_hrtf_presence(double shelf_db, double makeup_db) {
	float v = (float)shelf_db;
	if (!(v >= -12.0f)) v = -12.0f;
	if (v > 12.0f) v = 12.0f;
	g_tga_hrtf_presence_db.store(v, std::memory_order_relaxed);
	float m = (float)makeup_db;
	if (!(m >= -12.0f)) m = -12.0f;
	if (m > 12.0f) m = 12.0f;
	g_tga_hrtf_presence_makeup_db.store(m, std::memory_order_relaxed);
}
static double tga_get_hrtf_presence_db() {
	return (double)g_tga_hrtf_presence_db.load(std::memory_order_relaxed);
}
static double tga_get_hrtf_presence_makeup_db() {
	return (double)g_tga_hrtf_presence_makeup_db.load(
		std::memory_order_relaxed);
}

/* INSTANT function of position: no smoothing, no threshold.
 *
 * That is the whole difference from the engine this replaced. king smoothed
 * this value and then thresholded it, so a lagging number sat on an edge and
 * oscillated between dry and binaural; legacy computes it from the position
 * every block and bypasses only at exactly (0,0,0), and legacy is clean.
 * Nothing here lags and nothing here has an edge to sit on. */
static float tga_blend_for(float sx, float sy, float sz, float pan_step = 1.0f) {
	/* pan_step DIVIDES the blend distance, so 0.2 moves full spatialisation
	from 3 units out to 15. Zero is legacy's "never spatialise" rather than a
	division to guard: its blend formula multiplies by pan_step, so zero makes
	the blend zero. */
	if (!(pan_step > 0.0f)) return 0.0f;
	float bd = g_tga_blend_distance.load(std::memory_order_relaxed);
	if (!(bd > 0.0f)) return 1.0f;
	bd /= pan_step;
	const float dx = sx - g_tga_lx.load(std::memory_order_relaxed);
	const float dy = sy - g_tga_ly.load(std::memory_order_relaxed);
	const float dz = sz - g_tga_lz.load(std::memory_order_relaxed);
	float d = sqrtf(dx * dx + dy * dy + dz * dz);
	if (!(d >= 0.0f)) return 1.0f;   /* NaN takes the spatialised branch */
	float b = d / bd;
	if (b > 1.0f) b = 1.0f;
	if (!(b >= 0.0f)) b = 0.0f;
	return b;
}
static void tga_set_distance_quantize(bool v) {
	g_tga_distance_quantize.store(v, std::memory_order_relaxed);
}
static bool tga_get_distance_quantize() {
	return g_tga_distance_quantize.load(std::memory_order_relaxed);
}
static void tga_set_realistic_distance(bool v) {
	g_tga_realistic_distance.store(v, std::memory_order_relaxed);
}
static bool tga_get_realistic_distance() {
	return g_tga_realistic_distance.load(std::memory_order_relaxed);
}

static void tga_set_max_distance(double d) {
	const float m = (d > 0.0) ? (float)d : 220.0f;
	g_tga_max_distance.store(m, std::memory_order_relaxed);
	if (g_tga_rolloff_ref.load(std::memory_order_relaxed) >= m)
		g_tga_rolloff_ref.store(m * 0.5f, std::memory_order_relaxed);
}
static double tga_get_max_distance() {
	return g_tga_max_distance.load(std::memory_order_relaxed);
}

/* NORMALISED inverse-distance attenuation.
 *
 * MEASURED on Steam Audio 4.8.0: iplDistanceAttenuationCalculate returns
 * 1 / max(distance, minDistance). With minDistance 15 that is 1/15 = 0.0667
 * for anything closer than 15 units, not 1.0.
 *
 * The function's own documentation only promises "between 0 and 1", which
 * 0.0667 satisfies. The minDistance field reads "no distance attenuation is
 * applied to any sound whose distance from the listener is less than this
 * value" - that sentence is about what VARIES (the distance is clamped, so
 * the gain stops rising), not about the absolute scale. A 1/r law does not
 * equal 1 at r = minDistance unless someone normalises it.
 *
 * Worth knowing why this is easy to miss: with minDistance = 1 the raw value
 * IS 1.0 up close, so nothing looks wrong and no normalisation seems needed.
 * The scale only becomes visible with a large reference distance. Whether
 * other Steam Audio versions normalise is untested here - only 4.8.0 was
 * measured, and the behaviour above is what this engine relies on.
 *
 * MEASURED: the chain lost 23.5 dB where the model was expected to be unity,
 * and 1/15 is exactly -23.5 dB. Left alone, every sound in the game would
 * have played 23 dB quiet and the symptom would have read as "everything is
 * too quiet", with the cause three layers down.
 *
 * Multiplying by minDistance restores the convention a game expects: full
 * level within the reference distance, inverse falloff beyond it. The
 * multiplication is here, in one place, rather than in the caller, so the
 * query and the DSP can never disagree about it. */
static float tga_attenuation_for(float sx, float sy, float sz,
	float volume_step = 1.0f) {
	const float ref = g_tga_rolloff_ref.load(std::memory_order_relaxed);
	/* volume_step DIVIDES the range, as in legacy's 125.0 / volume_step: 0.05
	carries a sound to 2500 units, 3.0 cuts it off at about 42. Zero is
	legacy's infinite range - the denominator goes to infinity and the sound
	never attenuates - so it is honoured rather than guarded against. */
	float maxd = g_tga_max_distance.load(std::memory_order_relaxed);
	if (volume_step > 0.0f) maxd /= volume_step;
	else return 1.0f;

	const float dx = sx - g_tga_lx.load(std::memory_order_relaxed);
	const float dy = sy - g_tga_ly.load(std::memory_order_relaxed);
	const float dz = sz - g_tga_lz.load(std::memory_order_relaxed);
	float d = sqrtf(dx * dx + dy * dy + dz * dz);
	if (!(d >= 0.0f)) d = 0.0f;   /* also catches NaN */
	/* Floored BEFORE the law, exactly where legacy floors it: flooring the
	result instead would quantise the gain rather than the distance and give a
	different set of steps. */
	if (g_tga_distance_quantize.load(std::memory_order_relaxed)) d = floorf(d);

	/* TWO MODELS, and the default is the one the game actually uses.

	MEASURED BY PLAYING: with the 1/r model the user reported "10 adim
	atiyorum 1 adim uzaklasmisim gibi oluyor" - ten steps felt like one - and
	separately that objects stayed audible too far. Both come from the same
	mistake: king has two models and I had implemented the unused one.

	    king_common.h:887   g_realistic_distance = false     <- DEFAULT
	    mainloop.nvgt:200   //king_realistic_distance = true  <- COMMENTED OUT

	    distance   legacy (the game)   1/r (what was built)
	          10        -8.0 dB            -4.4 dB
	          25       -20.0 dB            -9.5 dB
	         125       silent             -18.0 dB

	The legacy branch is linear in DECIBELS: volume falls linearly with
	distance and the gain is 10^((volume*100-100)/20), which is a constant
	-0.8 dB per unit at the default range and reaches silence exactly at
	max_dist. That it arrives at zero by construction is also why there is no
	taper here any more - the taper existed only to pull the 1/r curve down to
	a boundary it never reached by itself. */
	if (!g_tga_realistic_distance.load(std::memory_order_relaxed)) {
		if (!(maxd > 0.0f)) return 0.0f;
		float volume = 1.0f - d / maxd;
		if (volume <= 0.0f) return 0.0f;
		if (volume > 1.0f) volume = 1.0f;
		float att = powf(10.0f, (volume * 100.0f - 100.0f) / 20.0f);
		if (att > 1.0f) att = 1.0f;
		if (!(att >= 0.0f)) att = 0.0f;
		return att;
	}

	/* The 1/r model, kept for the flag. king's shape exactly out to 80% of
	the range, then faded to zero so a source can still be culled - the curve
	never reaches zero on its own, and a hard cut would be a step the size of
	whatever the gain was just inside the boundary. */
	const float temel = ref / (ref + d);
	float att;
	if (!(maxd > ref)) {
		att = temel;
	} else {
		const float bas = maxd * 0.8f;
		if (d <= bas) {
			att = temel;
		} else {
			const float w = (maxd - d) / (maxd - bas);
			att = temel * ((w > 0.0f) ? w : 0.0f);
		}
	}
	if (att > 1.0f) att = 1.0f;
	if (!(att >= 0.0f)) att = 0.0f;
	return att;
}

static double tga_blend_at(double sx, double sy, double sz) {
	return (double)tga_blend_for((float)sx, (float)sy, (float)sz);
}

/* Script-facing query of the attenuation Steam Audio computes for a position.
Diagnostic surface, same reasoning as tga_dir_x: a level measured at the end
of the chain cannot say whether an unexpected loss came from the model, the
effect or something else. */
static double tga_distance_attenuation(double sx, double sy, double sz) {
	return tga_attenuation_for((float)sx, (float)sy, (float)sz);
}

/* The two range settings are validated AS A PAIR.
 *
 * Each one validated only itself against zero, and nothing checked that the
 * reference is smaller than the maximum. Setting the rolloff to 300 against
 * the default maximum of 220 - or raising the rolloff before raising the
 * maximum - fell into the unbounded branch and silently restored exactly the
 * leakage the bounded model was added to remove: a source at 1000 units back
 * to -36 dB, and individually inaudible sources sum. No error, no symptom
 * except "something far away is audible again".
 *
 * Now the pair is kept ordered: whichever one is set, the other is pushed out
 * of the way if it has to be. Clamping rather than refusing, because a script
 * setting them in either order should end up with a usable range either way. */
static void tga_set_rolloff(double ref) {
	const float r = (ref > 0.0) ? (float)ref : 15.0f;
	g_tga_rolloff_ref.store(r, std::memory_order_relaxed);
	if (g_tga_max_distance.load(std::memory_order_relaxed) <= r)
		g_tga_max_distance.store(r * 2.0f, std::memory_order_relaxed);
}
static double tga_get_rolloff() {
	return g_tga_rolloff_ref.load(std::memory_order_relaxed);
}

struct tga_dsp_state {
	/* Shared, not raw: the sound object can be deleted while this DSP is
	still fading out on its channel. See the note in tga_space.h. */
	std::shared_ptr<tga_space_snapshot> space;
	IPLBinauralEffect binaural;
	IPLDirectEffect direct;
	IPLAudioBuffer mono_in;
	IPLAudioBuffer direct_out;
	IPLAudioBuffer stereo_out;
	int frame;

	/* Consecutive blocks with zero attenuation. The short circuit waits for
	this to pass a threshold rather than engaging the moment the gain hits
	zero, because the effect's own output has not reached zero yet. */
	int sessiz_blok;
	/* The occlusion lowpass and where its cutoff currently is. Zero target
	means no occlusion at all, and then the filter is BYPASSED rather than
	opened up to Nyquist - the old engine set 22000 Hz against a 24000 Nyquist
	for "almost nothing", which is precisely where a biquad degrades. */
	tga_biquad okluzyon;
	float okluzyon_simdi = 0.0f;
	bool okluzyon_acik = false;


	/* Last block's distance gain, for the RAMPA mode's interpolation.
	Negative means "no previous block", so a sound's first block applies its
	gain flat instead of ramping up from silence. */
	float son_att = -1.0f;

	/* STEREO SOURCE: the file itself has two (or more) channels, so the chain
	runs two channels end to end instead of averaging them first. See
	tga_dsp_stereo_isle.

	Decided from the SOURCE FILE, never from the callback's inchannels: the
	descriptor pins the input to two channels, so FMOD upmixes a mono file
	before the callback and inchannels reads 2 for both. A plain bool, not an
	atomic, because it is written once in tga_dsp_create before the DSP is
	handed to FMOD and never again - the mixer thread cannot see the DSP
	before that write.

	When it is true, mono_in and direct_out hold TWO channels and the direct
	effect was created for two; the names stay because the mono chain is the
	one that owns them. A mono sound allocates exactly what it always did. */
	bool stereo = false;
	/* R's occlusion filter. Same cutoff as L's every block (the glide state,
	okluzyon_simdi / okluzyon_acik, is shared); only the sample history is
	per channel. */
	tga_biquad okluzyon_r;

	/* STEAM DIRECT PATH (tga_steam_adim): the 3-band gain being applied,
	gliding per block toward the simulated one; whether the direct effect is
	applying it at all (false = bypassed, the hand chain untouched); whether
	simulated values have arrived since it started; blocks this DSP has
	processed, so a sound's first blocks adopt their values instead of gliding
	in from no occlusion. */
	float steam_g[3] = {1.0f, 1.0f, 1.0f};
	/* ILD reinforcement ear gains, smoothed per sample. */
	float ild_gl = 1.0f, ild_gr = 1.0f;
	/* Presence/HF-ILD shelf: one DF-I biquad per ear, the shelf
	 * gain currently applied to each (gliding per block toward its
	 * target), the makeup gain smoothed per sample, and whether
	 * the stage is in the path at all (false = bit-identical). */
	tga_biquad pres_l, pres_r;
	float pres_db_l = 0.0f, pres_db_r = 0.0f;
	float pres_makeup = 1.0f;
	bool pres_acik = false;
	bool steam_acik = false;
	bool steam_gecerli = false;
	unsigned int bloklar = 0;
	/* The script's occlusion gain across a mode switch (tga_el_okluzyon): the
	gain in use while it glides, and whether it is gliding (false = the hand
	chain reads occ_gain as it is). steam_son: the previous block's mode, so a
	switch back to hand opens the script's lowpass from wide open rather than
	at its target. */
	float el_occ = 1.0f;
	bool el_suzul = false;
	bool steam_son = false;
	/* The script's lowpass is moving because of the direct mode (held open
	in steam, or gliding back to its cutoff after steam): its coefficients
	are then interpolated per sample (tga_biquad::isle_kayarak) until the
	glide has arrived. */
	bool okluzyon_kayan = false;

	tga_dsp_state() : binaural(nullptr), direct(nullptr),
		mono_in{}, direct_out{}, stereo_out{}, frame(0), sessiz_blok(0) {}
};

/* ---- STEAM DIRECT PATH, the sound's half ----
 *
 * king_phonon_propagation = true (tga_sim.h, THE STEAM DIRECT PATH). The
 * distance gain stays tg_audio's; the script's occlusion is ignored; Steam
 * Audio's occlusion, transmission and air absorption become one 3-band gain,
 *     g[b] = air[b] * (occ + (1 - occ) * transmission[b])
 * - Steam Audio's own direct-effect formula - applied by the sound's
 * iplDirectEffect as its air-absorption EQ (the effect normalises the bands
 * and interpolates EQ and gain across the frame).
 *
 * SMOOTHED PER BLOCK. The applied gain glides toward the target by the
 * occlusion glide (sound_occlusion_glide, 0.08 of the gap per block, ~130 ms),
 * so a door closing or a toggle of the mode never steps. A sound's first
 * block takes its values as they are instead - primed at attach, before the
 * channel is unpaused (tga_sim.h, THE PRIME) - so a one-shot behind a wall
 * starts behind it rather than gliding in. Should the prime have had nothing
 * to give (no committed scene yet), the first values to arrive within
 * TGA_STEAM_BASLANGIC blocks are still adopted as they are.
 *
 * BYPASSED IN HAND MODE. Once the mode is hand and the glide is back at 1 on
 * every band, the effect is not applied at all and the chain is exactly the
 * hand chain - bit-identical to the build before steam existed.
 *
 * AIR ABSORPTION is computed here from the distance (scaled to metres by
 * sound_scene_scale) with Steam Audio's default model, which needs no
 * simulator - so steam with no scene still has it, and only it.
 * tga_air_absorption_error pins the coefficients against
 * iplAirAbsorptionCalculate. */
static const float TGA_HAVA_KATSAYI[3] = {0.0002f, 0.0017f, 0.0182f};
static const unsigned int TGA_STEAM_BASLANGIC = 8;

static inline void tga_hava_emilimi(float d, float* g) {
	for (int b = 0; b < 3; b++) g[b] = expf(-TGA_HAVA_KATSAYI[b] * d);
}

static double tga_air_absorption_error() {
	if (!g_tga_ipl) return 1.0;
	IPLAirAbsorptionModel m{};
	m.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
	double en = 0.0;
	const float mesafe[6] = {0.0f, 1.0f, 5.0f, 20.0f, 100.0f, 400.0f};
	for (int i = 0; i < 6; i++) {
		float ipl[3] = {0, 0, 0}, biz[3];
		iplAirAbsorptionCalculate(g_tga_ipl, IPLVector3{0.0f, mesafe[i], 0.0f}, IPLVector3{0.0f, 0.0f, 0.0f}, &m, ipl);
		tga_hava_emilimi(mesafe[i], biz);
		for (int b = 0; b < 3; b++) {
			const double f = std::fabs((double)ipl[b] - (double)biz[b]);
			if (f > en) en = f;
		}
	}
	return en;
}

/* One block of the steam state. Returns whether the effect applies a gain
this block (g filled), and sets yeni when it starts applying it this block -
the caller resets the effect's EQ state then, unless the effect also carries
the distance gain (gain mode EFEKT), whose interpolation a reset would cut. */
static inline bool tga_steam_adim(tga_dsp_state* st, bool steam, float* g, bool& yeni) {
	yeni = false;
	st->bloklar++;
	float t[3] = {1.0f, 1.0f, 1.0f};
	bool gecerli = false;
	if (steam && st->space) {
		const float dx = st->space->x.load(std::memory_order_relaxed) - g_tga_lx.load(std::memory_order_relaxed);
		const float dy = st->space->y.load(std::memory_order_relaxed) - g_tga_ly.load(std::memory_order_relaxed);
		const float dz = st->space->z.load(std::memory_order_relaxed) - g_tga_lz.load(std::memory_order_relaxed);
		const float d = sqrtf(dx * dx + dy * dy + dz * dz) * g_tga_sim_scale.load(std::memory_order_relaxed);
		if (std::isfinite(d)) tga_hava_emilimi(d, t);
		if (st->space->steam_ok.load(std::memory_order_acquire)) {
			float occ = st->space->steam_occ.load(std::memory_order_relaxed);
			const float tr[3] = {st->space->steam_tr0.load(std::memory_order_relaxed),
				st->space->steam_tr1.load(std::memory_order_relaxed),
				st->space->steam_tr2.load(std::memory_order_relaxed)};
			occ = occ < 0.0f ? 0.0f : (occ > 1.0f ? 1.0f : occ);
			for (int b = 0; b < 3; b++) {
				float v = tr[b] < 0.0f ? 0.0f : (tr[b] > 1.0f ? 1.0f : tr[b]);
				t[b] *= occ + (1.0f - occ) * v;
			}
			gecerli = true;
		}
	}
	const bool basta = st->bloklar <= TGA_STEAM_BASLANGIC;
	if (!st->steam_acik) {
		if (!steam) return false;
		st->steam_acik = true;
		st->steam_gecerli = gecerli;
		yeni = true;
		for (int b = 0; b < 3; b++) st->steam_g[b] = basta ? t[b] : 1.0f;
	} else if (gecerli && !st->steam_gecerli && basta) {
		/* The first simulated values for a sound that just started. */
		st->steam_gecerli = true;
		for (int b = 0; b < 3; b++) st->steam_g[b] = t[b];
	} else {
		if (gecerli) st->steam_gecerli = true;
		const float k = g_tga_occ_glide.load(std::memory_order_relaxed);
		bool bir = true;
		for (int b = 0; b < 3; b++) {
			st->steam_g[b] += (t[b] - st->steam_g[b]) * k;
			if (std::fabs(st->steam_g[b] - 1.0f) > 1e-3f) bir = false;
		}
		if (!steam && bir) {
			/* Back at 1 in hand mode: hand chain from the next sample on. */
			st->steam_acik = false;
			st->steam_gecerli = false;
			for (int b = 0; b < 3; b++) st->steam_g[b] = 1.0f;
			return false;
		}
	}
	for (int b = 0; b < 3; b++) g[b] = st->steam_g[b];
	return true;
}

/* Applies the steam gain in place (the direct effect may run in place). */
static inline void tga_steam_uygula(tga_dsp_state* st, IPLAudioBuffer* buf, const float* g, bool yeni) {
	if (yeni) iplDirectEffectReset(st->direct);
	IPLDirectEffectParams dp{};
	dp.flags = IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION;
	for (int b = 0; b < 3; b++) dp.airAbsorption[b] = g[b];
	iplDirectEffectApply(st->direct, &dp, buf, buf);
}

/* STEAM IS DIEGETIC, like reflections (tga_sim_diegetik): only a sound whose
root bus is the diegetic bus or one of its children takes the steam path. A
positioned interface or music sound keeps the hand chain - the script's own
occlusion, if any - in either mode. The bus is read live, so a sound moved
off a diegetic bus glides out of steam like a mode toggle. */
static inline bool tga_steam_bu_ses(const tga_dsp_state* st) {
	return g_tga_steam_direct.load(std::memory_order_relaxed) && st->space
		&& tga_sim_diegetik(st->space->bus.load(std::memory_order_relaxed));
}

/* THE SCRIPT'S OCCLUSION GAIN for this block. Hand applies occ_gain, steam
ignores it; across a switch the gain glides by the occlusion glide instead of
stepping in one block. In hand mode with no switch in progress it is occ_gain
itself, so the hand chain stays bit-identical. A sound's first block takes its
mode's value as it is. Call after tga_steam_adim (bloklar counted). */
static inline float tga_el_okluzyon(tga_dsp_state* st, bool steam) {
	const float occ = st->space->occ_gain.load(std::memory_order_relaxed);
	if (!steam && !st->el_suzul) return occ;
	const float hedef = steam ? 1.0f : occ;
	if (!st->el_suzul) {
		st->el_suzul = true;
		st->el_occ = st->bloklar <= 1 ? hedef : occ;
	}
	st->el_occ += (hedef - st->el_occ) * g_tga_occ_glide.load(std::memory_order_relaxed);
	if (!steam && std::fabs(st->el_occ - occ) <= 1e-3f) {
		st->el_suzul = false;
		return occ;
	}
	return st->el_occ;
}

/* ---- REFLECTIONS, the sound's half: feeding its pool entry ----
 *
 * A sound that holds a reflection slot owns a pool entry (tga_sim.h). All its
 * DSP does is push (L+R)/2 of its input - the average of the callback's
 * channels, which for a mono file is exactly the mono chain's downmix - into
 * the entry's ring, taken BEFORE distance and occlusion: the simulated
 * reflections already carry the propagation loss of every path, and the dry
 * path's distance curve is tg_audio's own. The entry is rendered by the
 * world DSP (tga_refl_dunya), which is why the reflections outlive the sound:
 * a one-shot that ends, or a stop(), takes the channel and this DSP away but
 * not the entry, which rings out on its own.
 *
 * The sound's own output is never touched here, so with reflections off it is
 * bit-identical to the build before reflections existed. sessiz: the source is
 * out of range, and the world DSP ramps its input out. A full ring drops
 * samples rather than blocking (it only fills if the world DSP stops). */
static inline void tga_refl_besle(tga_dsp_state* st, const float* inbuffer, int inchannels,
	unsigned int length, bool sessiz) {
	if (!st->space || !inbuffer) return;
	/* The index is read AFTER counting in, so a game thread that unhooked
	this sound (index cleared, then tga_sim_quiesce_besle) either sees this
	feed counted in and waits for it, or this feed sees the cleared index. */
	if (!tga_sim_besle_enter()) return;
	const int gi = st->space->refl_giris.load(std::memory_order_seq_cst);
	if (gi < 0 || gi >= TGA_REFL_HAVUZ) { tga_sim_besle_leave(); return; }
	tga_refl_giris* e = g_tga_havuz[gi].load(std::memory_order_seq_cst);
	if (e && e->durum.load(std::memory_order_acquire) == 1 && !e->kesildi.load(std::memory_order_relaxed)) {
		e->sessiz.store(sessiz, std::memory_order_relaxed);
		const int ic = (inchannels > 0) ? inchannels : 1;
		const float inv = 1.0f / (float)ic;
		unsigned int w = e->yaz.load(std::memory_order_relaxed);
		const unsigned int r = e->oku.load(std::memory_order_acquire);
		for (unsigned int i = 0; i < length && w - r < TGA_REFL_HALKA; i++, w++) {
			const float* s = inbuffer + (size_t)i * ic;
			float acc = 0.0f;
			for (int c = 0; c < ic; c++) acc += s[c];
			e->halka[w & (TGA_REFL_HALKA - 1)] = acc * inv;
		}
		e->yaz.store(w, std::memory_order_release);
	}
	tga_sim_besle_leave();
}

static HS_RESULT HS_CALL tga_dsp_release_cb(HS_DSP_STATE* dsp_state) {
	{
		const unsigned long long bu = tga_bu_iplik();
		g_tga_release_thread.store(bu, std::memory_order_relaxed);
		const unsigned long long oyun = g_tga_game_thread.load(std::memory_order_relaxed);
		if (oyun != 0 && bu != oyun)
			g_tga_release_other.fetch_add(1, std::memory_order_relaxed);
	}
	g_tga_dsp_released.fetch_add(1, std::memory_order_relaxed);
	tga_dsp_state* st = nullptr;
	if (HS_DSP_GETUSERDATA(dsp_state, (void**)&st) != HS_OK || !st) return HS_OK;
	if (st->mono_in.data) iplAudioBufferFree(g_tga_ipl, &st->mono_in);
	if (st->direct_out.data) iplAudioBufferFree(g_tga_ipl, &st->direct_out);
	if (st->stereo_out.data) iplAudioBufferFree(g_tga_ipl, &st->stereo_out);
	if (st->direct) iplDirectEffectRelease(&st->direct);
	if (st->binaural) iplBinauralEffectRelease(&st->binaural);
	delete st;
	return HS_OK;
}

/* ---- STEREO SOURCES: two channels end to end, straight into the HRTF ----
 *
 * The mono chain averages L and R before anything else. For a stereo file
 * this chain keeps both channels through the distance gain and the occlusion
 * filter and hands the 2-channel buffer to iplBinauralEffectApply directly
 * ("in: Must be 1- or 2-channel"), which is what legacy_sound does
 * (sound.cpp phonon_dsp, the !s.env branch) and what the user chose.
 *
 * WHAT STEAM AUDIO DOES WITH TWO CHANNELS, measured in isolation (a
 * standalone program on phonon.dll, same HRTF settings, 48 kHz / 512):
 *
 *   spatialBlend 1   the two channels are AVERAGED and spatialised as one:
 *                    an L-only input reads exactly -6.02 dB against the same
 *                    signal fed as one channel, with the SAME interaural
 *                    difference (noise: -2.07 ahead, -13.01 at 45, -15.15 at
 *                    60 deg - identical to the mono input), and L=R input
 *                    equals the mono input to 0.000 dB at 0/45/60 deg, blend
 *                    0.5 and 1, on noise and 250 Hz / 1 kHz / 4 kHz tones.
 *                    So no comb and no level change - and no width either.
 *   spatialBlend 0   the input stereo passes through untouched (max error
 *                    2.4e-7 at Steam Audio's 128-sample latency; an L-only
 *                    input leaves the right ear at digital silence).
 *
 * So the stereo file keeps its own L/R exactly where the listener stands on
 * it, blends into the averaged binaural image by the blend distance, and
 * beyond it sounds as it did before this chain existed. */

/* The stereo chain. Called from tga_dsp_read_cb after the pass-through and
the silent short circuit, so everything those guarantee holds here: st is
valid, every buffer exists, outch is 2, the block fits the frame, and an
out-of-range source never gets this far. */
static HS_RESULT tga_dsp_stereo_isle(tga_dsp_state* st, const float* inbuffer,
	float* outbuffer, unsigned int length, int inchannels) {
	g_tga_stereo_blok.fetch_add(1, std::memory_order_relaxed);

	/* inchannels is 2 by the descriptor's contract; the stride and the R
	offset are still read from it so an input that broke the contract fills
	both channels from what is there rather than reading past it. */
	const int ic = (inchannels > 0) ? inchannels : 1;
	const int ro = (ic > 1) ? 1 : 0;
	float* l = st->mono_in.data[0];
	float* r = st->mono_in.data[1];
	for (unsigned int i = 0; i < length; i++) {
		l[i] = inbuffer[i * ic + 0];
		r[i] = inbuffer[i * ic + ro];
	}
	st->mono_in.numSamples = (int)length;
	st->direct_out.numSamples = (int)length;
	st->stereo_out.numSamples = (int)length;

	const float sx = st->space ? st->space->x.load(std::memory_order_relaxed) : 0.0f;
	const float sy = st->space ? st->space->y.load(std::memory_order_relaxed) : 0.0f;
	const float sz = st->space ? st->space->z.load(std::memory_order_relaxed) : 0.0f;

	/* Direction exactly as the mono chain computes it, pan included. */
	float dx = 0.0f, dy = 0.0f, dz = -1.0f;
	if (st->space) {
		tga_relative_direction(sx, sy, sz, dx, dy, dz);
		tga_pan_rotate(st->space->pan.load(std::memory_order_relaxed), dx, dy, dz);
	}

	/* DISTANCE: one attenuation value for both channels, in the mode the mono
	chain uses. EFEKT hands the 2-channel buffer to the direct effect, which
	was created for two channels; the flat modes multiply each channel with
	the same gain, and RAMPA ramps both from one shared start point so the
	image cannot tilt mid-block. */
	/* STEAM: the script's occlusion (gain and cutoff) is ignored and Steam
	Audio's 3-band gain applies after the distance, same as the mono chain. */
	const bool steam = tga_steam_bu_ses(st);
	float sg[3];
	bool syeni = false;
	const bool sa = tga_steam_adim(st, steam, sg, syeni);
	const float att = tga_attenuation_for(sx, sy, sz,
		st->space ? st->space->volume_step.load(std::memory_order_relaxed) : 1.0f)
		* (st->space ? tga_el_okluzyon(st, steam) : 1.0f);
	const int kmod = g_tga_gain_mode.load(std::memory_order_relaxed);
	float* zl = st->direct_out.data[0];
	float* zr = st->direct_out.data[1];
	if (kmod == TGA_KAZANC_EFEKT) {
		IPLDirectEffectParams dp{};
		dp.flags = IPL_DIRECTEFFECTFLAGS_APPLYDISTANCEATTENUATION;
		dp.distanceAttenuation = att;
		if (sa) {
			dp.flags = IPLDirectEffectFlags(dp.flags | IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION);
			for (int b = 0; b < 3; b++) dp.airAbsorption[b] = sg[b];
		}
		iplDirectEffectApply(st->direct, &dp, &st->mono_in, &st->direct_out);
	} else if (kmod == TGA_KAZANC_DUZ) {
		for (unsigned int i = 0; i < length; i++) {
			zl[i] = l[i] * att;
			zr[i] = r[i] * att;
		}
		st->son_att = att;
	} else {
		const float basla = (st->son_att < 0.0f) ? att : st->son_att;
		if (length > 0) {
			const float adim = (att - basla) / (float)length;
			float g = basla;
			for (unsigned int i = 0; i < length; i++) {
				zl[i] = l[i] * g;
				zr[i] = r[i] * g;
				g += adim;
			}
		}
		st->son_att = att;
	}
	if (sa && kmod != TGA_KAZANC_EFEKT) tga_steam_uygula(st, &st->direct_out, sg, syeni);

	/* OCCLUSION: the mono chain's glide, computed once, driving two filters
	with identical coefficients. Each filter is seeded from its own channel's
	first sample, for the reason tga_biquad::tohumla gives. In steam mode the
	target is "none", so a filter still open glides out and lets go; back in
	hand mode it glides in from wide open. */
	if (st->space) {
		const float hedef = steam ? 0.0f : st->space->occ_cutoff.load(std::memory_order_relaxed);
		if (!(hedef <= 0.0f && !st->okluzyon_acik)) {
			if (steam || st->steam_son) st->okluzyon_kayan = true;
			bool yeni = false;
			if (!st->okluzyon_acik) {
				st->okluzyon_simdi = st->steam_son ? (float)g_tga_rate * 0.45f : hedef;
				st->okluzyon.tohumla(zl[0]);
				st->okluzyon_r.tohumla(zr[0]);
				st->okluzyon_acik = true;
				yeni = true;
			} else if (hedef <= 0.0f) {
				const float serbest = (float)g_tga_rate * 0.45f;
				st->okluzyon_simdi += (serbest - st->okluzyon_simdi)
					* g_tga_occ_glide.load(std::memory_order_relaxed);
				/* Held wide open in steam mode while a script cutoff is set,
				as in the mono chain. */
				if (st->okluzyon_simdi >= serbest * 0.98f
					&& !(steam && st->space->occ_cutoff.load(std::memory_order_relaxed) > 0.0f))
					st->okluzyon_acik = false;
			} else {
				st->okluzyon_simdi += (hedef - st->okluzyon_simdi)
					* g_tga_occ_glide.load(std::memory_order_relaxed);
				if (!steam && std::fabs(hedef - st->okluzyon_simdi) <= 0.01f * hedef) st->okluzyon_kayan = false;
			}
			if (st->okluzyon_acik) {
				const float q = g_tga_occ_q.load(std::memory_order_relaxed);
				const tga_biquad eski = st->okluzyon;
				st->okluzyon.kur(st->okluzyon_simdi, q, (float)g_tga_rate);
				st->okluzyon_r.kur(st->okluzyon_simdi, q, (float)g_tga_rate);
				if (st->okluzyon_kayan && !yeni) {
					/* Both filters share their coefficients, so L's old ones are R's. */
					st->okluzyon.isle_kayarak(zl, length, eski);
					st->okluzyon_r.isle_kayarak(zr, length, eski);
				} else {
					for (unsigned int i = 0; i < length; i++) {
						zl[i] = st->okluzyon.isle(zl[i]);
						zr[i] = st->okluzyon_r.isle(zr[i]);
					}
				}
			} else {
				st->okluzyon_kayan = false;
			}
		}
	}
	st->steam_son = steam;

	const float karisim = tga_blend_for(sx, sy, sz,
		st->space ? st->space->pan_step.load(std::memory_order_relaxed) : 1.0f);
	const float kuru = 1.0f - karisim;

	if (!(g_tga_hrtf_acik.load(std::memory_order_relaxed)
		&& (!st->space || st->space->hrtf.load(std::memory_order_relaxed)))) {
		/* FLAT PATH, built to behave the way the binaural path measured: the
		averaged channels panned by the mono flat path's cosine law at full
		blend, crossfaded to the original stereo toward the listener. A pan law
		has no delay, so a plain crossfade is phase-safe here. At full blend
		this is exactly the mono flat path fed (L+R)/2 - the old output for any
		stereo file. The dry side carries the flat path's own centre gain,
		cos(pi/4) * TGA_DUZ_KAZANC, so an L=R file holds the old level at every
		distance instead of jumping 1.1 dB at the listener. */
		float yan = dx;
		if (yan < -1.0f) yan = -1.0f;
		if (yan > 1.0f) yan = 1.0f;
		const float aci = (yan + 1.0f) * 0.78539816339744831f;
		const float islak = 0.5f * karisim * TGA_DUZ_KAZANC;
		const float gl = cosf(aci) * islak, gr = sinf(aci) * islak;
		const float d = kuru * 0.70710678118654752f * TGA_DUZ_KAZANC;
		for (unsigned int i = 0; i < length; i++) {
			const float m = zl[i] + zr[i];
			outbuffer[i * 2 + 0] = m * gl + zl[i] * d;
			outbuffer[i * 2 + 1] = m * gr + zr[i] * d;
		}
		return HS_OK;
	}

	/* BINAURAL PATH: the 2-channel buffer straight in, same direction and
	same spatialBlend as the mono chain. The near field needs nothing of our
	own: blend 0 is Steam Audio's own stereo pass-through, and its blend moves
	the HRIR delay continuously (measured on the mono chain: 128, 149 and 172
	samples of lag at distance 0, 1.5 and 3), so there is no dry/wet comb. */
	IPLBinauralEffectParams bp{};
	bp.direction = IPLVector3{ dx, dy, dz };
	bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
	bp.spatialBlend = karisim;
	bp.hrtf = g_tga_hrtf.load(std::memory_order_relaxed);
	iplBinauralEffectApply(st->binaural, &bp, &st->direct_out, &st->stereo_out);

	for (unsigned int i = 0; i < length; i++) {
		outbuffer[i * 2 + 0] = st->stereo_out.data[0][i];
		outbuffer[i * 2 + 1] = st->stereo_out.data[1][i];
	}
	return HS_OK;
}

static HS_RESULT tga_dsp_mono_isle(tga_dsp_state* st, const float* inbuffer,
	float* outbuffer, unsigned int length, int inchannels);

/* Ear gains and the presence shelf after the mono/stereo chain,
 * one place for both. Direction is the same unit vector the
 * chains hand Steam Audio (pan included); dx is sin(azimuth) for
 * a unit vector in listener space. Unpositioned sounds are
 * untouched, sample for sample.
 *
 * ILD, HF-WEIGHTED (2026-12-21): the reinforcement used to be a
 * flat broadband ear gain, but a real head shadow is a treble
 * effect - lows wrap around the head. Two thirds of the boost
 * stays broadband and the rest moves into the 3.5 kHz shelf, one
 * third of the boost up on the near ear and down on the far ear,
 * so at the default 6 dB the side image keeps 4 dB of broadband
 * ILD and gains 8 dB of treble ILD (was 6 everywhere): lateral
 * cues get sharper where the ear localises them and the low end
 * stops leaning. Front, back and centre are unchanged by this
 * half; the profile presence trim rides the same shelf. */
static void tga_ild_apply(tga_dsp_state* st, float* outbuffer,
	unsigned int length) {
	if (!st || !st->space) return;
	if (!st->space->positioned.load(std::memory_order_relaxed))
		return;
	const float boost = g_tga_ild_boost_db.load(
		std::memory_order_relaxed);
	const float presence = g_tga_hrtf_presence_db.load(
		std::memory_order_relaxed);
	const float makeup_db = g_tga_hrtf_presence_makeup_db.load(
		std::memory_order_relaxed);
	const float sx = st->space->x.load(std::memory_order_relaxed);
	const float sy = st->space->y.load(std::memory_order_relaxed);
	const float sz = st->space->z.load(std::memory_order_relaxed);
	float dx = 0.0f, dy = 0.0f, dz = -1.0f;
	tga_relative_direction(sx, sy, sz, dx, dy, dz);
	tga_pan_rotate(st->space->pan.load(std::memory_order_relaxed),
		dx, dy, dz);
	const float blend = tga_blend_for(sx, sy, sz,
		st->space->pan_step.load(std::memory_order_relaxed));
	/* Broadband half: two thirds of the boost, as before split
	 * half up / half down between the ears. */
	const float half_db = boost * (1.0f / 3.0f) * dx * blend;
	const float target_r = powf(10.0f, half_db / 20.0f);
	const float target_l = powf(10.0f, -half_db / 20.0f);
	/* Shelf targets: profile presence plus the HF third of the
	 * ILD, near ear up, far ear down, all scaled by the blend so
	 * a dry near sound is not shelved. */
	const float shelf_ild = boost * (1.0f / 3.0f) * dx;
	const float want_l = (presence - shelf_ild) * blend;
	const float want_r = (presence + shelf_ild) * blend;
	const float want_makeup = powf(10.0f,
		makeup_db * blend / 20.0f);
	/* Glide the shelf gains per block (a profile swap or a source
	 * crossing the centreline moves them smoothly; DF-I state
	 * survives coefficient changes) and rebuild coefficients only
	 * when they really moved. */
	st->pres_db_l += (want_l - st->pres_db_l) * 0.25f;
	st->pres_db_r += (want_r - st->pres_db_r) * 0.25f;
	if (fabsf(want_l - st->pres_db_l) < 0.02f) st->pres_db_l = want_l;
	if (fabsf(want_r - st->pres_db_r) < 0.02f) st->pres_db_r = want_r;
	const bool shelf_on = fabsf(st->pres_db_l) > 0.01f
		|| fabsf(st->pres_db_r) > 0.01f;
	if (shelf_on) {
		const float sr = (float)tga_phonon_sample_rate();
		if (!st->pres_acik) {
			/* Seed from the signal, never zeroed: the shelf
			 * has unity DC gain, so a constant history is
			 * its steady state and the first sample does
			 * not step. */
			if (length > 0) {
				st->pres_l.tohumla(outbuffer[0]);
				st->pres_r.tohumla(outbuffer[1]);
			}
			st->pres_acik = true;
		}
		st->pres_l.kur_ust_raf(st->pres_db_l, 3500.0f, 0.7071f, sr);
		st->pres_r.kur_ust_raf(st->pres_db_r, 3500.0f, 0.7071f, sr);
	} else {
		st->pres_acik = false;
	}
	/* ~5 ms smoothing at 48 kHz, per sample: a source crossing
	 * the centreline glides, never steps. */
	const float coef = 0.004f;
	for (unsigned int i = 0; i < length; i++) {
		st->ild_gl += (target_l - st->ild_gl) * coef;
		st->ild_gr += (target_r - st->ild_gr) * coef;
		st->pres_makeup += (want_makeup - st->pres_makeup) * coef;
		float l = outbuffer[i * 2 + 0] * st->ild_gl;
		float r = outbuffer[i * 2 + 1] * st->ild_gr;
		if (shelf_on) {
			l = st->pres_l.isle(l);
			r = st->pres_r.isle(r);
		}
		outbuffer[i * 2 + 0] = l * st->pres_makeup;
		outbuffer[i * 2 + 1] = r * st->pres_makeup;
	}
}

static HS_RESULT HS_CALL tga_dsp_read_cb(HS_DSP_STATE* dsp_state,
	float* inbuffer, float* outbuffer, unsigned int length,
	int inchannels, int* outchannels) {

	g_tga_read_calls.fetch_add(1, std::memory_order_relaxed);
	g_tga_read_frames.fetch_add(length, std::memory_order_relaxed);
	tga_dsp_state* st = nullptr;
	HS_DSP_GETUSERDATA(dsp_state, (void**)&st);

	const int outch = (outchannels && *outchannels > 0) ? *outchannels : 0;
	/* mono_in.data is checked as well: iplAudioBufferAllocate can fail and its
	return was ignored, which left a null dereference on the MIXER thread
	under memory pressure - the one unguarded path in this callback. */
	if (length > g_tga_en_uzun_blok.load(std::memory_order_relaxed)) {
		g_tga_en_uzun_blok.store(length, std::memory_order_relaxed);
	}
	if (length < g_tga_en_kisa_blok.load(std::memory_order_relaxed)) {
		g_tga_en_kisa_blok.store(length, std::memory_order_relaxed);
	}
	/* A block shorter than the engine's own block size is a split block. The
	two most recent are kept because the pair is what the arithmetic predicts
	(480 then 32), and a single value would not show the pairing. */
	if (g_tga_block > 0 && (int)length != g_tga_block) {
		g_tga_kismi_sayi.fetch_add(1, std::memory_order_relaxed);
		g_tga_kismi_onceki.store(g_tga_kismi_son.load(std::memory_order_relaxed),
			std::memory_order_relaxed);
		g_tga_kismi_son.store(length, std::memory_order_relaxed);
	}
	if (st) g_tga_son_kare.store(st->frame, std::memory_order_relaxed);
	if (!st || !st->binaural || !g_tga_hrtf.load(std::memory_order_relaxed) || !st->mono_in.data || !st->stereo_out.data
		|| outch != 2 || (int)length > st->frame) {
		if (!st) g_tga_pt_durum.fetch_add(1, std::memory_order_relaxed);
		else if (!st->binaural) g_tga_pt_binaural.fetch_add(1, std::memory_order_relaxed);
		else if (!g_tga_hrtf.load(std::memory_order_relaxed)) g_tga_pt_hrtf.fetch_add(1, std::memory_order_relaxed);
		else if (!st->mono_in.data || !st->stereo_out.data) g_tga_pt_tampon.fetch_add(1, std::memory_order_relaxed);
		else if (outch != 2) g_tga_pt_kanal.fetch_add(1, std::memory_order_relaxed);
		else g_tga_pt_uzunluk.fetch_add(1, std::memory_order_relaxed);
		/* PASS THROUGH, never silence. If an assumption here is wrong the
		result should be an unspatialised sound - audible as "no direction" -
		rather than a dropout. A dropout in a game played by ear reads as the
		source vanishing, which is worse than it being in the wrong place, and
		it is also far harder to diagnose. */
		g_tga_passthrough.fetch_add(1, std::memory_order_relaxed);
		if (outch > 0) {
			const int n = (inchannels < outch) ? inchannels : outch;
			for (unsigned int i = 0; i < length; i++) {
				for (int c = 0; c < outch; c++) {
					outbuffer[i * outch + c] =
						(c < n) ? inbuffer[i * inchannels + c] : 0.0f;
				}
			}
		}
		return HS_OK;
	}

	/* SILENT SHORT CIRCUIT.
	
	Beyond the maximum distance the attenuation is exactly 0, so the output is
	digital silence however much work goes into producing it. Running the
	downmix, the direct effect and the binaural convolution to arrive at zero
	is pure waste - and in this game most sources are far away most of the
	time.
	
	MEASURED, and this is why it matters: the read callback runs for channels
	FMOD has virtualised too. With 64 real channels, going from 100 to 800
	sources held real channels at 64 while callbacks went 11340 -> 80898 and
	DSP load 26% -> 107%. Above 100% the mixer misses its deadline and the
	output gets gaps, which the user heard as a rattle in the middle of a
	steady tone. The convolution was being computed for sounds nobody could
	hear.
	
	The effects are reset on the way OUT, not on the way back in: a binaural
	effect holds the tail of whatever it last processed, and a skipped stretch
	would otherwise emit that stale tail the moment the source became audible
	again. 08b_out_of_range pins exactly that transition.

	REFLECTIONS still get the block (tga_refl_besle, marked out of range): the
	world DSP needs a continuous input to ramp out of and ring out from. */
	bool sessiz = false;
	if (st->space && st->space->positioned.load(std::memory_order_relaxed)) {
		const float att = tga_attenuation_for(
			st->space->x.load(std::memory_order_relaxed),
			st->space->y.load(std::memory_order_relaxed),
			st->space->z.load(std::memory_order_relaxed),
			st->space->volume_step.load(std::memory_order_relaxed));
		if (att <= 0.0f) {
			/* A GRACE PERIOD BEFORE SKIPPING, and the reason is measured.
			
			Skipping the moment the gain reaches zero left a step of 0.0653
			where the signal's own maximum was 0.0144, right at the instant
			the source came back into range: the effect's internal gain had
			not converged to zero yet, so hard zeros were written over a
			signal that was still decaying, and on resume the effect carried
			on from that frozen value. Two attempts at fixing it by resetting
			the effects did not help - the discontinuity is the boundary
			itself, not the state.
			
			So the chain keeps running until its own output has genuinely
			reached zero, and tga_lutuf_blok() says how long that is for the
			gain mode in use - because the answer differs by a factor of
			twenty. Steam Audio's interpolation glides for 355 of a 363 ms
			tail; our own one-block ramp leaves 18.2 ms, which is the ramp plus
			the HRTF's 8 ms filter tail. A single constant meant every mode
			waited out the slowest one.

			After the wait the convolution is skipped and the output is the
			same digital silence the chain was producing anyway - at a ninth of
			the cost, measured. */
			sessiz = true;
			if (st->sessiz_blok < tga_lutuf_blok()) {
				st->sessiz_blok++;
			} else {
				for (unsigned int i = 0; i < length; i++) {
					outbuffer[i * 2 + 0] = 0.0f;
					outbuffer[i * 2 + 1] = 0.0f;
				}
				g_tga_skipped.fetch_add(1, std::memory_order_relaxed);
				tga_refl_besle(st, inbuffer, inchannels, length, true);
				return HS_OK;
			}
		} else {
			st->sessiz_blok = 0;
		}
	}
	tga_refl_besle(st, inbuffer, inchannels, length, sessiz);

	/* Stereo source files take their own chain, mono files the mono chain.
	The flag comes from the file, not from inchannels - that is 2 for mono
	files too (see tga_dsp_init_desc) - and a stereo state must never reach the
	mono chain, whose buffers it built with two channels. */
	HS_RESULT ild_result = st->stereo
		? tga_dsp_stereo_isle(st, inbuffer, outbuffer, length, inchannels)
		: tga_dsp_mono_isle(st, inbuffer, outbuffer, length, inchannels);
	tga_ild_apply(st, outbuffer, length);
	return ild_result;
}

/* The mono chain, moved out of tga_dsp_read_cb unchanged. Same guarantees as
tga_dsp_stereo_isle. */
static HS_RESULT tga_dsp_mono_isle(tga_dsp_state* st, const float* inbuffer,
	float* outbuffer, unsigned int length, int inchannels) {
	/* Downmix to mono. */
	const float inv = (inchannels > 0) ? (1.0f / (float)inchannels) : 1.0f;
	for (unsigned int i = 0; i < length; i++) {
		float acc = 0.0f;
		for (int c = 0; c < inchannels; c++) acc += inbuffer[i * inchannels + c];
		st->mono_in.data[0][i] = acc * inv;
	}
	st->mono_in.numSamples = (int)length;
	st->stereo_out.numSamples = (int)length;

	float dx = 0.0f, dy = 0.0f, dz = -1.0f;
	if (st->space) {
		tga_relative_direction(
			st->space->x.load(std::memory_order_relaxed),
			st->space->y.load(std::memory_order_relaxed),
			st->space->z.load(std::memory_order_relaxed),
			dx, dy, dz);
		/* Pan is applied HERE, to the direction, and nowhere else. FMOD's
		channel panner is never touched, so a pan can never stack on top of a
		finished binaural image. */
		tga_pan_rotate(st->space->pan.load(std::memory_order_relaxed), dx, dy, dz);
	}

	/* DISTANCE, through iplDirectEffect.
	
	The gain is computed here and HANDED TO STEAM AUDIO rather than multiplied
	in ourselves. That is the whole point: the previous engine wrote the
	distance gain to the channel at game-frame rate and the mixer ramped it
	across one block, so the loudest gain in the chain broke at block
	resolution - a staircase in the roughness band. An effect that owns the
	gain can interpolate it across the frame. 08_distance measures that
	rather than trusting it. */
	IPLAudioBuffer* zincir = &st->mono_in;
	/* STEAM (tga_steam_adim): the script's occlusion is ignored, Steam
	Audio's 3-band gain applies after the distance. */
	const bool steam = tga_steam_bu_ses(st);
	if (st->direct && st->space && st->direct_out.data) {
		float sg[3];
		bool syeni = false;
		const bool sa = tga_steam_adim(st, steam, sg, syeni);
		const float att = tga_attenuation_for(
			st->space->x.load(std::memory_order_relaxed),
			st->space->y.load(std::memory_order_relaxed),
			st->space->z.load(std::memory_order_relaxed),
			st->space->volume_step.load(std::memory_order_relaxed))
			* tga_el_okluzyon(st, steam);
		IPLDirectEffectParams dp{};
		/* Distance always; in steam mode the 3-band gain rides along. */
		dp.flags = IPL_DIRECTEFFECTFLAGS_APPLYDISTANCEATTENUATION;
		dp.distanceAttenuation = att;
		st->direct_out.numSamples = (int)length;
		const int kmod = g_tga_gain_mode.load(std::memory_order_relaxed);
		if (kmod == TGA_KAZANC_EFEKT) {
			if (sa) {
				dp.flags = IPLDirectEffectFlags(dp.flags | IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION);
				for (int b = 0; b < 3; b++) dp.airAbsorption[b] = sg[b];
			}
			iplDirectEffectApply(st->direct, &dp, &st->mono_in, &st->direct_out);
		} else if (kmod == TGA_KAZANC_DUZ) {
			/* Flat, no interpolation: legacy's method, and the one that
			measured 5.06 with a floored distance. Kept for the A/B. */
			for (unsigned int i = 0; i < length; i++) {
				st->direct_out.data[0][i] = st->mono_in.data[0][i] * att;
			}
			st->son_att = att;
		} else {
			/* RAMPA: legacy's gain, interpolated across this block.

			son_att starts negative so the first block of a sound applies its
			gain flat rather than ramping up from zero - a ramp from nothing
			would be an envelope the sound does not have, and it would land on
			every onset. */
			float basla = (st->son_att < 0.0f) ? att : st->son_att;
			if (length > 0) {
				const float adim = (att - basla) / (float)length;
				float g = basla;
				for (unsigned int i = 0; i < length; i++) {
					st->direct_out.data[0][i] = st->mono_in.data[0][i] * g;
					g += adim;
				}
			}
			st->son_att = att;
		}
		if (sa && kmod != TGA_KAZANC_EFEKT) tga_steam_uygula(st, &st->direct_out, sg, syeni);
		zincir = &st->direct_out;
	}

	/* OCCLUSION, on the mono chain: a property of the path to the source, so it
	belongs to the source signal rather than to the finished stereo image - and
	one mono filter costs half of two.

	The cutoff is computed ONCE HERE and held for the whole block, which is what
	makes a coefficient change safe: it can never land mid-buffer. The glide is
	per block for the same reason the gain ramp is - the old engine advanced its
	cutoff one step per set_position, and sound_pool skips that call when
	nothing moves, so the sweep froze and then crept on with every step the
	player took. */
	if (st->space && zincir->data && zincir->data[0]) {
		/* Steam mode: no script cutoff; an open filter glides out. */
		const float hedef = steam ? 0.0f : st->space->occ_cutoff.load(std::memory_order_relaxed);
		if (hedef <= 0.0f && !st->okluzyon_acik) {
			/* Nothing to do and nothing to carry: the common case, and it costs
			one comparison. */
		} else {
			/* A move caused by the direct mode interpolates its coefficients
			per sample (okluzyon_kayan); the hand chain's own never does. */
			if (steam || st->steam_son) st->okluzyon_kayan = true;
			bool yeni = false;
			if (!st->okluzyon_acik) {
				/* First block of occlusion: start AT the target rather than
				gliding down from silence-wide, which would be an envelope the
				sound does not have - unless the previous block was steam: then
				the sound was audibly unfiltered, and the switch back to the
				script's occlusion glides in from wide open like any change. */
				st->okluzyon_simdi = st->steam_son ? (float)g_tga_rate * 0.45f : hedef;
				/* Seeded from the first sample of this block so the filter
				starts continuous with the waveform; zeroing it here measured
				5.21 against the signal's own slope. */
				st->okluzyon.tohumla(zincir->data[0][0]);
				st->okluzyon_acik = true;
				yeni = true;
			} else if (hedef <= 0.0f) {
				/* Leaving occlusion: glide back up and only then let go, so the
				release is as smooth as the onset. In steam mode with a script
				cutoff still set the filter is NOT let go: it waits wide open,
				so a switch back to hand glides down from where it is rather
				than restarting a filter mid-waveform (a seeded restart
				measured as a kink in 40b's toggle with script occlusion). */
				const float serbest = (float)g_tga_rate * 0.45f;
				st->okluzyon_simdi += (serbest - st->okluzyon_simdi)
					* g_tga_occ_glide.load(std::memory_order_relaxed);
				if (st->okluzyon_simdi >= serbest * 0.98f
					&& !(steam && st->space->occ_cutoff.load(std::memory_order_relaxed) > 0.0f))
					st->okluzyon_acik = false;
			} else {
				st->okluzyon_simdi += (hedef - st->okluzyon_simdi)
					* g_tga_occ_glide.load(std::memory_order_relaxed);
				if (!steam && std::fabs(hedef - st->okluzyon_simdi) <= 0.01f * hedef) st->okluzyon_kayan = false;
			}
			if (st->okluzyon_acik) {
				const tga_biquad eski = st->okluzyon;
				st->okluzyon.kur(st->okluzyon_simdi,
					g_tga_occ_q.load(std::memory_order_relaxed), (float)g_tga_rate);
				float* kanal = zincir->data[0];
				if (st->okluzyon_kayan && !yeni) {
					st->okluzyon.isle_kayarak(kanal, length, eski);
				} else {
					for (unsigned int i = 0; i < length; i++) {
						kanal[i] = st->okluzyon.isle(kanal[i]);
					}
				}
			} else {
				st->okluzyon_kayan = false;
			}
		}
	}
	st->steam_son = steam;

	/* The near-field blend is needed by BOTH paths, so it is computed once
	here rather than inside the binaural parameters. */
	const float karisim = tga_blend_for(
		st->space ? st->space->x.load(std::memory_order_relaxed) : 0.0f,
		st->space ? st->space->y.load(std::memory_order_relaxed) : 0.0f,
		st->space ? st->space->z.load(std::memory_order_relaxed) : 0.0f,
		st->space ? st->space->pan_step.load(std::memory_order_relaxed) : 1.0f);

	/* ---- FLAT STEREO: the HRTF-off path ----
	 *
	 * Everything upstream is shared with the binaural path - the distance
	 * gain through iplDirectEffect and the occlusion lowpass both ran on the
	 * mono chain above - so turning HRTF off changes the IMAGE and nothing
	 * else. That is not a hope: t_duz_stereo measures the two paths against
	 * each other and requires the same distance curve (+/-1 dB) and the same
	 * centre level (+/-0.5 dB).
	 *
	 * CONSTANT POWER, and the law is a cosine pair rather than a linear
	 * fade: linear panning dips 3 dB in the middle, and a dip that appears
	 * only when the player turns a setting on is exactly the kind of thing
	 * that gets reported as "HRTF off is quieter". cos/sin keeps
	 * gl^2 + gr^2 = 1 at every position, so the sweep has no step in it -
	 * the kinked balance law in the engine this replaced produced a 10 dB
	 * swing (king_hrtf.h:270), and the sweep is measured here too.
	 *
	 * The pan parameter needs no special case: it was already folded into
	 * the DIRECTION by tga_pan_rotate, so dx carries it.
	 *
	 * The near-field blend applies here as well, through dx: a source on
	 * top of the listener centres instead of flicking between the speakers,
	 * the same protection the binaural path gets. */
	if (!(g_tga_hrtf_acik.load(std::memory_order_relaxed)
		&& (!st->space || st->space->hrtf.load(std::memory_order_relaxed)))) {
		float yan = dx * karisim;
		if (yan < -1.0f) yan = -1.0f;
		if (yan > 1.0f) yan = 1.0f;
		/* -1 -> 0, 0 -> pi/4, +1 -> pi/2 */
		const float aci = (yan + 1.0f) * 0.78539816339744831f;
		const float gl = cosf(aci) * TGA_DUZ_KAZANC;
		const float gr = sinf(aci) * TGA_DUZ_KAZANC;
		const float* m = (zincir && zincir->data) ? zincir->data[0] : nullptr;
		if (!m) return HS_OK;
		for (unsigned int i = 0; i < length; i++) {
			outbuffer[i * 2 + 0] = m[i] * gl;
			outbuffer[i * 2 + 1] = m[i] * gr;
		}
		return HS_OK;
	}

	IPLBinauralEffectParams bp{};
	bp.direction = IPLVector3{ dx, dy, dz };
	bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
	/* NEAR-FIELD BLEND, an instant function of position.

	The comment that stood here claimed the previous engine's distance-driven
	blend was "the first confirmed cause of the crackle". That was wrong and
	worth correcting rather than deleting: the fix to it measured an
	improvement but the artefact SURVIVED it, which is why the engine was
	rewritten at all. What actually made king's version dangerous was that the
	value was SMOOTHED and then THRESHOLDED - a lagging number sitting on an
	edge oscillates across it. legacy drives the same parameter straight from
	the position, with no smoothing and no threshold, and legacy is clean.

	Without any blend this engine left the near field unprotected: measured, a
	source 0.01 units from the listener can point anywhere on the sphere, and a
	hundredth of a unit of movement swings the image 180 degrees. The game
	reaches that state - the src box clips the source onto the listener. */
	bp.spatialBlend = karisim;
	bp.hrtf = g_tga_hrtf.load(std::memory_order_relaxed);
	iplBinauralEffectApply(st->binaural, &bp, zincir, &st->stereo_out);

	for (unsigned int i = 0; i < length; i++) {
		outbuffer[i * 2 + 0] = st->stereo_out.data[0][i];
		outbuffer[i * 2 + 1] = st->stereo_out.data[1][i];
	}
	return HS_OK;
}

/* FMOD 2.04 entry point for the spatialiser. Body above kept verbatim -- it is
the measured HRTF/occlusion path and the DF-I filter that closed the crackle,
so the migration deliberately changes nothing inside it. The `outch` the old
signature received as an out-parameter is now an input only: under 2.04 the
count comes from the descriptor (inchannels 2, outchannels 0), which is where
HS_DSP_SetChannelFormat's job moved. */
static HS_RESULT HS_CALL tga_dsp_process_cb(HS_DSP_STATE* dsp_state,
	unsigned int length, const HS_DSP_BUFFER* inbuffer,
	const HS_DSP_BUFFER* outbuffer) {
	int outch = outbuffer ? outbuffer->numchannels : 0;
	return tga_dsp_read_cb(dsp_state,
		inbuffer ? inbuffer->buffer : nullptr,
		outbuffer ? outbuffer->buffer : nullptr,
		length,
		inbuffer ? inbuffer->numchannels : 0,
		&outch);
}

static unsigned int tga_passthrough_count() {
	return g_tga_passthrough.load(std::memory_order_relaxed);
}
static void tga_passthrough_reset() {
	g_tga_passthrough.store(0, std::memory_order_relaxed);
	g_tga_pt_durum.store(0, std::memory_order_relaxed);
	g_tga_pt_binaural.store(0, std::memory_order_relaxed);
	g_tga_pt_hrtf.store(0, std::memory_order_relaxed);
	g_tga_pt_tampon.store(0, std::memory_order_relaxed);
	g_tga_pt_kanal.store(0, std::memory_order_relaxed);
	g_tga_pt_uzunluk.store(0, std::memory_order_relaxed);
	g_tga_en_uzun_blok.store(0, std::memory_order_relaxed);
	g_tga_en_kisa_blok.store(0xFFFFFFFFu, std::memory_order_relaxed);
	g_tga_kismi_sayi.store(0, std::memory_order_relaxed);
	g_tga_kismi_son.store(0, std::memory_order_relaxed);
	g_tga_kismi_onceki.store(0, std::memory_order_relaxed);
}
static unsigned int tga_pt_durum() { return g_tga_pt_durum.load(std::memory_order_relaxed); }
static unsigned int tga_pt_binaural() { return g_tga_pt_binaural.load(std::memory_order_relaxed); }
static unsigned int tga_pt_hrtf() { return g_tga_pt_hrtf.load(std::memory_order_relaxed); }
static unsigned int tga_pt_tampon() { return g_tga_pt_tampon.load(std::memory_order_relaxed); }
static unsigned int tga_pt_kanal() { return g_tga_pt_kanal.load(std::memory_order_relaxed); }
static unsigned int tga_pt_uzunluk() { return g_tga_pt_uzunluk.load(std::memory_order_relaxed); }
static unsigned int tga_en_uzun_blok() { return g_tga_en_uzun_blok.load(std::memory_order_relaxed); }
static unsigned int tga_en_kisa_blok() {
	const unsigned int v = g_tga_en_kisa_blok.load(std::memory_order_relaxed);
	return (v == 0xFFFFFFFFu) ? 0u : v;
}
static unsigned int tga_kismi_sayi() { return g_tga_kismi_sayi.load(std::memory_order_relaxed); }
static unsigned int tga_kismi_son() { return g_tga_kismi_son.load(std::memory_order_relaxed); }
static unsigned int tga_kismi_onceki() { return g_tga_kismi_onceki.load(std::memory_order_relaxed); }
static int tga_son_kare() { return g_tga_son_kare.load(std::memory_order_relaxed); }

/* ---- REFLECTIONS, the world's half: every entry, one decode ----
 *
 * Runs inside the medium DSP on the diegetic bus, so after every sound's DSP
 * has pushed its block (FMOD pulls the children first) and before the
 * medium filter - water muffles the reflections too.
 *
 * ONE DECODE FOR EVERYTHING. Each active pool entry's effect turns its input
 * into an order-2 field in world coordinates; the fields are summed (directly,
 * or by Steam Audio's reflection mixer for convolution) and decoded ONCE with
 * the listener's frame - binaural, or panning on the HRTF-off path. Decoding
 * is linear, so this equals a decode per sound at 1/N the cost.
 *
 * A FRAME FIFO, ONE FRAME OF LATENCY. Steam Audio works in whole frames and
 * FMOD splits blocks (480 + 32 measured), so the output is read from the
 * previous frame's result at the same position: every block length works,
 * and the reflected path is one frame (~10.7 ms) late - inaudible against
 * reflections that are themselves delayed by their path.
 *
 * RAMPS. An entry's input ramps over 25 ms whenever it starts or stops being
 * fed (switched on or off, slot gained or lost, out of range, sound ended).
 * The script gain ramps across each frame, and a teardown asks for a 25 ms
 * fade of the whole output first (tga_sim_teardown).
 *
 * NO FRESH SIMULATION. An entry whose sound has let go, or whose slot's
 * outputs belong to an earlier assignment, rings out with the LAST parameters
 * it had. Not iplReflectionEffectGetTail: MEASURED in the first version, mixed
 * with Apply it left a step at every frame boundary of the ring-out. For
 * convolution and hybrid the parameters point at the slot source's IR, which
 * stays put while the slot is free (an unowned source is not simulated) and
 * is kept alive TGA_SIM_BOS_SURE after; when ANOTHER sound takes the slot its
 * runs rewrite that IR, so such an entry fades out over 25 ms instead.
 * Parametric parameters are plain numbers and ring out regardless.
 *
 * IDLE. With no active entry and every tail done, this returns false without
 * touching the output - which is what keeps the output with reflections off
 * bit-identical to the build before them. With no simulator that costs a
 * counted enter (two seq_cst read-modify-writes and a load); with one, the
 * epoch and pool-count loads on top. Nothing per sound. */
static std::atomic<unsigned long long> g_tga_refl_blok{0};
static double tga_reflection_blocks() { return (double)g_tga_refl_blok.load(std::memory_order_relaxed); }
/* What the reflection frames cost on the mixer thread, measured where they
run: total nanoseconds and frames since the last reset. */
static std::atomic<unsigned long long> g_tga_refl_ns{0};
static std::atomic<unsigned long long> g_tga_refl_kareler{0};
static double tga_reflection_frame_us() {
	const unsigned long long n = g_tga_refl_kareler.load(std::memory_order_relaxed);
	return n ? (double)g_tga_refl_ns.load(std::memory_order_relaxed) / 1000.0 / (double)n : 0.0;
}
/* The most expensive single frame since the last reset, ns: a frame over the
block's real-time length is an output underrun however low the average. */
static std::atomic<unsigned long long> g_tga_refl_ns_max{0};
static double tga_reflection_frame_us_max() {
	return (double)g_tga_refl_ns_max.load(std::memory_order_relaxed) / 1000.0;
}
static double tga_reflection_frames() { return (double)g_tga_refl_kareler.load(std::memory_order_relaxed); }
static void tga_reflection_cost_reset() {
	g_tga_refl_ns.store(0, std::memory_order_relaxed);
	g_tga_refl_kareler.store(0, std::memory_order_relaxed);
	g_tga_refl_ns_max.store(0, std::memory_order_relaxed);
}

static const unsigned int TGA_REFL_BLOK_MAX = 8192;
struct tga_refl_dunya_durum {
	unsigned int devir = ~0u;
	int pos = 0;
	bool aktif = false;
	int bitis = 0;
	float cikis = 0.0f;
	float sondur = 1.0f;
	bool mixer_kuyruk = false;
	int mixer_bos = 0;
	/* Effects run in the last frame, and the cost per effect of this epoch's
	last 32 frames (the budget's measurement, tga_sim.h REAL TIME). */
	int uygulanan = 0;
	float olcum[32];
	float siralama[32];
	unsigned int ema_n = 0;
	float wl[TGA_REFL_BLOK_MAX];
	float wr[TGA_REFL_BLOK_MAX];
};
static tga_refl_dunya_durum g_tga_refl_dunya;

/* One frame: every active entry, the mixer, the decode, the gains. */
static void tga_refl_dunya_kare(tga_refl_dunya_durum& d) {
	const int frame = tga_phonon_frame_size();
	const int rate = tga_phonon_sample_rate();
	const float rampa = 1.0f / (0.025f * (float)rate);
	const int tip = g_tga_sim_built_type.load(std::memory_order_relaxed);
	const bool ir_tipi = tip != IPL_REFLECTIONEFFECTTYPE_PARAMETRIC;
	const int ir_tam = (int)ceilf(g_tga_sim_built_duration.load(std::memory_order_relaxed) * (float)rate);
	for (int c = 0; c < 9; c++) {
		float* t = g_tga_refl_toplam.data[c];
		for (int k = 0; k < frame; k++) t[k] = 0.0f;
	}
	g_tga_refl_toplam.numSamples = frame;
	bool mixer_yazildi = false;
	int aktif = 0;
	d.uygulanan = 0;
	for (int gi = 0; gi < TGA_REFL_HAVUZ; gi++) {
		tga_refl_giris* e = g_tga_havuz[gi].load(std::memory_order_seq_cst);
		if (!e || e->durum.load(std::memory_order_acquire) != 1) continue;
		aktif++;
		/* The block the sound pushed. Short at the START: silence first, so
		the signal begins continuously. Short later (the sound ended or
		starved): the samples first and silence after - the other way round
		would shift what is left in time. Long (the world DSP missed frames):
		skip to the newest frame, so the latency stays bounded. */
		const unsigned int w = e->yaz.load(std::memory_order_acquire);
		unsigned int r = e->oku.load(std::memory_order_relaxed);
		unsigned int var = w - r;
		if (var > (unsigned int)frame * 2) { r = w - (unsigned int)frame; var = (unsigned int)frame; }
		const unsigned int n = var < (unsigned int)frame ? var : (unsigned int)frame;
		const unsigned int bos = (unsigned int)frame - n;
		float* in = e->in.data[0];
		const unsigned int bas = e->basladi ? 0u : bos;
		for (unsigned int k = 0; k < (unsigned int)frame; k++) in[k] = 0.0f;
		for (unsigned int k = 0; k < n; k++) in[bas + k] = e->halka[(r + k) & (TGA_REFL_HALKA - 1)];
		if (n > 0) e->basladi = true;
		e->oku.store(r + n, std::memory_order_release);
		e->in.numSamples = frame;
		e->amb.numSamples = frame;

		const bool sahipsiz = e->sahipsiz.load(std::memory_order_acquire);
		tga_space_snapshot* sp = e->sp.load(std::memory_order_relaxed);
		IPLReflectionEffectParams p{};
		bool taze = false;
		int slot = -1;
		if (!sahipsiz && sp) {
			slot = sp->refl_slot.load(std::memory_order_relaxed);
			taze = tga_sim_slot_params(slot, p);
		}
		float solma_hedef = 1.0f;
		if (taze) {
			e->son = p;
			e->son_var = true;
			e->son_slot = slot;
			e->son_nesil = g_tga_src_nesil[slot].load(std::memory_order_seq_cst);
		} else {
			if (!e->son_var) {
				/* Never simulated: nothing to render, and nothing to ring out -
				the effect never ran, so it is still clean. */
				if (sahipsiz) {
					e->temiz.store(true, std::memory_order_relaxed);
					e->durum.store(2, std::memory_order_release);
				}
				continue;
			}
			if (ir_tipi) {
				if (g_tga_src_nesil[e->son_slot].load(std::memory_order_seq_cst) != e->son_nesil) {
					e->durum.store(2, std::memory_order_release);
					continue;
				}
				if (g_tga_slot_on[e->son_slot].load(std::memory_order_relaxed) && (sahipsiz || slot != e->son_slot))
					solma_hedef = 0.0f;
			}
			p = e->son;
		}
		/* Evicted to make room (tga_refl_havuz_tahliye): fade out and go. */
		if (e->atil.load(std::memory_order_acquire)) solma_hedef = 0.0f;
		const float hedef = (taze && !sahipsiz && !e->sessiz.load(std::memory_order_relaxed)) ? 1.0f : 0.0f;
		/* Out of range and rung out, but still the sound's: nothing to do
		until it comes back. */
		if (!sahipsiz && hedef <= 0.0f && e->kazanc <= 0.0f && e->bitis >= 2) continue;
		const bool mix = g_tga_refl_mixer && solma_hedef >= 1.0f && e->solma >= 1.0f;
		/* The sound's bus volume x duck, ramped across the frame from what the
		last frame used. Applied to the entry's output; through the mixer the
		output is not visible here, so there it scales the input instead (a
		change then reaches the tail only as new input arrives). */
		const float bus_hedef = tga_refl_bus_kazanci(sp ? sp->bus.load(std::memory_order_relaxed) : 1);
		const float bus_bas = (e->bus_g < 0.0f) ? bus_hedef : e->bus_g;
		const float bus_adim = (bus_hedef - bus_bas) / (float)frame;
		e->bus_g = bus_hedef;
		float g = e->kazanc;
		float bg = bus_bas;
		for (int k = 0; k < frame; k++) {
			if (g < hedef) { g += rampa; if (g > hedef) g = hedef; }
			else if (g > hedef) { g -= rampa; if (g < hedef) g = hedef; }
			bg += bus_adim;
			in[k] *= mix ? g * bg : g;
		}
		e->kazanc = g;
		/* Ramped out: the sound may stop feeding (the game thread unhooks it). */
		if (sahipsiz && g <= 0.0f) e->kesildi.store(true, std::memory_order_release);
		/* A parametric reverb carries no direction, so it runs as one channel
		(the omni W of the field) - measured about 10% cheaper on the mixer
		than nine channels of the same reverb. */
		const int kanal = (tip == IPL_REFLECTIONEFFECTTYPE_PARAMETRIC) ? 1 : 9;
		p.type = (IPLReflectionEffectType)tip;
		p.numChannels = kanal;
		if (tip == IPL_REFLECTIONEFFECTTYPE_CONVOLUTION) p.irSize = (ir_tam > 0 && ir_tam < e->ir_boy) ? ir_tam : e->ir_boy;
		else if (tip == IPL_REFLECTIONEFFECTTYPE_HYBRID) p.irSize = e->ir_boy;
		IPLAudioBuffer cikan = e->amb;
		cikan.numChannels = kanal;
		const IPLAudioEffectState s = iplReflectionEffectApply(e->fx, &p, &e->in, &cikan, mix ? g_tga_refl_mixer : nullptr);
		g_tga_refl_blok.fetch_add(1, std::memory_order_relaxed);
		d.uygulanan++;
		float tepe = 1.0f;
		if (mix) {
			mixer_yazildi = true;
		} else {
			float f0 = e->solma, f = f0;
			tepe = 0.0f;
			for (int c = 0; c < kanal; c++) {
				const float* a = e->amb.data[c];
				float* t = g_tga_refl_toplam.data[c];
				f = f0;
				float b = bus_bas;
				for (int k = 0; k < frame; k++) {
					if (f < solma_hedef) { f += rampa; if (f > solma_hedef) f = solma_hedef; }
					else if (f > solma_hedef) { f -= rampa; if (f < solma_hedef) f = solma_hedef; }
					b += bus_adim;
					t[k] += a[k] * f * b;
					const float m = a[k] < 0.0f ? -a[k] : a[k];
					if (m > tepe) tepe = m;
				}
			}
			e->solma = f;
		}
		/* RUNG OUT, with no input, when any of these says so for two frames:
		the effect reports TAILCOMPLETE; its output is below -100 dBFS (under
		the last bit of a 16-bit output) - the parametric and hybrid effects
		were MEASURED reporting a tail long after that; or, for convolution,
		the silence has lasted a whole IR plus a frame, after which a
		convolution has nothing left by definition - through the mixer the
		effect was MEASURED never reporting TAILCOMPLETE and its output is not
		visible here. */
		if (hedef <= 0.0f && e->kazanc <= 0.0f) e->sessiz_ornek += frame;
		else e->sessiz_ornek = 0;
		const bool ir_bitti = tip == IPL_REFLECTIONEFFECTTYPE_CONVOLUTION && e->sessiz_ornek >= e->ir_boy + frame;
		if (solma_hedef <= 0.0f && e->solma <= 0.0f) e->bitis = 2;
		else if (hedef <= 0.0f && e->kazanc <= 0.0f
			&& (s == IPL_AUDIOEFFECTSTATE_TAILCOMPLETE || tepe < 1e-5f || ir_bitti)) e->bitis++;
		else e->bitis = 0;
		if (sahipsiz && e->bitis >= 2) {
			iplReflectionEffectReset(e->fx);
			e->temiz.store(true, std::memory_order_relaxed);
			e->durum.store(2, std::memory_order_release);
		}
	}
	if (g_tga_refl_mixer && (mixer_yazildi || d.mixer_kuyruk)) {
		IPLReflectionEffectParams mp{};
		mp.type = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
		mp.numChannels = 9;
		mp.irSize = ir_tam;
		g_tga_refl_karisim.numSamples = frame;
		const IPLAudioEffectState s = iplReflectionMixerApply(g_tga_refl_mixer, &mp, &g_tga_refl_karisim);
		for (int c = 0; c < 9; c++) {
			const float* a = g_tga_refl_karisim.data[c];
			float* t = g_tga_refl_toplam.data[c];
			for (int k = 0; k < frame; k++) t[k] += a[k];
		}
		/* The mixer only holds what its effects wrote; once none has written
		for two frames it is empty, whatever it reports (it was MEASURED
		reporting a tail indefinitely, which kept the simulator alive). */
		if (mixer_yazildi) d.mixer_bos = 0;
		else d.mixer_bos++;
		d.mixer_kuyruk = (s == IPL_AUDIOEFFECTSTATE_TAILREMAINING) && d.mixer_bos < 2;
	}

	/* One decode with the listener's frame. The HRTF-off path pans and
	carries the flat path's make-up gain, keeping the dry/reflected balance.
	The per-sound HRTF flag cannot reach a shared field: the global one
	decides. */
	const bool duz = !g_tga_hrtf_acik.load(std::memory_order_relaxed);
	IPLAmbisonicsDecodeEffectParams dp{};
	dp.order = 2;
	dp.hrtf = g_tga_hrtf.load(std::memory_order_relaxed);
	float rx, ry, rz, ax, ay, az;
	tga_listener_frame(g_tga_lrot.load(std::memory_order_relaxed), rx, ry, rz, ax, ay, az);
	dp.orientation.right = IPLVector3{rx, ry, rz};
	dp.orientation.up = IPLVector3{0.0f, 0.0f, 1.0f};
	dp.orientation.ahead = IPLVector3{ax, ay, az};
	dp.orientation.origin = IPLVector3{0.0f, 0.0f, 0.0f};
	dp.binaural = duz ? IPL_FALSE : IPL_TRUE;
	g_tga_refl_cikis.numSamples = frame;
	const IPLAudioEffectState s2 = iplAmbisonicsDecodeEffectApply(g_tga_refl_dec, &dp, &g_tga_refl_toplam, &g_tga_refl_cikis);

	const float hedef_cikis = g_tga_reflection_gain.load(std::memory_order_relaxed) * (duz ? TGA_DUZ_KAZANC : 1.0f);
	const float adim = (hedef_cikis - d.cikis) / (float)frame;
	const float sondur_hedef = g_tga_refl_sondur.load(std::memory_order_acquire) ? 0.0f : 1.0f;
	float g = d.cikis, f = d.sondur;
	float* l = g_tga_refl_cikis.data[0];
	float* r = g_tga_refl_cikis.data[1];
	float tepe = 0.0f;
	for (int k = 0; k < frame; k++) {
		g += adim;
		if (f < sondur_hedef) { f += rampa; if (f > sondur_hedef) f = sondur_hedef; }
		else if (f > sondur_hedef) { f -= rampa; if (f < sondur_hedef) f = sondur_hedef; }
		l[k] *= g * f;
		r[k] *= g * f;
		const float m = (l[k] < 0.0f ? -l[k] : l[k]) + (r[k] < 0.0f ? -r[k] : r[k]);
		if (m > tepe) tepe = m;
	}
	d.cikis = hedef_cikis;
	d.sondur = f;
	if (sondur_hedef <= 0.0f && f <= 0.0f) g_tga_refl_sondu.store(true, std::memory_order_release);
	/* Idle once no entry is left and the decoded output is done: the decode
	effect's own tail report, or - as with the entries - output below
	-100 dBFS, since a binaural decode fed silence was MEASURED never
	reporting TAILCOMPLETE, which kept the simulator alive after reflections
	were switched off. */
	if (aktif == 0 && !d.mixer_kuyruk && (s2 == IPL_AUDIOEFFECTSTATE_TAILCOMPLETE || tepe < 1e-5f)) d.bitis++;
	else d.bitis = 0;
}

/* Mixer thread, from the medium DSP. Fills d.wl / d.wr with this block's
reflections and returns true, or returns false (nothing to add) without
touching anything. */
static bool tga_refl_dunya(unsigned int length) {
	tga_refl_dunya_durum& d = g_tga_refl_dunya;
	if (length == 0 || length > TGA_REFL_BLOK_MAX) return false;
	if (!tga_sim_enter()) { d.aktif = false; return false; }
	const unsigned int ep = g_tga_sim_epoch.load(std::memory_order_relaxed);
	if (d.devir != ep) { d.devir = ep; d.aktif = false; d.ema_n = 0; }
	const int frame = tga_phonon_frame_size();
	if (!d.aktif) {
		if (g_tga_havuz_aktif.load(std::memory_order_relaxed) == 0 || frame <= 0) {
			tga_sim_leave();
			return false;
		}
		for (int k = 0; k < frame; k++) {
			g_tga_refl_cikis.data[0][k] = 0.0f;
			g_tga_refl_cikis.data[1][k] = 0.0f;
		}
		iplAmbisonicsDecodeEffectReset(g_tga_refl_dec);
		if (g_tga_refl_mixer) iplReflectionMixerReset(g_tga_refl_mixer);
		d.pos = 0;
		d.bitis = 0;
		d.mixer_kuyruk = false;
		d.sondur = 1.0f;
		d.cikis = g_tga_reflection_gain.load(std::memory_order_relaxed)
			* (g_tga_hrtf_acik.load(std::memory_order_relaxed) ? 1.0f : TGA_DUZ_KAZANC);
		d.aktif = true;
		g_tga_refl_dunya_aktif.store(true, std::memory_order_release);
	}
	unsigned int i = 0;
	while (i < length) {
		unsigned int n = (unsigned int)(frame - d.pos);
		if (n > length - i) n = length - i;
		const float* ol = g_tga_refl_cikis.data[0] + d.pos;
		const float* orr = g_tga_refl_cikis.data[1] + d.pos;
		for (unsigned int j = 0; j < n; j++) {
			d.wl[i + j] = ol[j];
			d.wr[i + j] = orr[j];
		}
		d.pos += (int)n;
		i += n;
		if (d.pos >= frame) {
			const auto t0 = std::chrono::steady_clock::now();
			tga_refl_dunya_kare(d);
			const unsigned long long ns = (unsigned long long)std::chrono::duration_cast<std::chrono::nanoseconds>(
				std::chrono::steady_clock::now() - t0).count();
			g_tga_refl_ns.fetch_add(ns, std::memory_order_relaxed);
			if (ns > g_tga_refl_ns_max.load(std::memory_order_relaxed)) g_tga_refl_ns_max.store(ns, std::memory_order_relaxed);
			/* The budget's measurement: the whole frame (decode and mixer
			included) per effect run, per epoch, as the MEDIAN of the last 32
			frames - an average let single preempted frames (MEASURED up to 41
			ms against ~6) cut sounds a sustained cost never would. */
			if (d.uygulanan > 0) {
				d.olcum[d.ema_n & 31] = (float)((double)ns / (double)d.uygulanan);
				d.ema_n++;
				const unsigned int n = d.ema_n < 32 ? d.ema_n : 32;
				for (unsigned int j = 0; j < n; j++) d.siralama[j] = d.olcum[j];
				std::nth_element(d.siralama, d.siralama + n / 2, d.siralama + n);
				g_tga_refl_giris_ns.store(d.siralama[n / 2], std::memory_order_relaxed);
				g_tga_refl_giris_ornek.store(d.ema_n, std::memory_order_relaxed);
				g_tga_refl_giris_devir.store(d.devir, std::memory_order_release);
			}
			g_tga_refl_kareler.fetch_add(1, std::memory_order_relaxed);
			d.pos = 0;
			if (d.bitis >= 2) {
				/* Rung out: what the frame just made is silence too. */
				for (unsigned int j = i; j < length; j++) { d.wl[j] = 0.0f; d.wr[j] = 0.0f; }
				d.aktif = false;
				g_tga_refl_dunya_aktif.store(false, std::memory_order_release);
				break;
			}
		}
	}
	tga_sim_leave();
	return true;
}

/* THE MEDIUM FILTER. It hangs off the DIEGETIC bus - see the bus tree below
 * for why that is one level above `world`.
 *
 * One filter for the whole mix rather than one per sound, which is what STW
 * does (stw.nvgt:5305 puts "$slp:lowpass:350:0:0.5" on game_mix) and what the
 * physics says: the listener has one pair of ears, and whatever reaches them
 * through the world crosses the same water.
 *
 * It has to be a bus and not the spatialiser, because the spatialiser exists
 * only for POSITIONED sounds. The player's own clap, gun shot and item-use
 * sound arrive from the server and are played stationary, so they have no
 * position and no spatialiser - and with the filter living there, nothing
 * could reach them. That was the user's report.
 *
 * Interface sounds stay off this group. A menu click is not in the world and
 * must not be filtered; STW keeps ui_mix clear for the same reason. */
static HS_DSP* g_tga_world_dsp = nullptr;
static HS_DSP_DESCRIPTION g_tga_ortam_desc{};

/* Two biquads, one per channel, and their state lives with the single DSP
instance. No atomics and no per-block sharing: there is one filter, so the
glide is just a float it owns. */
struct tga_ortam_durum {
	tga_biquad sol, sag;
	float simdi = -1.0f;
	bool acik = false;
	unsigned int nesil = 0;
};
static tga_ortam_durum g_tga_ortam_durum;

static HS_RESULT HS_CALL tga_ortam_read_cb(HS_DSP_STATE* dsp_state,
	float* in, float* out, unsigned int length,
	int inchannels, int* outchannels) {
	/* REFLECTIONS KEEP THIS DSP ALIVE. FMOD stops calling a DSP once its
	inputs go idle and its cooldown has passed - MEASURED: a one-shot that
	ended took the whole world group idle with it and its reflections never
	rang out. So while reflections are active the cooldown is infinite, and it
	goes back to the descriptor's own default the moment they are idle; while
	the inputs are idle the input reads as silence. Without reflections nothing
	here changes. The default is read from the descriptor rather than written
	as a number: FMOD 2.04 documents it as 0 ("the default cooldown being 0,
	so it will automatically go idle if the DSP's inputs are idle", DSP Plugin
	API Guide, migrating from 2.03), and if the descriptor ever sets one this
	keeps it. */
	static bool s_uzun = false;
	static unsigned int s_nesil = 0;
	if (s_nesil != g_tga_generation) { s_nesil = g_tga_generation; s_uzun = false; }
	const int kanal = (in && inchannels > 0) ? inchannels : *outchannels;
	if (!out || kanal <= 0) return HS_OK;
	*outchannels = kanal;
	/* The reflections join the world mix here, before the filter. Nothing to
	add leaves both paths below exactly as they were. */
	const bool yansima = kanal >= 2 && tga_refl_dunya(length);
	const float* wl = g_tga_refl_dunya.wl;
	const float* wr = g_tga_refl_dunya.wr;
	const bool uzun = yansima || g_tga_havuz_aktif.load(std::memory_order_relaxed) > 0;
	if (dsp_state && uzun != s_uzun) {
		s_uzun = uzun;
		HS_DSP_SETCOOLDOWN(dsp_state, uzun ? HS_DSP_COOLDOWN_INFINITE : g_tga_ortam_desc.defaultcooldown);
	}
	if (!in) {
		for (unsigned int i = 0; i < length * (unsigned int)kanal; i++) out[i] = 0.0f;
		if (yansima) {
			for (unsigned int i = 0; i < length; i++) {
				out[i * (unsigned int)kanal + 0] = wl[i];
				out[i * (unsigned int)kanal + 1] = wr[i];
			}
		}
		return HS_OK;
	}

	tga_ortam_durum* st = &g_tga_ortam_durum;
	const float hedef = g_tga_medium_cutoff.load(std::memory_order_relaxed);
	const float serbest = tga_medium_serbest();

	/* A fresh engine must not inherit where the last one left the sweep.
	g_tga_generation is published by every init for exactly this (tga_engine.h),
	and a stale value carried between renders has produced a wrong conclusion
	in this project before. */
	if (st->nesil != g_tga_generation) {
		st->nesil = g_tga_generation;
		st->simdi = -1.0f;
		st->acik = false;
	}
	if (st->simdi < 0.0f) {
		/* First block: adopt rather than sweep in from nowhere. */
		st->simdi = (hedef > 0.0f) ? hedef : serbest;
	} else {
		const float h = (hedef > 0.0f) ? hedef : serbest;
		st->simdi += (h - st->simdi) * g_tga_medium_glide.load(std::memory_order_relaxed);
	}
	g_tga_medium_now.store(st->simdi, std::memory_order_relaxed);

	/* Bypassed only once the glide has arrived, so the release is as smooth as
	the onset - and bypassed rather than opened to Nyquist, which is exactly
	where a biquad degrades. */
	if (hedef <= 0.0f && st->simdi >= serbest * 0.98f) {
		st->acik = false;
		for (unsigned int i = 0; i < length * (unsigned int)kanal; i++) out[i] = in[i];
		if (yansima) {
			for (unsigned int i = 0; i < length; i++) {
				out[i * (unsigned int)kanal + 0] += wl[i];
				out[i * (unsigned int)kanal + 1] += wr[i];
			}
		}
		return HS_OK;
	}

	const float q = g_tga_medium_q.load(std::memory_order_relaxed);
	if (!st->acik) {
		/* Seeded from the first sample so the filter starts continuous with the
		waveform; zeroing measured 5.21 against the signal's own slope. */
		st->sol.tohumla(in[0] + (yansima ? wl[0] : 0.0f));
		st->sag.tohumla((kanal > 1 ? in[1] : in[0]) + (yansima ? wr[0] : 0.0f));
		st->acik = true;
	}
	st->sol.kur(st->simdi, q, (float)g_tga_rate);
	if (kanal > 1) st->sag.kur(st->simdi, q, (float)g_tga_rate);
	for (unsigned int i = 0; i < length; i++) {
		const unsigned int b = i * (unsigned int)kanal;
		if (yansima) {
			out[b] = st->sol.isle(in[b] + wl[i]);
			out[b + 1] = st->sag.isle(in[b + 1] + wr[i]);
		} else {
			out[b] = st->sol.isle(in[b]);
			if (kanal > 1) out[b + 1] = st->sag.isle(in[b + 1]);
		}
		for (int c = 2; c < kanal; c++) out[b + c] = in[b + c];
	}
	return HS_OK;
}

/* FMOD 2.04 entry point for the medium DSP. Body above kept verbatim; the
channel count it used to report through *outchannels is now fixed by the
descriptor (outchannels 0 = same as in). */
static HS_RESULT HS_CALL tga_ortam_process_cb(HS_DSP_STATE* dsp_state,
	unsigned int length, const HS_DSP_BUFFER* inbuffer,
	const HS_DSP_BUFFER* outbuffer) {
	int outch = outbuffer ? outbuffer->numchannels : 0;
	return tga_ortam_read_cb(dsp_state,
		inbuffer ? inbuffer->buffer : nullptr,
		outbuffer ? outbuffer->buffer : nullptr,
		length,
		inbuffer ? inbuffer->numchannels : 0,
		&outch);
}

/* ---- THE BUS TREE ----
 *
 * There used to be one group here, carrying the medium filter, with everything
 * else landing on FMOD's master. Sleep is what that could not express: the
 * player wants world, ambience and voice chat lowered while music, the
 * interface and a sleep-background sound stay up. Two destinations cannot name
 * five groups.
 *
 *     master                 sound_master_volume (tga_uyum.h)
 *     +- diegetic            THE MEDIUM FILTER LIVES HERE
 *     |  +- world            steps, guns, objects, NPCs, doors
 *     |  +- ambience         ambience loops, night, rain, wind
 *     |  +- voice            voice chat
 *     |  +- radio            music a thing in the world plays (a player's
 *     |                      music player): walls, water and reflections
 *     |                      reach it like any world sound
 *     +- state               sleep breathing, heartbeat - inside the head
 *     +- music               musicpool, map and background music
 *     +- ui                  menus, play_dry, notifications
 *
 * DIEGETIC IS A PARENT BECAUSE OF WHERE THE FILTER SITS. Ambience has to be
 * filtered by the medium - underwater you do not hear wind clearly - but has
 * to duck separately from the world. While the filter lived on the world group
 * those two were the same knob: ducking the group that carries the filter
 * ducks ambience with it. One level up and both fall out. Music must NOT be
 * filtered, so it hangs off master instead. Music that comes OUT OF the world
 * is the exception, and it gets its own bus (radio) under diegetic rather
 * than a flag on music, so the split is one routing decision the game makes
 * per sound and every diegetic rule (medium, Steam occlusion, reflections)
 * follows from the tree.
 *
 * VOICE IS DIEGETIC TOO (user's call, 2026-10-09): underwater and behind a
 * wall, speech does not get through in real life either. It was briefly a
 * child of master so that speech would stay intelligible, and that was the
 * wrong trade - the game is a survival game and the water is supposed to cut
 * you off. Being a SIBLING of world rather than world itself is what keeps its
 * own duck knob, which is all the sleep case ever needed. The medium filter is
 * only half of it: the wall is per-sound occlusion, written by whoever drives
 * the sound (sound_pool does it for everything else; voice_chat.nvgt now does
 * it for itself, because the pool cannot own a push_memory stream).
 *
 * TWO GAINS, MULTIPLIED. Each bus keeps the player's own setting and a duck,
 * and the group's volume is their product. One value would make a sleep duck
 * overwrite the player's setting and give it back wrong on waking - the same
 * trap master volume has with a fade, and cheaper to avoid here than to find
 * later in a bug report.
 *
 * PERCENT, NOT dB. The master volume on this engine is a percentage
 * (king_microphone.h:43, and reading it as dB is what once set the master bus
 * to 100000x gain), so these match it rather than introducing a second unit
 * into the same mixer.
 *
 * Groups are created on first use rather than at init, so an engine that never
 * plays a world sound never builds them - and so this file needs nothing from
 * the engine's startup order, which it is included after. */
enum tga_bus_id {
	TGA_BUS_DIEGETIC = 0,
	TGA_BUS_WORLD,
	TGA_BUS_AMBIENCE,
	TGA_BUS_VOICE,
	TGA_BUS_RADIO,
	TGA_BUS_STATE,
	TGA_BUS_MUSIC,
	TGA_BUS_UI,
	TGA_BUS_SAYI
};

struct tga_bus {
	const char* ad;
	int ebeveyn;                 /* -1 means FMOD's master group */
	HS_CHANNELGROUP* grup;
	float oyuncu;                /* the player's setting, percent */
	float duck_hedef;            /* where the duck is going, percent */
	float duck_bas;              /* where the current ramp started from */
	unsigned long long ramp_bas; /* DSP clock, in samples */
	unsigned long long ramp_son; /* ramp_son <= ramp_bas means no ramp */
};

static tga_bus g_tga_bus[TGA_BUS_SAYI] = {
	{"diegetic", -1,               nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
	{"world",    TGA_BUS_DIEGETIC, nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
	{"ambience", TGA_BUS_DIEGETIC, nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
	{"voice",    TGA_BUS_DIEGETIC, nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
	{"radio",    TGA_BUS_DIEGETIC, nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
	{"state",    -1,               nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
	{"music",    -1,               nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
	{"ui",       -1,               nullptr, 100.0f, 100.0f, 100.0f, 0, 0},
};
static unsigned int g_tga_bus_nesil = 0;

static int tga_bus_bul(const std::string& ad) {
	/* An unknown name is refused rather than quietly creating a bus nobody
	routes to: a typo in the game would otherwise "work" and be inaudible. */
	for (int i = 0; i < TGA_BUS_SAYI; i++)
		if (ad == g_tga_bus[i].ad) return i;
	return -1;
}

static float tga_bus_kirp(float v) {
	if (v < 0.0f) return 0.0f;
	if (v > 100.0f) return 100.0f;
	return v;
}

/* RAMP TIME COMES FROM THE DSP CLOCK, not from how often update() is called.
On a device tga_update runs once per frame and in an offline render once per
block, so counting calls would make the same 400 ms request last a different
time in the two - and the tests run offline while the game runs on a device.
The DSP clock counts rendered samples in both. */
static unsigned long long tga_dsp_saat() {
	if (!g_tga_system) return 0;
	HS_CHANNELGROUP* master = nullptr;
	unsigned long long saat = 0, ust = 0;
	if (HS_System_GetMasterChannelGroup(g_tga_system, &master) == HS_OK && master
		&& HS_ChannelGroup_GetDSPClock(master, &saat, &ust) == HS_OK) return saat;
	return 0;
}

static float tga_bus_duck_simdi(int i) {
	if (i < 0 || i >= TGA_BUS_SAYI) return 0.0f;
	const tga_bus& b = g_tga_bus[i];
	if (b.ramp_son <= b.ramp_bas) return b.duck_hedef;
	const unsigned long long t = tga_dsp_saat();
	if (t >= b.ramp_son) return b.duck_hedef;
	if (t <= b.ramp_bas) return b.duck_bas;
	const double o = (double)(t - b.ramp_bas) / (double)(b.ramp_son - b.ramp_bas);
	return (float)(b.duck_bas + (b.duck_hedef - b.duck_bas) * o);
}

static HS_CHANNELGROUP* tga_bus_group(int i);

static void tga_bus_uygula(int i) {
	if (i < 0 || i >= TGA_BUS_SAYI) return;
	tga_bus& b = g_tga_bus[i];
	/* The same volume x duck, published for the reflections of this bus's
	sounds (tga_sim.h, g_tga_refl_bus_kazanc), whether or not a group exists
	yet. */
	const float kazanc = (b.oyuncu / 100.0f) * (tga_bus_duck_simdi(i) / 100.0f);
	if (i < TGA_REFL_BUS_MAX) g_tga_refl_bus_kazanc[i].store(kazanc, std::memory_order_relaxed);
	if (!b.grup) return;
	/* A GROUP FROM A DEAD ENGINE IS NOT TOUCHED. FMOD frees the groups with the
	system, and b.grup is only cleared lazily by tga_bus_group on the next
	engine's first use - so sound_bus_reset() or a bus write between a shutdown
	and the next init handed FMOD a freed group. Found when the simulator's
	allocations moved the heap under it: 33_bus segfaulted between a shutdown
	and the next init, every run, and passed with the simulator disabled. The
	stored values still change; tga_bus_group applies them to the new group. */
	if (!g_tga_system || g_tga_bus_nesil != g_tga_generation) return;
	/* FMOD smooths a volume write across the block it lands in, so stepping
	the ramp once per update is already click-free; the ramp exists so that no
	caller has to write the fade loop by hand the way night.nvgt does. */
	HS_ChannelGroup_SetVolume(b.grup, kazanc);
}

/* MASTER EQ: UC BANT, dB.
 *
 * FMOD'un THREE_EQ'su master grubun BASINDA (HEAD = cikisa en yakin), yani
 * mix'in son sekillendiricisi. Bir gun master'a limiter eklenirse onun EQ'dan
 * SONRA gelmesi gerekir -- bas yukseltmesi mix'i tam olcegin ustune geri
 * itebilir ve limiter onu gormeden gecmis olur (king'in notu da bu,
 * king_init.h:134).
 *
 * KESISIM FREKANSLARI 250 / 4000 Hz: BASS'in varsayilanlari, king de onlari
 * kullaniyor. Secim serbest degil -- eski motora karsi ayarlanmis bir oyunun
 * "bas" ve "tiz" kaydiricilari ayni bandi etkilemeli.
 *
 * TEMBEL: DSP ilk YAZMADA kuruluyor. Okuma kurmuyor, yani EQ'ya hic dokunmayan
 * bir oyun kare basina bir DSP odemiyor. Bir kez kurulduktan sonra KALIYOR,
 * butun bantlar 0'a donse bile: duz bir THREE_EQ zaten saydam, ve canli mikser
 * grafigine DSP ekleyip cikarmak tiklama riski (tga_fx.h'deki olculmus not).
 *
 * SAKLANAN DEGER FMOD'DAN GERI OKUNUYOR, kendi kirpma tablomuzdan degil:
 * FMOD kazanci kendi araligina kirpiyor ve okunan sayi CALAN seyi anlatmali.
 * Perde tabanindaki ayni ders (tga_sound.h pitch_kirp). Motor henuz yokken
 * yazilan deger dogrulanmamis olarak saklaniyor ve DSP kurulurken FMOD'un
 * kabul ettigi degere oturuyor. */
static HS_DSP* g_tga_master_eq = nullptr;
static unsigned int g_tga_master_eq_nesil = 0;
static float g_tga_eq_alt = 0.0f;
static float g_tga_eq_orta = 0.0f;
static float g_tga_eq_ust = 0.0f;

/* Bir bandi yazar ve FMOD'un kabul ettigi degeri geri okur. */
static void tga_eq_bant_yaz(HS_DSP* dsp, int pid, float& saklanan, float istenen) {
	saklanan = istenen;
	if (!dsp) return;
	if (HS_DSP_SetParameterFloat(dsp, pid, istenen) != HS_OK) return;
	float geri = istenen;
	if (HS_DSP_GetParameterFloat(dsp, pid, &geri, nullptr, 0) == HS_OK) saklanan = geri;
}

static HS_DSP* tga_master_eq_al() {
	if (!g_tga_system && !tga_engine_init()) return nullptr;
	if (!g_tga_system) return nullptr;
	if (g_tga_master_eq && g_tga_master_eq_nesil != g_tga_generation) {
		/* Motor yeniden kuruldu: tutamac sarkiyor. FMOD CAGRILMADAN defterden
		dusuruluyor -- bus tablosu ve tga_sound::close ile ayni kural. */
		tga_live_dsp_remove(g_tga_master_eq);
		g_tga_master_eq = nullptr;
	}
	if (g_tga_master_eq) return g_tga_master_eq;
	HS_CHANNELGROUP* master = nullptr;
	if (HS_System_GetMasterChannelGroup(g_tga_system, &master) != HS_OK || !master) {
		return nullptr;
	}
	if (HS_System_CreateDSPByType(g_tga_system, HS_DSP_TYPE_THREE_EQ, &g_tga_master_eq) != HS_OK
		|| !g_tga_master_eq) {
		g_tga_master_eq = nullptr;
		return nullptr;
	}
	HS_DSP_SetParameterFloat(g_tga_master_eq, HS_DSP_THREE_EQ_LOWCROSSOVER, 250.0f);
	HS_DSP_SetParameterFloat(g_tga_master_eq, HS_DSP_THREE_EQ_HIGHCROSSOVER, 4000.0f);
	/* Saklanan kazanclar YENI DSP'ye yaziliyor: motor yokken yazilan bir deger
	ancak boyle sese doner (bus kazanclarinda da ayni kural). */
	tga_eq_bant_yaz(g_tga_master_eq, HS_DSP_THREE_EQ_LOWGAIN, g_tga_eq_alt, g_tga_eq_alt);
	tga_eq_bant_yaz(g_tga_master_eq, HS_DSP_THREE_EQ_MIDGAIN, g_tga_eq_orta, g_tga_eq_orta);
	tga_eq_bant_yaz(g_tga_master_eq, HS_DSP_THREE_EQ_HIGHGAIN, g_tga_eq_ust, g_tga_eq_ust);
	/* GRAFIGE PARAMETRELERDEN SONRA: taze bir DSP kendi varsayilanlariyla
	birkac blok kosar, ve bu durumda o blok duyulur (mikser yankisindaki ayni
	gerekce). */
	if (HS_ChannelGroup_AddDSP(master, HS_CHANNELCONTROL_DSP_HEAD, g_tga_master_eq) != HS_OK) {
		HS_DSP_Release(g_tga_master_eq);
		g_tga_master_eq = nullptr;
		return nullptr;
	}
	tga_live_dsp_add_grup(g_tga_master_eq, master);
	g_tga_master_eq_nesil = g_tga_generation;
	return g_tga_master_eq;
}

/* Motor yeniden kurulduktan sonra: sifir olmayan bir EQ varsa DSP'yi hemen
kur. tga_master_eq_al saklanan kazanclari yeni DSP'ye zaten yaziyor, yani
burada cagirmak yetiyor. Hepsi 0 iken hicbir sey kurulmuyor -- EQ'ya
dokunmayan bir oyun kare basina bir DSP odemesin. */
static void tga_master_eq_yenile() {
	if (g_tga_eq_alt == 0.0f && g_tga_eq_orta == 0.0f && g_tga_eq_ust == 0.0f) return;
	tga_master_eq_al();
}

static void tga_master_eq_set(float alt, float orta, float ust) {
	HS_DSP* d = tga_master_eq_al();
	tga_eq_bant_yaz(d, HS_DSP_THREE_EQ_LOWGAIN, g_tga_eq_alt, alt);
	tga_eq_bant_yaz(d, HS_DSP_THREE_EQ_MIDGAIN, g_tga_eq_orta, orta);
	tga_eq_bant_yaz(d, HS_DSP_THREE_EQ_HIGHGAIN, g_tga_eq_ust, ust);
}
static void tga_master_eq_set_alt(float v) {
	tga_eq_bant_yaz(tga_master_eq_al(), HS_DSP_THREE_EQ_LOWGAIN, g_tga_eq_alt, v);
}
static void tga_master_eq_set_orta(float v) {
	tga_eq_bant_yaz(tga_master_eq_al(), HS_DSP_THREE_EQ_MIDGAIN, g_tga_eq_orta, v);
}
static void tga_master_eq_set_ust(float v) {
	tga_eq_bant_yaz(tga_master_eq_al(), HS_DSP_THREE_EQ_HIGHGAIN, g_tga_eq_ust, v);
}
/* OKUMA DSP KURMUYOR: EQ'ya hic dokunmamis bir oyun 0 okur ve hicbir sey
odemez. */
static float tga_master_eq_get_alt() { return g_tga_eq_alt; }
static float tga_master_eq_get_orta() { return g_tga_eq_orta; }
static float tga_master_eq_get_ust() { return g_tga_eq_ust; }

/* Called once per frame from tga_update (declared in tga_engine.h because this
header is included after the one that holds the update hook). A bus with no
ramp running costs one comparison. */
static void tga_bus_update() {
	for (int i = 0; i < TGA_BUS_SAYI; i++) {
		tga_bus& b = g_tga_bus[i];
		if (b.ramp_son <= b.ramp_bas) continue;
		tga_bus_uygula(i);
		if (tga_dsp_saat() >= b.ramp_son) { b.ramp_bas = 0; b.ramp_son = 0; }
	}
}

static HS_CHANNELGROUP* tga_bus_group(int i) {
	if (!g_tga_system || i < 0 || i >= TGA_BUS_SAYI) return nullptr;
	/* FMOD releases the groups and their DSPs with the system, so after a
	shutdown every pointer here dangles and handing a stale group to the next
	engine's channels would be worse than rebuilding. Keyed on the generation
	the engine publishes rather than on a teardown call, because there is no
	path that can forget a check. The gains are NOT reset: they are a setting,
	and the game writes them once at startup. */
	if (g_tga_bus_nesil != g_tga_generation) {
		g_tga_bus_nesil = g_tga_generation;
		for (int k = 0; k < TGA_BUS_SAYI; k++) g_tga_bus[k].grup = nullptr;
		g_tga_world_dsp = nullptr;
	}
	tga_bus& b = g_tga_bus[i];
	if (b.grup) return b.grup;
	const std::string ad = std::string("tg_audio ") + b.ad;
	if (HS_System_CreateChannelGroup(g_tga_system, ad.c_str(), &b.grup) != HS_OK) {
		b.grup = nullptr;
		return nullptr;
	}
	HS_CHANNELGROUP* ust = nullptr;
	if (b.ebeveyn >= 0) ust = tga_bus_group(b.ebeveyn);
	else if (HS_System_GetMasterChannelGroup(g_tga_system, &ust) != HS_OK) ust = nullptr;
	if (ust) HS_ChannelGroup_AddGroup(ust, b.grup, 0, nullptr);
	if (i == TGA_BUS_DIEGETIC) {
		g_tga_ortam_desc = HS_DSP_DESCRIPTION{};
		g_tga_ortam_desc.pluginsdkversion = HS_PLUGIN_SDK_VERSION;
		strncpy(g_tga_ortam_desc.name, "tg_audio medium", sizeof(g_tga_ortam_desc.name) - 1);
		g_tga_ortam_desc.version = 1;
		/* FMOD 2.04: channel contract in the descriptor instead of buffer
		counts. The old body wrote `*outchannels = inchannels`, i.e. "same
		count out as in" -- that is exactly outchannels 0, so the behaviour
		carries over unchanged. */
		g_tga_ortam_desc.mode = HS_DSP_MODE_FILTER;
		g_tga_ortam_desc.inchannels = 0;
		g_tga_ortam_desc.outchannels = 0;
		g_tga_ortam_desc.process = tga_ortam_process_cb;
		if (HS_System_CreateDSP(g_tga_system, &g_tga_ortam_desc, &g_tga_world_dsp) == HS_OK
			&& g_tga_world_dsp) {
			HS_ChannelGroup_AddDSP(b.grup, HS_CHANNELCONTROL_DSP_TAIL, g_tga_world_dsp);
		} else {
			g_tga_world_dsp = nullptr;
		}
	}
	/* A gain written before the engine existed is applied the moment it does,
	which is the case the game actually has: options are read from disk and
	written long before anything plays. */
	tga_bus_uygula(i);
	return b.grup;
}

/* The world bus by name, kept because two callers outside this file ask for it
and neither should have to know the enum. */
static HS_CHANNELGROUP* tga_world_group() { return tga_bus_group(TGA_BUS_WORLD); }

/* Clears whatever mix matrix a recycled channel still carries, and this is a
measured requirement rather than a precaution.
FMOD hands out channels from a pool. A sound that installed a pan mix matrix
(tga_sound pan_uygula, the only writer) ends, its channel returns to the pool,
and the matrix returns with it: the next sound to be given that channel plays
through the previous sound's imbalance. It cannot undo it either, because the
"is this matrix mine" flag lives on the sound object and a fresh one is born
false - so the owner of the matrix is gone and nothing claims it.
Measured, tests/35_matris_mirasi: a stationary pan -20 sound left exactly
20.00 dB of imbalance on the next UNPOSITIONED sound to take its channel, the
sign followed the polluter's pan, and the control arm (polluter pan 0, no
matrix installed) came back at 0.00. That is the game's own case - its own
footstep sounds are unpositioned, so one press of the buffer-navigation key
left every later step leaning left until the process was restarted, which is
what the user reported.
A POSITIONED sound keeps its BALANCE but loses GAIN, and the mechanism was
measured by splitting the moment the spatialiser is attached (the DSP only
goes on once the sound is both positioned and playing, so the same sound can
be rendered before and after): with no DSP the inherited matrix is audible at
+20.00 dB of imbalance, and the instant the DSP is attached that drops to the
HRTF's own -0.17 dB. The matrix lands on the DSP's INPUT, and the binaural
convolution combines both input channels, so the imbalance never reaches the
output - but the gain does: gl=1.0 and gr=0.1 average to 0.55, which is
-5.19 dB, and 5.19 dB is what the positioned arm measured. So phonon's HRTF is
what protects the positioned path, and the unprotected path is precisely the
one where pan is applied WITHOUT it.
That also means a check that only watches balance PASSES a positioned sound
that is 5 dB down, which is how this went unnoticed at first; the test pins
level as well as balance.
NULL asks FMOD for its own default for this channel count, which hand-writing
an identity cannot do safely: the correct identity differs between a mono
source (2x1) and a stereo one (2x2), and guessing wrong installs a NEW defect
in place of the old one. The explicit identity is only a fallback for a build
whose SetMixMatrix rejects a null matrix, and it needs the source's channel
count for exactly that reason. */
static void tga_kanal_matris_sifirla(HS_CHANNEL* ch, int giris_kanali) {
	if (!ch) return;
	if (HS_Channel_SetMixMatrix(ch, nullptr, 0, 0, 0) == HS_OK) return;
	if (giris_kanali >= 2) {
		float m[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
		HS_Channel_SetMixMatrix(ch, m, 2, 2, 0);
	} else {
		float m[2] = { 1.0f, 1.0f };
		HS_Channel_SetMixMatrix(ch, m, 2, 1, 0);
	}
}

static void tga_bus_set_volume(const std::string& ad, float pct) {
	const int i = tga_bus_bul(ad);
	if (i < 0) return;
	g_tga_bus[i].oyuncu = tga_bus_kirp(pct);
	tga_bus_group(i);
	tga_bus_uygula(i);
}

static float tga_bus_get_volume(const std::string& ad) {
	const int i = tga_bus_bul(ad);
	return (i < 0) ? 0.0f : g_tga_bus[i].oyuncu;
}

/* ms <= 0 is instant, which is the default because most callers want a state
change rather than an effect - and a caller who wants the fade asks for it. */
static void tga_bus_set_duck(const std::string& ad, float pct, double ms) {
	const int i = tga_bus_bul(ad);
	if (i < 0) return;
	tga_bus& b = g_tga_bus[i];
	const float hedef = tga_bus_kirp(pct);
	tga_bus_group(i);
	if (ms <= 0.0 || g_tga_rate <= 0 || !b.grup) {
		b.duck_hedef = hedef;
		b.duck_bas = hedef;
		b.ramp_bas = 0;
		b.ramp_son = 0;
		tga_bus_uygula(i);
		return;
	}
	/* Starts from where the CURRENT ramp has reached, not from the old target,
	so a duck interrupted half way does not jump before it glides. */
	b.duck_bas = tga_bus_duck_simdi(i);
	b.duck_hedef = hedef;
	b.ramp_bas = tga_dsp_saat();
	b.ramp_son = b.ramp_bas + (unsigned long long)((double)g_tga_rate * ms / 1000.0);
	tga_bus_uygula(i);
}

static float tga_bus_get_duck(const std::string& ad) {
	const int i = tga_bus_bul(ad);
	return (i < 0) ? 0.0f : g_tga_bus[i].duck_hedef;
}

static float tga_bus_get_duck_now(const std::string& ad) {
	const int i = tga_bus_bul(ad);
	return (i < 0) ? 0.0f : tga_bus_duck_simdi(i);
}

static bool tga_bus_var(const std::string& ad) { return tga_bus_bul(ad) >= 0; }

/* Back to defaults. The tests need it for isolation and the game needs it for
"restore defaults" in the options menu; without it every caller would have to
know the list of buses. */
static void tga_bus_reset() {
	for (int i = 0; i < TGA_BUS_SAYI; i++) {
		tga_bus& b = g_tga_bus[i];
		b.oyuncu = 100.0f;
		b.duck_hedef = 100.0f;
		b.duck_bas = 100.0f;
		b.ramp_bas = 0;
		b.ramp_son = 0;
		tga_bus_uygula(i);
	}
}


static HS_DSP_DESCRIPTION g_tga_dsp_desc{};

static void tga_dsp_init_desc() {
	g_tga_dsp_desc = HS_DSP_DESCRIPTION{};
	g_tga_dsp_desc.pluginsdkversion = HS_PLUGIN_SDK_VERSION;
	strncpy(g_tga_dsp_desc.name, "tg_audio spatialiser", sizeof(g_tga_dsp_desc.name) - 1);
	g_tga_dsp_desc.version = 1;
	/* FMOD 2.04 channel contract, and it replaces the HS_DSP_SetChannelFormat
	call that used to sit in tga_dsp_create (that function is gone in 2.04).
	!!! inchannels, NOT outchannels !!! The old call pinned the DSP's INPUT to
	two channels -- FMOD up/downmixes before the callback -- and the output
	followed the input because no output-format callback was supplied. The
	faithful translation is therefore inchannels 2, outchannels 0 ("same as
	in"). Writing inchannels 0 / outchannels 2 would look equivalent but is
	not: a mono file would then arrive as one channel, the callback's
	`outch != 2` guard would trip and the whole frame would fall through the
	passthrough path. The downmix loop in the callback stays for the same
	reason the old comment gave -- a mono file arrives here already upmixed
	1 -> 2 and is averaged back for the binaural effect. */
	g_tga_dsp_desc.mode = HS_DSP_MODE_FILTER;
	g_tga_dsp_desc.inchannels = 2;
	g_tga_dsp_desc.outchannels = 0;
	/* No create callback; see the state ownership note at the top. */
	g_tga_dsp_desc.create = nullptr;
	g_tga_dsp_desc.release = tga_dsp_release_cb;
	g_tga_dsp_desc.process = tga_dsp_process_cb;
}

/* kaynak_kanal is the SOURCE FILE's channel count (tga_sound's
kaynak_kanal_sayisi). Two or more selects the stereo chain; a file with more
than two channels is downmixed to two by FMOD before the callback, and its L/R
pair is what gets spatialised. */
static bool tga_dsp_create(HS_DSP** out, std::shared_ptr<tga_space_snapshot> space,
	int kaynak_kanal) {
	if (!g_tga_system || !tga_phonon_ready() || !out) return false;
	/* The creating thread is the game thread by definition: this is only ever
	reached from play() or set_position(). */
	g_tga_game_thread.store(tga_bu_iplik(), std::memory_order_relaxed);
	const auto t0 = std::chrono::steady_clock::now();
	tga_dsp_state* st = new tga_dsp_state();
	st->space = std::move(space);
	st->frame = g_tga_ipl_settings.frameSize;

	const auto tb0 = std::chrono::steady_clock::now();
	const unsigned long long cyc0 = tga_cycles_now();
	IPLBinauralEffectSettings bs{};
	bs.hrtf = g_tga_hrtf.load(std::memory_order_relaxed);
	const IPLerror bres = iplBinauralEffectCreate(g_tga_ipl, &g_tga_ipl_settings, &bs, &st->binaural);
	const unsigned long long cyc = tga_cycles_now() - cyc0;
	const unsigned long long duvar = (unsigned long long)
		std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - tb0).count();
	tga_en_buyuk(g_tga_us_binaural, (unsigned int)duvar);
	/* Typical cycles accumulate only for fast calls, so the average is not
	skewed by the very spikes it is the baseline for. */
	if (duvar < 300) {
		g_tga_typ_cycles.fetch_add(cyc, std::memory_order_relaxed);
		g_tga_typ_count.fetch_add(1, std::memory_order_relaxed);
	}
	if (duvar > g_tga_worst_wall_us.load(std::memory_order_relaxed)) {
		g_tga_worst_wall_us.store(duvar, std::memory_order_relaxed);
		g_tga_worst_cycles.store(cyc, std::memory_order_relaxed);
	}
	if (bres != IPL_STATUS_SUCCESS) {
		delete st;
		return false;
	}
	/* A stereo file keeps both channels through the chain: the direct effect
	and the two input-side buffers are built for two, and that is the whole
	extra cost - one binaural effect either way. */
	st->stereo = (kaynak_kanal >= 2);
	const int kanal = st->stereo ? 2 : 1;
	const auto td0 = std::chrono::steady_clock::now();
	IPLDirectEffectSettings ds{};
	ds.numChannels = kanal;
	const IPLerror dres = iplDirectEffectCreate(g_tga_ipl, &g_tga_ipl_settings, &ds, &st->direct);
	tga_en_buyuk(g_tga_us_direct, (unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - td0).count());
	if (dres != IPL_STATUS_SUCCESS) {
		/* Without the direct effect there is no distance attenuation, so every
		sound would play at full level however far away it is. That is a
		failure, not a degradation worth limping along with. */
		iplBinauralEffectRelease(&st->binaural);
		delete st;
		return false;
	}
	iplAudioBufferAllocate(g_tga_ipl, kanal, st->frame, &st->mono_in);
	iplAudioBufferAllocate(g_tga_ipl, kanal, st->frame, &st->direct_out);
	iplAudioBufferAllocate(g_tga_ipl, 2, st->frame, &st->stereo_out);
	/* An allocation failure must not become a DSP that dereferences null on
	the mixer thread. Failing to create the spatialiser leaves the sound
	unspatialised, which is audible and diagnosable; a crash is neither. */
	if (!st->mono_in.data || !st->direct_out.data || !st->stereo_out.data) {
		if (st->mono_in.data) iplAudioBufferFree(g_tga_ipl, &st->mono_in);
		if (st->direct_out.data) iplAudioBufferFree(g_tga_ipl, &st->direct_out);
		if (st->stereo_out.data) iplAudioBufferFree(g_tga_ipl, &st->stereo_out);
		iplDirectEffectRelease(&st->direct);
		iplBinauralEffectRelease(&st->binaural);
		delete st;
		return false;
	}

	const auto tf0 = std::chrono::steady_clock::now();
	HS_DSP* dsp = nullptr;
	const HS_RESULT fres = HS_System_CreateDSP(g_tga_system, &g_tga_dsp_desc, &dsp);
	tga_en_buyuk(g_tga_us_fmod, (unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - tf0).count());
	if (fres != HS_OK) {
		iplAudioBufferFree(g_tga_ipl, &st->mono_in);
		iplAudioBufferFree(g_tga_ipl, &st->direct_out);
		iplAudioBufferFree(g_tga_ipl, &st->stereo_out);
		iplDirectEffectRelease(&st->direct);
		iplBinauralEffectRelease(&st->binaural);
		delete st;
		return false;
	}
	HS_DSP_SetUserData(dsp, st);
	/* FORCE A TWO-CHANNEL INPUT FORMAT.
	
	Without this a mono sound is never spatialised. FMOD gives a plugin DSP
	the channel count its chain computed, and for a mono source that is 1, so
	the read callback took its pass-through branch every block and the sound
	played dead centre. Measured: a mono source at 10 units to the right came
	out at +0.00 dB left-to-right while the same test with a stereo file
	showed the direction correctly.
	
	WHAT THIS CALL ACTUALLY DOES, because the mechanism matters to anyone
	changing the code: it sets the DSP's INPUT format, not its output. FMOD
	up- or downmixes to two channels before the callback, and the output then
	follows the input only because this description supplies no output-format
	callback. So the downmix loop below is NOT redundant - a mono file arrives
	here already upmixed 1 -> 2 by FMOD and is averaged back to mono for the
	binaural effect, which is wasteful but correct. Removing the downmix on
	the assumption that the output count is pinned independently would feed
	the binaural effect two channels and change what it does. */
	/* !!! THE CALL THAT USED TO BE HERE IS GONE IN FMOD 2.04 !!!
	HS_DSP_SetChannelFormat was removed along with the read/shouldiprocess
	callbacks; the channel contract is now declared once in the descriptor
	(tga_dsp_init_desc: inchannels 2, outchannels 0). Everything the comment
	above describes still holds -- the two-channel INPUT is still forced, just
	declaratively, so a mono source is still upmixed 1 -> 2 before the callback
	and still spatialised instead of falling through. */
	*out = dsp;
	const auto us = (unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - t0).count();
	g_tga_dsp_created.fetch_add(1, std::memory_order_relaxed);
	g_tga_dsp_us.fetch_add(us, std::memory_order_relaxed);
	unsigned int eski = g_tga_dsp_us_max.load(std::memory_order_relaxed);
	while (us > eski && !g_tga_dsp_us_max.compare_exchange_weak(eski, us, std::memory_order_relaxed)) {}
	return true;
}
