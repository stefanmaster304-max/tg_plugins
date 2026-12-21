#pragma once

/* THE GAME-FACING API: aliases where the work already exists, loud stubs where
 * it does not.
 *
 * Scope was measured, not guessed. sound_pool.nvgt is 987 lines and the game's
 * main consumer of the engine, so its call sites define Phase 3's first step -
 * the user's shortcut: solve sound_pool and the body of the API is done,
 * leaving voice chat. Counted at the call sites:
 *
 *     listener_x / y / z              67 / 51 / 34 times
 *     stream, pan, pitch, seek, set_fx, play_looped, set_mixer,
 *     set_hrtf, push_memory           on sound
 *     the whole mixer type
 *     set_listener, king_system_update, and three hrtf settings
 *
 * TWO KINDS OF ENTRY, deliberately separated.
 *
 * Aliases are implemented for real, because stubbing them would be actively
 * harmful rather than merely incomplete. listener_x already exists as
 * tga_listener_x; a stub returning zero would move every sound in the game to
 * the origin and produce a confusing wrongness instead of an obvious gap -
 * exactly the kind of fault the stub-first plan exists to avoid.
 *
 * Stubs are everything that needs real design: effects, mixers, streaming,
 * packs. Each one records that it was reached (tga_stub.h), so after a run we
 * know which the game actually EXERCISES rather than merely mentions - and
 * filling in a stub nothing calls would be work for nobody.
 *
 * COMPILE-TIME DEPENDENCY, found by reading the call sites rather than
 * assuming: sound_pool's own function signatures take mixer@ and king_pack@
 * parameters, so those types must exist for the script to COMPILE at all, not
 * merely to run. That is why they are registered here as stub types even
 * though nothing behind them works yet. */

#include <string>

/* ---- aliases: real, because the work is already done ---- */

static float tga_oyun_listener_x() { return (float)tga_listener_x(); }
static float tga_oyun_listener_y() { return (float)tga_listener_y(); }
static float tga_oyun_listener_z() { return (float)tga_listener_z(); }
static float tga_oyun_listener_rotation() {
	/* DEGREES, matching what the setter takes and what king returns
	(king_audio_engine.cpp:177 hands back the stored degrees). A property that
	accepted degrees and reported radians would be the same trap that made the
	master volume explode: the game writes a value, reads it back, adjusts it
	and writes it again. */
	return (float)(tga_listener_rotation() * 57.29577951308232088);
}

/* king's name for what tga_set_listener already does. Registered under both
 * names so a script written against either engine works unchanged. */
static void tga_oyun_set_listener(float x, float y, float z, float derece) {
	/* Degrees, like king (king_sound.h:393). The engine's own
	tga_set_listener stays in radians; see the note in tga_uyum.h. */
	tga_set_listener(x, y, z, derece * 0.01745329251994329577);
}

/* king's name for the per-frame hook. */
static void tga_oyun_system_update() { tga_update(); }

/* ---- settings: stored and counted, not yet acted on ---- */

/* Held rather than discarded: the game sets these at startup and then reads
 * them back to decide what to pass to set_hrtf, so a setter that forgot its
 * value would make the game disagree with itself. Whether they DO anything is
 * a separate question, and the counter is what says they were set at all. */

/* ARTIK SAPLAMA DEGIL: false, butun sesleri duz stereo yoluna gonderiyor
(tga_dsp.h'deki genlik pan yasasi). Golge degisken yok, tek kaynak
motorun bayragi -- blend_distance'ta ayni kusur vardi ve oyun degeri
dogru okurken ses hic degismiyordu. */
static void tga_oyun_set_global_hrtf(bool v) { tga_set_hrtf_acik(v); }
static bool tga_oyun_get_global_hrtf() { return tga_get_hrtf_acik(); }

/* ARTIK SAPLAMA DEGIL, ve eksik olan tek sey KABLOYDU: ayni isi yapan
gercek fonksiyon motorda zaten kayitliydi (tga_set_blend_distance,
tg_audio.cpp:187). Saplama kendi GOLGE degiskenine yaziyordu, yani oyun
degeri geri okudugunda dogru sayiyi goruyor ama ses hic degismiyordu --
bulunmasi en zor kusur sinifi. Golge degisken kaldirildi: tek kaynak
motorun knob'u, okuma da oradan geliyor.

NE YAPAR: yakin alan karisimi. Kaynak dinleyiciye cok yaklastiginda yon
anlamsizlasiyor (olculdu: 0.01 birimdeki bir kaynak kurenin herhangi bir
yerini gosterebiliyor), blend bunu yumusatiyor. Buyuk deger uzaktaki
sesi bile ortada tutar, kucuk deger her seyi tam binaural yapar. */
static void tga_oyun_set_blend_distance(float v) {
	tga_set_blend_distance((double)v);
}
static float tga_oyun_get_blend_distance() { return (float)tga_get_blend_distance(); }

