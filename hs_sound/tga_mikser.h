#pragma once

/* MIXER: A GROUP THAT HANGS UNDER A BUS, NEVER UNDER THE MASTER.
 *
 * Legacy had this type too and it was also an FMOD ChannelGroup
 * (king_mixer.h:78), but its parent was the master group and
 * sound.set_mixer moved the channel straight into it
 * (king_sound.h:1376). In FMOD a channel belongs to exactly ONE group,
 * and in this engine that slot is what the bus tree uses - so copying
 * legacy would take a sound OUT of the tree and silently cost it four
 * things that the game depends on:
 *
 *   - the player's slider (bus player gain, tga_dsp.h)
 *   - the sleep duck (the bus's second gain, with its own ramp)
 *   - the water and environment filter, which lives on `diegetic`
 *   - whatever a map region ducks while the player stands in it
 *
 * A "feature" that quietly subtracts four is not a feature, so the
 * group here is created as a CHILD of a bus: the chain is
 * channel -> mixer -> bus -> diegetic -> master, and every gain, duck
 * and group DSP above it still applies. The mixer only adds its own
 * knob on top, which is the thing a caller actually wants: one handle
 * for a subset of sounds (a radio station, one speaker's voice) that
 * the seven fixed buses cannot express.
 *
 * WHAT IS DELIBERATELY STILL A STUB: set_position and set_hrtf. Legacy
 * carried an HRTF DSP on the group and spatialised a whole group from
 * one direction. This engine spatialises per channel - the Steam Audio
 * DSP is attached to the channel at index 0 (tga_sound.h) - so a
 * group-level spatialiser would be a SECOND mechanism for the same
 * thing, which is the single most expensive class of bug in this
 * project's history (the per-sound HRTF fighting the pan law, and the
 * engine-local vs world wall coordinates). The per-channel path keeps
 * working for sounds inside a mixer precisely because the mixer sits
 * downstream of it; that is measured in t_mikser rather than asserted
 * here.
 *
 * UNITS ARE LEGACY'S, deliberately: volume dB clamped to <= 0
 * (king_mixer.h:310), pitch percent with 100 as normal (:338), pan
 * -100..100 (:363). Scripts written against the old engine keep their
 * numbers; the bus API is the one that speaks percent. */

#include <cstdio>
#include <cstring>
#include <vector>
#include "tga_dsp.h"
#include "tga_kaydirma.h"
#include "tga_fx.h"

static float tga_mik_db_lin(float db) {
	if (db <= -100.0f) return 0.0f;
	return (float)pow(10.0, db / 20.0);
}

static unsigned int tga_le32(const unsigned char* p) {
	return (unsigned int)p[0] | ((unsigned int)p[1] << 8)
		| ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}
static unsigned short tga_le16(const unsigned char* p) {
	return (unsigned short)((unsigned int)p[0] | ((unsigned int)p[1] << 8));
}

/* WAV -> FMOD'UN DURTU YANITI (IR) BLOB'U.
 *
 * !!! ILK DEGER KANAL SAYISI !!! FMOD'un convolution reverb'u IR'i 16 bit
 * PCM olarak istiyor ve ONUNDE kanal sayisini bekliyor. Bu oneki olmazsa
 * FMOD ilk SES ORNEGINI kanal sayisi sanip IR'in boyunu ondan hesapliyor --
 * gercek bir kayitta o sayi sacma olur ve DSP tamponun disina yuruyur.
 * (king ayni seyi yapiyor ve notu da orada, king_mixer.h.)
 *
 * Okuma BAYT BAYT: dosyadan gelen bir isaretciyi uint32'ye cevirip
 * dereference etmek hizalanmamis okuma demek (king oyle yapiyor), ve bu
 * eklenti Linux/ARM icin de derleniyor.
 *
 * BICIM: 16/24/32 bit PCM ve 32 bit float. WAVE_FORMAT_EXTENSIBLE (0xFFFE)
 * de cozuluyor -- gercek olculmus IR dosyalari cogunlukla oyle geliyor ve
 * onu reddetmek "dosya bozuk" gibi gorunurdu (king yalniz bicim 1'i kabul
 * ediyor, yani gercek bir IR koleksiyonunun yarisini reddeder). */
