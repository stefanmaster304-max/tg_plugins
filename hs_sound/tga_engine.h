/* FMOD system ownership.
 *
 * The master channel group is left EMPTY on purpose: no EQ, no limiter, no
 * sanitizer. The previous engine put a three-band EQ and a one-second-release
 * limiter here, and a single peak reaching the limiter ducked the entire mix
 * for a second. legacy_sound, which sounded clean in this game, has nothing
 * on its master either. Nothing in this file attaches a DSP to the master,
 * and nothing later should.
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

#include <vector>
#include <thread>
#include <chrono>
#include <atomic>
#include "tga_phonon.h"

HS_SYSTEM* g_tga_system = nullptr;
static int g_tga_rate = 0;

/* SECILI CIHAZ INDEKSLERI, motor genelinde.
 *
 * Burada duruyorlar (govdeleri tga_ses_sohbeti.h'de) cunku MIKROFON da giris
 * indeksini okuyor ve o baslik daha onceden geliyor. Ayri tutmak bir sure
 * sessiz bir kusur uretti: kuresel secim saklaniyordu ama hicbir mikrofon
 * ona bakmiyordu, yani sound_input_device = 2 yazan bir script yine cihaz
 * 0'dan kaydediyordu. */
static unsigned int g_tga_out_device = 0;
static unsigned int g_tga_in_device = 0;
static int g_tga_block = 0;
/* Whether the output is the offline renderer. The shutdown fade needs
different stopping conditions in the two modes and cannot guess. */
static bool g_tga_nrt = false;
/* Bumped on every init.
 *
 * A sound that outlived an init -> shutdown -> init cycle passed the
 * "is the system null" guard, because after the second init the pointer is
 * non-null again - and then called HS_Sound_Release on a handle belonging
 * to the destroyed system. Comparing generations instead of null-checking
 * catches that: handles from an earlier generation are dead whatever the
 * current pointer says. */
/* NRT'DE AKISLAR SENKRON MU. Varsayilan EVET ve oyle kalmali: NRT render
gecikmesiz bir update dongusu, asenkron bir cozucu ona yetisemez ve olcum
basamak gorur.
KAPATILABILIR OLMASININ TEK SEBEBI ACLIK SAYACINI KANITLAMAK. Senkron akista
kaybedilecek bir yaris yok, yani sayac orada ASLA kipirdamiyor -- ve
dogrulanmamis bir guvenlik gostergesi sonsuza kadar "her sey yolunda" der,
yani yoktan kotudur. Bir test bunu kapatip sayacin gercekten atesledigini
gosteriyor, sonra varsayilana donuyor. */
/* Init'ten ONCE uygulanan akis arabellegi, ms. 0 = FMOD'un varsayilani
(400 ms). Init sonrasi SetStreamBufferSize cagrisi olculerek etkisiz bulundu. */
static unsigned int g_tga_akis_tampon_ms = 0;
static void tga_set_stream_buffer_ms_preinit(double ms) {
	g_tga_akis_tampon_ms = (ms > 0.0) ? (unsigned int)ms : 0u;
}
static double tga_get_stream_buffer_ms_preinit() {
	return (double)g_tga_akis_tampon_ms;
}

static std::atomic<bool> g_tga_nrt_senkron_akis{true};
static void tga_set_nrt_sync_streams(bool v) {
	g_tga_nrt_senkron_akis.store(v, std::memory_order_relaxed);
}
static bool tga_get_nrt_sync_streams() {
	return g_tga_nrt_senkron_akis.load(std::memory_order_relaxed);
}

static unsigned int g_tga_generation = 0;

/* ---- AKIS SAGLIGI: aclik izleniyor, varsayilmiyor ----
 *
 * Bir akisin cozme arabellegi, mikser ondan isteyecegi ana kadar dolmak
 * zorunda; dolmazsa FMOD eksik kisma SESSIZLIK basip devam ediyor -- duyulabilir
 * bir bosluk, yani bu motorun bastan yazilma sebebi olan kusur sinifinin
 * aynisi.
 *
 * NRT testleri bunu bilerek tetikledi: render gecikmesiz bir
 * HS_System_Update dongusu, mikser CPU ne kadar hizliysa o kadar ilerliyor
 * ve asenkron akis ipligi yetisemiyor. Olculdu: sinir 2.0 iken 2.61 basamak.
 *
 * GERCEK CIHAZDA mikser gercek zamanda tukettigi icin cozucunun bir arabellek
 * periyodu kadar payi var -- ama pay bagisikilik degil. Disk mesgulse, ayni
 * anda cok akis varsa, ya da akis ipligi CPU'yu oyun ipligine kaptirirsa yine
 * aclik olur.
 *
 * O yuzden OLCULUYOR. HS_Sound_GetOpenState ses basina `starving` ve
 * `percentbuffered` bildiriyor; motor her canli akisi kare basina bir kez
 * yokluyor (tga_update, ki oyun onu zaten cagiriyor). Saglikli bir oturum 0
 * aclik ve 100'e yakin en dusuk arabellek okur; okumadigi an D tusu dokumu
 * bunu soyluyor, oyuncunun duymasi ve kimsenin sebebini bilmemesi yerine. */
static std::vector<HS_SOUND*> g_tga_canli_akis;

static void tga_akis_kaydet(HS_SOUND* s) {
	if (s) g_tga_canli_akis.push_back(s);
}
static void tga_akis_sil(HS_SOUND* s) {
	if (!s) return;
	for (size_t i = 0; i < g_tga_canli_akis.size(); i++) {
		if (g_tga_canli_akis[i] == s) {
			g_tga_canli_akis[i] = g_tga_canli_akis.back();
			g_tga_canli_akis.pop_back();
			return;
		}
	}
}
static unsigned int tga_stream_live() {
	return (unsigned int)g_tga_canli_akis.size();
}
static void tga_reset_stream_health() {
	/* Sayac kalmadi; cagri duruyor cunku testler ve dokum onu cagiriyor ve
	ileride gercekten olcebilecegimiz bir sey eklenirse yeri burasi. */
}
/* Payi buyutmek icin kol. Pesinen buyutulmuyor -- varsayilan FMOD'un ve
sayilar yeterli olup olmadigini soyluyor. */
static void tga_set_stream_buffer_ms(double ms) {
	if (!g_tga_system || !(ms > 0.0)) return;
	HS_System_SetStreamBufferSize(g_tga_system,
		(unsigned int)ms, HS_TIMEUNIT_MS);
}


/* Channel limits, settable before init.
 *
 * maxchannels is FMOD's VIRTUAL voice count - how many Channel objects can
 * exist. The number actually mixed is the SOFTWARE channel count, which
 * defaults to 64, and the difference is what FMOD virtualises. The 1500
 * channel stress test measured "total 512, real 64, virtual 448": every
 * play() succeeded and only 64 sources were audible.
 *
 * That matters twice over. For the game, a source that gets virtualised goes
 * silent without an error, which is about the hardest symptom to attribute.
 * And for measuring the cost of creating a spatialiser: with 64 real
 * channels, 1436 of those 1500 effects were never processing, so a test that
 * only varies the number CREATED says nothing about contention between
 * effects that are actually running. */
static int g_tga_max_channels = 512;
static int g_tga_software_channels = 0;   /* 0 = FMOD default */

static void tga_set_max_channels(int n) { if (n > 0) g_tga_max_channels = n; }
static int tga_get_max_channels() { return g_tga_max_channels; }
static void tga_set_software_channels(int n) { if (n >= 0) g_tga_software_channels = n; }
static int tga_get_software_channels() {
	if (!g_tga_system) return g_tga_software_channels;
	int n = 0;
	HS_System_GetSoftwareChannels(g_tga_system, &n);
	return n;
}