/* YON YUMUSATMASI BU MOTORDA YOK, VE BU OLCULMUS BIR KARAR.
 *
 * tga_dsp.h'nin notu: "INSTANT function of position: no smoothing, no
 * threshold. That is the whole difference from the engine this replaced. king
 * smoothed this value and then thresholded it, so a lagging number sat on an
 * edge and oscillated between dry and binaural; legacy computes it from the
 * position every block and bypasses only at exactly (0,0,0), and legacy is
 * clean." Yani dugmeyi BAGLAMAK, olcumle elenen yumusatmayi geri getirmek
 * olurdu.
 *
 * !!! ONCE GOLGE DEGISKEN VARDI VE API YALAN SOYLUYORDU !!! Setter kendi
 * degiskenine yaziyor, getter onu geri veriyordu: cagiran dogru sayiyi
 * okuyor, ses hic degismiyordu -- bu motorun en zor bulunan kusur sinifi
 * (blend_distance'ta ayni sey vardi, yukarida yazili). Izi oyunda duruyor:
 * ses_ab.nvgt:32 "yon yumusatma -- king_hrtf_direction_ease=0 (anlik).
 * Olcumde etkisizdi" diyor. Etkisiz cikmasinin sebebi dugmenin hicbir yere
 * bagli OLMAMASIYDI, yumusatmanin onemsiz olmasi degil.
 *
 * ARTIK: yazma yok sayiliyor, okuma HER ZAMAN 0 donuyor -- ve 0 bu API'de
 * "yumusatma yok" demek, yani dondurulen sey GERCEK. Bir deger yazip geri
 * okuyan cagiran farki hemen goruyor. Kayitli kaliyor cunku king'in API'si
 * ve oyun onu okuyor/yaziyor (ses_ab, mainloop).
 *
 * SAPLAMA SAYACINDA DEGIL: defterin isi UYGULANMAMIS olani bulmak
 * (tga_stub.h), bu ise YAPILMAYACAK olan -- karar, todo degil. Defterde
 * kalmasi defterin hic bosalmamasi demekti, yani sinyal olmaktan cikmasi.
 * Iddia t_duz_stereo'da pin: deger yazilip 0 okunuyor. */
static void tga_oyun_set_direction_ease(float) {
}
static float tga_oyun_get_direction_ease() { return 0.0f; }

/* ---- mixer: stub type ----
 *
 * A compile-time requirement first of all: sound_pool declares mixer@
 * parameters on its own public functions. At runtime a sound whose mixer is a
 * no-op still plays; what does NOT work is group volume, so the game's master
 * and category sliders will not move anything yet. That is a real gap and it
 * is named here rather than left for someone to discover by ear. */
/* The mixer type itself now lives in tga_mikser.h and is REAL: a channel
 * group parented to a bus. The stub that used to sit here only kept the
 * script compiling. */

/* ---- packs: real, see tga_pack.h ----
 *
 * These were stubs for one commit and are not any more: the game's sounds are
 * encrypted and the user's call was that pack support with encryption is
 * mandatory, because testing the real sounds is the whole point of running the
 * game on tg_audio.
 *
 * king_virtual_pack is the one that matters. It is not a container at all - it
 * opens sounds from a FOLDER of individually encrypted files, and that is the
 * game's actual sound source (set_sound_pack installs one as the default pack,
 * after which every load resolves through it). king_pack is the MAPK container
 * and is supported too, since sound_pool's signatures take it. */

static tga_virtual_pack* tga_virtual_pack_factory() { return new tga_virtual_pack(); }
static tga_mapk_pack* tga_mapk_pack_factory() { return new tga_mapk_pack(); }

