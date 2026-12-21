/* hs_voice_policy.h - HS Sound voice-management policy (own code).
 *
 * Generic sound-management principles, implemented from scratch for
 * HS Sound: no third-party library, DLL or code is used or copied.
 * This header is pure policy (no engine state), so render_block in
 * hs_core.h can adopt it with a one-line score change and the
 * behaviour can be measured standalone (tests/45_voice_policy.cpp).
 *
 * What it adds over the current ranking (volume x loop/one-shot
 * weight, re-ranked every block, ties to the newest voice):
 *
 * 1. Priority classes. A quiet but important voice (player, UI,
 *    speech cue) must not be virtualised by loud ambience loops.
 *    Default class is neutral, so existing callers are unchanged
 *    until they opt in.
 * 2. Hysteresis. A voice that is currently real keeps a +3 dB
 *    ranking bonus, so two voices of similar loudness near the
 *    real-voice cap stop swapping places every block. Per-block
 *    flip-flopping is heard as chopping/clicking; a challenger now
 *    has to be clearly louder to take the slot.
 * 3. Same-source instance soft cap. The nth simultaneous copy of
 *    the same source is penalised 1/sqrt(n): identical loops
 *    stacking up (estrondo/comb) yield slots to different sounds
 *    instead of crowding them out, without a hard cut.
 * 4. Virtualise/devirtualise fade. Gain ramps over ~5 ms instead
 *    of switching in one sample, so entering/leaving the real set
 *    never clicks. The ramp only ever attenuates toward the
 *    policy target; it never boosts, and it does not touch
 *    position, HRTF, distance attenuation (volume_step) or pitch.
 */
#pragma once
#include <cmath>

namespace hsvoice {

enum PriorityClass {
	HS_PRIO_BACKGROUND = 0, /* distant ambience, decoration */
	HS_PRIO_WORLD = 1,      /* ordinary world sounds (default) */
	HS_PRIO_PLAYER = 2,     /* player's own actions, footsteps */
	HS_PRIO_CRITICAL = 3    /* UI, speech cues, warnings */
};

/* Score multiplier per class. WORLD is exactly 1: neutral. */
static inline float priority_weight(int prio)
{
	switch (prio) {
	case HS_PRIO_BACKGROUND: return 0.5f;
	case HS_PRIO_PLAYER: return 4.0f;
	case HS_PRIO_CRITICAL: return 16.0f;
	default: return 1.0f; /* WORLD and anything unknown */
	}
}

/* Incumbent bonus: +3 dB for a voice that is real right now. */
static const float HS_HYSTERESIS = 1.4125375f; /* 10^(3/20) */

/* Ranking score for one voice.
 *   volume          linear target volume (as today)
 *   looping         loops weigh 1, one-shots 4 (as today: a
 *                   virtualised one-shot is gone for its whole
 *                   length, a loop is still there next block)
 *   prio            PriorityClass, default WORLD (neutral)
 *   currently_real  hysteresis incumbent bonus
 *   same_source_rank 0 = first copy of this source, 1 = second...
 */
static inline float voice_score(float volume, bool looping, int prio,
				bool currently_real, int same_source_rank)
{
	float w = looping ? 1.0f : 4.0f;
	float s = volume * w * priority_weight(prio);
	if (currently_real) s *= HS_HYSTERESIS;
	if (same_source_rank > 0)
		s /= std::sqrt(float(same_source_rank + 1));
	return s;
}

/* Fade state for one voice crossing the real/virtual boundary.
 * step() advances one sample toward the target and returns the
 * gain to apply. 240 samples at 48 kHz = 5 ms: long enough to
 * remove the click, short enough to be inaudible as a fade. */
struct VoiceFade {
	float gain = 1.0f;
	float target = 1.0f;
	void set_real(bool real) { target = real ? 1.0f : 0.0f; }
	float step(int rate = 48000)
	{
		float inc = 48000.0f / float(rate) / 240.0f;
		if (gain < target) {
			gain += inc;
			if (gain > target - inc * 0.5f) gain = target;
		} else if (gain > target) {
			gain -= inc;
			if (gain < target + inc * 0.5f) gain = target;
		}
		return gain;
	}
	bool settled() const { return gain == target; }
};

} /* namespace hsvoice */
