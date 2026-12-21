#pragma once

/* PACK AND ENCRYPTION support, which is the prerequisite for everything else.
 *
 * The game's sounds are encrypted, so without this tg_audio runs and is
 * silent - and a silent game cannot show the artefact the capture was built to
 * find. The user's call: pack support with encryption is mandatory, because
 * testing the real sounds is the point.
 *
 * THE FORMAT IS READ FROM THE OLD ENGINE, THE CODE IS NOT. Nothing is copied
 * from king_audio_engine - that rule stands, and it was about its broken audio
 * path. A pack is an on-disk DATA FORMAT, and existing files have to keep
 * working, so the byte layout and the cipher are necessarily the same. They
 * were taken from king_common.h by reading the spec and writing this fresh.
 *
 * TWO CONTAINERS, and the distinction matters because the game leans on the
 * second one:
 *
 *   king_pack          a MAPK container file
 *   king_virtual_pack  a DIRECTORY of individually encrypted files
 *
 * The game's real sound source is the virtual pack: set_sound_pack() opens a
 * directory and hands it to set_default_pack, after which load("foo.ogg")
 * resolves through it (king_sound.h:760 picks the explicit pack or the default
 * one). So a directory of encrypted files is the common path, not the
 * exotic one.
 *
 * MAPK LAYOUT
 *   header, 32 bytes   magic 'MAPK' u32, version u16, flags u8 (bit0 =
 *                      encrypted), salt[16], reserved[9]
 *   payload            each entry's bytes at its own offset
 *   directory          count u32, then per entry: namelen u16, name,
 *                      offset u64, size u64
 *   footer, 12 bytes   directory offset u64, magic 'KPAM' u32, at EOF-12
 *
 * CIPHER
 *   byte at entry-relative position p is XORed with
 *       pwd[p % pwd.length] ^ (unsigned char)((p * 1664525 + 1013904223) >> 24)
 *   It is a pure function of the position, which is what makes random access
 *   and streaming possible at all. The salt is stored in the header and is
 *   NOT part of the cipher - worth stating, because a reader who assumed
 *   otherwise would decrypt to noise and blame the audio path.
 *   Position is relative to the ENTRY, not to the pack file: a whole-file read
 *   starts at 0 and a partial read starts at its own offset within the entry.
 */

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <vector>

static inline unsigned char tga_sifre_bayti(unsigned long long p, const std::string& pwd) {
	const size_t n = pwd.length();
	if (!n) return 0;
	const unsigned char taban = (unsigned char)pwd[(size_t)(p % n)];
	const std::uint32_t kaos = (std::uint32_t)(p * 1664525ull + 1013904223ull);
	return (unsigned char)(taban ^ (unsigned char)(kaos >> 24));
}

/* Decrypts in place. baslangic is the position of data[0] WITHIN THE ENTRY. */
static void tga_sifre_coz(char* data, size_t len, unsigned long long baslangic,
	const std::string& pwd) {
	const size_t n = pwd.length();
	if (!n || !len || !data) return;
	size_t pi = (size_t)(baslangic % n);
	std::uint32_t kaos = (std::uint32_t)(baslangic * 1664525ull + 1013904223ull);
	for (size_t i = 0; i < len; i++) {
		data[i] = (char)((unsigned char)data[i]
			^ (unsigned char)pwd[pi] ^ (unsigned char)(kaos >> 24));
		if (++pi == n) pi = 0;
		kaos += 1664525u;
	}
}