/* DEFERRED SOUND RELEASE.
 *
 * close() has to fade the channel for the same reason stop() does (measured:
 * a close while playing left a 0.4754 step where the legitimate maximum was
 * 0.0484), but releasing the HS_SOUND cuts the fading channel off and the
 * step comes straight back. So the sound is parked here with the channel that
 * is still fading on it, and released once that channel reports it has
 * stopped.
 *
 * The DSP is parked here too, and for a sharper reason. A DSP belongs to the
 * channel it was added to, so when stop() ends a channel the spatialiser has
 * to go with it. It cannot be released immediately - the channel is still
 * fading and would lose its spatialiser mid-fade - so it waits here with the
 * sound.
 *
 * MEASURED, and this is why it matters: keeping the DSP across a stop meant
 * that play() created a fresh channel while attach_dsp() saw a non-null dsp
 * and returned early, so the second and every later playback of a sound ran
 * with NO spatialiser at all - full level, no direction, no distance. Twenty
 * out-of-range sources churned through stop/play peaked at FULL SCALE where
 * they should have been silent. In a game that is every footstep, every shot
 * and every animal voice after its first play.
 *
 * Drained from load, play, close and tga_render. A game loop that only plays
 * and never loads would hold a few sounds longer than necessary; that is a
 * bounded delay, not a leak, and Phase 3 gives the game a per-frame call that
 * drains it.
 */
struct tga_pending_release {
	HS_SOUND* snd;
	HS_DSP* dsp;
	HS_CHANNEL* ch;
	/* Parent-clock tick from which this channel may be stopped - the end of
	its fade. Zero means there is nothing to stop and the entry is waiting
	only to be released.

	This exists because HS_Channel_SetDelay cannot be used to end the fade.
	MEASURED by disabling each part of stop() separately, on two renders that
	differ only in whether a silent out-of-range source stops:
	    fade points + SetDelay   survivor ends up 32 samples late
	    fade points alone        survivor BIT-IDENTICAL to the reference
	    SetDelay alone           32 samples late again, same sample
	    plain Channel_Stop       aligned
	So scheduling a stop with SetDelay shifts the output of OTHER channels by
	32 samples. A 32-sample step in a stream is a click, and the user hears it
	on tonal material and not on broadband material - which is what the
	measurement says too (shape ratio 6.05x on a tone, invisible in noise).
	Ruled out before reaching this: the deferred release itself (drain
	disabled, shift persisted), virtualisation (persisted at SANAL 0), the
	pass-through fallback (six legs zero) and split blocks (the DSP always gets
	exactly 512 samples). */
	unsigned long long dur_saati;
	/* Play sequence of the channel this entry was parked for.
	 * Channels are pooled and recycled: a fading one-shot that
	 * ends naturally can be handed to a NEW sound before this
	 * entry drains, and stopping/pausing by raw pointer then
	 * kills the new sound after about one block (bug report
	 * 2026-12-21: pos=10 ms, playing=false; repetition without
	 * stop()/close() failing 9/10). The drain only acts when
	 * the sequence still matches. */
	unsigned long long seq = 0;
};
static std::vector<tga_pending_release> g_tga_pending;

/* Channels fading out on their way to being PAUSED, with the parent-clock
 * tick at which the pause may happen.
 *
 * Separate from the release list because the outcome is different: these
 * channels are not finished, they are going to sleep and will be resumed. A
 * resume before the fade ends has to CANCEL the entry, or the sound would
 * pause itself moments after being woken.
 *
 * HS_Channel_SetDelay is deliberately not used to schedule this, for the
 * same reason stop() no longer uses it: it shifts the output of every other
 * channel by 32 samples. */
struct tga_pending_pause {
	HS_CHANNEL* ch;
	unsigned long long saat;
	unsigned long long seq = 0; /* see tga_pending_release::seq */
};
/* Duraklatma fade uzunlugu, ms. Stop'un 10 ms'sinden AYRI: duraklatmada
fade suresi bildirilen konuma dogrudan ekleniyor (kanal o kadar calmaya
devam ediyor), o yuzden olculup secildi. */
static int g_tga_pause_fade_ms = 10;
static void tga_set_pause_fade_ms(int ms) { if (ms >= 0 && ms <= 100) g_tga_pause_fade_ms = ms; }
static int tga_get_pause_fade_ms() { return g_tga_pause_fade_ms; }

static std::vector<tga_pending_pause> g_tga_pending_pause;

/* Where the next drain resumes its scan. See TARAMA_SINIRI: the scan is
 * bounded, so the cursor is what keeps every entry getting looked at. */
static size_t g_tga_imlec = 0;

static void tga_pause_iptal(HS_CHANNEL* ch) {
	for (size_t i = 0; i < g_tga_pending_pause.size(); i++) {
		if (g_tga_pending_pause[i].ch == ch) {
			g_tga_pending_pause.erase(g_tga_pending_pause.begin() + i);
			return;
		}
	}
}

/* Every spatialiser currently attached to a live channel.
 *
 * MEASURED: 310 created, 300 released. The ten missing were the sounds still
 * playing when the engine shut down - their DSPs are held by the sound
 * objects, never enter the pending list, and HS_System_Close destroys them
 * WITHOUT invoking a plugin's release callback, so their state objects
 * leaked. Harmless at process end, but the engine can be shut down and
 * re-initialised in one process and then it leaks per cycle - and
 * "mostly released" is not a lifetime anyone can reason about later.
 *
 * Game thread only. The DSP release callback was measured running on the game
 * thread as well (same thread id across every route, zero on another), so
 * this list needs no synchronisation - and that measurement is also what
 * makes an effect pool possible without a lock. */
/* Bir DSP ya bir KANALA ya bir GRUBA takili. Ikisi de tutuluyor cunku
kapanista AYIRMA SIRASI onemli (asagidaki olcum notu): grup efektleri
ayrilmadan birakilirsa FMOD onlari grafikte tutuyor ve yikimi
System_Close icine kaciriyor. */
struct tga_live_dsp { HS_DSP* dsp; HS_CHANNEL* ch; HS_CHANNELGROUP* grup; };
static std::vector<tga_live_dsp> g_tga_live_dsps;

static unsigned int g_tga_live_at_shutdown = 0;
static unsigned int tga_live_at_shutdown() { return g_tga_live_at_shutdown; }
static unsigned int tga_live_now() { return (unsigned int)g_tga_live_dsps.size(); }

static void tga_live_dsp_add(HS_DSP* d, HS_CHANNEL* c) {
	if (d) g_tga_live_dsps.push_back(tga_live_dsp{ d, c, nullptr });
}
static void tga_live_dsp_add_grup(HS_DSP* d, HS_CHANNELGROUP* g) {
	if (d) g_tga_live_dsps.push_back(tga_live_dsp{ d, nullptr, g });
}
static void tga_live_dsp_remove(HS_DSP* d) {
	if (!d) return;
	for (size_t i = 0; i < g_tga_live_dsps.size(); i++) {
		if (g_tga_live_dsps[i].dsp == d) { g_tga_live_dsps.erase(g_tga_live_dsps.begin() + i); return; }
	}
}

/* FMOD REQUIRES System::update() PERIODICALLY, and nothing was calling it.
 *
 * MEASURED on a real device: 310 spatialisers created, ZERO released. Every
 * positioned play() leaked an IPLBinauralEffect, an IPLDirectEffect, three
 * audio buffers, a state object and an FMOD DSP. At this game's retrigger
 * rate that is about forty leaks a second.
 *
 * HS_DSP_Release does not destroy immediately when the DSP is still in the
 * graph; the destruction - and therefore our release callback, which frees the
 * Steam Audio state - is deferred to System::update(). Offline this never
 * showed, because tga_render() calls update() on every block. On a device
 * nobody did. Third time an offline test has been blind to something: it
 * cannot see thread timing, it cannot see a device-paced fade, and it cannot
 * see a missing update.
 *
 * Two mechanisms, deliberately:
 *   tga_update()  the explicit per-frame hook, which is FMOD's actual
 *                 contract and what the game will call from its loop
 *   here         a safety net, so a game that forgets cannot leak - the
 *                 drain already runs from load, play and close
 *
 * Called only from game-thread paths. Never from the DSP callback. */