static bool tga_wav_ir(const char* ham, size_t boy, std::vector<short>& cik) {
	cik.clear();
	if (!ham || boy < 44) return false;
	const unsigned char* d = (const unsigned char*)ham;
	if (std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WAVE", 4) != 0) return false;
	int kanal = 0, bit = 0, bicim = 0;
	const unsigned char* pcm = nullptr;
	size_t pcm_bayt = 0;
	size_t pos = 12;
	while (pos + 8 <= boy) {
		const unsigned int cboy = tga_le32(d + pos + 4);
		if (std::memcmp(d + pos, "fmt ", 4) == 0) {
			if (pos + 8 + 16 > boy) return false;
			bicim = (int)tga_le16(d + pos + 8);
			kanal = (int)tga_le16(d + pos + 10);
			bit = (int)tga_le16(d + pos + 22);
			/* Uzantinin icindeki alt-bicim etiketi: fmt govdesinin 24.
			baytinda (GUID'in ilk iki bayti). */
			if (bicim == 0xFFFE && cboy >= 40 && pos + 8 + 26 <= boy) {
				bicim = (int)tga_le16(d + pos + 32);
			}
		} else if (std::memcmp(d + pos, "data", 4) == 0) {
			pcm = d + pos + 8;
			pcm_bayt = cboy;
			if (pos + 8 + pcm_bayt > boy) pcm_bayt = boy - pos - 8;
			break;
		}
		if (cboy == 0) break;
		pos += 8 + (size_t)cboy + (cboy & 1u);
	}
	if (!pcm || pcm_bayt == 0 || kanal <= 0) return false;
	if (bit == 16) {
		const size_t n = pcm_bayt / 2;
		cik.resize(n);
		for (size_t i = 0; i < n; i++) cik[i] = (short)tga_le16(pcm + i * 2);
	} else if (bit == 24) {
		const size_t n = pcm_bayt / 3;
		cik.resize(n);
		for (size_t i = 0; i < n; i++) {
			const int v = (int)pcm[i * 3] | ((int)pcm[i * 3 + 1] << 8)
				| ((int)(signed char)pcm[i * 3 + 2] << 16);
			cik[i] = (short)(v >> 8);
		}
	} else if (bit == 32 && bicim == 3) {
		const size_t n = pcm_bayt / 4;
		cik.resize(n);
		for (size_t i = 0; i < n; i++) {
			const unsigned int u = tga_le32(pcm + i * 4);
			float f = 0.0f;
			std::memcpy(&f, &u, 4);
			if (f > 1.0f) f = 1.0f;
			if (f < -1.0f) f = -1.0f;
			cik[i] = (short)(f * 32767.0f);
		}
	} else if (bit == 32) {
		const size_t n = pcm_bayt / 4;
		cik.resize(n);
		for (size_t i = 0; i < n; i++) cik[i] = (short)((int)tga_le32(pcm + i * 4) >> 16);
	} else {
		return false;
	}
	if (cik.empty()) return false;
	cik.insert(cik.begin(), (short)kanal);
	return true;
}

/* KAYDIRAN MIKSERLERIN DEFTERI. Bos oldugu surece tga_update'e bir vektor
kontrolu kadar: mikser sayisi degil KAYDIRAN mikser sayisi kadar is. Defterden
dusme uc yoldan oluyor -- kaydirma biter, set_volume onu iptal eder, ya da
mikser yok olur (yikici) -- cunku defter ham isaretci tutuyor. */
/* add_sound/remove_sound imzalari icin: govdeleri tga_oyun_api.h-de,
cunku tga_sound bu baslikdan SONRA tanimli. */
struct tga_sound;
struct tga_mixer;
/* Govdeleri tga_oyun_api.h'de (tga_sound oradan sonra tam tanimli). Uye
defterini tga_sound::set_mixer ve yikicisi tutuyor. */
static void tga_mikser_uye_ekle(tga_mixer* m, tga_sound* s);
static void tga_mikser_uye_sil(tga_mixer* m, tga_sound* s);
static void tga_mikser_kay_ekle(tga_mixer* m);
static void tga_mikser_kay_sil(tga_mixer* m);

struct tga_mixer {
	int ref = 1;
	HS_CHANNELGROUP* grup = nullptr;
	/* Which engine generation built `grup`. FMOD releases every group with
	the system, so after a restart the pointer dangles and releasing it would
	be worse than leaking it - the bus table keys on the same counter for the
	same reason (tga_dsp.h tga_bus_group). */
	unsigned int nesil = 0;
	int bus = TGA_BUS_WORLD;
	float volume_db = 0.0f;
	float pan = 0.0f;
	float pitch = 100.0f;
	/* Seviye kaydirmasi. YALNIZ seviye: king'in mikserinde pan ve perde
	kaydirmasi da var, ama mikserin pan'i bizde bir TUZAK tasiyor -- notr pan
	yazmak sesi 0.7071 yapiyor (dugmeleri_yaz'daki olcum), yani 0'a oturan bir
	pan kaydirmasi sessizce 3 dB goturur. Ihtiyac dogunca once o duzelecek. */
	tga_kaydirma vol_kay;

	/* GRUP EFEKTLERI: set_fx'in kendisi tga_fx.h'de, hedef olarak grup
	veriliyor. Ses tarafiyla AYNI kod -- kimlikler, indeksler, yerinde
	guncelleme bir kez yazili. */
	std::vector<tga_fx_kayit> fx;

	/* YANKI TEK SLOT: reverb VEYA convolution, ikisi birden degil.
	Efekt zincirinden AYRI, cunku set_fx("") butun zinciri temizliyor ve
	yankinin onunla gitmesi sozlesmeye aykiri olurdu: referans testi 12
	zinciri temizliyor, 11 yankiyi ayri yonetiyor. */
	HS_DSP* yanki = nullptr;
	bool yanki_sfx = false;
	/* FMOD'a verilen IR blob'u YASAMAYA DEVAM ETMELI. */
	std::vector<short> ir;

	/* IC ICE MIKSER. Doluysa bus'in YERINE geciyor: bu bilerek oyle, cunku
	cagiran acikca "bunu sunun altina bagla" demis oluyor. Bus yazmak tersine
	ic ice baglantiyi KALDIRIYOR (set_bus_ad), yoksa bus yazmak sessiz bir
	no-op olurdu. */
	tga_mixer* ust_mikser = nullptr;

	/* UYELER: bu mikserin icine yonlendirilmis sesler.
	 *
	 * Ses -> mikser yonu zaten vardi (tga_sound::mikser); bu ters yon
	 * set_position ve set_hrtf icin gerekli, cunku ikisi uyelerin KENDI kanal
	 * spatializer'ina yaziyor. Defteri tga_sound tutuyor (set_mixer ve
	 * yikici), ham isaretci oldugu icin ses yok olurken kendini dusurmek
	 * ZORUNDA -- kaydirma defterindeki ayni kural. */
	std::vector<tga_sound*> uyeler;

	/* MIKSERIN KONUM VE HRTF NIYETI. Sonradan katilan bir ses bunu DEVRALIYOR
	(set_mixer uyguluyor), cunku bir mikser handle'inin isi tam bu: radyo
	istasyonuna yeni parca girdiginde o da dogru yerden duyulmali. */
	bool konum_var = false;
	float k_lx = 0, k_ly = 0, k_lz = 0, k_sx = 0, k_sy = 0, k_sz = 0, k_rot = 0;
	bool hrtf_var = false;
	bool hrtf_deger = true;

	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }

	~tga_mixer() {
		/* Defter ham isaretci tutuyor: yok olan mikser kendini dusurmezse
		bir sonraki tga_update sarkan bir isaretciyi okur. */
		tga_mikser_kay_sil(this);
		/* Uye defteri de ham isaretci. Mikser yok olurken uyeler kalmis
		olamaz: ses mikseri add_ref ile tutuyor, yani son uye gidene kadar
		mikser yok olmaz. Defter yine de bosaltiliyor -- bir gun o sahiplik
		degisirse burasi sessizce sarkan isaretci tasimasin. */
		uyeler.clear();
		const bool taze = (g_tga_system && nesil == g_tga_generation);
		if (taze) {
			yanki_sil();
			tga_fx_birak(fx, tga_fx_grup_hedef(grup));
		} else {
			/* Motor gitti: tutamaclar sarkiyor, FMOD CAGRILMADAN defterden
			dusuruluyorlar (tga_sound::close ile ayni kural). */
			for (size_t i = 0; i < fx.size(); i++) {
				if (fx[i].dsp) tga_live_dsp_remove(fx[i].dsp);
			}
			fx.clear();
			if (yanki) tga_live_dsp_remove(yanki);
			yanki = nullptr;
			yanki_sfx = false;
			ir.clear();
		}
		if (taze && grup) HS_ChannelGroup_Release(grup);
		grup = nullptr;
	}

	void dugmeleri_yaz() {
		if (!grup) return;
		HS_ChannelGroup_SetVolume(grup, tga_mik_db_lin(volume_db));
		float p = pitch / 100.0f;
		if (p < 0.01f) p = 0.01f;
		HS_ChannelGroup_SetPitch(grup, p);
		/* !!! PAN 0 ISE DOKUNULMUYOR, VE BU OLCULDU !!! SetPan bir karistirma
		matrisi kuruyor ve FMOD'un pan yasasi stereo bir sinyali merkezde
		heriki kanaldan 1/sqrt(2) ile geciriyor: notr bir miksere girmek sesi
		0.7071 yapiyordu (t_mikser ilk kosumunda tam bu sayi okundu, -3 dB).
		Mikser hicbir sey istenmeden sessiz bir boru olmali, o yuzden pan
		yalniz GERCEKTEN istenince yaziliyor. Legacy de SetPan'i ancak
		set_pan cagrilinca yaziyordu (king_mixer.h:363), yani bu fark bir
		uyumsuzluk degil ayni davranis. */
		if (pan != 0.0f) {
			float pn = pan / 100.0f;
			if (pn < -1.0f) pn = -1.0f;
			if (pn > 1.0f) pn = 1.0f;
			HS_ChannelGroup_SetPan(grup, pn);
		}
	}

	void ebeveyne_bagla() {
		if (!grup) return;
		/* A group has one parent and AddGroup MOVES it, so this is also how a
		bus change re-routes an existing mixer. nullptr means the bus group
		could not be built; the mixer then stays where it is rather than being
		orphaned onto the master.

		IC ICE MIKSER BUS'IN YERINE GECIYOR. king burada FMOD'un MASTER
		grubuna baglaniyor (king_mixer.h:110 remove_mixer); bizde master'a
		baglamak bus agacinin DISINA dusmek demek, yani oyuncunun kaydiricisi,
		uykunun duck'i ve su suzgeci zincirden cikar -- tga_mikser'in
		set_bus_ad notu bu tuzagin kendisi. O yuzden ust mikser yoksa KENDI
		BUS'INA donuyor. */
		HS_CHANNELGROUP* ust = ust_mikser ? ust_mikser->grup_al() : tga_bus_group(bus);
		if (ust) HS_ChannelGroup_AddGroup(ust, grup, false, nullptr);
	}

	/* Built on first use rather than in the constructor: a script can create a
	mixer before the engine is initialised (the game declares them as globals),
	and a mixer that never carries a sound should not cost a group. */
	HS_CHANNELGROUP* grup_al() {
		/* !!! TEMBEL KURULUM BURADA, VE EKSIKLIGI OLCULDU !!! Motor hicbir
		yerde acikca kurulmuyor: ses tarafinda load/stream/push_memory ucu de
		ayni satiri tasiyor. Mikser tarafinda YOKTU, yani ilk isi bir mikser
		islemi olan bir script'te her sey sessizce false donuyordu --
		set_convolution, set_reverb, set_fx, slide_volume. Olculdu: taze bir
		mikserde set_convolution iki kez false donuyor, araya bir ses calmak
		(ki o motoru kuruyor) girince true donuyor. Oyun mikserleri KURESEL
		olarak tanimladigi icin tam bu durumda. */
		if (!g_tga_system && !tga_engine_init()) return nullptr;
		if (!g_tga_system) return nullptr;
		if (grup && nesil != g_tga_generation) {
			/* Motor yeniden kuruldu: grup ve uzerindeki butun DSP'ler
			sarkiyor. FMOD cagrilmadan defterden dusuruluyorlar, yoksa
			kapanistaki yoklama olu bir isaretciyi okur. */
			for (size_t i = 0; i < fx.size(); i++) {
				if (fx[i].dsp) tga_live_dsp_remove(fx[i].dsp);
			}
			fx.clear();
			if (yanki) tga_live_dsp_remove(yanki);
			yanki = nullptr;
			yanki_sfx = false;
			ir.clear();
			grup = nullptr;
		}
		if (grup) return grup;
		if (HS_System_CreateChannelGroup(g_tga_system, "tg_audio mixer", &grup) != HS_OK) {
			grup = nullptr;
			return nullptr;
		}
		nesil = g_tga_generation;
		ebeveyne_bagla();
		dugmeleri_yaz();
		return grup;
	}

	void set_volume(float v) {
		/* ELLE YAZILAN DEGER KAYDIRMAYI KAZANIR (king ile ayni): yoksa
		kaydirma bir sonraki adimda yazilani ezer ve "yazdim ama olmadi"
		halini uretir. */
		vol_kay.iptal();
		tga_mikser_kay_sil(this);
		if (v < -100.0f) v = -100.0f;
		/* The upper clamp is legacy's and it is not cosmetic: this game hands
		the same number to a percent API and to a dB one, and without the clamp
		a stray 100 asks for 10^(100/20) = 100000x. It happened once and the
		menu sounds exploded (tga_sound.h set_volume carries the same note). */
		if (v > 0.0f) v = 0.0f;
		volume_db = v;
		if (grup) HS_ChannelGroup_SetVolume(grup, tga_mik_db_lin(volume_db));
	}
	/* Kaydirma varken ARA DEGERI donduruyor: hedefi dondurmek "kaydirma
	bitti mi" sorusunu okunan degerden cevaplanamaz yapardi. Once ilerletiyor,
	cunku kaydirmayi soran ilerletmezse bayrak hic dusmez. */
	float get_volume() {
		kaydirma_ilerlet();
		return volume_db;
	}

	/* ADIM: kaydirmayi simdiki DSP saatine getirip gruba yaziyor. Donus
	degeri "hala kaydiriyor" -- defter bununla temizleniyor. */
	bool kaydirma_ilerlet() {
		if (!vol_kay.aktif) return false;
		if (!grup || nesil != g_tga_generation || !g_tga_system) {
			vol_kay.iptal();
			return false;
		}
		volume_db = (float)vol_kay.ilerlet();
		HS_ChannelGroup_SetVolume(grup, tga_mik_db_lin(volume_db));
		return vol_kay.aktif;
	}

	/* GRUP SART (king: king_mixer.h:318 "if (!group) return false"). Bizde
	grup tembel kuruluyor, o yuzden once kurulmaya CALISILIYOR: motor yoksa
	istek reddediliyor, sessizce yutulmuyor. */
	bool slide_volume(float hedef, unsigned int ms) {
		if (!grup_al()) return false;
		if (hedef < -100.0f) hedef = -100.0f;
		if (hedef > 0.0f) hedef = 0.0f;
		vol_kay.basla(volume_db, hedef, ms);
		tga_mikser_kay_ekle(this);
		return true;
	}

	bool volume_sliding() {
		kaydirma_ilerlet();
		return vol_kay.aktif;
	}

	void set_pan(float v) {
		if (v < -100.0f) v = -100.0f;
		if (v > 100.0f) v = 100.0f;
		pan = v;
		if (grup) HS_ChannelGroup_SetPan(grup, pan / 100.0f);
	}
	float get_pan() const { return pan; }

	void set_pitch(float v) {
		if (v < 1.0f) v = 1.0f;
		if (v > 10000.0f) v = 10000.0f;
		pitch = v;
		if (grup) HS_ChannelGroup_SetPitch(grup, pitch / 100.0f);
	}
	float get_pitch() const { return pitch; }

	/* An unknown name is REFUSED and the mixer stays where it was. Silently
	moving it to the master would put every sound in it outside the water
	filter and the duck - the failure would be a typo and the symptom would be
	"the diving sounds dry sometimes", which is unfindable by ear. The bus
	table refuses unknown names for the same reason. */
	bool set_bus_ad(const std::string& ad) {
		const int i = tga_bus_bul(ad);
		if (i < 0) return false;
		if (i == bus && !ust_mikser) return true;
		bus = i;
		/* Bus yazmak ic ice baglantiyi KALDIRIYOR: aksi halde bir mikserin
		bus'ini degistirmek sessiz bir no-op olurdu (ust mikser zinciri
		bus'in yerine geciyor) ve "yazdim ama olmadi" halini uretirdi. */
		ust_mikser = nullptr;
		if (grup) ebeveyne_bagla();
		/* Every sound under this mixer moved: their reflections follow
		(tga_sim.h). */
		tga_yol_degisti();
		return true;
	}
	std::string get_bus_ad() const {
		if (bus < 0 || bus >= TGA_BUS_SAYI) return std::string();
		return std::string(g_tga_bus[bus].ad);
	}

	/* ARTIK SAPLAMA DEGIL: grup efektleri. Butun mantik tga_fx.h'de ve hedef
	olarak grup veriliyor, yani ses tarafiyla ayni kod kosuyor. */
	int set_fx(const std::string& spec, int idx) {
		HS_CHANNELGROUP* g = grup_al();
		if (!g) return -1;
		return tga_fx_set(fx, tga_fx_grup_hedef(g), spec, idx);
	}

	/* IC ICE MIKSER: bu mikseri bir baskasinin altina baglar.
	nullptr verilince kendi bus'ina doner.

	DONGU KONTROLU SART: A'yi B'nin, B'yi A'nin altina baglamak FMOD'un
	grafiginde bir cevrim yaratir ve mikser ipliginde sonsuz dongu demektir.
	Aday zincirinin yukarisinda kendimizi goruyorsak istek reddediliyor. */
	bool dongu_olur(tga_mixer* aday) const {
		for (tga_mixer* m = aday; m; m = m->ust_mikser) {
			if (m == this) return true;
		}
		return false;
	}
	bool set_mixer(tga_mixer* ust) {
		if (!grup_al()) return false;
		if (ust == this) return false;
		if (ust && dongu_olur(ust)) return false;
		if (ust && !ust->grup_al()) return false;
		ust_mikser = ust;
		ebeveyne_bagla();
		tga_yol_degisti();
		return true;
	}
	/* Ebeveyn tarafindan: cocugu bu mikserin altina al / altindan cikar.
	Cikarmak cocugu KENDI BUS'INA donduruyor, FMOD master'a degil. */
	bool add_mixer(tga_mixer* cocuk) {
		if (!cocuk || cocuk == this) return false;
		return cocuk->set_mixer(this);
	}
	bool remove_mixer(tga_mixer* cocuk) {
		if (!cocuk || cocuk->ust_mikser != this) return false;
		cocuk->ust_mikser = nullptr;
		cocuk->ebeveyne_bagla();
		tga_yol_degisti();
		return true;
	}

	/* Govdeleri tga_oyun_api.h'de: tga_sound bu baslikdan SONRA tanimli.
	CANLI KANAL uzerinde cikisiyorlar, yani ses caliyor olmali -- calmayan
	bir ses icin sound.set_mixer var (king ile ayni ayrim, referans testi
	11 ikisini de olcuyor). */
	bool add_sound(tga_sound* s);
	bool remove_sound(tga_sound* s);

	void yanki_sil() {
		if (yanki) {
			if (grup) HS_ChannelGroup_RemoveDSP(grup, yanki);
			tga_live_dsp_remove(yanki);
			HS_DSP_Release(yanki);
			yanki = nullptr;
		}
		yanki_sfx = false;
		ir.clear();
	}
	void remove_reverb() { yanki_sil(); }

	/* ALGORITMIK YANKI, 13 parametre.
	 *
	 * PARAMETRE SIRASI IKI AYRI SEY: bu fonksiyonun ARGUMAN sirasi king'in
	 * (decay, wet, dry, ...) cunku cagiran o imzaya yaziyor; FMOD'un
	 * PARAMETRE sirasi ise baska ve o tga_fx.h'de yazili. Ikisini burada
	 * birbirine ceviriyoruz ve cevirme ISI belirtim dizgesi uzerinden
	 * yapiliyor: boylece SFXREVERB parametre sirasi butun motorda TEK yerde
	 * kaliyor (reverb fx tipi) -- ikinci bir kopya bir gun sessizce ayrisirdi.
	 *
	 * ZATEN TAKILI BIR SFXREVERB VARSA YALNIZ PARAMETRE GUNCELLENIYOR: oyun
	 * bunu oyuncu bolgede durdugu surece her karede cagiriyor ve DSP'yi her
	 * karede kurup sokmek canli mikser grafigini saniyede ~50 kez
	 * degistirmek demek -- citirti, ve yanki kuyrugunun olumu.
	 *
	 * GRAFIGE PARAMETRELERDEN SONRA KATILIYOR: taze bir SFXREVERB kendi
	 * (yuksek) varsayilanlariyla birkac blok kosar ve bolgeye girerken bir
	 * patlama olarak duyulur. */
	bool set_reverb(float decay, float wet, float dry, float diffusion, float density,
		float early_delay, float late_delay, float hf_ref, float hf_ratio,
		float lsf, float lsg, float hcut, float elm) {
		/* Classic call: rich parameters return to neutral, so a
		   previous rich zone never leaks into a classic one. */
		return set_reverb_rich(decay, wet, dry, diffusion, density,
			early_delay, late_delay, hf_ref, hf_ratio, lsf, lsg,
			hcut, elm, 100.0f, 0.0f, 0.0f, 0.0f, 100.0f, 0.0f,
			0.0f, 0.0f, 100.0f, 50.0f);
	}
	bool set_reverb_rich(float decay, float wet, float dry, float diffusion, float density,
		float early_delay, float late_delay, float hf_ref, float hf_ratio,
		float lsf, float lsg, float hcut, float elm,
		float room_size, float predelay, float early_level, float late_level,
		float low_decay_ratio, float air_absorption,
		float modulation_rate, float modulation_depth,
		float stereo_width, float wall_absorption) {
		HS_CHANNELGROUP* g = grup_al();
		if (!g) return false;
		char tmp[1024];
		std::snprintf(tmp, sizeof(tmp),
			"reverb:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g:%.6g",
			decay, early_delay, late_delay, hf_ref, hf_ratio, diffusion, density,
			lsf, lsg, hcut, elm, wet, dry,
			room_size, predelay, early_level, late_level,
			low_decay_ratio, air_absorption, modulation_rate,
			modulation_depth, stereo_width, wall_absorption);
		std::vector<std::string> a = tga_fx_bol(std::string(tmp));
		const bool taze = (!yanki || !yanki_sfx);
		if (taze) {
			yanki_sil();
			if (HS_System_CreateDSPByType(g_tga_system, HS_DSP_TYPE_SFXREVERB, &yanki) != HS_OK) {
				yanki = nullptr;
				return false;
			}
			yanki_sfx = true;
		}
		tga_fx_param_uygula(yanki, "reverb", a, 0);
		if (taze) {
			if (HS_ChannelGroup_AddDSP(g, HS_CHANNELCONTROL_DSP_TAIL, yanki) != HS_OK) {
				HS_DSP_Release(yanki);
				yanki = nullptr;
				yanki_sfx = false;
				return false;
			}
			tga_live_dsp_add_grup(yanki, g);
		}
		return true;
	}

	/* ONAYARLAR. Sayilar king'den ALINDI bilerek: bunlar dogruluk degil
	ZEVK, ve king'e karsi yazilmis bir oyun ayni odayi duymali. */
	bool set_reverb_preset(const std::string& ad, float wet, float dry) {
		if (ad == "room")       return set_reverb(400,  wet, dry, 80,  60,  5,  10, 5000, 50, 250,   0, 8000, 60);
		if (ad == "hall")       return set_reverb(2500, wet, dry, 100, 100, 10, 30, 5000, 60, 250,   0, 6000, 50);
		if (ad == "cave")       return set_reverb(4000, wet, dry, 60,  80,  15, 50, 3000, 40, 200,   0, 4000, 40);
		if (ad == "bathroom")   return set_reverb(1200, wet, dry, 90,  90,  3,  8,  6000, 70, 300,   0, 9000, 70);
		if (ad == "arena")      return set_reverb(5000, wet, dry, 100, 100, 20, 60, 4000, 50, 200,   0, 5000, 30);
		if (ad == "hangar")     return set_reverb(8000, wet, dry, 80,  100, 25, 80, 3000, 30, 150,   0, 3500, 25);
		if (ad == "forest")     return set_reverb(1500, wet, dry, 40,  30,  50, 80, 2000, 20, 150, -10, 3000, 80);
		if (ad == "tunnel")     return set_reverb(3000, wet, dry, 50,  70,  10, 40, 4000, 45, 250,   0, 5000, 45);
		if (ad == "underwater") return set_reverb(2000, wet, dry, 70,  90,  5,  15, 1500, 80, 100,   0, 2000, 50);
		/* Rich presets: the extra parameters are part of the room,
		   not decoration (cathedral is a bigger, more reflective
		   space with a longer low tail; studio is small and dry). */
		if (ad == "cathedral") return set_reverb_rich(6500, wet, dry, 95, 100, 35, 80, 4000, 55, 180, 3, 5500, 35, 260, 45, -3, 4, 135, 35, 0.12f, 18, 150, 25);
		if (ad == "wooden_room") return set_reverb_rich(900, wet, dry, 75, 70, 8, 18, 4500, 45, 220, 2, 6500, 65, 70, 5, 2, -2, 80, 15, 0, 0, 90, 65);
		if (ad == "marble_hall") return set_reverb_rich(3200, wet, dry, 90, 95, 18, 45, 6500, 70, 200, 0, 9000, 45, 170, 20, 3, 2, 110, 10, 0.08f, 10, 130, 15);
		if (ad == "small_studio") return set_reverb_rich(650, wet, dry, 85, 80, 4, 8, 5500, 40, 250, -2, 7000, 70, 45, 2, -2, -4, 65, 45, 0, 0, 80, 85);
		/* Bilinmeyen ad REDDEDILIYOR ve yanki OLDUGU GIBI KALIYOR: sessizce
		bir sey secmek ya da yankiyi kaldirmak, yazim hatasini "oda yanlis
		duyuluyor" diye kulakla aranan bir kusura cevirirdi. */
		return false;
	}

	/* DURTU YANITIYLA YANKI (convolution). Algoritmik yankiyla AYNI SLOT:
	ikisi birden takili olamaz (king de oyle). CPU'su algoritmik yankidan
	belirgin pahali ve maliyet IR'in boyuyla buyuyor -- sinir koymadim,
	cunku IR'i secen cagiran ve FMOD onu kendi parcaliyor; ama bu bir
	OLCULMEMIS sinir. */
	bool yanki_ir_kur(float wet, float dry, bool linked) {
		HS_CHANNELGROUP* g = grup_al();
		if (!g || ir.empty()) return false;
		yanki_sil_ir_koru();
		if (HS_System_CreateDSPByType(g_tga_system, HS_DSP_TYPE_CONVOLUTIONREVERB, &yanki) != HS_OK) {
			yanki = nullptr;
			return false;
		}
		if (HS_DSP_SetParameterData(yanki, HS_DSP_CONVOLUTION_REVERB_PARAM_IR,
			ir.data(), (unsigned int)(ir.size() * sizeof(short))) != HS_OK) {
			HS_DSP_Release(yanki);
			yanki = nullptr;
			return false;
		}
		HS_DSP_SetParameterFloat(yanki, HS_DSP_CONVOLUTION_REVERB_PARAM_WET, wet);
		HS_DSP_SetParameterFloat(yanki, HS_DSP_CONVOLUTION_REVERB_PARAM_DRY, dry);
		HS_DSP_SetParameterBool(yanki, HS_DSP_CONVOLUTION_REVERB_PARAM_LINKED, linked);
		if (HS_ChannelGroup_AddDSP(g, HS_CHANNELCONTROL_DSP_TAIL, yanki) != HS_OK) {
			HS_DSP_Release(yanki);
			yanki = nullptr;
			return false;
		}
		tga_live_dsp_add_grup(yanki, g);
		return true;
	}
	/* yanki_sil IR'i de temizliyor; burada IR az once dolduruldu, o yuzden
	yalniz DSP sokuluyor. */
	void yanki_sil_ir_koru() {
		if (yanki) {
			if (grup) HS_ChannelGroup_RemoveDSP(grup, yanki);
			tga_live_dsp_remove(yanki);
			HS_DSP_Release(yanki);
			yanki = nullptr;
		}
		yanki_sfx = false;
	}

	bool set_convolution(const std::string& dosya, float wet, float dry, bool linked) {
		if (!grup_al()) return false;
		std::FILE* f = std::fopen(dosya.c_str(), "rb");
		if (!f) return false;
		std::fseek(f, 0, SEEK_END);
		const long boy = std::ftell(f);
		std::fseek(f, 0, SEEK_SET);
		if (boy <= 0) { std::fclose(f); return false; }
		std::string ham((size_t)boy, '\0');
		const size_t okunan = std::fread(&ham[0], 1, (size_t)boy, f);
		std::fclose(f);
		if (okunan != (size_t)boy) return false;
		std::vector<short> yeni_ir;
		if (!tga_wav_ir(ham.data(), ham.size(), yeni_ir)) return false;
		ir.swap(yeni_ir);
		return yanki_ir_kur(wet, dry, linked);
	}

	/* PAKETTEN: oyunun sesleri sifreli bir pakette duruyor, yani oyun ici
	bir convolution ancak bu yoldan mumkun. tga_pack_base::oku cozmeyi de
	yapiyor, bu yuzden iki paket tipinin ikisi de buraya gelebiliyor. */
	bool set_convolution_pack(const std::string& ad, tga_pack_base* paket,
		float wet, float dry, bool linked) {
		if (!paket || !grup_al()) return false;
		std::vector<char> ham;
		if (!paket->oku(ad, ham) || ham.empty()) return false;
		std::vector<short> yeni_ir;
		if (!tga_wav_ir(ham.data(), ham.size(), yeni_ir)) return false;
		ir.swap(yeni_ir);
		return yanki_ir_kur(wet, dry, linked);
	}
	/* ARTIK SAPLAMA DEGIL, AMA KING'IN YOLUYLA DEGIL.
	 *
	 * Bu dosyanin basligindaki gerekce duruyor: grup uzerinde IKINCI bir
	 * spatializer, ayni is icin ikinci mekanizma demek ve bu projenin en
	 * pahali hata sinifi (per-ses HRTF'in pan yasasiyla kavgasi, motor-yerel
	 * ile dunya duvar koordinatlari). O yuzden mikser kendi HRTF DSP'sini
	 * TASIMIYOR; konumu ve HRTF anahtarini UYELERININ kendi kanal
	 * spatializer'ina yayiyor. Mekanizma bir tane kaliyor.
	 *
	 * AKUSTIK OLARAK BIREBIR AYNI: binaural suzgec DOGRUSAL, yani once
	 * toplayip suzmek ile once suzup toplamak ayni sonucu verir. Degisen tek
	 * sey maliyet -- king'in grup gecisi N ses icin BIR HRTF pasosu, bizde N
	 * paso. Mikserler elle tutulur sayida ses tasiyor (bir radyo istasyonu,
	 * bir konusmacinin sesi), o yuzden bu takas kabul edildi; bir gun bir
	 * mikser onlarca ses tasirsa grup pasosunu OLCMEK gerekir.
	 *
	 * USTUNE KING'IN YAPAMADIGI BIR SEY: king'de bir uye ayrica kendi basina
	 * set_position cagirirsa grup pasosu ve kanal pasosu UST USTE biniyor,
	 * yani ses iki kez spatialize oluyor. Burada oyle bir durum yok; kural
	 * basit: SON YAZAN KAZANIR.
	 *
	 * Govdeler tga_oyun_api.h'de, cunku ikisi de tga_sound'un icine yaziyor
	 * ve o tip bu baslikdan sonra tanimli. */
	void set_hrtf(bool acik = true);
	bool set_position(float lx, float ly, float lz,
		float sx, float sy, float sz, float rotation = 0.0f);
};