struct tga_pack_base {
	int ref = 1;
	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }
	virtual ~tga_pack_base() {}

	virtual bool acik() const = 0;
	virtual bool oku(const std::string& ad, std::vector<char>& cik) = 0;
	virtual bool var(const std::string& ad) = 0;
	virtual void liste(std::vector<std::string>& cik) = 0;

	/* ---- AKIS KAYNAGI: aralik okumasi, talep uzerine sifre cozme ----
	 *
	 * legacy_sound'un sekli (sound.cpp:563, BASS_StreamCreateFileUser +
	 * BASS_FILEPROCS): hicbir sey tumden cozulmuyor, hicbir sey tumden
	 * sifresi cozulmuyor, istenen ARALIK okunuyor. tga_sifre_coz bunun icin
	 * zaten hazirdi -- "baslangic is the position of data[0] WITHIN THE
	 * ENTRY" diyor ve o parametre bugune kadar her zaman sifirdi.
	 *
	 * Bir kaynak TEK bir ses tarafindan sahiplenilir ve onun omru boyunca
	 * yasar; FMOD'un geri cagrilari onu okuyor. */
	struct akis_kaynak {
		std::FILE* f = nullptr;
		/* Girdinin ilk baytinin DOSYA icindeki konumu. Klasor paketinde 0,
		MAPK'ta girdinin ofseti. */
		unsigned long long taban = 0;
		unsigned long long boyut = 0;
		/* Okuma SIRALI ve FMOD konumu bize soylemiyor, o yuzden kaynak
		kendisi tutuyor; userseek onu tasiyor. */
		unsigned long long konum = 0;
		std::string sifre;
		~akis_kaynak() { if (f) std::fclose(f); }
	};

	/* Kaynagi acar. Donen isaretcinin sahibi CAGIRAN. */
	virtual akis_kaynak* akis_ac(const std::string& ad) = 0;
	/* Esigin karar verebilmesi icin girdinin boyutu, dosyayi OKUMADAN.
	Bilinmiyorsa 0 doner ve esik onu kucuk sayar. */
	virtual unsigned long long boyut_tahmini(const std::string& ad) = 0;
};

/* Bir kaynaktan aralik okur ve YALNIZ o araligi cozer. Konum girdiye
goredir, dosyaya degil. */
static unsigned int tga_akis_oku(tga_pack_base::akis_kaynak* k,
	unsigned long long konum, void* cik, unsigned int len) {
	if (!k || !k->f || !cik || !len) return 0;
	if (konum >= k->boyut) return 0;
	const unsigned long long kalan = k->boyut - konum;
	if ((unsigned long long)len > kalan) len = (unsigned int)kalan;
	if (std::fseek(k->f, (long)(k->taban + konum), SEEK_SET) != 0) return 0;
	const size_t okunan = std::fread(cik, 1, len, k->f);
	if (okunan && !k->sifre.empty())
		tga_sifre_coz((char*)cik, okunan, konum, k->sifre);
	return (unsigned int)okunan;
}

/* SIFRELEME SIMETRIK: ayni cagri hem sifreler hem cozer (saf XOR). king bu
yuzden encrypt ve decrypt diye IKI isim veriyor ve ikisi de ayni islemi
yapiyor -- referans testi 02 bunu acikca olcuyor ("encrypting twice with the
same key is the identity"). Burada da tek govde var, iki isim ona bakiyor. */
static bool tga_dosya_sifrele(const std::string& kaynak, const std::string& hedef,
	const std::string& pwd) {
	std::FILE* f = std::fopen(kaynak.c_str(), "rb");
	if (!f) return false;
	std::fseek(f, 0, SEEK_END);
	const long boy = std::ftell(f);
	std::fseek(f, 0, SEEK_SET);
	if (boy < 0) { std::fclose(f); return false; }
	std::vector<char> ham((size_t)boy);
	const size_t okunan = ham.empty() ? 0 : std::fread(ham.data(), 1, ham.size(), f);
	std::fclose(f);
	if (okunan != ham.size()) return false;
	if (!pwd.empty() && !ham.empty()) tga_sifre_coz(ham.data(), ham.size(), 0, pwd);
	/* HEDEF KLASORU OLUSTURULMUYOR: olmayan bir klasore yazmak false doner ve
	cagiran sebebini gorur. Yol yaratmak sessiz bir yan etki olur ve bir yazim
	hatasini "neden calismadi" sorusuna cevirirdi. */
	std::FILE* o = std::fopen(hedef.c_str(), "wb");
	if (!o) return false;
	const bool ok = ham.empty() || std::fwrite(ham.data(), 1, ham.size(), o) == ham.size();
	std::fclose(o);
	return ok;
}

/* ---- a directory of individually encrypted files ---- */
struct tga_virtual_pack : tga_pack_base {
	std::string kok;
	std::string sifre;
	bool open_ok = false;