static void tga_system_update() {
	if (g_tga_system) HS_System_Update(g_tga_system);
}

static unsigned int tga_pending_size() { return (unsigned int)g_tga_pending.size(); }

/* HOW LONG THE DRAIN BLOCKS THE GAME THREAD.
 *
 * The user hears the scratch at mass-teardown moments - once when 400 sources
 * were closed, once at the very end when 800 were - on a machine with memory
 * freed, so it is not paging. FMODs CPU figure shows nothing, which fits: the
 * suspicion is not load but BLOCKING. A drain releasing hundreds of sounds in
 * one call takes FMODs internal locks hundreds of times, and if that holds up
 * the mixer the output gets a gap - which is what a scratch is.
 *
 * A drain taking milliseconds while the mixer needs a block every 10.7 ms is
 * the mechanism; one taking microseconds is not. */
static std::atomic<unsigned int> g_tga_drain_us_max{0};
static std::atomic<unsigned int> g_tga_drain_max_count{0};
/* How many drain calls have run over the ceiling, and the longest the list
 * ever got. Diagnostics, but load-bearing ones: a valve that never engages
 * and a valve that engages perfectly look identical from outside, because
 * both leave a short list behind. */
static std::atomic<unsigned int> g_tga_acil_n{0};
static std::atomic<unsigned int> g_tga_pending_max{0};
static unsigned int tga_valf_sayisi() { return g_tga_acil_n.load(std::memory_order_relaxed); }
static unsigned int tga_pending_max() { return g_tga_pending_max.load(std::memory_order_relaxed); }
static std::atomic<unsigned long long> g_tga_drain_us_total{0};
static std::atomic<unsigned int> g_tga_drain_calls{0};

static double tga_drain_us_max() { return (double)g_tga_drain_us_max.load(std::memory_order_relaxed); }
static double tga_drain_max_count() { return (double)g_tga_drain_max_count.load(std::memory_order_relaxed); }
static double tga_drain_us_avg() {
	const unsigned int n = g_tga_drain_calls.load(std::memory_order_relaxed);
	if (!n) return 0.0;
	return (double)g_tga_drain_us_total.load(std::memory_order_relaxed) / (double)n;
}
/* Per-release cost, sound and DSP counted apart - they are different FMOD
 * objects taking different locks, and a fix aimed at the wrong one is wasted. */
static std::atomic<unsigned int> g_tga_snd_rel_n{0};
static std::atomic<unsigned long long> g_tga_snd_rel_us_total{0};
static std::atomic<unsigned int> g_tga_snd_rel_us_max{0};
static std::atomic<unsigned int> g_tga_dsp_rel_n{0};
static std::atomic<unsigned long long> g_tga_dsp_rel_us_total{0};
static std::atomic<unsigned int> g_tga_dsp_rel_us_max{0};

static unsigned int tga_snd_rel_us_max() { return g_tga_snd_rel_us_max.load(std::memory_order_relaxed); }
static unsigned int tga_dsp_rel_us_max() { return g_tga_dsp_rel_us_max.load(std::memory_order_relaxed); }
static double tga_snd_rel_us_avg() {
	const unsigned int n = g_tga_snd_rel_n.load(std::memory_order_relaxed);
	return n ? (double)g_tga_snd_rel_us_total.load(std::memory_order_relaxed) / (double)n : 0.0;
}
static double tga_dsp_rel_us_avg() {
	const unsigned int n = g_tga_dsp_rel_n.load(std::memory_order_relaxed);
	return n ? (double)g_tga_dsp_rel_us_total.load(std::memory_order_relaxed) / (double)n : 0.0;
}

static void tga_drain_stats_reset() {
	g_tga_drain_us_max.store(0, std::memory_order_relaxed);
	g_tga_snd_rel_n.store(0, std::memory_order_relaxed);
	g_tga_snd_rel_us_total.store(0, std::memory_order_relaxed);
	g_tga_snd_rel_us_max.store(0, std::memory_order_relaxed);
	g_tga_dsp_rel_n.store(0, std::memory_order_relaxed);
	g_tga_dsp_rel_us_total.store(0, std::memory_order_relaxed);
	g_tga_dsp_rel_us_max.store(0, std::memory_order_relaxed);
	g_tga_drain_max_count.store(0, std::memory_order_relaxed);
	g_tga_drain_us_total.store(0, std::memory_order_relaxed);
	g_tga_drain_calls.store(0, std::memory_order_relaxed);
	g_tga_acil_n.store(0, std::memory_order_relaxed);
	g_tga_pending_max.store(0, std::memory_order_relaxed);
}

/* Diagnostic switch for the drain, so stopping can be separated from
 * releasing. They were assumed separable by calling stop() instead of close(),
 * which was wrong: stop() parks the DSP and tga_render calls the drain
 * (tga_render.h:45), so the release happened in both families and the
 * measurement that "cleared" it never excluded it at all.
 *
 * The forced drain is deliberately NOT gated. Shutdown must still release
 * everything or the switch would turn a diagnostic into a leak. */
/* Defined in tga_capture.h, which needs this header's globals and therefore
 * comes after it. Everything lands in one translation unit, so a forward
 * declaration is enough and keeps shutdown able to close the capture - leaving
 * it open would leave a DSP in the graph and a file handle dangling across an
 * engine restart. */
static bool tga_capture_stop();
static void tga_capture_drain();
static bool tga_capture_running();
/* Advances any running bus duck ramp. Defined in tga_dsp.h, which is included
after the header that holds the per-frame update hook. */
static void tga_bus_update();
/* Kaydirmalari (slide) ilerletir. tga_bus_update ile ayni sebeple
burada bildiriliyor: tanimi tga_sound.h'de, ama cagiran tga_update
ondan once gelen bir baslikta. Kaydirani olmayan bir oturumda bir bos
liste kontrolu kadar. */
static void tga_kaydirma_update();
/* Re-queries auto occlusion for positioned sounds when the
 * environment geometry changed since the last update. Defined
 * in tga_uyum.h; a version-counter check when nothing moved. */
static void tga_occlusion_refresh();
/* Saklanmis master EQ kazanclarini YENI motora yazar. tga_bus_update ile
ayni sebeple burada bildiriliyor (tanimi tga_dsp.h). Gerekcesi: EQ kazanci
kuresel, motor ise kapanip yeniden kurulabiliyor -- yenilenmezse saklanan
deger ile DUYULAN ses ayrisir ve okunan sayi yalan olur. Butun bantlar 0
ise hicbir sey kurulmuyor. */
static void tga_master_eq_yenile();
/* The Steam Audio simulator and its reflection thread, defined in tga_sim.h:
started once Steam Audio is up, stopped after FMOD is closed (no DSP callback
can read the source pool then) and before the scene is released. */
static void tga_sim_start();
static void tga_sim_stop();

/* Releases per drain call. 8 by default, and the default is measured rather
 * than chosen: a single HS_Sound_Release was timed at up to 10 ms, so an
 * uncapped drain blocked the game thread for 3.4 seconds with 800 sources.
 * Settable so the trade - worst single hitch against how many frames a
 * teardown spreads over - can be measured instead of argued. */
/* 32, MEASURED. 800 sources closing at once, same scene, four limits:
 *     limit    teardown           worst drain call   of a 10700 us budget
 *         8    1361 ms / 202 fr          2481 us      23%
 *        32     497 ms /  53 fr          5828 us      54%
 *        64     313 ms /  26 fr          8220 us      77%
 *       128     238 ms /  15 fr         14363 us     134%  -- over budget
 * 128 exceeds the mixer budget outright and 64 leaves almost no headroom,
 * which matters because a single release was once timed at 18 ms under load:
 * the limit protects the common case, not the worst one, so it needs room.
 * 32 cuts the teardown to a third and stays at about half the budget. */
