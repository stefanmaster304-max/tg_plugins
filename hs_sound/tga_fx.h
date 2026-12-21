#pragma once

/* PER-SOUND EFFECTS: set_fx, the game's room reverb and filters.
 *
 * WHAT THE GAME SENDS. An fx zone in a map file is a line
 *     set_fx:<type>:minx:maxx:miny:maxy:minz:maxz:<param>:<param>...
 * which map_system stores and hands back as "<type>:<param>:<param>..."
 * (map_get_fx_list_from_location). sound_pool asks for the list at the
 * sound's position (fx_at -> get_fx_list_at) and calls set_fx once per
 * entry. The real maps hold two types today, reverb and lowpass; the in-game
 * editor offers nine (reverb.nvgt get_fx_params), and all nine are here
 * because a map maker can create any of them right now.
 *
 * THE PARAMETER ORDER IS NOT A CHOICE. Three places already agree on it and
 * this file is the fourth: the editor asks for the values in this order
 * (reverb.nvgt), king parses them in this order (king_fx.h), and the order is
 * FMOD's own parameter index order. A sound built from
 * "reverb:5400:20:40:5000:50:100:100:250:0:20000:50:-6:0" is thirteen
 * SFXREVERB parameters, in that sequence, and nothing may reorder them.
 *
 * !!! lowpass AND highpass DO NOT USE FMOD'S LOWPASS/HIGHPASS !!!
 *
 * HS_DSP_TYPE_LOWPASS is deprecated AND it self-oscillates - measured in
 * this project, on a sample the user marked as "this is the same crackle"
 * (king_environment.h:456): a resonant two-pole IIR whose coefficients move
 * while its state is full goes transiently unstable and plays at FULL SCALE
 * at the filter's resonance. The numbers from that hunt: one channel became a
 * ~8 kHz near-square wave at full scale, L/R correlation 0.10 against
 * 0.82-0.87 for real content, envelope decay 6 ms against 42-57 ms, spectral
 * flatness 0.095 against 0.03-0.05.
 *
 * So both map to MULTIBAND_EQ's 12 dB band, which is FMOD's own documented
 * replacement: the same two-pole slope, but Q is explicit and the default is
 * Butterworth (0.707), which has no resonance peak to ring on.
 *
 * THE SECOND PARAMETER IS Q, and the existing map data stays valid: the one
 * lowpass zone in the shipped maps is "lowpass:1001:1", and Q=1.0 is a
 * +1.25 dB bump at the corner - stable, and inaudibly different from the flat
 * curve it had. Q is clamped to FMOD's own range so a map cannot ask for a
 * filter that rings.
 *
 * WHERE THE DSPs LIVE. A tga_sound's channel is REPLACED on every play
 * (play_ex), so a DSP attached to the old channel cannot be carried over. The
 * spec strings are therefore the durable thing and the DSPs are rebuilt onto
 * each new channel inside play_ex's PAUSED window - the same place and the
 * same reason as the spatialiser: "Adding/removing DSPs mid-play clicks"
 * (king_environment.h:452), and a DSP attached after unpausing lets the mixer
 * run unfiltered blocks first, heard as a pop.
 *
 * This also matches how the game calls us: sound_pool sets every effect
 * BEFORE play_looped (sound_pool.nvgt:166), i.e. on a sound that has no
 * channel at all. An implementation that needed a channel would drop every
 * map effect silently.
 *
 * IDS. A spec may start with "$name", which names the effect so a later call
 * with the same id UPDATES it in place instead of stacking another DSP onto
 * the chain. sound_pool's own amp fader uses this ("$amp:fader:<db>",
 * sound_pool.nvgt:865): without the id, every amp change would add a new
 * fader and the chain would grow without bound. "$name" alone removes the
 * effects carrying that id.
 */

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct tga_fx_kayit {
	/* Null while the effect is only a spec - before the first play, or after
	a channel was retired and its DSP handed to the pending list. */
	HS_DSP* dsp;
	HS_DSP_TYPE tip;
	char id[33];
	/* The string the effect was built from. Kept because a new channel needs
	the effect built again from scratch; see WHERE THE DSPs LIVE. */
	std::string spec;
};

/* SET_FX'IN HEDEFI: bir kanal ya da bir grup.
 *
 * FMOD'un C API'sinde Channel ve ChannelGroup ayri tipler ve ortak bir
 * ChannelControl fonksiyon kumesi YOK, yani "efekti sunun sonuna tak" isi
 * iki kez yazilmak zorunda. king bunu fonksiyon isaretcileriyle cozuyor
 * (king_fx.h fx_set_impl); burada iki isaretciden biri dolu olan tek bir
 * hedef var -- set_fx'in butun mantigi (kimlikler, indeksler, yerinde
 * guncelleme) o yuzden TEK yerde kaliyor, mikser ve ses icin ayri bir kopya
 * cikmiyor. */
