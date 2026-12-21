/* The script-facing sound type.
 *
 * Volume is in dB with 0 meaning full scale, because that is what the game's
 * scripts already pass. Playback uses FMOD's own volume ramping on start and
 * stop: a channel that begins or ends at full amplitude produces a step, and
 * a step is a click.
 *
 * NOTE for scripts: NVGT has a built-in sound type of its own. A script that
 * wants THIS one must open with `#pragma namespace sound upcoming`, which
 * moves the built-in type out of the global namespace. Without that line a
 * script silently gets NVGT's sound and never touches this engine at all.
 */

#pragma once
#include <string>
#include <cmath>
#include "tga_engine.h"
#include "tga_space.h"
#include <chrono>
#include <thread>

#include "tga_dsp.h"
#include "tga_kaydirma.h"
#include "tga_mikser.h"
#include "tga_push.h"
#include "tga_net.h"

static float tga_db_to_linear(double db) {
	if (db <= -100.0) return 0.0f;
	return (float)pow(10.0, db / 20.0);
}

/* AKIS ESIGI, bayt. Bu boyuttan BUYUK dosyalar akitiliyor, kucukler tam
cozulup bellege aliniyor.

Neden bir esik ve neden her sey degil: akis da bedava degil, her akis mixer
ipliginde cozuluyor ve FMOD akis basina arabellek ayiriyor -- 2.6 KB'lik bir
adim sesi bir kez cozulup saklanmaya daha uygun. Neden her sey de degil:

    bearhit.ogg          2.6 KB      685 us
    flameburst...hit1    19.3 KB    3753 us
    birds3.ogg            5.6 MB  806563 us    <- 0.8 SANIYE
    300 farkli dosya                18413 ms   <- harita gecisi

Deger SCRIPT'in, bu projede her materyal gibi. 0 = hic akitma,
0xFFFFFFFFFFFFFFFF = her seyi akit. */
/* PER-SES COZME ARABELLEGI, ms. 0 = FMOD'un varsayilani (400 ms), ki olculen
tik periyodunun kendisi o. */
static unsigned long long g_tga_coz_tampon_ms = 0;
static void tga_set_decode_buffer_ms(double ms) {
	g_tga_coz_tampon_ms = (ms > 0.0) ? (unsigned long long)ms : 0ull;
}
static double tga_get_decode_buffer_ms() {
	return (double)g_tga_coz_tampon_ms;
}

static std::atomic<unsigned long long> g_tga_akis_esigi{64 * 1024};
static void tga_set_stream_threshold(double bayt) {
	g_tga_akis_esigi.store(
		(bayt > 0.0) ? (unsigned long long)bayt : 0ull, std::memory_order_relaxed);
}
static double tga_get_stream_threshold() {
	return (double)g_tga_akis_esigi.load(std::memory_order_relaxed);
}
/* Kac ses akitildi, kac tanesi tam cozuldu -- esigin gercekten ne yaptigini
gormek icin, tahmin etmek yerine. */
static std::atomic<unsigned int> g_tga_akis_sayisi{0};
static std::atomic<unsigned int> g_tga_ornek_sayisi{0};
static unsigned int tga_stream_count() {
	return g_tga_akis_sayisi.load(std::memory_order_relaxed);
}
static unsigned int tga_sample_count() {
	return g_tga_ornek_sayisi.load(std::memory_order_relaxed);
}
static void tga_reset_stream_counts() {
	g_tga_akis_sayisi.store(0, std::memory_order_relaxed);
	g_tga_ornek_sayisi.store(0, std::memory_order_relaxed);
}

/* ---- FMOD DOSYA GERI CAGRILARI: paketten akis ----
 *
 * legacy_sound'un sekli (sound.cpp:563, BASS_StreamCreateFileUser +
 * BASS_FILEPROCS): FMOD ne isterse o ARALIK okunup YALNIZ o aralik
 * cozuluyor. Boylece ne tam cozme var, ne tam sifre cozme, ne de ses basina
 * dosya kopyasi -- kirkinci es zamanli akista coken sey o kopyaydi.
 *
 * KAYNAGIN SAHIBI FMOD'UN TUTAMACI. useropen ayiriyor, userclose
 * birakiyor, yani omru tam olarak FMOD sesinin omru -- ki onemli olan bu,
 * cunku burada bir ses g_tga_pending uzerinden kendi tga_sound'undan uzun
 * yasayabiliyor. Bizim tarafta hicbir seyin ayakta kalmasi gerekmiyor. */
static HS_RESULT HS_CALL tga_dosya_ac(const char* ad, unsigned int* boyut,
	void** tutamac, void* kullanici) {
	tga_pack_base* pack = (tga_pack_base*)kullanici;
	if (!pack || !ad || !boyut || !tutamac) return HS_ERR_FILE_NOTFOUND;
	tga_pack_base::akis_kaynak* k = pack->akis_ac(ad);
	if (!k) return HS_ERR_FILE_NOTFOUND;
	*boyut = (unsigned int)k->boyut;
	*tutamac = k;
	return HS_OK;
}

static HS_RESULT HS_CALL tga_dosya_kapat(void* tutamac, void*) {
	delete (tga_pack_base::akis_kaynak*)tutamac;
	return HS_OK;
}

/* FMOD konumu kendi takip ediyor degil -- okuma SIRALI, o yuzden konum
kaynakta tutuluyor ve userseek onu tasiyor. */
struct tga_akis_tutamac;

static HS_RESULT HS_CALL tga_dosya_oku(void* tutamac, void* arabellek,
	unsigned int istenen, unsigned int* okunan, void*) {
	tga_pack_base::akis_kaynak* k = (tga_pack_base::akis_kaynak*)tutamac;
	if (!k || !okunan) return HS_ERR_INVALID_PARAM;
	*okunan = tga_akis_oku(k, k->konum, arabellek, istenen);
	k->konum += *okunan;
	if (*okunan < istenen) return HS_ERR_FILE_EOF;
	return HS_OK;
}

static HS_RESULT HS_CALL tga_dosya_ara(void* tutamac, unsigned int konum, void*) {
	tga_pack_base::akis_kaynak* k = (tga_pack_base::akis_kaynak*)tutamac;
	if (!k) return HS_ERR_INVALID_PARAM;
	k->konum = konum;
	return HS_OK;
}

/* KAYDIRAN SESLERIN DEFTERI; gerekcesi tga_mikser.h'deki ikiziyle ayni
(ham isaretci, uc dusme yolu) ve ustune bir tane daha: ses yok olurken
yikicisi kendini dusuruyor, cunku bir ses close() cagrilmadan da olebilir. */
struct tga_sound;
static void tga_all_sounds_add(tga_sound* s);
static void tga_all_sounds_remove(tga_sound* s);
static void tga_kaydirma_kayit_ekle(tga_sound* s);
static void tga_kaydirma_kayit_sil(tga_sound* s);

struct tga_sound {
	int refcount;
	HS_SOUND* snd;
	HS_CHANNEL* channel;
	std::string path;
	double volume_db;
	/* Shared with the DSP, which outlives this object when a channel is still
	fading. Allocated once per sound and never replaced, so the DSP can hold
	a copy for as long as it needs. */
	std::shared_ptr<tga_space_snapshot> space;
	/* WHICH BUS THIS SOUND PLAYS ON (tga_bus_id, tga_dsp.h). The default is
	world, so forgetting to classify a sound makes it behave like its
	neighbours rather than like the one exception - and `interface_sound`,
	which is what sound_pool already writes, is now an alias for the ui bus
	rather than a second mechanism beside this one. */
	int bus = TGA_BUS_WORLD;
	/* THE MIXER THIS SOUND PLAYS THROUGH, or null for the bus directly.
	A mixer is a child of a bus (tga_mikser.h), so routing a sound into one
	does NOT take it out of the tree: the player gain, the duck and the
	group filters still apply, and the mixer adds its own knob on top.
	THE SOUND HOLDS A REFERENCE. If the script dropped the last handle
	while our channel was still inside the group, the group would be
	released from under a playing channel. */
	tga_mixer* mikser = nullptr;
	/* LIVE PCM STREAM, for push_memory. Null until the game pushes the
	first buffer; see tga_push.h for the ring and the prebuffer. */
	tga_push_akis* akis = nullptr;
	HS_DSP* dsp;
	/* The engine generation these handles belong to; see g_tga_generation. */
	unsigned int nesil;

	tga_sound() : refcount(1), snd(nullptr), channel(nullptr), volume_db(0.0), dsp(nullptr), nesil(0), space(std::make_shared<tga_space_snapshot>()) {}

	~tga_sound() {
		tga_all_sounds_remove(this);
		tga_kaydirma_kayit_sil(this);
		if (mikser) {
			tga_mikser_uye_sil(mikser, this);
			mikser->release();
			mikser = nullptr;
		}
		/* close() normally takes this; here for the path where a sound is
		destroyed without one. */
		if (akis) { delete akis; akis = nullptr; }
	}

	void add_ref() { refcount++; }
	void release() { if (--refcount < 1) { close(); delete this; } }

