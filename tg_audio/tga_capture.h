#pragma once

/* OUTPUT CAPTURE -- records what the device actually plays.
 *
 * Why this exists: the artefact the user hears was captured once, on the old
 * engine, and that recording is the only hard description of it we have
 * (client/parca_B_40_48.wav: a full-scale burst in ONE channel, 174 samples
 * railed, about 21 ms, 40 dB above its surroundings). tg_audio had no
 * equivalent, so every device-side claim rested on hearing rather than on
 * measurement, and offline rendering cannot stand in: the NRT path has no
 * mixer thread, no output buffer and no device clock, which is exactly where
 * the interesting failures live.
 *
 * THE MIXER THREAD MUST NOT BLOCK. File I/O on the audio callback would starve
 * the mixer and produce dropouts - manufacturing the very class of artefact
 * this tool is meant to find, and doing it most often when the machine is
 * busiest. So the DSP callback does nothing but copy into a preallocated ring
 * buffer with two atomic indices; the game thread converts and writes. Nothing
 * is allocated, locked or opened while the mixer is running.
 *
 * DROPS ARE COUNTED AND REPORTED. If the writer cannot keep up, frames are
 * lost and the file gets a seam that looks exactly like a defect. A capture
 * tool that can silently fabricate its own artefact is worse than none, so
 * tga_capture_dropped() has to be checked before any file it produced is
 * believed. */

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static FMOD_DSP_DESCRIPTION g_tgc_desc{};
static FMOD_DSP* g_tgc_dsp = nullptr;
static FMOD_CHANNELGROUP* g_tgc_group = nullptr;
static std::FILE* g_tgc_file = nullptr;
static std::string g_tgc_path;

/* Single producer (mixer) and single consumer (game thread), so two indices
 * and no lock. The buffer holds interleaved floats exactly as the DSP sees
 * them; converting to 16 bit happens on the consumer side where it is free. */
static std::vector<float> g_tgc_ring;
static std::atomic<unsigned long long> g_tgc_yaz{0};
static std::atomic<unsigned long long> g_tgc_oku{0};
static std::atomic<unsigned int> g_tgc_kanal{0};
static std::atomic<unsigned long long> g_tgc_kare{0};
static std::atomic<unsigned long long> g_tgc_dusen{0};
static std::atomic<unsigned int> g_tgc_tepe_milyonda{0};
static std::atomic<unsigned long long> g_tgc_kirpilan{0};
static std::atomic<bool> g_tgc_acik{false};
static unsigned long long g_tgc_yazilan_kare = 0;

static FMOD_RESULT F_CALL tgc_read_cb(FMOD_DSP_STATE* /*dsp_state*/,
	float* inbuffer, float* outbuffer, unsigned int length,
	int inchannels, int* outchannels) {
	const int outch = (outchannels && *outchannels > 0) ? *outchannels : 0;
	/* Pass through FIRST and unconditionally. Capture is a diagnostic; it must
	never be able to change or silence what the user hears, even when its own
	buffer is full or it has been torn down underneath us. */
	if (outch > 0 && inbuffer && outbuffer) {
		const int n = (inchannels < outch) ? inchannels : outch;
		for (unsigned int i = 0; i < length; i++) {
			for (int c = 0; c < outch; c++) {
				outbuffer[i * outch + c] =
					(c < n) ? inbuffer[i * inchannels + c] : 0.0f;
			}
		}
	}
	if (!g_tgc_acik.load(std::memory_order_acquire) || outch <= 0 || !outbuffer) {
		return FMOD_OK;
	}
	g_tgc_kanal.store((unsigned int)outch, std::memory_order_relaxed);

	const unsigned long long kap = (unsigned long long)g_tgc_ring.size();
	if (!kap) return FMOD_OK;
	const unsigned long long yaz = g_tgc_yaz.load(std::memory_order_relaxed);
	const unsigned long long oku = g_tgc_oku.load(std::memory_order_acquire);
	const unsigned long long gereken = (unsigned long long)length * (unsigned long long)outch;
	/* Capacity is checked before writing anything, so a block is either
	captured whole or dropped whole - a half-written block would put a seam in
	the file that no reader could tell from a real one. */
	if (yaz - oku + gereken > kap) {
		g_tgc_dusen.fetch_add(length, std::memory_order_relaxed);
		return FMOD_OK;
	}
	unsigned int tepe_m = g_tgc_tepe_milyonda.load(std::memory_order_relaxed);
	unsigned long long kirp = 0;
	for (unsigned long long i = 0; i < gereken; i++) {
		const float v = outbuffer[i];
		g_tgc_ring[(size_t)((yaz + i) % kap)] = v;
		const float a = v < 0.0f ? -v : v;
		const unsigned int am = (unsigned int)(a * 1000000.0f);
		if (am > tepe_m) tepe_m = am;
		if (a >= 1.0f) kirp++;
	}
	g_tgc_tepe_milyonda.store(tepe_m, std::memory_order_relaxed);
	if (kirp) g_tgc_kirpilan.fetch_add(kirp, std::memory_order_relaxed);
	g_tgc_yaz.store(yaz + gereken, std::memory_order_release);
	g_tgc_kare.fetch_add(length, std::memory_order_relaxed);
	return FMOD_OK;
}

