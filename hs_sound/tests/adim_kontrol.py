"""Asserts that pan_step and volume_step reach the audio, per sound.

Levels off the rendered files rather than values off a query: a query proves
the arithmetic and says nothing about whether the DSP reads the PER-SOUND
value, and per-sound is the whole requirement - the game runs several pools at
once with different settings (tg.nvgt:77-79 sets distpool alone).

The predictions come from legacy's law, so they are exact rather than
approximate:

    volume = 1 - d / (125 / volume_step),  gain_dB = volume*100 - 100

    d=125 volume_step=1.00  ->  volume 0      ->  SILENT
    d=125 volume_step=0.05  ->  volume 0.95   ->   -5 dB
    d= 50 volume_step=1.00  ->  volume 0.60   ->  -40 dB
    d= 50 volume_step=3.00  ->  volume -0.2   ->  SILENT

Silence against -5 dB is a 95 dB gap, which no tolerance can blur, and that is
deliberate: the cases are chosen so a wrong answer cannot look like a right one.
"""
import math
import sys

from wav_kontrol import oku

"""wav_kontrol.oku ORNEKLERI ZATEN +-1.0'a normalize ediyor (x / 32768.0).
Bir daha olceklemek 90.3 dB'lik bir kayma uretiyor -- ilk surum tam bunu yapti
ve 50 birimde beklenen -40 dB yerine -134.3 dB okudu.

Ve ton 0.5 genlikle uretiliyor, yani zayiflamasiz hali -6 dBFS. Zayiflamayi
mutlak dBFS ile ifade etmek malzemenin kendi seviyesini olcume karistirir, o
yuzden her sey KAYNAGIN kendi genligine gore veriliyor."""
KAYNAK_GENLIK = 0.5

"""OLCULEN DEGERLER YASANIN 2 dB USTUNDE, tutarli bicimde: -5 beklenen yerde
-3.0, -40 beklenen yerde -38.0. Sapma her iki durumda ayni oldugu icin yasada
degil olcumde: binaural efekt birim kazancli degil ve pencere TEPESI durağan
seviyeyi bir miktar asiyor. Esikler buna gore genis birakildi; daraltmak
yasayi degil HRTF'nin kazancini olcmeye calismak olur."""


def tepe_db(yol):
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None, None, None
    """The first 150 ms is skipped: the file has the sound's own 5 ms fade-in
    and the engine's ramp at the start, and neither is the steady level."""
    bas = int(0.15 * hiz) * kanal
    kesit = ornek[bas:]
    if not kesit:
        return None, None, None
    sol = max(abs(v) for v in kesit[0::kanal])
    sag = max(abs(v) for v in kesit[1::kanal]) if kanal > 1 else sol
    tepe = max(sol, sag)
    db = -200.0 if tepe <= 0 else 20.0 * math.log10(tepe / KAYNAK_GENLIK)
    return db, sol, sag


def main():
    gecen = basarisiz = 0

    def oku_db(ad):
        db, sol, sag = tepe_db("out/24_%s.wav" % ad)
        return db, sol, sag

    print("--- volume_step")
    db_bir, _, _ = oku_db("vs_bir")
    db_kucuk, _, _ = oku_db("vs_kucuk")
    if db_bir is None or db_kucuk is None:
        print("FAIL render okunamadi")
        return 1
    print("   125 birim, volume_step 1.00: %.1f dB" % db_bir)
    print("   125 birim, volume_step 0.05: %.1f dB  (yasadan beklenen -5)" % db_kucuk)

    """volume_step 1 at the range edge is exactly zero gain, so this file has
    to be digital silence - the control that proves the other reading is the
    parameter and not the material."""
    if db_bir < -80.0:
        print("OK   volume_step 1.00 menzil kenarinda sessiz")
        gecen += 1
    else:
        print("FAIL volume_step 1.00 menzil kenarinda sessiz DEGIL (%.1f dB)" % db_bir)
        basarisiz += 1

    if -9.0 < db_kucuk < -1.0:
        print("OK   volume_step 0.05 menzili 2500'e cikardi (%.1f dB)" % db_kucuk)
        gecen += 1
    else:
        print("FAIL volume_step 0.05 beklenen -5 dB civarinda degil (%.1f dB)" % db_kucuk)
        basarisiz += 1

    db_b50, _, _ = oku_db("vs_buyuk")
    db_1_50, _, _ = oku_db("vs_bir_50")
    print("   50 birim, volume_step 1.00: %.1f dB  (beklenen -40)" % db_1_50)
    print("   50 birim, volume_step 3.00: %.1f dB  (menzil 41.7, beklenen sessiz)" % db_b50)
    if db_b50 < -80.0 and db_1_50 > -60.0:
        print("OK   volume_step 3.00 menzili daralttti, 1.00 hala tasiyor")
        gecen += 1
    else:
        print("FAIL volume_step buyuk/kucuk ayrimi yok (%.1f vs %.1f dB)" % (db_b50, db_1_50))
        basarisiz += 1

    print("--- pan_step")
    _, sol1, sag1 = oku_db("ps_bir")
    _, sol2, sag2 = oku_db("ps_kucuk")
    if sol1 is None or sol2 is None:
        print("FAIL pan_step renderlari okunamadi")
        return 1

    def kanal_farki_db(sol, sag):
        if sol <= 0 or sag <= 0:
            return 99.0
        return abs(20.0 * math.log10(float(sol) / float(sag)))

    f1 = kanal_farki_db(sol1, sag1)
    f2 = kanal_farki_db(sol2, sag2)
    print("   3 birim, pan_step 1.0 (karisma 1.00): kanal farki %.1f dB" % f1)
    print("   3 birim, pan_step 0.2 (karisma 0.20): kanal farki %.1f dB" % f2)
    """A lower blend leaves more of the signal unspatialised, so the two ears
    stay closer together. The direction of the inequality is the claim; its
    size depends on the HRTF and is not something to pin."""
    if f1 > f2 + 1.0:
        print("OK   pan_step 0.2 karismayi dusurdu (kanallar birbirine yakin)")
        gecen += 1
    else:
        print("FAIL pan_step karismayi degistirmedi (%.1f vs %.1f dB)" % (f1, f2))
        basarisiz += 1

    print("--- ses basina")
    db_iki, _, _ = oku_db("ikisi")
    print("   ayni konumda iki ses (0.05 ve 1.00): %.1f dB" % db_iki)
    """b is silent at 125 with volume_step 1, so anything in this file is a's -
    which can only happen if the scalar is stored per sound rather than
    globally, where the last writer would win."""
    if db_iki is not None and -9.0 < db_iki < -1.0:
        print("OK   parametre ses basina (global olsaydi son yazan kazanirdi)")
        gecen += 1
    else:
        print("FAIL ses basina degil (%.1f dB)" % (db_iki if db_iki is not None else -999))
        basarisiz += 1

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
