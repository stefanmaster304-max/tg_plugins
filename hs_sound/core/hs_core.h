/* HS Sound core: own mixer + SDL3 output, replacing FMOD.
 *
 * Steam Audio remains the single spatial brain (HRTF/SOFA, occlusion,
 * reflections, pathing) inside the custom DSPs of the plugin; this file is
 * only the heart: decoding hand-off, voices, resampling, the DSP graph,
 * buses, fades, devices, recording and the deterministic offline renderer.
 *
 * Internal API is HS_ (the plugin script API tga_/hs_ is unchanged).
 * Quality rules (Jardel, 2026-12-20): no allocation or lock-heavy work in
 * the audio callback beyond one short graph mutex, per-sample parameter
 * smoothing everywhere a value can move (volume, pan, pitch, mix matrix,
 * fades), windowed-sinc resampling, click-free loop/seek/stop, and a
 * render path identical between the SDL device and the offline renderer
 * so measurements mean the same thing in both.
 */
#pragma once
#if defined(_WIN32)
/* windows.h must come before the vendored decoders: stb_vorbis defines
 * TRUE/FALSE macros that break winnt.h if it is parsed afterwards. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hs_decode.h"
#include "hs_fx.h"
#include "hs_voice_policy.h"
/* Vendored decoder macros must not leak into the rest of the plugin. */
#undef TRUE
#undef FALSE

#if defined(HS_CORE_WITH_SDL3)
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_error.h>
#endif

#define HS_CALL
typedef int HS_RESULT;
enum { HS_OK = 0, HS_ERR_INVALID_PARAM = 1, HS_ERR_FILE_NOTFOUND = 2,
	HS_ERR_FILE_BAD = 3, HS_ERR_FILE_COULDNOTSEEK = 4, HS_ERR_FILE_EOF = 5,
	HS_ERR_MEMORY = 6, HS_ERR_OUTPUT = 7 };
typedef int HS_BOOL;
typedef unsigned int HS_MODE;
enum { HS_2D = 0x8, HS_LOOP_OFF = 0x1, HS_LOOP_NORMAL = 0x2,
	HS_CREATESTREAM = 0x80, HS_OPENUSER = 0x400, HS_OPENMEMORY = 0x800 };
typedef unsigned int HS_INITFLAGS;
enum { HS_INIT_NORMAL = 0, HS_INIT_STREAM_FROM_UPDATE = 0x40 };
typedef int HS_OUTPUTTYPE;
enum { HS_OUTPUTTYPE_AUTODETECT = 0, HS_OUTPUTTYPE_WAVWRITER_NRT = 1,
	HS_OUTPUTTYPE_NOSOUND_NRT = 2 };
typedef unsigned int HS_TIMEUNIT;
enum { HS_TIMEUNIT_MS = 1 };
enum { HS_SOUND_FORMAT_PCM16 = 2 };
enum { HS_CHANNELCONTROL_DSP_HEAD = -1, HS_CHANNELCONTROL_DSP_TAIL = -2 };
enum { HS_PLUGIN_SDK_VERSION = 1 };
#define HS_VERSION 0x00030000

struct HS_SYSTEM;
struct HS_SOUND;
struct HS_CHANNEL;
struct HS_CHANNELGROUP;
struct HS_DSP;

typedef HS_RESULT (HS_CALL *HS_FILE_OPEN_CALLBACK)(const char* name,
	unsigned int* filesize, void** handle, void* userdata);
typedef HS_RESULT (HS_CALL *HS_FILE_CLOSE_CALLBACK)(void* handle, void* userdata);
typedef HS_RESULT (HS_CALL *HS_FILE_READ_CALLBACK)(void* handle, void* buffer,
	unsigned int sizebytes, unsigned int* bytesread, void* userdata);
typedef HS_RESULT (HS_CALL *HS_FILE_SEEK_CALLBACK)(void* handle,
	unsigned int pos, void* userdata);
/* Wake a blocked fileuserread so a decode thread can be joined at
 * once (radio stall at shutdown). Does not close or free anything:
 * fileuserclose still runs later, from the decoder's destruction. */
typedef void (HS_CALL *HS_FILE_ABORT_CALLBACK)(void* handle, void* userdata);
typedef HS_RESULT (HS_CALL *HS_SOUND_PCMREADCALLBACK)(HS_SOUND* sound,
	void* data, unsigned int datalen);
typedef HS_RESULT (HS_CALL *HS_SOUND_PCMSETPOSCALLBACK)(HS_SOUND* sound,
	int subsound, unsigned int position, HS_TIMEUNIT postype);

struct HS_CREATESOUNDEXINFO {
	int cbsize = 0;
	unsigned int length = 0;
	int numchannels = 0;
	int defaultfrequency = 0;
	int format = 0;
	unsigned int decodebuffersize = 0;
	unsigned int filebuffersize = 0;
	HS_FILE_OPEN_CALLBACK fileuseropen = nullptr;
	HS_FILE_CLOSE_CALLBACK fileuserclose = nullptr;
	HS_FILE_READ_CALLBACK fileuserread = nullptr;
	HS_FILE_SEEK_CALLBACK fileuserseek = nullptr;
	HS_FILE_ABORT_CALLBACK fileuserabort = nullptr;
	void* fileuserdata = nullptr;
	HS_SOUND_PCMREADCALLBACK pcmreadcallback = nullptr;
	HS_SOUND_PCMSETPOSCALLBACK pcmsetposcallback = nullptr;
	void* userdata = nullptr;
};

struct HS_DSP_STATE;
struct HS_DSP_BUFFER {
	int numchannels = 0;
	float* buffer = nullptr;
};
typedef HS_RESULT (HS_CALL *HS_DSP_PROCESS_CALLBACK)(HS_DSP_STATE* state,
	unsigned int length, const HS_DSP_BUFFER* inbuffer,
	const HS_DSP_BUFFER* outbuffer);
typedef HS_RESULT (HS_CALL *HS_DSP_CREATE_CALLBACK)(HS_DSP_STATE* state);
typedef HS_RESULT (HS_CALL *HS_DSP_RELEASE_CALLBACK)(HS_DSP_STATE* state);
enum { HS_DSP_MODE_FILTER = 0 };
enum { HS_DSP_COOLDOWN_INFINITE = -1 };
struct HS_DSP_DESCRIPTION {
	char name[32] = {0};
	unsigned int version = 0;
	int inchannels = 0;
	int outchannels = 0;
	HS_DSP_CREATE_CALLBACK create = nullptr;
	HS_DSP_RELEASE_CALLBACK release = nullptr;
	HS_DSP_PROCESS_CALLBACK process = nullptr;
	int mode = 0;
	int pluginsdkversion = 0;
	int defaultcooldown = 0;
};
struct HS_DSP_STATE {
	HS_DSP* dsp = nullptr;
	void* userdata = nullptr;
	int cooldown = 0;
};
static HS_RESULT HS_DSP_GETUSERDATA(HS_DSP_STATE* s, void** out) {
	if (!s || !out) return HS_ERR_INVALID_PARAM;
	*out = s->userdata;
	return HS_OK;
}
static HS_RESULT HS_DSP_SETCOOLDOWN(HS_DSP_STATE* s, int cooldown) {
	if (!s) return HS_ERR_INVALID_PARAM;
	s->cooldown = cooldown;
	return HS_OK;
}

/* Built-in effect types and parameter indices mirror hs_fx.h. */
typedef int HS_DSP_TYPE;
enum {
	HS_DSP_TYPE_UNKNOWN = 0, HS_DSP_TYPE_SFXREVERB, HS_DSP_TYPE_ECHO,
	HS_DSP_TYPE_MULTIBAND_EQ, HS_DSP_TYPE_CHORUS, HS_DSP_TYPE_FLANGE,
	HS_DSP_TYPE_DISTORTION, HS_DSP_TYPE_COMPRESSOR, HS_DSP_TYPE_PITCHSHIFT,
	HS_DSP_TYPE_FADER, HS_DSP_TYPE_TREMOLO, HS_DSP_TYPE_NORMALIZE,
	HS_DSP_TYPE_LIMITER, HS_DSP_TYPE_DELAY, HS_DSP_TYPE_ITECHO,
	HS_DSP_TYPE_OSCILLATOR, HS_DSP_TYPE_THREE_EQ, HS_DSP_TYPE_ITLOWPASS,
	HS_DSP_TYPE_LOWPASS_SIMPLE, HS_DSP_TYPE_HIGHPASS_SIMPLE,
	HS_DSP_TYPE_PARAMEQ, HS_DSP_TYPE_CONVOLUTIONREVERB,
	HS_DSP_TYPE_LOWPASS /* deprecated name, maps to multiband */
};
struct HS_CPU_USAGE { float dsp = 0, stream = 0, update = 0; };

namespace hscore {

static inline float clampf(float v, float lo, float hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}
/* One-pole per-sample smoothing coefficient for a time constant. */
static inline float smooth_coef(double tau_ms, int rate) {
	if (tau_ms <= 0 || rate <= 0) return 1.0f;
	return (float)(1.0 - std::exp(-1.0 / (tau_ms * 0.001 * rate)));
}

struct FadePoint { unsigned long long clock; float gain; };
static float fade_gain(const std::vector<FadePoint>& pts,
		unsigned long long clock) {
	if (pts.empty()) return 1.0f;
	if (clock <= pts.front().clock) return pts.front().gain;
	for (size_t i = 1; i < pts.size(); i++) {
		if (clock <= pts[i].clock) {
			unsigned long long span = pts[i].clock - pts[i - 1].clock;
			if (!span) return pts[i].gain;
			float t = (float)(clock - pts[i - 1].clock) / (float)span;
			/* Raised-cosine segment: no slope discontinuity at the
			 * joins, which is where a linear fade can tick. */
			float s = 0.5f - 0.5f * std::cos(3.14159265358979f * t);
			return pts[i - 1].gain + (pts[i].gain - pts[i - 1].gain) * s;
		}
	}
	return pts.back().gain;
}

/* Windowed-sinc resampler state for one voice. Reads source frames through
 * a callback so samples, streams and PCM push share one path; the kernel
 * history crosses loop points because the callback wraps. */
struct Resampler {
	static const int TAPS = 32; /* total, 16 per side */
	static const int PHASES = 512;
	double pos = 0.0;           /* source frame position */
	float pitch_smooth = 1.0f;
	/* Polyphase kernel tables, cached per quantized cutoff. Building a
	 * kernel per sample was measured at several times realtime with 64
	 * voices; a table lookup is the same mathematics at a fraction of
	 * the cost, and phase quantisation at 1/512 frame is inaudible. */
	struct Table { float k[PHASES][TAPS]; };
	/* Cutoff in render is 0.92 * min(1, 1/step), so keys span
	 * 0..236. Building one table in the audio callback measured
	 * ~0.9 ms and 64 KiB allocated, and a pitch slide (car engine
	 * 1.0 -> 1.85) crosses ~108 keys: that stall landed on top of
	 * a mixer already at ~69% of its block budget. Every table is
	 * therefore built once, on the game thread, at engine init
	 * (warm_tables); the callback only ever looks one up. The
	 * mathematics is unchanged, so the tables are bit-identical. */
	static const int MAX_KEY = 236;
	static void warm_tables() {
		static std::once_flag once;
		std::call_once(once, [] {
			for (int key = 0; key <= MAX_KEY; key++)
				table_for(key / 256.0);
		});
	}
	static const Table& table_for(double cutoff) {
		static std::mutex m;
		static std::vector<std::pair<int, std::unique_ptr<Table>>> cache;
		int key = (int)std::lround(cutoff * 256.0);
		std::lock_guard<std::mutex> lk(m);
		for (auto& e : cache) if (e.first == key) return *e.second;
		auto tab = std::make_unique<Table>();
		const double pi = 3.141592653589793;
		double c = key / 256.0;
		/* Blackman window: same 32 values for every phase and key,
		 * computed once per table instead of once per tap. */
		double wtab[TAPS];
		for (int i = 0; i < TAPS; i++)
			wtab[i] = 0.42 - 0.5 * std::cos(2 * pi * i / (TAPS - 1))
				+ 0.08 * std::cos(4 * pi * i / (TAPS - 1));
		for (int ph = 0; ph < PHASES; ph++) {
			double frac = (double)ph / PHASES;
			double sum = 0;
			for (int i = 0; i < TAPS; i++) {
				double x = (i - TAPS / 2 + 1) - frac;
				double s = (std::fabs(x) < 1e-9) ? c
					: std::sin(pi * c * x) / (pi * x);
				tab->k[ph][i] = (float)(s * wtab[i]);
				sum += tab->k[ph][i];
			}
			if (sum != 0)
				for (int i = 0; i < TAPS; i++) tab->k[ph][i] /= (float)sum;
		}
		cache.push_back({key, std::move(tab)});
		return *cache.back().second;
	}
	const Table* cached_table = nullptr;
	int cached_key = -1;
	const float* kernel_for(double frac, double cutoff) {
		int key = (int)std::lround(cutoff * 256.0);
		if (key != cached_key) {
			cached_table = &table_for(cutoff);
			cached_key = key;
		}
		int ph = (int)(frac * PHASES) & (PHASES - 1);
		return cached_table->k[ph];
	}
};
} /* namespace hscore */

struct HS_DSP {
	HS_SYSTEM* system = nullptr;
	/* Custom DSP (spatialiser / medium / capture). */
	HS_DSP_DESCRIPTION desc{};
	bool custom = false;
	HS_DSP_STATE state{};
	/* Built-in effect. */
	HS_DSP_TYPE type = HS_DSP_TYPE_UNKNOWN;
	std::unique_ptr<hsfx::Fx> fx;
	bool released = false;
	bool reaping = false; /* Update is freeing this outside the mutex */
	bool in_graph = false;
	/* Added at DSP_HEAD: runs AFTER the group's fader (volume,
	 * pan, fade), like FMOD, where HEAD is the output end and
	 * the fader sits between HEAD and TAIL. The post-master
	 * capture and the master EQ live there; running them before
	 * the fader made master-volume changes invisible to the
	 * capture (measured 2026-12-21: 0.00 dB at -25 dB master). */
	bool head = false;
	int idle_blocks = 0;
	std::vector<float> scratch_in, scratch_out;
};

struct HS_SOUND {
	HS_SYSTEM* system = nullptr;
	std::string name;
	int channels = 0;
	int rate = 0;
	int64_t length_frames = -1;
	bool is_stream = false;
	bool released = false;
	void* userdata = nullptr;
	/* Decoded sample (interleaved float). */
	std::vector<float> pcm;
	/* Stream / push / user source. */
	std::unique_ptr<hsdec::Decoder> decoder;
	HS_CREATESOUNDEXINFO ex{};
	bool openuser = false;
	/* PCM ring for push + microphone (int16, interleaved). */
	std::vector<int16_t> ring;
	size_t ring_frames = 0;
	std::atomic<unsigned long long> ring_written{0};
	/* Stream decode ring (float, source channels). */
	std::vector<float> sring;
	size_t sring_cap = 0; /* frames */
	std::atomic<unsigned long long> sring_written{0};
	std::atomic<unsigned long long> sring_read{0};
	std::atomic<bool> stream_eof{false};
	/* A looping channel on this stream (menu music, ambiences):
	 * the decoder restarts at EOF and keeps appending to the ring,
	 * so the loop is seamless. Without this a streamed loop played
	 * once and then rendered silence forever - the menu music
	 * never looped (Jardel, 2026-12-21). */
	std::atomic<bool> loop_stream{false};
	std::atomic<bool> decode_stop{false};
	std::thread decode_thread;
	std::mutex decode_mutex;
	std::condition_variable decode_cv;
	bool decode_sync = false; /* NRT: decode inside render */
	int64_t stream_base_frame = 0; /* absolute frame of ring position 0 */
	void* file_handle = nullptr; /* callback source handle, for abort */
	bool reaping = false; /* Update is freeing this outside the mutex */
	/* Scratch reused by stream_decode_some / push_fill so neither
	 * the decode thread nor the audio callback allocates per fill.
	 * Each is touched by one thread at a time (prefill/seek join
	 * the decode thread first; push_fill runs only in render). */
	std::vector<float> decode_tmp;
	std::vector<int16_t> push_tmp;
};