/* FMOD 2.04 entry point. The body above is kept verbatim and reached through
this wrapper so the capture logic stays one implementation: FMOD_DSP_BUFFER
carries exactly what the old signature passed loose (buffer + numchannels).
outchannels is read, never written -- under 2.04 the count is fixed by the
descriptor (outchannels 0 = same as in), so there is nothing left to report
back. */
static FMOD_RESULT F_CALL tgc_process_cb(FMOD_DSP_STATE* dsp_state,
	unsigned int length, const FMOD_DSP_BUFFER* inbuffer,
	const FMOD_DSP_BUFFER* outbuffer) {
	int outch = outbuffer ? outbuffer->numchannels : 0;
	return tgc_read_cb(dsp_state,
		inbuffer ? inbuffer->buffer : nullptr,
		outbuffer ? outbuffer->buffer : nullptr,
		length,
		inbuffer ? inbuffer->numchannels : 0,
		&outch);
}

/* A 16 bit header with zeroed sizes, patched when the capture stops. 16 bit
 * and not float so the recording is directly comparable with the user's own
 * recording of the artefact and readable by the existing checkers; the true
 * pre-quantisation peak is tracked separately so clipping cannot hide. */
static void tgc_header_yaz(std::FILE* f, int kanal, int hiz) {
	const unsigned int blok = (unsigned int)kanal * 2u;
	unsigned char h[44];
	std::memcpy(h + 0, "RIFF", 4);
	std::memset(h + 4, 0, 4);
	std::memcpy(h + 8, "WAVEfmt ", 8);
	const unsigned int onalti = 16;
	std::memcpy(h + 16, &onalti, 4);
	const unsigned short pcm = 1, kan = (unsigned short)kanal, bit = 16;
	std::memcpy(h + 20, &pcm, 2);
	std::memcpy(h + 22, &kan, 2);
	const unsigned int hz = (unsigned int)hiz, bps = (unsigned int)hiz * blok;
	std::memcpy(h + 24, &hz, 4);
	std::memcpy(h + 28, &bps, 4);
	const unsigned short hiza = (unsigned short)blok;
	std::memcpy(h + 32, &hiza, 2);
	std::memcpy(h + 34, &bit, 2);
	std::memcpy(h + 36, "data", 4);
	std::memset(h + 40, 0, 4);
	std::fwrite(h, 1, sizeof(h), f);
}

/* Drains the ring to disk. Called from the game thread only. */
static void tga_capture_drain() {
	if (!g_tgc_file) return;
	const unsigned long long kap = (unsigned long long)g_tgc_ring.size();
	if (!kap) return;
	const unsigned long long yaz = g_tgc_yaz.load(std::memory_order_acquire);
	unsigned long long oku = g_tgc_oku.load(std::memory_order_relaxed);
	if (yaz == oku) return;
	const unsigned int kanal = g_tgc_kanal.load(std::memory_order_relaxed);
	if (!kanal) return;
	std::vector<short> cik;
	cik.reserve((size_t)(yaz - oku));
	while (oku < yaz) {
		float v = g_tgc_ring[(size_t)(oku % kap)];
		if (v > 1.0f) v = 1.0f;
		if (v < -1.0f) v = -1.0f;
		/* ROUND to nearest, do not truncate. Measured against the NRT
		wavwriter, whose output is the reference this instrument is validated
		on: truncating toward zero left most samples 1 LSB low (RMS difference
		0.75, peak 4446 against 4447), which is inaudible but prevents the
		check from being an exact identity - and an exact identity is the only
		assertion strong enough for a tool that will be used to decide whether
		a seam in a recording is real. */
		const float olcek = v * 32767.0f;
		cik.push_back((short)(olcek >= 0.0f ? (olcek + 0.5f) : (olcek - 0.5f)));
		oku++;
	}
	std::fwrite(cik.data(), sizeof(short), cik.size(), g_tgc_file);
	g_tgc_yazilan_kare += (unsigned long long)cik.size() / kanal;
	g_tgc_oku.store(oku, std::memory_order_release);
}