static int g_tga_drain_limit = 256;

/* THE REAL LIMIT: how long the drain may hold the game thread, in
 * microseconds. The count above is now only a ceiling.
 *
 * A count was always a proxy. What matters is the time, and a budget measures
 * it directly - so it adapts to how fast releases are on this machine, to how
 * many entries happen to be ready, and to a slow release (one 18 ms outlier
 * was measured; under a budget it ends the call instead of being followed by
 * thirty-one more).
 *
 * 2000 us against a 10.7 ms mixer budget leaves the mixer four fifths of its
 * time. For comparison, the fixed count of 32 produced calls of 3.2-4.6 ms. */
static int g_tga_drain_budget_us = 2000;

/* THE SAFETY VALVE: how many entries may wait before the budget stops
 * applying. Above this, the drain releases everything that is ready in one
 * call, whatever it costs.
 *
 * The budget spreads release work across frames, which is correct for bursts
 * and wrong as the only policy, because it gives the drain a THROUGHPUT -
 * budget divided by the cost of one release, measured at about twelve sounds
 * per frame. A game closing sounds faster than that for long enough grows the
 * list by the difference every frame, and every entry holds its sound's
 * memory. Measured at 50 closes per frame: the list reached 22,000 entries of
 * a 1.9 MB sound each, about 42 GB, and the machine ran out of memory.
 *
 * So the spread gets a hard stop. Above the ceiling the cost lands as a
 * visible hitch instead of an allocation - and a hitch is something a player
 * can report, while an exhausted machine is not.
 *
 * 1024 sits above the worst real burst in this game (800 sources closing at an
 * area transition, which the budget path drains in 471 ms) and far below
 * anything that threatens memory. */
static int g_tga_pending_ceiling = 1024;
static void tga_set_pending_ceiling(int n) {
	if (n >= 16 && n <= 1000000) g_tga_pending_ceiling = n;
}
static int tga_get_pending_ceiling() { return g_tga_pending_ceiling; }
static void tga_set_drain_budget(int us) {
	if (us >= 50 && us <= 100000) g_tga_drain_budget_us = us;
}
static int tga_get_drain_budget() { return g_tga_drain_budget_us; }
static void tga_set_drain_limit(int n) { if (n >= 1 && n <= 4096) g_tga_drain_limit = n; }
static int tga_get_drain_limit() { return g_tga_drain_limit; }

static bool g_tga_drain_enabled = true;
/* Which parts of stop() run; see the STOP_* constants in tga_sound.h. Modes
 * other than 0 leak channels by design and exist only for probes. */
static int g_tga_stop_mod = 0;
static void tga_set_stop_mod(int m) { if (m >= 0 && m <= 4) g_tga_stop_mod = m; }
static int tga_get_stop_mod() { return g_tga_stop_mod; }
static void tga_drain_enable(bool e) { g_tga_drain_enabled = e; }
static bool tga_drain_enabled() { return g_tga_drain_enabled; }

/* VADESI GELMIS DURAKLATMALARI UYGULAR, BASKA HICBIR SEY YAPMAZ.
 *
 * pause() ertelenmis: 10 ms fade yazip gercek SetPaused'i bu listeye
 * koyuyor, yoksa duraklatma tiklar. Sorun su ki o liste YALNIZ
 * tga_update ile bosaliyordu, yani pompalamayan bir cagiran icin ses HIC
 * duraklamiyordu: konum ilerlemeye devam ediyordu. Olculdu (king
 * referans testi 01): duraklatmadan 120 ms sonra konum 128 ms ilerlemis.
 * Oyunda gorunmuyordu cunku her karede pompaliyor -- yani sessiz bir API
 * tuzagiydi: pompalamayan her script icin pause yok sayiliyordu.
 *
 * Bu yuzden durum soran her cagri (playing, paused, position) bunu
 * cagiriyor. System_Update BURADA YOK: NRT'de mikseri ilerletiyor ve
 * offline render'in zamanlamasini kaydirirdi (tga_drain_pending'in kendi
 * notu). Birakma isi de yok; bu fonksiyon mikrosaniyelik. */
static void tga_pause_vadesi_gelenler() {
	if (!g_tga_system || g_tga_pending_pause.empty()) return;
	HS_CHANNELGROUP* mg = nullptr;
	unsigned long long simdi = 0;
	const bool saat_var =
		HS_System_GetMasterChannelGroup(g_tga_system, &mg) == HS_OK && mg &&
		HS_ChannelGroup_GetDSPClock(mg, &simdi, nullptr) == HS_OK;
	for (size_t i = 0; i < g_tga_pending_pause.size(); ) {
		if (!saat_var || simdi >= g_tga_pending_pause[i].saat) {
			if (g_tga_pending_pause[i].ch) if (g_tga_pending_pause[i].ch->play_seq == g_tga_pending_pause[i].seq) HS_Channel_SetPaused(g_tga_pending_pause[i].ch, true);
			g_tga_pending_pause.erase(g_tga_pending_pause.begin() + i);
		} else {
			i++;
		}
	}
}