static bool tga_vp_open(tga_virtual_pack* p, const std::string& dizin, const std::string& pwd) {
	return p ? p->open(dizin, pwd) : false;
}
static bool tga_vp_open1(tga_virtual_pack* p, const std::string& dizin) {
	return p ? p->open(dizin, std::string()) : false;
}
static void tga_vp_close(tga_virtual_pack* p) { if (p) p->close(); }
static bool tga_vp_active(tga_virtual_pack* p) { return p ? p->acik() : false; }
static bool tga_vp_exists(tga_virtual_pack* p, const std::string& ad) {
	return p ? p->var(ad) : false;
}

static bool tga_kp_open(tga_mapk_pack* p, const std::string& dosya, const std::string& pwd) {
	return p ? p->open(dosya, pwd) : false;
}
static bool tga_kp_open1(tga_mapk_pack* p, const std::string& dosya) {
	return p ? p->open(dosya, std::string()) : false;
}
static void tga_kp_close(tga_mapk_pack* p) { if (p) p->close(); }
static bool tga_kp_active(tga_mapk_pack* p) { return p ? p->acik() : false; }
static bool tga_kp_exists(tga_mapk_pack* p, const std::string& ad) {
	return p ? p->var(ad) : false;
}

/* PAKETE YAZMA: artik saplama degil. Govdeler tga_pack.h'de; burada yalniz
 * script tipleriyle eslestirme var. Sifre SIMETRIK oldugu icin encrypt ve
 * decrypt ayni govdeye bakiyor (referans testi 02 bunu olcuyor). */
static bool tga_kp_open3(tga_mapk_pack* p, const std::string& dosya,
	const std::string& pwd, bool olustur) {
	return p ? p->open(dosya, pwd, olustur) : false;
}
static bool tga_kp_add(tga_mapk_pack* p, const std::string& kaynak, const std::string& ad) {
	return p ? p->ekle_dosyadan(kaynak, ad) : false;
}
static bool tga_kp_add_mem(tga_mapk_pack* p, const std::string& veri, const std::string& ad) {
	return p ? p->ekle_veri(veri.empty() ? nullptr : veri.data(), veri.size(), ad) : false;
}
static bool tga_kp_extract(tga_mapk_pack* p, const std::string& ad, const std::string& hedef) {
	return p ? p->cikar(ad, hedef) : false;
}
static bool tga_kp_remove(tga_mapk_pack* p, const std::string& ad) {
	return p ? p->sil(ad) : false;
}
/* Okunamayan girdi BOS DIZGE donduruyor: king'in imzasi da string, yani
hata bildirecek bir kanal yok. Cagiran file_exists ile ayirabiliyor. */
static std::string tga_kp_content(tga_mapk_pack* p, const std::string& ad) {
	std::vector<char> ham;
	if (!p || !p->oku(ad, ham)) return std::string();
	return std::string(ham.begin(), ham.end());
}
static std::uint64_t tga_kp_count(tga_mapk_pack* p) { return p ? p->adet() : 0ull; }
static std::string tga_kp_name_at(tga_mapk_pack* p, std::uint64_t i) {
	return p ? p->ad_indeks(i) : std::string();
}
static std::uint64_t tga_kp_size(tga_mapk_pack* p, const std::string& ad) {
	return p ? (std::uint64_t)p->boyut_tahmini(ad) : 0ull;
}
static std::uint64_t tga_kp_wasted(tga_mapk_pack* p) {
	return p ? (std::uint64_t)p->israf() : 0ull;
}
static bool tga_kp_compact(tga_mapk_pack* p) { return p ? p->sikistir() : false; }
/* king'in imzasi void: basarisizligi bildiremiyor, o yuzden paket kapaliysa
sessizce hicbir sey olmuyor ve is_batching false kaliyor -- cagiran oradan
gorebiliyor. */
static void tga_kp_batch_begin(tga_mapk_pack* p) { if (p) p->toplu_basla(); }
static bool tga_kp_batch_end(tga_mapk_pack* p) { return p ? p->toplu_bitir() : false; }
static bool tga_kp_batching(tga_mapk_pack* p) { return p ? p->toplu_mu() : false; }