struct tga_fx_hedef {
	HS_CHANNEL* ch;
	HS_CHANNELGROUP* grup;
};
static tga_fx_hedef tga_fx_kanal_hedef(HS_CHANNEL* c) {
	tga_fx_hedef h; h.ch = c; h.grup = nullptr; return h;
}
static tga_fx_hedef tga_fx_grup_hedef(HS_CHANNELGROUP* g) {
	tga_fx_hedef h; h.ch = nullptr; h.grup = g; return h;
}
static bool tga_fx_hedef_var(const tga_fx_hedef& h) { return h.ch || h.grup; }

static int tga_fx_hedef_dsp_sayisi(const tga_fx_hedef& h) {
	int n = 0;
	if (h.ch) { if (HS_Channel_GetNumDSPs(h.ch, &n) != HS_OK) n = 1; }
	else if (h.grup) { if (HS_ChannelGroup_GetNumDSPs(h.grup, &n) != HS_OK) n = 1; }
	return n;
}
static bool tga_fx_hedef_ekle(const tga_fx_hedef& h, int i, HS_DSP* dsp) {
	if (h.ch) return HS_Channel_AddDSP(h.ch, i, dsp) == HS_OK;
	if (h.grup) return HS_ChannelGroup_AddDSP(h.grup, i, dsp) == HS_OK;
	return false;
}
static void tga_fx_hedef_cikar(const tga_fx_hedef& h, HS_DSP* dsp) {
	if (h.ch) HS_Channel_RemoveDSP(h.ch, dsp);
	else if (h.grup) HS_ChannelGroup_RemoveDSP(h.grup, dsp);
}
static void tga_fx_hedef_defter_ekle(const tga_fx_hedef& h, HS_DSP* dsp) {
	if (h.ch) tga_live_dsp_add(dsp, h.ch);
	else if (h.grup) tga_live_dsp_add_grup(dsp, h.grup);
}

static std::vector<std::string> tga_fx_bol(const std::string& s) {
	std::vector<std::string> p;
	std::string t;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == ':') { p.push_back(t); t.clear(); }
		else t += s[i];
	}
	if (!t.empty()) p.push_back(t);
	return p;
}

/* Only set when the token is actually there: a short spec leaves FMOD's own
default in place rather than having this file invent one. */
static void tga_fx_f(HS_DSP* d, int pid, const std::vector<std::string>& a, size_t i) {
	if (i < a.size()) HS_DSP_SetParameterFloat(d, pid, (float)strtod(a[i].c_str(), nullptr));
}
static void tga_fx_i(HS_DSP* d, int pid, const std::vector<std::string>& a, size_t i) {
	if (i < a.size()) HS_DSP_SetParameterInt(d, pid, (int)strtol(a[i].c_str(), nullptr, 10));
}

static HS_DSP_TYPE tga_fx_tip(const std::string& ad) {
	if (ad == "reverb") return HS_DSP_TYPE_SFXREVERB;
	if (ad == "echo") return HS_DSP_TYPE_ECHO;
	/* Not LOWPASS/HIGHPASS on purpose; see the header note. */
	if (ad == "lowpass" || ad == "highpass") return HS_DSP_TYPE_MULTIBAND_EQ;
	if (ad == "chorus") return HS_DSP_TYPE_CHORUS;
	if (ad == "flange") return HS_DSP_TYPE_FLANGE;
	if (ad == "distortion") return HS_DSP_TYPE_DISTORTION;
	if (ad == "compressor") return HS_DSP_TYPE_COMPRESSOR;
	if (ad == "pitchshift") return HS_DSP_TYPE_PITCHSHIFT;
	if (ad == "fader") return HS_DSP_TYPE_FADER;
	/* --- king'in gramerindeki geri kalan tipler ---
	Isimler ve PARAMETRE SIRASI king'den (king_fx.h), cunku uyumluluk yuzeyi
	o; govdeler king'den DEGIL, cunku o motorda olculmus kusurlar var ve
	asagidaki notlar hangisinin neden ayrildigini soyluyor.

	AYNI FMOD TIPINI PAYLASANLAR: volume/lvolume/fader hepsi FADER,
	freeverb/reverb hepsi SFXREVERB, bandpass/lowpass/highpass/multiband_eq
	hepsi MULTIBAND_EQ, echo4/echo hepsi ECHO. Bunun tek gorunur sonucu
	kimlikli guncellemede: "$id" ayni FMOD tipine giden baska bir isimle
	guncellenebiliyor (tip karsilastirmasi FMOD tipi uzerinden). Farkli tipe
	gecis reddediliyor, ki referans testinin olctugu sey de o. */
	if (ad == "volume" || ad == "lvolume") return HS_DSP_TYPE_FADER;
	if (ad == "freeverb") return HS_DSP_TYPE_SFXREVERB;
	if (ad == "echo4") return HS_DSP_TYPE_ECHO;
	if (ad == "bandpass" || ad == "multiband_eq") return HS_DSP_TYPE_MULTIBAND_EQ;
	if (ad == "tremolo") return HS_DSP_TYPE_TREMOLO;
	if (ad == "normalize") return HS_DSP_TYPE_NORMALIZE;
	if (ad == "limiter") return HS_DSP_TYPE_LIMITER;
	if (ad == "delay") return HS_DSP_TYPE_DELAY;
	if (ad == "itecho") return HS_DSP_TYPE_ITECHO;
	if (ad == "oscillator") return HS_DSP_TYPE_OSCILLATOR;
	if (ad == "three_eq") return HS_DSP_TYPE_THREE_EQ;
	/* !!! DORDU DE FMOD'DA DEPRECATED, VE BIRI BU PROJENIN CITIRTI SINIFI !!!
	Yine de gercek tipleriyle kuruluyorlar: isim belirli bir filtreyi vaat
	ediyor ve sessizce MULTIBAND_EQ'ya cevirmek "itlowpass:1200:8" isteyen
	birine hic benzemeyen bir ses verip "bozuk" dedirtirdi.
	  itlowpass REZONANSLI iki kutuplu, yani katsayisi doluyken oynatilirsa
	  tam olarak bizim olctugumuz kararsizliga girebilir (bkz. bu dosyanin
	  basligi: ~8 kHz tam olcekli kare dalga). O yuzden OYUNUN harita yolu
	  lowpass kullaniyor (MULTIBAND_EQ, Q kirpili); itlowpass yalniz acikca
	  isteyen bir script'e veriliyor.
	  lowpass_simple/highpass_simple tek kutuplu, rezonans yok -> guvenli.
	  parameq tepe (peaking) EQ, kendiliginden salinamaz.
	Deprecated olmanin bedeli ileride: bir FMOD yukseltmesi bu dortluyu
	kaldirirsa isimler duser. Semantigi bugun yalan soylemek o riskten daha
	pahali. */
	if (ad == "itlowpass") return HS_DSP_TYPE_ITLOWPASS;
	if (ad == "lowpass_simple") return HS_DSP_TYPE_LOWPASS_SIMPLE;
	if (ad == "highpass_simple") return HS_DSP_TYPE_HIGHPASS_SIMPLE;
	if (ad == "parameq") return HS_DSP_TYPE_PARAMEQ;
	return HS_DSP_TYPE_UNKNOWN;
}