	/* olustur = "yoksa yarat". VARSAYILAN TRUE, cunku king'in sozlesmesi o ve
	 * paket URETEN araclar iki parametreyle cagiriyor.
	 *
	 * AMA KATILIK KAYBOLMUYOR, SAHIBI DEGISIYOR: olmayan bir klasoru yaratip
	 * true donmek OLCULMUS bir tuzak -- yanlis yol "basarili" raporluyor ve
	 * oyun gosterecek hicbir sey olmadan susuyor. O yuzden ucuncu parametre
	 * false ile KATI acilis duruyor ve OKUYAN taraf onu kullaniyor
	 * (extra_functions.nvgt set_sound_pack).
	 *
	 * Ustune oyunun ikinci agi var ve o daha genis: paket acildiktan sonra
	 * get_file_count() sifirsa paket KURULMUYOR. Kati acilisin hic
	 * yakalamadigi durumu da yakaliyor -- VAR OLAN ama yanlis/bos bir klasor. */
	bool open(const std::string& dizin, const std::string& pwd, bool olustur = true) {
		open_ok = false;
		kok.clear();
		sifre = pwd;
		std::error_code ec;
		if (!std::filesystem::exists(dizin, ec) || ec) {
			if (!olustur) return false;
			std::error_code ec2;
			std::filesystem::create_directories(dizin, ec2);
			if (ec2) return false;
		}
		if (!std::filesystem::is_directory(dizin, ec) || ec) return false;
		kok = dizin;
		open_ok = true;
		return true;
	}

	/* DISARIDAN ICERI: kaynak dosyayi okur, SIFRELER ve klasore yazar. Ic ad
	alt klasor tasiyabilir ("sfx/tone.wav"), o yuzden ara klasorler burada
	yaratiliyor -- bu bir YAZMA islemi, yani klasor yaratmak surpriz degil. */
	bool ekle_dosyadan(const std::string& kaynak, const std::string& ad) {
		if (!open_ok) return false;
		const std::string hedef = tam_yol(ad);
		std::error_code ec;
		std::filesystem::path ust = std::filesystem::path(hedef).parent_path();
		if (!ust.empty()) {
			std::filesystem::create_directories(ust, ec);
			if (ec) return false;
		}
		return tga_dosya_sifrele(kaynak, hedef, sifre);
	}

	bool ekle_bellekten(const std::string& veri, const std::string& ad) {
		if (!open_ok) return false;
		const std::string hedef = tam_yol(ad);
		std::error_code ec;
		std::filesystem::path ust = std::filesystem::path(hedef).parent_path();
		if (!ust.empty()) {
			std::filesystem::create_directories(ust, ec);
			if (ec) return false;
		}
		std::vector<char> ham(veri.begin(), veri.end());
		if (!sifre.empty() && !ham.empty()) tga_sifre_coz(ham.data(), ham.size(), 0, sifre);
		std::FILE* o = std::fopen(hedef.c_str(), "wb");
		if (!o) return false;
		const bool ok = ham.empty() || std::fwrite(ham.data(), 1, ham.size(), o) == ham.size();
		std::fclose(o);
		return ok;
	}

	bool sil(const std::string& ad) {
		if (!open_ok) return false;
		std::error_code ec;
		return std::filesystem::remove(tam_yol(ad), ec) && !ec;
	}

	std::uint64_t adet() {
		std::vector<std::string> a;
		liste(a);
		return (std::uint64_t)a.size();
	}
	std::string ad_indeks(std::uint64_t i) {
		std::vector<std::string> a;
		liste(a);
		if (i >= (std::uint64_t)a.size()) return std::string();
		return a[(size_t)i];
	}
	bool cikar(const std::string& ad, const std::string& hedef) {
		std::vector<char> ham;
		if (!oku(ad, ham)) return false;
		std::FILE* o = std::fopen(hedef.c_str(), "wb");
		if (!o) return false;
		const bool ok = ham.empty() || std::fwrite(ham.data(), 1, ham.size(), o) == ham.size();
		std::fclose(o);
		return ok;
	}

	void close() { open_ok = false; kok.clear(); sifre.clear(); }
	bool acik() const override { return open_ok; }

	std::string tam_yol(const std::string& ad) const {
		std::filesystem::path p(kok);
		p /= ad;
		return p.string();
	}

	bool var(const std::string& ad) override {
		if (!open_ok) return false;
		std::error_code ec;
		return std::filesystem::is_regular_file(tam_yol(ad), ec) && !ec;
	}