static bool tga_vp_open3(tga_virtual_pack* p, const std::string& dizin,
	const std::string& pwd, bool olustur) {
	return p ? p->open(dizin, pwd, olustur) : false;
}
static bool tga_vp_add(tga_virtual_pack* p, const std::string& kaynak, const std::string& ad) {
	return p ? p->ekle_dosyadan(kaynak, ad) : false;
}
static bool tga_vp_add_mem(tga_virtual_pack* p, const std::string& veri, const std::string& ad) {
	return p ? p->ekle_bellekten(veri, ad) : false;
}
static bool tga_vp_remove(tga_virtual_pack* p, const std::string& ad) {
	return p ? p->sil(ad) : false;
}
static bool tga_vp_extract(tga_virtual_pack* p, const std::string& ad, const std::string& hedef) {
	return p ? p->cikar(ad, hedef) : false;
}
static std::string tga_vp_content(tga_virtual_pack* p, const std::string& ad) {
	std::vector<char> ham;
	if (!p || !p->oku(ad, ham)) return std::string();
	return std::string(ham.begin(), ham.end());
}
static std::uint64_t tga_vp_count(tga_virtual_pack* p) { return p ? p->adet() : 0ull; }
static std::string tga_vp_name_at(tga_virtual_pack* p, std::uint64_t i) {
	return p ? p->ad_indeks(i) : std::string();
}
static std::uint64_t tga_vp_size(tga_virtual_pack* p, const std::string& ad) {
	return p ? (std::uint64_t)p->boyut_tahmini(ad) : 0ull;
}

/* TEK GOVDE, IKI ISIM: XOR simetrik, yani sifrelemek ile cozmek ayni islem.
king de iki isim veriyor ve referans testi 02 "ayni anahtarla iki kez
sifrelemek ozdeslik" diye bunu olcuyor. */
static bool tga_king_encrypt_file(const std::string& kaynak, const std::string& hedef,
	const std::string& pwd) {
	return tga_dosya_sifrele(kaynak, hedef, pwd);
}
static bool tga_king_decrypt_file(const std::string& kaynak, const std::string& hedef,
	const std::string& pwd) {
	return tga_dosya_sifrele(kaynak, hedef, pwd);
}

/* The file list the game asks for through get_active_pack_file_list(). The
 * array is built through AngelScript's own string[] type, because a plugin
 * cannot hand back a std::vector and have the script see an array. */
static CScriptArray* tga_pack_list_array(tga_pack_base* p) {
	/* The engine pointer is the one handed to plugin_main and kept, rather
	than fetched through asGetActiveContext(). One unknown fewer on a path
	that was crashing the host with a bare system exception, and it also works
	when there is no active context. */
	asIScriptEngine* e = g_tga_as_engine;
	if (!e) return nullptr;
	/* The declaration is array<string>, NOT string[]. GetTypeInfoByDecl
	returns null for the latter and CScriptArray::Create(nullptr, ...) then
	crashes the host - which it did, as a bare system exception with no
	indication of the cause. Guarded as well as corrected, because a null
	type must never reach Create. */
	asITypeInfo* ti = e->GetTypeInfoByDecl("array<string>");
	if (!ti) return nullptr;
	std::vector<std::string> ad;
	if (p) p->liste(ad);
	CScriptArray* a = CScriptArray::Create(ti, (asUINT)ad.size());
	if (!a) return nullptr;
	for (asUINT i = 0; i < (asUINT)ad.size(); i++) {
		*(std::string*)a->At(i) = ad[i];
	}
	return a;
}
static CScriptArray* tga_vp_list(tga_virtual_pack* p) { return tga_pack_list_array(p); }
static CScriptArray* tga_kp_list(tga_mapk_pack* p) { return tga_pack_list_array(p); }

static bool tga_oyun_load_vp(tga_sound* s, const std::string& dosya, tga_virtual_pack* p) {
	return s ? s->load_pack(dosya, p) : false;
}
static bool tga_oyun_load_kp(tga_sound* s, const std::string& dosya, tga_mapk_pack* p) {
	return s ? s->load_pack(dosya, p) : false;
}

static void tga_set_default_pack_vp(tga_virtual_pack* p) { tga_set_default_pack_base(p); }
static void tga_set_default_pack_kp(tga_mapk_pack* p) { tga_set_default_pack_base(p); }