/* FMOD'un FADER_GAIN araligi -80..10 dB. Kendimiz kirpiyoruz ki sonuc
cagiranin verdigi sayiya gore ONGORULEBILIR olsun: volume'un olcegi 0'da
-100 dB istiyor ve kirpmayi FMOD'a birakmak "neden -80 duydum" sorusunu
koda bakmadan cevaplanamaz yapardi. */
static float tga_fx_db_kirp(double db) {
	if (db < -80.0) db = -80.0;
	if (db > 10.0) db = 10.0;
	return (float)db;
}

/* Bir simge yoksa -1 donuyor: "verilmedi" ile "0 verildi" ayrilmali
(delay'de maxdelay'in turetilip turetilmeyecegine bu karar veriyor). */
static double tga_fx_say(const std::vector<std::string>& a, size_t i) {
	if (i >= a.size()) return -1.0;
	return strtod(a[i].c_str(), nullptr);
}

/* FMOD's own range for the multiband Q. Clamped rather than passed through:
the whole reason these two types moved off FMOD's resonant filters is that a
ringing two-pole section is what produced the crackle, and a map file is not
a place to hand that back. */
static float tga_fx_q_kirp(float q) {
	if (!(q > 0.0f)) return 0.707f;
	if (q < 0.1f) q = 0.1f;
	if (q > 10.0f) q = 10.0f;
	return q;
}