	bool oku(const std::string& ad, std::vector<char>& cik) override {
		cik.clear();
		if (!open_ok) return false;
		std::FILE* f = std::fopen(tam_yol(ad).c_str(), "rb");
		if (!f) return false;
		std::fseek(f, 0, SEEK_END);
		const long uzunluk = std::ftell(f);
		if (uzunluk <= 0) { std::fclose(f); return false; }
		std::fseek(f, 0, SEEK_SET);
		cik.resize((size_t)uzunluk);
		const size_t okunan = std::fread(cik.data(), 1, cik.size(), f);
		std::fclose(f);
		if (okunan != cik.size()) { cik.clear(); return false; }
		/* An empty password means the files are plain, which is a legitimate
		configuration and not a reason to fail. */
		if (!sifre.empty()) tga_sifre_coz(cik.data(), cik.size(), 0, sifre);
		return true;
	}

	unsigned long long boyut_tahmini(const std::string& ad) override {
		if (!open_ok) return 0;
		std::error_code ec;
		const auto b = std::filesystem::file_size(tam_yol(ad), ec);
		return ec ? 0ull : (unsigned long long)b;
	}

	/* Klasor paketinde her girdi kendi dosyasi, yani taban 0 ve sifre
	cozme konumu dosya konumuyla ayni. */
	akis_kaynak* akis_ac(const std::string& ad) override {
		if (!open_ok) return nullptr;
		std::FILE* f = std::fopen(tam_yol(ad).c_str(), "rb");
		if (!f) return nullptr;
		std::fseek(f, 0, SEEK_END);
		const long uzunluk = std::ftell(f);
		if (uzunluk <= 0) { std::fclose(f); return nullptr; }
		std::fseek(f, 0, SEEK_SET);
		akis_kaynak* k = new akis_kaynak();
		k->f = f;
		k->taban = 0;
		k->boyut = (unsigned long long)uzunluk;
		k->sifre = sifre;
		return k;
	}

	void liste(std::vector<std::string>& cik) override {
		cik.clear();
		if (!open_ok) return;
		std::error_code ec;
		for (std::filesystem::recursive_directory_iterator it(kok, ec), son;
			it != son && !ec; it.increment(ec)) {
			if (!it->is_regular_file(ec) || ec) continue;
			std::error_code ec2;
			std::filesystem::path goreli = std::filesystem::relative(it->path(), kok, ec2);
			if (ec2) continue;
			std::string s = goreli.generic_string();
			if (!s.empty()) cik.push_back(s);
		}
	}
};

/* ---- the MAPK container ---- */
struct tga_mapk_pack : tga_pack_base {
	struct giris {
		std::uint64_t offset = 0;
		std::uint64_t size = 0;
	};
	std::string yol;
	std::string sifre;
	bool sifreli = false;
	bool open_ok = false;
	std::map<std::string, giris> tablo;

	static const std::uint32_t MAGIC = 0x4B50414Du;
	static const std::uint32_t FOOTER_MAGIC = 0x4D41504Bu;
	static const std::uint64_t BASLIK = 32;

	/* DIZININ DOSYADAKI YERI = yuk alaninin SONU. Bir sonraki girdi tam
	buraya yaziliyor, dizin de onun arkasina. Yazma yolunun tek durum
	degiskeni bu. */
	std::uint64_t dizin_ofseti = BASLIK;
	/* Toplu kip: her eklemede dizini bastan yazmak O(n) -- 300 dosyalik bir
	paket kurmak bunu 300 kez oder. Toplu kipte yalnizca yuk yaziliyor, dizin
	end_batch'te BIR kez. */
	bool toplu = false;

	/* --- kucuk sayi yazicilari ---
	Bicim x86 LITTLE ENDIAN, cunku okuyan taraf memcpy ile okuyor ve VAR OLAN
	dosyalar eski motor tarafindan oyle yazilmis. Yazarken de ayni yolu
	kullaniyoruz: ikisi ayrisirsa eski paketler sessizce bozulur. */
	static void u16_yaz(std::FILE* f, std::uint16_t v) { std::fwrite(&v, 1, 2, f); }
	static void u32_yaz(std::FILE* f, std::uint32_t v) { std::fwrite(&v, 1, 4, f); }
	static void u64_yaz(std::FILE* f, std::uint64_t v) { std::fwrite(&v, 1, 8, f); }

