#pragma once

/* VOICE CHAT AND DEVICE SELECTION -- stubs, so the game can COMPILE and RUN.
 *
 * The user's plan: write the requirements as stubs, check that the game stands
 * up, then fill them in one at a time. This is the second half of that, and it
 * came out of actually compiling the game against tg_audio - the first error
 * was "Identifier 'king_microphone' is not a data type", which no amount of
 * reading would have produced as reliably as the compiler did.
 *
 * NOTHING HERE WORKS YET, and that is stated rather than hidden:
 *   - voice chat will be silent in both directions (no capture, no opus)
 *   - the device pickers in the options menu will list nothing
 * Both are counted, so after a session we know whether the game reached them.
 *
 * SIGNATURES ARE COPIED EXACTLY from king's registrations, because a mismatch
 * is a compile error in the GAME, not here - and chasing those one at a time
 * through a 208-file tree is the slow way to do this.
 *
 * get_data() RETURNS AN EMPTY STRING rather than silence-shaped bytes. The
 * network layer sends whatever it gets; handing it a plausible-looking buffer
 * of zeros would put silent voice packets on the wire and look like a working
 * system that nobody can hear. Empty is a failure the caller can see. */

#include <string>

/* MIKROFON ARTIK SAPLAMA DEGIL: gercek yakalama tga_mikrofon.h icinde,
FMOD kayit yolu ve gerekceleriyle. Burada duran saplama yalniz oyunun
derlenmesini sagliyordu. */

/* ---- output and input device selection ----
 *
 * The game has a menu for this (options.nvgt: two lists, a remembered index
 * and a "test output device" button) and the engine used to answer with an
 * empty array and an integer FMOD was never told about - so for a player with
 * more than one audio device the menu did nothing.
 *
 * THE ENGINE IS BROUGHT UP IF IT IS NOT ALREADY: the menu can be opened before
 * anything has played, and an enumeration that returns nothing because there
 * is no system yet looks exactly like a machine with no devices. Same reason
 * load() brings it up.
 *
 * In offline mode the answer is honest but small - the NRT wav writer is the
 * output, so the list describes it and there is nothing to switch to. */
/* Indeksler tga_engine.h'de: mikrofon da girisi okuyor ve o baslik daha
once geliyor. */

static bool tga_cihaz_hazir() { return g_tga_system || tga_engine_init(); }

static unsigned int tga_out_device_count() {
	if (!tga_cihaz_hazir()) return 0;
	int n = 0;
	if (FMOD_System_GetNumDrivers(g_tga_system, &n) != FMOD_OK || n < 0) return 0;
	return (unsigned int)n;
}

static unsigned int tga_in_device_count() {
	if (!tga_cihaz_hazir()) return 0;
	int n = 0, bagli = 0;
	if (FMOD_System_GetRecordNumDrivers(g_tga_system, &n, &bagli) != FMOD_OK || n < 0) return 0;
	return (unsigned int)n;
}

static unsigned int tga_get_out_device() {
	if (g_tga_system) {
		int d = 0;
		if (FMOD_System_GetDriver(g_tga_system, &d) == FMOD_OK && d >= 0)
			return (unsigned int)d;
	}
	return g_tga_out_device;
}

static void tga_set_out_device(unsigned int v) {
	/* Stored even when FMOD refuses, so the menu and the settings file agree:
	the game writes this index to disk and reads it back next launch, and a
	setter that silently kept the old one would make the two disagree. */
	g_tga_out_device = v;
	if (!tga_cihaz_hazir()) return;
	FMOD_System_SetDriver(g_tga_system, (int)v);
}

static unsigned int tga_get_in_device() { return g_tga_in_device; }
static void tga_set_in_device(unsigned int v) {
	/* ARTIK GERCEKTEN KULLANILIYOR. Onceki yorum "kayit henuz uygulanmadi,
	yalnizca hatirlaniyor" diyordu; kayit geldi (king_microphone) ama bu indeks
	kimse tarafindan OKUNMUYORDU -- yani sound_input_device = 2 yazan bir
	script yine cihaz 0'dan kaydediyordu ve API sessizce yaniltiyordu.
	Artik CIHAZI VERILMEMIS her mikrofon bunu izliyor (tga_mikrofon.h
	cihaz_coz); acikca cihaz verilmis olan degismiyor.

	Kaydi SURMEKTE olan bir mikrofon etkilenmiyor: indeks start() aninda
	cozuluyor ve kayit boyunca sabit kaliyor, yoksa durdurma baska bir
	surucuye gidebilirdi. */
	g_tga_in_device = v;
}

/* Shared by both listings: FMOD names a driver into a fixed buffer. */
static CScriptArray* tga_cihaz_dizisi(bool giris) {
	asIScriptEngine* e = g_tga_as_engine;
	if (!e) return nullptr;
	asITypeInfo* ti = e->GetTypeInfoByDecl("array<string>");
	if (!ti) return nullptr;
	CScriptArray* a = CScriptArray::Create(ti, (asUINT)0);
	if (!a) return nullptr;
	const unsigned int n = giris ? tga_in_device_count() : tga_out_device_count();
	char ad[512];
	for (unsigned int i = 0; i < n; i++) {
		ad[0] = 0;
		FMOD_RESULT r;
		if (giris) {
			r = FMOD_System_GetRecordDriverInfo(g_tga_system, (int)i, ad, (int)sizeof(ad),
				nullptr, nullptr, nullptr, nullptr, nullptr);
		} else {
			r = FMOD_System_GetDriverInfo(g_tga_system, (int)i, ad, (int)sizeof(ad),
				nullptr, nullptr, nullptr, nullptr);
		}
		/* A driver that will not name itself still OCCUPIES ITS INDEX: the
		menu selects by position, so skipping one would shift every device
		after it and the player would pick the wrong one. */
		std::string s = (r == FMOD_OK && ad[0]) ? ad : ("device " + std::to_string(i));
		a->InsertLast(&s);
	}
	return a;
}

static CScriptArray* tga_device_list() { return tga_cihaz_dizisi(false); }
static CScriptArray* tga_input_device_list() { return tga_cihaz_dizisi(true); }

/* ---- recording the engine's output ----
 *
 * The game already has a feature for this and tg_audio now has a real capture
 * (tga_capture.h), so these forward to it instead of being dead stubs - which
 * also means the game's own recording key can produce a file to measure. The
 * length argument is ignored: capture writes until it is stopped. */
static bool tga_sc_start(const std::string& dosya, float saniye) {
	return tga_capture_start(dosya, (double)saniye);
}
static bool tga_sc_stop() { return tga_capture_stop(); }
static bool tga_sc_full() { return false; }
static bool tga_sc_recording() { return tga_capture_running(); }
static float tga_sc_elapsed() {
	const double k = tga_capture_frames();
	return (g_tga_rate > 0) ? (float)(k / (double)g_tga_rate) : 0.0f;
}

/* ---- opus ----
 *
 * Returning 0 handles and empty strings: voice chat is silent, not broken in
 * some subtler way. The encoder side is what the game calls per frame while
 * the user talks, so these are the counters that will say whether voice chat
 * is even exercised in a test session. */
/* OPUS ARTIK SAPLAMA DEGIL: gercek kodlayici ve cozucu tga_opus.h icinde,
cerceveleme karariyla birlikte. Burada duran saplamalar yalniz oyunun
derlenmesini sagliyordu. */