/* ---- sound members the game calls ----
 *
 * Free functions rather than methods, registered with asCALL_CDECL_OBJFIRST:
 * stream() takes a king_pack@, whose type is declared above and therefore
 * after tga_sound.h, and keeping the stubs together is worth more than
 * reordering headers for them.
 *
 * WHERE A STUB CAN BE AUDIBLE, IT IS. A no-op play_looped would make every
 * ambient source silent, and a silent game cannot show the artefact the
 * capture was built to find - which is the whole reason for running the game
 * on tg_audio. So play_looped plays once and stream() without a pack loads
 * normally; the missing part (looping, packs) is counted and named instead of
 * being hidden behind silence. Looping is the first thing to fill in.
 *
 * RETURN VALUES ARE HONEST. Where the game ignores the result, a stub returns
 * failure rather than pretending; push_memory is the one whose result the game
 * actually reads (sound_pool.nvgt:772), and it reports false because it really
 * did nothing. Claiming success is how a missing feature turns into a mystery
 * three layers away. */

/* Loads from the pack. Still counted, because the STREAMING part is not
 * implemented - the data is decoded from memory rather than streamed from
 * disk, which costs memory on long music tracks and nothing else. */
/* ARTIK SAPLAMA DEGIL: gercekten akitiyor. stream() cagiran ZORLUYOR, esik ne
derse desin -- cagiran bunun muzik ya da ortam sesi oldugunu biliyor. */
static bool tga_oyun_stream_vp(tga_sound* s, const std::string& dosya, tga_virtual_pack* p) {
	return s ? s->load_pack(dosya, p, true) : false;
}
static bool tga_oyun_stream_kp(tga_sound* s, const std::string& dosya, tga_mapk_pack* p) {
	return s ? s->load_pack(dosya, p, true) : false;
}

static bool tga_oyun_stream(tga_sound* s, const std::string& dosya) {
	return s ? s->stream_file(dosya) : false;
}

/* No longer a stub: it loops. Kept as a thin adapter rather than registered
 * straight onto the method, so the game-facing surface stays in one file. */
static bool tga_oyun_play_looped(tga_sound* s) {
	return s ? s->play_looped() : false;
}

/* No longer a stub. MILLISECONDS, matching position()/length() and king's
 * seek(float position_ms); the unit note lives on tga_sound::seek.
 *
 * Asked for by the game's music: a track already running should be heard from
 * where it IS, not from its start, so a player arriving late joins the same
 * timeline as everyone else. The offset is the caller's arithmetic - this only
 * moves the playhead. */
static bool tga_oyun_seek(tga_sound* s, float ms) {
	return s ? s->seek((double)ms) : false;
}

/* No longer a stub: the value reaches the spatialiser as a direction offset.
 * FMOD_Channel_SetPan is deliberately NOT called - see tga_pan_rotate. */
static void tga_oyun_sound_set_pan(tga_sound* s, float v) {
	if (!s) return;
	s->set_pan(v);
}
/* ONCE KAYDIRMAYI ILERLETIYOR: kaydirma varken okunan deger ARA DEGER
olmali (referans testi 06 pan'in yolda oldugunu gormek istiyor) ve soran
ilerletmezse bayrak hic dusmez. */
static float tga_oyun_sound_get_pan(tga_sound* s) {
	if (!s) return 0.0f;
	s->kaydirma_ilerlet();
	return s->get_pan();
}

static void tga_oyun_sound_set_pitch(tga_sound* s, float v) {
	if (!s) return;
	/* ZERO AND BELOW MEAN "LEAVE IT ALONE", not "as slow as possible".
	
	The game passes 0 as a sentinel: get_tile_pitch (platform.nvgt:51) returns
	a flat 0.0 - the function was never implemented - so every land.ogg and
	hardland.ogg is played with start_pitch 0. Clamping that to the 5 percent
	floor ran them at a twentieth of their rate, and the user heard exactly
	that: "land and hardland play extremely deep".
	
	Both older engines read it the same way, so this is their convention rather
	than a new one: king assigns 100 outright (king_sound.h:1288) and legacy
	rejects anything below 0.05 so nothing reaches the channel at all
	(sound.cpp:1392). Pitch was a stub here until today, which is why a value
	the game has always sent only became audible now. */
	/* Elle yazilan deger kaydirmayi iptal eder (king ile ayni). */
	s->kaydirma_iptal(&s->pitch_kay);
	/* SAKLANAN DEGER DE KIRPILIYOR, yalniz kanala giden degil: okunan sayi
	calan seyi anlatmali. Kirpmasiz 0.5 yazip 0.5 okunuyordu, oysa kanal
	1'de caliyordu -- ve pitch_lower_limit'in 1 demesi o halde yalan olurdu. */
	s->oyun_pitch = (v > 0.0f) ? tga_sound::pitch_kirp(v) : 100.0f;
	s->pitch_uygula();
}
static float tga_oyun_sound_get_pitch(tga_sound* s) {
	if (!s) return 100.0f;
	s->kaydirma_ilerlet();
	return s->oyun_pitch;
}