	/* DIZIN VE ETIKET: dizin_ofseti'nden itibaren yazilir ve dosya tam
	orada biter. Her yazma isleminden sonra cagriliyor (toplu kipte yalniz
	end_batch'te). */
	bool dizin_yaz() {
		if (!open_ok) return false;
		std::FILE* f = std::fopen(yol.c_str(), "r+b");
		if (!f) return false;
		if (std::fseek(f, (long)dizin_ofseti, SEEK_SET) != 0) { std::fclose(f); return false; }
		u32_yaz(f, (std::uint32_t)tablo.size());
		for (std::map<std::string, giris>::const_iterator i = tablo.begin();
			i != tablo.end(); ++i) {
			u16_yaz(f, (std::uint16_t)i->first.size());
			if (!i->first.empty()) std::fwrite(i->first.data(), 1, i->first.size(), f);
			u64_yaz(f, i->second.offset);
			u64_yaz(f, i->second.size);
		}
		u64_yaz(f, dizin_ofseti);
		u32_yaz(f, FOOTER_MAGIC);
		const long son = std::ftell(f);
		std::fclose(f);
		if (son < 0) return false;
		/* Kisalan dosya: silme sonrasi dizin eskisinden kisa olabiliyor, o
		yuzden dosya buradan KESILIYOR -- yoksa eski dizinin kuyrugu dosyada
		kalir.

		!!! ONCE "paket bir daha acilmaz" diye yazmistim, VE BU DOGRU DEGIL !!!
		Olculdu (kesmeyi kaldiran mutasyon): paket yine aciliyor, cunku kalan
		kuyrugun sonunda ESKI ETIKET duruyor ve o etiket ayni dizin ofsetini
		tasiyor -- dizin yeri degismedigi icin eski etiket hala dogru yeri
		gosteriyor. Kesmenin gercek bedeli daha dar ama gercek: dosya olu
		baytlari SONSUZA KADAR tasir ve israf/boyut aritmetigi yalan olur
		(olculdu: sikistirma sonrasi beklenen fark 19 bayt iken 47 okundu).
		Yani bu satirin pini t_paket_yazma'daki ARITMETIK kontrol. */
		std::error_code ec;
		std::filesystem::resize_file(yol, (std::uintmax_t)son, ec);
		return !ec;
	}

	/* BOS BIR PAKET YARAT: baslik, bos dizin, etiket. */
	bool olustur(const std::string& dosya, const std::string& pwd) {
		close();
		std::FILE* f = std::fopen(dosya.c_str(), "wb");
		if (!f) return false;
		unsigned char h[32];
		std::memset(h, 0, sizeof(h));
		std::memcpy(h, &MAGIC, 4);
		const std::uint16_t surum = 1;
		std::memcpy(h + 4, &surum, 2);
		/* bayrak bit0 = sifreli. SALT ALANI SIFIR KALIYOR, ve bu kasitli:
		sifre konumun saf bir fonksiyonu ve salt'i KULLANMIYOR (bu dosyanin
		basligindaki not). Doldurmak, okuyan birine kullanildigini
		dusundururdu. */
		h[6] = pwd.empty() ? 0 : 1;
		const bool ok = std::fwrite(h, 1, sizeof(h), f) == sizeof(h);
		std::fclose(f);
		if (!ok) return false;
		yol = dosya;
		sifre = pwd;
		sifreli = !pwd.empty();
		dizin_ofseti = BASLIK;
		tablo.clear();
		open_ok = true;
		return dizin_yaz();
	}