static void tga_drain_pending(bool zorla) {
	if (!g_tga_system) { g_tga_pending.clear(); g_tga_pending_pause.clear(); return; }
	if (!zorla && !g_tga_drain_enabled) return;
	/* Deferred destruction runs here, which is what lets the loop below see a
	channel as finished and what makes the release callbacks fire at all.
	
	DEVICE ONLY. In NRT, update() also ADVANCES THE MIXER, so calling it from
	the drain made every play(), load() and close() render a block - which
	shifted where the audio sits in an offline render and broke a test that
	assumed the first 150 ms was already playing. Offline does not need the
	safety net anyway: tga_render calls update() on every block. */
	if (!g_tga_nrt) HS_System_Update(g_tga_system);
	/* PAUSE WHAT HAS FINISHED FADING OUT. Uncapped like the stops below:
	SetPaused costs microseconds, and a channel left fading would simply go
	silent and stay audible-but-zero, holding its voice for nothing. */
	if (!g_tga_pending_pause.empty()) {
		HS_CHANNELGROUP* mg = nullptr;
		unsigned long long simdi = 0;
		const bool saat_var =
			HS_System_GetMasterChannelGroup(g_tga_system, &mg) == HS_OK && mg &&
			HS_ChannelGroup_GetDSPClock(mg, &simdi, nullptr) == HS_OK;
		for (size_t i = 0; i < g_tga_pending_pause.size(); ) {
			if (zorla || !saat_var || simdi >= g_tga_pending_pause[i].saat) {
				if (g_tga_pending_pause[i].ch) {
					if (g_tga_pending_pause[i].ch->play_seq == g_tga_pending_pause[i].seq) HS_Channel_SetPaused(g_tga_pending_pause[i].ch, true);
				}
				g_tga_pending_pause.erase(g_tga_pending_pause.begin() + i);
			} else {
				i++;
			}
		}
	}

	/* STOP WHAT HAS FINISHED FADING, before the release pass below.

	Uncapped on purpose, unlike the releases: HS_Channel_Stop costs a couple
	of microseconds while a single HS_Sound_Release was measured at up to 8
	ms, so there is nothing here to spread across frames. Leaving a faded
	channel running would hold its slot and keep its DSP in the graph for no
	benefit.

	The clock is read from the master group rather than from each channel: it
	is the same parent clock the fade was anchored to, one call serves every
	entry, and it stays valid after a channel handle does not. */
	if (!g_tga_pending.empty()) {
		HS_CHANNELGROUP* master = nullptr;
		unsigned long long simdi = 0;
		if (HS_System_GetMasterChannelGroup(g_tga_system, &master) == HS_OK && master &&
			HS_ChannelGroup_GetDSPClock(master, &simdi, nullptr) == HS_OK) {
			for (size_t i = 0; i < g_tga_pending.size(); i++) {
				if (!g_tga_pending[i].ch || !g_tga_pending[i].dur_saati) continue;
				if (zorla || simdi >= g_tga_pending[i].dur_saati) {
					if (g_tga_pending[i].ch->play_seq == g_tga_pending[i].seq) HS_Channel_Stop(g_tga_pending[i].ch);
					g_tga_pending[i].dur_saati = 0;
				}
			}
		} else {
			/* No clock, no schedule to honour: stop them rather than leave
			them playing forever. */
			for (size_t i = 0; i < g_tga_pending.size(); i++) {
				if (g_tga_pending[i].ch && g_tga_pending[i].dur_saati) {
					if (g_tga_pending[i].ch->play_seq == g_tga_pending[i].seq) HS_Channel_Stop(g_tga_pending[i].ch);
					g_tga_pending[i].dur_saati = 0;
				}
			}
		}
	}
	const auto drain_t0 = std::chrono::steady_clock::now();
	unsigned int drain_n = 0;
	/* WORK PER CALL IS BOUNDED, and this is the fix for the artefact the user
	kept hearing at mass-teardown moments.
	
	MEASURED, closing every source in one loop and timing each drain:
	     50 sources    6 888 us   releasing 100
	    100 sources   15 335 us   releasing 200
	    400 sources   85 700 us   releasing 518
	    800 sources  3 385 701 us  releasing 680      -- 3.4 SECONDS
	The mixer needs a block every 10.7 ms. HS_Sound_Release takes the
	system lock and the mixer needs the same lock, so a drain holding it for
	tens of milliseconds stalls the mixer and the output gets a gap - heard as
	a scratch. At 100 sources it already exceeds the budget.
	
	FMOD's CPU figure showed nothing throughout, which fits: the problem was
	never load, it was blocking. That is also why the previous engine's hunt
	never found it - CPU was the only thing anyone thought to look at, and it
	was innocent.
	
	Eight per call keeps the worst case near a single release (measured
	average 111-267 us for small counts) while 800 sources drain over about a
	hundred frames, which at a 5 ms loop is half a second and inaudible: a
	sound whose fade has finished is already silent, so holding its handle
	longer costs nothing. A forced drain - shutdown - is unbounded, because
	there is no next frame to spread into. */
	const size_t TUR_SINIRI = (size_t)g_tga_drain_limit;
	/* THE SCAN IS BOUNDED TOO, and this is what removes the floor under the
	release limit.

	MEASURED, 800 sources closing at once, varying only the release limit:
	    limit     teardown             worst call
	        1     9412 ms / 1602 fr      2267 us
	        2     4811 ms /  801 fr      1404 us
	        8     1373 ms /  202 fr      2454 us
	       32      511 ms /   53 fr      4627 us
	Below 8 the worst call stops improving while the teardown grows sevenfold:
	the cost was the scan, which walked every pending entry asking FMOD about
	it regardless of how many this call was allowed to release.

	Four times the release limit, so a call can still find enough finished
	entries to fill its quota when most of the list is ready, while a list full
	of still-fading entries costs a bounded amount. The cursor rotates, so
	nothing is starved. */
	const size_t TARAMA_SINIRI = TUR_SINIRI * 4;
	size_t bu_turda = 0;
	size_t bakilan = 0;
	if (g_tga_imlec >= g_tga_pending.size()) g_tga_imlec = 0;
	/* OVER THE CEILING the three bounds below stop applying, because the list
	is growing faster than they allow it to shrink and every entry it holds is
	a sound's worth of memory. See g_tga_pending_ceiling.

	Note what this does NOT change: `bitti` below still decides what may be
	released, so a sound whose fade is unfinished is as safe here as anywhere.
	Urgency is about how much work one call does, never about cutting a sound
	short. */
	const bool acil = !zorla && g_tga_pending.size() > (size_t)g_tga_pending_ceiling;
	const bool sinirsiz = zorla || acil;
	if (acil) g_tga_acil_n.fetch_add(1, std::memory_order_relaxed);
	/* The high water mark is sampled HERE rather than by the caller, because a
	caller can only look between frames and the list peaks inside one - every
	close since the last drain is already on it. */
	if (g_tga_pending.size() > (size_t)g_tga_pending_max.load(std::memory_order_relaxed)) {
		g_tga_pending_max.store((unsigned int)g_tga_pending.size(), std::memory_order_relaxed);
	}
	/* From the head when urgent: there is no scan bound to resume from, and one
	sweep of the whole list sheds the most entries. */
	size_t i = acil ? 0 : g_tga_imlec;
	for (; i < g_tga_pending.size(); ) {
		if (!sinirsiz && bu_turda >= TUR_SINIRI) break;
		if (!sinirsiz && bakilan >= TARAMA_SINIRI) break;
		/* THE BUDGET, checked after at least one release has happened.

		One release is always allowed: on a machine where a single release
		exceeds the budget, refusing to do any would stop the list ever
		draining and turn a cost into a leak. */
		if (!sinirsiz && bu_turda > 0) {
			const unsigned int gecen = (unsigned int)
				std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - drain_t0).count();
			if (gecen >= (unsigned int)g_tga_drain_budget_us) break;
		}
		bakilan++;
		bool bitti = zorla;
		if (!bitti) {
			HS_BOOL p = 0;
			if (g_tga_pending[i].dur_saati) bitti = false;
			else if (!g_tga_pending[i].ch) bitti = true;
			else if (g_tga_pending[i].ch->play_seq != g_tga_pending[i].seq) bitti = true;
			else if (HS_Channel_IsPlaying(g_tga_pending[i].ch, &p) != HS_OK || !p) bitti = true;
		}
		if (bitti) {
			drain_n++;
			bu_turda++;
			/* EACH release is timed on its own, because the per-call total does
			not answer the question that decides the fix. Capping the call at 8
			cut the worst drain from 3.4 s to tens of milliseconds, but 400
			sources still produced calls of 16.8 and 22.8 ms against a 10.7 ms
			mixer budget, and the user still hears a single pop per teardown.

			If eight releases each cost ~2 ms, a cap of 2 fits the budget and
			the fix is a smaller cap. If ONE release can cost 16 ms, no cap can
			ever fit and the release has to leave the game thread entirely.
			The totals cannot tell these apart; only the per-release worst can. */
			if (g_tga_pending[i].snd) {
				const auto t0 = std::chrono::steady_clock::now();
				HS_Sound_Release(g_tga_pending[i].snd);
				const unsigned int us = (unsigned int)std::chrono::duration_cast<
					std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
				g_tga_snd_rel_n.fetch_add(1, std::memory_order_relaxed);
				g_tga_snd_rel_us_total.fetch_add(us, std::memory_order_relaxed);
				if (us > g_tga_snd_rel_us_max.load(std::memory_order_relaxed)) {
					g_tga_snd_rel_us_max.store(us, std::memory_order_relaxed);
				}
			}
			if (g_tga_pending[i].dsp) {
				const auto t0 = std::chrono::steady_clock::now();
				HS_DSP_Release(g_tga_pending[i].dsp);
				const unsigned int us = (unsigned int)std::chrono::duration_cast<
					std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
				g_tga_dsp_rel_n.fetch_add(1, std::memory_order_relaxed);
				g_tga_dsp_rel_us_total.fetch_add(us, std::memory_order_relaxed);
				if (us > g_tga_dsp_rel_us_max.load(std::memory_order_relaxed)) {
					g_tga_dsp_rel_us_max.store(us, std::memory_order_relaxed);
				}
			}
			g_tga_pending.erase(g_tga_pending.begin() + i);
		} else {
			i++;
		}
	}
	/* Where the next call resumes: the index the loop actually reached.

	Taken from the loop rather than derived, because deriving it got this
	wrong. The arithmetic was (imlec + bakilan), one place per entry LOOKED
	AT - but a release erases at i and leaves i alone, so a released entry
	advances the loop by nothing. The cursor therefore ran ahead by exactly
	the number of releases and skipped that many entries, which then waited
	for it to come round again. Using i cannot drift however the releases and
	skips fall. */
	g_tga_imlec = (g_tga_pending.empty() || acil) ? 0 : i % g_tga_pending.size();
	/* A forced drain runs at shutdown, and the releases it just issued are
	themselves deferred. Without one more update those callbacks never fire:
	measured 300 of 310 released, the missing ten being the sounds that were
	still playing. HS_System_Close would then destroy the DSPs without our
	callback, leaking their state objects - harmless at process end, but
	"mostly released" is not a lifetime anyone can reason about later. */
	if (zorla && g_tga_system) HS_System_Update(g_tga_system);
	const unsigned int drain_us = (unsigned int)std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - drain_t0).count();
	g_tga_drain_calls.fetch_add(1, std::memory_order_relaxed);
	g_tga_drain_us_total.fetch_add(drain_us, std::memory_order_relaxed);
	if (drain_us > g_tga_drain_us_max.load(std::memory_order_relaxed)) {
		g_tga_drain_us_max.store(drain_us, std::memory_order_relaxed);
		g_tga_drain_max_count.store(drain_n, std::memory_order_relaxed);
	}
}