/* Applies the parameters of an ALREADY CREATED DSP. Separate from creation so
an update by id can re-apply onto the live DSP without building a throwaway
one (king copies parameters off a temporary DSP; this does the same work with
no allocation). */
static void tga_fx_param_uygula(HS_DSP* dsp, const std::string& ad,
	const std::vector<std::string>& a, size_t b) {
	if (!dsp) return;
	if (ad == "reverb") {
		tga_fx_f(dsp, HS_DSP_SFXREVERB_DECAYTIME, a, b + 1);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_EARLYDELAY, a, b + 2);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_LATEDELAY, a, b + 3);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_HFREFERENCE, a, b + 4);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_HFDECAYRATIO, a, b + 5);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_DIFFUSION, a, b + 6);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_DENSITY, a, b + 7);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_LOWSHELFFREQUENCY, a, b + 8);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_LOWSHELFGAIN, a, b + 9);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_HIGHCUT, a, b + 10);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_EARLYLATEMIX, a, b + 11);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_WETLEVEL, a, b + 12);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_DRYLEVEL, a, b + 13);
		/* HS Sound rich extension: optional tokens after the
		   thirteen classic parameters, in this exact order.
		   A short old spec leaves the neutral defaults in place;
		   an older engine reading a long spec ignores the extra
		   tokens because it only reads the first thirteen. */
		tga_fx_f(dsp, HS_DSP_SFXREVERB_ROOMSIZE, a, b + 14);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_PREDELAY, a, b + 15);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_EARLYLEVEL, a, b + 16);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_LATELEVEL, a, b + 17);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_LOWDECAYRATIO, a, b + 18);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_AIRABSORPTION, a, b + 19);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_MODULATIONRATE, a, b + 20);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_MODULATIONDEPTH, a, b + 21);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_STEREOWIDTH, a, b + 22);
		tga_fx_f(dsp, HS_DSP_SFXREVERB_WALLABSORPTION, a, b + 23);
	} else if (ad == "echo") {
		tga_fx_f(dsp, HS_DSP_ECHO_DELAY, a, b + 1);
		tga_fx_f(dsp, HS_DSP_ECHO_FEEDBACK, a, b + 2);
		tga_fx_f(dsp, HS_DSP_ECHO_DRYLEVEL, a, b + 3);
		tga_fx_f(dsp, HS_DSP_ECHO_WETLEVEL, a, b + 4);
	} else if (ad == "lowpass" || ad == "highpass") {
		/* Band A carries the whole filter: the other four bands stay at their
		default (disabled), so this is a plain 12 dB/octave shelf of the type
		the name promises. */
		HS_DSP_SetParameterInt(dsp, HS_DSP_MULTIBAND_EQ_A_FILTER,
			ad == "lowpass" ? HS_DSP_MULTIBAND_EQ_FILTER_LOWPASS_12DB
			                : HS_DSP_MULTIBAND_EQ_FILTER_HIGHPASS_12DB);
		tga_fx_f(dsp, HS_DSP_MULTIBAND_EQ_A_FREQUENCY, a, b + 1);
		/* The second value is Q. Clamped, and absent means Butterworth. */
		float q = (b + 2 < a.size()) ? (float)strtod(a[b + 2].c_str(), nullptr) : 0.707f;
		HS_DSP_SetParameterFloat(dsp, HS_DSP_MULTIBAND_EQ_A_Q, tga_fx_q_kirp(q));
	} else if (ad == "chorus") {
		tga_fx_f(dsp, HS_DSP_CHORUS_MIX, a, b + 1);
		tga_fx_f(dsp, HS_DSP_CHORUS_RATE, a, b + 2);
		tga_fx_f(dsp, HS_DSP_CHORUS_DEPTH, a, b + 3);
	} else if (ad == "flange") {
		tga_fx_f(dsp, HS_DSP_FLANGE_MIX, a, b + 1);
		tga_fx_f(dsp, HS_DSP_FLANGE_DEPTH, a, b + 2);
		tga_fx_f(dsp, HS_DSP_FLANGE_RATE, a, b + 3);
	} else if (ad == "distortion") {
		tga_fx_f(dsp, HS_DSP_DISTORTION_LEVEL, a, b + 1);
	} else if (ad == "compressor") {
		tga_fx_f(dsp, HS_DSP_COMPRESSOR_THRESHOLD, a, b + 1);
		tga_fx_f(dsp, HS_DSP_COMPRESSOR_RATIO, a, b + 2);
		tga_fx_f(dsp, HS_DSP_COMPRESSOR_ATTACK, a, b + 3);
		tga_fx_f(dsp, HS_DSP_COMPRESSOR_RELEASE, a, b + 4);
		tga_fx_f(dsp, HS_DSP_COMPRESSOR_GAINMAKEUP, a, b + 5);
	} else if (ad == "pitchshift") {
		tga_fx_f(dsp, HS_DSP_PITCHSHIFT_PITCH, a, b + 1);
		tga_fx_i(dsp, HS_DSP_PITCHSHIFT_FFTSIZE, a, b + 2);
		tga_fx_i(dsp, HS_DSP_PITCHSHIFT_OVERLAP, a, b + 3);
	} else if (ad == "fader") {
		tga_fx_f(dsp, HS_DSP_FADER_GAIN, a, b + 1);
	} else if (ad == "volume") {
		/* !!! LEGACY'NIN OLCEGI, KING'IN DEGIL !!! legacy'de deger 0..1
		arasi bir YUZDE-dB: amp = 10^((v*100-100)/20), yani 1.0 = 0 dB,
		0.8 = -20 dB, 0 = -100 dB (sound.cpp:1633).

		king BU ISMI YANLIS UYGULUYOR: lvolume'un formulunu (20*log10(v))
		ikisine de veriyor, yani king'de volume ile lvolume BIREBIR AYNI
		seyi yapiyor -- iki ayri yorum yazilmis olmasina ragmen
		(king_fx.h:151 ve :161). Ayni sayi iki isimde ayni sonucu
		veriyorsa isimlerden biri olu demektir; burada ikisi gercekten
		ayri. */
		if (b + 1 < a.size()) {
			const double v = strtod(a[b + 1].c_str(), nullptr);
			HS_DSP_SetParameterFloat(dsp, HS_DSP_FADER_GAIN,
				tga_fx_db_kirp(v * 100.0 - 100.0));
		}
	} else if (ad == "lvolume") {
		/* legacy'de dogrudan DOGRUSAL GENLIK (BASS_BFX_VOLUME carpani,
		sound.cpp:1639): 0.5 = yarim genlik = -6.02 dB. */
		if (b + 1 < a.size()) {
			double amp = strtod(a[b + 1].c_str(), nullptr);
			if (amp < 1e-5) amp = 1e-5;
			HS_DSP_SetParameterFloat(dsp, HS_DSP_FADER_GAIN,
				tga_fx_db_kirp(20.0 * log10(amp)));
		}
	} else if (ad == "freeverb") {
		/* legacy'nin freeverb'u (dry:wet:roomsize:damp:width) SFXREVERB'e
		esleniyor. Eslemenin kendisi king'den: bir legacy haritasinin
		freeverb'u iki motorda AYNI duymali, yani burada "daha iyisini"
		yapmak uyumlulugu bozar.

		TEK ISTISNA BU TIP: dosyanin geri kalaninda verilmeyen parametre
		FMOD'un varsayilaninda birakiliyor, burada birakilamaz -- esleme
		alti SFXREVERB alanini birden yaziyor, yani eksik simgelerin yerine
		legacy'nin varsayilanlari konuyor. */
		const double dry = (b + 1 < a.size()) ? strtod(a[b + 1].c_str(), nullptr) : 1.0;
		const double wet = (b + 2 < a.size()) ? strtod(a[b + 2].c_str(), nullptr) : 0.5;
		const double oda = (b + 3 < a.size()) ? strtod(a[b + 3].c_str(), nullptr) : 0.5;
		const double sonum = (b + 4 < a.size()) ? strtod(a[b + 4].c_str(), nullptr) : 0.5;
		const double genis = (b + 5 < a.size()) ? strtod(a[b + 5].c_str(), nullptr) : 1.0;
		HS_DSP_SetParameterFloat(dsp, HS_DSP_SFXREVERB_DECAYTIME, (float)(200.0 + oda * 7800.0));
		HS_DSP_SetParameterFloat(dsp, HS_DSP_SFXREVERB_DIFFUSION, (float)(genis * 100.0));
		HS_DSP_SetParameterFloat(dsp, HS_DSP_SFXREVERB_DENSITY, 80.0f);
		HS_DSP_SetParameterFloat(dsp, HS_DSP_SFXREVERB_HIGHCUT, (float)(1000.0 + (1.0 - sonum) * 19000.0));
		HS_DSP_SetParameterFloat(dsp, HS_DSP_SFXREVERB_WETLEVEL, (float)(-80.0 + wet * 80.0));
		HS_DSP_SetParameterFloat(dsp, HS_DSP_SFXREVERB_DRYLEVEL, (float)(-80.0 + dry * 80.0));
	} else if (ad == "echo4") {
		/* legacy'nin dort parametreli echo'su: dry:wet:feedback:delay.
		FMOD'un echo'suna esleniyor, bizim "echo" ismimiz FMOD'un kendi
		sirasini (delay:feedback:dry:wet) kullaniyor. */
		tga_fx_f(dsp, HS_DSP_ECHO_DRYLEVEL, a, b + 1);
		tga_fx_f(dsp, HS_DSP_ECHO_WETLEVEL, a, b + 2);
		tga_fx_f(dsp, HS_DSP_ECHO_FEEDBACK, a, b + 3);
		tga_fx_f(dsp, HS_DSP_ECHO_DELAY, a, b + 4);
	} else if (ad == "tremolo") {
		tga_fx_f(dsp, HS_DSP_TREMOLO_FREQUENCY, a, b + 1);
		tga_fx_f(dsp, HS_DSP_TREMOLO_DEPTH, a, b + 2);
		tga_fx_f(dsp, HS_DSP_TREMOLO_SHAPE, a, b + 3);
		tga_fx_f(dsp, HS_DSP_TREMOLO_SKEW, a, b + 4);
		tga_fx_f(dsp, HS_DSP_TREMOLO_DUTY, a, b + 5);
		tga_fx_f(dsp, HS_DSP_TREMOLO_SQUARE, a, b + 6);
		tga_fx_f(dsp, HS_DSP_TREMOLO_PHASE, a, b + 7);
		tga_fx_f(dsp, HS_DSP_TREMOLO_SPREAD, a, b + 8);
	} else if (ad == "normalize") {
		tga_fx_f(dsp, HS_DSP_NORMALIZE_FADETIME, a, b + 1);
		tga_fx_f(dsp, HS_DSP_NORMALIZE_THRESHOLD, a, b + 2);
		tga_fx_f(dsp, HS_DSP_NORMALIZE_MAXAMP, a, b + 3);
	} else if (ad == "limiter") {
		tga_fx_f(dsp, HS_DSP_LIMITER_RELEASETIME, a, b + 1);
		tga_fx_f(dsp, HS_DSP_LIMITER_CEILING, a, b + 2);
		tga_fx_f(dsp, HS_DSP_LIMITER_MAXIMIZERGAIN, a, b + 3);
	} else if (ad == "parameq") {
		tga_fx_f(dsp, HS_DSP_PARAMEQ_CENTER, a, b + 1);
		tga_fx_f(dsp, HS_DSP_PARAMEQ_BANDWIDTH, a, b + 2);
		tga_fx_f(dsp, HS_DSP_PARAMEQ_GAIN, a, b + 3);
	} else if (ad == "three_eq") {
		tga_fx_f(dsp, HS_DSP_THREE_EQ_LOWGAIN, a, b + 1);
		tga_fx_f(dsp, HS_DSP_THREE_EQ_MIDGAIN, a, b + 2);
		tga_fx_f(dsp, HS_DSP_THREE_EQ_HIGHGAIN, a, b + 3);
		tga_fx_f(dsp, HS_DSP_THREE_EQ_LOWCROSSOVER, a, b + 4);
		tga_fx_f(dsp, HS_DSP_THREE_EQ_HIGHCROSSOVER, a, b + 5);
		tga_fx_i(dsp, HS_DSP_THREE_EQ_CROSSOVERSLOPE, a, b + 6);
	} else if (ad == "delay") {
		/* !!! MAXDELAY ONCE YAZILIYOR VE VERILMEZSE TURETILIYOR !!!
		FMOD'un maxdelay varsayilani 10 ms ve kanal gecikmeleri ona
		kirpiliyor, yani king'de "delay:200" 200 ms DEGIL ~10 ms veriyor:
		isim soyledigi seyi yapmiyor ve kimse sebebini goremiyor
		(king_fx.h:187 maxdelay'i hic yazmiyor). Burada verilmediginde
		istenen en buyuk kanal gecikmesine ayarlaniyor.

		Sira onemli: MAXDELAY'i degistirmek gecikme tamponunu temizliyor,
		o yuzden kanal degerlerinden ONCE. */
		const double c0 = tga_fx_say(a, b + 1);
		const double c1 = tga_fx_say(a, b + 2);
		double mx = tga_fx_say(a, b + 3);
		if (mx < 0.0) mx = (c0 > c1) ? c0 : c1;
		if (mx >= 0.0) {
			if (mx > 10000.0) mx = 10000.0;
			HS_DSP_SetParameterFloat(dsp, HS_DSP_DELAY_MAXDELAY, (float)mx);
		}
		tga_fx_f(dsp, HS_DSP_DELAY_CH0, a, b + 1);
		tga_fx_f(dsp, HS_DSP_DELAY_CH1, a, b + 2);
	} else if (ad == "itecho") {
		tga_fx_f(dsp, HS_DSP_ITECHO_WETDRYMIX, a, b + 1);
		tga_fx_f(dsp, HS_DSP_ITECHO_FEEDBACK, a, b + 2);
		tga_fx_f(dsp, HS_DSP_ITECHO_LEFTDELAY, a, b + 3);
		tga_fx_f(dsp, HS_DSP_ITECHO_RIGHTDELAY, a, b + 4);
		tga_fx_f(dsp, HS_DSP_ITECHO_PANDELAY, a, b + 5);
	} else if (ad == "itlowpass") {
		tga_fx_f(dsp, HS_DSP_ITLOWPASS_CUTOFF, a, b + 1);
		tga_fx_f(dsp, HS_DSP_ITLOWPASS_RESONANCE, a, b + 2);
	} else if (ad == "lowpass_simple") {
		tga_fx_f(dsp, HS_DSP_LOWPASS_SIMPLE_CUTOFF, a, b + 1);
	} else if (ad == "highpass_simple") {
		tga_fx_f(dsp, HS_DSP_HIGHPASS_SIMPLE_CUTOFF, a, b + 1);
	} else if (ad == "oscillator") {
		tga_fx_i(dsp, HS_DSP_OSCILLATOR_TYPE, a, b + 1);
		tga_fx_f(dsp, HS_DSP_OSCILLATOR_RATE, a, b + 2);
	} else if (ad == "bandpass") {
		/* legacy'nin bandpass'i; ikinci deger Q, bu dosyadaki lowpass ve
		highpass ile ayni kural. Q ayni yerden kirpiliyor: cinlayan bir
		iki kutuplu bolum zaten bu projenin citirti kaynagi. */
		HS_DSP_SetParameterInt(dsp, HS_DSP_MULTIBAND_EQ_A_FILTER,
			HS_DSP_MULTIBAND_EQ_FILTER_BANDPASS);
		tga_fx_f(dsp, HS_DSP_MULTIBAND_EQ_A_FREQUENCY, a, b + 1);
		if (b + 2 < a.size()) {
			HS_DSP_SetParameterFloat(dsp, HS_DSP_MULTIBAND_EQ_A_Q,
				tga_fx_q_kirp((float)strtod(a[b + 2].c_str(), nullptr)));
		}
		tga_fx_f(dsp, HS_DSP_MULTIBAND_EQ_A_GAIN, a, b + 3);
	} else if (ad == "multiband_eq") {
		/* Bes bant, bant basina dort deger: filtre:frekans:q:kazanc.
		Parametresiz cagrilirsa butun bantlar FMOD'un varsayilaninda
		(kapali) kalir, yani etkisiz bir EQ -- referans testi tam bunu
		kuruyor ve kurulabilmesini bekliyor. */
		static const int fil[5] = {
			HS_DSP_MULTIBAND_EQ_A_FILTER, HS_DSP_MULTIBAND_EQ_B_FILTER,
			HS_DSP_MULTIBAND_EQ_C_FILTER, HS_DSP_MULTIBAND_EQ_D_FILTER,
			HS_DSP_MULTIBAND_EQ_E_FILTER };
		static const int frk[5] = {
			HS_DSP_MULTIBAND_EQ_A_FREQUENCY, HS_DSP_MULTIBAND_EQ_B_FREQUENCY,
			HS_DSP_MULTIBAND_EQ_C_FREQUENCY, HS_DSP_MULTIBAND_EQ_D_FREQUENCY,
			HS_DSP_MULTIBAND_EQ_E_FREQUENCY };
		static const int qq[5] = {
			HS_DSP_MULTIBAND_EQ_A_Q, HS_DSP_MULTIBAND_EQ_B_Q,
			HS_DSP_MULTIBAND_EQ_C_Q, HS_DSP_MULTIBAND_EQ_D_Q,
			HS_DSP_MULTIBAND_EQ_E_Q };
		static const int kaz[5] = {
			HS_DSP_MULTIBAND_EQ_A_GAIN, HS_DSP_MULTIBAND_EQ_B_GAIN,
			HS_DSP_MULTIBAND_EQ_C_GAIN, HS_DSP_MULTIBAND_EQ_D_GAIN,
			HS_DSP_MULTIBAND_EQ_E_GAIN };
		for (int k = 0; k < 5; k++) {
			const size_t t = b + 1 + (size_t)k * 4;
			tga_fx_i(dsp, fil[k], a, t);
			tga_fx_f(dsp, frk[k], a, t + 1);
			if (t + 2 < a.size()) {
				HS_DSP_SetParameterFloat(dsp, qq[k],
					tga_fx_q_kirp((float)strtod(a[t + 2].c_str(), nullptr)));
			}
			tga_fx_f(dsp, kaz[k], a, t + 3);
		}
	}
}