	/* Varsayilan TRUE: bir kap dosyasi icin "yazmak uzere ac, yoksa yarat"
	olagan arsiv semantigi (king de oyle, referans testi 03 bunu bekliyor).
	Kati okuma icin ucuncu parametre false. */
	bool open(const std::string& dosya, const std::string& pwd, bool olustur_yoksa = true) {
		close();
		sifre = pwd;
		std::FILE* f = std::fopen(dosya.c_str(), "rb");
		/* YOKSA YARATMAK ACIKCA ISTENIYOR; gerekcesi sanal paketin open'inda
		(okuyan bir cagiran yanlis yolda sessizce basarili olmamali). */
		if (!f) return olustur_yoksa ? olustur(dosya, pwd) : false;

		/* Header first: a file that is not a pack must be rejected before any
		offset from it is trusted. */
		unsigned char h[32];
		if (std::fread(h, 1, sizeof(h), f) != sizeof(h)) { std::fclose(f); return false; }
		std::uint32_t magic = 0;
		std::memcpy(&magic, h, 4);
		if (magic != MAGIC) { std::fclose(f); return false; }
		sifreli = (h[6] & 1) != 0;

		/* Footer sits at the very end and carries the directory's position. */
		if (std::fseek(f, -12, SEEK_END) != 0) { std::fclose(f); return false; }
		unsigned char ft[12];
		if (std::fread(ft, 1, sizeof(ft), f) != sizeof(ft)) { std::fclose(f); return false; }
		std::uint64_t dir_offset = 0;
		std::uint32_t fmagic = 0;
		std::memcpy(&dir_offset, ft, 8);
		std::memcpy(&fmagic, ft + 8, 4);
		if (fmagic != FOOTER_MAGIC) { std::fclose(f); return false; }

		if (std::fseek(f, (long)dir_offset, SEEK_SET) != 0) { std::fclose(f); return false; }
		std::uint32_t adet = 0;
		if (std::fread(&adet, 1, 4, f) != 4) { std::fclose(f); return false; }
		for (std::uint32_t i = 0; i < adet; i++) {
			std::uint16_t n = 0;
			if (std::fread(&n, 1, 2, f) != 2) { std::fclose(f); return false; }
			std::string ad;
			ad.resize(n);
			if (n && std::fread(&ad[0], 1, n, f) != n) { std::fclose(f); return false; }
			giris g;
			if (std::fread(&g.offset, 1, 8, f) != 8) { std::fclose(f); return false; }
			if (std::fread(&g.size, 1, 8, f) != 8) { std::fclose(f); return false; }
			tablo[ad] = g;
		}
		std::fclose(f);
		yol = dosya;
		dizin_ofseti = dir_offset;
		open_ok = true;
		return true;
	}

	void close() {
		open_ok = false;
		tablo.clear();
		yol.clear();
		sifre.clear();
		sifreli = false;
		dizin_ofseti = BASLIK;
		toplu = false;
	}
	bool acik() const override { return open_ok; }

	bool var(const std::string& ad) override {
		return open_ok && tablo.find(ad) != tablo.end();
	}

	bool oku(const std::string& ad, std::vector<char>& cik) override {
		cik.clear();
		if (!open_ok) return false;
		std::map<std::string, giris>::const_iterator it = tablo.find(ad);
		if (it == tablo.end()) return false;
		std::FILE* f = std::fopen(yol.c_str(), "rb");
		if (!f) return false;
		if (std::fseek(f, (long)it->second.offset, SEEK_SET) != 0) {
			std::fclose(f);
			return false;
		}
		cik.resize((size_t)it->second.size);
		const size_t okunan = cik.empty() ? 0 : std::fread(cik.data(), 1, cik.size(), f);
		std::fclose(f);
		if (okunan != cik.size()) { cik.clear(); return false; }
		/* Position 0: the cipher counts from the start of the ENTRY, not of
		the pack file. */
		if (sifreli && !sifre.empty()) tga_sifre_coz(cik.data(), cik.size(), 0, sifre);
		return true;
	}

	unsigned long long boyut_tahmini(const std::string& ad) override {
		std::map<std::string, giris>::const_iterator it = tablo.find(ad);
		return (it == tablo.end()) ? 0ull : (unsigned long long)it->second.size;
	}

	/* MAPK tek kaplayici dosya, yani taban girdinin ofseti ve sifre cozme
	konumu GIRDIYE gore sayiliyor -- oku() ile ayni kural, orada 0 geciliyor
	cunku tum girdi bir kerede okunuyor. */
	akis_kaynak* akis_ac(const std::string& ad) override {
		if (!open_ok) return nullptr;
		std::map<std::string, giris>::const_iterator it = tablo.find(ad);
		if (it == tablo.end()) return nullptr;
		std::FILE* f = std::fopen(yol.c_str(), "rb");
		if (!f) return nullptr;
		akis_kaynak* k = new akis_kaynak();
		k->f = f;
		k->taban = it->second.offset;
		k->boyut = it->second.size;
		if (sifreli) k->sifre = sifre;
		return k;
	}

	void liste(std::vector<std::string>& cik) override {
		cik.clear();
		for (std::map<std::string, giris>::const_iterator i = tablo.begin();
			i != tablo.end(); ++i) {
			cik.push_back(i->first);
		}
	}