/* AUTOBOMBEAMENTO: a drenagem nao pode depender de o jogo chamar
 * tga_update()/king_system_update().
 *
 * O defeito relatado em campo (New World, 2026-12-18): o som some com o
 * tempo de sessao e so volta reiniciando o jogo. A causa e esta fila: sem
 * tga_update, g_tga_pending nunca drena e HS_System_Update nunca roda.
 * Cada retrigger posicionado estaciona o DSP antigo aqui (~40/s nesse
 * jogo), o canal em fade nunca recebe o Stop que a drenagem daria -- um
 * loop parado continua ocupando a voz para sempre, em silencio -- e as
 * destruicoes adiadas do FMOD nunca acontecem. Os canais reais (64)
 * enchem de canais mortos, os novos virtualizam e o jogo fica mudo sem
 * nenhum erro. Medido no harness de sessao longa sem update (800 quadros,
 * ~1300 plays): pending e canais sobem sem parar, dsp_liberados fica 0 e
 * uma sonda nova a -6 dB nao aparece no pico capturado.
 *
 * A correcao e bombear de dentro dos tres caminhos que o jogo JA chama --
 * play, load e close (tga_sound.h) -- limitado por TEMPO, nao por chamada.
 * Drenar em toda chamada foi medido e removido antes (800 closes =
 * 1936 ms de thread do jogo, quadratico); drenar no maximo uma vez a cada
 * intervalo abaixo mantem o custo no orcamento que a drenagem ja tem
 * (g_tga_drain_budget_us por chamada) e ainda assim esvazia a fila muito
 * mais rapido do que ela enche a ~40-80 estacionamentos/s: cada drenagem
 * libera ate g_tga_drain_limit entradas prontas.
 *
 * tga_drain_pending(false) ja comeca com HS_System_Update no aparelho,
 * entao uma chamada so cumpre os dois deveres: avanca o FMOD (destruicoes
 * adiadas, vozes virtuais) e libera o que terminou o fade.
 *
 * NRT FICA DE FORA, de proposito: offline quem bombeia e tga_render, bloco
 * a bloco, e um bombeamento por relogio de parede dentro de play/load/close
 * tornaria o render nao deterministico. O defeito e do aparelho; a
 * correcao tambem.
 *
 * So thread do jogo, como o resto da fila. O guarda de reentrada cobre um
 * callback de liberacao que um dia chame play/load/close de volta. */
static const long long TGA_AUTOPUMP_ARALIK_MS = 16;
static std::chrono::steady_clock::time_point g_tga_autopump_son{};
static bool g_tga_autopump_iceride = false;
static std::atomic<unsigned int> g_tga_autopump_sayisi{0};
static unsigned int tga_autopump_count() {
	return g_tga_autopump_sayisi.load(std::memory_order_relaxed);
}

static void tga_autopump() {
	if (!g_tga_system || g_tga_nrt || g_tga_autopump_iceride) return;
	const auto simdi = std::chrono::steady_clock::now();
	if (std::chrono::duration_cast<std::chrono::milliseconds>(
			simdi - g_tga_autopump_son).count() < TGA_AUTOPUMP_ARALIK_MS)
		return;
	/* O relogio anda ANTES da drenagem: uma drenagem longa nao pode fazer
	 * a proxima chamada bombear de novo na hora, e a reentrada (se houver)
	 * ve o intervalo ja consumido. */
	g_tga_autopump_son = simdi;
	g_tga_autopump_iceride = true;
	g_tga_autopump_sayisi.fetch_add(1, std::memory_order_relaxed);
	tga_drain_pending(false);
	tga_hrtf_housekeeping();
	/* Slides (volume/pitch/pan) e rampas de bus tambem so avancavam em
	 * tga_update(): num jogo que nunca chama, um slide_pitch de motor ou
	 * um crossfade por slide_volume simplesmente congelava no valor
	 * inicial. Sao listas baratas cronometradas pelo relogio DSP, as
	 * mesmas que tga_update avanca; captura e simulador ficam fora
	 * (I/O e cena nao sao trabalho de play/load/close). */
	tga_bus_update();
	tga_kaydirma_update();
	tga_occlusion_refresh();
	g_tga_autopump_iceride = false;
}

/* One init path for both the real device and the offline renderer, so the two
cannot drift apart. A test that ran through a different init than the game
would be measuring a different engine. */
/* Init failure reason, written where the game can read it
   without calling a plugin symbol the previous DLL lacks:
   hs_init_error.txt in the working folder, stage plus the
   underlying SDL/Steam Audio error. Cleared on success. */
static std::string g_tga_last_init_error;
static bool tga_init_fail(const std::string& reason) {
	g_tga_last_init_error = reason;
	if (std::FILE* f = std::fopen("hs_init_error.txt", "w")) {
		std::fwrite(reason.c_str(), 1, reason.size(), f);
		std::fclose(f);
	}
	return false;
}
static std::string tga_last_init_error() {
	return g_tga_last_init_error;
}