struct HS_CHANNELGROUP {
	HS_SYSTEM* system = nullptr;
	std::string name;
	HS_CHANNELGROUP* parent = nullptr;
	std::vector<HS_CHANNELGROUP*> children;
	std::vector<HS_DSP*> dsps; /* processing order: tail .. head */
	float volume_target = 1.0f, volume_smooth = 1.0f;
	float pitch_target = 1.0f, pitch_smooth = 1.0f;
	float pan_target = 0.0f, pan_smooth = 0.0f;
	bool pan_set = false;
	std::vector<hscore::FadePoint> fades;
	bool released = false;
	std::vector<float> buf;
};

struct HS_CHANNEL {
	HS_SYSTEM* system = nullptr;
	HS_SOUND* sound = nullptr;
	HS_CHANNELGROUP* group = nullptr;
	std::vector<HS_DSP*> dsps;
	std::atomic<bool> paused{true};
	std::atomic<bool> playing{false};
	std::atomic<bool> stopped{false};
	HS_MODE mode = HS_LOOP_OFF;
	int loop_count = 0;
	float volume_target = 1.0f, volume_smooth = 1.0f;
	bool volume_ramp = true;
	float pitch_target = 1.0f;
	/* Mix matrix out(2) x in(1..2); identity default. */
	float matrix[2][2] = {{1, 0}, {0, 1}};
	float matrix_smooth[2][2] = {{1, 0}, {0, 1}};
	int matrix_in = 0; /* 0 = default */
	std::vector<hscore::FadePoint> fades;
	unsigned long long delay_start = 0, delay_end = 0;
	hscore::Resampler rs;
	double source_pos = 0.0; /* frames, for position reporting */
	bool ended = false;
	bool virtualised = false;
	/* Voice policy (hs_voice_policy.h), wired in render_block:
	 * priority class derived from the bus group ancestry at
	 * ranking time, same-source rank among active voices, and
	 * the 5 ms gain ramp across the real/virtual boundary so
	 * crossing it never clicks or chops. */
	int voice_priority = hsvoice::HS_PRIO_WORLD;
	int same_source_rank = 0;
	hsvoice::VoiceFade virt_fade;
	bool virt_was_real = false;
	/* Play order, for real-voice ranking tie-breaks: at equal score the
	 * newest voice wins, so a fresh player/UI sound is never the one
	 * virtualised by an older voice of the same loudness. */
	unsigned long long play_seq = 0;
	/* Silent-DSP skipping: blocks rendered through the chain while
	 * paused/virtualised/ended, and whether the chain is now being
	 * skipped because its tail measured silent (render_channel). */
	int dsp_silent_blocks = 0;
	int dsp_quiet_blocks = 0;
	bool dsp_skipped = false;
	std::vector<float> buf;
};

struct HS_SYSTEM {
	std::recursive_mutex mutex;
	int rate = 48000;
	int block = 512;
	int numblocks = 4;
	int max_channels = 512;
	int software_channels = 64;
	HS_OUTPUTTYPE output = HS_OUTPUTTYPE_AUTODETECT;
	bool initialized = false;
	bool stream_from_update = false;
	unsigned int stream_buffer_ms = 400;
	HS_CHANNELGROUP* master = nullptr;
	std::vector<HS_CHANNEL*> channels;
	std::vector<HS_CHANNELGROUP*> groups;
	std::vector<HS_DSP*> dsps;
	std::vector<HS_SOUND*> sounds;
	std::atomic<unsigned long long> clock{0};
	std::vector<float> mix_buf;
	/* Render/Update scratch, sized once: the audio callback and
	 * the offline renderer allocate nothing per block. ranked is
	 * only touched under mutex in render_block. */
	std::vector<HS_CHANNEL*> ranked_scratch;
	unsigned long long next_play_seq = 1;
	std::vector<float> update_buf;
	std::vector<int16_t> update_pcm;
	/* Offline wav writer. */
	std::string wav_path;
	std::FILE* wav_file = nullptr;
	unsigned long long wav_frames = 0;
	/* CPU accounting. */
	std::atomic<unsigned long long> render_us_total{0};
	std::atomic<unsigned long long> render_blocks{0};
	std::atomic<unsigned long long> underruns{0};
	/* Output-device health, written by the WASAPI/SDL output path
	 * and read by the diagnostic line: padding found empty at a
	 * fill event (the device starved), the slowest single render
	 * block, device recoveries, and any partial block that ever
	 * reached render_block (must stay zero: the spatialiser frame
	 * is the full block, a 480-frame partial is the 100 Hz buzz
	 * measured on Jardel's recording, 2026-12-21). */
	std::atomic<unsigned long long> out_padding_zero{0};
	std::atomic<unsigned long long> out_render_max_us{0};
	std::atomic<unsigned long long> out_recoveries{0};
	std::atomic<unsigned long long> partial_blocks{0};
	/* Reap candidates marked under the mutex, freed by Update
	 * under a time budget; leftovers wait here for the next call
	 * instead of stalling the game thread (and, through the graph
	 * mutex, the audio thread) for an unbounded join/shrink. */
	std::vector<HS_DSP*> dsp_reap_pending;
	std::vector<HS_SOUND*> snd_reap_pending;
	/* Devices (indices are list positions at call time). */
	int out_device_index = 0;
	int in_device_index = 0;
#if defined(HS_CORE_WITH_SDL3)
	SDL_AudioStream* out_stream = nullptr;
	SDL_AudioDeviceID out_device = 0;
	SDL_AudioStream* rec_stream = nullptr;
	HS_SOUND* rec_sound = nullptr;
	bool sdl_audio_init = false;
#endif
#if defined(_WIN32)
	void* wasapi_state = nullptr;
#endif
	bool recording = false;
	unsigned long long record_pos = 0;
};

namespace hscore {

static void render_block(HS_SYSTEM* sys, float* out, int frames);
static void free_dsp(HS_DSP* d);
static void free_sound(HS_SOUND* s);
static void free_group(HS_CHANNELGROUP* g);
static void free_channel(HS_CHANNEL* c);

static float group_pitch(HS_CHANNELGROUP* g) {
	float p = 1.0f;
	for (HS_CHANNELGROUP* x = g; x; x = x->parent) p *= x->pitch_smooth;
	return p;
}

/* Read one source frame (interleaved, sound channels) at absolute frame
 * index. Returns false past the end of a non-looping source. */
static bool source_frame(HS_CHANNEL* ch, int64_t idx, float* dst) {
	HS_SOUND* s = ch->sound;
	int nch = s->channels;
	if (!s->is_stream && !s->openuser) {
		int64_t len = (int64_t)(s->pcm.size() / (size_t)std::max(1, nch));
		if (len <= 0) return false;
		if (idx < 0) idx = 0;
		if (idx >= len) {
			if (ch->mode & HS_LOOP_NORMAL) idx %= len;
			else return false;
		}
		for (int c = 0; c < nch; c++) dst[c] = s->pcm[(size_t)idx * nch + c];
		return true;
	}
	if (s->openuser) {
		/* Push PCM / microphone ring: always readable, silence where
		 * nothing was written yet; position wraps the ring. */
		if (s->ring_frames == 0) { for (int c = 0; c < nch; c++) dst[c] = 0; return true; }
		int64_t i = ((idx % (int64_t)s->ring_frames) + (int64_t)s->ring_frames)
			% (int64_t)s->ring_frames;
		for (int c = 0; c < nch; c++)
			dst[c] = s->ring[(size_t)i * nch + c] / 32768.0f;
		return true;
	}
	/* Stream ring: idx is absolute in stream frames. */
	unsigned long long written = s->sring_written.load(std::memory_order_acquire);
	unsigned long long base = written > s->sring_cap ? written - s->sring_cap : 0;
	if (idx < (int64_t)base || idx >= (int64_t)written) {
		if (s->stream_eof.load() && idx >= (int64_t)written &&
				!(ch->mode & HS_LOOP_NORMAL)) return false;
		for (int c = 0; c < nch; c++) dst[c] = 0.0f;
		return true; /* underrun: silence, never a click of garbage */
	}
	size_t slot = (size_t)(idx % (int64_t)s->sring_cap);
	for (int c = 0; c < nch; c++) dst[c] = s->sring[slot * nch + c];
	return true;
}

static void stream_decode_some(HS_SOUND* s, size_t want_frames);
static void stream_thread_main(HS_SOUND* s) {
	while (!s->decode_stop.load()) {
		/* Signed on purpose: if the render cursor ever passes the
		 * decode cursor (decode thread starved past the ring
		 * headroom, e.g. the decoder reopen at a loop point on a
		 * busy Windows machine), written - read in unsigned wraps
		 * to a huge "buffered" and this thread slept forever:
		 * the stream went silent at the end of the track and
		 * never looped, while the channel still reported
		 * playing (menu music, Jardel 2026-12-21). */
		int64_t buffered = (int64_t)s->sring_written.load()
			- (int64_t)s->sring_read.load();
		if (s->stream_eof.load()) {
			/* A looping stream must not die at EOF: if the
			 * restart inside stream_decode_some failed once
			 * (transient seek/read failure), retry here
			 * instead of exiting and leaving silence. */
			if (!s->loop_stream.load()) break;
			s->stream_eof.store(false);
			stream_decode_some(s, s->sring_cap / 4);
			if (s->stream_eof.load()) {
				std::unique_lock<std::mutex> lk(s->decode_mutex);
				s->decode_cv.wait_for(lk,
					std::chrono::milliseconds(50));
			}
			continue;
		}
		if (buffered < (int64_t)(s->sring_cap * 3 / 4)) {
			stream_decode_some(s, s->sring_cap / 4);
		} else {
			std::unique_lock<std::mutex> lk(s->decode_mutex);
			s->decode_cv.wait_for(lk, std::chrono::milliseconds(5));
		}
	}
}
/* Decode threads feed a 400 ms ring against an MMCSS Pro Audio
 * render thread and a busy game thread; on Windows give them a
 * notch of priority so a loop-point decoder reopen is not
 * starved past the ring headroom. */
static void start_decode_thread(HS_SOUND* s) {
	s->decode_thread = std::thread(stream_thread_main, s);
#if defined(_WIN32)
	SetThreadPriority((HANDLE)s->decode_thread.native_handle(),
		THREAD_PRIORITY_ABOVE_NORMAL);
#endif
}
static void stream_decode_some(HS_SOUND* s, size_t want_frames) {
	if (!s->decoder || s->stream_eof.load()) return;
	if (s->decode_tmp.size() < want_frames * (size_t)s->channels)
		s->decode_tmp.resize(want_frames * (size_t)s->channels);
	float* tmp = s->decode_tmp.data();
	size_t got = s->decoder->read_frames(tmp, want_frames);
	/* Looping stream at EOF: restart the decoder and keep
	 * appending to the ring at the same absolute position, so
	 * the channel never sees a gap, a click or silence. A
	 * partial final chunk (got < want) restarts in this same
	 * call too, so the reopen work starts one decode chunk
	 * earlier instead of after a short fill. Bounded restarts:
	 * a file that still reads zero after seeking to zero is
	 * empty/corrupt and ends. */
	for (int restarts = 0; got < want_frames && restarts < 4
			&& s->loop_stream.load()
			&& s->decoder->seek_frame(0); restarts++) {
		size_t more = s->decoder->read_frames(
			tmp + got * (size_t)s->channels, want_frames - got);
		if (more == 0) break;
		got += more;
	}
	if (got == 0) { s->stream_eof.store(true); return; }
	unsigned long long written = s->sring_written.load();
	for (size_t i = 0; i < got; i++) {
		size_t slot = (size_t)((written + i) % s->sring_cap);
		for (int c = 0; c < s->channels; c++)
			s->sring[slot * s->channels + c] = tmp[i * s->channels + c];
	}
	s->sring_written.store(written + got, std::memory_order_release);
}
static void push_fill(HS_SOUND* s) {
	/* Voice-chat PCM callback: ask it to fill one chunk of the ring. */
	if (!s->ex.pcmreadcallback || s->ring_frames == 0) return;
	size_t chunk = s->ring_frames / 4;
	if (s->push_tmp.size() < chunk * (size_t)s->channels)
		s->push_tmp.assign(chunk * (size_t)s->channels, 0);
	int16_t* tmp = s->push_tmp.data();
	std::fill(tmp, tmp + chunk * (size_t)s->channels, (int16_t)0);
	s->ex.pcmreadcallback(s, tmp,
		(unsigned int)(chunk * (size_t)s->channels * sizeof(int16_t)));
	unsigned long long written = s->ring_written.load();
	for (size_t i = 0; i < chunk; i++) {
		size_t slot = (size_t)((written + i) % s->ring_frames);
		for (int c = 0; c < s->channels; c++)
			s->ring[slot * s->channels + c] = tmp[i * s->channels + c];
	}
	s->ring_written.store(written + chunk, std::memory_order_release);
}
} /* namespace hscore */