	/* --------------------------- YAZMA ---------------------------
	Yeni girdi DIZININ BULUNDUGU yere yaziliyor, dizin de onun arkasina
	tasiniyor. Yani ekleme O(girdi boyu); dizin yeniden yazilmasi O(n) ve
	toplu kip tam onu erteliyor.

	AYNI ADA IKINCI KEZ EKLEMEK: eski yuk oldugu yerde kalir ve ISRAF olur,
	tablo yeni yere bakar. Bastan yazmak dosyanin ortasini kaydirmak
	demekti; israf get_wasted_bytes ile GORUNUYOR ve compact() topluyor. */
	bool ekle_veri(const char* veri, size_t boy, const std::string& ad) {
		if (!open_ok || ad.empty() || ad.size() > 0xFFFF) return false;
		std::FILE* f = std::fopen(yol.c_str(), "r+b");
		if (!f) return false;
		if (std::fseek(f, (long)dizin_ofseti, SEEK_SET) != 0) { std::fclose(f); return false; }
		bool ok = true;
		if (boy) {
			if (sifreli && !sifre.empty()) {
				std::vector<char> ham(veri, veri + boy);
				tga_sifre_coz(ham.data(), ham.size(), 0, sifre);
				ok = std::fwrite(ham.data(), 1, ham.size(), f) == ham.size();
			} else {
				ok = std::fwrite(veri, 1, boy, f) == boy;
			}
		}
		std::fclose(f);
		if (!ok) return false;
		giris g;
		g.offset = dizin_ofseti;
		g.size = (std::uint64_t)boy;
		tablo[ad] = g;
		dizin_ofseti += (std::uint64_t)boy;
		return toplu ? true : dizin_yaz();
	}

	bool ekle_dosyadan(const std::string& kaynak, const std::string& ad) {
		if (!open_ok) return false;
		std::FILE* f = std::fopen(kaynak.c_str(), "rb");
		if (!f) return false;
		std::fseek(f, 0, SEEK_END);
		const long boy = std::ftell(f);
		std::fseek(f, 0, SEEK_SET);
		if (boy < 0) { std::fclose(f); return false; }
		std::vector<char> ham((size_t)boy);
		const size_t okunan = ham.empty() ? 0 : std::fread(ham.data(), 1, ham.size(), f);
		std::fclose(f);
		if (okunan != ham.size()) return false;
		return ekle_veri(ham.empty() ? nullptr : ham.data(), ham.size(), ad);
	}

	bool sil(const std::string& ad) {
		if (!open_ok) return false;
		std::map<std::string, giris>::iterator it = tablo.find(ad);
		if (it == tablo.end()) return false;
		tablo.erase(it);
		return toplu ? true : dizin_yaz();
	}

	bool cikar(const std::string& ad, const std::string& hedef) {
		std::vector<char> ham;
		if (!oku(ad, ham)) return false;
		std::FILE* o = std::fopen(hedef.c_str(), "wb");
		if (!o) return false;
		const bool ok = ham.empty() || std::fwrite(ham.data(), 1, ham.size(), o) == ham.size();
		std::fclose(o);
		return ok;
	}

	/* ISRAF HESAPLANIYOR, DEFTER TUTULMUYOR: yuk alani (dizin_ofseti -
	baslik) eksi girdilerin toplami. Ayri bir sayac tutmak ucuncu bir
	gercek kaynagi olurdu ve silme/ekleme/sikistirma yollarindan birinde
	unutulsa sessizce yanlis olurdu; bu ifade her zaman dogru. */
	unsigned long long israf() const {
		std::uint64_t toplam = 0;
		for (std::map<std::string, giris>::const_iterator i = tablo.begin();
			i != tablo.end(); ++i) {
			toplam += i->second.size;
		}
		const std::uint64_t yuk = (dizin_ofseti > BASLIK) ? (dizin_ofseti - BASLIK) : 0;
		return (yuk > toplam) ? (unsigned long long)(yuk - toplam) : 0ull;
	}