static std::vector<tga_mixer*> g_tga_kay_mikserler;

static void tga_mikser_kay_ekle(tga_mixer* m) {
	if (!m) return;
	for (size_t i = 0; i < g_tga_kay_mikserler.size(); i++) {
		if (g_tga_kay_mikserler[i] == m) return;
	}
	g_tga_kay_mikserler.push_back(m);
}

static void tga_mikser_kay_sil(tga_mixer* m) {
	for (size_t i = 0; i < g_tga_kay_mikserler.size(); i++) {
		if (g_tga_kay_mikserler[i] == m) {
			g_tga_kay_mikserler.erase(g_tga_kay_mikserler.begin() + i);
			return;
		}
	}
}

static void tga_mikser_kaydirma_update() {
	for (size_t i = 0; i < g_tga_kay_mikserler.size(); ) {
		if (g_tga_kay_mikserler[i]->kaydirma_ilerlet()) i++;
		else g_tga_kay_mikserler.erase(g_tga_kay_mikserler.begin() + i);
	}
}

static tga_mixer* tga_mixer_factory() { return new tga_mixer(); }

/* Script property adapters: `m.bus = "ambience"` has to be a void setter to be
a property, so the refusal is read back from the property rather than returned.
t_mikser measures both halves - that the new bus's gain arrives and that the
old one's no longer does. */
static void tga_mixer_set_bus(tga_mixer* m, const std::string& ad) {
	if (m) m->set_bus_ad(ad);
}
static std::string tga_mixer_get_bus(tga_mixer* m) {
	return m ? m->get_bus_ad() : std::string();
}