namespace hscore {

/* Run one DSP over interleaved stereo in place. Custom DSPs get the
 * channel format their descriptor asked for (spatialiser: 2 in). */
static void run_dsp(HS_SYSTEM* sys, HS_DSP* d, float* buf, int frames) {
	if (d->released) return;
	if (d->custom) {
		int inch = d->desc.inchannels ? d->desc.inchannels : 2;
		int outch = d->desc.outchannels ? d->desc.outchannels : inch;
		if ((int)d->scratch_in.size() < frames * inch)
			d->scratch_in.resize((size_t)frames * inch);
		if ((int)d->scratch_out.size() < frames * outch)
			d->scratch_out.resize((size_t)frames * outch);
		for (int i = 0; i < frames; i++) {
			if (inch == 1) d->scratch_in[i] = 0.5f * (buf[i * 2] + buf[i * 2 + 1]);
			else for (int c = 0; c < inch; c++)
				d->scratch_in[i * inch + c] = buf[i * 2 + std::min(c, 1)];
		}
		HS_DSP_BUFFER in{inch, d->scratch_in.data()};
		HS_DSP_BUFFER out{outch, d->scratch_out.data()};
		std::fill(d->scratch_out.begin(),
			d->scratch_out.begin() + (size_t)frames * outch, 0.0f);
		if (d->desc.process)
			d->desc.process(&d->state, (unsigned int)frames, &in, &out);
		for (int i = 0; i < frames; i++) {
			if (outch == 1) {
				buf[i * 2] = buf[i * 2 + 1] = d->scratch_out[i];
			} else {
				buf[i * 2] = d->scratch_out[i * outch];
				buf[i * 2 + 1] = d->scratch_out[i * outch + 1];
			}
		}
	} else if (d->fx) {
		d->fx->process(buf, frames, 2);
	}
	(void)sys;
}
static void run_chain(HS_SYSTEM* sys, std::vector<HS_DSP*>& chain,
		float* buf, int frames) {
	for (HS_DSP* d : chain) run_dsp(sys, d, buf, frames);
}
/* Group chain split at the fader: head=false runs TAIL/numeric
 * DSPs (pre-fader), head=true runs HEAD DSPs (post-fader). */
static void run_chain_side(HS_SYSTEM* sys, std::vector<HS_DSP*>& chain,
		float* buf, int frames, bool head) {
	for (HS_DSP* d : chain)
		if (d->head == head) run_dsp(sys, d, buf, frames);
}

/* Render one channel into its stereo buffer (not yet summed). */
static void render_channel(HS_SYSTEM* sys, HS_CHANNEL* ch, int frames,
		unsigned long long block_clock, float parent_pitch) {
	if ((int)ch->buf.size() < frames * 2) ch->buf.resize((size_t)frames * 2);
	std::fill(ch->buf.begin(), ch->buf.begin() + (size_t)frames * 2, 0.0f);
	/* A voice that just lost its real slot keeps rendering
	 * while its policy fade ramps to zero (~5 ms); only then
	 * does it take the silent path below. A voice that just
	 * regained a slot ramps back up in the sample loop. */
	if (!ch->virtualised) ch->virt_was_real = true;
	ch->virt_fade.set_real(!ch->virtualised);
	/* Born virtualised (cap already full at play): stays
	 * silent, no fade-out blip of a voice never heard. */
	const bool fading_out = ch->virtualised && ch->virt_was_real &&
		!ch->virt_fade.settled();
	const bool silent_voice = ch->paused.load() || ch->stopped.load() ||
		ch->ended || (ch->virtualised && !fading_out);
	if (silent_voice) {
		if (ch->virtualised && !ch->paused.load() &&
				!ch->stopped.load() && !ch->ended && ch->sound) {
			/* Beyond the real-voice cap: position advances,
			 * samples are not rendered. */
			double step = (double)ch->sound->rate / sys->rate *
				ch->pitch_target * parent_pitch;
			ch->rs.pos += step * frames;
			ch->source_pos = ch->rs.pos;
			/* A virtualised one-shot must still END when its
			 * position passes the source length. It never did:
			 * measured 2026-12-21, 20/20 quiet one-shots past
			 * the 64-voice cap were still "playing" 4 s after a
			 * 1.5 s sound, so voices (and pool slots, which
			 * recycle on playing==false) leaked for the whole
			 * session and the active count only grew, pushing
			 * ever more sounds -- the player's included -- into
			 * virtualisation. Loops wrap (memory) or keep their
			 * absolute stream cursor; they end only by stop. */
			HS_SOUND* vs = ch->sound;
			int64_t vlen = -1;
			if (!vs->is_stream && !vs->openuser && vs->channels > 0)
				vlen = (int64_t)(vs->pcm.size() / (size_t)vs->channels);
			else if (vs->is_stream && !vs->openuser)
				vlen = vs->length_frames;
			if (vlen > 0) {
				if (ch->mode & HS_LOOP_NORMAL) {
					if (!vs->is_stream && ch->rs.pos >= (double)vlen)
						ch->rs.pos = std::fmod(ch->rs.pos, (double)vlen);
				} else if (ch->rs.pos >= (double)vlen) {
					ch->ended = true;
					ch->playing.store(false);
				}
			} else if (vs->is_stream && !vs->openuser
					&& vs->stream_eof.load()
					&& !(ch->mode & HS_LOOP_NORMAL)
					&& ch->rs.pos >= (double)vs->sring_written.load()) {
				ch->ended = true;
				ch->playing.store(false);
			}
		}
		/* Paused/virtualised/ended: the DSP chain runs on silence
		 * only while its tail is measurably alive. It used to run
		 * forever for every such channel - ended footsteps and
		 * paused loops each paying a full HRTF convolution per
		 * block, which is exactly the load that pushes the mixer
		 * past its deadline and cuts the sounds that ARE playing.
		 * The chain keeps running for a grace of blocks and until
		 * its own output measures below -90 dBFS for a run of
		 * blocks, so reverb/HRTF tails ring out untouched; only
		 * then is it skipped, writing the same digital silence it
		 * Minimum grace is 8 silent + 4 quiet blocks (~128 ms):
		 * walking churns one-shots (footsteps), and at the old
		 * 48-block minimum every ended step kept a full HRTF
		 * convolution running on silence for half a second, a
		 * load that exists only while moving. The peak guard
		 * below is unchanged, so an audible tail still rings.
		 * was already producing. The reflection pool is fed
		 * through the chain while it runs and rings out in the
		 * world DSP after, so skipping the feed does not cut the
		 * room tail. Resuming resets the counters below. */
		if (!ch->dsp_skipped) {
			run_chain(sys, ch->dsps, ch->buf.data(), frames);
			float peak = 0.0f;
			for (int i = 0; i < frames * 2; i++) {
				float a = ch->buf[i] < 0.0f ? -ch->buf[i]
					: ch->buf[i];
				if (a > peak) peak = a;
			}
			ch->dsp_silent_blocks++;
			if (peak < 3.0e-5f) ch->dsp_quiet_blocks++;
			else ch->dsp_quiet_blocks = 0;
			if ((ch->dsp_silent_blocks >= 8 &&
					ch->dsp_quiet_blocks >= 4) ||
					ch->dsp_silent_blocks >= 1024)
				ch->dsp_skipped = true;
		}
		return;
	}
	ch->dsp_silent_blocks = 0;
	ch->dsp_quiet_blocks = 0;
	ch->dsp_skipped = false;
	HS_SOUND* s = ch->sound;
	if (!s || s->released) { ch->ended = true; return; }
	/* Feed sources. */
	if (s->is_stream && s->decode_sync) {
		/* Signed, same underflow guard as the decode thread. */
		int64_t buffered = (int64_t)s->sring_written.load()
			- (int64_t)s->sring_read.load();
		if (buffered < (int64_t)(s->sring_cap * 3 / 4))
			stream_decode_some(s, s->sring_cap / 4);
	}
	/* Stream underrun hold: never advance the render cursor
	 * past what the decoder has written. Advancing through
	 * silence is what let read overtake written and wedge the
	 * decode thread (see stream_thread_main); holding here
	 * turns a decode stall into a short gap at the exact loop
	 * point and playback resumes sample-exact when decoding
	 * catches up. A stream that truly ended (EOF with no loop
	 * restart) ends the channel honestly instead of reporting
	 * playing silence forever. */
	if (s->is_stream && !s->openuser && s->sring_cap > 0
			&& ch->rs.pos >= (double)s->sring_written.load()
				- (s->stream_eof.load() ? 0.0 : 64.0)) {
		if (s->stream_eof.load()) {
			ch->ended = true;
			ch->playing.store(false);
		}
		run_chain(sys, ch->dsps, ch->buf.data(), frames);
		return;
	}
	if (s->openuser && s->ex.pcmreadcallback) {
		unsigned long long written = s->ring_written.load();
		if ((double)written - ch->rs.pos < (double)s->ring_frames * 0.75)
			push_fill(s);
	}
	const float vol_coef = smooth_coef(5.0, sys->rate);
	const float pitch_coef = smooth_coef(10.0, sys->rate);
	const float mat_coef = smooth_coef(5.0, sys->rate);
	double base_rate = (double)s->rate / (double)sys->rate;
	float frame_in[2];
	for (int i = 0; i < frames; i++) {
		unsigned long long now = block_clock + (unsigned long long)i;
		if (ch->delay_start && now < ch->delay_start) continue;
		if (ch->delay_end && now >= ch->delay_end) { ch->ended = true; break; }
		/* Smooth pitch: slides (car engine) never step. */
		float target_pitch = ch->pitch_target * parent_pitch;
		ch->rs.pitch_smooth += (target_pitch - ch->rs.pitch_smooth) * pitch_coef;
		double step = base_rate * (double)ch->rs.pitch_smooth;
		double cutoff = step > 1.0 ? 1.0 / step : 1.0;
		cutoff *= 0.92; /* guard band */
		int64_t center = (int64_t)std::floor(ch->rs.pos);
		double frac = ch->rs.pos - (double)center;
		bool direct = (step == 1.0) && !s->is_stream && !s->openuser &&
			!s->pcm.empty();
		const float* kern = direct ? nullptr
			: ch->rs.kernel_for(frac, cutoff);
		float acc[2] = {0, 0};
		bool any = false;
		if (!s->is_stream && !s->openuser && !s->pcm.empty()) {
			/* Fast path: decoded sample, direct pointer reads. */
			int64_t len = (int64_t)(s->pcm.size() / (size_t)s->channels);
			const float* pcm = s->pcm.data();
			bool loop = (ch->mode & HS_LOOP_NORMAL) != 0;
			if (!kern) {
				int64_t idx = center;
				if (idx < 0) idx = 0;
				if (idx >= len) {
					if (loop) idx %= len;
				}
				if (idx < len) {
					any = true;
					acc[0] = pcm[(size_t)idx * s->channels];
					acc[1] = pcm[(size_t)idx * s->channels +
						(s->channels > 1 ? 1 : 0)];
				}
			} else for (int t = 0; t < Resampler::TAPS; t++) {
				int64_t idx = center - Resampler::TAPS / 2 + 1 + t;
				if (idx < 0) idx = 0;
				if (idx >= len) {
					if (loop) idx %= len;
					else continue;
				}
				any = true;
				float k = kern[t];
				acc[0] += k * pcm[(size_t)idx * s->channels];
				acc[1] += k * pcm[(size_t)idx * s->channels +
					(s->channels > 1 ? 1 : 0)];
			}
		} else {
			for (int t = 0; t < Resampler::TAPS; t++) {
				int64_t idx = center - Resampler::TAPS / 2 + 1 + t;
				if (source_frame(ch, idx, frame_in)) {
					any = true;
					float k = kern[t];
					acc[0] += k * frame_in[0];
					acc[1] += k * frame_in[s->channels > 1 ? 1 : 0];
				}
			}
		}
		if (!any) { ch->ended = true; break; }
		/* Mix matrix (pan for non-positioned sounds), smoothed. */
		float m00, m01, m10, m11;
		if (ch->matrix_in == 1) {
			m00 = ch->matrix[0][0]; m10 = ch->matrix[1][0];
			m01 = m11 = 0;
		} else if (ch->matrix_in == 2) {
			m00 = ch->matrix[0][0]; m01 = ch->matrix[0][1];
			m10 = ch->matrix[1][0]; m11 = ch->matrix[1][1];
		} else if (s->channels == 1) {
			m00 = 1; m10 = 1; m01 = m11 = 0;
		} else {
			m00 = 1; m11 = 1; m01 = m10 = 0;
		}
		float* ms = &ch->matrix_smooth[0][0];
		float mt[4] = {m00, m01, m10, m11};
		for (int k = 0; k < 4; k++) ms[k] += (mt[k] - ms[k]) * mat_coef;
		float in0 = acc[0], in1 = (s->channels > 1) ? acc[1] : acc[0];
		float out0 = ms[0] * in0 + ms[1] * in1;
		float out1 = ms[2] * in0 + ms[3] * in1;
		/* Volume + fade, per sample. */
		if (ch->volume_ramp)
			ch->volume_smooth += (ch->volume_target - ch->volume_smooth) * vol_coef;
		else ch->volume_smooth = ch->volume_target;
		float g = ch->volume_smooth * ch->virt_fade.step(sys->rate) *
			(ch->fades.empty() ? 1.0f : fade_gain(ch->fades, now));
		ch->buf[i * 2] = out0 * g;
		ch->buf[i * 2 + 1] = out1 * g;
		ch->rs.pos += step;
		ch->source_pos = s->is_stream && !s->openuser
			? (double)s->stream_base_frame + ch->rs.pos : ch->rs.pos;
		if (s->is_stream) {
			/* Clamp to written: the decode thread's buffered
			 * math must never see read ahead of written. */
			unsigned long long rp =
				(unsigned long long)std::max(0.0, ch->rs.pos);
			unsigned long long wp = s->sring_written.load(
				std::memory_order_relaxed);
			s->sring_read.store(rp < wp ? rp : wp,
				std::memory_order_relaxed);
		}
		/* End of a non-looping sample. */
		if (!s->is_stream && !s->openuser && !(ch->mode & HS_LOOP_NORMAL)) {
			int64_t len = (int64_t)(s->pcm.size() /
				(size_t)std::max(1, s->channels));
			if (ch->rs.pos >= (double)len) { ch->ended = true; break; }
		}
	}
	run_chain(sys, ch->dsps, ch->buf.data(), frames);
	if (ch->ended) ch->playing.store(false);
}

/* Render a group subtree into buf (stereo, summed), then its DSP chain,
 * pan and volume. Children first, exactly like the measured graph. */
static void render_group(HS_SYSTEM* sys, HS_CHANNELGROUP* g, float* buf,
		int frames, unsigned long long block_clock, float parent_pitch) {
	std::fill(buf, buf + (size_t)frames * 2, 0.0f);
	float pitch = parent_pitch * g->pitch_smooth;
	for (HS_CHANNELGROUP* c : g->children) {
		if (c->released) continue;
		if ((int)c->buf.size() < frames * 2) c->buf.resize((size_t)frames * 2);
		render_group(sys, c, c->buf.data(), frames, block_clock, pitch);
		for (int i = 0; i < frames * 2; i++) buf[i] += c->buf[i];
	}
	for (HS_CHANNEL* ch : sys->channels) {
		if (ch->group != g || ch->stopped.load()) continue;
		render_channel(sys, ch, frames, block_clock, pitch);
		for (int i = 0; i < frames * 2; i++) buf[i] += ch->buf[i];
	}
	run_chain_side(sys, g->dsps, buf, frames, false);
	/* Pan (equal power) + volume + fade, per sample smoothed. Master
	 * volume lives here too: the empty-master rule means no EQ/limiter
	 * is ever added by this core. HEAD DSPs run after this fader. */
	const float coef = smooth_coef(5.0, sys->rate);
	for (int i = 0; i < frames; i++) {
		g->volume_smooth += (g->volume_target - g->volume_smooth) * coef;
		g->pitch_smooth += (g->pitch_target - g->pitch_smooth) *
			smooth_coef(10.0, sys->rate);
		float gl = 1.0f, gr = 1.0f;
		if (g->pan_set) {
			g->pan_smooth += (g->pan_target - g->pan_smooth) * coef;
			float a = (g->pan_smooth * 0.5f + 0.5f) * 1.57079632679f;
			gl = std::cos(a) * 1.41421356f;
			gr = std::sin(a) * 1.41421356f;
		}
		float fg = g->fades.empty() ? 1.0f : fade_gain(g->fades, block_clock + (unsigned long long)i);
		buf[i * 2] *= g->volume_smooth * gl * fg;
		buf[i * 2 + 1] *= g->volume_smooth * gr * fg;
	}
	run_chain_side(sys, g->dsps, buf, frames, true);
}

static void render_block(HS_SYSTEM* sys, float* out, int frames) {
	auto t0 = std::chrono::steady_clock::now();
	if (frames != sys->block)
		sys->partial_blocks.fetch_add(1,
			std::memory_order_relaxed);
	std::lock_guard<std::recursive_mutex> lk(sys->mutex);
	unsigned long long block_clock = sys->clock.load();
	/* Real-voice cap: loudest software_channels voices render, the
	 * rest virtualise. Re-ranked per block; hysteresis via volume.
	 * Score is not raw volume: a one-shot (footstep, wall, door,
	 * inventory, camera -- the player's own sounds) counts 4x its
	 * volume against an established loop (ambience, music, world
	 * machines), because the loop is still there next block and the
	 * one-shot, once virtualised, is gone for its whole length --
	 * exactly the cuts Jardel reported on 2026-12-21 while ambience
	 * and signs kept sounding. A truly quiet distant one-shot still
	 * loses to a loud loop. Ties go to the newest voice. */
	{
		int active = 0;
		for (HS_CHANNEL* ch : sys->channels)
			if (!ch->paused.load() && !ch->stopped.load() && !ch->ended)
				active++;
		if (active > sys->software_channels) {
			/* Member scratch under the graph mutex: a fresh
			 * vector here reallocated ~7 times per block
			 * (measured 9 allocs/block at 100 voices). */
			std::vector<HS_CHANNEL*>& ranked = sys->ranked_scratch;
			ranked.clear();
			for (HS_CHANNEL* ch : sys->channels)
				if (!ch->paused.load() && !ch->stopped.load() && !ch->ended)
					ranked.push_back(ch);
			/* Voice policy (hs_voice_policy.h): priority
			 * class from the bus group ancestry (ui/state
			 * critical, voice/radio player, ambience/music
			 * loops background, everything else neutral
			 * world), +3 dB hysteresis for voices that are
			 * real right now so borderline voices stop
			 * swapping slots every block (heard as
			 * chopping), and a 1/sqrt(n) soft cap on
			 * simultaneous copies of the same source so
			 * identical loops yield slots to different
			 * sounds. Neutral world one-shots score exactly
			 * as before (volume x 4). */
			for (size_t i = 0; i < ranked.size(); i++) {
				HS_CHANNEL* c = ranked[i];
				int prio = hsvoice::HS_PRIO_WORLD;
				for (HS_CHANNELGROUP* g = c->group; g;
						g = g->parent) {
					if (g->name == "ui" ||
							g->name == "state") {
						prio = hsvoice::HS_PRIO_CRITICAL;
						break;
					}
					if (g->name == "voice" ||
							g->name == "radio") {
						prio = hsvoice::HS_PRIO_PLAYER;
						break;
					}
					if ((g->name == "ambience" ||
							g->name == "music") &&
							(c->mode & HS_LOOP_NORMAL)) {
						prio = hsvoice::HS_PRIO_BACKGROUND;
						break;
					}
				}
				c->voice_priority = prio;
				int rank = 0;
				for (size_t j = 0; j < i; j++)
					if (ranked[j]->sound == c->sound &&
							c->sound)
						rank++;
				c->same_source_rank = rank;
			}
			auto voice_score = [](HS_CHANNEL* c) {
				return hsvoice::voice_score(
					c->volume_target,
					(c->mode & HS_LOOP_NORMAL) != 0,
					c->voice_priority,
					!c->virtualised,
					c->same_source_rank);
			};
			std::nth_element(ranked.begin(),
				ranked.begin() + sys->software_channels, ranked.end(),
				[&](HS_CHANNEL* a, HS_CHANNEL* b) {
					float sa = voice_score(a), sb = voice_score(b);
					if (sa != sb) return sa > sb;
					return a->play_seq > b->play_seq;
				});
			for (size_t i = 0; i < ranked.size(); i++)
				ranked[i]->virtualised =
					(int)i >= sys->software_channels;
		} else {
			for (HS_CHANNEL* ch : sys->channels) ch->virtualised = false;
		}
	}
	if (sys->master)
		render_group(sys, sys->master, out, frames, block_clock, 1.0f);
	else
		std::fill(out, out + (size_t)frames * 2, 0.0f);
	/* Final safety ceiling (Jardel, 2026-12-21: entering the
	 * world produced a very loud short-circuit noise). Hard
	 * clipping at 0 dBFS let a stacked mix sit at full scale
	 * as harsh noise. Now a soft knee above -6 dBFS bends
	 * toward a -1 dBFS ceiling (0.891): nothing can ever
	 * reach full scale, and normal levels below the knee are
	 * bit-transparent. Non-finite samples become silence. */
	for (int i = 0; i < frames * 2; i++) {
		float x = out[i];
		if (!std::isfinite(x)) { out[i] = 0.0f; continue; }
		float ax = x < 0.0f ? -x : x;
		if (ax > 0.5f) {
			float over = ax - 0.5f;
			float bent = 0.5f + 0.391f * (over / (over + 0.391f));
			out[i] = x < 0.0f ? -bent : bent;
		}
	}
	sys->clock.store(block_clock + (unsigned long long)frames);
	auto us = (unsigned long long)std::chrono::duration_cast<
		std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
	sys->render_us_total.fetch_add(us);
	sys->render_blocks.fetch_add(1);
	{
		unsigned long long prev =
			sys->out_render_max_us.load(std::memory_order_relaxed);
		while (us > prev && !sys->out_render_max_us.compare_exchange_weak(
				prev, us, std::memory_order_relaxed)) {}
	}
	double budget_us = 1000000.0 * frames / sys->rate;
	if ((double)us > budget_us) sys->underruns.fetch_add(1);
}
} /* namespace hscore */