static bool g_tgc_post_master = false;
static bool tga_capture_start_ex(const std::string& yol, double saniye,
	bool post_master) {
	if (!g_tga_system || g_tgc_acik.load(std::memory_order_acquire)) return false;
	if (g_tga_rate <= 0) return false;
	if (saniye < 0.25) saniye = 0.25;
	if (saniye > 60.0) saniye = 60.0;

	if (FMOD_System_GetMasterChannelGroup(g_tga_system, &g_tgc_group) != FMOD_OK
		|| !g_tgc_group) {
		g_tgc_group = nullptr;
		return false;
	}

	/* Everything is allocated and opened BEFORE the DSP joins the graph, so
	the mixer never meets a half-built capture. */
	g_tgc_ring.assign((size_t)((double)g_tga_rate * saniye) * 2u, 0.0f);
	g_tgc_yaz.store(0, std::memory_order_relaxed);
	g_tgc_oku.store(0, std::memory_order_relaxed);
	g_tgc_kanal.store(0, std::memory_order_relaxed);
	g_tgc_kare.store(0, std::memory_order_relaxed);
	g_tgc_dusen.store(0, std::memory_order_relaxed);
	g_tgc_tepe_milyonda.store(0, std::memory_order_relaxed);
	g_tgc_kirpilan.store(0, std::memory_order_relaxed);
	g_tgc_yazilan_kare = 0;
	g_tgc_path = yol;

	g_tgc_file = std::fopen(yol.c_str(), "wb");
	if (!g_tgc_file) { g_tgc_ring.clear(); g_tgc_group = nullptr; return false; }
	/* Two channels assumed for the header and patched at stop if the mixer
	turns out to deliver something else. */
	tgc_header_yaz(g_tgc_file, 2, g_tga_rate);

	g_tgc_desc = FMOD_DSP_DESCRIPTION{};
	g_tgc_desc.pluginsdkversion = FMOD_PLUGIN_SDK_VERSION;
	strncpy(g_tgc_desc.name, "tg_audio capture", sizeof(g_tgc_desc.name) - 1);
	g_tgc_desc.version = 1;
	/* FMOD 2.04 DSP API. The old read/shouldiprocess callbacks are gone and
	FMOD_DSP_PROCESS_CALLBACK is the only entry point; numinputbuffers and
	numoutputbuffers were replaced by a channel contract declared up front:
	inchannels 0 = accept any, outchannels 0 = emit the same count as came in.
	That pair reproduces what this DSP did before (1 buffer in, 1 out, channel
	count passed through), so the capture body below is unchanged. */
	g_tgc_desc.mode = FMOD_DSP_MODE_FILTER;
	g_tgc_desc.inchannels = 0;
	g_tgc_desc.outchannels = 0;
	g_tgc_desc.process = tgc_process_cb;

	if (FMOD_System_CreateDSP(g_tga_system, &g_tgc_desc, &g_tgc_dsp) != FMOD_OK
		|| !g_tgc_dsp) {
		std::fclose(g_tgc_file);
		g_tgc_file = nullptr;
		g_tgc_ring.clear();
		g_tgc_dsp = nullptr;
		g_tgc_group = nullptr;
		return false;
	}
	/* Master grubun TAIL'i.
	!!! ONCEKI YORUM YANLISTI: "cikistan once en son sey, yani kaydedilen sey
	calanin aynisi, master fade dahil" diyordu. FMOD'da TAIL GIRISE en yakin
	uc (fmod_common.h: HEAD = cikisa en yakin, TAIL = girise en yakin) ve
	fader ikisinin arasinda. Yani teyp MASTER FADER'DAN ONCE dinliyor --
	olculmus davranis da bu ve butun ses testleri ona dayaniyor:
	set_sound_master_volume(0) ile kosarken kayitta tepe hala cikiyor, yani
	paket sessiz kosup gercek seviyeleri olcebiliyor. Master EQ ise HEAD'de,
	yani teyp onu GORMEZ; EQ'nun etkisi cevrimdisi render ile olculuyor
	(t_master_eq). */
	/* Default tap is the TAIL (before the master fader, the
	 * measured behaviour existing tests rely on). The post
	 * variant taps the HEAD, after master volume and EQ: what
	 * the player actually hears, for master-volume proof. */
	g_tgc_post_master = post_master;
	if (FMOD_ChannelGroup_AddDSP(g_tgc_group,
		post_master ? FMOD_CHANNELCONTROL_DSP_HEAD
			: FMOD_CHANNELCONTROL_DSP_TAIL,
		g_tgc_dsp) != FMOD_OK) {
		FMOD_DSP_Release(g_tgc_dsp);
		g_tgc_dsp = nullptr;
		std::fclose(g_tgc_file);
		g_tgc_file = nullptr;
		g_tgc_ring.clear();
		g_tgc_group = nullptr;
		return false;
	}
	g_tgc_acik.store(true, std::memory_order_release);
	return true;
}