	/* SIKISTIRMA: girdileri yan yana yeni bir dosyaya kopyalar, sonra
	yerine koyar. Yuk SIFRELI kopyalaniyor -- cozup yeniden sifrelemek ayni
	baytlari verirdi ama iki kat is ve bir yuvarlanma riski olurdu.

	GECICI DOSYA UZERINDEN: yerinde sikistirma, yarida kesilen bir islemde
	paketi kullanilamaz birakir. Yeni dosya tamamlanmadan eskisine
	dokunulmuyor. */
	bool sikistir() {
		if (!open_ok) return false;
		if (israf() == 0) return true;
		const std::string gecici = yol + ".tgatmp";
		std::FILE* kaynak = std::fopen(yol.c_str(), "rb");
		if (!kaynak) return false;
		std::FILE* hedef = std::fopen(gecici.c_str(), "wb");
		if (!hedef) { std::fclose(kaynak); return false; }
		unsigned char h[32];
		bool ok = std::fread(h, 1, sizeof(h), kaynak) == sizeof(h)
			&& std::fwrite(h, 1, sizeof(h), hedef) == sizeof(h);
		std::map<std::string, giris> yeni_tablo;
		std::uint64_t imlec = BASLIK;
		std::vector<char> ara;
		for (std::map<std::string, giris>::const_iterator i = tablo.begin();
			ok && i != tablo.end(); ++i) {
			ara.resize((size_t)i->second.size);
			if (!ara.empty()) {
				ok = std::fseek(kaynak, (long)i->second.offset, SEEK_SET) == 0
					&& std::fread(ara.data(), 1, ara.size(), kaynak) == ara.size()
					&& std::fwrite(ara.data(), 1, ara.size(), hedef) == ara.size();
			}
			if (!ok) break;
			giris g;
			g.offset = imlec;
			g.size = i->second.size;
			yeni_tablo[i->first] = g;
			imlec += i->second.size;
		}
		std::fclose(kaynak);
		std::fclose(hedef);
		if (!ok) {
			std::error_code ec;
			std::filesystem::remove(gecici, ec);
			return false;
		}
		std::error_code ec;
		std::filesystem::rename(gecici, yol, ec);
		if (ec) {
			std::filesystem::remove(gecici, ec);
			return false;
		}
		tablo.swap(yeni_tablo);
		dizin_ofseti = imlec;
		return dizin_yaz();
	}

	/* !!! TOPLU KIP SURERKEN DOSYA DISKTE ACILAMAZ, VE BU YAPISAL !!!
	Yeni yuk tam DIZININ BULUNDUGU yere yaziliyor, yani etiket artik
	EOF-12'de degil ve open() onu bulamiyor. Olculdu: toplu kipin ortasinda
	ikinci bir tutamacla acmak false donuyor.

	Ertelenen sey yalnizca bir yazma degil, dosyanin GECERLILIGI. Sonucu:
	toplu kip surerken paketi baska kimse okumamali, ve surec o arada olurse
	paket acilamaz kalir (yuk saglam, dizin eksik). Paket URETEN bir arac
	icin kabul edilebilir -- paket yeniden kurulur -- ama oyun ici bir yolda
	kullanilmamali. t_paket_yazma bunu sozlesme olarak pinliyor. */
	bool toplu_basla() {
		if (!open_ok) return false;
		toplu = true;
		return true;
	}
	bool toplu_bitir() {
		if (!open_ok) return false;
		if (!toplu) return false;
		toplu = false;
		return dizin_yaz();
	}
	bool toplu_mu() const { return toplu; }

	/* Tipler king'in imzalariyla BIREBIR (uint64), cunku AngelScript'in
	yerel cagri sozlesmesi bildirilen tipin gercek C++ tipiyle ayni olmasini
	istiyor: uint64 diye bildirip unsigned int dondurmek yiginda cop verir. */
	std::uint64_t adet() const { return (std::uint64_t)tablo.size(); }
	/* SIRALI ADA GORE: tablo std::map, yani sira ADA gore ve her kosumda
	AYNI. Ekleme sirasini korumak icin ayri bir vektor gerekirdi ve hicbir
	cagiran onu istemiyor; belirlenimli olmasi yeter. */
	std::string ad_indeks(std::uint64_t i) const {
		if (i >= (std::uint64_t)tablo.size()) return std::string();
		std::map<std::string, giris>::const_iterator it = tablo.begin();
		std::advance(it, (std::ptrdiff_t)i);
		return it->first;
	}
};

/* The pack a load() with no explicit pack resolves through. The game sets it
 * once at startup (set_sound_pack -> set_default_pack) and every sound after
 * that comes from it, so this one pointer is what makes the game audible. */
static tga_pack_base* g_tga_default_pack = nullptr;

static void tga_set_default_pack_base(tga_pack_base* p) {
	if (g_tga_default_pack == p) return;
	if (p) p->add_ref();
	if (g_tga_default_pack) g_tga_default_pack->release();
	g_tga_default_pack = p;
}