namespace hscore {
/* Output ring between the mixer and the device.
 *
 * The device asks for its own period - WASAPI shared mode asks for
 * 480 frames (10 ms at 48 kHz), SDL asks for whatever its stream
 * wants - but the spatialiser frame is the full mixer block (512).
 * Handing the device period straight to render_block ran the whole
 * DSP graph in 480-frame partial blocks: Steam Audio advances by
 * its own 512 frame, so every block drifted the convolution state,
 * and the result measured on Jardel's Windows recording
 * (2026-12-21) was a buffer repeating at exactly 480 samples, a
 * 100 Hz comb - the "short-circuit" buzz - plus footsteps cut in
 * half when the graph missed its deadline.
 *
 * So the device never sizes a render again: render always happens
 * in whole blocks into this ring, and the device copies out
 * exactly the frames it asked for. The ring holds a few blocks;
 * the copy is the only per-device-period work besides the renders
 * themselves. */
struct OutputRing {
	std::vector<float> buf; /* interleaved stereo, cap frames */
	std::vector<float> scratch; /* one block, for wrap renders */
	int cap = 0;
	int read_pos = 0;
	int count = 0;
	unsigned long long renders = 0;
	void init(int block) {
		cap = block * 8;
		buf.assign((size_t)cap * 2, 0.0f);
		scratch.assign((size_t)block * 2, 0.0f);
		read_pos = 0;
		count = 0;
		renders = 0;
	}
};
/* Copy `frames` stereo frames to out, rendering whole blocks
 * (render(block_frames, dst)) until the ring can cover the ask.
 * render is only ever called with exactly `block` frames. */
template <typename Render>
static void ring_pull(OutputRing& ring, int block, Render&& render,
		float* out, int frames) {
	if (ring.cap < block * 2) ring.init(block);
	if (frames + block > ring.cap) {
		/* A device ask bigger than the ring (a stalled WASAPI
		 * thread can face the whole 4800-frame buffer): grow,
		 * preserving the unread frames, never overwrite them. */
		int new_cap = frames + block * 2;
		std::vector<float> grown((size_t)new_cap * 2, 0.0f);
		for (int i = 0; i < ring.count; i++) {
			int src = (ring.read_pos + i) % ring.cap;
			grown[(size_t)i * 2] = ring.buf[(size_t)src * 2];
			grown[(size_t)i * 2 + 1] =
				ring.buf[(size_t)src * 2 + 1];
		}
		ring.buf.swap(grown);
		ring.cap = new_cap;
		ring.read_pos = 0;
	}
	while (ring.count < frames) {
		int write_pos = (ring.read_pos + ring.count) % ring.cap;
		if (ring.cap - write_pos >= block) {
			render(block, ring.buf.data() + (size_t)write_pos * 2);
		} else {
			render(block, ring.scratch.data());
			int first = ring.cap - write_pos;
			std::copy(ring.scratch.begin(),
				ring.scratch.begin() + (size_t)first * 2,
				ring.buf.begin() + (size_t)write_pos * 2);
			std::copy(ring.scratch.begin() + (size_t)first * 2,
				ring.scratch.begin() + (size_t)block * 2,
				ring.buf.begin());
		}
		ring.count += block;
		ring.renders++;
	}
	int first = std::min(frames, ring.cap - ring.read_pos);
	std::copy(ring.buf.begin() + (size_t)ring.read_pos * 2,
		ring.buf.begin() + (size_t)(ring.read_pos + first) * 2, out);
	if (frames > first)
		std::copy(ring.buf.begin(),
			ring.buf.begin() + (size_t)(frames - first) * 2,
			out + (size_t)first * 2);
	ring.read_pos = (ring.read_pos + frames) % ring.cap;
	ring.count -= frames;
}
static void wav_write_header(HS_SYSTEM* sys) {
	if (!sys->wav_file) return;
	std::fseek(sys->wav_file, 0, SEEK_SET);
	unsigned int data = (unsigned int)(sys->wav_frames * 2 * 2);
	auto w32 = [&](unsigned int v) { std::fwrite(&v, 4, 1, sys->wav_file); };
	auto w16 = [&](unsigned short v) { std::fwrite(&v, 2, 1, sys->wav_file); };
	std::fwrite("RIFF", 1, 4, sys->wav_file); w32(36 + data);
	std::fwrite("WAVEfmt ", 1, 8, sys->wav_file); w32(16); w16(1); w16(2);
	w32((unsigned int)sys->rate); w32((unsigned int)sys->rate * 4);
	w16(4); w16(16);
	std::fwrite("data", 1, 4, sys->wav_file); w32(data);
}
/* Last output-open failure, in words: stage plus the backend error.
   A bare false here muted a whole game with no diagnosable reason
   (New World, 2026-12-21), so every failure path records exactly
   what the backend said. Declared unconditionally: the engine reads
   it on every platform, including a build with neither backend. */
static std::string g_hs_last_output_error;
#if defined(_WIN32)
#include "hs_wasapi.h"
static bool hs_open_output(HS_SYSTEM* sys) {
	return wasapi_open_output(sys);
}
static void hs_close_output(HS_SYSTEM* sys) {
	wasapi_close_output(sys);
}
#endif
#if defined(HS_CORE_WITH_SDL3)
static void SDLCALL sdl_out_cb(void* userdata, SDL_AudioStream* stream,
		int additional, int /*total*/) {
	HS_SYSTEM* sys = (HS_SYSTEM*)userdata;
	int frames = additional / (int)(sizeof(float) * 2);
	if (frames <= 0) return;
	/* Through the output ring: SDL's ask never sizes a render, so
	 * the spatialiser only ever sees whole blocks (see OutputRing).
	 * The old code rendered a partial final block whenever the ask
	 * was not a multiple of the block - the same 480-frame defect
	 * as the WASAPI path. */
	static thread_local OutputRing ring;
	static thread_local std::vector<float> buf;
	if ((int)buf.size() < frames * 2) buf.resize((size_t)frames * 2);
	ring_pull(ring, sys->block,
		[sys](int n, float* dst) { render_block(sys, dst, n); },
		buf.data(), frames);
	SDL_PutAudioStreamData(stream, buf.data(),
		frames * 2 * (int)sizeof(float));
}
static bool hs_open_output(HS_SYSTEM* sys) {
	if (!sys->sdl_audio_init) {
		SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
			g_hs_last_output_error =
				std::string("SDL_InitSubSystem(audio): ")
				+ SDL_GetError();
			return false;
		}
		sys->sdl_audio_init = true;
	}
	int count = 0;
	SDL_AudioDeviceID* devs = SDL_GetAudioPlaybackDevices(&count);
	/* Candidates in order: the chosen/default device first,
	   then every other playback device the system lists. A
	   default device that is busy, exclusive-mode or gone must
	   not mute the game when another output works. For each
	   device, the engine format first, then the device native
	   format (SDL converts), so a format refusal is not fatal
	   either. */
	std::vector<SDL_AudioDeviceID> candidates;
	SDL_AudioDeviceID want = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
	if (devs && sys->out_device_index > 0 &&
			sys->out_device_index < count)
		want = devs[sys->out_device_index];
	candidates.push_back(want);
	if (devs) {
		for (int i = 0; i < count; i++)
			if (devs[i] != want) candidates.push_back(devs[i]);
		SDL_free(devs);
	}
	std::string errors;
	for (SDL_AudioDeviceID dev : candidates) {
		SDL_AudioSpec specs[2] = {
			{SDL_AUDIO_F32, 2, sys->rate},
			{SDL_AUDIO_F32, 2, sys->rate}};
		int nspecs = 1;
		SDL_AudioSpec native{};
		int native_frames = 0;
		if (dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK &&
				SDL_GetAudioDeviceFormat(dev, &native,
					&native_frames) && native.freq > 0) {
			specs[1] = native;
			nspecs = 2;
		}
		for (int k = 0; k < nspecs; k++) {
			SDL_ClearError();
			SDL_AudioStream* st = SDL_OpenAudioDeviceStream(
				dev, &specs[k], sdl_out_cb, sys);
			if (st) {
				sys->out_stream = st;
				sys->out_device =
					SDL_GetAudioStreamDevice(st);
				SDL_ResumeAudioStreamDevice(st);
				g_hs_last_output_error.clear();
				return true;
			}
			if (!errors.empty()) errors += " | ";
			errors += "device " + std::to_string((unsigned int)dev)
				+ " format " + std::to_string(specs[k].freq)
				+ "Hz/" + std::to_string(specs[k].channels)
				+ "ch: " + SDL_GetError();
		}
	}
	g_hs_last_output_error = "SDL_OpenAudioDeviceStream: " + errors
		+ " (playback devices listed: " + std::to_string(count) + ")";
	return false;
}
static void hs_close_output(HS_SYSTEM* sys) {
	if (sys->out_stream) {
		SDL_DestroyAudioStream(sys->out_stream);
		sys->out_stream = nullptr;
	}
}
#endif
static void free_dsp(HS_DSP* d) {
	if (!d) return;
	if (d->custom && d->desc.release) d->desc.release(&d->state);
	delete d;
}
/* Stop the decode thread and wake a read blocked in the file
 * callbacks (a stalled radio station waits up to its 10 s read
 * deadline otherwise, and shutdown joined it for that long). */
static void abort_decode(HS_SOUND* s) {
	s->decode_stop.store(true);
	s->decode_cv.notify_all();
	if (s->ex.fileuserabort && s->file_handle)
		s->ex.fileuserabort(s->file_handle, s->ex.fileuserdata);
}
static void free_sound(HS_SOUND* s) {
	if (!s) return;
	abort_decode(s);
	if (s->decode_thread.joinable()) s->decode_thread.join();
	delete s;
}
static void free_group(HS_CHANNELGROUP* g) { delete g; }
static void free_channel(HS_CHANNEL* c) { delete c; }
static void detach_dsp(HS_SYSTEM* sys, HS_DSP* d) {
	for (HS_CHANNEL* ch : sys->channels)
		ch->dsps.erase(std::remove(ch->dsps.begin(), ch->dsps.end(), d),
			ch->dsps.end());
	for (HS_CHANNELGROUP* g : sys->groups)
		g->dsps.erase(std::remove(g->dsps.begin(), g->dsps.end(), d),
			g->dsps.end());
	d->in_graph = false;
}
} /* namespace hscore */