/* Creates the DSP but does NOT attach it: attaching belongs to whoever owns
the channel, and at set_fx time there may not be one. */
static HS_DSP* tga_fx_dsp_kur(const std::vector<std::string>& a, size_t b, HS_DSP_TYPE& tip_cik) {
	if (b >= a.size() || !g_tga_system) return nullptr;
	const HS_DSP_TYPE tip = tga_fx_tip(a[b]);
	if (tip == HS_DSP_TYPE_UNKNOWN) return nullptr;
	HS_DSP* dsp = nullptr;
	if (HS_System_CreateDSPByType(g_tga_system, tip, &dsp) != HS_OK) return nullptr;
	tga_fx_param_uygula(dsp, a[b], a, b);
	tip_cik = tip;
	return dsp;
}

/* Attaches at the END of the chain, after the spatialiser at index 0: a room
effect belongs on the already-spatialised signal, not before it. */
static bool tga_fx_takil(const tga_fx_hedef& h, HS_DSP* dsp) {
	if (!tga_fx_hedef_var(h) || !dsp) return false;
	return tga_fx_hedef_ekle(h, tga_fx_hedef_dsp_sayisi(h), dsp);
}

static void tga_fx_dsp_sok(const tga_fx_hedef& h, tga_fx_kayit& e) {
	if (!e.dsp) return;
	tga_fx_hedef_cikar(h, e.dsp);
	tga_live_dsp_remove(e.dsp);
	HS_DSP_Release(e.dsp);
	e.dsp = nullptr;
}