/* No longer a stub: the game's fx zones reach the mixer.
 *
 * The map gives sound_pool a list of effect strings for the sound's position
 * and the pool sets each one BEFORE play (sound_pool.nvgt:166), so the
 * records are kept and materialised in play_ex's paused window. tga_fx.h
 * holds the grammar, the parameter order and the reason lowpass is built from
 * MULTIBAND_EQ rather than FMOD's own resonant lowpass. */
static int tga_oyun_set_fx(tga_sound* s, const std::string& spec, int idx) {
	return s ? s->set_fx(spec, idx) : -1;
}

/* MIKSERE SES EKLE / CIKAR -- govdeleri burada cunku tga_mixer tga_sound'dan
ONCE tanimli.
 *
 * CANLI KANAL SARTI king'in ayrimi ve referans testi 11 onu olcuyor:
 * add_sound calmayan bir sesde false donuyor, calmayan ses icin
 * sound.set_mixer var. Sebebi FMOD: bir kanalin grubunu degistirmek kanal
 * gerektiriyor, grup ise sesin KAYITLI yonlendirmesi.
 *
 * KING'DEN FARK: king yalnizca canli kanalin grubunu degistiriyor, sesin
 * kayitli mikserine dokunmuyor -- yani o ses bir daha caldiginda sessizce
 * ESKI yerine donuyor ve "bazen reverb'e girmiyor" gibi gorunur. Burada
 * ikisi birlikte yaziliyor: kayitli yonlendirme de, canli kanal da.
 *
 * CIKARMAK sesi KENDI BUS'INA donduruyor, FMOD master'a degil: master bus
 * agacinin disi demek, yani oyuncunun kaydiricisi ve duck zincirden cikar. */
bool tga_mixer::add_sound(tga_sound* s) {
	if (!s || !grup_al()) return false;
	/* Calmayan ses REDDEDILIYOR (king ile ayni): kanal yoksa tasinacak bir
	sey de yok. */
	if (!s->playing() && !s->paused()) return false;
	return s->set_mixer(this);
}

bool tga_mixer::remove_sound(tga_sound* s) {
	if (!s) return false;
	if (!s->playing() && !s->paused()) return false;
	if (s->mikser != this) return false;
	return s->set_mixer(nullptr);
}

/* Paket tipleri script'te ayri tipler, govde ise ikisinde de ayni
(tga_pack_base::oku cozmeyi yapiyor). */
static bool tga_mikser_conv_kp(tga_mixer* m, const std::string& ad, tga_mapk_pack* p,
	float wet, float dry, bool linked) {
	return m ? m->set_convolution_pack(ad, p, wet, dry, linked) : false;
}
static bool tga_mikser_conv_vp(tga_mixer* m, const std::string& ad, tga_virtual_pack* p,
	float wet, float dry, bool linked) {
	return m ? m->set_convolution_pack(ad, p, wet, dry, linked) : false;
}

/* MOTOR KULLANILABILIR MI (king: SOUND_AVAILABLE).

Tembel kurulum yapiyor ve SONUCU bildiriyor, cunku bu sorunun tek
anlamli cevabi bu: oyun hicbir yerde init cagirmiyor (load/stream/
push_memory hepsi ayni satiri tasiyor), yani "henuz kurulmadi" ile
"kurulamaz" ancak denenerek ayrilir. Ses cihazi olmayan bir makinede
false doner ve cagiran sesten vazgecebilir. */
static bool tga_oyun_sound_available() {
	if (!g_tga_system) tga_engine_init();
	return g_tga_system != nullptr;
}

/* ARTIK SAPLAMA DEGIL: sesi mikserin grubuna tasiyor, mikser de bus'in
cocugu oldugu icin oyuncunun kaydiricisi ve uykunun duck'i zincirde
kaliyor. Gerekce ve olculen sinirlar tga_mikser.h'de. */
static bool tga_oyun_sound_set_mixer(tga_sound* s, tga_mixer* m) {
	return s ? s->set_mixer(m) : false;
}

