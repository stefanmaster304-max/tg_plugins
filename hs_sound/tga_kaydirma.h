/* KAYDIRMA (slide): bir ozelligi hedefe ZAMAN ICINDE goturmek.
 *
 * Ses seviyesi, perde ve pan icin ayni durum makinesi. Ara deger
 * DOGRUSAL ve ozelligin KENDI biriminde: seviye dB'de, perde yuzdede,
 * pan +/-100'de. Bu secim serbest degil -- king'in kaydirmasi oyle
 * (king_slide.h) ve onun referans testi ara degeri okuyup iki ucun
 * ARASINDA olmasini bekliyor, yani egri degisirse test degil OYUN
 * yanlis duyulur.
 *
 * !!! ZAMAN DSP SAATINDEN, update() CAGRI SAYISINDAN DEGIL !!! Cihazda
 * tga_update kare basina bir kez, cevrimdisi render'da blok basina bir
 * kez kosuyor; cagri sayarsak ayni 600 ms istegi iki ortamda baska
 * surer -- ve testler cevrimdisi kosarken oyun cihazda kosuyor. DSP
 * saati ikisinde de islenmis ornegi sayiyor. Bus duck rampalari da
 * tam bu sebeple oyle zamanlaniyor (tga_dsp.h tga_dsp_saat).
 *
 * king ile OLCULEBILIR FARK: king'in kaydirmasini yalniz SORAN
 * ilerletiyor (update_slides sadece getter'lardan cagriliyor,
 * king_sound.h:1405). Yani bir script slide_volume cagirip sonra hic
 * sormazsa ses hic kisilmiyor, fade duyulmuyor. Bizde kaydirma ayrica
 * tga_update'ten de ilerliyor, yani fade pompalamayi bilmeyen bir
 * cagiran icin de GERCEKTEN duyuluyor; soran icin cevap ayni kaliyor.
 */
#pragma once

struct tga_kaydirma {
	bool aktif = false;
	double bas = 0.0;
	double hedef = 0.0;
	unsigned long long saat_bas = 0;
	unsigned long long saat_son = 0;

	/* Sure 0 ise ya da saat yoksa kaydirma kurulmus ama BITMIS sayilir:
	ilk ilerlet() hedefi yazip bayragi dusurur. Boylece "sifir ms'lik
	kaydirma" hedefe atlamak demek olur, sessizce yok sayilmak degil. */
	void basla(double nereden, double nereye, unsigned int ms) {
		bas = nereden;
		hedef = nereye;
		const unsigned long long simdi = tga_dsp_saat();
		saat_bas = simdi;
		saat_son = (g_tga_rate > 0)
			? simdi + (unsigned long long)((double)g_tga_rate * (double)ms / 1000.0)
			: simdi;
		aktif = true;
	}

	void iptal() { aktif = false; }

	/* Simdiki deger. Sure dolduysa bayrak BURADA dusuyor ve TAM hedef
	donuyor: son adimin yuvarlamayla hedefin biraz yanina dusmesi
	"hedefe oturdu" kontrolunu bozardi. */
	double ilerlet() {
		if (!aktif) return hedef;
		if (saat_son <= saat_bas) { aktif = false; return hedef; }
		const unsigned long long t = tga_dsp_saat();
		if (t >= saat_son) { aktif = false; return hedef; }
		if (t <= saat_bas) return bas;
		const double o = (double)(t - saat_bas) / (double)(saat_son - saat_bas);
		return bas + (hedef - bas) * o;
	}
};
