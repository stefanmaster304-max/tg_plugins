#pragma once

/* MIKROFON YAKALAMA: ses sohbetinin ILK halkasi.
 *
 * Zincir: BURASI -> opus_encode -> ag (kanal 8) -> opus_decode ->
 * sound.push_memory -> konumsal calma. Oteki halkalar tga_opus.h ve
 * tga_push.h icinde; hepsi saplamaydi ve oyun bu yuzden SESSIZCE
 * calismiyordu: V tusuna basinca mike_on.ogg caliyor ve "voice transmitting"
 * deniyor (mainloop.nvgt:726) ama hicbir sey yakalanmiyordu.
 *
 * FMOD'un kayit yolu: donguye alinmis bir kullanici sesi yaratilir ve
 * FMOD_System_RecordStart ona yazar. Oyun get_data'yi her karede cagiriyor
 * (netloop.nvgt:14), yani burada yapilacak sey "en son okudugum yerden
 * BURAYA kadar ne yazildi" sorusunu cevaplamak.
 *
 * !!! BOS DIZGE, SIFIR DOLU TAMPON DEGIL !!! Saplamanin kendi notu da boyle
 * diyordu ve dogru: ag katmani eline ne gecerse gonderiyor, sifirlardan olusan
 * makul gorunumlu bir tampon vermek "calisiyor gibi gorunup kimsenin
 * duymadigi" bir sistem yapardi. Yeni veri yoksa bos donuyor.
 *
 * TAMPON BIR SANIYE, oyunun buffer_length'inden bagimsiz: oyun 0.1 sn yaziyor
 * ama bir kare gecikirse (ag, disk, GC) o kadarlik tampon tasar ve en eski
 * konusma kaybolur. Bir saniye, 50 karelik bir sicramayi bile tasir ve
 * bellekte 96 KB tutar. buffer_length yine saklaniyor: oyun onu okuyup
 * yaziyor, ve davranisi degistirmedigi yerde bir degeri unutmak "ayar
 * calismiyor" raporunun kaynagi olur.
 *
 * KAZANC (gain) YAKALANAN ORNEGE UYGULANIYOR, volume ise yalniz mikrofon
 * TESTININ (play_back) seviyesi: oyun ikisini ayri ayri yaziyor
 * (microphone_volume -> gain, ve test dinlemesi icin volume), o yuzden
 * burada da ayri duruyorlar. */

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* Donguye alinan kayit tamponunun uzunlugu. Saniye. */
static const double TGA_MIK_TAMPON_SN = 1.0;

struct tga_microphone {
	int ref = 1;
	/* -1 = SISTEM VARSAYILANI, ve varsayilan deger bu.
	 *
	 * Eskiden 0 idi, yani "ilk surucu" ile "varsayilan" ayrilamiyordu ve
	 * kuresel secim (sound_input_device) hicbir ise yaramiyordu. Simdi:
	 * device < 0 ise kuresel secim kullaniliyor, o da gecersizse 0'a
	 * dusuluyor. Acikca cihaz verilmis bir mikrofon kuresel secimi IZLEMEZ --
	 * cagiran acik bir sey soyledi.
	 *
	 * Deger KIRPILMIYOR, yalnizca cozuluyor: eskiden start() sinir disi bir
	 * indeksi 0'a YAZIYORDU, yani okunan deger cagiranin niyetini degil o
	 * anki makinenin cihaz sayisini anlatiyordu. */
	int device = -1;
	/* start() aninda cozulen gercek surucu. Kayit boyunca SABIT: kuresel
	secim degisse bile durdurma ve konum sorgulari ayni surucuye gitmeli. */
	int aktif_cihaz = -1;
	float volume = 1.0f;
	int sample_rate = 48000;
	int channels = 1;
	float buffer_length = 0.1f;
	float gain = 1.0f;