/* SES BASINA ANAHTAR, kuresel olanla VE ile birlesiyor (tga_dsp.h). Havuz
bunu her dogumda yaziyor, yani sicak yolda: tek atomik yazma. */
static void tga_oyun_sound_set_hrtf(tga_sound* s, bool v) {
	if (s && s->space) s->space->hrtf.store(v, std::memory_order_relaxed);
}

/* Govdesi tga_uyum.h-de ve o baslik bundan SONRA geliyor; mikserin yayini
onu cagiriyor cunku konum yazmanin BUTUN isi (kuresel dinleyici, kaynak
konumu, pan/volume adimlari, okluzyon sorgusu) orada TEK yerde duruyor --
ikinci bir kopya cikarmak ayni hesabi iki yere yazmak olurdu. */
static bool tga_sound_set_position9(tga_sound* s,
	float lx, float ly, float lz, float sx, float sy, float sz,
	float rotation, float pan_step, float volume_step);

/* ---- MIKSERIN UYE DEFTERI VE YAYINI ----
 *
 * Gerekce tga_mikser.h'de: mikser kendi spatializer'ini TASIMIYOR, konumu ve
 * HRTF anahtarini uyelerinin KENDI kanal spatializer'ina yayiyor. Govdeler
 * burada cunku ikisi de tga_sound'un icine yaziyor. */
static void tga_mikser_uye_ekle(tga_mixer* m, tga_sound* s) {
	if (!m || !s) return;
	for (size_t i = 0; i < m->uyeler.size(); i++) {
		if (m->uyeler[i] == s) return;
	}
	m->uyeler.push_back(s);
	/* SONRADAN KATILAN DEVRALIYOR: mikserin niyeti varsa yeni uye hemen
	oraya oturuyor. Bir radyo istasyonuna yeni parca girdiginde onun da
	dogru yerden duyulmasi, bir mikser handle'inin isinin ta kendisi. */
	if (m->hrtf_var && s->space) {
		s->space->hrtf.store(m->hrtf_deger, std::memory_order_relaxed);
	}
	if (m->konum_var) {
		tga_sound_set_position9(s, m->k_lx, m->k_ly, m->k_lz,
			m->k_sx, m->k_sy, m->k_sz, m->k_rot, 1.0f, 1.0f);
	}
}

static void tga_mikser_uye_sil(tga_mixer* m, tga_sound* s) {
	if (!m) return;
	for (size_t i = 0; i < m->uyeler.size(); i++) {
		if (m->uyeler[i] == s) {
			m->uyeler.erase(m->uyeler.begin() + i);
			return;
		}
	}
	/* Cikan ses KONUMSUZLASTIRILMIYOR: son yazan kazanir kurali, ve bir sesi
	mikserden almak onu bulundugu yerden koparmak demek degil. */
}

void tga_mixer::set_hrtf(bool acik) {
	hrtf_var = true;
	hrtf_deger = acik;
	for (size_t i = 0; i < uyeler.size(); i++) {
		if (uyeler[i] && uyeler[i]->space) {
			uyeler[i]->space->hrtf.store(acik, std::memory_order_relaxed);
		}
	}
}

bool tga_mixer::set_position(float lx, float ly, float lz,
	float sx, float sy, float sz, float rotation) {
	konum_var = true;
	k_lx = lx; k_ly = ly; k_lz = lz;
	k_sx = sx; k_sy = sy; k_sz = sz; k_rot = rotation;
	/* Dinleyici KURESEL (tga_set_listener), yani bir kez yazilmasi yeterdi --
	ama set_position9 onu her uye icin yeniden yaziyor ve ayni degeri yazmak
	bedava. Kaynak konumu ve okluzyon uye basina, cunku zaten uyenin kendi
	anlik goruntusunde duruyor.
	Donus her zaman true: niyet saklaniyor ve SONRADAN katilan uyeler de
	devraliyor, yani "hic uye yok" bir basarisizlik degil. */
	for (size_t i = 0; i < uyeler.size(); i++) {
		if (uyeler[i]) {
			tga_sound_set_position9(uyeler[i], lx, ly, lz, sx, sy, sz,
				rotation, 1.0f, 1.0f);
		}
	}
	return true;
}

/* ARTIK SAPLAMA DEGIL: ses sohbetinin son halkasi. Govde tga_sound
icinde, gerekce tga_push.h'de. */
static bool tga_oyun_push_memory(tga_sound* s, const std::string& veri, bool sifirla,
	int oran, int kanal) {
	return s ? s->push_memory(veri, sifirla, oran, kanal) : false;
}