	/* True when these handles belong to a destroyed engine - either because
	the system is gone, or because it was torn down and re-created since this
	sound was loaded. Checking only for a null system missed the second case
	and released handles from the previous system. */
	/* !!! TUTAMACI OLMAYAN SES OLU DEGIL, BOS !!! Eskiden yalniz nesil
	karsilastiriliyordu, ve taze bir ses nesnesinin nesli 0: motor bir kez
	kurulduktan sonra (g_tga_generation >= 1) HENUZ BIR SEY YUKLENMEMIS her
	ses kendini olu sayiyordu. Sonucu sessizdi: set_fx ve seek -1 donuyor,
	yani bir sesi yuklemeden ONCE ayarlamak isteyen script'in istegi
	yutuluyordu (olculdu: zz_ses_fx_probe, 'ters sira' durumu). Tutamac
	yoksa bayatlayacak bir sey de yok, o yuzden nesil sorusu ancak elde
	tutamac varken anlamli. */
	bool olu() const {
		if (!g_tga_system) return true;
		if (!snd && !channel && !dsp) return false;
		return nesil != g_tga_generation;
	}

	/* Resolves through a PACK when there is one, and that is what makes the
	game audible at all: its sounds are encrypted, so a load that only ever
	looked at the filesystem would leave tg_audio running and silent - and a
	silent game cannot show the artefact the capture exists to find.

	An explicit pack wins over the default one, matching what the game
	expects: set_sound_pack installs a default and sound_pool passes an
	explicit pack for some calls and none for others.

	A name the pack does not hold FALLS BACK to the filesystem rather than
	failing. The game mixes packed and loose material, and refusing a loose
	file because a pack happens to be open would break the cases that work
	today. */
	bool load_pack(const std::string& p, tga_pack_base* pack, bool zorla_akis = false) {
		/* LAZY INIT, because the game never calls one.
		
		MEASURED: the game compiled against tg_audio and ran with NO SOUND AT
		ALL, while the stub log showed it had reached stream(), play_looped(),
		pan, pitch and set_fx -- so sounds were being created and played into a
		system that did not exist. Searching the game for an init call found
		nothing, and king_sound.h:845 says why: the old engine does
		`if (!g_system) king_init();` on first use. Nothing in the game ever
		asks for initialisation, so an engine that waits to be initialised is
		simply silent forever.
		
		load is the only place this is needed: play() requires a loaded sound,
		so by then the system exists. */
		if (!g_tga_system && !tga_engine_init()) return false;
		/* AUTOBOMBEAMENTO limitado por tempo (tga_autopump, tga_engine.h):
		nao e a drenagem por chamada que foi medida e removida daqui --
		200 loads/quadro pagavam 922 us de drenagem CADA UM, e uma
		transicao com centenas de loads pagava isso centenas de vezes.
		Agora no maximo uma drenagem a cada 16 ms sai de play/load/close,
		para a fila nao depender de o jogo chamar tga_update(). */
		tga_autopump();
		close();
		tga_pack_base* etkin = pack ? pack : g_tga_default_pack;
		if (etkin && etkin->acik() && etkin->var(p)) {
			/* AKIS: dosya geri cagrilariyla, hicbir sey okunmadan. FMOD
			useropen'i cagiriyor ve kaynak oradan aciliyor; bu yolda bizim
			tarafta ne tam okuma var ne tam sifre cozme. */
			if (akis_mi(zorla_akis, etkin->boyut_tahmini(p))) {
				HS_CREATESOUNDEXINFO ex{};
				ex.cbsize = sizeof(ex);
				ex.fileuseropen = tga_dosya_ac;
				ex.fileuserclose = tga_dosya_kapat;
				ex.fileuserread = tga_dosya_oku;
				ex.fileuserseek = tga_dosya_ara;
				ex.fileuserdata = etkin;
				/* PER-SES COZME ARABELLEGI, ornek cinsinden. FMOD'un
				varsayilani 400 ms ve olculen tik periyodu TAM 400 ms --
				sahneden, hareketten, kuantizasyondan ve
				SetStreamBufferSize'dan (hem init oncesi hem sonrasi
				denendi) BAGIMSIZ olarak. Yani periyodu belirleyen sey bu
				alan; dosya arabellegi degil. 0 = FMOD'un varsayilani. */
				if (g_tga_coz_tampon_ms > 0 && g_tga_rate > 0) {
					ex.decodebuffersize =
						(unsigned int)((unsigned long long)g_tga_rate
							* g_tga_coz_tampon_ms / 1000ull);
				}
				if (HS_System_CreateSound(g_tga_system, p.c_str(),
					HS_LOOP_OFF | HS_2D | HS_CREATESTREAM, &ex, &snd) != HS_OK) {
					snd = nullptr;
					return false;
				}
				/* The core may have decoded a short sound whole
				 * into memory despite the stream request
				 * (duration decides, hs_core.h); count and
				 * register what was actually created. */
				if (snd->is_stream) {
					g_tga_akis_sayisi.fetch_add(1, std::memory_order_relaxed);
					tga_akis_kaydet(snd);
				} else {
					g_tga_ornek_sayisi.fetch_add(1, std::memory_order_relaxed);
				}
				path = p;
				nesil = g_tga_generation;
				return true;
			}
			std::vector<char> bellek;
			if (!etkin->oku(p, bellek) || bellek.empty()) return false;
			HS_CREATESOUNDEXINFO ex{};
			ex.cbsize = sizeof(ex);
			ex.length = (unsigned int)bellek.size();
			/* HS_OPENMEMORY copies the buffer, so the decrypted bytes do not
			have to outlive this call - which also means the plaintext is not
			kept lying around for every loaded sound.

			AND IT IS WHY STREAMING USES _OPENMEMORY RATHER THAN
			_OPENMEMORY_POINT. _POINT would save that copy, but FMOD would then
			read from OUR buffer for the sound's whole life - and a sound here
			can OUTLIVE its tga_sound, because close() hands the handle to
			g_tga_pending so a fade is not cut off. The buffer would die under
			a streaming mixer thread. The copy costs one memcpy of COMPRESSED
			bytes and removes the hazard. */
			if (HS_System_CreateSound(g_tga_system, bellek.data(),
				HS_LOOP_OFF | HS_2D | HS_OPENMEMORY, &ex, &snd) != HS_OK) {
				snd = nullptr;
				return false;
			}
			g_tga_ornek_sayisi.fetch_add(1, std::memory_order_relaxed);
			path = p;
			nesil = g_tga_generation;
			return true;
		}
		/* A LOOSE FILE STREAMS FROM DISK and needs no buffer of ours at all.
		Its size is read rather than guessed, so the same threshold decides. */
		unsigned long long boyut = 0;
		{
			std::error_code ec;
			const auto b = std::filesystem::file_size(p, ec);
			if (!ec) boyut = (unsigned long long)b;
		}
		const bool akit_l = akis_mi(zorla_akis, boyut);
		if (HS_System_CreateSound(g_tga_system, p.c_str(),
			HS_LOOP_OFF | HS_2D | (akit_l ? HS_CREATESTREAM : 0),
			nullptr, &snd) != HS_OK) {
			snd = nullptr;
			return false;
		}
		(snd->is_stream ? g_tga_akis_sayisi : g_tga_ornek_sayisi)
			.fetch_add(1, std::memory_order_relaxed);
		if (snd->is_stream) tga_akis_kaydet(snd);
		path = p;
		nesil = g_tga_generation;
		return true;
	}

	/* zorla = stream() asked for it explicitly; otherwise the threshold
	decides from the size. A threshold of 0 never streams, which is how the
	old behaviour is restored for a measurement. */
	static bool akis_mi(bool zorla, unsigned long long boyut) {
		if (zorla) return true;
		const unsigned long long esik =
			g_tga_akis_esigi.load(std::memory_order_relaxed);
		return esik > 0 && boyut > esik;
	}

	bool load(const std::string& p) { return load_pack(p, nullptr, false); }
	/* STREAM FORCES IT, whatever the threshold says: the caller knows this is
	music or ambience. No longer a stub. */
	bool stream_file(const std::string& p) { return load_pack(p, nullptr, true); }