/* Rebuilds every effect onto a fresh channel. Called from play_ex while the
channel is still paused. */
static void tga_fx_kanala_kur(std::vector<tga_fx_kayit>& liste, HS_CHANNEL* ch) {
	if (!ch) return;
	for (size_t i = 0; i < liste.size(); i++) {
		if (liste[i].dsp) continue;
		HS_DSP_TYPE tip = HS_DSP_TYPE_UNKNOWN;
		std::vector<std::string> a = tga_fx_bol(liste[i].spec);
		size_t b = (!a.empty() && a[0].size() && a[0][0] == '$') ? 1 : 0;
		HS_DSP* dsp = tga_fx_dsp_kur(a, b, tip);
		if (!dsp) continue;
		if (!tga_fx_takil(tga_fx_kanal_hedef(ch), dsp)) { HS_DSP_Release(dsp); continue; }
		liste[i].dsp = dsp;
		liste[i].tip = tip;
		tga_live_dsp_add(dsp, ch);
	}
}

/* The channel is being retired while it still fades: its DSPs go to the
pending list so they are released only after it has finished, exactly as
stop() does with the spatialiser. The specs stay, so the next play rebuilds
them. dur_saati is 0 here because the channel's own stop is already scheduled
by the entry stop() pushes - a second schedule would stop it twice. */
static void tga_fx_kanaldan_park_et(std::vector<tga_fx_kayit>& liste, HS_CHANNEL* ch) {
	for (size_t i = 0; i < liste.size(); i++) {
		if (!liste[i].dsp) continue;
		tga_live_dsp_remove(liste[i].dsp);
		g_tga_pending.push_back(tga_pending_release{ nullptr, liste[i].dsp, ch, 0 });
		liste[i].dsp = nullptr;
	}
}