static bool tga_engine_init_ex(HS_OUTPUTTYPE cikis, const char* wav) {
	if (g_tga_system) return true;
	HS_RESULT hs_r = HS_System_Create(&g_tga_system, HS_VERSION);
	if (hs_r != HS_OK) {
		g_tga_system = nullptr;
		return tga_init_fail("stage=system_create result="
			+ std::to_string(hs_r));
	}
	g_tga_nrt = (cikis == HS_OUTPUTTYPE_WAVWRITER_NRT || cikis == HS_OUTPUTTYPE_NOSOUND_NRT);
	hs_r = HS_System_SetOutput(g_tga_system, cikis);
	if (hs_r != HS_OK) {
		HS_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return tga_init_fail("stage=set_output result="
			+ std::to_string(hs_r));
	}
	/* The 512 here is MAXCHANNELS, not the block size. The block size is read
	back below with GetDSPBufferSize, and it is read rather than assumed
	because every Steam Audio effect is created for that many samples:
	guessing it would mean every effect in the engine is built for the wrong
	frame length. */
	if (g_tga_software_channels > 0 &&
		(hs_r = HS_System_SetSoftwareChannels(g_tga_system, g_tga_software_channels)) != HS_OK) {
		HS_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return tga_init_fail("stage=set_software_channels result="
			+ std::to_string(hs_r));
	}
	/* AKISLAR NRT'DE UPDATE'TEN BESLENIYOR, cihazda kendi ipliginden.
	
	NRT render gecikmesiz bir HS_System_Update dongusu (tga_render), yani
	mikser CPU ne kadar hizliysa o kadar ilerliyor ve FMOD'un asenkron akis
	ipligi ona yetisemiyor -- arabellek acligi, bosluk, ve olcumde BASAMAK.
	Olculdu: akisa gecince 22_kazanc_modu RAMPA'da 2.61 basamak gordu (sinir
	2.0) ve 12/14'un bit-birebirlik kontrolleri dustu. Ikisi de belirlenimlilik
	sorunu, duyulabilir bir kusur degil.
	
	STREAM_FROM_UPDATE akisi update cagrisina baglayarak ikisini de cozuyor.
	CIHAZDA KULLANILMIYOR, ve gerekcesi KARE MALIYETI DEGIL.

	Once oyle yazmistim ("cozme oyun ipligine duserdi") ve elimde bir sayi da
	vardi: en kotu tek guncelleme 11861 us, 60 fps karesinin %71'i. O SAYI
	YANLISTI -- sahnelerin SIRASI ters cevrilince sicrama tamamen kayboldu,
	yani olculen sey dosyanin SOGUK ilk okumasiydi, bir yenileme patlamasi
	degil. Gercek kare maliyeti (21 ms dilimler, 1200 ms ses, oyunun kendi
	5.6 MB ogg'si):

	     1 akis   ortalama 0.13 ms   en kotu 0.3 ms
	     4 akis   ortalama 0.37 ms   en kotu 0.8 ms
	     8 akis   ortalama 0.78 ms   en kotu 2.4 ms
	    16 akis   ortalama 1.49 ms   en kotu 2.8 ms
	    yarim kareyi asan: her sayida 0/57

	ASIL GEREKCE KIMIN AC KALABILECEGI:

	    asenkron (dagitilan)  cozucu kendi ipliginde, yani takilan bir oyun
	                          ipligi onu durdurmuyor
	    senkron (bu bayrak)   cozme tga_update icinde, yani oyun ipligi
	                          arabellekten uzun takilirsa BUTUN akislar birden
	                          ac kaliyor

	Ve oyun ipligi takiliyor: harita gecisi 650 ms yukleme, ki 400 ms'lik
	arabellekten uzun. Yani senkron besleme tam GECISLERDE tik verirdi -- en
	cok sesin basladigi an. Bayrak sebebi kaldirmiyor, YERINI DEGISTIRIYOR ve
	yeni yeri bu oyunda daha sik olan olay.

	OYUNDA DUYULURSA SIRASI, en ucuz ve en guvenliden:
	  1. sound_set_stream_buffer_preinit -- okuma payi, kilavuzun yavas medya
	     icin adlandirdigi kol, oyun ipligine bedeli yok
	  2. sound_set_stream_threshold'u yukselt, daha az ses aksin
	  3. yenilemeleri kaydir: decodebuffersize PER SES, yani akislara 380-420
	     ms arasi degerler vermek fazlarini ayirir ve bir kare iki yenileme
	     tasimaz
	  4. en son care, senkron besleme */
	/* AKIS ARABELLEGI, INIT'TEN ONCE. Init'ten SONRA cagirmak etkisiz kaldi
	-- olculdu: 10 / 25 / 50 / 100 / 1000 ms verildiginde tik periyodu her
	seferinde 400 ms kaldi, ki o FMOD'un VARSAYILANI. Yani cagri yutuluyor ve
	arabellek hic degismiyordu. */
	if (g_tga_akis_tampon_ms > 0) {
		HS_System_SetStreamBufferSize(g_tga_system,
			(unsigned int)g_tga_akis_tampon_ms, HS_TIMEUNIT_MS);
	}
	const HS_INITFLAGS bayraklar =
		(wav && g_tga_nrt_senkron_akis.load(std::memory_order_relaxed))
		? (HS_INIT_NORMAL | HS_INIT_STREAM_FROM_UPDATE)
		: HS_INIT_NORMAL;
	hs_r = HS_System_Init(g_tga_system, g_tga_max_channels, bayraklar, (void*)wav);
	if (hs_r != HS_OK) {
		HS_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return tga_init_fail("stage=system_init result="
			+ std::to_string(hs_r) + " "
			+ hscore::g_hs_last_output_error);
	}
	HS_System_GetSoftwareFormat(g_tga_system, &g_tga_rate, nullptr, nullptr);
	unsigned int blocksize = 0;
	int numblocks = 0;
	HS_System_GetDSPBufferSize(g_tga_system, &blocksize, &numblocks);
	g_tga_block = (int)blocksize;
	g_tga_generation++;
	/* Steam Audio is brought up with the engine, from the engine's real rate
	and block size. If it cannot be created the whole init fails: an engine
	that came up without a spatialiser would play everything flat and the only
	symptom would be "the HRTF stopped working", with no error anywhere. */
	if (!tga_phonon_init(g_tga_rate, g_tga_block)) {
		HS_System_Close(g_tga_system);
		HS_System_Release(g_tga_system);
		g_tga_system = nullptr;
		std::string reason = "stage=steam_audio rate="
			+ std::to_string(g_tga_rate) + " frame="
			+ std::to_string(g_tga_block) + " "
			+ g_tga_phonon_error;
		g_tga_rate = 0;
		g_tga_block = 0;
		return tga_init_fail(reason);
	}
	/* Saklanmis master EQ kazanclari YENI motora yaziliyor. Olculdu: olmadan,
	motor kapanip yeniden kurulduktan sonra EQ bir daha YAZILANA KADAR sese
	donmuyordu -- okunan sayi 12 derken ses duz caliyordu. Bus kazanclari ayni
	kurali zaten tasiyor. */
	tga_master_eq_yenile();
	/* No failure path: an engine without a simulator plays everything dry. */
	tga_sim_start();
	g_tga_last_init_error.clear();
	std::remove("hs_init_error.txt");
	return true;
}

static bool tga_engine_init() {
	return tga_engine_init_ex(HS_OUTPUTTYPE_AUTODETECT, nullptr);
}

/* Fades the master bus to silence before the engine goes away.
 *
 * MEASURED: shutting down while a sound played left a 0.4826 jump to zero at
 * exactly the moment shutdown was called, where the signal's own largest
 * legitimate per-sample change was 0.0484 - ten times the maximum, the same
 * defect class as an unfaded stop. The user reported this on the previous
 * engine as a pop when the game closed.
 *
 * This is a fade on the MASTER group, which is the one and only thing ever
 * attached there, and it is torn down immediately afterwards - the empty
 * master rule in the header comment is about the signal path of a RUNNING
 * engine, and this is the engine ending.
 *
 * The loop both advances the mixer and sleeps, and the two have DIFFERENT
 * stopping conditions, which a first version got wrong.
 *
 * In NRT nothing is mixed until update() is called, so the fade needs enough
 * update() calls to cover its length in samples. On a real device update()
 * renders nothing toward the fade - the mixer thread does that on its own -
 * so only wall-clock time matters, and it needs the fade length PLUS the
 * depth of the output buffer, because samples already queued ahead of the
 * fade still have to drain through the DAC.
 *
 * The first version derived the iteration count from NRT block arithmetic
 * alone: 480 fade samples / 512 per block + 2 = two iterations, 4 ms of
 * sleep for a 10 ms fade, with an output buffer tens of milliseconds deep.
 * Offline it passed, because two update() calls render 1024 samples; on a
 * device the engine closed about 40% into the fade and the user's reported
 * pop would have survived. No offline test can see that, which is why both
 * conditions are now computed and the loop runs until BOTH are satisfied.
 */