	/* NETWORK STREAM (internet radio): FMOD's own net codec opens the
	URL with createStream, so http/https stations decode in the mixer
	like any other stream and every downstream piece (bus, mixer,
	set_fx, HRTF position) works unchanged. BLOCKING on purpose: the
	caller runs this on a worker thread and judges the result, exactly
	like the old engine's stream_url; a dead or refused station returns
	false here and leaves no half-open sound behind. Only http/https
	are accepted, so a map or catalog entry can never turn this into a
	local-file or scheme surprise. */
	bool stream_url(const std::string& url) {
		if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0)
			return false;
		if (!g_tga_system && !tga_engine_init()) return false;
		tga_autopump();
		close();
		HS_CREATESOUNDEXINFO ex{};
		ex.cbsize = sizeof(ex);
		/* A radio buffer big enough to ride out network jitter
		without making station changes feel stuck: FMOD's file
		buffer for net streams, in bytes. */
		ex.filebuffersize = 64 * 1024;
		if (g_tga_coz_tampon_ms > 0 && g_tga_rate > 0) {
			ex.decodebuffersize =
				(unsigned int)((unsigned long long)g_tga_rate
					* g_tga_coz_tampon_ms / 1000ull);
		}
		/* Radio transport is ours on every platform now: libcurl
		 * (dlopen) off Windows, WinHTTP on Windows, into a bounded
		 * ring the decoder reads through file callbacks. Same
		 * stream, same mixer, bus/set_fx/HRTF all apply. */
		snd = tga_net_create_stream(g_tga_system, url,
			ex.decodebuffersize);
		if (!snd) return false;
		g_tga_akis_sayisi.fetch_add(1, std::memory_order_relaxed);
		tga_akis_kaydet(snd);
		path = url;
		nesil = g_tga_generation;
		return true;
	}

	/* PCM AKITMA. Oyun bunu voice_chat.nvgt:203'te cagiriyor ve play()
	hic cagirmiyor: baslatmak BURANIN isi. Gerekcesi ve on tamponlama
	karari tga_push.h'de.

	HS_OPENUSER + CREATESTREAM + LOOP_NORMAL: geri cagri surekli
	cagriliyor ve halkadan okuyor; halka bosalirsa sessizlik. Ses NORMAL
	yoldan caliyor (play_ex), yani uzamsallastirici, bus ve efektler
	aynen gecerli -- oyun bu sesin uzerine s.bus, set_position ve
	occlusion_cutoff yaziyor. */
	bool push_memory(const std::string& veri, bool sifirla, int oran, int kanal) {
		/* TEMBEL KURULUM, load/stream ile ayni satir (:199): oyun hicbir
		yerde init cagirmiyor, ve ses sohbeti pekala ilk ses olabilir --
		bu satir olmadan ilk push sessizce false donuyordu. */
		if (!g_tga_system && !tga_engine_init()) return false;
		if (oran <= 0) oran = g_tga_rate > 0 ? g_tga_rate : 48000;
		if (kanal <= 0) kanal = 1;
		if (kanal > 2) kanal = 2;
		const bool bicim_degisti = akis && (akis->oran != oran || akis->kanal != kanal);
		if (!akis || !snd || sifirla || bicim_degisti || olu()) {
			/* !!! EFEKT BELIRTIMLERI KORUNUYOR, VE BU BIR HATA DUZELTMESI !!!
			close() fx listesini temizliyor -- dogru, cunku ses bitiyor. Ama
			ses sohbetinde sira sudur: oyun akis AYAGA KALKMADAN once
			apply_effects cagiriyor (voice_chat.nvgt:213, bolgenin reverb'i),
			motor belirtimi kaydediyor, ve ARDINDAN gelen ilk push buraya
			gelip close() ile o belirtimleri siliyordu. Oyun da onbellegine
			'bu listeyi uyguladim' yazdigi icin bir daha hic uygulamiyor:
			konusan reverb bolgesinde olsa bile sesi SONSUZA KADAR kuru
			geliyordu. Oyun ici teshisle bulundu (aktif=0 iken UYGULANDI,
			sonra sadece ATLANDI satirlari).
			Belirtimler DSP isaretcisi olmadan kopyalaniyor: play_ex'teki
			tga_fx_kanala_kur dsp'si olmayan girdileri belirtimden kuruyor,
			yani eski DSP tutamaclarini tasimak hem gereksiz hem tehlikeli. */
			std::vector<tga_fx_kayit> saklanan;
			saklanan.reserve(fx.size());
			for (size_t i = 0; i < fx.size(); i++) {
				tga_fx_kayit k;
				k.dsp = nullptr;
				k.tip = fx[i].tip;
				k.spec = fx[i].spec;
				memcpy(k.id, fx[i].id, sizeof(k.id));
				saklanan.push_back(k);
			}
			close();
			tga_push_akis* a = new tga_push_akis();
			a->kur(oran, kanal);
			HS_CREATESOUNDEXINFO ex{};
			ex.cbsize = sizeof(ex);
			ex.numchannels = kanal;
			ex.defaultfrequency = oran;
			ex.format = HS_SOUND_FORMAT_PCM16;
			ex.decodebuffersize = (unsigned int)(oran / 20);
			ex.length = (unsigned int)(oran * kanal * 2);
			ex.pcmreadcallback = tga_push_read_cb;
			ex.pcmsetposcallback = tga_push_setpos_cb;
			ex.userdata = a;
			HS_SOUND* ns = nullptr;
			if (HS_System_CreateSound(g_tga_system, nullptr,
				HS_OPENUSER | HS_CREATESTREAM | HS_LOOP_NORMAL | HS_2D,
				&ex, &ns) != HS_OK || !ns) {
				delete a;
				return false;
			}
			snd = ns;
			akis = a;
			nesil = g_tga_generation;
			path = "push_memory";
			fx = saklanan;
		}
		const size_t n = veri.size() / 2;
		if (n) akis->yaz_pcm((const short*)veri.data(), n);
		if (!akis->basladi) {
			/* ON TAMPON: yeterince birikmeden baslamiyor, yoksa ilk bloklar
			kacinilmaz olarak acliga duser. */
			const unsigned long long esik =
				(unsigned long long)((double)oran * kanal * TGA_PUSH_ON_MS / 1000.0);
			if (akis->dolu() >= esik) {
				akis->basladi = true;
				if (!play_ex(true)) return false;
			}
		} else if (channel) {
			/* Kanal bir sekilde bittiyse (FMOD kanal hirsizligi) yeniden
			basliyor: akis canli, susmasi icin sebep yok. */
			HS_BOOL caliyor = 0;
			if (HS_Channel_IsPlaying(channel, &caliyor) != HS_OK || !caliyor) play_ex(true);
		} else {
			play_ex(true);
		}
		return true;
	}

	/* The incoming handle is NOT owned here: it arrives through an
	AngelScript auto handle (`mixer@+`), so the script side guarantees the
	release and this function takes its own reference to keep it - the same
	rule tga_pack.h set_default_pack_base follows. */
	bool set_mixer(tga_mixer* m) {
		if (m == mikser) return true;
		if (m) m->add_ref();
		/* UYE DEFTERI: mikser uyelerini bilmek ZORUNDA, cunku set_position ve
		set_hrtf onlarin kendi spatializer'ina yaziyor. Eski mikserden cikip
		yenisine giriliyor; add_ref'ten SONRA ve release'den ONCE, yani arada
		mikser bir an sahipsiz kalmiyor. */
		if (mikser) tga_mikser_uye_sil(mikser, this);
		if (m) tga_mikser_uye_ekle(m, this);
		if (mikser) mikser->release();
		mikser = m;
		tga_yol_degisti();
		/* A sound that is already playing moves, so set_mixer works before
		and after play(). Detaching (null) puts it back on its own bus. */
		if (channel && !olu()) {
			HS_CHANNELGROUP* grup = mikser ? mikser->grup_al() : tga_bus_group(bus);
			if (grup) HS_Channel_SetChannelGroup(channel, grup);
		}
		return true;
	}

	bool close() {
		/* Autobombeamento (ver load_pack): drena o que os closes/plays
		anteriores estacionaram, no maximo uma vez a cada 16 ms. Este
		close estaciona o seu depois; quem drena ele e a proxima chamada
		de play/load/close -- ou o shutdown, que forca. */
		tga_autopump();
		/* HS_System_Close invalidates every sound and channel the system
		owns, so once the engine is gone these handles dangle and must be
		dropped WITHOUT calling FMOD. Measured: a sound still loaded at
		shutdown threw a system exception here when the script released its
		handle at teardown. Every accessor carries this guard through olu(),
		including active() - which did not, so a sound reported itself active
		with a dangling handle after a shutdown. */
		if (olu()) {
			/* Nesil degismis: tutamaclar sarkiyor, FMOD cagrilmadan birakiliyor
			-- ve defterden de dusuyorlar, yoksa yoklama olu bir isaretciyi
			okur. */
			tga_akis_sil(snd);
			/* Efekt DSP'leri de sarkan tutamac: FMOD cagrilmadan birakiliyor,
			tutamaclarla birlikte defterden de dusuyorlar. */
			for (size_t i = 0; i < fx.size(); i++) {
				if (fx[i].dsp) tga_live_dsp_remove(fx[i].dsp);
			}
			fx.clear();
			/* Sarkan ses artik okunamaz, yani halkayi okuyacak kimse de yok. */
			if (akis) { delete akis; akis = nullptr; }
			tga_sim_detach(space);
			channel = nullptr; snd = nullptr; dsp = nullptr; path.clear(); return true;
		}
		/* SEM drenagem por chamada aqui -- era a cara: fechar 800 sons
		num loop custava 1936 ms de thread do jogo, porque cada close
		varria uma fila que crescia a cada close (~640 mil chamadas a
		HS_Channel_IsPlaying). O autobombeamento no topo desta funcao
		e limitado por tempo (16 ms), nao por close, entao esse custo nao
		volta; este som entra na fila abaixo e sai numa drenagem seguinte. */
		/* !!! SIRA ONEMLI !!! Mikser ipligi halkayi SESIN userdata'sindan
		buluyor, ve ses asagida PENDING listesine girip SONRA birakiliyor.
		O yuzden once userdata sifirlaniyor (geri cagri null gorunce
		sessizlik yaziyor), ancak ondan sonra halka siliniyor. Ters sirada
		calan bir kanalin altindan tampon cekilmis olurdu -- DSP'leri
		kanalla park etme kuralinin aynisi. */
		if (akis) {
			if (snd) HS_Sound_SetUserData(snd, nullptr);
			delete akis;
			akis = nullptr;
		}
		if (channel) {
			/* Fade the channel exactly as stop() does, then hand the sound to
			the pending list so the fade is not cut off by its release. */
			HS_CHANNEL* ch = channel;
			stop();
			if (snd) {
				tga_akis_sil(snd);
				g_tga_pending.push_back(tga_pending_release{ snd, nullptr, ch, 0, ch->play_seq });
				snd = nullptr;
			}
		}
		/* Kanal yoksa dogrudan birakiliyor -- ve defterden DE dusuyor, yoksa
		saglik yoklamasi birakilmis bir isaretciyi okur. Ustteki yol (kanal
		varken) zaten pending'e verirken siliyor. */
		if (snd) { tga_akis_sil(snd); HS_Sound_Release(snd); snd = nullptr; }
		if (dsp) { tga_live_dsp_remove(dsp); HS_DSP_Release(dsp); dsp = nullptr; }
		tga_sim_detach(space);
		path.clear();
		/* A held seek belongs to the file that is going away: its timeline is
		the OLD one, and carrying it onto the next load would start an
		unrelated sound at a position nobody asked for. */
		bekleyen_seek_ms = -1.0;
		/* Efektler de gidiyor: close() sesi bitiriyor, yeniden kurulacak bir
		kanal yok. Kanal zaten yukarida birakildi, o yuzden cikarma adimi
		gereksiz -- yalniz DSP'ler birakiliyor. */
		tga_fx_birak(fx, tga_fx_kanal_hedef(nullptr));
		return true;
	}

	bool play() { return play_ex(false); }

	/* LOOPING is a mode on the channel, set while it is still paused.

	The game's ambiences call play_looped and it was a stub that played once -
	heard at once: "surekli calmasi gereken sesler 1 kez calip kapaniyor".

	HS_LOOP_NORMAL with a loop count of -1 is an endless loop. It is applied
	in the same paused window as the spatialiser, and for the same reason: a
	mode set after unpausing arrives a block or more late, by which time the
	mixer has already decided what to do at the end of the sound. */
	bool play_looped() { return play_ex(true); }

	bool play_ex(bool dongu) {
		if (olu() || !snd) return false;
		/* Autobombeamento limitado por tempo (tga_autopump): drenar em
		todo play era quadratico no tamanho da multidao (800 closes =
		1936 ms) e foi removido; drenar no maximo uma vez a cada 16 ms
		a partir daqui e o que impede a fila -- e os canais mortos em
		fade -- de crescerem para sempre num jogo que nunca chama
		tga_update(). O stop() logo abaixo estaciona o DSP antigo; ele
		sai na proxima drenagem, com o fade ja terminado. */
		tga_autopump();
		/* THE DSP'S LIFETIME BELONGS TO ITS CHANNEL, NOT TO stop().
		
		A new channel is about to replace whatever the channel field holds, and the
		DSP currently attached belongs to the old one. Retiring it here - via
		stop(), which fades the old channel and parks the DSP for release -
		is what makes attach_dsp() below create a fresh one.
		
		MEASURED, three routes to a new channel and only one was covered:
		  stop() then play()  worked
		  the file ENDS, then play()        full scale, L == R, no HRTF
		  play() while already playing      same, plus the first voice
		                                    kept playing, orphaned
		Both broken routes left the dsp field non-null while the channel was dead or
		replaced, and attach_dsp returned early on it. In the game that is
		every repeated sound - footsteps, shots, animal voices - playing at
		full level, dead centre, with no distance, from the second play
		onward. tga_passthrough_count cannot see it: no DSP means no
		callback means no count.
		
		This also gives play() restart semantics, which is what NVGT's own
		sound::play() does, so a script retriggering a sound gets one voice
		rather than a layered second one. */
		if (channel) stop();
		/* ROUTED BEFORE IT STARTS. A channel that begins on the master and is
		moved afterwards plays its first blocks unfiltered, which on a submerged
		listener is an audible click into the muffling - the same class of
		mistake as attaching the spatialiser after unpausing. */
		/* nullptr if the group could not be built, which FMOD reads as the
		master group - the sound is heard unrouted rather than not at all. */
		/* With a mixer attached the channel STARTS in the mixer group, for
		the same reason it starts in its bus group: a channel that begins
		elsewhere and is moved afterwards plays its first blocks with the
		wrong gain. */
		HS_CHANNELGROUP* grup = mikser ? mikser->grup_al() : tga_bus_group(bus);
		if (HS_System_PlaySound(g_tga_system, snd, grup, true, &channel) != HS_OK) {
			channel = nullptr;
			return false;
		}
		/* Before anything else that depends on how the channel ends. */
		if (dongu) {
			HS_Channel_SetMode(channel, HS_LOOP_NORMAL);
			HS_Channel_SetLoopCount(channel, -1);
		} else {
			HS_Channel_SetMode(channel, HS_LOOP_OFF);
		}
		HS_Channel_SetVolume(channel, tga_db_to_linear(volume_db));
		/* Ramp enabled: FMOD interpolates the gain over the first block rather
		than applying it as a step. */
		HS_Channel_SetVolumeRamp(channel, 1);
		/* THE CHANNEL IS NOT FRESH, IT IS RECYCLED. It comes from FMOD's pool
		and can still carry the mix matrix the PREVIOUS sound installed on it;
		pan_uygula() would not undo that, because pan_matris is per object and
		this one is born false. Measured at 20.00 dB of inherited imbalance on
		an unpositioned sound, see tga_kanal_matris_sifirla. Cleared unconditionally
		here, before pan_uygula() gets to decide anything - and pan_matris is
		false afterwards because the statement above is now true. */
		tga_kanal_matris_sifirla(channel, kaynak_kanal_sayisi());
		pan_matris = false;
		pan_uygula();
		/* The channel is new, so it starts at FMOD's default whatever the game
		last wrote to us. */
		pitch_uygula();
		/* THE SPATIALISER IS ATTACHED WHILE THE CHANNEL IS STILL PAUSED.
		
		Attaching it after unpausing lets the mixer run one or more blocks
		before the DSP exists, so the sound starts unspatialised and then
		switches to HRTF output - a jump in both amplitude and delay, heard as
		a pop at the start of every sound. The user heard it; the offline tests
		CANNOT see it, because in NRT mode nothing is mixed until update() is
		called, so the attach always lands before the first block there. On a
		real device the mixer never stops. This is the same blind spot as a
		thread-timing bug: an offline render has no second thread to race.
		
		Attaching while paused makes the race impossible by construction
		rather than unlikely. */
		attach_dsp();
		/* A SEEK ASKED FOR BEFORE PLAY LANDS HERE, still paused, so no sample
		of the beginning is ever heard. Consumed rather than kept: it is a
		request for THIS start, and leaving it set would silently move every
		later replay of the same sound to the same spot. */
		if (bekleyen_seek_ms >= 0.0) {
			HS_Channel_SetPosition(channel,
				(unsigned int)bekleyen_seek_ms, HS_TIMEUNIT_MS);
			bekleyen_seek_ms = -1.0;
		}
		/* EFEKTLER DE BURADA, HALA DURAKLATILMISKEN. Iki gerekce, ikisi de
		olculmus: DSP'yi calma sirasinda takmak tikliyor
		(king_environment.h:452), ve unpause'dan sonra takilan bir DSP mikserin
		once suzgecsiz blok islemesine yol aciyor -- spatialiser icin yukarida
		yazili olan tam bu. Ustune oyun efektleri play'den ONCE veriyor
		(sound_pool.nvgt:166), yani kurulacak yer zaten burasi. */
		tga_fx_kanala_kur(fx, channel);
		return HS_Channel_SetPaused(channel, false) == HS_OK;
	}

	/* Fade length for a click-free stop.
	
	MEASURED: without it, stopping mid-waveform produced a step of 0.4754 to
	zero, where the signal's own largest legitimate per-sample change was
	0.0484 - ten times the legitimate maximum, and the user heard it as a pop
	on every stop. HS_Channel_Stop ends the channel on a block boundary
	wherever the waveform happens to be; nothing about SetVolumeRamp helps,
	because the volume never changed - the signal simply ceased.
	
	10 ms spans several cycles of even a low tone, so the amplitude reaches
	zero gradually, and it is far too short to be felt as latency. */
	/* Pitch in PERCENT, the unit the game uses: 100 is normal and the pool
	subtracts behind_pitch_decrease from it to mark a sound as behind. FMOD
	takes a multiplier, so pitch_uygula() converts.

	pan is NOT a stub any more either -- it lives in the space snapshot,
	because it reaches the output through the DIRECTION rather than through
	FMOD's panner (see tga_pan_rotate). */
	float oyun_pitch = 100.0f;

	/* PERDENIN SINIRLARI, yuzde. TEK KAYNAK: kirpma, kaydirmanin hedefi,
	saklanan deger ve pitch_lower_limit'in dondurdugu sayi hepsi buradan
	okuyor. Ayri yazilsalardi API gercek tabandan baska bir sey soyleyebilir
	ve hangisinin dogru oldugu yalniz kulakla anlasilirdi. */
	static const int PITCH_ALT = 1;
	static const int PITCH_UST = 400;
	static float pitch_kirp(float v) {
		if (v < (float)PITCH_ALT) return (float)PITCH_ALT;
		if (v > (float)PITCH_UST) return (float)PITCH_UST;
		return v;
	}
	/* True while a pan mix matrix of ours is installed on the channel, so the
	identity is only written back over a matrix we put there. */
	bool pan_matris = false;

	/* The SOURCE's channel count, which decides the shape of every mix matrix
	written for this sound: a stereo source maps 2x2, a mono one 2x1, and a
	matrix of the wrong shape is a defect rather than a no-op. Read from FMOD
	rather than cached because the sound can be reloaded under us; 2 is the
	safe answer when the format cannot be read, since that is what the engine
	outputs. */
	int kaynak_kanal_sayisi() const {
		if (!snd) return 2;
		int ks = 0;
		if (HS_Sound_GetFormat(snd, nullptr, nullptr, &ks, nullptr) == HS_OK
			&& ks > 0)
			return ks;
		return 2;
	}

	/* True between a pause request and the moment the fade finishes and
	FMOD is actually told. The accessors answer from intent during that
	window; see pause() for why. */
	bool duraklatma_bekliyor = false;

	/* DURAKLATILMIS SESIN BILDIRILEN KONUMU, ms; negatif = mandal bos.
	Neden gerektigi ve mandalin ne kadar yanildigi position()'da yazili. */
	mutable double duraklatma_konumu = -1.0;

	/* Seviye, perde ve pan kaydirmalari. Ucu bagimsiz: king'in sozlesmesi
	"sliding" diye hepsini birden de soruyor ama her biri ayri bayrak
	tasiyor. Birimleri ozelliklerin kendi birimi (tga_kaydirma.h). */
	tga_kaydirma vol_kay;
	tga_kaydirma pitch_kay;
	tga_kaydirma pan_kay;

	/* A SEEK ASKED FOR BEFORE THERE IS A CHANNEL, in milliseconds; negative
	means none pending.

	The game's reason for seeking at all is joining a track that is already
	running - a radio heard from wherever it currently is rather than from its
	start. Done as play() then seek(), the first milliseconds of the track are
	already on their way out of the mixer before the jump lands, so the
	listener hears a tick of the intro every time. Holding the request and
	applying it inside play_ex's PAUSED window removes that by construction:
	the position is set before a single sample is heard, which is the same
	reason the spatialiser and the loop mode are set there.

	king does the equivalent for its own resume path (king_sound.h:1146,
	"Still paused at this point, so the seek lands before a sample is heard"),
	so this is that engine's convention rather than a new one. */
	double bekleyen_seek_ms = -1.0;

	/* PER-SOUND EFFECTS, as specs. The DSPs inside live only as long as the
	channel they are attached to; the strings are what survives a replay. See
	tga_fx.h for the whole contract and for why lowpass does not use FMOD's
	own lowpass. */
	std::vector<tga_fx_kayit> fx;

	static const int STOP_FADE_MS = 10;

	/* Diagnostic: which parts of the stop actually run.

	Stopping one source - even one out of range and already silent - disturbs a
	SURVIVING source for about 390 samples and leaves its stream permanently 32
	samples late, bit-identical at that lag. Eliminated so far: the deferred
	release (the shift persists with the drain switched off entirely), channel
	virtualisation (it persists at SANAL 0), the pass-through fallback (all six
	legs zero), and split blocks (the DSP is always handed exactly 512). The
	user also confirmed by ear that the pop is there on a tone and absent on
	broadband noise, which matches the measurement: 6.05x the shape ratio on a
	tone, invisible against noise.

	That leaves the three FMOD calls below, so each is made separately
	switchable. Modes 1 and 2 are DIAGNOSTIC ONLY and leak channels on purpose
	- 1 never stops the channel and 2 never fades it - so nothing but a probe
	may select them. */
	static const int STOP_TAM = 0;        /* fade points + delay (normal) */
	static const int STOP_SADECE_FADE = 1;
	static const int STOP_SADECE_DELAY = 2;
	static const int STOP_DUZ = 3;        /* plain HS_Channel_Stop */
	/* The ORIGINAL behaviour, fade points plus SetDelay, kept selectable so the
	defect can be demonstrated side by side with the fix - by ear as well as by
	measurement. Nothing but a probe may select it. */
	static const int STOP_ESKI = 4;

	bool stop() {
		if (olu()) { tga_sim_detach(space); channel = nullptr; dsp = nullptr; return false; }
		if (!channel) return false;
		/* The spatialiser leaves with the channel, and so does the
		reflection slot. */
		tga_sim_detach(space);
		unsigned long long parentclock = 0;
		/* Non-zero once a fade is pending, so the drain knows to stop the
		channel rather than release it while it is still sounding. */
		unsigned long long dur_saati = 0;
		/* A channel on its way out must not be paused by a stale entry: the
		drain would put it to sleep instead of letting it finish and be
		released, and it would hold its voice forever. */
		tga_pause_iptal(channel);
		duraklatma_bekliyor = false;
		/* DURAN SES KAYDIRMIYOR. Bayraklar stop'u atlatirsa kanal da
		gittigi icin onlari dusurecek kimse kalmaz: "sliding" sonsuza kadar
		true okunur (king aynisini yapiyor, king_sound.h:1145). */
		kaydirmalari_iptal();
		if (g_tga_stop_mod == STOP_DUZ) {
			HS_Channel_Stop(channel);
		} else if (g_tga_rate > 0 &&
			HS_Channel_GetDSPClock(channel, nullptr, &parentclock) == HS_OK) {
			const unsigned long long n =
				(unsigned long long)g_tga_rate * (unsigned long long)STOP_FADE_MS / 1000ULL;
			/* Fade points and the delay both run on the PARENT clock. */
			if (g_tga_stop_mod != STOP_SADECE_DELAY) {
				HS_Channel_AddFadePoint(channel, parentclock, 1.0f);
				HS_Channel_AddFadePoint(channel, parentclock + n, 0.0f);
			}
			/* The stop is NOT scheduled with HS_Channel_SetDelay. Doing
			that shifted the output of every other channel by 32 samples -
			see the note on tga_pending_release::dur_saati for the
			measurement that isolated it. The drain stops this channel once
			the parent clock passes the fade's end instead, which keeps the
			fade intact and leaves other channels untouched.

			Mode 2 keeps the old call so the defect stays reproducible. */
			if (g_tga_stop_mod == STOP_SADECE_DELAY || g_tga_stop_mod == STOP_ESKI) {
				HS_Channel_SetDelay(channel, 0, parentclock + n, true);
			} else {
				dur_saati = parentclock + n;
			}
		} else {
			HS_Channel_Stop(channel);
		}
		/* The handle is dropped now even though the channel finishes its fade:
		FMOD owns the rest. playing therefore reports false immediately, which
		is what a caller asking for a stop means.
		
		The DSP goes with the channel it was attached to. Keeping it would make
		the next play() silently run without a spatialiser, because attach_dsp
		returns early when dsp is already set - measured as full-scale output
		from sources that should have been inaudible. It cannot be released
		here either, since the channel is still fading, so it waits in the
		pending list. */
		if (dsp) {
			/* Leaves the live list and joins the pending one: ownership moves,
			it is never in both. */
			tga_live_dsp_remove(dsp);
			g_tga_pending.push_back(tga_pending_release{ nullptr, dsp, channel, dur_saati, channel->play_seq });
			dsp = nullptr;
		} else if (dur_saati) {
			/* No DSP to hand over, but the channel still owes a fade: it has
			to reach the drain or it would play its fade tail forever. */
			g_tga_pending.push_back(tga_pending_release{ nullptr, nullptr, channel, dur_saati, channel->play_seq });
		}
		/* THE EFFECTS GO THE SAME WAY as the spatialiser: attached to a
		channel that is still fading, so they cannot be released here. Their
		SPECS stay on the sound, which is what lets the next play rebuild
		them - a game sound in a reverb zone keeps its reverb across every
		replay without the caller setting it again. */
		tga_fx_kanaldan_park_et(fx, channel);
		channel = nullptr;
		return true;
	}

	/* PAUSE AND RESUME, which is what the game actually does.

	The client's msound class never calls stop for an ordinary transition: it
	calls mpool.pause_sound when msound_audible turns false or the source
	leaves the map, and mpool.resume_sound when it becomes audible again
	(client/includes/moving_sound_client_handler.nvgt). destroy_sound is only
	for real removal. So pause is the operation a moving source performs
	constantly - far more often than stop - and whatever it costs is paid on
	every audibility boundary crossing in the game.

	Written as the plainest possible implementation ON PURPOSE, so it can be
	measured before it is designed. HS_Channel_SetDelay looked just as
	harmless and turned out to shift every other channel's output by 32
	samples; assuming SetPaused is clean because it reads clean would be the
	same mistake twice. The measurement is 14_duraklatma. */
	/* BOTH EDGES ARE FADED, because SetPaused ramps neither of them.

	MEASURED on a close, loud source - the pause and resume samples either
	side of each edge:
	    pause   14335: 6271 -> 14336:    0     step -6271
	    resume  28671:    0 -> 28672: 6366     step +6366
	against a legitimate per-sample change of 376 for that signal, so about
	17x on each edge. The user heard a click on every pause and every resume,
	and also at 200 of 220 units - out where the game actually pauses, since
	msound pauses a source when msound_audible turns false. So this fires on
	every audibility boundary crossing, not in some corner case.

	Fade points are explicit pairs rather than SetFadePointRamp: the ramp
	helper starts from whatever the current fade value happens to be, and
	after an interrupted fade that value is not something this code knows.
	A pair states both ends, so the result does not depend on prior state.
	Old points are removed first for the same reason. */
	bool pause() {
		if (olu() || !channel) return false;
		if (paused()) return true;
		unsigned long long parentclock = 0;
		if (g_tga_rate > 0 &&
			HS_Channel_GetDSPClock(channel, nullptr, &parentclock) == HS_OK) {
			/* DURAKLATMA FADE'I STOP'TAN AYRI VE OLCULEBILIR: duraklatma
			sirasinda kanal fade boyunca calmaya devam ediyor, yani bildirilen
			konum o kadar ilerliyor. king referans testi 01 "duraklatilmis
			sesin konumu +/-5 ms icinde donmus olmali" diyor; 10 ms fade 11 ms
			sapma uretiyordu. Dogru deger OLCUMLE secildi (tiklama = ornekler
			arasi en buyuk atlama), sabit degil ayarlanabilir: olcum betigi
			degeri degistirip ayni kosumda karsilastirabiliyor. */
			const unsigned long long n =
				(unsigned long long)g_tga_rate * (unsigned long long)g_tga_pause_fade_ms / 1000ULL;
			HS_Channel_RemoveFadePoints(channel, 0, (unsigned long long)-1);
			HS_Channel_AddFadePoint(channel, parentclock, 1.0f);
			if (n) HS_Channel_AddFadePoint(channel, parentclock + n, 0.0f);
			/* The pause itself waits for the fade. Until then the channel is
			still running, which is what makes the fade audible at all. */
			tga_pause_iptal(channel);
			g_tga_pending_pause.push_back(tga_pending_pause{ channel, parentclock + n, channel->play_seq });
			/* The pause is reported as done from here, although FMOD will not
			be told for another 10 ms. A caller that just asked for a pause
			means the sound is paused; answering "not yet" would be a detail
			of our fade leaking into the API. stop() already takes this view -
			it drops the handle at once so playing() reads false immediately -
			and the game depends on it: msound calls resume_sound only when
			sound_is_playing is false, so a pending pause that still reported
			itself as playing would never be resumed. */
			duraklatma_bekliyor = true;
			return true;
		}
		if (HS_Channel_SetPaused(channel, true) != HS_OK) return false;
		duraklatma_bekliyor = true;
		return true;
	}

	bool resume() {
		if (olu() || !channel) return false;
		/* A pause that has not happened yet is cancelled rather than waited
		out: otherwise the channel would fade up and then pause itself when
		the stale entry came due. */
		tga_pause_iptal(channel);
		duraklatma_bekliyor = false;
		if (HS_Channel_SetPaused(channel, false) != HS_OK) return false;
		unsigned long long parentclock = 0;
		if (g_tga_rate > 0 &&
			HS_Channel_GetDSPClock(channel, nullptr, &parentclock) == HS_OK) {
			const unsigned long long n =
				(unsigned long long)g_tga_rate * (unsigned long long)STOP_FADE_MS / 1000ULL;
			HS_Channel_RemoveFadePoints(channel, 0, (unsigned long long)-1);
			HS_Channel_AddFadePoint(channel, parentclock, 0.0f);
			HS_Channel_AddFadePoint(channel, parentclock + n, 1.0f);
		}
		return true;
	}

	bool paused() const {
		tga_pause_vadesi_gelenler();
		if (olu() || !channel) return false;
		if (duraklatma_bekliyor) return true;
		HS_BOOL p = 0;
		if (HS_Channel_GetPaused(channel, &p) != HS_OK) return false;
		return p != 0;
	}

	/* Guarded like every other accessor: after a shutdown a sound must not
	report itself active while holding a dangling handle. */
	bool active() const { return !olu() && snd != nullptr; }

	/* IS THIS SOUND LOOPING? Read from FMOD's channel mode, NOT from a flag
	of our own.

	play_ex() already takes a `dongu` parameter, and storing it in a field
	would have been the easy answer - but that is a control that reads what
	the engine BELIEVES rather than what it does: after the channel dies, or
	if the mode is changed by another route, the field keeps reporting the
	old answer. The channel mode is the single source of truth, exactly as
	playing() reads HS_Channel_IsPlaying rather than a "started" flag.

	WHY THE GAME ASKED FOR IT (user request 2026-10-16, while wiring the
	low-health sound): a script had no way to measure that a looping sound is
	actually looping. The alternative was behavioural - seek near the end,
	pump tga_update and wait for the position to wrap - which works but costs
	a second of test time and cannot distinguish "looping" from "restarted by
	something else". */
	bool looping() const {
		if (olu() || !channel) return false;
		HS_MODE mod = 0;
		if (HS_Channel_GetMode(channel, &mod) != HS_OK) return false;
		return (mod & HS_LOOP_NORMAL) != 0;
	}

	bool playing() const {
		tga_pause_vadesi_gelenler();
		if (olu() || !channel) return false;
		HS_BOOL p = 0;
		if (HS_Channel_IsPlaying(channel, &p) != HS_OK) return false;
		if (!p) return false;
		/* A paused channel is still "playing" to FMOD - it holds its voice and
		its position. To a script it is not, and the game gates on exactly this
		question: msound calls resume_sound only when sound_is_playing is
		false. Reporting true for a paused sound would make that gate never
		open, so a source that went out of range would never come back. */
		if (duraklatma_bekliyor) return false;
		HS_BOOL d = 0;
		if (HS_Channel_GetPaused(channel, &d) == HS_OK && d) return false;
		return true;
	}

	double length() const {
		if (olu() || !snd) return 0.0;
		unsigned int ms = 0;
		if (HS_Sound_GetLength(snd, &ms, HS_TIMEUNIT_MS) != HS_OK) return 0.0;
		return (double)ms;
	}

	/* DURAKLATILMIS SES ILERLEMEZ.

	FMOD'a SetPaused dendikten sonra mikser bir blok daha isleyebiliyor, yani
	ayni duraklatma icinde iki kez sorulan konum ~11 ms (512 ornek / 48 kHz)
	farkli cikiyordu. king referans testi 01 bunu "duraklatilmis sesin konumu
	+/-5 ms icinde donmus olmali" diye yakaliyor.

	SUCLU FADE DEGIL, OLCULDU: fade 1/2/4/6/10 ms'de sapma bazen 0 bazen 11 ms
	(hangisi oldugu yarisa bagli, ayni degerle iki kosumda degisti) ve fade=0
	iken de 11 ms gorundu. Yani fade'i kisaltmak bu kusurdan hicbir sey
	goturmuyor; fade oldugu yerde kaldi (tiklama olcumu: fade=0 ornekler arasi
	atlamayi dogal tonun 7.4 KATINA cikariyor, 1..10 ms'nin hepsi ayni 2.0
	kat -- yani 10 ms gereginden uzun olabilir ama bunu TEK malzemeyle, 1 kHz
	tonla olctum ve kisa fade'in bas seslerde ne yaptigini olcmedim).

	Cozum konumun kendisinde: duraklatma suresince ILK okunan deger
	mandallaniyor, boylece ayni duraklatmada iki okuma asla celismiyor.
	Mandalin gercek devam noktasindan sapmasi en fazla bir mikser blogu
	(~11 ms): tga_update pompalayan bir cagiran -- oyun her karede cagiriyor --
	blok gectikten sonra okudugu icin TAM degeri mandalliyor, pompalamayan bir
	cagiran en fazla 11 ms geride kalir. Mandal duraklatma bitince kendiliginden
	bosaliyor, bu yuzden resume/play yolunda temizlenecek bir sey yok; tek
	istisna duraklatilmisken yapilan seek, onu seek() bosaltiyor. */
	double position() const {
		/* Vadesi gelmis duraklatma BURADA uygulaniyor: pompalamayan bir cagiran
		yoksa duraklatilmis bir sesin konumunu ilerlemis gorurdu. */
		tga_pause_vadesi_gelenler();
		if (olu() || !channel) return 0.0;
		unsigned int ms = 0;
		if (HS_Channel_GetPosition(channel, &ms, HS_TIMEUNIT_MS) != HS_OK) return 0.0;
		HS_BOOL p = 0;
		const bool duruyor = duraklatma_bekliyor ||
			(HS_Channel_GetPaused(channel, &p) == HS_OK && p != 0);
		if (!duruyor) { duraklatma_konumu = -1.0; return (double)ms; }
		if (duraklatma_konumu < 0.0) duraklatma_konumu = (double)ms;
		return duraklatma_konumu;
	}

	/* MILLISECONDS, the same unit position() and length() report.

	The unit is the whole decision here and it is not free to pick: king's is
	milliseconds and says so in the parameter name (king_sound.h:1218,
	"seek(float position_ms)"), legacy registers seek_in_milliseconds, and our
	own position()/length() are HS_TIMEUNIT_MS. A seek in seconds would read
	back through position() as a thousandfold error, and the game computes the
	offset it wants by SUBTRACTING timestamps - so the two have to agree.

	Without a channel the request is HELD rather than refused; see
	bekleyen_seek_ms for why that is the better path for the only caller this
	exists for. Refusing would push the game into play-then-seek, which is
	audible.

	A STREAM seeks too, but not for free: FMOD refills the decode buffer, so a
	seek on a long stream can cost a short stall on the calling thread. That is
	a property of streaming, not of this call - a sound loaded into memory
	(load() rather than stream()) seeks without it.

	Beyond the end is NOT wrapped. FMOD rejects it and this reports that
	honestly: wrapping here would hide the caller's arithmetic, and the caller
	is the only one who knows whether its timeline loops. */
	/* PER-SOUND EFFECT, the game's room reverb and filters. The whole
	contract (ids, in-place update, removal) is in tga_fx.h; the pairing that
	belongs here is "effects always go with THIS sound's channel", which is
	why the channel is read at the call rather than stored. */
	int set_fx(const std::string& spec, int idx) {
		if (olu()) return -1;
		return tga_fx_set(fx, tga_fx_kanal_hedef(channel), spec, idx);
	}

	/* CAL VE BITENE KADAR BEKLE (king: play_wait).

	Oyun ipligini BLOKLUYOR ve bu cagiranin tercihi: menu seslerini sirayla
	calmak veya bir testin sesin sonunu beklemesi icin var. On ms'lik
	adimlarla yokluyor -- daha sik yoklamak CPU yiyor, daha seyrek yoklamak
	kisa seslerde olculebilir bir kuyruk birakir.

	DONGULU bir sesi beklemek hic donmez demek olurdu, o yuzden dongu
	bayragi burada YOK: play_wait yalniz tek seferlik calmayi bekler. */
	bool play_wait() {
		if (!play_ex(false)) return false;
		while (playing()) {
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return true;
	}

	bool seek(double ms) {
		if (olu() || !snd) return false;
		if (ms < 0.0) ms = 0.0;
		if (!channel) { bekleyen_seek_ms = ms; return true; }
		/* Duraklatilmisken yapilan seek mandali bosaltiyor, yoksa konum
		duraklatma boyunca eski yeri bildirmeye devam ederdi. */
		duraklatma_konumu = -1.0;
		return HS_Channel_SetPosition(channel,
			(unsigned int)ms, HS_TIMEUNIT_MS) == HS_OK;
	}

	/* CLAMPED to -100..0, which is what the game expects and what keeps this
	path from amplifying.

	king_sound.h:1255 documents the scale as "-100 = silent, 0 = full (legacy
	dB scale)" and clamps both ends. Without the upper clamp a caller passing
	100 - which this game does, since it hands the same game_volume value to
	both the master bus and individual sounds - asks for 10^(100/20) = 100000x
	gain. The user heard exactly that: menu sounds exploding. */
	void set_volume(double db) {
		/* ELLE YAZILAN DEGER KAYDIRMAYI KAZANIR (king ile ayni, referans
		testi 06'nin son bolumu bunu olcuyor): yoksa kaydirma bir sonraki
		adimda yazilani ezer. */
		kaydirma_iptal(&vol_kay);
		if (db < -100.0) db = -100.0;
		if (db > 0.0) db = 0.0;
		volume_db = db;
		if (!olu() && channel) HS_Channel_SetVolume(channel, tga_db_to_linear(db));
	}
	/* The game writes a position; nothing here smooths or filters it. The
	DSP reads the snapshot every mixer block, which is where interpolation
	belongs - the game only calls in when something changed (measured in this
	game: a walk past a source ticked the sound pool 636 times and reached
	the engine 19 times, once per footstep). */
	/* Pan goes into the space snapshot, where the DSP picks it up and rotates
	the direction with it. HS_Channel_SetPan is never called: it would run
	after this engine's DSP and apply a stereo pan law on top of a finished
	binaural image, which is what king does to every 3D sound and what legacy
	avoids by never running both paths at once. */
	void set_pan(double pan) {
		kaydirma_iptal(&pan_kay);
		/* +/-100'E KIRPILIYOR, cunku okunan deger de yazilan deger: kirpmasiz
		bir 250 geri 250 olarak okunur ve ustelik bir sonraki pan kaydirmasi
		oradan baslar. king de her iki ucu kirpiyor (king_sound.h:1246). */
		if (pan < -100.0) pan = -100.0;
		if (pan > 100.0) pan = 100.0;
		if (space) space->pan.store((float)pan, std::memory_order_relaxed);
		pan_uygula();
	}

	/* Sends the pan down whichever route leaves only one pan law in play.

	A positioned sound has a spatialiser, so its pan rotates the direction and
	FMOD's panner must stay at centre - otherwise a stereo pan law would be
	applied on top of a finished binaural image, which is what king does to
	every 3D sound. An unpositioned sound has no spatialiser at all
	(attach_dsp returns early on it), so there is no binaural image to stack
	on and FMOD's panner IS the one law.

	Zeroed actively on the positioned path, not just left alone: the game sets
	properties on a fresh sound and positions it afterwards, so a pan written
	while it was still unpositioned would otherwise stay on the channel. */
	/* Writes the stored pitch to the channel.

	HS_Channel_SetPitch is what king used, and it is used here FIRST on
	purpose: the game's comment blames "the SetPitch call itself" for a
	discontinuity measured at 75 times the median, and the only way that claim
	becomes an answer rather than a belief is to run the same call and measure.
	If FMOD's pitch is clean, the old engine's jump came from the old engine.

	Clamped to PITCH_ALT..PITCH_UST percent. Zero would stop the sound without stopping it,
	which is a state nothing above can reason about, and negative is
	undefined.

	TABAN 5'TEN 1'E INDI (2026-10-13). 5 legacy'nin tabaniydi (0.05
	carpan, sound.cpp:1392) ve olculmus bir gerekcesi yoktu; king'in tabani
	1 ve bunu API olarak da bildiriyor (pitch_lower_limit). Artik ikisi
	ayni sayiyi soyluyor, yani pitch_lower_limit bir temenni degil bu
	kodun gercek tabani. Oyun 1..4 arasi bir deger GONDERMIYOR: perde ya
	gercek bir yuzde ya da 0 sentineli (asagidaki set_pitch notu). */
	void pitch_uygula() {
		if (!channel) return;
		HS_Channel_SetPitch(channel, pitch_kirp(oyun_pitch) * 0.01f);
	}

	void pan_uygula() {
		if (olu() || !channel) return;

		/* A positioned sound pans through its DIRECTION, so the channel must be
		left alone entirely. NOT set to centre: HS_Channel_SetPan(0) was
		measured to cost 3 dB (1/sqrt(2) on both channels, equal-power law), so
		"zeroing" the panner quietly attenuates every spatialised sound - which
		is exactly what king does to all of them. */
		const bool konumlu = !space
			|| space->positioned.load(std::memory_order_relaxed);
		float pan = space
			? space->pan.load(std::memory_order_relaxed) / 100.0f : 0.0f;
		if (pan < -1.0f) pan = -1.0f;
		if (pan > 1.0f) pan = 1.0f;

		if (konumlu || pan == 0.0f) {
			/* Only touched when a matrix of ours is installed: play() already
			cleared whatever the channel arrived with, so there is nothing else
			here to undo. Reset through FMOD's own default rather than a
			hand-written identity, which the earlier code got wrong for a mono
			source - it wrote a 2x2 identity over a 2x1 matrix. */
			if (pan_matris) {
				tga_kanal_matris_sifirla(channel, kaynak_kanal_sayisi());
				pan_matris = false;
			}
			return;
		}

		/* LEGACY'S LAW, which the game was built around: the opposite channel
		is attenuated by 10^(-5*|pan|) and the near one is untouched
		(legacy_sound/sound.cpp:186-189). pan 0.2 is therefore a 20 dB cue,
		against 1.76 dB from FMOD's own pan - eleven times stronger, and the
		difference between a menu position cue that is obvious and one that is
		nearly subliminal.

		A matrix rather than setPan because setPan cannot express this law, and
		because its centre is not unity. */
		const float kisik = powf(10.0f, -5.0f * fabsf(pan));
		const float gl = (pan > 0.0f) ? kisik : 1.0f;
		const float gr = (pan < 0.0f) ? kisik : 1.0f;
		const int kanal_sayisi = kaynak_kanal_sayisi();
		if (kanal_sayisi >= 2) {
			float m[4] = { gl, 0.0f, 0.0f, gr };
			HS_Channel_SetMixMatrix(channel, m, 2, 2, 0);
		} else {
			/* Mono source: both output channels come from the single input, so
			the law applies to the output levels directly. */
			float m[2] = { gl, gr };
			HS_Channel_SetMixMatrix(channel, m, 2, 1, 0);
		}
		pan_matris = true;
	}
	double get_pan() const {
		return space ? (double)space->pan.load(std::memory_order_relaxed) : 0.0;
	}

	void set_position(double x, double y, double z) {
		space->x.store((float)x, std::memory_order_relaxed);
		space->y.store((float)y, std::memory_order_relaxed);
		space->z.store((float)z, std::memory_order_relaxed);
		space->positioned.store(true, std::memory_order_relaxed);
		/* Routing just changed: the DSP owns panning from here, so FMOD's
		panner goes back to centre. */
		pan_uygula();
		attach_dsp();
	}

	/* The spatialiser is attached the first time the sound is both positioned
	and playing, whichever happens last - the game may position before play or
	after it. Index 0 is the head of the channel's chain, so the spatialiser
	runs after the channel's own fader. */
	void attach_dsp() {
		if (dsp || !channel) return;
		if (!space->positioned.load(std::memory_order_relaxed)) return;
		/* Reached either from play() while still paused - the normal path - or
		from set_position on a sound that is already playing. The second path
		does change the signal mid-stream; that is the game positioning a
		sound it had already started, and the alternative would be to give
		every sound an HRTF it may not want. */
		/* The source file's channel count picks the chain: the DSP's own
		input is always two channels (FMOD upmixes mono), so it cannot tell. */
		if (!tga_dsp_create(&dsp, space, kaynak_kanal_sayisi())) { dsp = nullptr; return; }
		if (HS_Channel_AddDSP(channel, 0, dsp) != HS_OK) {
			HS_DSP_Release(dsp);
			dsp = nullptr;
			return;
		}
		tga_live_dsp_add(dsp, channel);
		/* A candidate for a reflection slot from now until the spatialiser
		leaves the channel. Its reflections follow its bus - the root mixer's
		bus for a sound inside a mixer (tga_sound_kok_bus), re-read by the
		registry whenever a route changes. */
		tga_sim_attach(space, channel, this);
	}

	/* Diagnostics of the steam direct path: the simulated occlusion (0..1)
	and a band's transmission, or -1 when the sound has no simulated values. */
	double direct_occlusion() const {
		if (!space || !space->steam_ok.load(std::memory_order_acquire)) return -1.0;
		return space->steam_occ.load(std::memory_order_relaxed);
	}
	double direct_transmission(int band) const {
		if (!space || !space->steam_ok.load(std::memory_order_acquire)) return -1.0;
		if (band == 0) return space->steam_tr0.load(std::memory_order_relaxed);
		if (band == 1) return space->steam_tr1.load(std::memory_order_relaxed);
		if (band == 2) return space->steam_tr2.load(std::memory_order_relaxed);
		return -1.0;
	}

	/* The bus this sound finally plays into: its own, or its root mixer's. */
	int kok_bus() const {
		if (!mikser) return bus;
		const tga_mixer* m = mikser;
		while (m->ust_mikser) m = m->ust_mikser;
		return m->bus;
	}

	/* Diagnostic: whether this sound holds one of the 64 reflection slots. */
	bool reflecting() const {
		return space && space->refl_slot.load(std::memory_order_relaxed) >= 0;
	}
	/* Diagnostic: it holds a slot and a reflection run has covered the slot's
	current assignment, so its reflections are its own. */
	bool reflection_ready() const {
		return space && tga_sim_slot_ready(space.get());
	}

	/* Kaydirma varken ARA DEGER okunuyor; gerekcesi mikserdeki ikiziyle
	ayni. volume_db'yi kaydirma adimi yaziyor, yani once ilerletmek yeter. */
	double get_volume() {
		kaydirma_ilerlet();
		return volume_db;
	}

	/* ---------------------------- KAYDIRMA ----------------------------
	Sozlesme king'den (king_sound.h:1207-1259) ve referans testi 06 onu
	olcuyor:
	  - KANAL SART. Calmayan sesde kaydirma false doner. Pan ve perde
	    bizde calmadan ONCE de saklanabiliyor (oyun oyle kullaniyor), ama
	    kaydirma bir kanal islemi: zamanla ilerleyen bir seyin
	    ilerleyecek bir yeri olmali.
	  - BULUNDUGU YERDEN baslar, merkezden/sifirdan degil. Pan'da bu
	    gorunur bir fark: hard left'ten saga kaydirma -100'den baslamali.
	  - Hedef, ozelligin kendi sinirlarina kirpilir.
	  - Elle yazilan deger kaydirmayi IPTAL eder (setter'lar).
	*/
	bool slide_volume(float hedef, unsigned int ms) {
		if (olu() || !channel) return false;
		if (hedef < -100.0f) hedef = -100.0f;
		if (hedef > 0.0f) hedef = 0.0f;
		vol_kay.basla(volume_db, (double)hedef, ms);
		tga_kaydirma_kayit_ekle(this);
		return true;
	}

	bool slide_pitch(float hedef, unsigned int ms) {
		if (olu() || !channel) return false;
		hedef = pitch_kirp(hedef);
		pitch_kay.basla((double)oyun_pitch, (double)hedef, ms);
		tga_kaydirma_kayit_ekle(this);
		return true;
	}

	bool slide_pan(float hedef, unsigned int ms) {
		if (olu() || !channel) return false;
		if (hedef < -100.0f) hedef = -100.0f;
		if (hedef > 100.0f) hedef = 100.0f;
		const double simdiki = space
			? (double)space->pan.load(std::memory_order_relaxed) : 0.0;
		pan_kay.basla(simdiki, (double)hedef, ms);
		tga_kaydirma_kayit_ekle(this);
		return true;
	}

	/* ADIM: canli kaydirmalari simdiki DSP saatine getirir. Donus degeri
	"hala kaydiran bir sey var" -- defter bununla temizleniyor.

	Kanal gittiyse kaydirmalar iptal: kanalsiz bir sese yazmak sessiz bir
	no-op olurdu ve bayraklar sonsuza kadar true kalirdi. */
	bool kaydirma_ilerlet() {
		if (!vol_kay.aktif && !pitch_kay.aktif && !pan_kay.aktif) return false;
		if (olu() || !channel) { kaydirmalari_iptal(); return false; }
		if (vol_kay.aktif) {
			volume_db = vol_kay.ilerlet();
			HS_Channel_SetVolume(channel, tga_db_to_linear(volume_db));
		}
		if (pitch_kay.aktif) {
			oyun_pitch = (float)pitch_kay.ilerlet();
			pitch_uygula();
		}
		if (pan_kay.aktif) {
			const float v = (float)pan_kay.ilerlet();
			if (space) space->pan.store(v, std::memory_order_relaxed);
			pan_uygula();
		}
		return vol_kay.aktif || pitch_kay.aktif || pan_kay.aktif;
	}

	bool sliding() {
		kaydirma_ilerlet();
		return vol_kay.aktif || pitch_kay.aktif || pan_kay.aktif;
	}
	bool volume_sliding() { kaydirma_ilerlet(); return vol_kay.aktif; }
	bool pitch_sliding() { kaydirma_ilerlet(); return pitch_kay.aktif; }
	bool pan_sliding() { kaydirma_ilerlet(); return pan_kay.aktif; }

	/* PERDENIN ALT SINIRI, yuzde. Sabit yazilmadi: gercek kirpmayla ayni
	kaynaktan okuyor, yoksa API bir gun kirpmadan baska bir sey soyler. */
	double pitch_lower_limit() const { return (double)PITCH_ALT; }

	void kaydirma_iptal(tga_kaydirma* k) {
		if (k) k->iptal();
		if (!vol_kay.aktif && !pitch_kay.aktif && !pan_kay.aktif) {
			tga_kaydirma_kayit_sil(this);
		}
	}

	void kaydirmalari_iptal() {
		vol_kay.iptal();
		pitch_kay.iptal();
		pan_kay.iptal();
		tga_kaydirma_kayit_sil(this);
	}
};