/* Releases everything now, specs included: for close(), where the sound is
going away and nothing will be rebuilt. */
static void tga_fx_birak(std::vector<tga_fx_kayit>& liste, const tga_fx_hedef& h) {
	for (size_t i = 0; i < liste.size(); i++) tga_fx_dsp_sok(h, liste[i]);
	liste.clear();
}

/*
set_fx's whole contract, mirroring king (king_fx.h fx_set_impl) because the
game was written against it:

  ""                     idx >= 0 removes that effect, idx == -1 removes all
  "$name"                removes every effect carrying that id
  "$name:type:params"    updates the effect with that id in place, or adds it
  "type:params"          adds an effect

Returns the effect's index, or -1 on failure. A type change on an existing id
is refused rather than silently rebuilt, which is king's behaviour too: the
caller asked to update something that is not there.
*/
static int tga_fx_set(std::vector<tga_fx_kayit>& liste, const tga_fx_hedef& hedef,
	const std::string& spec, int idx) {
	if (spec.empty()) {
		if (idx >= 0 && idx < (int)liste.size()) {
			tga_fx_dsp_sok(hedef, liste[idx]);
			liste.erase(liste.begin() + idx);
			return 1;
		}
		if (idx == -1) { tga_fx_birak(liste, hedef); return 1; }
		return -1;
	}
	std::vector<std::string> a = tga_fx_bol(spec);
	if (a.empty()) return -1;

	const bool kimlikli = a[0].size() > 0 && a[0][0] == '$';
	/* An id on its own: remove every effect wearing it. */
	if (kimlikli && a.size() == 1) {
		for (int i = (int)liste.size() - 1; i >= 0; i--) {
			if (strncmp(liste[i].id, a[0].c_str(), 32) == 0) {
				tga_fx_dsp_sok(hedef, liste[i]);
				liste.erase(liste.begin() + i);
			}
		}
		return 1;
	}
	const size_t b = kimlikli ? 1 : 0;
	if (b >= a.size()) return -1;

	if (kimlikli) {
		for (size_t i = 0; i < liste.size(); i++) {
			if (strncmp(liste[i].id, a[0].c_str(), 32) != 0) continue;
			if (liste[i].tip != tga_fx_tip(a[b])) return -1;
			/* IN PLACE: the DSP stays in the chain and only its parameters
			move. That is what keeps sound_pool's per-frame amp changes from
			growing the chain, and what keeps them from clicking - removing
			and adding a DSP mid-play does. */
			liste[i].spec = spec;
			tga_fx_param_uygula(liste[i].dsp, a[b], a, b);
			return (int)i;
		}
	}

	tga_fx_kayit e;
	e.dsp = nullptr;
	e.tip = tga_fx_tip(a[b]);
	e.spec = spec;
	memset(e.id, 0, sizeof(e.id));
	if (kimlikli) strncpy(e.id, a[0].c_str(), 32);
	if (e.tip == HS_DSP_TYPE_UNKNOWN) return -1;

	/* With a live channel the DSP is built and attached now; without one the
	record waits for play_ex, which builds it from the spec.

	!!! SINIR: ARADA load/stream VARSA BELIRTIM GITMIS OLUR !!! Onlar
	close() uzerinden listeyi temizliyor, ve bu KASITLI: sound_pool
	efektleri eklerken temizlemiyor (sound_pool.nvgt:575, :865), yani
	yuklemenin silmesine guveniyor -- korunsaydi yeniden kullanilan slot
	efektleri ust uste bindirirdi. Yani 'calmadan once ayarla' yalnizca
	YUKLENMIS bir ses icin gecerli. push_memory tersine koruyor, cunku
	ses sohbetinde oyun efekti akis kurulmadan once veriyor (gerekcesi
	tga_sound.h push_memory icinde). */
	if (tga_fx_hedef_var(hedef)) {
		HS_DSP_TYPE tip = HS_DSP_TYPE_UNKNOWN;
		HS_DSP* dsp = tga_fx_dsp_kur(a, b, tip);
		if (!dsp) return -1;
		if (!tga_fx_takil(hedef, dsp)) { HS_DSP_Release(dsp); return -1; }
		tga_fx_hedef_defter_ekle(hedef, dsp);
		e.dsp = dsp;
		e.tip = tip;
	}
	liste.push_back(e);
	return (int)liste.size() - 1;
}