static void tga_master_fade_out(int ms) {
	if (!g_tga_system || g_tga_rate <= 0 || ms <= 0) return;
	HS_CHANNELGROUP* master = nullptr;
	if (HS_System_GetMasterChannelGroup(g_tga_system, &master) != HS_OK || !master) return;
	unsigned long long clock = 0;
	if (HS_ChannelGroup_GetDSPClock(master, &clock, nullptr) != HS_OK) return;
	const unsigned long long n =
		(unsigned long long)g_tga_rate * (unsigned long long)ms / 1000ULL;
	HS_ChannelGroup_AddFadePoint(master, clock, 1.0f);
	HS_ChannelGroup_AddFadePoint(master, clock + n, 0.0f);
	/* NRT condition: enough update() calls to render the fade. */
	int blok_adim = 2;
	if (g_tga_block > 0) blok_adim = (int)(n / (unsigned long long)g_tga_block) + 2;

	/* Device condition: the fade length plus the output buffer depth, in
	wall-clock milliseconds. The buffer depth is read rather than assumed. */
	unsigned int tampon = 0;
	int tampon_adet = 0;
	HS_System_GetDSPBufferSize(g_tga_system, &tampon, &tampon_adet);
	int gecikme_ms = 0;
	if (g_tga_rate > 0 && tampon > 0 && tampon_adet > 0)
		gecikme_ms = (int)(1000.0 * (double)tampon * (double)tampon_adet / (double)g_tga_rate);
	int duvar_ms = ms + gecikme_ms + 5;

	/* ONE condition applies, not both. Running both to completion made the
	offline renderer produce the DEVICE's wall-clock worth of blocks - about a
	second of trailing silence - which pushed every level measurement's
	trailing window into the fade and broke a test that had been correct. */
	if (g_tga_nrt) {
		for (int i = 0; i < blok_adim; i++) HS_System_Update(g_tga_system);
		return;
	}
	const int bekle_ms = 1;
	int gecen_ms = 0;
	while (gecen_ms < duvar_ms) {
		HS_System_Update(g_tga_system);
		std::this_thread::sleep_for(std::chrono::milliseconds(bekle_ms));
		gecen_ms += bekle_ms;
		/* Hard ceiling: a shutdown must never hang, whatever the clock does. */
		if (gecen_ms > 500) break;
	}
}

static void tga_engine_shutdown() {
	if (!g_tga_system) return;
	tga_master_fade_out(10);
	/* AFTER the master fade, so the fade itself is in the recording: it is
	part of what the user hears and a capture that stopped before it would be
	missing the one moment most likely to hold a seam. */
	if (tga_capture_running()) tga_capture_stop();
	/* Force-release anything still waiting on a fade: HS_System_Close would
	invalidate those sounds and the pending entries would dangle. */
	tga_drain_pending(true);
	/* Release what is still attached, BEFORE Close takes it away silently. */
	g_tga_live_at_shutdown = (unsigned int)g_tga_live_dsps.size();
	/* DETACH FIRST. Measured: HS_DSP_Release on a DSP still attached to a
	playing channel does not destroy it even after an update - FMOD keeps it
	while it is in the graph, and the destruction then happens inside
	HS_System_Close, which does not invoke a plugin release callback. The
	channel has to be taken out of the picture first. */
	for (size_t i = 0; i < g_tga_live_dsps.size(); i++) {
		if (g_tga_live_dsps[i].ch) HS_Channel_Stop(g_tga_live_dsps[i].ch);
		if (g_tga_live_dsps[i].ch && g_tga_live_dsps[i].dsp)
			HS_Channel_RemoveDSP(g_tga_live_dsps[i].ch, g_tga_live_dsps[i].dsp);
		/* Grup efektleri icin de ayni sira: once grafikten cikar, sonra birak. */
		if (g_tga_live_dsps[i].grup && g_tga_live_dsps[i].dsp)
			HS_ChannelGroup_RemoveDSP(g_tga_live_dsps[i].grup, g_tga_live_dsps[i].dsp);
		if (g_tga_live_dsps[i].dsp) HS_DSP_Release(g_tga_live_dsps[i].dsp);
	}
	g_tga_live_dsps.clear();
	HS_System_Update(g_tga_system);
	HS_System_Close(g_tga_system);
	HS_System_Release(g_tga_system);
	g_tga_system = nullptr;
	g_tga_rate = 0;
	g_tga_block = 0;
	g_tga_nrt = false;
	/* After FMOD, because a DSP callback can still be running until the system
	is closed and it reads these objects. The simulator goes first: its
	thread traces the scene that tga_phonon_shutdown releases. */
	tga_sim_stop();
	tga_phonon_shutdown();
}

/* What FMOD thinks is playing, and how much of that it has virtualised.
 *
 * The system is initialised with 512 maxchannels, so a stress test that asks
 * for more has to be able to see what FMOD did about it rather than guessing
 * from silence. */
static int tga_playing_channels() {
	if (!g_tga_system) return 0;
	int n = 0;
	HS_System_GetChannelsPlaying(g_tga_system, &n, nullptr);
	return n;
}
static int tga_real_channels() {
	if (!g_tga_system) return 0;
	int n = 0, gercek = 0;
	HS_System_GetChannelsPlaying(g_tga_system, &n, &gercek);
	return gercek;
}

/* FMOD'S OWN CPU LOAD, and why it matters more than it looks.
 *
 * The user hears a buzz in the MIDDLE of a steady tone with many sources -
 * start and end clean. That is the signature of the mixer missing its
 * real-time deadline: an underrun produces repeated short gaps, which read as
 * a rattle rather than a single click.
 *
 * AN OFFLINE RENDER CAN NEVER SHOW THIS. In NRT there is no deadline; the
 * mixer always keeps up by definition. That is the sixth thing today the
 * offline path has been blind to - and this one is the very artefact class
 * the whole hunt started from. The previous engine's crackle was chased for
 * hours without ever reading this number.
 *
 * dsp is the share of the mixer budget spent in DSP processing. Near or above
 * 100 means the mixer cannot finish a block in time and the output will have
 * gaps. update is the game-thread cost of System::update. */
static double tga_cpu_dsp() {
	if (!g_tga_system) return 0.0;
	HS_CPU_USAGE u{};
	if (HS_System_GetCPUUsage(g_tga_system, &u) != HS_OK) return 0.0;
	return (double)u.dsp;
}
static double tga_cpu_update() {
	if (!g_tga_system) return 0.0;
	HS_CPU_USAGE u{};
	if (HS_System_GetCPUUsage(g_tga_system, &u) != HS_OK) return 0.0;
	return (double)u.update;
}
static double tga_cpu_stream() {
	if (!g_tga_system) return 0.0;
	HS_CPU_USAGE u{};
	if (HS_System_GetCPUUsage(g_tga_system, &u) != HS_OK) return 0.0;
	return (double)u.stream;
}

/* Output health in one line for the game diagnostic file: device
 * starvation, slowest render, partial blocks (must stay zero),
 * recoveries. The numbers that would have named the 480-frame
 * buzz on the first recording instead of the third. */
static std::string hs_output_diag() {
	if (!g_tga_system) return "hs_output_diag=no system";
	char buf[384];
	std::snprintf(buf, sizeof(buf),
		"padding_zero=%llu render_max_us=%llu partial_blocks=%llu "
		"underruns=%llu recoveries=%llu render_blocks=%llu",
		(unsigned long long)g_tga_system->out_padding_zero.load(),
		(unsigned long long)g_tga_system->out_render_max_us.load(),
		(unsigned long long)g_tga_system->partial_blocks.load(),
		(unsigned long long)g_tga_system->underruns.load(),
		(unsigned long long)g_tga_system->out_recoveries.load(),
		(unsigned long long)g_tga_system->render_blocks.load());
	return std::string(buf);
}

static bool tga_available() { return g_tga_system != nullptr; }
static int tga_sample_rate() { return g_tga_rate; }
static int tga_block_size() { return g_tga_block; }
