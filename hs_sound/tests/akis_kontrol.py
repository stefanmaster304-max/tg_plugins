"""Asserts that stopping a silent source leaves a surviving source untouched.

The three renders differ only in how many out-of-range sources stop. Those
sources are silent throughout - beyond the 220-unit maximum before, during and
after their stop - so the surviving source's output must be identical in all
three. Not similar: identical, sample for sample.

The assertion is an integer identity on purpose. A tolerance would pass a
shifted stream, and a shift is exactly the defect: traced to
FMOD_Channel_SetDelay, the survivor ended up permanently 32 samples late while
remaining bit-identical at that lag, which is a step in the stream and audible
as a click on tonal material.

A lag scan runs when the identity fails, because "how far did it move" is the
first thing worth knowing and a 440 Hz tone's period (109.09 samples) makes a
naive eyeball comparison useless.
"""
import array
import sys
import wave

KAY_ARAMA = 160


def al(yol):
    w = wave.open(yol, 'rb')
    kanal, hiz, n = w.getnchannels(), w.getframerate(), w.getnframes()
    t = array.array('h')
    t.frombytes(w.readframes(n))
    w.close()
    return [[t[i] for i in range(k, len(t), kanal)] for k in range(kanal)], hiz


def en_iyi_kayma(a, b, bas, bit):
    sonuc = None
    for kay in range(-KAY_ARAMA, KAY_ARAMA + 1):
        if bas + kay < 0 or bit + kay > len(b):
            continue
        t = 0
        for j in range(bas, bit):
            d = b[j + kay] - a[j]
            t += d * d
        r = (float(t) / (bit - bas)) ** 0.5
        if sonuc is None or r < sonuc[1]:
            sonuc = (kay, r)
    return sonuc


def main():
    gecen = basarisiz = 0

    def kontrol(kosul, ad):
        nonlocal gecen, basarisiz
        if kosul:
            gecen += 1
            print("OK   " + ad)
        else:
            basarisiz += 1
            print("FAIL " + ad)

    ref, hiz = al("out/12_ref.wav")
    kontrol(len(ref) == 2, "referans stereo")

    """A loud reference first: an identity between two silent files would pass
    while proving nothing at all."""
    tepe = max(max(abs(x) for x in ref[0]), max(abs(x) for x in ref[1]))
    print("     referans tepe %d" % tepe)
    kontrol(tepe > 300, "hayatta kalan kaynak gercekten duyulur")

    for ad, dosya in (("bir kaynak", "out/12_bir.wav"), ("400 kaynak", "out/12_cok.wav")):
        k, _ = al(dosya)
        n = min(len(ref[0]), len(k[0]))
        kontrol(len(k[0]) == len(ref[0]),
                "%s: dosya uzunlugu referansla ayni" % ad)

        """First index where any channel disagrees - the event's fingerprint."""
        ayrilma = -1
        for j in range(n):
            if k[0][j] != ref[0][j] or k[1][j] != ref[1][j]:
                ayrilma = j
                break
        if ayrilma < 0:
            print("     %s: hicbir ornekte ayrilma yok" % ad)
        else:
            print("     %s: ilk ayrilma ornek %d (%.2f ms)"
                  % (ad, ayrilma, 1000.0 * ayrilma / hiz))
            bas = min(n - 2048, ayrilma + 2048)
            if bas > 0:
                kay = en_iyi_kayma(ref[1], k[1], bas, min(n - KAY_ARAMA, bas + 2048))
                print("     %s: ayrilmadan sonra en iyi kayma %+d (RMS %.3f)"
                      % (ad, kay[0], kay[1]))
        kontrol(ayrilma < 0,
                "%s durdugunda hayatta kalan kaynak BIREBIR ayni kaliyor" % ad)

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
