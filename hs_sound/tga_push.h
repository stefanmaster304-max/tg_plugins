#pragma once

/* PUSH_MEMORY: PCM'I CALAN BIR SESE AKITMAK.
 *
 * Ses sohbeti zincirinin son halkasi: opus_decode'un verdigi 16 bit PCM
 * dizgesi buraya geliyor ve duyulur hale gelmesi gerekiyor. Oyunun bekledigi
 * davranis voice_chat.nvgt'den OKUNDU, tahmin edilmedi:
 *
 *   - push_memory sesi KENDISI baslatiyor. Oyun hic play() cagirmiyor; bunun
 *     yerine "was_inactive = !s.active" diye bakip akis yeni ayaga kalktiysa
 *     konumu, HRTF'i ve duvar suzgecini o anda yaziyor (:203-230).
 *   - Ses NORMAL bir motor sesi olmali: ayni yerde s.bus, s.set_position ve
 *     s.occlusion_cutoff yaziliyor. Yani bu, uzamsallastiriciyi ve bus
 *     agacini ATLAYAN bir yan yol DEGIL -- FMOD'un kullanici sesi olarak
 *     kurulup normal play yolundan caliyor.
 *
 * TAMPON TEK YONLU (SPSC): oyun iplig i yaziyor, mikser ipligi okuyor. Kilit
 * YOK, tga_capture'in halkasiyla ayni gerekce: mikser ipliginde kilit beklemek
 * butun sesi geciktirir. Yazma ve okuma sayaclari atomik, tampon bir kez
 * ayriliyor.
 *
 * !!! ON TAMPONLAMA, VE NEDEN SART !!! Ag paketleri duzenli gelmez. Ilk pakette
 * calmaya baslasaydik tampon surekli dibe vurur ve her bosalma bir sessizlik
 * deligi olurdu. O yuzden calma, tamponda TGA_PUSH_ON_MS kadar birikene kadar
 * bekliyor. Bu ayni zamanda testin "duzenli beslemede aclik sifir" iddiasini
 * dogru kilan sey; onsuz o iddia yalan olurdu.
 *
 * ACLIK SESSIZLIKLE DOLDURULUYOR, akis KAPANMIYOR: oyunun kendi notu
 * (voice_chat.nvgt:195) tek bir kotu paketin akisi yikmamasi gerektigini
 * soyluyor, ve ayni sey bosalan tampon icin de gecerli. Kac blok acliga
 * dustugu sayiliyor ve script'e aciliyor, cunku "ses kesik kesik geliyor"
 * raporunu tahminle degil sayiyla ayirmak gerekir. */

#include <atomic>
#include <cstring>
#include <vector>

/* Calmaya baslamak icin gereken birikim ve tamponun toplam boyu. Bir saniye
kapasite, 40 ms esik: esik kucuk olursa aclik, buyuk olursa gecikme. 40 ms iki
opus cercevesi, yani oyunun gonderme ritmiyle ayni olcekte. */
/* 100 ms: KLASIK JITTER TAMPONU, ve sayiyla secildi. 40 ms ile olculdu --
duzenli beslemede (20 ms veri / 20 ms duvar saati) 300 ms icinde DORT
aclik: besleme hizi tuketim hiziyla ayni oldugu icin zamanlama
oynamasinin yiyecegi bir pay kalmiyor. Ag paketleri duvar saatinden
daha duzensiz gelir, yani oyunda daha kotu olurdu. Bedeli gecikme:
100 ms tampon + yaklasik 130 ms hat = sesin ucu yaklasik ceyrek saniye
geriden gelir, ki bu VoIP icin olagan. */
static const int TGA_PUSH_ON_MS = 100;
static const int TGA_PUSH_KAPASITE_MS = 1000;

static std::atomic<unsigned long long> g_tga_push_aclik{0};

struct tga_push_akis {
	std::vector<short> tampon;
	std::atomic<unsigned long long> yaz{0};
	std::atomic<unsigned long long> oku{0};
	int oran = 48000;
	int kanal = 1;
	bool basladi = false;

	void kur(int o, int k) {
		oran = o;
		kanal = k;
		tampon.assign((size_t)((double)o * k * TGA_PUSH_KAPASITE_MS / 1000.0), 0);
		yaz.store(0, std::memory_order_relaxed);
		oku.store(0, std::memory_order_relaxed);
		basladi = false;
	}

	unsigned long long dolu() const {
		return yaz.load(std::memory_order_acquire) - oku.load(std::memory_order_acquire);
	}

	/* Oyun ipligi. Tasarsa EN ESKI veri dusuyor: ses sohbetinde en yeni soz
	degerli olandir, ve tasma zaten "oyun bizden hizli besliyor" demek. */
	void yaz_pcm(const short* veri, size_t n) {
		const size_t kap = tampon.size();
		if (!kap || !n) return;
		unsigned long long y = yaz.load(std::memory_order_relaxed);
		for (size_t i = 0; i < n; i++) tampon[(size_t)((y + i) % kap)] = veri[i];
		y += n;
		yaz.store(y, std::memory_order_release);
		const unsigned long long o = oku.load(std::memory_order_acquire);
		if (y - o > kap) oku.store(y - kap, std::memory_order_release);
	}

	/* Mikser ipligi. Eksik kalan kisim SIFIRLANIYOR: bir aclik, calan kanalin
	altindan zemini cekmek yerine sessizlik duyurur. */
	void oku_pcm(short* hedef, unsigned int n) {
		const size_t kap = tampon.size();
		if (!kap) {
			std::memset(hedef, 0, (size_t)n * 2);
			return;
		}
		unsigned long long o = oku.load(std::memory_order_relaxed);
		const unsigned long long y = yaz.load(std::memory_order_acquire);
		unsigned long long var = y - o;
		if (var > (unsigned long long)n) var = n;
		for (unsigned long long i = 0; i < var; i++) hedef[i] = tampon[(size_t)((o + i) % kap)];
		if (var < (unsigned long long)n) {
			std::memset(hedef + var, 0, (size_t)(n - var) * 2);
			g_tga_push_aclik.fetch_add(1, std::memory_order_relaxed);
		}
		oku.store(o + var, std::memory_order_release);
	}
};

static FMOD_RESULT F_CALL tga_push_read_cb(FMOD_SOUND* snd, void* data, unsigned int datalen) {
	void* ud = nullptr;
	if (FMOD_Sound_GetUserData(snd, &ud) != FMOD_OK || !ud) {
		std::memset(data, 0, datalen);
		return FMOD_OK;
	}
	((tga_push_akis*)ud)->oku_pcm((short*)data, datalen / 2);
	return FMOD_OK;
}

/* Kullanici sesinde konum atlama diye bir sey yok: akis canli geliyor ve geri
sarilamaz. FMOD geri cagriyi zorunlu tutuyor, o yuzden var ve OK donuyor. */
static FMOD_RESULT F_CALL tga_push_setpos_cb(FMOD_SOUND*, int, unsigned int, FMOD_TIMEUNIT) {
	return FMOD_OK;
}

static double tga_push_underruns() {
	return (double)g_tga_push_aclik.load(std::memory_order_relaxed);
}
static void tga_push_underruns_reset() {
	g_tga_push_aclik.store(0, std::memory_order_relaxed);
}