	FMOD_SOUND* kayit = nullptr;
	FMOD_CHANNEL* dinleme = nullptr;
	unsigned int son_poz = 0;      /* ornek cinsinden, kanal basina */
	unsigned int tampon_ornek = 0; /* kanal basina ornek sayisi */
	bool kaydediyor = false;
	unsigned int nesil = 0;

	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }
	~tga_microphone() { kapat(); }

	bool olu() const { return kayit && nesil != g_tga_generation; }

	void kapat() {
		if (olu()) { kayit = nullptr; dinleme = nullptr; kaydediyor = false; return; }
		if (g_tga_system) {
			if (kaydediyor) FMOD_System_RecordStop(g_tga_system, aktif_cihaz);
			if (dinleme) { FMOD_Channel_Stop(dinleme); dinleme = nullptr; }
			if (kayit) { FMOD_Sound_Release(kayit); kayit = nullptr; }
		}
		kayit = nullptr;
		dinleme = nullptr;
		kaydediyor = false;
		son_poz = 0;
	}

	bool start() {
		if (!g_tga_system && !tga_engine_init()) return false;
		if (olu()) kapat();
		if (kaydediyor) return true;
		if (sample_rate <= 0) sample_rate = 48000;
		if (channels < 1) channels = 1;
		if (channels > 2) channels = 2;
		/* Cihaz yoksa baslatmak anlamsiz, ve FMOD'un hatasini beklemek yerine
		burada reddetmek cagirana dogru cevabi veriyor. */
		int cihaz_sayisi = 0;
		if (FMOD_System_GetRecordNumDrivers(g_tga_system, &cihaz_sayisi, nullptr) != FMOD_OK
			|| cihaz_sayisi <= 0) return false;
		aktif_cihaz = cihaz_coz(cihaz_sayisi);
		if (aktif_cihaz < 0) return false;
		/* TAMPON BOYU: en az bir saniye, ama buffer_length daha buyukse O.
		Oyun 0.1 yaziyor ve o deger KUCUK oldugu icin bir saniyeye
		yukseltiliyor: bir kare gecikirse (ag, disk) 0.1 saniyelik tampon
		tasar ve en eski konusma kaybolur. Daha uzun isteyen buyutuyor --
		ve save() tam bu tamponu yaziyor, yani 'ne kadarini kaydedeyim'
		sorusunun cevabi da ayni knob. */
		double sn = (double)buffer_length > TGA_MIK_TAMPON_SN
			? (double)buffer_length : TGA_MIK_TAMPON_SN;
		if (sn > 300.0) sn = 300.0;
		tampon_ornek = (unsigned int)((double)sample_rate * sn);
		FMOD_CREATESOUNDEXINFO ex{};
		ex.cbsize = sizeof(ex);
		ex.numchannels = channels;
		ex.defaultfrequency = sample_rate;
		ex.format = FMOD_SOUND_FORMAT_PCM16;
		ex.length = tampon_ornek * (unsigned int)channels * 2u;
		FMOD_SOUND* s = nullptr;
		if (FMOD_System_CreateSound(g_tga_system, nullptr,
			FMOD_OPENUSER | FMOD_LOOP_NORMAL | FMOD_2D, &ex, &s) != FMOD_OK || !s) {
			return false;
		}
		if (FMOD_System_RecordStart(g_tga_system, aktif_cihaz, s, 1) != FMOD_OK) {
			FMOD_Sound_Release(s);
			return false;
		}
		kayit = s;
		nesil = g_tga_generation;
		son_poz = 0;
		kaydediyor = true;
		return true;
	}

	bool stop() {
		if (!kaydediyor) return false;
		kapat();
		return true;
	}

	bool active() const {
		if (!kaydediyor || olu() || !g_tga_system) return false;
		FMOD_BOOL k = 0;
		if (FMOD_System_IsRecording(g_tga_system, aktif_cihaz, &k) != FMOD_OK) return false;
		return k != 0;
	}
	bool is_recording() const { return active(); }

	/* EN SON OKUNAN YERDEN YAZMA BASINA KADAR. Halka tastiysa iki parca
	halinde kilitlenip birlestiriliyor -- FMOD'un Lock'u tam bunun icin iki
	isaretci donduruyor. */
	std::string data() {
		if (!active() || !kayit || !tampon_ornek) return std::string();
		unsigned int poz = 0;
		if (FMOD_System_GetRecordPosition(g_tga_system, aktif_cihaz, &poz) != FMOD_OK) return std::string();
		if (poz >= tampon_ornek) poz %= tampon_ornek;
		unsigned int yeni = (poz >= son_poz) ? (poz - son_poz) : (tampon_ornek - son_poz + poz);
		if (!yeni) return std::string();
		const unsigned int bayt_ornek = 2u * (unsigned int)channels;
		void* p1 = nullptr;
		void* p2 = nullptr;
		unsigned int l1 = 0, l2 = 0;
		if (FMOD_Sound_Lock(kayit, son_poz * bayt_ornek, yeni * bayt_ornek,
			&p1, &p2, &l1, &l2) != FMOD_OK) return std::string();
		std::string cikti;
		cikti.reserve((size_t)l1 + (size_t)l2);
		if (p1 && l1) cikti.append((const char*)p1, l1);
		if (p2 && l2) cikti.append((const char*)p2, l2);
		FMOD_Sound_Unlock(kayit, p1, p2, l1, l2);
		son_poz = (son_poz + yeni) % tampon_ornek;
		if (gain != 1.0f && cikti.size() >= 2) {
			short* o = (short*)&cikti[0];
			const size_t n = cikti.size() / 2;
			for (size_t i = 0; i < n; i++) {
				int v = (int)((float)o[i] * gain);
				if (v > 32767) v = 32767;
				if (v < -32768) v = -32768;
				o[i] = (short)v;
			}
		}
		return cikti;
	}

	/* MIKROFON TESTI: oyun bunu seceneklerde "kendi sesini duy" icin
	cagiriyor (options.nvgt:142). Kayit tamponu donguye alinmis, yani onu
	calmak yazilani gecikmeyle duyurur -- testin istedigi tam bu. ui bus'inda
	caliyor: su altinda boguklasmasi veya uykuda kisilmasi anlamsiz olurdu. */
	bool play_back() { return play_back_bus(TGA_BUS_UI); }
	bool play_back_mixer(tga_mixer* m) {
		if (!m) return play_back();
		if (!start_gerekli()) return false;
		stop_playback();
		FMOD_CHANNELGROUP* g = m->grup_al();
		if (FMOD_System_PlaySound(g_tga_system, kayit, g, 0, &dinleme) != FMOD_OK) {
			dinleme = nullptr;
			return false;
		}
		tga_kanal_matris_sifirla(dinleme, kayit_kanal_sayisi());
		FMOD_Channel_SetVolume(dinleme, volume);
		return true;
	}
	bool play_back_bus(int bus) {
		if (!start_gerekli()) return false;
		stop_playback();
		if (FMOD_System_PlaySound(g_tga_system, kayit, tga_bus_group(bus), 0, &dinleme) != FMOD_OK) {
			dinleme = nullptr;
			return false;
		}
		tga_kanal_matris_sifirla(dinleme, kayit_kanal_sayisi());
		FMOD_Channel_SetVolume(dinleme, volume);
		return true;
	}

	/* The recording's channel count, for the shape of the matrix reset above.
	A microphone channel is pooled like any other, so it can inherit a pan
	matrix from a sound that ended - and nothing on this path would ever
	remove it, because this path never writes a matrix of its own. */
	int kayit_kanal_sayisi() const {
		if (!kayit) return 1;
		int ks = 0;
		if (FMOD_Sound_GetFormat(kayit, nullptr, nullptr, &ks, nullptr) == FMOD_OK
			&& ks > 0)
			return ks;
		return 1;
	}
	void stop_playback() {
		if (dinleme) {
			FMOD_Channel_Stop(dinleme);
			dinleme = nullptr;
		}
	}
	bool start_gerekli() {
		if (!kaydediyor && !start()) return false;
		return kayit != nullptr;
	}

	/* TAMPONU 16 BIT WAV OLARAK DISKE YAZAR.

	NE KADARINI: tamponun tamami, yani buffer_length kadar (en az bir
	saniye, bkz. start). Bu, 'ne kaydedeyim' sorusuna yeni bir knob
	uydurmaktan iyi: isteyen buffer_length'i 30 yazip otuz saniye
	kaydediyor, ses sohbeti ise varsayilanda kalip 96 KB tutuyor.

	SIRA KRONOLOJIK: tampon halka, yani en eski ornek SU ANKI yazma
	konumunda basliyor. Dosyaya bastan yazmak sesi ortasindan kesip
	basina eklerdi -- duyulur ve 'kayit bozuk' diye geri donerdi.

	Kayit yokken false: yazilacak bir sey olmadiginda bos bir WAV
	uretmek, cagirana basarili olmus gibi gorunurdu. */
	bool save(const std::string& yol) {
		if (!active() || !kayit || !tampon_ornek || yol.empty()) return false;
		unsigned int poz = 0;
		if (FMOD_System_GetRecordPosition(g_tga_system, aktif_cihaz, &poz) != FMOD_OK) return false;
		if (poz >= tampon_ornek) poz %= tampon_ornek;
		const unsigned int bayt_ornek = 2u * (unsigned int)channels;
		void* p1 = nullptr;
		void* p2 = nullptr;
		unsigned int l1 = 0, l2 = 0;
		/* Yazma konumundan basliyoruz: ilk parca eski kuyruk, ikinci parca
		halkanin basi. FMOD'un Lock'u tam bunun icin iki isaretci veriyor. */
		if (FMOD_Sound_Lock(kayit, poz * bayt_ornek,
			(tampon_ornek - poz) * bayt_ornek, &p1, &p2, &l1, &l2) != FMOD_OK) return false;
		std::string veri;
		veri.reserve((size_t)tampon_ornek * bayt_ornek);
		if (p1 && l1) veri.append((const char*)p1, l1);
		if (p2 && l2) veri.append((const char*)p2, l2);
		FMOD_Sound_Unlock(kayit, p1, p2, l1, l2);
		if (poz > 0) {
			void* q1 = nullptr;
			void* q2 = nullptr;
			unsigned int m1 = 0, m2 = 0;
			if (FMOD_Sound_Lock(kayit, 0, poz * bayt_ornek, &q1, &q2, &m1, &m2) == FMOD_OK) {
				if (q1 && m1) veri.append((const char*)q1, m1);
				if (q2 && m2) veri.append((const char*)q2, m2);
				FMOD_Sound_Unlock(kayit, q1, q2, m1, m2);
			}
		}
		if (veri.empty()) return false;
		std::FILE* f = std::fopen(yol.c_str(), "wb");
		if (!f) return false;
		const unsigned int blok = (unsigned int)channels * 2u;
		const unsigned int veri_boy = (unsigned int)veri.size();
		unsigned char h[44];
		std::memcpy(h + 0, "RIFF", 4);
		const unsigned int riff = 36u + veri_boy;
		std::memcpy(h + 4, &riff, 4);
		std::memcpy(h + 8, "WAVEfmt ", 8);
		const unsigned int onalti = 16;
		std::memcpy(h + 16, &onalti, 4);
		const unsigned short pcm = 1, kan = (unsigned short)channels, bit = 16;
		std::memcpy(h + 20, &pcm, 2);
		std::memcpy(h + 22, &kan, 2);
		const unsigned int hz = (unsigned int)sample_rate;
		const unsigned int bps = hz * blok;
		std::memcpy(h + 24, &hz, 4);
		std::memcpy(h + 28, &bps, 4);
		const unsigned short hiza = (unsigned short)blok;
		std::memcpy(h + 32, &hiza, 2);
		std::memcpy(h + 34, &bit, 2);
		std::memcpy(h + 36, "data", 4);
		std::memcpy(h + 40, &veri_boy, 4);
		std::fwrite(h, 1, sizeof(h), f);
		std::fwrite(veri.data(), 1, veri.size(), f);
		std::fclose(f);
		return true;
	}

	/* Istenen cihazi GERCEK surucu indeksine cevirir: -1 ise kuresel secim,
	o da gecersizse 0. Negatif donus "hic surucu yok" demek. */
	int cihaz_coz(int cihaz_sayisi) const {
		if (cihaz_sayisi <= 0) return -1;
		int i = device;
		if (i < 0) i = (int)g_tga_in_device;
		if (i < 0 || i >= cihaz_sayisi) i = 0;
		return i;
	}

	int get_device() const { return device; }

	/* GERCEKTEN KULLANILAN SURUCU. Bizim eklememiz, king'de yok, ve sebebi
	olculebilirlik: "cihazi verilmemis mikrofon kuresel secimi izliyor"
	iddiasini script tarafindan GOZLEMENIN baska yolu yoktu -- iki surucu de
	basariyla baslar, yani start()'in donusu ayirt etmiyor.
	Kayit SURERKEN start() aninda cozuleni donduruyor (kayit boyunca sabit);
	kayit yokken "start() simdi hangisini secerdi" sorusunu cevapliyor. */
	int get_active_device() const {
		if (kaydediyor) return aktif_cihaz;
		int n = 0;
		if (!g_tga_system) return -1;
		if (FMOD_System_GetRecordNumDrivers(g_tga_system, &n, nullptr) != FMOD_OK) return -1;
		return cihaz_coz(n);
	}
	void set_device(int v) {
		if (v == device) return;
		const bool yeniden = kaydediyor;
		if (yeniden) kapat();
		device = v;
		/* Cihaz degistirmek kaydi KESMEMELI: oyuncu seceneklerden mikrofon
		degistirirken konusuyorsa akis devam etmeli. */
		if (yeniden) start();
	}
	float get_volume() const { return volume; }
	void set_volume(float v) {
		volume = v;
		if (dinleme) FMOD_Channel_SetVolume(dinleme, volume);
	}
	int get_sample_rate() const { return sample_rate; }
	void set_sample_rate(int v) {
		if (v == sample_rate || v <= 0) return;
		const bool yeniden = kaydediyor;
		if (yeniden) kapat();
		sample_rate = v;
		if (yeniden) start();
	}
	int get_channels() const { return channels; }
	void set_channels(int v) {
		if (v == channels || v < 1 || v > 2) return;
		const bool yeniden = kaydediyor;
		if (yeniden) kapat();
		channels = v;
		if (yeniden) start();
	}
	float get_buffer_length() const { return buffer_length; }
	void set_buffer_length(float v) { if (v > 0.0f) buffer_length = v; }
	float get_gain() const { return gain; }
	void set_gain(float v) { gain = v; }
};

static tga_microphone* tga_microphone_factory() { return new tga_microphone(); }
static tga_microphone* tga_microphone_factory_device(int cihaz) {
	tga_microphone* m = new tga_microphone();
	m->device = cihaz;
	return m;
}
