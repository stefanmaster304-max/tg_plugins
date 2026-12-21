#pragma once
/* hs_fx.h -- built-in DSP effects for the new HS Sound (no FMOD).
 *
 * Header-only C++17. One Fx instance = one effect, in-place interleaved
 * float processing, 1 or 2 channels. Steam Audio stays responsible for
 * spatialisation; everything here is the plain (non-spatial) effect chain
 * that used to be FMOD DSPs.
 *
 * PARAMETER INDICES ARE FMOD'S. tga_fx.h (hs_sound) applies map/editor
 * specs by FMOD parameter index, and the spec token order is that same
 * order, so the HSFX_* constants below keep FMOD's numeric indices exactly
 * (verified against fmod_dsp_effects.h in the repo). Defaults/clamps are
 * FMOD's documented ones, so a short spec that leaves a parameter unset
 * hears the same default it heard from FMOD. get_param() returns the
 * CLAMPED value actually in force (read-back is truth, as in the current
 * API). Non-finite values passed to set_param are ignored.
 *
 * PARAMETER TABLE (index: name [range] = default; * = int, b = bool)
 *  SfxReverb        0 decaytime ms [100..20000]=1500   1 earlydelay ms [0..300]=7
 *                   2 latedelay ms [0..100]=11        3 hfreference Hz [20..20000]=5000
 *                   4 hfdecayratio % [10..100]=50     5 diffusion % [10..100]=100
 *                   6 density % [10..100]=100         7 lowshelffrequency Hz [20..1000]=250
 *                   8 lowshelfgain dB [-36..12]=0     9 highcut Hz [20..20000]=20000
 *                  10 earlylatemix % [0..100]=50 (100 = all early, 0 = all late)
 *                  11 wetlevel dB [-80..20]=-6       12 drylevel dB [-80..20]=0
 *                  HS Sound rich extension (indices 13..22; every default
 *                  below is neutral and reproduces the 13-parameter sound):
 *                  13 roomsize % [10..300]=100 (linear comb/allpass scale)
 *                  14 predelay ms [0..500]=0
 *                  15 earlylevel dB [-60..12]=0  16 latelevel dB [-60..12]=0
 *                  17 lowdecayratio % [10..200]=100 (low-band RT60 ratio)
 *                  18 airabsorption % [0..100]=0 (extra HF tail damping)
 *                  19 modulationrate Hz [0..5]=0
 *                  20 modulationdepth % [0..100]=0 (delay-line modulation)
 *                  21 stereowidth % [0..200]=100 (wet mid/side width)
 *                  22 wallabsorption % [0..100]=50 (50 neutral; lower is
 *                     more reflective, higher is more absorptive)
 *  Echo             0 delay ms [10..5000]=500  1 feedback % [0..100]=50
 *                   2 drylevel dB [-80..10]=0 3 wetlevel dB [-80..10]=0
 *                   4* delaychangemode [0..2]=0 (0 fade, 1 lerp/glide, 2 jump)
 *  MultibandEq      5 bands (A..E) x 4: band*4+0* filter, +1 frequency Hz
 *                   [20..22000]=8000, +2 Q [0.1..10]=0.707 (Q<=0 reads back
 *                   0.707, same rule as tga_fx.h), +3 gain dB [-30..30]=0.
 *                   filter*: 0 disabled 1 lowpass12 2 lowpass24 3 lowpass48
 *                   4 highpass12 5 highpass24 6 highpass48 7 lowshelf
 *                   8 highshelf 9 peaking 10 bandpass 11 notch 12 allpass
 *                   13 lowpass6 14 highpass6   (FMOD's filter enum order)
 *  Chorus           0 mix % [0..100]=50  1 rate Hz [0..20]=0.8  2 depth [0..1]=0.03
 *  Flange           0 mix % [0..100]=50  1 depth [0..1]=0.01   2 rate Hz [0..20]=0.1
 *                   (depth is FMOD's normalised 0..1; mapping to ms is ours,
 *                   see process code -- chorus +- (0.5+7*depth) ms around
 *                   14 ms, flange sweep 0.2..0.2+6*depth ms)
 *  Distortion       0 level [0..1]=0.5
 *  Compressor       0 threshold dB [-60..0]=0  1 ratio [1..50]=1
 *                   2 attack ms [0.1..500]=50  3 release ms [10..5000]=500
 *                   4 gainmakeup dB [-3..30]=0 5b usesidechain=false (stored;
 *                   this interface has no sidechain bus, so it cannot act)
 *                   6b linked=true (one gain from the louder channel)
 *  PitchShift       0 pitch [0.5..2]=1  1* fftsize [256..4096]=1024 (snapped
 *                   to a power of two, read-back shows the snapped value;
 *                   grain length of the time-domain shifter, ~fftsize/2
 *                   latency)  2* overlap [1..32]=4 (crossfade density)
 *                   3* maxchannels [0..2]=0 (stored; processing follows the
 *                   channel count given to process())
 *  Fader            0 gain dB [-80..10]=0   1 overallgain dB (read-only,
 *                   mirrors gain; setting it is ignored)
 *  Tremolo          0 frequency Hz [0.1..20]=5  1 depth [0..1]=1
 *                   2 shape [0..1]=0 (0 sine -> 1 triangle)  3 skew [0..1]=0.5
 *                   4 duty [0..1]=0.5  5 square [0..1]=0 (blend to square)
 *                   6 phase [0..1]=0 (cycles)  7 spread [0..1]=0.5 (R offset
 *                   in half-cycles: R phase += spread*0.5)
 *  Normalize        0 fadetime ms [100..20000]=5000  1 threshold [0..1]=0.1
 *                   2 maxamp [1..100000]=20 (max amplification factor)
 *  Limiter          0 releasetime ms [1..1000]=10  1 ceiling dB [-12..0]=0
 *                   2 maximizergain dB [0..24]=0   3* mode [0..1]=0
 *                   (0 sample-peak, 1 inter-sample peak estimate)
 *  Delay            0 ch0 ms [0..10000]=0  1 ch1 ms [0..10000]=0
 *                   16 maxdelay ms [0..10000]=10 (FMOD index; channel delays
 *                   are capped at maxdelay in processing. NOTE the spec
 *                   token order in tga_fx.h is ch0:ch1:maxdelay -- the
 *                   integrator maps token 3 to index 16, as it did for FMOD.
 *                   Indices 2..15 (ch2..ch15) are stored/clamped but unused:
 *                   this interface processes at most 2 channels)
 *  ItEcho           0 wetdrymix [0..1]=1 (1 = all wet)  1 feedback [0..1]=0
 *                   2 leftdelay ms [1..5000]=500  3 rightdelay ms [1..5000]=500
 *                   4 pandelay [0..1]=0 (cross-feed between channels)
 *  Oscillator       0* type [0..5]=0 (0 sine 1 square 2 sawup 3 sawdown
 *                   4 triangle 5 noise)  1 rate Hz [1..22000]=440
 *                   Generator: REPLACES the input, amplitude 1.0.
 *  ThreeEq          0 lowgain dB [-80..10]=0  1 midgain  2 highgain
 *                   3 lowcrossover Hz [10..22000]=400
 *                   4 highcrossover Hz [10..22000]=4000
 *                   5* crossoverslope [0..2]=0 (0=12, 1=24, 2=48 dB/oct)
 *  ItLowpass        0 cutoff Hz [1..22000]=5000  1 resonance [0..10]=1
 *                   (resonance is the biquad Q, clamped to <=10 and the
 *                   coefficients are smoothed per sample, so moving it
 *                   cannot reproduce FMOD's deprecated-filter blow-up)
 *  LowpassSimple    0 cutoff Hz [10..22000]=5000   (one-pole, 6 dB/oct)
 *  HighpassSimple   0 cutoff Hz [10..22000]=5000   (one-pole, 6 dB/oct)
 *  ParamEq          0 center Hz [20..22000]=8000  1 bandwidth octaves
 *                   [0.2..5]=1  2 gain dB [-30..30]=0
 *  ConvolutionReverb 0 IR (set_param_data only)  1 wet dB [-80..10]=0
 *                   2 dry dB [-80..10]=0  3b linked=false
 *                   IR FORMAT: the same blob FMOD was fed by tga_mikser.h --
 *                   int16 channel count (1 or 2) followed by interleaved
 *                   PCM16 samples. A blob whose first int16 is not 1/2 is
 *                   accepted as plain mono PCM16 (documented ambiguity: a
 *                   plain mono IR starting with sample value 1 or 2 would
 *                   be read as the header form; use the header form).
 *                   linked=true: outL=inL*irL, outR=inR*irR.
 *                   linked=false: the mono mix (L+R)/2 is convolved with
 *                   each IR channel. Mono IR applies to both channels.
 *                   IR longer than 8 s is truncated. Latency is one
 *                   512-sample block (uniform partitioned FFT, overlap-
 *                   save, so cost grows linearly with IR length); the dry
 *                   path is delayed by the same
 *                   amount so wet/dry stay aligned (no comb). With no IR
 *                   set, dry passes with zero latency and wet is silent.
 *
 * CLICK SAFETY (the "sem picote" rule): continuous parameters are smoothed
 * per sample with a ~7 ms one-pole (frequency-like parameters in the log
 * domain) and filter coefficients follow the smoothed values, so changing
 * gain/mix/cutoff mid-stream ramps instead of stepping. Parameters set
 * before the first process() (or after reset()) snap instantly, so an
 * effect configured before play does not fade in.
 *
 * REAL-TIME: process() allocates nothing and takes no locks; all buffers
 * are sized in create()/set_param_data(). set_param* is NOT thread-safe
 * against a concurrent process() on the same instance (same contract as
 * calling FMOD DSP setters from the game thread while the mixer runs --
 * synchronise externally if that ever changes).
 *
 * TAIL: reverb/echo/itecho/convolution keep generating output from zero
 * input until their state decays. reset() clears all state and phases,
 * keeps parameters and the convolution IR, and re-arms parameter snapping.
 * NaN/Inf input samples are replaced by 0 so one bad sample cannot poison
 * a feedback state forever.
 */

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace hsfx {

enum class FxType {
	Unknown, SfxReverb, Echo, MultibandEq, Chorus, Flange, Distortion,
	Compressor, PitchShift, Fader, Tremolo, Normalize, Limiter, Delay,
	ItEcho, Oscillator, ThreeEq, ItLowpass, LowpassSimple, HighpassSimple,
	ParamEq, ConvolutionReverb
};

/* Parameter indices (FMOD order -- see table above). */
enum : int {
	HSFX_REVERB_DECAYTIME = 0, HSFX_REVERB_EARLYDELAY = 1, HSFX_REVERB_LATEDELAY = 2,
	HSFX_REVERB_HFREFERENCE = 3, HSFX_REVERB_HFDECAYRATIO = 4, HSFX_REVERB_DIFFUSION = 5,
	HSFX_REVERB_DENSITY = 6, HSFX_REVERB_LOWSHELFFREQUENCY = 7, HSFX_REVERB_LOWSHELFGAIN = 8,
	HSFX_REVERB_HIGHCUT = 9, HSFX_REVERB_EARLYLATEMIX = 10, HSFX_REVERB_WETLEVEL = 11,
	HSFX_REVERB_DRYLEVEL = 12,
	HSFX_REVERB_ROOMSIZE = 13, HSFX_REVERB_PREDELAY = 14,
	HSFX_REVERB_EARLYLEVEL = 15, HSFX_REVERB_LATELEVEL = 16,
	HSFX_REVERB_LOWDECAYRATIO = 17, HSFX_REVERB_AIRABSORPTION = 18,
	HSFX_REVERB_MODULATIONRATE = 19, HSFX_REVERB_MODULATIONDEPTH = 20,
	HSFX_REVERB_STEREOWIDTH = 21, HSFX_REVERB_WALLABSORPTION = 22,

	HSFX_ECHO_DELAY = 0, HSFX_ECHO_FEEDBACK = 1, HSFX_ECHO_DRYLEVEL = 2,
	HSFX_ECHO_WETLEVEL = 3, HSFX_ECHO_DELAYCHANGEMODE = 4,

	/* Multiband: HSFX_MB(band, field), band 0..4, field 0 filter 1 freq 2 Q 3 gain. */
	HSFX_MB_A_FILTER = 0, HSFX_MB_A_FREQUENCY = 1, HSFX_MB_A_Q = 2, HSFX_MB_A_GAIN = 3,

	HSFX_CHORUS_MIX = 0, HSFX_CHORUS_RATE = 1, HSFX_CHORUS_DEPTH = 2,
	HSFX_FLANGE_MIX = 0, HSFX_FLANGE_DEPTH = 1, HSFX_FLANGE_RATE = 2,
	HSFX_DISTORTION_LEVEL = 0,

	HSFX_COMP_THRESHOLD = 0, HSFX_COMP_RATIO = 1, HSFX_COMP_ATTACK = 2,
	HSFX_COMP_RELEASE = 3, HSFX_COMP_GAINMAKEUP = 4, HSFX_COMP_USESIDECHAIN = 5,
	HSFX_COMP_LINKED = 6,

	HSFX_PITCHSHIFT_PITCH = 0, HSFX_PITCHSHIFT_FFTSIZE = 1,
	HSFX_PITCHSHIFT_OVERLAP = 2, HSFX_PITCHSHIFT_MAXCHANNELS = 3,

	HSFX_FADER_GAIN = 0, HSFX_FADER_OVERALLGAIN = 1,

	HSFX_TREMOLO_FREQUENCY = 0, HSFX_TREMOLO_DEPTH = 1, HSFX_TREMOLO_SHAPE = 2,
	HSFX_TREMOLO_SKEW = 3, HSFX_TREMOLO_DUTY = 4, HSFX_TREMOLO_SQUARE = 5,
	HSFX_TREMOLO_PHASE = 6, HSFX_TREMOLO_SPREAD = 7,

	HSFX_NORMALIZE_FADETIME = 0, HSFX_NORMALIZE_THRESHOLD = 1, HSFX_NORMALIZE_MAXAMP = 2,

	HSFX_LIMITER_RELEASETIME = 0, HSFX_LIMITER_CEILING = 1,
	HSFX_LIMITER_MAXIMIZERGAIN = 2, HSFX_LIMITER_MODE = 3,

	HSFX_DELAY_CH0 = 0, HSFX_DELAY_CH1 = 1, HSFX_DELAY_MAXDELAY = 16,

	HSFX_ITECHO_WETDRYMIX = 0, HSFX_ITECHO_FEEDBACK = 1, HSFX_ITECHO_LEFTDELAY = 2,
	HSFX_ITECHO_RIGHTDELAY = 3, HSFX_ITECHO_PANDELAY = 4,

	HSFX_OSCILLATOR_TYPE = 0, HSFX_OSCILLATOR_RATE = 1,

	HSFX_THREE_EQ_LOWGAIN = 0, HSFX_THREE_EQ_MIDGAIN = 1, HSFX_THREE_EQ_HIGHGAIN = 2,
	HSFX_THREE_EQ_LOWCROSSOVER = 3, HSFX_THREE_EQ_HIGHCROSSOVER = 4,
	HSFX_THREE_EQ_CROSSOVERSLOPE = 5,

	HSFX_ITLOWPASS_CUTOFF = 0, HSFX_ITLOWPASS_RESONANCE = 1,
	HSFX_LOWPASS_SIMPLE_CUTOFF = 0, HSFX_HIGHPASS_SIMPLE_CUTOFF = 0,
	HSFX_PARAMEQ_CENTER = 0, HSFX_PARAMEQ_BANDWIDTH = 1, HSFX_PARAMEQ_GAIN = 2,

	HSFX_CONV_IR = 0, HSFX_CONV_WET = 1, HSFX_CONV_DRY = 2, HSFX_CONV_LINKED = 3
};
constexpr int HSFX_MB(int band, int field) { return band * 4 + field; }

namespace detail {

constexpr float kPi = 3.14159265358979323846f;
inline float clampf(float v, float lo, float hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}
inline float db_to_lin(float db) {
	if (db <= -80.0f) return 0.0f; /* -80 dB is "silent" in every caller */
	return std::pow(10.0f, db / 20.0f);
}
inline float sanitize(float x) { return std::isfinite(x) ? x : 0.0f; }
inline float flush_denormal(float x) { return (x > -1e-18f && x < 1e-18f) ? 0.0f : x; }

/* Circular delay line with cubic (Catmull-Rom) fractional reads. */
struct DelayLine {
	std::vector<float> buf;
	int mask = 0; /* size is a power of two */
	int w = 0;
	void init(int min_size) {
		int n = 16;
		while (n < min_size) n <<= 1;
		buf.assign((size_t)n, 0.0f);
		mask = n - 1;
		w = 0;
	}
	void clear() { std::fill(buf.begin(), buf.end(), 0.0f); w = 0; }
	void write(float x) { buf[(size_t)w] = x; w = (w + 1) & mask; }
	/* Sample `delay` samples ago (delay >= 0). Call after write() for the
	 * current sample to be at delay 0... we define read(d) relative to the
	 * last written sample: read(0) = last written. */
	float read(float delay) const {
		if (buf.empty()) return 0.0f;
		float maxd = (float)mask - 2.0f;
		if (delay > maxd) delay = maxd;
		if (delay < 0.0f) delay = 0.0f;
		int i = (int)std::floor(delay);
		float f = delay - (float)i;
		int base = w - 1 - i;
		float y0 = buf[(size_t)((base + 1) & mask)];
		float y1 = buf[(size_t)(base & mask)];
		float y2 = buf[(size_t)((base - 1) & mask)];
		float y3 = buf[(size_t)((base - 2) & mask)];
		/* Catmull-Rom through y1 (at delay i) towards y2 (delay i+1). */
		float c0 = y1;
		float c1 = 0.5f * (y2 - y0);
		float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
		float c3 = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
		return ((c3 * f + c2) * f + c1) * f + c0;
	}
	float read_int(int delay) const {
		if (buf.empty()) return 0.0f;
		if (delay > mask) delay = mask;
		if (delay < 0) delay = 0;
		return buf[(size_t)((w - 1 - delay) & mask)];
	}
};

/* RBJ biquad, state for 2 channels, coefficients shared. */
struct Biquad {
	float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
	float x1[2] = {0, 0}, x2[2] = {0, 0}, y1[2] = {0, 0}, y2[2] = {0, 0};
	void clear() { x1[0] = x1[1] = x2[0] = x2[1] = y1[0] = y1[1] = y2[0] = y2[1] = 0; }
	void identity() { b0 = 1; b1 = b2 = a1 = a2 = 0; }
	float process(int ch, float x) {
		float y = b0 * x + b1 * x1[ch] + b2 * x2[ch] - a1 * y1[ch] - a2 * y2[ch];
		x2[ch] = x1[ch]; x1[ch] = x;
		y2[ch] = y1[ch]; y1[ch] = flush_denormal(y);
		return y;
	}
};
inline void biquad_coeffs(Biquad& q, int kind, float freq, float Q, float gain_db, float sr) {
	/* kind: 1 LP 2 HP 3 lowshelf 4 highshelf 5 peaking 6 bandpass(0dB peak)
	 * 7 notch 8 allpass */
	freq = clampf(freq, 10.0f, sr * 0.49f);
	Q = clampf(Q, 0.05f, 30.0f);
	float w = 2.0f * kPi * freq / sr;
	float cw = std::cos(w), sw = std::sin(w);
	float alpha = sw / (2.0f * Q);
	float A = std::pow(10.0f, gain_db / 40.0f);
	float b0, b1, b2, a0, a1, a2;
	switch (kind) {
	case 1: b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2;
		a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
	case 2: b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2;
		a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
	case 3: { float t = 2 * std::sqrt(A) * alpha;
		b0 = A * ((A + 1) - (A - 1) * cw + t);
		b1 = 2 * A * ((A - 1) - (A + 1) * cw);
		b2 = A * ((A + 1) - (A - 1) * cw - t);
		a0 = (A + 1) + (A - 1) * cw + t;
		a1 = -2 * ((A - 1) + (A + 1) * cw);
		a2 = (A + 1) + (A - 1) * cw - t; } break;
	case 4: { float t = 2 * std::sqrt(A) * alpha;
		b0 = A * ((A + 1) + (A - 1) * cw + t);
		b1 = -2 * A * ((A - 1) + (A + 1) * cw);
		b2 = A * ((A + 1) + (A - 1) * cw - t);
		a0 = (A + 1) - (A - 1) * cw + t;
		a1 = 2 * ((A - 1) - (A + 1) * cw);
		a2 = (A + 1) - (A - 1) * cw - t; } break;
	case 5: b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
		a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A; break;
	case 6: b0 = alpha; b1 = 0; b2 = -alpha;
		a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
	case 7: b0 = 1; b1 = -2 * cw; b2 = 1;
		a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
	default: b0 = 1 - alpha; b1 = -2 * cw; b2 = 1 + alpha;
		a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha; break;
	}
	q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0; q.a1 = a1 / a0; q.a2 = a2 / a0;
}

/* Iterative radix-2 FFT (forward sign -1, inverse +1 with 1/N scaling). */
inline void fft(std::complex<float>* a, int n, bool inverse) {
	for (int i = 1, j = 0; i < n; i++) {
		int bit = n >> 1;
		for (; j & bit; bit >>= 1) j ^= bit;
		j ^= bit;
		if (i < j) std::swap(a[i], a[j]);
	}
	for (int len = 2; len <= n; len <<= 1) {
		float ang = (inverse ? 2.0f : -2.0f) * kPi / (float)len;
		std::complex<float> wn(std::cos(ang), std::sin(ang));
		for (int i = 0; i < n; i += len) {
			std::complex<float> w(1.0f, 0.0f);
			for (int k = 0; k < len / 2; k++) {
				std::complex<float> u = a[i + k];
				std::complex<float> v = a[i + k + len / 2] * w;
				a[i + k] = u + v;
				a[i + k + len / 2] = u - v;
				w *= wn;
			}
		}
	}
	if (inverse) {
		float s = 1.0f / (float)n;
		for (int i = 0; i < n; i++) a[i] *= s;
	}
}

struct ParamSpec { float def, lo, hi; bool is_int; bool log_smooth; };

} /* namespace detail */

class Fx {
public:
	static std::unique_ptr<Fx> create(FxType t, int sample_rate);
	void set_param(int index, float value);
	float get_param(int index) const;
	void set_param_int(int index, int value) { set_param(index, (float)value); }
	void set_param_bool(int index, bool v) { set_param(index, v ? 1.0f : 0.0f); }
	void set_param_data(int index, const void* data, size_t bytes);
	void process(float* interleaved, int frames, int channels);
	void reset();
	FxType type() const { return type_; }
	int sample_rate() const { return sr_; }

private:
	using Biquad = detail::Biquad;
	using DelayLine = detail::DelayLine;
	using ParamSpec = detail::ParamSpec;

	Fx(FxType t, int sr);
	static const ParamSpec* specs(FxType t, int& count);
	const ParamSpec* spec_for(int index) const;
	void init_state();
	void update_smoothed();
	float p(int i) const { return smooth_[(size_t)i]; }        /* smoothed */
	float pt(int i) const { return target_[(size_t)i]; }       /* target */

	FxType type_;
	int sr_;
	bool started_ = false;
	float smooth_alpha_ = 0.0f;
	std::vector<float> target_, smooth_;

	/* --- generic per-effect state (only the active type's is touched) --- */
	DelayLine line_[2];        /* echo / itecho / delay / chorus / flange / pitch */
	DelayLine line_b_[2];      /* reserved second line (cleared on reset) */
	double lfo_phase_ = 0.0;   /* chorus/flange/tremolo/oscillator */
	uint32_t rng_ = 0x9E3779B9u;
	float env_[2] = {0, 0};    /* compressor / limiter / normalize */
	float gain_state_[2] = {1, 1};
	float prev_in_[2] = {0, 0};
	/* echo delay-change fade */
	float echo_fade_from_ms_ = -1.0f;
	int echo_fade_pos_ = 0, echo_fade_len_ = 1;
	float echo_last_delay_ms_ = -1.0f;
	/* pitch shifter */
	double pitch_phase_ = 0.0;
	/* filters */
	Biquad mb_[5][4];
	int mb_stages_[5] = {0, 0, 0, 0, 0};
	float mb_last_[5][4] = {};
	Biquad eq_[8];             /* three_eq shelves (low 0-3, high 4-7) */
	float eq_last_[4] = {-1, -1, -1, -1};
	Biquad single_[2];         /* parameq / itlowpass / reverb shelf+highcut */
	float single_last_[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
	float onepole_state_[2] = {0, 0};
	/* reverb */
	struct Comb { std::vector<float> buf; int idx = 0; float store = 0; float low_state = 0; };
	struct Allpass { std::vector<float> buf; int idx = 0; };
	Comb combs_[2][8];
	Allpass allpasses_[2][4];
	DelayLine predelay_[2];
	float dc_x_[2] = {0, 0}, dc_y_[2] = {0, 0};
	float comb_len_sec_[8] = {0};
	int comb_base_len_[2][8] = {};
	int allpass_base_len_[2][4] = {};
	double rev_mod_phase_ = 0.0;
	float rev_g_[8] = {0}, rev_damp_ = 0.0f;
	float rev_cache_key_[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
	/* convolution */
	static constexpr int kConvBlock = 512;
	int ir_channels_ = 0;
	int ir_frames_ = 0;
	int conv_partitions_ = 0;
	/* Partitioned convolution: IR split into kConvBlock chunks, each
	 * stored as a half-spectrum (513 bins of a 1024 FFT); fdl_ is the
	 * frequency-domain delay line of past input-block spectra. */
	std::vector<std::complex<float>> ir_spec_[2], fdl_[2], fft_work_[2];
	std::vector<float> conv_in_[2], conv_out_[2], dry_ring_[2];
	float conv_prev_[2][kConvBlock] = {};
	int conv_in_fill_ = 0, conv_out_pos_ = 0, conv_out_avail_ = 0, dry_ring_pos_ = 0;
	int fdl_head_ = 0;
	void conv_run_block(int channels);
	void conv_clear_state();

	/* per-type process helpers */
	void process_reverb(float* io, int frames, int ch);
	float read_reverb_line(const std::vector<float>& buf, int write_idx, float delay) const;
	void process_echo(float* io, int frames, int ch, bool it);
	void process_modulated(float* io, int frames, int ch, bool flange);
	void process_pitch(float* io, int frames, int ch);
	void process_dynamics(float* io, int frames, int ch);
	void process_filters(float* io, int frames, int ch);
	void process_convolution(float* io, int frames, int ch);
};

namespace detail {

inline const ParamSpec* fx_specs(FxType t, int& count) {
	using S = ParamSpec;
	static const S reverb[] = {
		{1500,100,20000,false,true},{7,0,300,false,false},{11,0,100,false,false},
		{5000,20,20000,false,true},{50,10,100,false,false},{100,10,100,false,false},
		{100,10,100,false,false},{250,20,1000,false,true},{0,-36,12,false,false},
		{20000,20,20000,false,true},{50,0,100,false,false},{-6,-80,20,false,false},
		{0,-80,20,false,false},
		{100,10,300,false,true},{0,0,500,false,false},
		{0,-60,12,false,false},{0,-60,12,false,false},
		{100,10,200,false,true},{0,0,100,false,false},
		{0,0,5,false,false},{0,0,100,false,false},
		{100,0,200,false,false},{50,0,100,false,false}};
	static const S echo[] = {
		{500,10,5000,false,true},{50,0,100,false,false},{0,-80,10,false,false},
		{0,-80,10,false,false},{0,0,2,true,false}};
	static const S chorus[] = {
		{50,0,100,false,false},{0.8f,0,20,false,false},{0.03f,0,1,false,false}};
	static const S flange[] = {
		{50,0,100,false,false},{0.01f,0,1,false,false},{0.1f,0,20,false,false}};
	static const S distortion[] = {{0.5f,0,1,false,false}};
	static const S compressor[] = {
		{0,-60,0,false,false},{1,1,50,false,true},{50,0.1f,500,false,true},
		{500,10,5000,false,true},{0,-3,30,false,false},{0,0,1,true,false},
		{1,0,1,true,false}};
	static const S pitchshift[] = {
		{1,0.5f,2,false,true},{1024,256,4096,true,false},{4,1,32,true,false},
		{0,0,2,true,false}};
	static const S fader[] = {{0,-80,10,false,false},{0,-80,10,false,false}};
	static const S tremolo[] = {
		{5,0.1f,20,false,true},{1,0,1,false,false},{0,0,1,false,false},
		{0.5f,0,1,false,false},{0.5f,0,1,false,false},{0,0,1,false,false},
		{0,0,1,false,false},{0.5f,0,1,false,false}};
	static const S normalize[] = {
		{5000,100,20000,false,true},{0.1f,0,1,false,false},
		{20,1,100000,false,true}};
	static const S limiter[] = {
		{10,1,1000,false,true},{0,-12,0,false,false},{0,0,24,false,false},
		{0,0,1,true,false}};
	static const S delay[17] = {
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{0,0,10000,false,false},
		{10,0,10000,false,false}};
	static const S itecho[] = {
		{1,0,1,false,false},{0,0,1,false,false},{500,1,5000,false,true},
		{500,1,5000,false,true},{0,0,1,false,false}};
	static const S oscillator[] = {{0,0,5,true,false},{440,1,22000,false,true}};
	static const S three_eq[] = {
		{0,-80,10,false,false},{0,-80,10,false,false},{0,-80,10,false,false},
		{400,10,22000,false,true},{4000,10,22000,false,true},{0,0,2,true,false}};
	static const S itlowpass[] = {
		{5000,1,22000,false,true},{1,0,10,false,false}};
	static const S simple[] = {{5000,10,22000,false,true}};
	static const S parameq[] = {
		{8000,20,22000,false,true},{1,0.2f,5,false,true},{0,-30,30,false,false}};
	static const S convolution[] = {
		{0,0,0,true,false},{0,-80,10,false,false},{0,-80,10,false,false},
		{0,0,1,true,false}};
	static const S multiband[20] = {
		{0,0,14,true,false},{8000,20,22000,false,true},{0.707f,0.1f,10,false,true},{0,-30,30,false,false},
		{0,0,14,true,false},{8000,20,22000,false,true},{0.707f,0.1f,10,false,true},{0,-30,30,false,false},
		{0,0,14,true,false},{8000,20,22000,false,true},{0.707f,0.1f,10,false,true},{0,-30,30,false,false},
		{0,0,14,true,false},{8000,20,22000,false,true},{0.707f,0.1f,10,false,true},{0,-30,30,false,false},
		{0,0,14,true,false},{8000,20,22000,false,true},{0.707f,0.1f,10,false,true},{0,-30,30,false,false}};
	switch (t) {
	case FxType::SfxReverb: count = 23; return reverb;
	case FxType::Echo: count = 5; return echo;
	case FxType::MultibandEq: count = 20; return multiband;
	case FxType::Chorus: count = 3; return chorus;
	case FxType::Flange: count = 3; return flange;
	case FxType::Distortion: count = 1; return distortion;
	case FxType::Compressor: count = 7; return compressor;
	case FxType::PitchShift: count = 4; return pitchshift;
	case FxType::Fader: count = 2; return fader;
	case FxType::Tremolo: count = 8; return tremolo;
	case FxType::Normalize: count = 3; return normalize;
	case FxType::Limiter: count = 4; return limiter;
	case FxType::Delay: count = 17; return delay;
	case FxType::ItEcho: count = 5; return itecho;
	case FxType::Oscillator: count = 2; return oscillator;
	case FxType::ThreeEq: count = 6; return three_eq;
	case FxType::ItLowpass: count = 2; return itlowpass;
	case FxType::LowpassSimple: case FxType::HighpassSimple:
		count = 1; return simple;
	case FxType::ParamEq: count = 3; return parameq;
	case FxType::ConvolutionReverb: count = 4; return convolution;
	default: count = 0; return nullptr;
	}
}

} /* namespace detail */

inline const Fx::ParamSpec* Fx::specs(FxType t, int& count) {
	return detail::fx_specs(t, count);
}
inline const Fx::ParamSpec* Fx::spec_for(int index) const {
	int n = 0;
	const ParamSpec* s = specs(type_, n);
	if (!s || index < 0 || index >= n) return nullptr;
	return &s[index];
}

inline std::unique_ptr<Fx> Fx::create(FxType t, int sample_rate) {
	if (t == FxType::Unknown) return nullptr;
	if (sample_rate < 4000 || sample_rate > 384000) return nullptr;
	return std::unique_ptr<Fx>(new Fx(t, sample_rate));
}

inline Fx::Fx(FxType t, int sr) : type_(t), sr_(sr) {
	int n = 0;
	const ParamSpec* s = specs(t, n);
	target_.assign((size_t)std::max(n, 1), 0.0f);
	for (int i = 0; i < n; i++) target_[(size_t)i] = s[i].def;
	smooth_ = target_;
	smooth_alpha_ = 1.0f - std::exp(-1.0f / (0.007f * (float)sr_));
	init_state();
}

inline void Fx::init_state() {
	const int sr = sr_;
	switch (type_) {
	case FxType::Echo: case FxType::ItEcho:
		for (int c = 0; c < 2; c++) line_[c].init(sr * 5 + 64);
		break;
	case FxType::Delay:
		for (int c = 0; c < 2; c++) line_[c].init(sr * 10 + 64);
		break;
	case FxType::Chorus: case FxType::Flange:
		for (int c = 0; c < 2; c++) line_[c].init(sr / 10 + 64);
		break;
	case FxType::PitchShift:
		for (int c = 0; c < 2; c++) line_[c].init(16384);
		break;
	case FxType::SfxReverb: {
		/* Freeverb comb lengths (samples at 44100), allpass lengths. */
		static const int comb_base[8] = {1116,1188,1277,1356,1422,1491,1557,1617};
		static const int ap_base[4] = {556,441,341,225};
		float scale = (float)sr / 44100.0f;
		for (int c = 0; c < 2; c++) {
			for (int i = 0; i < 8; i++) {
				int len = (int)std::lround(comb_base[i] * scale) + (c ? 23 : 0);
				comb_base_len_[c][i] = len;
				/* Room size up to 300% plus modulation headroom.
				   The write index walks the whole capacity and the
				   read delay is fractional, so changing room size
				   never reallocates or jumps the write pointer. */
				int capacity = len * 3 + (int)std::lround(0.001f * (float)sr) + 8;
				combs_[c][i].buf.assign((size_t)capacity, 0.0f);
				combs_[c][i].idx = 0; combs_[c][i].store = 0;
				combs_[c][i].low_state = 0;
				if (c == 0) comb_len_sec_[i] = (float)len / (float)sr;
			}
			for (int i = 0; i < 4; i++) {
				int len = (int)std::lround(ap_base[i] * scale) + (c ? 23 : 0);
				allpass_base_len_[c][i] = len;
				int capacity = len * 3 + (int)std::lround(0.001f * (float)sr) + 8;
				allpasses_[c][i].buf.assign((size_t)capacity, 0.0f);
				allpasses_[c][i].idx = 0;
			}
			/* Early taps at room 300%: 300ms*3.07*3 + spread,
			   plus 500ms predelay; late feed needs less. */
			predelay_[c].init((int)std::lround(3.4f * (float)sr) + 64);
		}
		break;
	}
	case FxType::ConvolutionReverb:
		for (int c = 0; c < 2; c++) {
			conv_in_[c].assign(kConvBlock, 0.0f);
			dry_ring_[c].assign(kConvBlock, 0.0f);
		}
		break;
	default: break;
	}
}

inline void Fx::set_param(int index, float value) {
	const ParamSpec* s = spec_for(index);
	if (!s || !std::isfinite(value)) return;
	if (type_ == FxType::Fader && index == HSFX_FADER_OVERALLGAIN) return;
	if (type_ == FxType::ConvolutionReverb && index == HSFX_CONV_IR) return;
	float v = value;
	/* tga_fx.h rule: a non-positive multiband Q means Butterworth. */
	if (type_ == FxType::MultibandEq && (index % 4) == 2 && !(v > 0.0f))
		v = 0.707f;
	v = detail::clampf(v, s->lo, s->hi);
	if (s->is_int) v = std::round(v);
	if (type_ == FxType::PitchShift && index == HSFX_PITCHSHIFT_FFTSIZE) {
		int n = 256;
		while (n < (int)v && n < 4096) n <<= 1;
		/* nearest power of two */
		if (n > 256 && (int)v - n / 2 < n - (int)v) n /= 2;
		v = (float)n;
	}
	target_[(size_t)index] = v;
	if (!started_ || s->is_int) smooth_[(size_t)index] = v;
}

inline float Fx::get_param(int index) const {
	if (type_ == FxType::Fader && index == HSFX_FADER_OVERALLGAIN)
		return target_[HSFX_FADER_GAIN];
	if (type_ == FxType::ConvolutionReverb && index == HSFX_CONV_IR)
		return (float)ir_frames_;
	if (!spec_for(index)) return 0.0f;
	return target_[(size_t)index];
}

inline void Fx::reset() {
	started_ = false;
	smooth_ = target_;
	lfo_phase_ = 0.0;
	pitch_phase_ = 0.0;
	rng_ = 0x9E3779B9u;
	env_[0] = env_[1] = 0.0f;
	gain_state_[0] = gain_state_[1] = 1.0f;
	prev_in_[0] = prev_in_[1] = 0.0f;
	onepole_state_[0] = onepole_state_[1] = 0.0f;
	rev_mod_phase_ = 0.0;
	rev_cache_key_[0] = rev_cache_key_[1] = -1e30f;
	rev_cache_key_[2] = rev_cache_key_[3] = -1e30f;
	dc_x_[0] = dc_x_[1] = dc_y_[0] = dc_y_[1] = 0.0f;
	echo_fade_from_ms_ = -1.0f;
	echo_last_delay_ms_ = -1.0f;
	for (int c = 0; c < 2; c++) {
		if (!line_[c].buf.empty()) line_[c].clear();
		if (!line_b_[c].buf.empty()) line_b_[c].clear();
		if (!predelay_[c].buf.empty()) predelay_[c].clear();
		for (int i = 0; i < 8; i++) {
			std::fill(combs_[c][i].buf.begin(), combs_[c][i].buf.end(), 0.0f);
			combs_[c][i].idx = 0; combs_[c][i].store = 0;
			combs_[c][i].low_state = 0;
		}
		for (int i = 0; i < 4; i++) {
			std::fill(allpasses_[c][i].buf.begin(), allpasses_[c][i].buf.end(), 0.0f);
			allpasses_[c][i].idx = 0;
		}
	}
	for (int b = 0; b < 5; b++)
		for (int s = 0; s < 4; s++) { mb_[b][s].clear(); mb_last_[b][s] = -1e30f; }
	for (int i = 0; i < 8; i++) eq_[i].clear();
	eq_last_[0] = eq_last_[1] = eq_last_[2] = eq_last_[3] = -1e30f;
	single_[0].clear(); single_[1].clear();
	single_last_[0] = single_last_[1] = single_last_[2] = single_last_[3] = -1e30f;
	conv_clear_state();
}

inline void Fx::update_smoothed() {
	int n = 0;
	const ParamSpec* s = specs(type_, n);
	for (int i = 0; i < n; i++) {
		float t = target_[(size_t)i];
		float& cur = smooth_[(size_t)i];
		if (cur == t) continue;
		if (s[i].log_smooth && cur > 0.0f && t > 0.0f) {
			cur *= std::exp(smooth_alpha_ * std::log(t / cur));
			if (std::fabs(std::log(t / cur)) < 1e-5f) cur = t;
		} else {
			cur += smooth_alpha_ * (t - cur);
			if (std::fabs(t - cur) < 1e-7f) cur = t;
		}
	}
}

inline void Fx::process(float* io, int frames, int channels) {
	if (!io || frames <= 0 || (channels != 1 && channels != 2)) return;
	switch (type_) {
	case FxType::SfxReverb: process_reverb(io, frames, channels); break;
	case FxType::Echo: process_echo(io, frames, channels, false); break;
	case FxType::ItEcho: process_echo(io, frames, channels, true); break;
	case FxType::Chorus: process_modulated(io, frames, channels, false); break;
	case FxType::Flange: process_modulated(io, frames, channels, true); break;
	case FxType::PitchShift: process_pitch(io, frames, channels); break;
	case FxType::Compressor: case FxType::Limiter: case FxType::Normalize:
		process_dynamics(io, frames, channels); break;
	case FxType::MultibandEq: case FxType::ThreeEq: case FxType::ParamEq:
	case FxType::ItLowpass: case FxType::LowpassSimple: case FxType::HighpassSimple:
		process_filters(io, frames, channels); break;
	case FxType::ConvolutionReverb: process_convolution(io, frames, channels); break;
	case FxType::Delay: {
		for (int f = 0; f < frames; f++) {
			update_smoothed();
			float maxd = p(HSFX_DELAY_MAXDELAY);
			for (int c = 0; c < channels; c++) {
				float x = detail::sanitize(io[f * channels + c]);
				line_[c].write(x);
				float dms = std::min(p(c == 0 ? HSFX_DELAY_CH0 : HSFX_DELAY_CH1), maxd);
				io[f * channels + c] = line_[c].read(dms * 0.001f * (float)sr_);
			}
		}
		break;
	}
	case FxType::Fader: {
		for (int f = 0; f < frames; f++) {
			update_smoothed();
			float g = detail::db_to_lin(p(HSFX_FADER_GAIN));
			for (int c = 0; c < channels; c++)
				io[f * channels + c] = detail::sanitize(io[f * channels + c]) * g;
		}
		break;
	}
	case FxType::Distortion: {
		for (int f = 0; f < frames; f++) {
			update_smoothed();
			float level = p(HSFX_DISTORTION_LEVEL);
			float drive = 0.8f + level * level * 60.0f;
			/* norm: small-signal gain ~0.96 at level 0, output bounded
			 * near +-0.81 at full drive. */
			float norm = 0.8f / std::tanh(std::min(drive, 2.5f));
			for (int c = 0; c < channels; c++) {
				float x = detail::sanitize(io[f * channels + c]);
				io[f * channels + c] = std::tanh(x * drive) * norm;
			}
		}
		break;
	}
	case FxType::Tremolo: {
		for (int f = 0; f < frames; f++) {
			update_smoothed();
			float freq = p(HSFX_TREMOLO_FREQUENCY), depth = p(HSFX_TREMOLO_DEPTH);
			float shape = p(HSFX_TREMOLO_SHAPE), skew = p(HSFX_TREMOLO_SKEW);
			float duty = p(HSFX_TREMOLO_DUTY), square = p(HSFX_TREMOLO_SQUARE);
			float phase0 = p(HSFX_TREMOLO_PHASE), spread = p(HSFX_TREMOLO_SPREAD);
			for (int c = 0; c < channels; c++) {
				double ph = lfo_phase_ + phase0 + (c ? spread * 0.5 : 0.0);
				ph -= std::floor(ph);
				/* skew warps where the peak sits; duty warps the balance. */
				double warp = ph;
				double pivot = 0.15 + 0.7 * duty;
				warp = (ph < pivot) ? (ph / pivot) * 0.5
				                    : 0.5 + (ph - pivot) / (1.0 - pivot) * 0.5;
				double tri = warp < 0.5 ? (warp * 4.0 - 1.0) : (3.0 - warp * 4.0);
				double sine = std::sin(2.0 * detail::kPi * (warp - 0.25));
				double lfo = sine + (tri - sine) * shape;
				double sq = (warp < 0.5 + (skew - 0.5) * 0.8) ? 1.0 : -1.0;
				lfo += (sq - lfo) * square;
				float g = 1.0f - depth + depth * (0.5f + 0.5f * (float)lfo);
				io[f * channels + c] = detail::sanitize(io[f * channels + c]) * g;
			}
			lfo_phase_ += (double)freq / (double)sr_;
			if (lfo_phase_ >= 1.0) lfo_phase_ -= std::floor(lfo_phase_);
		}
		break;
	}
	case FxType::Oscillator: {
		int otype = (int)pt(HSFX_OSCILLATOR_TYPE);
		for (int f = 0; f < frames; f++) {
			update_smoothed();
			float rate = p(HSFX_OSCILLATOR_RATE);
			double ph = lfo_phase_;
			float y = 0.0f;
			double dt = (double)rate / (double)sr_;
			auto polyblep = [&](double t) {
				if (t < dt) { t /= dt; return t + t - t * t - 1.0; }
				if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
				return 0.0;
			};
			switch (otype) {
			case 0: y = (float)std::sin(2.0 * detail::kPi * ph); break;
			case 1: y = (float)((ph < 0.5 ? 1.0 : -1.0)
				+ polyblep(ph) - polyblep(std::fmod(ph + 0.5, 1.0))); break;
			case 2: y = (float)(2.0 * ph - 1.0 - polyblep(ph)); break;
			case 3: y = (float)(1.0 - 2.0 * ph + polyblep(ph)); break;
			case 4: y = (float)(ph < 0.5 ? (4.0 * ph - 1.0) : (3.0 - 4.0 * ph)); break;
			default: {
				rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
				y = (float)((rng_ >> 8) & 0xFFFF) / 32768.0f - 1.0f;
			} break;
			}
			for (int c = 0; c < channels; c++) io[f * channels + c] = y;
			lfo_phase_ += dt;
			if (lfo_phase_ >= 1.0) lfo_phase_ -= std::floor(lfo_phase_);
		}
		break;
	}
	default: break;
	}
	started_ = true;
}

/* ---------------- echo / itecho ---------------- */
inline void Fx::process_echo(float* io, int frames, int channels, bool it) {
	for (int f = 0; f < frames; f++) {
		update_smoothed();
		float in[2] = {0, 0}, wet[2] = {0, 0};
		for (int c = 0; c < channels; c++)
			in[c] = detail::sanitize(io[f * channels + c]);
		if (!it) {
			float delay_ms = p(HSFX_ECHO_DELAY);
			int mode = (int)pt(HSFX_ECHO_DELAYCHANGEMODE);
			if (mode == 2) delay_ms = pt(HSFX_ECHO_DELAY);
			if (mode == 0) {
				/* Fade between old and new delay taps over 50 ms. */
				if (echo_last_delay_ms_ < 0) echo_last_delay_ms_ = delay_ms;
				if (std::fabs(pt(HSFX_ECHO_DELAY) - echo_last_delay_ms_) > 0.5f
						&& echo_fade_from_ms_ < 0) {
					echo_fade_from_ms_ = echo_last_delay_ms_;
					echo_fade_pos_ = 0;
					echo_fade_len_ = std::max(1, sr_ / 20);
				}
				delay_ms = pt(HSFX_ECHO_DELAY);
			}
			float fb = p(HSFX_ECHO_FEEDBACK) * 0.01f;
			float d = delay_ms * 0.001f * (float)sr_;
			for (int c = 0; c < channels; c++) {
				float tap = line_[c].read(d - 1.0f < 0 ? 0 : d - 1.0f);
				if (echo_fade_from_ms_ >= 0) {
					float old_d = echo_fade_from_ms_ * 0.001f * (float)sr_;
					float old_tap = line_[c].read(old_d - 1.0f < 0 ? 0 : old_d - 1.0f);
					float t = (float)echo_fade_pos_ / (float)echo_fade_len_;
					tap = old_tap + (tap - old_tap) * t;
				}
				wet[c] = tap;
				line_[c].write(detail::flush_denormal(in[c] + tap * fb));
			}
			if (echo_fade_from_ms_ >= 0) {
				if (++echo_fade_pos_ >= echo_fade_len_) {
					echo_fade_from_ms_ = -1.0f;
					echo_last_delay_ms_ = pt(HSFX_ECHO_DELAY);
				}
			} else if (mode == 0) echo_last_delay_ms_ = pt(HSFX_ECHO_DELAY);
			float dry_g = detail::db_to_lin(p(HSFX_ECHO_DRYLEVEL));
			float wet_g = detail::db_to_lin(p(HSFX_ECHO_WETLEVEL));
			for (int c = 0; c < channels; c++)
				io[f * channels + c] = in[c] * dry_g + wet[c] * wet_g;
		} else {
			float mix = p(HSFX_ITECHO_WETDRYMIX);
			float fb = p(HSFX_ITECHO_FEEDBACK);
			float pan = p(HSFX_ITECHO_PANDELAY);
			float dms[2] = {p(HSFX_ITECHO_LEFTDELAY), p(HSFX_ITECHO_RIGHTDELAY)};
			for (int c = 0; c < channels; c++) {
				float d = dms[c] * 0.001f * (float)sr_;
				wet[c] = line_[c].read(d - 1.0f < 0 ? 0 : d - 1.0f);
			}
			for (int c = 0; c < channels; c++) {
				float cross = (channels == 2) ? wet[1 - c] * pan : 0.0f;
				line_[c].write(detail::flush_denormal(
					in[c] + wet[c] * fb * (1.0f - pan) + cross * fb));
				io[f * channels + c] = in[c] * (1.0f - mix) + wet[c] * mix;
			}
		}
	}
}

/* ---------------- chorus / flange ---------------- */
inline void Fx::process_modulated(float* io, int frames, int channels, bool flange) {
	for (int f = 0; f < frames; f++) {
		update_smoothed();
		float mix, depth, rate;
		if (flange) {
			mix = p(HSFX_FLANGE_MIX) * 0.01f;
			depth = p(HSFX_FLANGE_DEPTH);
			rate = p(HSFX_FLANGE_RATE);
		} else {
			mix = p(HSFX_CHORUS_MIX) * 0.01f;
			depth = p(HSFX_CHORUS_DEPTH);
			rate = p(HSFX_CHORUS_RATE);
		}
		for (int c = 0; c < channels; c++) {
			float x = detail::sanitize(io[f * channels + c]);
			line_[c].write(x);
			double ph = lfo_phase_ + (c ? 0.25 : 0.0); /* quadrature R */
			float lfo = (float)std::sin(2.0 * detail::kPi * ph);
			float delay_ms;
			if (flange) {
				float sweep = 0.2f + depth * 6.0f;
				delay_ms = 0.2f + (0.5f + 0.5f * lfo) * sweep;
			} else {
				delay_ms = 14.0f + lfo * (0.5f + depth * 7.0f);
			}
			float wet = line_[c].read(delay_ms * 0.001f * (float)sr_);
			float fb = flange ? 0.35f * mix : 0.0f;
			if (fb != 0.0f) {
				/* write feedback into the line's newest slot */
				line_[c].buf[(size_t)((line_[c].w - 1) & line_[c].mask)] =
					detail::flush_denormal(x + wet * fb);
			}
			io[f * channels + c] = x * (1.0f - 0.5f * mix) + wet * (0.5f * mix);
		}
		lfo_phase_ += (double)rate / (double)sr_;
		if (lfo_phase_ >= 1.0) lfo_phase_ -= std::floor(lfo_phase_);
	}
}

/* ---------------- pitch shift (granular delay-line) ---------------- */
inline void Fx::process_pitch(float* io, int frames, int channels) {
	for (int f = 0; f < frames; f++) {
		update_smoothed();
		float pitch = p(HSFX_PITCHSHIFT_PITCH);
		float grain = pt(HSFX_PITCHSHIFT_FFTSIZE);
		float overlap = pt(HSFX_PITCHSHIFT_OVERLAP);
		/* Two taps whose delay ramps at (1-pitch); Hann crossfade between
		 * taps half a grain apart hides the wrap. Overlap shortens the
		 * effective grain (more, shorter grains). */
		float eff_grain = grain * 8.0f / std::max(1.0f, overlap);
		eff_grain = detail::clampf(eff_grain, 128.0f, 8192.0f);
		pitch_phase_ += (1.0 - (double)pitch);
		double ph = std::fmod(pitch_phase_, (double)eff_grain);
		if (ph < 0) ph += eff_grain;
		for (int c = 0; c < channels; c++) {
			float x = detail::sanitize(io[f * channels + c]);
			line_[c].write(x);
			double d1 = ph;
			double d2 = std::fmod(ph + eff_grain * 0.5, (double)eff_grain);
			float w1 = (float)(0.5 - 0.5 * std::cos(2.0 * detail::kPi * d1 / eff_grain));
			float w2 = 1.0f - w1;
			float y = line_[c].read((float)d1) * w1 + line_[c].read((float)d2) * w2;
			io[f * channels + c] = y;
		}
	}
}

/* ---------------- compressor / limiter / normalize ---------------- */
inline void Fx::process_dynamics(float* io, int frames, int channels) {
	for (int f = 0; f < frames; f++) {
		update_smoothed();
		float in[2] = {0, 0};
		for (int c = 0; c < channels; c++)
			in[c] = detail::sanitize(io[f * channels + c]);
		if (type_ == FxType::Compressor) {
			float thr = p(HSFX_COMP_THRESHOLD), ratio = p(HSFX_COMP_RATIO);
			float atk = 1.0f - std::exp(-1.0f / (p(HSFX_COMP_ATTACK) * 0.001f * sr_));
			float rel = 1.0f - std::exp(-1.0f / (p(HSFX_COMP_RELEASE) * 0.001f * sr_));
			float makeup = detail::db_to_lin(p(HSFX_COMP_GAINMAKEUP));
			bool linked = pt(HSFX_COMP_LINKED) > 0.5f;
			float peak = std::max(std::fabs(in[0]),
				channels == 2 ? std::fabs(in[1]) : 0.0f);
			for (int c = 0; c < channels; c++) {
				float level = linked ? peak : std::fabs(in[c]);
				/* peak envelope: attack/release on the detector */
				float coeff = level > env_[c] ? atk : rel;
				env_[c] += coeff * (level - env_[c]);
				float env_db = 20.0f * std::log10(std::max(env_[c], 1e-9f));
				float over = env_db - thr;
				/* 6 dB soft knee */
				float gr_db;
				if (over <= -3.0f) gr_db = 0.0f;
				else if (over >= 3.0f) gr_db = over * (1.0f / ratio - 1.0f);
				else {
					float t = over + 3.0f;
					gr_db = (1.0f / ratio - 1.0f) * t * t / 12.0f;
				}
				float g = std::pow(10.0f, gr_db / 20.0f) * makeup;
				io[f * channels + c] = in[c] * g;
			}
		} else if (type_ == FxType::Limiter) {
			float ceiling = detail::db_to_lin(p(HSFX_LIMITER_CEILING));
			float drive = detail::db_to_lin(p(HSFX_LIMITER_MAXIMIZERGAIN));
			float rel = 1.0f - std::exp(-1.0f / (p(HSFX_LIMITER_RELEASETIME) * 0.001f * sr_));
			int mode = (int)pt(HSFX_LIMITER_MODE);
			float driven[2] = {in[0] * drive, in[1] * drive};
			float peak = std::max(std::fabs(driven[0]),
				channels == 2 ? std::fabs(driven[1]) : 0.0f);
			if (mode == 1) {
				/* inter-sample peak estimate from the previous sample */
				for (int c = 0; c < channels; c++) {
					float mid = 0.5f * (prev_in_[c] + driven[c])
						+ 0.125f * (driven[c] - prev_in_[c]);
					peak = std::max(peak, std::fabs(mid));
				}
			}
			/* instant attack, smoothed release: gain never lets the
			 * current sample past the ceiling (final clamp is a belt
			 * over the braces, reached only on numerical edge cases) */
			float target_g = peak > ceiling ? ceiling / peak : 1.0f;
			if (target_g < gain_state_[0]) gain_state_[0] = target_g;
			else gain_state_[0] += rel * (target_g - gain_state_[0]);
			for (int c = 0; c < channels; c++) {
				float y = driven[c] * gain_state_[0];
				io[f * channels + c] = detail::clampf(y, -ceiling, ceiling);
				prev_in_[c] = driven[c];
			}
		} else { /* Normalize */
			float fade = p(HSFX_NORMALIZE_FADETIME);
			float thr = p(HSFX_NORMALIZE_THRESHOLD);
			float maxamp = p(HSFX_NORMALIZE_MAXAMP);
			float peak = std::max(std::fabs(in[0]),
				channels == 2 ? std::fabs(in[1]) : 0.0f);
			float decay = std::exp(-1.0f / (fade * 0.001f * (float)sr_));
			env_[0] = std::max(peak, env_[0] * decay);
			float target_g = 1.0f;
			if (env_[0] > thr && env_[0] > 1e-9f)
				target_g = detail::clampf(1.0f / env_[0], 1.0f, maxamp);
			/* gain moves with the fade time so it does not pump per cycle */
			float coeff = 1.0f - std::exp(-1.0f / (fade * 0.001f * (float)sr_));
			gain_state_[0] += coeff * (target_g - gain_state_[0]);
			for (int c = 0; c < channels; c++)
				io[f * channels + c] = in[c] * gain_state_[0];
		}
	}
}

/* ---------------- filters: multiband / three_eq / parameq / simple ------- */
inline void Fx::process_filters(float* io, int frames, int channels) {
	for (int f = 0; f < frames; f++) {
		update_smoothed();
		float in[2] = {0, 0};
		for (int c = 0; c < channels; c++)
			in[c] = detail::sanitize(io[f * channels + c]);
		if (type_ == FxType::MultibandEq) {
			for (int b = 0; b < 5; b++) {
				int filter = (int)pt(HSFX_MB(b, 0));
				float freq = p(HSFX_MB(b, 1)), Q = p(HSFX_MB(b, 2));
				float gain = p(HSFX_MB(b, 3));
				if (filter == 0) { mb_stages_[b] = 0; continue; }
				bool stale = mb_last_[b][0] != (float)filter
					|| std::fabs(mb_last_[b][1] - freq) > freq * 1e-4f
					|| std::fabs(mb_last_[b][2] - Q) > 1e-4f
					|| std::fabs(mb_last_[b][3] - gain) > 1e-4f;
				if (stale) {
					mb_last_[b][0] = (float)filter; mb_last_[b][1] = freq;
					mb_last_[b][2] = Q; mb_last_[b][3] = gain;
					float qscale = Q / 0.7071f;
					auto set_stage = [&](int s, int kind, float q) {
						detail::biquad_coeffs(mb_[b][s], kind, freq, q, gain, (float)sr_);
					};
					switch (filter) {
					case 1: mb_stages_[b] = 1; set_stage(0, 1, Q); break;
					case 2: mb_stages_[b] = 2;
						set_stage(0, 1, 0.5412f * qscale); set_stage(1, 1, 1.3065f * qscale); break;
					case 3: mb_stages_[b] = 4;
						set_stage(0, 1, 0.5098f * qscale); set_stage(1, 1, 0.6013f * qscale);
						set_stage(2, 1, 0.8999f * qscale); set_stage(3, 1, 2.5629f * qscale); break;
					case 4: mb_stages_[b] = 1; set_stage(0, 2, Q); break;
					case 5: mb_stages_[b] = 2;
						set_stage(0, 2, 0.5412f * qscale); set_stage(1, 2, 1.3065f * qscale); break;
					case 6: mb_stages_[b] = 4;
						set_stage(0, 2, 0.5098f * qscale); set_stage(1, 2, 0.6013f * qscale);
						set_stage(2, 2, 0.8999f * qscale); set_stage(3, 2, 2.5629f * qscale); break;
					case 7: mb_stages_[b] = 1; set_stage(0, 3, Q); break;
					case 8: mb_stages_[b] = 1; set_stage(0, 4, Q); break;
					case 9: mb_stages_[b] = 1; set_stage(0, 5, Q); break;
					case 10: mb_stages_[b] = 1; set_stage(0, 6, Q); break;
					case 11: mb_stages_[b] = 1; set_stage(0, 7, Q); break;
					case 12: mb_stages_[b] = 1; set_stage(0, 8, Q); break;
					case 13: case 14: {
						mb_stages_[b] = 1;
						float a = std::exp(-2.0f * detail::kPi
							* detail::clampf(freq, 10.0f, sr_ * 0.49f) / (float)sr_);
						Biquad& q = mb_[b][0];
						if (filter == 13) { q.b0 = 1 - a; q.b1 = 0; q.b2 = 0; q.a1 = -a; q.a2 = 0; }
						else { q.b0 = a; q.b1 = -a; q.b2 = 0; q.a1 = -a; q.a2 = 0; }
						break;
					}
					default: mb_stages_[b] = 0; break;
					}
				}
				for (int c = 0; c < channels; c++)
					for (int s = 0; s < mb_stages_[b]; s++)
						in[c] = mb_[b][s].process(c, in[c]);
			}
			for (int c = 0; c < channels; c++) io[f * channels + c] = in[c];
		} else if (type_ == FxType::ThreeEq) {
			/* Low shelf at lowcrossover, peaking mid between the crossovers,
			 * high shelf at highcrossover. Slope repeats each shelf stage
			 * (gain split across stages) for a steeper transition. */
			float lc = p(HSFX_THREE_EQ_LOWCROSSOVER), hc = p(HSFX_THREE_EQ_HIGHCROSSOVER);
			float gl_db = p(HSFX_THREE_EQ_LOWGAIN), gm_db = p(HSFX_THREE_EQ_MIDGAIN);
			float gh_db = p(HSFX_THREE_EQ_HIGHGAIN);
			int slope = (int)pt(HSFX_THREE_EQ_CROSSOVERSLOPE);
			int stages = slope == 0 ? 1 : (slope == 1 ? 2 : 4);
			if (std::fabs(eq_last_[0] - lc) > lc * 1e-4f
					|| std::fabs(eq_last_[1] - hc) > hc * 1e-4f
					|| eq_last_[2] != (float)slope
					|| std::fabs(eq_last_[3] - gl_db) > 1e-4f
					|| std::fabs(single_last_[3] - gm_db) > 1e-4f
					|| std::fabs(mb_last_[0][0] - gh_db) > 1e-4f) {
				eq_last_[0] = lc; eq_last_[1] = hc; eq_last_[2] = (float)slope;
				eq_last_[3] = gl_db; single_last_[3] = gm_db; mb_last_[0][0] = gh_db;
				float mid_freq = std::sqrt(std::max(lc, 10.0f) * std::max(hc, 10.0f));
				float octaves = std::max(0.5f, std::log2(std::max(hc, lc + 1.0f) / lc));
				float t = std::pow(2.0f, octaves);
				float mid_q = std::sqrt(t) / (t - 1.0f);
				for (int st = 0; st < 4; st++) {
					detail::biquad_coeffs(eq_[st], 3, lc, 0.7071f,
						gl_db / (float)stages, (float)sr_);
					detail::biquad_coeffs(eq_[4 + st], 4, hc, 0.7071f,
						gh_db / (float)stages, (float)sr_);
				}
				detail::biquad_coeffs(single_[0], 5, mid_freq, mid_q, gm_db, (float)sr_);
			}
			for (int c = 0; c < channels; c++) {
				float y = in[c];
				for (int st = 0; st < stages; st++) y = eq_[st].process(c, y);
				y = single_[0].process(c, y);
				for (int st = 0; st < stages; st++) y = eq_[4 + st].process(c, y);
				io[f * channels + c] = y;
			}
		} else if (type_ == FxType::ParamEq || type_ == FxType::ItLowpass) {
			float freq, Q, gain = 0;
			int kind;
			if (type_ == FxType::ParamEq) {
				freq = p(HSFX_PARAMEQ_CENTER);
				float bw = p(HSFX_PARAMEQ_BANDWIDTH);
				float t = std::pow(2.0f, bw);
				Q = std::sqrt(t) / (t - 1.0f);
				gain = p(HSFX_PARAMEQ_GAIN);
				kind = 5;
			} else {
				freq = p(HSFX_ITLOWPASS_CUTOFF);
				Q = detail::clampf(p(HSFX_ITLOWPASS_RESONANCE), 0.1f, 10.0f);
				kind = 1;
			}
			if (std::fabs(single_last_[0] - freq) > freq * 1e-4f
					|| std::fabs(single_last_[1] - Q) > 1e-4f
					|| std::fabs(single_last_[2] - gain) > 1e-4f) {
				single_last_[0] = freq; single_last_[1] = Q; single_last_[2] = gain;
				detail::biquad_coeffs(single_[0], kind, freq, Q, gain, (float)sr_);
			}
			for (int c = 0; c < channels; c++)
				io[f * channels + c] = single_[0].process(c, in[c]);
		} else { /* one-pole simple filters */
			float cutoff = p(0);
			float a = std::exp(-2.0f * detail::kPi
				* detail::clampf(cutoff, 10.0f, sr_ * 0.49f) / (float)sr_);
			for (int c = 0; c < channels; c++) {
				float lp = onepole_state_[c] + (1.0f - a) * (in[c] - onepole_state_[c]);
				onepole_state_[c] = detail::flush_denormal(lp);
				io[f * channels + c] = (type_ == FxType::LowpassSimple)
					? lp : (in[c] - lp);
			}
		}
	}
}

/* ---------------- algorithmic reverb (Freeverb core) ----------------
 * 8 damped feedback combs + 4 series allpasses per channel (Schroeder/
 * Freeverb topology), early-reflection taps off a predelay line, late
 * feed delayed by latedelay. decaytime is RT60: comb feedback per period
 * g = 10^(-3 * comb_period / RT60). hfdecayratio/hfreference set the
 * damping one-pole inside each comb so high frequencies decay faster
 * (ratio 100 = same decay at hfreference as broadband, lower = darker
 * tail). diffusion sets the allpass feedback; density scales how many
 * combs/taps carry energy (sparse = fewer, more distinct reflections).
 * Wet path then goes through the low shelf and the high-cut lowpass. */
/* Fractional circular read for the variable-length reverb lines.
 * idx is the next write position, so delay is measured back from the
 * most recently written sample. Catmull-Rom interpolation keeps a
 * moving read (room-size change or modulation) from stepping. */
inline float Fx::read_reverb_line(const std::vector<float>& buf,
	int write_idx, float delay) const
{
	int n = (int)buf.size();
	if (n <= 4) return 0.0f;
	if (!(delay >= 1.0f)) delay = 1.0f;
	if (delay > (float)n - 3.0f) delay = (float)n - 3.0f;
	int i = (int)std::floor(delay);
	float f = delay - (float)i;
	int base = write_idx - i;
	auto at = [&](int pos) {
		int p = pos % n;
		if (p < 0) p += n;
		return buf[(size_t)p];
	};
	float y0 = at(base + 1), y1 = at(base), y2 = at(base - 1), y3 = at(base - 2);
	float c0 = y1;
	float c1 = 0.5f * (y2 - y0);
	float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
	float c3 = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
	return ((c3 * f + c2) * f + c1) * f + c0;
}

inline void Fx::process_reverb(float* io, int frames, int channels) {
	/* early reflection tap times (multiples of earlydelay + fixed spread)
	 * and gains; density fades the later taps in/out. */
	static const float tap_mult[6] = {1.0f, 1.31f, 1.73f, 2.11f, 2.59f, 3.07f};
	static const float tap_gain[6] = {0.85f, 0.72f, 0.61f, 0.52f, 0.44f, 0.37f};
	for (int f = 0; f < frames; f++) {
		update_smoothed();
		float decay_sec = p(HSFX_REVERB_DECAYTIME) * 0.001f;
		float early_ms = p(HSFX_REVERB_EARLYDELAY);
		float late_ms = p(HSFX_REVERB_LATEDELAY);
		float hf_ref = p(HSFX_REVERB_HFREFERENCE);
		float hf_ratio = p(HSFX_REVERB_HFDECAYRATIO) * 0.01f;
		float diffusion = p(HSFX_REVERB_DIFFUSION) * 0.01f;
		float density = p(HSFX_REVERB_DENSITY) * 0.01f;
		float elm = p(HSFX_REVERB_EARLYLATEMIX) * 0.01f; /* 1 = all early */
		float wet_g = detail::db_to_lin(p(HSFX_REVERB_WETLEVEL));
		float dry_g = detail::db_to_lin(p(HSFX_REVERB_DRYLEVEL));
		/* Rich extension. Defaults are neutral: room 100%, no extra
		   predelay, 0 dB early/late, low ratio 100%, no air, no
		   modulation, width 100%, wall absorption 50%. */
		float room_scale = p(HSFX_REVERB_ROOMSIZE) * 0.01f;
		float predelay_ms = p(HSFX_REVERB_PREDELAY);
		float early_level_g = detail::db_to_lin(p(HSFX_REVERB_EARLYLEVEL));
		float late_level_g = detail::db_to_lin(p(HSFX_REVERB_LATELEVEL));
		float low_ratio = p(HSFX_REVERB_LOWDECAYRATIO) * 0.01f;
		float air = p(HSFX_REVERB_AIRABSORPTION) * 0.01f;
		float mod_rate = p(HSFX_REVERB_MODULATIONRATE);
		float mod_depth = p(HSFX_REVERB_MODULATIONDEPTH) * 0.01f;
		float stereo_width = p(HSFX_REVERB_STEREOWIDTH) * 0.01f;
		float wall_delta = (p(HSFX_REVERB_WALLABSORPTION) - 50.0f) * 0.02f;
		if (mod_rate > 0.0f && mod_depth > 0.0f) {
			rev_mod_phase_ += (double)mod_rate / (double)sr_;
			if (rev_mod_phase_ >= 1.0) rev_mod_phase_ -= std::floor(rev_mod_phase_);
		}
		/* Damping pole solved from the spec: at hfreference the tail
		 * must decay with RT60 = hfdecayratio * decaytime. Per average
		 * comb period the extra attenuation needed there is
		 * E = 10^(-3*T/decay * (1/ratio - 1)); solve the one-pole
		 * magnitude |H(hf_ref)| = E for its pole coefficient. Room
		 * size scales the real comb period, so feedback is solved
		 * again for the scaled period and decaytime stays RT60. */
		float damp = rev_damp_;
		bool rev_stale = std::fabs(rev_cache_key_[0] - decay_sec) > 1e-6f
			|| std::fabs(rev_cache_key_[1] - hf_ratio) > 1e-6f
			|| std::fabs(rev_cache_key_[2] - hf_ref) > 1e-3f
			|| std::fabs(rev_cache_key_[3] - room_scale) > 1e-6f;
		if (rev_stale) {
			rev_cache_key_[0] = decay_sec;
			rev_cache_key_[1] = hf_ratio;
			rev_cache_key_[2] = hf_ref;
			rev_cache_key_[3] = room_scale;
			for (int i = 0; i < 8; i++)
				rev_g_[i] = std::min(0.98f,
					std::pow(10.0f, -3.0f * comb_len_sec_[i]
						* room_scale / decay_sec));
			damp = 0.0f;
		}
		if (rev_stale && hf_ratio < 0.999f) {
			float t_avg = 0.0f;
			for (int i = 0; i < 8; i++) t_avg += comb_len_sec_[i];
			t_avg = t_avg / 8.0f * room_scale;
			float extra = std::pow(10.0f,
				-3.0f * t_avg / decay_sec * (1.0f / hf_ratio - 1.0f));
			float w = 2.0f * detail::kPi
				* detail::clampf(hf_ref, 100.0f, sr_ * 0.49f) / (float)sr_;
			float cw = std::cos(w), e2 = extra * extra;
			/* (1-a)^2 = E^2 (1 + a^2 - 2a cos w) */
			float qa = 1.0f - e2, qb = -2.0f + 2.0f * e2 * cw, qc = 1.0f - e2;
			if (std::fabs(qa) > 1e-9f) {
				float disc = qb * qb - 4.0f * qa * qc;
				if (disc >= 0.0f) {
					float r1 = (-qb - std::sqrt(disc)) / (2.0f * qa);
					float r2 = (-qb + std::sqrt(disc)) / (2.0f * qa);
					damp = (r1 >= 0.0f && r1 <= 0.95f) ? r1 : r2;
				}
			}
			damp = detail::clampf(damp, 0.0f, 0.95f);
		}
		if (rev_stale) rev_damp_ = damp;
		/* Air absorption is progressive HF loss in the circulating
		   tail. Wall absorption also moves the same damping, plus
		   early-reflection strength and allpass diffusion below:
		   reflective walls (below 50) return brighter, stronger
		   early energy; absorptive walls (above 50) swallow it. */
		float damp_eff = damp;
		if (air > 0.0f)
			damp_eff = 1.0f - (1.0f - damp_eff) * (1.0f - 0.10f * air);
		if (wall_delta > 0.0f)
			damp_eff = 1.0f - (1.0f - damp_eff) * (1.0f - 0.15f * wall_delta);
		else if (wall_delta < 0.0f)
			damp_eff *= (1.0f + 0.5f * wall_delta);
		damp_eff = detail::clampf(damp_eff, 0.0f, 0.97f);
		float wall_early_g = std::pow(10.0f, -wall_delta * 3.0f / 20.0f);
		float ap_g = detail::clampf(0.1f + 0.6f * diffusion
			- 0.12f * wall_delta, 0.02f, 0.85f);
		/* Low-band decay: split each comb's damped feedback into
		   low/high at the low-shelf frequency. The low part gets
		   the extra per-period factor that makes its RT60 equal
		   decaytime * lowdecayratio; at 100% the factor is 1 and
		   low + high is exactly the old feedback signal. */
		float low_cut = detail::clampf(p(HSFX_REVERB_LOWSHELFFREQUENCY),
			80.0f, 1000.0f);
		float low_alpha = 1.0f - std::exp(-2.0f * detail::kPi
			* low_cut / (float)sr_);
		float in[2] = {0, 0};
		for (int c = 0; c < channels; c++)
			in[c] = detail::sanitize(io[f * channels + c]);
		/* mono input feeds both reverb sides (stereo tail from mono). */
		float src[2] = {in[0], channels == 2 ? in[1] : in[0]};
		float wet_out[2] = {0, 0};
		for (int c = 0; c < 2; c++) {
			predelay_[c].write(src[c]);
			/* Early reflections: predelay shifts the whole room,
			   room size stretches the reflection spacing. */
			float early = 0.0f;
			for (int t = 0; t < 6; t++) {
				float tap_ms = predelay_ms
					+ (early_ms * tap_mult[t] + 3.0f * (float)t)
					* room_scale;
				float tap_w = detail::clampf(density * 6.0f - (float)t, 0.0f, 1.0f);
				early += predelay_[c].read(tap_ms * 0.001f * (float)sr_)
					* tap_gain[t] * tap_w;
			}
			early *= 0.30f * early_level_g * wall_early_g;
			/* late: combs fed after predelay + early + late delay */
			float late_in = predelay_[c].read(
				(predelay_ms + early_ms + late_ms)
				* 0.001f * (float)sr_) * 0.09f;
			float late = 0.0f;
			for (int i = 0; i < 8; i++) {
				Comb& comb = combs_[c][i];
				float comb_w = detail::clampf(density * 8.0f - (float)i, 0.0f, 1.0f);
				float g = rev_g_[i];
				float delay = (float)comb_base_len_[c][i] * room_scale;
				if (mod_rate > 0.0f && mod_depth > 0.0f) {
					double ph = rev_mod_phase_
						+ 0.125 * (double)i + (c ? 0.25 : 0.0);
					delay += (float)std::sin(2.0 * detail::kPi * ph)
						* mod_depth * 0.00035f * (float)sr_;
				}
				float out = read_reverb_line(comb.buf, comb.idx, delay);
				comb.store = detail::flush_denormal(
					out * (1.0f - damp_eff) + comb.store * damp_eff);
				float feedback = comb.store;
				if (low_ratio != 1.0f) {
					comb.low_state = detail::flush_denormal(
						comb.low_state + low_alpha
						* (comb.store - comb.low_state));
					float period = comb_len_sec_[i] * room_scale;
					float low_factor = std::pow(10.0f,
						-3.0f * period / decay_sec
						* (1.0f / low_ratio - 1.0f));
					feedback = (comb.store - comb.low_state)
						+ comb.low_state * low_factor;
				} else {
					comb.low_state = comb.store;
				}
				comb.buf[(size_t)comb.idx] = detail::flush_denormal(
					late_in + feedback * g);
				comb.idx++;
				if (comb.idx >= (int)comb.buf.size()) comb.idx = 0;
				late += out * comb_w;
			}
			late *= 0.30f * late_level_g;
			for (int i = 0; i < 4; i++) {
				Allpass& ap = allpasses_[c][i];
				float delay = (float)allpass_base_len_[c][i] * room_scale;
				if (mod_rate > 0.0f && mod_depth > 0.0f) {
					double ph = rev_mod_phase_
						+ 0.17 * (double)i + (c ? 0.31 : 0.0);
					delay += (float)std::sin(2.0 * detail::kPi * ph)
						* mod_depth * 0.0002f * (float)sr_;
				}
				float buf_out = read_reverb_line(ap.buf, ap.idx, delay);
				float y = -late + buf_out;
				ap.buf[(size_t)ap.idx] = detail::flush_denormal(late + buf_out * ap_g);
				ap.idx++;
				if (ap.idx >= (int)ap.buf.size()) ap.idx = 0;
				late = y;
			}
			/* equal-power early/late blend */
			wet_out[c] = early * std::sqrt(elm) + late * std::sqrt(1.0f - elm);
		}
		/* Wet stereo width by mid/side. 100% is identity, 0% is a
		   mono tail, 200% doubles the side signal. Mono output is
		   untouched so width never changes a mono render. */
		if (channels == 2 && stereo_width != 1.0f) {
			float mid = 0.5f * (wet_out[0] + wet_out[1]);
			float side = 0.5f * (wet_out[0] - wet_out[1]) * stereo_width;
			wet_out[0] = mid + side;
			wet_out[1] = mid - side;
		}
		/* wet tone: low shelf then high cut (coefficients follow the
		 * smoothed parameters, updated only when they actually move) */
		float lsf = p(HSFX_REVERB_LOWSHELFFREQUENCY);
		float lsg = p(HSFX_REVERB_LOWSHELFGAIN);
		float hcut = p(HSFX_REVERB_HIGHCUT);
		if (std::fabs(single_last_[0] - lsf) > lsf * 1e-4f
			|| std::fabs(single_last_[1] - lsg) > 1e-4f
			|| std::fabs(single_last_[2] - hcut) > hcut * 1e-4f) {
			single_last_[0] = lsf; single_last_[1] = lsg; single_last_[2] = hcut;
			detail::biquad_coeffs(single_[0], 3, lsf, 0.7071f, lsg, (float)sr_);
			detail::biquad_coeffs(single_[1], 1, hcut, 0.7071f, 0, (float)sr_);
		}
		for (int c = 0; c < 2; c++) {
			/* DC blocker: feedback combs accumulate DC (gain 1/(1-g)). */
			float dc = wet_out[c] - dc_x_[c] + 0.995f * dc_y_[c];
			dc_x_[c] = wet_out[c];
			dc_y_[c] = detail::flush_denormal(dc);
			wet_out[c] = dc;
		}
		for (int c = 0; c < channels; c++) {
			float wet = single_[1].process(c, single_[0].process(c, wet_out[c]));
			io[f * channels + c] = in[c] * dry_g + wet * wet_g;
		}
	}
}

/* ------------- convolution reverb (partitioned FFT, overlap-save) ------------- */
inline void Fx::conv_clear_state() {
	for (int c = 0; c < 2; c++) {
		std::fill(conv_in_[c].begin(), conv_in_[c].end(), 0.0f);
		std::fill(conv_out_[c].begin(), conv_out_[c].end(), 0.0f);
		std::fill(dry_ring_[c].begin(), dry_ring_[c].end(), 0.0f);
		std::fill(fdl_[c].begin(), fdl_[c].end(), std::complex<float>{0.0f, 0.0f});
		std::fill(conv_prev_[c], conv_prev_[c] + kConvBlock, 0.0f);
	}
	conv_in_fill_ = 0;
	conv_out_pos_ = 0;
	conv_out_avail_ = 0;
	dry_ring_pos_ = 0;
	fdl_head_ = 0;
}

inline void Fx::set_param_data(int index, const void* data, size_t bytes) {
	if (type_ != FxType::ConvolutionReverb || index != HSFX_CONV_IR) return;
	if (!data || bytes < 2) return;
	const int16_t* s = (const int16_t*)data;
	size_t count = bytes / 2;
	int channels = 1;
	size_t offset = 0;
	if ((s[0] == 1 || s[0] == 2) && count >= 2
			&& ((count - 1) % (size_t)s[0]) == 0) {
		channels = s[0];   /* FMOD blob: channel count first */
		offset = 1;
	}
	size_t frames = (count - offset) / (size_t)channels;
	if (frames == 0) return;
	size_t max_frames = (size_t)sr_ * 8;
	if (frames > max_frames) frames = max_frames;
	const int fft_size = kConvBlock * 2;
	const int bins = kConvBlock + 1;
	int partitions = (int)((frames + kConvBlock - 1) / kConvBlock);
	/* Build partition spectra now (allocation belongs here, never in
	 * process()). Each IR chunk is zero-padded to 2*block for
	 * overlap-save; only the half-spectrum is kept. */
	std::vector<std::complex<float>> spec[2];
	std::vector<std::complex<float>> work((size_t)fft_size);
	for (int c = 0; c < 2; c++) {
		spec[c].assign((size_t)partitions * bins, {0.0f, 0.0f});
		int src_ch = channels == 2 ? c : 0;
		for (int part = 0; part < partitions; part++) {
			std::fill(work.begin(), work.end(), std::complex<float>{0.0f, 0.0f});
			size_t base = (size_t)part * kConvBlock;
			size_t chunk = std::min((size_t)kConvBlock, frames - base);
			for (size_t i = 0; i < chunk; i++)
				work[i] = {(float)s[offset + (base + i) * (size_t)channels + src_ch]
					/ 32768.0f, 0.0f};
			detail::fft(work.data(), fft_size, false);
			for (int k = 0; k < bins; k++)
				spec[c][(size_t)part * bins + k] = work[(size_t)k];
		}
	}
	ir_spec_[0] = std::move(spec[0]);
	ir_spec_[1] = std::move(spec[1]);
	for (int c = 0; c < 2; c++) {
		fdl_[c].assign((size_t)partitions * bins, {0.0f, 0.0f});
		fft_work_[c].assign((size_t)fft_size, {0.0f, 0.0f});
		conv_out_[c].assign(kConvBlock, 0.0f);
	}
	ir_channels_ = channels;
	ir_frames_ = (int)frames;
	conv_partitions_ = partitions;
	conv_clear_state();
}

inline void Fx::conv_run_block(int channels) {
	bool linked = pt(HSFX_CONV_LINKED) > 0.5f;
	const int fft_size = kConvBlock * 2;
	const int bins = kConvBlock + 1;
	float stream[2][kConvBlock];
	for (int i = 0; i < kConvBlock; i++) {
		float l = conv_in_[0][(size_t)i];
		float r = channels == 2 ? conv_in_[1][(size_t)i] : l;
		if (ir_channels_ == 2 && !linked) {
			float mono = 0.5f * (l + r);
			stream[0][i] = mono;
			stream[1][i] = mono;
		} else {
			stream[0][i] = l;
			stream[1][i] = r;
		}
	}
	for (int c = 0; c < 2; c++) {
		auto& work = fft_work_[c];
		for (int i = 0; i < kConvBlock; i++) {
			work[(size_t)i] = {conv_prev_[c][i], 0.0f};
			work[(size_t)(kConvBlock + i)] = {stream[c][i], 0.0f};
			conv_prev_[c][i] = stream[c][i];
		}
		detail::fft(work.data(), fft_size, false);
		std::complex<float>* slot = &fdl_[c][(size_t)fdl_head_ * bins];
		for (int k = 0; k < bins; k++) slot[k] = work[(size_t)k];
		/* Y = sum over partitions of FDL[head-p] * IR[p] */
		std::complex<float> y[kConvBlock + 1];
		for (int k = 0; k < bins; k++) y[k] = {0.0f, 0.0f};
		for (int part = 0; part < conv_partitions_; part++) {
			int idx = fdl_head_ - part;
			if (idx < 0) idx += conv_partitions_;
			const std::complex<float>* f = &fdl_[c][(size_t)idx * bins];
			const std::complex<float>* h = &ir_spec_[c][(size_t)part * bins];
			for (int k = 0; k < bins; k++) y[k] += f[k] * h[k];
		}
		for (int k = 0; k < bins; k++) work[(size_t)k] = y[k];
		for (int k = 1; k < kConvBlock; k++)
			work[(size_t)(fft_size - k)] = std::conj(y[k]);
		detail::fft(work.data(), fft_size, true);
		/* overlap-save: the second half is the valid output block */
		for (int i = 0; i < kConvBlock; i++)
			conv_out_[c][(size_t)i] = work[(size_t)(kConvBlock + i)].real();
	}
	fdl_head_ = (fdl_head_ + 1) % conv_partitions_;
	conv_out_pos_ = 0;
	conv_out_avail_ = kConvBlock;
}

inline void Fx::process_convolution(float* io, int frames, int channels) {
	if (ir_frames_ == 0) {
		/* No IR: dry only, zero latency (wet is silent by definition). */
		for (int f = 0; f < frames; f++) {
			update_smoothed();
			float dry_g = detail::db_to_lin(p(HSFX_CONV_DRY));
			for (int c = 0; c < channels; c++)
				io[f * channels + c] = detail::sanitize(io[f * channels + c]) * dry_g;
		}
		return;
	}
	for (int f = 0; f < frames; f++) {
		update_smoothed();
		float wet_g = detail::db_to_lin(p(HSFX_CONV_WET));
		float dry_g = detail::db_to_lin(p(HSFX_CONV_DRY));
		float in[2] = {0, 0};
		for (int c = 0; c < channels; c++)
			in[c] = detail::sanitize(io[f * channels + c]);
		/* dry delayed by one block to match the wet latency */
		float dry_out[2];
		for (int c = 0; c < 2; c++) {
			dry_out[c] = dry_ring_[c][(size_t)dry_ring_pos_];
			dry_ring_[c][(size_t)dry_ring_pos_] = in[c < channels ? c : 0];
		}
		dry_ring_pos_ = (dry_ring_pos_ + 1) % kConvBlock;
		/* Emit before accumulating this frame: the block that completes
		 * on this frame becomes audible next frame, giving exactly
		 * kConvBlock latency with dry and wet aligned. */
		float wet[2] = {0, 0};
		if (conv_out_avail_ > 0) {
			for (int c = 0; c < 2; c++)
				wet[c] = conv_out_[c][(size_t)conv_out_pos_];
			conv_out_pos_++;
			conv_out_avail_--;
		}
		for (int c = 0; c < channels; c++)
			io[f * channels + c] = dry_out[c] * dry_g + wet[c] * wet_g;
		for (int c = 0; c < 2; c++)
			conv_in_[c][(size_t)conv_in_fill_] = in[c < channels ? c : 0];
		if (++conv_in_fill_ >= kConvBlock) {
			conv_in_fill_ = 0;
			conv_run_block(channels);
		}
	}
}

} /* namespace hsfx */
