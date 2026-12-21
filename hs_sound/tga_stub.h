#pragma once

/* STUB ACCOUNTING for Phase 3.
 *
 * The plan is the user's: write the game's requirements as stubs first, check
 * that nothing breaks, then fill them in one at a time - explicitly so that a
 * fault appearing later cannot be mistaken for an effect of some half-finished
 * feature and chased in circles.
 *
 * For that to work the stubs have to be LOUD. A silent stub returning a
 * plausible default is the worst thing in this codebase's history: the
 * spatialiser once returned early on a stale handle and every repeated sound
 * played at full scale, dead centre, while every test passed. So each stub
 * records that it was reached, and the record survives the process - the game
 * is a windowed program with no console, so a printf would go nowhere and
 * "loud" has to mean a file on disk.
 *
 * MEASUREMENT IS THE POINT. The scope was taken from what sound_pool.nvgt
 * actually calls, counted at the call sites: listener_x/y/z 67/51/34 times,
 * then stream, pan, pitch, play_looped, set_fx, seek, set_mixer, push_memory,
 * set_hrtf, and the whole mixer type. Which of those the game REACHES at
 * runtime is a different question from which it mentions, and the counters
 * answer it. Filling in a stub nothing ever calls would be work for nobody. */

#include <map>
#include <mutex>
#include <string>

static std::mutex g_tgs_kilit;
static std::map<std::string, unsigned long long> g_tgs_sayac;
static std::string g_tgs_log = "tg_audio_stub.log";
static bool g_tgs_log_acik = true;

static void tga_stub_hit(const char* ad) {
	std::lock_guard<std::mutex> k(g_tgs_kilit);
	unsigned long long& n = g_tgs_sayac[ad];
	n++;
	/* Only the FIRST call writes. A stub inside a per-frame path would
	otherwise fill the disk, and the thing worth knowing - that this call
	happens at all - is established by the first one. The count carries the
	rest. */
	if (n == 1 && g_tgs_log_acik) {
		if (std::FILE* f = std::fopen(g_tgs_log.c_str(), "a")) {
			std::fprintf(f, "SAPLAMA ILK CAGRI: %s\n", ad);
			std::fclose(f);
		}
	}
}

/* Reported as text rather than through a per-name query, because the useful
 * question is "what did this session touch" and that is one call, printable
 * straight into a log or a diagnostic key. */
static std::string tga_stub_report() {
	std::lock_guard<std::mutex> k(g_tgs_kilit);
	if (g_tgs_sayac.empty()) return "saplama cagrilmadi";
	std::string s;
	for (std::map<std::string, unsigned long long>::const_iterator i = g_tgs_sayac.begin();
		i != g_tgs_sayac.end(); ++i) {
		char tmp[160];
		std::snprintf(tmp, sizeof(tmp), "%s=%llu", i->first.c_str(), i->second);
		if (!s.empty()) s += ", ";
		s += tmp;
	}
	return s;
}

static int tga_stub_count(const std::string& ad) {
	std::lock_guard<std::mutex> k(g_tgs_kilit);
	std::map<std::string, unsigned long long>::const_iterator i = g_tgs_sayac.find(ad);
	return i == g_tgs_sayac.end() ? 0 : (int)i->second;
}

static int tga_stub_total() {
	std::lock_guard<std::mutex> k(g_tgs_kilit);
	int n = 0;
	for (std::map<std::string, unsigned long long>::const_iterator i = g_tgs_sayac.begin();
		i != g_tgs_sayac.end(); ++i) {
		n += (int)i->second;
	}
	return n;
}

static void tga_stub_reset() {
	std::lock_guard<std::mutex> k(g_tgs_kilit);
	g_tgs_sayac.clear();
}

static void tga_stub_log_path(const std::string& yol) {
	std::lock_guard<std::mutex> k(g_tgs_kilit);
	g_tgs_log = yol;
	g_tgs_log_acik = !yol.empty();
}