static HS_RESULT HS_System_Create(HS_SYSTEM** out, unsigned int /*version*/) {
	if (!out) return HS_ERR_INVALID_PARAM;
	*out = new HS_SYSTEM();
	return HS_OK;
}
static HS_RESULT HS_System_SetOutput(HS_SYSTEM* sys, HS_OUTPUTTYPE o) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	sys->output = o;
	return HS_OK;
}
static HS_RESULT HS_System_SetSoftwareChannels(HS_SYSTEM* sys, int n) {
	if (!sys || n <= 0) return HS_ERR_INVALID_PARAM;
	sys->software_channels = n;
	return HS_OK;
}
static HS_RESULT HS_System_GetSoftwareChannels(HS_SYSTEM* sys, int* n) {
	if (!sys || !n) return HS_ERR_INVALID_PARAM;
	*n = sys->software_channels;
	return HS_OK;
}
static HS_RESULT HS_System_SetStreamBufferSize(HS_SYSTEM* sys,
		unsigned int ms, HS_TIMEUNIT /*unit*/) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	sys->stream_buffer_ms = ms;
	return HS_OK;
}
static HS_RESULT HS_System_Init(HS_SYSTEM* sys, int maxchannels,
		HS_INITFLAGS flags, void* extradriverdata) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	/* Resampler kernel tables are built here, on the game thread,
	 * once per process, before any device callback can run. */
	hscore::Resampler::warm_tables();
	std::lock_guard<std::recursive_mutex> lk(sys->mutex);
	sys->max_channels = maxchannels > 0 ? maxchannels : 512;
	sys->ranked_scratch.reserve((size_t)sys->max_channels);
	sys->stream_from_update = (flags & HS_INIT_STREAM_FROM_UPDATE) != 0;
	sys->master = new HS_CHANNELGROUP();
	sys->master->system = sys;
	sys->master->name = "master";
	sys->master->buf.assign((size_t)sys->block * 2, 0.0f);
	sys->groups.push_back(sys->master);
	if (sys->output == HS_OUTPUTTYPE_WAVWRITER_NRT) {
		sys->wav_path = extradriverdata ? (const char*)extradriverdata : "";
		sys->wav_file = std::fopen(sys->wav_path.c_str(), "wb");
		if (!sys->wav_file) return HS_ERR_OUTPUT;
		hscore::wav_write_header(sys);
	} else if (sys->output == HS_OUTPUTTYPE_AUTODETECT) {
#if defined(HS_CORE_WITH_SDL3) || defined(_WIN32)
		if (!hscore::hs_open_output(sys)) return HS_ERR_OUTPUT;
#endif
	}
	sys->initialized = true;
	return HS_OK;
}
static HS_RESULT HS_System_Update(HS_SYSTEM* sys) {
	if (!sys || !sys->initialized) return HS_ERR_INVALID_PARAM;
	if (sys->output == HS_OUTPUTTYPE_WAVWRITER_NRT ||
			sys->output == HS_OUTPUTTYPE_NOSOUND_NRT) {
		if (sys->update_buf.size() < (size_t)sys->block * 2)
			sys->update_buf.assign((size_t)sys->block * 2, 0.0f);
		std::vector<float>& buf = sys->update_buf;
		hscore::render_block(sys, buf.data(), sys->block);
		if (sys->wav_file) {
			if (sys->update_pcm.size() < (size_t)sys->block * 2)
				sys->update_pcm.assign((size_t)sys->block * 2, 0);
			std::vector<int16_t>& pcm = sys->update_pcm;
			for (size_t i = 0; i < (size_t)sys->block * 2; i++)
				pcm[i] = (int16_t)std::lround(
					hscore::clampf(buf[i], -1.0f, 1.0f) * 32767.0f);
			std::fwrite(pcm.data(), 2, (size_t)sys->block * 2,
				sys->wav_file);
			sys->wav_frames += (unsigned long long)sys->block;
			hscore::wav_write_header(sys);
			std::fseek(sys->wav_file, 0, SEEK_END);
		}
	}
#if defined(HS_CORE_WITH_SDL3)
	if (sys->sdl_audio_init) {
		SDL_Event ev;
		while (SDL_PollEvent(&ev)) { /* hotplug: SDL migrates default */ }
		/* Recording poll into the mic ring. */
		if (sys->recording && sys->rec_stream && sys->rec_sound) {
			HS_SOUND* s = sys->rec_sound;
			int avail = SDL_GetAudioStreamAvailable(sys->rec_stream);
			int bytes_per_frame = 2 * s->channels;
			if (avail >= bytes_per_frame && s->ring_frames) {
				std::vector<int16_t> tmp((size_t)avail / 2);
				int got = SDL_GetAudioStreamData(sys->rec_stream,
					tmp.data(), avail);
				size_t frames = (size_t)got / (size_t)bytes_per_frame;
				unsigned long long w = s->ring_written.load();
				for (size_t i = 0; i < frames; i++) {
					size_t slot = (size_t)((w + i) % s->ring_frames);
					for (int c = 0; c < s->channels; c++)
						s->ring[slot * s->channels + c] =
							tmp[i * s->channels + c];
				}
				s->ring_written.store(w + frames);
				sys->record_pos = (w + frames) % s->ring_frames;
			}
		}
	}
#endif
	/* Reap heavy resources on the game thread, never in the callback.
	 * The objects themselves live until System_Release: the plugin
	 * holds raw pointers across natural end / stop / release, and a
	 * freed handle is a crash, not an error code. Channels are pooled
	 * and reused by PlaySound, so a long session does not grow.
	 *
	 * The heavy part runs OUTSIDE the graph mutex. It used to join
	 * decode threads and call DSP release callbacks while holding
	 * it, so a stalled radio read (up to its 10 s deadline) froze
	 * the audio callback for that long - silence, then a shutdown
	 * waiting on the same callback. Candidates are marked under
	 * the mutex (render already skips released DSPs, and a sound
	 * collected here has no live channel), freed unlocked, and
	 * only the decoder/pcm teardown re-locks, because render
	 * reads pcm under the mutex. */
	/* Budgeted: at most ~2 ms of freeing per Update call, at
	 * least one item so the queue always drains. A burst of
	 * releases (a map change freeing hundreds of sounds) used to
	 * join and shrink all of them in one call, stalling the game
	 * thread and, whenever it took the graph mutex, the audio
	 * thread behind it - heard as cut footsteps. Candidates are
	 * marked once and wait in the pending lists across calls. */
	{
		std::lock_guard<std::recursive_mutex> lk(sys->mutex);
		for (HS_DSP* d : sys->dsps) {
			if (d->released && !d->in_graph && !d->reaping &&
					((d->custom && d->desc.release) || d->fx)) {
				d->reaping = true;
				sys->dsp_reap_pending.push_back(d);
			}
		}
		for (HS_SOUND* s : sys->sounds) {
			if (!s->released || s->reaping) continue;
			bool in_use = false;
			for (HS_CHANNEL* ch : sys->channels)
				if (ch->sound == s && !ch->stopped.load() &&
						!ch->ended)
					in_use = true;
			if (!in_use && (s->decoder || !s->pcm.empty())) {
				s->reaping = true;
				sys->snd_reap_pending.push_back(s);
			}
		}
	}
	const auto reap_deadline = std::chrono::steady_clock::now() +
		std::chrono::milliseconds(2);
	bool did_one = false;
	while (!sys->dsp_reap_pending.empty() &&
			(!did_one || std::chrono::steady_clock::now() <
				reap_deadline)) {
		HS_DSP* d = sys->dsp_reap_pending.front();
		sys->dsp_reap_pending.erase(sys->dsp_reap_pending.begin());
		if (d->custom && d->desc.release) {
			d->desc.release(&d->state);
			d->desc.release = nullptr;
			d->state.userdata = nullptr;
		}
		if (d->fx) d->fx.reset();
		d->reaping = false;
		did_one = true;
	}
	while (!sys->snd_reap_pending.empty() &&
			(!did_one || std::chrono::steady_clock::now() <
				reap_deadline)) {
		HS_SOUND* s = sys->snd_reap_pending.front();
		sys->snd_reap_pending.erase(sys->snd_reap_pending.begin());
		hscore::abort_decode(s);
		if (s->decode_thread.joinable()) s->decode_thread.join();
		/* Swap the heavy members out under the mutex (render
		 * reads pcm under it) and let them destruct unlocked:
		 * freeing a multi-megabyte pcm under the graph mutex
		 * blocks the audio thread for the whole deallocation. */
		std::unique_ptr<hsdec::Decoder> dead_decoder;
		std::vector<float> dead_pcm;
		{
			std::lock_guard<std::recursive_mutex> lk(sys->mutex);
			dead_decoder.swap(s->decoder);
			dead_pcm.swap(s->pcm);
			s->reaping = false;
		}
		did_one = true;
	}
	return HS_OK;
}
static HS_RESULT HS_System_Close(HS_SYSTEM* sys) {
	if (!sys) return HS_ERR_INVALID_PARAM;
#if defined(HS_CORE_WITH_SDL3) || defined(_WIN32)
	hscore::hs_close_output(sys);
#endif
#if defined(HS_CORE_WITH_SDL3)
	if (sys->rec_stream) {
		SDL_DestroyAudioStream(sys->rec_stream);
		sys->rec_stream = nullptr;
	}
#endif
	if (sys->wav_file) {
		hscore::wav_write_header(sys);
		std::fclose(sys->wav_file);
		sys->wav_file = nullptr;
	}
	sys->initialized = false;
	return HS_OK;
}
static HS_RESULT HS_System_Release(HS_SYSTEM* sys) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	HS_System_Close(sys);
	for (HS_CHANNEL* ch : sys->channels) hscore::free_channel(ch);
	for (HS_DSP* d : sys->dsps) hscore::free_dsp(d);
	for (HS_SOUND* s : sys->sounds) hscore::free_sound(s);
	for (HS_CHANNELGROUP* g : sys->groups) hscore::free_group(g);
#if defined(HS_CORE_WITH_SDL3)
	if (sys->sdl_audio_init) SDL_QuitSubSystem(SDL_INIT_AUDIO);
#endif
	delete sys;
	return HS_OK;
}
static HS_RESULT HS_System_GetSoftwareFormat(HS_SYSTEM* sys, int* rate,
		int* /*format*/, int* channels) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	if (rate) *rate = sys->rate;
	if (channels) *channels = 2;
	return HS_OK;
}
static HS_RESULT HS_System_GetDSPBufferSize(HS_SYSTEM* sys,
		unsigned int* block, int* numblocks) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	if (block) *block = (unsigned int)sys->block;
	if (numblocks) *numblocks = sys->numblocks;
	return HS_OK;
}
static HS_RESULT HS_System_GetMasterChannelGroup(HS_SYSTEM* sys,
		HS_CHANNELGROUP** out) {
	if (!sys || !out) return HS_ERR_INVALID_PARAM;
	*out = sys->master;
	return HS_OK;
}
static HS_RESULT HS_System_GetChannelsPlaying(HS_SYSTEM* sys, int* total,
		int* real) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	int n = 0;
	for (HS_CHANNEL* ch : sys->channels)
		if (ch->playing.load()) n++;
	if (total) *total = n;
	if (real) *real = n; /* no virtualisation cliff: every voice renders */
	return HS_OK;
}
static HS_RESULT HS_System_GetCPUUsage(HS_SYSTEM* sys, HS_CPU_USAGE* usage) {
	if (!sys || !usage) return HS_ERR_INVALID_PARAM;
	unsigned long long blocks = sys->render_blocks.load();
	double avg_us = blocks ? (double)sys->render_us_total.load() / blocks : 0;
	double budget = 1000000.0 * sys->block / sys->rate;
	usage->dsp = (float)(100.0 * avg_us / budget);
	usage->stream = 0;
	usage->update = 0;
	return HS_OK;
}

static HS_RESULT HS_System_GetNumDrivers(HS_SYSTEM* sys, int* num) {
	if (!sys || !num) return HS_ERR_INVALID_PARAM;
	*num = 0;
#if defined(_WIN32)
	/* WASAPI follows the system default device (with recovery onto
	 * the next active endpoint); there is no SDL device list to
	 * enumerate, and enumerating one used to initialise SDL audio
	 * on Windows just to ask. */
	*num = 1;
#elif defined(HS_CORE_WITH_SDL3)
	if (!sys->sdl_audio_init) {
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return HS_ERR_OUTPUT;
		sys->sdl_audio_init = true;
	}
	int count = 0;
	SDL_AudioDeviceID* devs = SDL_GetAudioPlaybackDevices(&count);
	*num = count;
	if (devs) SDL_free(devs);
#endif
	return HS_OK;
}
static HS_RESULT HS_System_GetDriverInfo(HS_SYSTEM* sys, int index,
		char* name, int namelen, void* /*guid*/, int* /*rate*/,
		int* /*mode*/, int* /*channels*/) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	if (name && namelen > 0) name[0] = 0;
#if defined(_WIN32)
	if (index == 0 && name && namelen > 0)
		std::snprintf(name, (size_t)namelen,
			"WASAPI (default device)");
#elif defined(HS_CORE_WITH_SDL3)
	int count = 0;
	SDL_AudioDeviceID* devs = SDL_GetAudioPlaybackDevices(&count);
	if (devs && index >= 0 && index < count && name && namelen > 0) {
		const char* n = SDL_GetAudioDeviceName(devs[index]);
		if (n) std::snprintf(name, (size_t)namelen, "%s", n);
	}
	if (devs) SDL_free(devs);
#else
	(void)index;
#endif
	return HS_OK;
}
static HS_RESULT HS_System_GetDriver(HS_SYSTEM* sys, int* driver) {
	if (!sys || !driver) return HS_ERR_INVALID_PARAM;
	*driver = sys->out_device_index;
	return HS_OK;
}
static HS_RESULT HS_System_SetDriver(HS_SYSTEM* sys, int driver) {
	if (!sys || driver < 0) return HS_ERR_INVALID_PARAM;
#if defined(HS_CORE_WITH_SDL3)
	/* Out of range is refused and the stored index stays selectable,
	 * exactly as the device test measures. */
	if (sys->sdl_audio_init) {
		int count = 0;
		SDL_AudioDeviceID* devs = SDL_GetAudioPlaybackDevices(&count);
		if (devs) SDL_free(devs);
		if (count > 0 && driver >= count) return HS_ERR_INVALID_PARAM;
	}
#endif
	sys->out_device_index = driver;
#if defined(HS_CORE_WITH_SDL3) || defined(_WIN32)
	if (sys->initialized && sys->output == HS_OUTPUTTYPE_AUTODETECT) {
		/* Reopen on the chosen device; the graph and clock survive. */
		hscore::hs_close_output(sys);
		if (!hscore::hs_open_output(sys)) return HS_ERR_OUTPUT;
	}
#endif
	return HS_OK;
}
static HS_RESULT HS_System_GetRecordNumDrivers(HS_SYSTEM* sys, int* num,
		int* connected) {
	if (!sys || !num) return HS_ERR_INVALID_PARAM;
	*num = 0;
#if defined(HS_CORE_WITH_SDL3)
	if (!sys->sdl_audio_init) {
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return HS_ERR_OUTPUT;
		sys->sdl_audio_init = true;
	}
	int count = 0;
	SDL_AudioDeviceID* devs = SDL_GetAudioRecordingDevices(&count);
	*num = count;
	if (devs) SDL_free(devs);
#endif
	if (connected) *connected = *num;
	return HS_OK;
}
static HS_RESULT HS_System_GetRecordDriverInfo(HS_SYSTEM* sys, int index,
		char* name, int namelen, void* /*guid*/, int* /*rate*/,
		int* /*mode*/, int* /*channels*/, int* /*state*/) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	if (name && namelen > 0) name[0] = 0;