/* Declared in tga_sim.h, which needs the route but cannot see tga_sound. */
static int tga_sound_kok_bus(const tga_sound* s) { return s ? s->kok_bus() : 1; }

static std::vector<tga_sound*> g_tga_kay_sesler;

static void tga_kaydirma_kayit_ekle(tga_sound* s) {
	if (!s) return;
	for (size_t i = 0; i < g_tga_kay_sesler.size(); i++) {
		if (g_tga_kay_sesler[i] == s) return;
	}
	g_tga_kay_sesler.push_back(s);
}

static void tga_kaydirma_kayit_sil(tga_sound* s) {
	for (size_t i = 0; i < g_tga_kay_sesler.size(); i++) {
		if (g_tga_kay_sesler[i] == s) {
			g_tga_kay_sesler.erase(g_tga_kay_sesler.begin() + i);
			return;
		}
	}
}

/* tga_engine.h'de bildirildi, cagirani tga_update (tga_render.h). Hem sesler
hem mikserler burada ilerliyor: cagiranin iki ayri kanca tutmasi gerekmesin. */
static void tga_kaydirma_update() {
	tga_mikser_kaydirma_update();
	for (size_t i = 0; i < g_tga_kay_sesler.size(); ) {
		if (g_tga_kay_sesler[i]->kaydirma_ilerlet()) i++;
		else g_tga_kay_sesler.erase(g_tga_kay_sesler.begin() + i);
	}
}

/* Every live sound, for the occlusion refresh: geometry can
 * change under a playing, stationary sound (a door closing),
 * and only a registry lets the per-frame update re-query it.
 * Game thread only, like the slide registry above. */
static std::vector<tga_sound*> g_tga_all_sounds;
static void tga_all_sounds_add(tga_sound* s) {
	if (s) g_tga_all_sounds.push_back(s);
}
static void tga_all_sounds_remove(tga_sound* s) {
	for (size_t i = 0; i < g_tga_all_sounds.size(); i++)
		if (g_tga_all_sounds[i] == s) {
			g_tga_all_sounds.erase(g_tga_all_sounds.begin() + i);
			return;
		}
}
static tga_sound* tga_sound_factory() {
	tga_sound* s = new tga_sound();
	tga_all_sounds_add(s);
	return s;
}