static bool tga_capture_start(const std::string& yol, double saniye) {
	return tga_capture_start_ex(yol, saniye, false);
}
static bool tga_capture_start_post(const std::string& yol,
	double saniye) {
	return tga_capture_start_ex(yol, saniye, true);
}

static bool tga_capture_stop() {
	if (!g_tgc_acik.load(std::memory_order_acquire)) return false;
	g_tgc_acik.store(false, std::memory_order_release);

	/* Detach before releasing. The same ordering the spatialiser needed:
	releasing a DSP still in the graph defers its destruction and leaves it
	running over a buffer we are about to free. */
	if (g_tgc_group && g_tgc_dsp) {
		FMOD_ChannelGroup_RemoveDSP(g_tgc_group, g_tgc_dsp);
	}
	if (g_tga_system) FMOD_System_Update(g_tga_system);
	if (g_tgc_dsp) {
		FMOD_DSP_Release(g_tgc_dsp);
		g_tgc_dsp = nullptr;
	}
	g_tgc_group = nullptr;

	/* Whatever the mixer left behind is written now that nothing is producing. */
	tga_capture_drain();

	if (g_tgc_file) {
		const unsigned int kanal = g_tgc_kanal.load(std::memory_order_relaxed)
			? g_tgc_kanal.load(std::memory_order_relaxed) : 2u;
		const unsigned int veri = (unsigned int)(g_tgc_yazilan_kare * kanal * 2ull);
		const unsigned int riff = 36u + veri;
		const unsigned short kan = (unsigned short)kanal;
		const unsigned int blok = kanal * 2u;
		const unsigned int bps = (unsigned int)g_tga_rate * blok;
		const unsigned short hiza = (unsigned short)blok;
		std::fseek(g_tgc_file, 4, SEEK_SET);
		std::fwrite(&riff, 4, 1, g_tgc_file);
		std::fseek(g_tgc_file, 22, SEEK_SET);
		std::fwrite(&kan, 2, 1, g_tgc_file);
		std::fseek(g_tgc_file, 28, SEEK_SET);
		std::fwrite(&bps, 4, 1, g_tgc_file);
		std::fseek(g_tgc_file, 32, SEEK_SET);
		std::fwrite(&hiza, 2, 1, g_tgc_file);
		std::fseek(g_tgc_file, 40, SEEK_SET);
		std::fwrite(&veri, 4, 1, g_tgc_file);
		std::fclose(g_tgc_file);
		g_tgc_file = nullptr;
	}
	g_tgc_ring.clear();
	g_tgc_ring.shrink_to_fit();
	return true;
}

static bool tga_capture_running() { return g_tgc_acik.load(std::memory_order_acquire); }
static double tga_capture_frames() { return (double)g_tgc_kare.load(std::memory_order_relaxed); }
static double tga_capture_written() { return (double)g_tgc_yazilan_kare; }
/* MUST be checked before trusting a capture: a dropped block is a seam in the
 * file that reads exactly like the defect being hunted. */
static double tga_capture_dropped() { return (double)g_tgc_dusen.load(std::memory_order_relaxed); }
static double tga_capture_peak() {
	return (double)g_tgc_tepe_milyonda.load(std::memory_order_relaxed) / 1000000.0;
}
/* Non-zero means the mix exceeded full scale before quantisation, so the file
 * understates what happened and the peak above is the honest number. */
static double tga_capture_clipped() { return (double)g_tgc_kirpilan.load(std::memory_order_relaxed); }