#if defined(HS_CORE_WITH_SDL3)
	int count = 0;
	SDL_AudioDeviceID* devs = SDL_GetAudioRecordingDevices(&count);
	if (devs && index >= 0 && index < count && name && namelen > 0) {
		const char* n = SDL_GetAudioDeviceName(devs[index]);
		if (n) std::snprintf(name, (size_t)namelen, "%s", n);
	}
	if (devs) SDL_free(devs);
#else
	(void)index;
#endif
	return HS_OK;
}
static HS_RESULT HS_System_RecordStart(HS_SYSTEM* sys, int driver,
		HS_SOUND* sound, HS_BOOL /*loop*/) {
	if (!sys || !sound) return HS_ERR_INVALID_PARAM;
	sys->in_device_index = driver;
#if defined(_WIN32)
	(void)sound;
	return HS_ERR_OUTPUT;
#elif defined(HS_CORE_WITH_SDL3)
	if (!sys->sdl_audio_init) {
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return HS_ERR_OUTPUT;
		sys->sdl_audio_init = true;
	}
	int count = 0;
	SDL_AudioDeviceID* devs = SDL_GetAudioRecordingDevices(&count);
	SDL_AudioDeviceID want = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
	if (devs && driver >= 0 && driver < count) want = devs[driver];
	if (devs) SDL_free(devs);
	SDL_AudioSpec spec{SDL_AUDIO_S16, sound->channels, sound->rate};
	SDL_AudioStream* st = SDL_OpenAudioDeviceStream(want, &spec,
		nullptr, nullptr);
	if (!st) return HS_ERR_OUTPUT;
	sys->rec_stream = st;
	SDL_ResumeAudioStreamDevice(st);
#endif
#if defined(HS_CORE_WITH_SDL3)
	sys->rec_sound = sound;
#endif
	sys->recording = true;
	sys->record_pos = 0;
	return HS_OK;
}
static HS_RESULT HS_System_RecordStop(HS_SYSTEM* sys, int /*driver*/) {
	if (!sys) return HS_ERR_INVALID_PARAM;
	sys->recording = false;
#if defined(HS_CORE_WITH_SDL3)
	if (sys->rec_stream) {
		SDL_DestroyAudioStream(sys->rec_stream);
		sys->rec_stream = nullptr;
	}
#endif
	return HS_OK;
}
static HS_RESULT HS_System_IsRecording(HS_SYSTEM* sys, int /*driver*/,
		HS_BOOL* recording) {
	if (!sys || !recording) return HS_ERR_INVALID_PARAM;
	*recording = sys->recording ? 1 : 0;
	return HS_OK;
}
static HS_RESULT HS_System_GetRecordPosition(HS_SYSTEM* sys, int /*driver*/,
		unsigned int* position) {
	if (!sys || !position) return HS_ERR_INVALID_PARAM;
	*position = (unsigned int)sys->record_pos;
	return HS_OK;
}

/* ---- Sound creation ---- */
namespace hscore {
struct CallbackSource : hsdec::Source {
	HS_CREATESOUNDEXINFO ex;
	void* handle = nullptr;
	bool opened = false;
	int64_t pos = 0;
	explicit CallbackSource(const HS_CREATESOUNDEXINFO& e) : ex(e) {}
	~CallbackSource() override {
		if (opened && ex.fileuserclose) ex.fileuserclose(handle, ex.fileuserdata);
	}
	bool open(const char* name) {
		unsigned int size = 0;
		if (ex.fileuseropen(name, &size, &handle, ex.fileuserdata) != HS_OK)
			return false;
		opened = true;
		file_size = size == 0xFFFFFFFFu ? -1 : (int64_t)size;
		return true;
	}
	int64_t file_size = -1;
	size_t read(void* dst, size_t bytes) override {
		unsigned int got = 0;
		ex.fileuserread(handle, dst, (unsigned int)bytes, &got,
			ex.fileuserdata);
		pos += got;
		return got;
	}
	bool seek(int64_t p) override {
		if (ex.fileuserseek(handle, (unsigned int)p, ex.fileuserdata) != HS_OK)
			return false;
		pos = p;
		return true;
	}
	int64_t tell() override { return pos; }
	int64_t size() override { return file_size; }
};
static HS_RESULT create_sound_impl(HS_SYSTEM* sys, const char* name,
		HS_MODE mode, HS_CREATESOUNDEXINFO* exinfo, HS_SOUND** out,
		bool force_stream) {
	if (!sys || !out) return HS_ERR_INVALID_PARAM;
	*out = nullptr;
	HS_SOUND* s = new HS_SOUND();
	s->system = sys;
	s->name = name ? name : "";
	if (exinfo) s->ex = *exinfo;
	s->userdata = s->ex.userdata;
	bool stream = force_stream || (mode & HS_CREATESTREAM);
	if (mode & HS_OPENUSER) {
		s->openuser = true;
		s->channels = s->ex.numchannels > 0 ? s->ex.numchannels : 1;
		s->rate = s->ex.defaultfrequency > 0 ? s->ex.defaultfrequency
			: sys->rate;
		size_t bytes = s->ex.length ? s->ex.length
			: (size_t)s->rate * s->channels * 2;
		s->ring_frames = bytes / (2u * (size_t)s->channels);
		s->ring.assign(s->ring_frames * (size_t)s->channels, 0);
		s->push_tmp.assign((s->ring_frames / 4) * (size_t)s->channels, 0);
		s->length_frames = (int64_t)s->ring_frames;
		s->is_stream = stream;
	} else {
		std::unique_ptr<hsdec::Source> src;
		if (mode & HS_OPENMEMORY) {
			src.reset(new hsdec::MemorySource(name, s->ex.length, true));
		} else if (s->ex.fileuseropen) {
			auto* cb = new CallbackSource(s->ex);
			if (!cb->open(name)) { delete cb; delete s; return HS_ERR_FILE_NOTFOUND; }
			s->file_handle = cb->handle;
			src.reset(cb);
		} else {
			src.reset(new hsdec::FileSource(name ? name : ""));
		}
		std::string err;
		s->decoder = hsdec::Decoder::open(std::move(src), &err);
		if (!s->decoder) { delete s; return HS_ERR_FILE_BAD; }
		s->channels = s->decoder->channels();
		s->rate = s->decoder->sample_rate();
		s->length_frames = s->decoder->length_frames();
		/* DURATION DECIDES, NOT FILE SIZE (Jardel, 2026-12-21,
		 * attempt 1/5). The caller asks to stream by size alone
		 * (64 KiB threshold in tga_sound.h), so a heavy but SHORT
		 * sound -- inventory, camera, a door, a long footstep --
		 * became a stream: a 400 ms ring, a decode thread spawned
		 * per trigger, and an underrun hold that turns any decode
		 * stall into an audible gap in a sound that is over in a
		 * second or two. A sound of a few seconds is decoded
		 * WHOLE into memory here and plays to its end with no
		 * thread and no ring, whatever its file size or the
		 * caller's stream flag; only genuinely long material
		 * (music, ambience, radio) streams. force_stream is the
		 * network path (CreateStream): its length is unknown and
		 * it always streams. The PCM byte cap keeps an exotic
		 * high-rate/multichannel short file from ballooning. */
		if (stream && !force_stream && s->length_frames > 0
				&& s->rate > 0 && s->channels > 0
				&& s->length_frames <= (int64_t)s->rate * 8
				&& (unsigned long long)s->length_frames
					* (unsigned long long)s->channels
					* sizeof(float) <= 16ull * 1024 * 1024)
			stream = false;
		s->is_stream = stream;
		if (!stream) {
			/* Sample: decode fully now (load path). */
			std::vector<float> chunk(65536 * (size_t)s->channels);
			size_t got;
			while ((got = s->decoder->read_frames(chunk.data(), 65536)) > 0)
				s->pcm.insert(s->pcm.end(), chunk.begin(),
					chunk.begin() + (ptrdiff_t)(got * (size_t)s->channels));
			s->length_frames = (int64_t)(s->pcm.size() / (size_t)s->channels);
			s->decoder.reset();
		} else {
			size_t want = s->ex.decodebuffersize
				? s->ex.decodebuffersize
				: (size_t)sys->rate * sys->stream_buffer_ms / 1000;
			s->sring_cap = std::max<size_t>(want, 8192);
			s->sring.assign(s->sring_cap * (size_t)s->channels, 0.0f);
			s->decode_sync = sys->stream_from_update ||
				sys->output != HS_OUTPUTTYPE_AUTODETECT;
			/* Pre-fill so the first block already has audio. */
			stream_decode_some(s, s->sring_cap / 2);
			if (!s->decode_sync)
				start_decode_thread(s);
		}
	}
	std::lock_guard<std::recursive_mutex> lk(sys->mutex);
	sys->sounds.push_back(s);
	*out = s;
	return HS_OK;
}
} /* namespace hscore */
static HS_RESULT HS_System_CreateSound(HS_SYSTEM* sys, const char* name,
		HS_MODE mode, HS_CREATESOUNDEXINFO* ex, HS_SOUND** out) {
	return hscore::create_sound_impl(sys, name, mode, ex, out, false);
}
static HS_RESULT HS_System_CreateStream(HS_SYSTEM* sys, const char* name,
		HS_MODE mode, HS_CREATESOUNDEXINFO* ex, HS_SOUND** out) {
	return hscore::create_sound_impl(sys, name, mode, ex, out, true);
}
static HS_RESULT HS_Sound_Release(HS_SOUND* s) {
	if (!s) return HS_ERR_INVALID_PARAM;
	s->released = true;
	s->decode_stop.store(true);
	s->decode_cv.notify_all();
	return HS_OK;
}
static HS_RESULT HS_Sound_GetFormat(HS_SOUND* s, int* /*type*/,
		int* /*format*/, int* channels, int* /*bits*/) {
	if (!s) return HS_ERR_INVALID_PARAM;
	if (channels) *channels = s->channels;
	return HS_OK;
}
static HS_RESULT HS_Sound_GetLength(HS_SOUND* s, unsigned int* length,
		HS_TIMEUNIT /*unit*/) {
	if (!s || !length) return HS_ERR_INVALID_PARAM;
	*length = s->length_frames > 0 && s->rate > 0
		? (unsigned int)(s->length_frames * 1000 / s->rate) : 0;
	return HS_OK;
}
static HS_RESULT HS_Sound_SetUserData(HS_SOUND* s, void* userdata) {
	if (!s) return HS_ERR_INVALID_PARAM;
	s->userdata = userdata;
	return HS_OK;
}
static HS_RESULT HS_Sound_GetUserData(HS_SOUND* s, void** userdata) {
	if (!s || !userdata) return HS_ERR_INVALID_PARAM;
	*userdata = s->userdata;
	return HS_OK;
}
static HS_RESULT HS_Sound_Lock(HS_SOUND* s, unsigned int offset,
		unsigned int length, void** ptr1, void** ptr2,
		unsigned int* len1, unsigned int* len2) {
	if (!s || s->ring.empty()) return HS_ERR_INVALID_PARAM;
	size_t total = s->ring.size() * 2;
	offset %= (unsigned int)total;
	size_t first = std::min<size_t>(length, total - offset);
	*ptr1 = (char*)s->ring.data() + offset;
	*len1 = (unsigned int)first;
	if (ptr2 && len2) {
		*ptr2 = s->ring.data();
		*len2 = (unsigned int)(length - first);
	}
	return HS_OK;
}
static HS_RESULT HS_Sound_Unlock(HS_SOUND* /*s*/, void* /*p1*/,
		void* /*p2*/, unsigned int /*l1*/, unsigned int /*l2*/) {
	return HS_OK;
}

/* Restart a stream decoder at frame 0 and refill the ring.
 * A short stream reaches EOF during prefill/decode-thread fill,
 * often before play_looped() sets loop mode, and the decode
 * thread then exits: the ring holds the whole file once and a
 * looping channel ended at EOF instead of looping (bug report
 * 2026-12-21, stream()+play_looped() on short .ogg, 0/5). The
 * same exhausted stream replayed without close() started at
 * the read cursor == written and ended immediately at pos 0.
 * Reviving here makes both play paths start from real audio. */
