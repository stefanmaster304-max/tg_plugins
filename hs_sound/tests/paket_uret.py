"""Builds the pack fixtures: an encrypted folder and a MAPK container.

Self-contained on purpose. The game's real key lives in client/config.nvgt,
which is deliberately kept out of the repository, so a test that needed it
could not run anywhere else and would put a secret in the suite. These
fixtures use a key of their own, which tests the same code path.

The cipher and the container layout were taken from king_common.h by reading
the format - existing packs have to keep working - and reimplemented. This
generator is an INDEPENDENT implementation of the same spec: if it and the C++
disagree, one of them has misread it, which is exactly what a fixture should
be able to catch. The spec itself was already checked against the game's own
sounds: 40 of 40 real files decrypt to valid 'OggS' headers.

MAPK layout
  header  32 bytes  magic 'MAPK' u32, version u16, flags u8 (bit0 encrypted),
                    salt[16], reserved[9]
  payload           each entry's bytes at its own offset
  directory         count u32, then namelen u16, name, offset u64, size u64
  footer  12 bytes  directory offset u64, magic 'KPAM' u32

Cipher: byte at ENTRY-relative position p is XORed with
  pwd[p % len(pwd)] ^ ((p * 1664525 + 1013904223) >> 24 & 0xFF)
"""
import os
import struct

ANAHTAR = "tga-test-key-1234"
KLASOR = "audio/paket"
KAPSAYICI = "audio/paket.mapk"
KAYNAKLAR = ["tone440_st_48k_10s.wav", "gurultu_st_48k_10s.wav"]


def sifre_coz(veri, baslangic, pwd):
    """Symmetric: the same call encrypts and decrypts."""
    n = len(pwd)
    if not n:
        return veri
    cik = bytearray(veri)
    pi = baslangic % n
    kaos = (baslangic * 1664525 + 1013904223) & 0xFFFFFFFF
    for i in range(len(cik)):
        cik[i] ^= (pwd[pi] ^ ((kaos >> 24) & 0xFF)) & 0xFF
        pi += 1
        if pi == n:
            pi = 0
        kaos = (kaos + 1664525) & 0xFFFFFFFF
    return bytes(cik)


def main():
    pwd = ANAHTAR.encode("utf-8")
    os.makedirs(KLASOR, exist_ok=True)
    icerik = {}
    for ad in KAYNAKLAR:
        kaynak = os.path.join("audio", ad)
        if not os.path.exists(kaynak):
            print("kaynak yok, atlandi:", kaynak)
            continue
        ham = open(kaynak, "rb").read()
        icerik[ad] = ham
        """Each file in the folder is encrypted on its own, from position 0 -
        the virtual pack is a directory of individually encrypted files, not a
        container."""
        with open(os.path.join(KLASOR, ad), "wb") as f:
            f.write(sifre_coz(ham, 0, pwd))
        print("klasore yazildi: %s/%s (%d bayt)" % (KLASOR, ad, len(ham)))

    """A plaintext copy as well, so a test can prove the pack path is what
    decrypted the other one rather than FMOD being lenient."""
    duz = os.path.join(KLASOR, "duz_" + KAYNAKLAR[0])
    if KAYNAKLAR[0] in icerik:
        open(duz, "wb").write(icerik[KAYNAKLAR[0]])
        print("duz kopya: %s" % duz)

    if not icerik:
        print("kaynak bulunamadi, kapsayici yazilmadi")
        return

    with open(KAPSAYICI, "wb") as f:
        f.write(struct.pack("<IHB", 0x4B50414D, 1, 1))
        f.write(b"\x00" * 16)
        f.write(b"\x00" * 9)
        tablo = []
        for ad, ham in icerik.items():
            offset = f.tell()
            f.write(sifre_coz(ham, 0, pwd))
            tablo.append((ad, offset, len(ham)))
        dir_offset = f.tell()
        f.write(struct.pack("<I", len(tablo)))
        for ad, offset, boy in tablo:
            b = ad.encode("utf-8")
            f.write(struct.pack("<H", len(b)))
            f.write(b)
            f.write(struct.pack("<QQ", offset, boy))
        f.write(struct.pack("<QI", dir_offset, 0x4D41504B))
    print("kapsayici yazildi: %s (%d giris, dizin %d)"
          % (KAPSAYICI, len(tablo), dir_offset))


if __name__ == "__main__":
    main()