static void hs_restart_stream(HS_SOUND* s) {
	if (!s || !s->is_stream || s->openuser || !s->decoder) return;
	s->decode_stop.store(true);
	s->decode_cv.notify_all();
	if (s->decode_thread.joinable()) s->decode_thread.join();
	s->decoder->seek_frame(0);
	s->sring_written.store(0);
	s->sring_read.store(0);
	s->stream_eof.store(false);
	s->stream_base_frame = 0;
	s->decode_stop.store(false);
	hscore::stream_decode_some(s, s->sring_cap / 2);
	if (!s->decode_sync) hscore::start_decode_thread(s);
}
static HS_RESULT HS_System_PlaySound(HS_SYSTEM* sys, HS_SOUND* sound,
		HS_CHANNELGROUP* group, HS_BOOL paused, HS_CHANNEL** out) {
	if (!sys || !sound) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(sys->mutex);
	HS_CHANNEL* ch = nullptr;
	for (HS_CHANNEL* c : sys->channels) {
		if ((c->stopped.load() || c->ended) && c->dsps.empty()) {
			ch = c;
			break;
		}
	}
	if (ch) {
		ch->sound = nullptr;
		ch->group = nullptr;
		ch->dsps.clear();
		ch->paused.store(true);
		ch->playing.store(false);
		ch->stopped.store(false);
		ch->mode = HS_LOOP_OFF;
		ch->loop_count = 0;
		ch->volume_target = ch->volume_smooth = 1.0f;
		ch->volume_ramp = true;
		ch->pitch_target = 1.0f;
		ch->matrix[0][0] = 1; ch->matrix[0][1] = 0;
		ch->matrix[1][0] = 0; ch->matrix[1][1] = 1;
		ch->matrix_smooth[0][0] = 1; ch->matrix_smooth[0][1] = 0;
		ch->matrix_smooth[1][0] = 0; ch->matrix_smooth[1][1] = 1;
		ch->matrix_in = 0;
		ch->fades.clear();
		ch->delay_start = ch->delay_end = 0;
		ch->rs = hscore::Resampler();
		ch->source_pos = 0;
		ch->ended = false;
		ch->virtualised = false;
	} else {
		ch = new HS_CHANNEL();
		ch->system = sys;
		ch->buf.assign((size_t)sys->block * 2, 0.0f);
		sys->channels.push_back(ch);
	}
	ch->sound = sound;
	ch->voice_priority = hsvoice::HS_PRIO_WORLD;
	ch->same_source_rank = 0;
	ch->virt_fade.gain = 1.0f;
	ch->virt_fade.target = 1.0f;
	ch->virt_was_real = false;
	ch->play_seq = sys->next_play_seq++;
	ch->group = group ? group : sys->master;
	ch->paused.store(paused != 0);
	ch->playing.store(true);
	ch->rs.pos = 0;
	ch->rs.pitch_smooth = 1.0f;
	if (sound->is_stream && !sound->openuser) {
		/* A fresh play of a stream starts at the ring read
		 * cursor -- unless the stream is exhausted (EOF and
		 * the cursor caught the writer), in which case it
		 * restarts from frame 0 instead of ending at once. */
		if (sound->stream_eof.load()
				&& sound->sring_read.load() >= sound->sring_written.load())
			hs_restart_stream(sound);
		ch->rs.pos = (double)sound->sring_read.load();
	}
	if (sound->openuser && sound->ex.pcmreadcallback) {
		ch->rs.pos = (double)sound->ring_written.load();
		if (sound->ex.pcmsetposcallback)
			sound->ex.pcmsetposcallback(sound, 0, 0, HS_TIMEUNIT_MS);
	}
	if (out) *out = ch;
	return HS_OK;
}
static HS_RESULT HS_Channel_Stop(HS_CHANNEL* ch) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->stopped.store(true);
	ch->playing.store(false);
	return HS_OK;
}
static HS_RESULT HS_Channel_SetPaused(HS_CHANNEL* ch, HS_BOOL paused) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->paused.store(paused != 0);
	return HS_OK;
}
static HS_RESULT HS_Channel_GetPaused(HS_CHANNEL* ch, HS_BOOL* paused) {
	if (!ch || !paused) return HS_ERR_INVALID_PARAM;
	*paused = ch->paused.load() ? 1 : 0;
	return HS_OK;
}
static HS_RESULT HS_Channel_IsPlaying(HS_CHANNEL* ch, HS_BOOL* playing) {
	if (!ch || !playing) return HS_ERR_INVALID_PARAM;
	*playing = (ch->playing.load() && !ch->ended) ? 1 : 0;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetVolume(HS_CHANNEL* ch, float volume) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->volume_target = hscore::clampf(volume, 0.0f, 4.0f);
	if (ch->paused.load()) ch->volume_smooth = ch->volume_target;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetVolumeRamp(HS_CHANNEL* ch, HS_BOOL ramp) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->volume_ramp = ramp != 0;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetPitch(HS_CHANNEL* ch, float pitch) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->pitch_target = hscore::clampf(pitch, 0.01f, 100.0f);
	if (ch->paused.load()) ch->rs.pitch_smooth = ch->pitch_target;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetPan(HS_CHANNEL* ch, float pan) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	/* Equal-power pan through the mix matrix. */
	float a = (hscore::clampf(pan, -1, 1) * 0.5f + 0.5f) * 1.57079632679f;
	if (ch->sound && ch->sound->channels == 1) {
		ch->matrix[0][0] = std::cos(a) * 1.41421356f;
		ch->matrix[1][0] = std::sin(a) * 1.41421356f;
		ch->matrix_in = 1;
	} else {
		ch->matrix[0][0] = std::cos(a) * 1.41421356f;
		ch->matrix[0][1] = 0;
		ch->matrix[1][0] = 0;
		ch->matrix[1][1] = std::sin(a) * 1.41421356f;
		ch->matrix_in = 2;
	}
	return HS_OK;
}
static HS_RESULT HS_Channel_SetMixMatrix(HS_CHANNEL* ch, float* matrix,
		int outchannels, int inchannels, int /*inchannel_hop*/) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	if (!matrix || outchannels == 0 || inchannels == 0) {
		ch->matrix_in = 0;
		ch->matrix[0][0] = 1; ch->matrix[0][1] = 0;
		ch->matrix[1][0] = 0; ch->matrix[1][1] = 1;
		return HS_OK;
	}
	ch->matrix_in = inchannels;
	if (ch->paused.load())
		for (int o = 0; o < 2; o++)
			for (int i = 0; i < 2; i++)
				ch->matrix_smooth[o][i] = ch->matrix[o][i];
	for (int o = 0; o < 2; o++)
		for (int i = 0; i < 2; i++)
			ch->matrix[o][i] = (o < outchannels && i < inchannels)
				? matrix[o * inchannels + i] : 0.0f;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetChannelGroup(HS_CHANNEL* ch,
		HS_CHANNELGROUP* group) {
	if (!ch || !group) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(ch->system->mutex);
	ch->group = group;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetMode(HS_CHANNEL* ch, HS_MODE mode) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->mode = mode;
	if (ch->sound && ch->sound->is_stream && !ch->sound->openuser) {
		bool loop = (mode & HS_LOOP_NORMAL) != 0;
		ch->sound->loop_stream.store(loop);
		/* Loop asked after the decoder already hit EOF (short
		 * file, decode thread gone): revive it so the loop
		 * actually loops instead of ending at the ring end. */
		if (loop && ch->sound->stream_eof.load()) {
			hs_restart_stream(ch->sound);
			ch->rs.pos = 0;
			ch->source_pos = 0;
			ch->ended = false;
			ch->playing.store(true);
		}
	}
	return HS_OK;
}
static HS_RESULT HS_Channel_GetMode(HS_CHANNEL* ch, HS_MODE* mode) {
	if (!ch || !mode) return HS_ERR_INVALID_PARAM;
	*mode = ch->mode;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetLoopCount(HS_CHANNEL* ch, int count) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->loop_count = count;
	return HS_OK;
}
static HS_RESULT HS_Channel_SetPosition(HS_CHANNEL* ch,
		unsigned int position, HS_TIMEUNIT /*unit*/) {
	if (!ch || !ch->sound) return HS_ERR_INVALID_PARAM;
	HS_SOUND* s = ch->sound;
	double frame = (double)position * s->rate / 1000.0;
	if (s->is_stream && !s->openuser) {
		/* Seek the decoder and restart the ring there. */
		s->decode_stop.store(true);
		s->decode_cv.notify_all();
		if (s->decode_thread.joinable()) s->decode_thread.join();
		s->decoder->seek_frame((int64_t)frame);
		s->sring_written.store(0);
		s->sring_read.store(0);
		s->stream_eof.store(false);
		s->decode_stop.store(false);
		hscore::stream_decode_some(s, s->sring_cap / 2);
		if (!s->decode_sync)
			hscore::start_decode_thread(s);
		s->stream_base_frame = (int64_t)frame;
		ch->rs.pos = 0;
		ch->source_pos = frame;
	} else {
		ch->rs.pos = frame;
		ch->source_pos = ch->rs.pos;
	}
	ch->ended = false;
	ch->playing.store(true);
	return HS_OK;
}
static HS_RESULT HS_Channel_GetPosition(HS_CHANNEL* ch,
		unsigned int* position, HS_TIMEUNIT /*unit*/) {
	if (!ch || !position || !ch->sound) return HS_ERR_INVALID_PARAM;
	double frame = ch->source_pos;
	if (ch->sound->length_frames > 0)
		frame = std::fmod(frame, (double)ch->sound->length_frames);
	*position = (unsigned int)(frame * 1000.0 / ch->sound->rate);
	return HS_OK;
}
static HS_RESULT HS_Channel_GetDSPClock(HS_CHANNEL* ch,
		unsigned long long* dspclock, unsigned long long* parentclock) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	unsigned long long c = ch->system->clock.load();
	if (dspclock) *dspclock = c;
	if (parentclock) *parentclock = c;
	return HS_OK;
}
static HS_RESULT HS_Channel_AddFadePoint(HS_CHANNEL* ch,
		unsigned long long clock, float volume) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(ch->system->mutex);
	ch->fades.push_back({clock, volume});
	std::sort(ch->fades.begin(), ch->fades.end(),
		[](const hscore::FadePoint& a, const hscore::FadePoint& b) {
			return a.clock < b.clock;
		});
	return HS_OK;
}
static HS_RESULT HS_Channel_RemoveFadePoints(HS_CHANNEL* ch,
		unsigned long long clock_start, unsigned long long clock_end) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(ch->system->mutex);
	ch->fades.erase(std::remove_if(ch->fades.begin(), ch->fades.end(),
		[&](const hscore::FadePoint& p) {
			return p.clock >= clock_start &&
				(clock_end == (unsigned long long)-1 || p.clock <= clock_end);
		}), ch->fades.end());
	return HS_OK;
}
static HS_RESULT HS_Channel_SetDelay(HS_CHANNEL* ch,
		unsigned long long dspclock_start, unsigned long long dspclock_end,
		HS_BOOL /*stopchannels*/) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	ch->delay_start = dspclock_start;
	ch->delay_end = dspclock_end;
	return HS_OK;
}
namespace hscore {
static HS_RESULT add_dsp_to(std::vector<HS_DSP*>& chain, int index,
		HS_DSP* dsp) {
	if (!dsp) return HS_ERR_INVALID_PARAM;
	if (index == HS_CHANNELCONTROL_DSP_TAIL)
		chain.insert(chain.begin(), dsp);
	else if (index == HS_CHANNELCONTROL_DSP_HEAD ||
			index >= (int)chain.size())
		chain.push_back(dsp);
	else if (index < 0)
		chain.push_back(dsp);
	else
		chain.insert(chain.begin() + index, dsp);
	dsp->in_graph = true;
	dsp->head = index == HS_CHANNELCONTROL_DSP_HEAD;
	return HS_OK;
}
static HS_RESULT remove_dsp_from(std::vector<HS_DSP*>& chain, HS_DSP* dsp) {
	auto it = std::find(chain.begin(), chain.end(), dsp);
	if (it == chain.end()) return HS_ERR_INVALID_PARAM;
	chain.erase(it);
	dsp->in_graph = false;
	dsp->head = false;
	return HS_OK;
}
} /* namespace hscore */
static HS_RESULT HS_Channel_AddDSP(HS_CHANNEL* ch, int index, HS_DSP* dsp) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(ch->system->mutex);
	return hscore::add_dsp_to(ch->dsps, index, dsp);
}
static HS_RESULT HS_Channel_RemoveDSP(HS_CHANNEL* ch, HS_DSP* dsp) {
	if (!ch) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(ch->system->mutex);
	return hscore::remove_dsp_from(ch->dsps, dsp);
}
static HS_RESULT HS_Channel_GetNumDSPs(HS_CHANNEL* ch, int* num) {
	if (!ch || !num) return HS_ERR_INVALID_PARAM;
	*num = (int)ch->dsps.size();
	return HS_OK;
}
static HS_RESULT HS_System_CreateChannelGroup(HS_SYSTEM* sys,
		const char* name, HS_CHANNELGROUP** out) {
	if (!sys || !out) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(sys->mutex);
	HS_CHANNELGROUP* g = new HS_CHANNELGROUP();
	g->system = sys;
	g->buf.assign((size_t)sys->block * 2, 0.0f);
	g->name = name ? name : "";
	g->parent = sys->master;
	if (sys->master) sys->master->children.push_back(g);
	sys->groups.push_back(g);
	*out = g;
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_AddGroup(HS_CHANNELGROUP* parent,
		HS_CHANNELGROUP* child, HS_BOOL /*propagate_dsp_clock*/,
		HS_CHANNEL** /*connection*/) {
	if (!parent || !child) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(parent->system->mutex);
	if (child->parent) {
		auto& v = child->parent->children;
		v.erase(std::remove(v.begin(), v.end(), child), v.end());
	}
	child->parent = parent;
	parent->children.push_back(child);
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_Release(HS_CHANNELGROUP* g) {
	if (!g) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(g->system->mutex);
	if (g->parent) {
		auto& v = g->parent->children;
		v.erase(std::remove(v.begin(), v.end(), g), v.end());
	}
	/* Children and channels move up to the parent, never vanish. */
	for (HS_CHANNELGROUP* c : g->children) {
		c->parent = g->parent;
		if (g->parent) g->parent->children.push_back(c);
	}
	for (HS_CHANNEL* ch : g->system->channels)
		if (ch->group == g) ch->group = g->parent;
	g->released = true;
	auto& all = g->system->groups;
	all.erase(std::remove(all.begin(), all.end(), g), all.end());
	hscore::free_group(g);
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_SetVolume(HS_CHANNELGROUP* g, float volume) {
	if (!g) return HS_ERR_INVALID_PARAM;
	g->volume_target = hscore::clampf(volume, 0.0f, 4.0f);
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_SetPitch(HS_CHANNELGROUP* g, float pitch) {
	if (!g) return HS_ERR_INVALID_PARAM;
	g->pitch_target = hscore::clampf(pitch, 0.01f, 100.0f);
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_SetPan(HS_CHANNELGROUP* g, float pan) {
	if (!g) return HS_ERR_INVALID_PARAM;
	g->pan_target = hscore::clampf(pan, -1.0f, 1.0f);
	g->pan_set = true;
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_GetDSPClock(HS_CHANNELGROUP* g,
		unsigned long long* dspclock, unsigned long long* parentclock) {
	if (!g) return HS_ERR_INVALID_PARAM;
	unsigned long long c = g->system->clock.load();
	if (dspclock) *dspclock = c;
	if (parentclock) *parentclock = c;
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_AddFadePoint(HS_CHANNELGROUP* g,
		unsigned long long clock, float volume) {
	if (!g) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(g->system->mutex);
	g->fades.push_back({clock, volume});
	std::sort(g->fades.begin(), g->fades.end(),
		[](const hscore::FadePoint& a, const hscore::FadePoint& b) {
			return a.clock < b.clock;
		});
	return HS_OK;
}
static HS_RESULT HS_ChannelGroup_AddDSP(HS_CHANNELGROUP* g, int index,
		HS_DSP* dsp) {
	if (!g) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(g->system->mutex);
	return hscore::add_dsp_to(g->dsps, index, dsp);
}
static HS_RESULT HS_ChannelGroup_RemoveDSP(HS_CHANNELGROUP* g, HS_DSP* dsp) {
	if (!g) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(g->system->mutex);
	return hscore::remove_dsp_from(g->dsps, dsp);
}
static HS_RESULT HS_ChannelGroup_GetNumDSPs(HS_CHANNELGROUP* g, int* num) {
	if (!g || !num) return HS_ERR_INVALID_PARAM;
	*num = (int)g->dsps.size();
	return HS_OK;
}
static HS_RESULT HS_System_CreateDSP(HS_SYSTEM* sys,
		HS_DSP_DESCRIPTION* desc, HS_DSP** out) {
	if (!sys || !desc || !out) return HS_ERR_INVALID_PARAM;
	/* Create callback and scratch sizing run before publishing,
	 * outside the graph mutex: a spatialiser create builds Steam
	 * Audio effects and must not stall the audio callback. */
	HS_DSP* d = new HS_DSP();
	d->system = sys;
	d->custom = true;
	d->desc = *desc;
	d->state.dsp = d;
	d->state.cooldown = desc->defaultcooldown;
	int inch = desc->inchannels ? desc->inchannels : 2;
	int outch = desc->outchannels ? desc->outchannels : inch;
	d->scratch_in.assign((size_t)sys->block * inch, 0.0f);
	d->scratch_out.assign((size_t)sys->block * outch, 0.0f);
	if (desc->create) desc->create(&d->state);
	std::lock_guard<std::recursive_mutex> lk(sys->mutex);
	sys->dsps.push_back(d);
	*out = d;
	return HS_OK;
}
static HS_RESULT HS_System_CreateDSPByType(HS_SYSTEM* sys, HS_DSP_TYPE type,
		HS_DSP** out) {
	if (!sys || !out || type == HS_DSP_TYPE_UNKNOWN)
		return HS_ERR_INVALID_PARAM;
	HS_DSP* d = new HS_DSP();
	d->system = sys;
	d->type = type;
	hsfx::FxType ft = hsfx::FxType::Unknown;
	switch (type) {
	case HS_DSP_TYPE_SFXREVERB: ft = hsfx::FxType::SfxReverb; break;
	case HS_DSP_TYPE_ECHO: ft = hsfx::FxType::Echo; break;
	case HS_DSP_TYPE_MULTIBAND_EQ:
	case HS_DSP_TYPE_LOWPASS: ft = hsfx::FxType::MultibandEq; break;
	case HS_DSP_TYPE_CHORUS: ft = hsfx::FxType::Chorus; break;
	case HS_DSP_TYPE_FLANGE: ft = hsfx::FxType::Flange; break;
	case HS_DSP_TYPE_DISTORTION: ft = hsfx::FxType::Distortion; break;
	case HS_DSP_TYPE_COMPRESSOR: ft = hsfx::FxType::Compressor; break;
	case HS_DSP_TYPE_PITCHSHIFT: ft = hsfx::FxType::PitchShift; break;
	case HS_DSP_TYPE_FADER: ft = hsfx::FxType::Fader; break;
	case HS_DSP_TYPE_TREMOLO: ft = hsfx::FxType::Tremolo; break;
	case HS_DSP_TYPE_NORMALIZE: ft = hsfx::FxType::Normalize; break;
	case HS_DSP_TYPE_LIMITER: ft = hsfx::FxType::Limiter; break;
	case HS_DSP_TYPE_DELAY: ft = hsfx::FxType::Delay; break;
	case HS_DSP_TYPE_ITECHO: ft = hsfx::FxType::ItEcho; break;
	case HS_DSP_TYPE_OSCILLATOR: ft = hsfx::FxType::Oscillator; break;
	case HS_DSP_TYPE_THREE_EQ: ft = hsfx::FxType::ThreeEq; break;
	case HS_DSP_TYPE_ITLOWPASS: ft = hsfx::FxType::ItLowpass; break;
	case HS_DSP_TYPE_LOWPASS_SIMPLE: ft = hsfx::FxType::LowpassSimple; break;
	case HS_DSP_TYPE_HIGHPASS_SIMPLE: ft = hsfx::FxType::HighpassSimple; break;
	case HS_DSP_TYPE_PARAMEQ: ft = hsfx::FxType::ParamEq; break;
	case HS_DSP_TYPE_CONVOLUTIONREVERB: ft = hsfx::FxType::ConvolutionReverb; break;
	default: break;
	}
	d->fx = hsfx::Fx::create(ft, sys->rate);
	if (!d->fx) { delete d; return HS_ERR_INVALID_PARAM; }
	std::lock_guard<std::recursive_mutex> lk(sys->mutex);
	sys->dsps.push_back(d);
	*out = d;
	return HS_OK;
}
static HS_RESULT HS_DSP_Release(HS_DSP* d) {
	if (!d) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(d->system->mutex);
	hscore::detach_dsp(d->system, d);
	d->released = true; /* freed in Update, never in the callback */
	return HS_OK;
}
static HS_RESULT HS_DSP_SetUserData(HS_DSP* d, void* userdata) {
	if (!d) return HS_ERR_INVALID_PARAM;
	d->state.userdata = userdata;
	return HS_OK;
}
static HS_RESULT HS_DSP_SetChannelFormat(HS_DSP* d, int /*mask*/,
		int numchannels, int /*mode*/) {
	if (!d) return HS_ERR_INVALID_PARAM;
	std::lock_guard<std::recursive_mutex> lk(d->system->mutex);
	d->desc.inchannels = numchannels;
	int inch = numchannels ? numchannels : 2;
	if ((int)d->scratch_in.size() < d->system->block * inch)
		d->scratch_in.assign((size_t)d->system->block * inch, 0.0f);
	return HS_OK;
}
static HS_RESULT HS_DSP_SetParameterFloat(HS_DSP* d, int index, float value) {
	if (!d || !d->fx) return HS_ERR_INVALID_PARAM;
	d->fx->set_param(index, value);
	return HS_OK;
}
static HS_RESULT HS_DSP_GetParameterFloat(HS_DSP* d, int index, float* value,
		char* /*valuestr*/, int /*valuestrlen*/) {
	if (!d || !d->fx || !value) return HS_ERR_INVALID_PARAM;
	*value = d->fx->get_param(index);
	return HS_OK;
}
static HS_RESULT HS_DSP_SetParameterInt(HS_DSP* d, int index, int value) {
	if (!d || !d->fx) return HS_ERR_INVALID_PARAM;
	d->fx->set_param_int(index, value);
	return HS_OK;
}
static HS_RESULT HS_DSP_SetParameterBool(HS_DSP* d, int index, HS_BOOL value) {
	if (!d || !d->fx) return HS_ERR_INVALID_PARAM;
	d->fx->set_param_bool(index, value != 0);
	return HS_OK;
}
static HS_RESULT HS_DSP_SetParameterData(HS_DSP* d, int index, void* data,
		unsigned int length) {
	if (!d || !d->fx) return HS_ERR_INVALID_PARAM;
	d->fx->set_param_data(index, data, length);
	return HS_OK;
}

/* Built-in DSP parameter indices (same order the plugin specs use). */
enum {
	HS_DSP_SFXREVERB_DECAYTIME = hsfx::HSFX_REVERB_DECAYTIME,
	HS_DSP_SFXREVERB_EARLYDELAY = hsfx::HSFX_REVERB_EARLYDELAY,
	HS_DSP_SFXREVERB_LATEDELAY = hsfx::HSFX_REVERB_LATEDELAY,
	HS_DSP_SFXREVERB_HFREFERENCE = hsfx::HSFX_REVERB_HFREFERENCE,
	HS_DSP_SFXREVERB_HFDECAYRATIO = hsfx::HSFX_REVERB_HFDECAYRATIO,
	HS_DSP_SFXREVERB_DIFFUSION = hsfx::HSFX_REVERB_DIFFUSION,
	HS_DSP_SFXREVERB_DENSITY = hsfx::HSFX_REVERB_DENSITY,
	HS_DSP_SFXREVERB_LOWSHELFFREQUENCY = hsfx::HSFX_REVERB_LOWSHELFFREQUENCY,
	HS_DSP_SFXREVERB_LOWSHELFGAIN = hsfx::HSFX_REVERB_LOWSHELFGAIN,
	HS_DSP_SFXREVERB_HIGHCUT = hsfx::HSFX_REVERB_HIGHCUT,
	HS_DSP_SFXREVERB_EARLYLATEMIX = hsfx::HSFX_REVERB_EARLYLATEMIX,
	HS_DSP_SFXREVERB_WETLEVEL = hsfx::HSFX_REVERB_WETLEVEL,
	HS_DSP_SFXREVERB_DRYLEVEL = hsfx::HSFX_REVERB_DRYLEVEL,
	HS_DSP_ECHO_DELAY = hsfx::HSFX_ECHO_DELAY,
	HS_DSP_ECHO_FEEDBACK = hsfx::HSFX_ECHO_FEEDBACK,
	HS_DSP_ECHO_DRYLEVEL = hsfx::HSFX_ECHO_DRYLEVEL,
	HS_DSP_ECHO_WETLEVEL = hsfx::HSFX_ECHO_WETLEVEL,
	HS_DSP_MULTIBAND_EQ_A_FILTER = hsfx::HSFX_MB(0, 0),
	HS_DSP_MULTIBAND_EQ_A_FREQUENCY = hsfx::HSFX_MB(0, 1),
	HS_DSP_MULTIBAND_EQ_A_Q = hsfx::HSFX_MB(0, 2),
	HS_DSP_MULTIBAND_EQ_A_GAIN = hsfx::HSFX_MB(0, 3),
	HS_DSP_MULTIBAND_EQ_B_FILTER = hsfx::HSFX_MB(1, 0),
	HS_DSP_MULTIBAND_EQ_B_FREQUENCY = hsfx::HSFX_MB(1, 1),
	HS_DSP_MULTIBAND_EQ_B_Q = hsfx::HSFX_MB(1, 2),
	HS_DSP_MULTIBAND_EQ_B_GAIN = hsfx::HSFX_MB(1, 3),
	HS_DSP_MULTIBAND_EQ_C_FILTER = hsfx::HSFX_MB(2, 0),
	HS_DSP_MULTIBAND_EQ_C_FREQUENCY = hsfx::HSFX_MB(2, 1),
	HS_DSP_MULTIBAND_EQ_C_Q = hsfx::HSFX_MB(2, 2),
	HS_DSP_MULTIBAND_EQ_C_GAIN = hsfx::HSFX_MB(2, 3),
	HS_DSP_MULTIBAND_EQ_D_FILTER = hsfx::HSFX_MB(3, 0),
	HS_DSP_MULTIBAND_EQ_D_FREQUENCY = hsfx::HSFX_MB(3, 1),
	HS_DSP_MULTIBAND_EQ_D_Q = hsfx::HSFX_MB(3, 2),
	HS_DSP_MULTIBAND_EQ_D_GAIN = hsfx::HSFX_MB(3, 3),
	HS_DSP_MULTIBAND_EQ_E_FILTER = hsfx::HSFX_MB(4, 0),
	HS_DSP_MULTIBAND_EQ_E_FREQUENCY = hsfx::HSFX_MB(4, 1),
	HS_DSP_MULTIBAND_EQ_E_Q = hsfx::HSFX_MB(4, 2),
	HS_DSP_MULTIBAND_EQ_E_GAIN = hsfx::HSFX_MB(4, 3),
	HS_DSP_MULTIBAND_EQ_FILTER_LOWPASS_12DB = 1,
	HS_DSP_MULTIBAND_EQ_FILTER_HIGHPASS_12DB = 4,
	HS_DSP_MULTIBAND_EQ_FILTER_BANDPASS = 10,
	HS_DSP_CHORUS_MIX = hsfx::HSFX_CHORUS_MIX,
	HS_DSP_CHORUS_RATE = hsfx::HSFX_CHORUS_RATE,
	HS_DSP_CHORUS_DEPTH = hsfx::HSFX_CHORUS_DEPTH,
	HS_DSP_FLANGE_MIX = hsfx::HSFX_FLANGE_MIX,
	HS_DSP_FLANGE_DEPTH = hsfx::HSFX_FLANGE_DEPTH,
	HS_DSP_FLANGE_RATE = hsfx::HSFX_FLANGE_RATE,
	HS_DSP_DISTORTION_LEVEL = hsfx::HSFX_DISTORTION_LEVEL,
	HS_DSP_COMPRESSOR_THRESHOLD = hsfx::HSFX_COMP_THRESHOLD,
	HS_DSP_COMPRESSOR_RATIO = hsfx::HSFX_COMP_RATIO,
	HS_DSP_COMPRESSOR_ATTACK = hsfx::HSFX_COMP_ATTACK,
	HS_DSP_COMPRESSOR_RELEASE = hsfx::HSFX_COMP_RELEASE,
	HS_DSP_COMPRESSOR_GAINMAKEUP = hsfx::HSFX_COMP_GAINMAKEUP,
	HS_DSP_PITCHSHIFT_PITCH = hsfx::HSFX_PITCHSHIFT_PITCH,
	HS_DSP_PITCHSHIFT_FFTSIZE = hsfx::HSFX_PITCHSHIFT_FFTSIZE,
	HS_DSP_PITCHSHIFT_OVERLAP = hsfx::HSFX_PITCHSHIFT_OVERLAP,
	HS_DSP_FADER_GAIN = hsfx::HSFX_FADER_GAIN,
	HS_DSP_TREMOLO_FREQUENCY = hsfx::HSFX_TREMOLO_FREQUENCY,
	HS_DSP_TREMOLO_DEPTH = hsfx::HSFX_TREMOLO_DEPTH,
	HS_DSP_TREMOLO_SHAPE = hsfx::HSFX_TREMOLO_SHAPE,
	HS_DSP_TREMOLO_SKEW = hsfx::HSFX_TREMOLO_SKEW,
	HS_DSP_TREMOLO_DUTY = hsfx::HSFX_TREMOLO_DUTY,
	HS_DSP_TREMOLO_SQUARE = hsfx::HSFX_TREMOLO_SQUARE,
	HS_DSP_TREMOLO_PHASE = hsfx::HSFX_TREMOLO_PHASE,
	HS_DSP_TREMOLO_SPREAD = hsfx::HSFX_TREMOLO_SPREAD,
	HS_DSP_NORMALIZE_FADETIME = hsfx::HSFX_NORMALIZE_FADETIME,
	HS_DSP_NORMALIZE_THRESHOLD = hsfx::HSFX_NORMALIZE_THRESHOLD,
	HS_DSP_NORMALIZE_MAXAMP = hsfx::HSFX_NORMALIZE_MAXAMP,
	HS_DSP_LIMITER_RELEASETIME = hsfx::HSFX_LIMITER_RELEASETIME,
	HS_DSP_LIMITER_CEILING = hsfx::HSFX_LIMITER_CEILING,
	HS_DSP_LIMITER_MAXIMIZERGAIN = hsfx::HSFX_LIMITER_MAXIMIZERGAIN,
	HS_DSP_DELAY_CH0 = hsfx::HSFX_DELAY_CH0,
	HS_DSP_DELAY_CH1 = hsfx::HSFX_DELAY_CH1,
	HS_DSP_DELAY_MAXDELAY = hsfx::HSFX_DELAY_MAXDELAY,
	HS_DSP_ITECHO_WETDRYMIX = hsfx::HSFX_ITECHO_WETDRYMIX,
	HS_DSP_ITECHO_FEEDBACK = hsfx::HSFX_ITECHO_FEEDBACK,
	HS_DSP_ITECHO_LEFTDELAY = hsfx::HSFX_ITECHO_LEFTDELAY,
	HS_DSP_ITECHO_RIGHTDELAY = hsfx::HSFX_ITECHO_RIGHTDELAY,
	HS_DSP_ITECHO_PANDELAY = hsfx::HSFX_ITECHO_PANDELAY,
	HS_DSP_OSCILLATOR_TYPE = hsfx::HSFX_OSCILLATOR_TYPE,
	HS_DSP_OSCILLATOR_RATE = hsfx::HSFX_OSCILLATOR_RATE,
	HS_DSP_THREE_EQ_LOWGAIN = hsfx::HSFX_THREE_EQ_LOWGAIN,
	HS_DSP_THREE_EQ_MIDGAIN = hsfx::HSFX_THREE_EQ_MIDGAIN,
	HS_DSP_THREE_EQ_HIGHGAIN = hsfx::HSFX_THREE_EQ_HIGHGAIN,
	HS_DSP_THREE_EQ_LOWCROSSOVER = hsfx::HSFX_THREE_EQ_LOWCROSSOVER,
	HS_DSP_THREE_EQ_HIGHCROSSOVER = hsfx::HSFX_THREE_EQ_HIGHCROSSOVER,
	HS_DSP_THREE_EQ_CROSSOVERSLOPE = hsfx::HSFX_THREE_EQ_CROSSOVERSLOPE,
	HS_DSP_ITLOWPASS_CUTOFF = hsfx::HSFX_ITLOWPASS_CUTOFF,
	HS_DSP_ITLOWPASS_RESONANCE = hsfx::HSFX_ITLOWPASS_RESONANCE,
	HS_DSP_LOWPASS_SIMPLE_CUTOFF = hsfx::HSFX_LOWPASS_SIMPLE_CUTOFF,
	HS_DSP_HIGHPASS_SIMPLE_CUTOFF = hsfx::HSFX_HIGHPASS_SIMPLE_CUTOFF,
	HS_DSP_PARAMEQ_CENTER = hsfx::HSFX_PARAMEQ_CENTER,
	HS_DSP_PARAMEQ_BANDWIDTH = hsfx::HSFX_PARAMEQ_BANDWIDTH,
	HS_DSP_PARAMEQ_GAIN = hsfx::HSFX_PARAMEQ_GAIN,
	HS_DSP_CONVOLUTION_REVERB_PARAM_IR = hsfx::HSFX_CONV_IR,
	HS_DSP_CONVOLUTION_REVERB_PARAM_WET = hsfx::HSFX_CONV_WET,
	HS_DSP_CONVOLUTION_REVERB_PARAM_DRY = hsfx::HSFX_CONV_DRY,
	HS_DSP_CONVOLUTION_REVERB_PARAM_LINKED = hsfx::HSFX_CONV_LINKED
};
