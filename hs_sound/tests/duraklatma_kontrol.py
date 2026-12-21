"""Measures what pause costs: damage to other sources, and a step in its own.

Pause is the operation the game performs constantly - msound pauses a moving
source whenever msound_audible turns false - so a defect here is heard far
more often than one in stop. And stop is why this is measured at all:
FMOD_Channel_SetDelay looked harmless and shifted every other channel by 32
samples.

A: an integer identity against a render where nothing pauses. Not a tolerance -
a tolerance passes a sample shift, since a shifted sine is still a sine.

B: a step check on the paused source's own output, with the threshold derived
from the signal's own peak rather than chosen. A pause freezes the waveform
wherever it is, which is the same shape of defect as the abrupt stop that
measured 0.4754 against a legitimate 0.0484 and that the user heard every time.
"""
import array
import math
import sys
import wave

FREKANS = 440.0
BLOK = 512


def al(yol):
    w = wave.open(yol, 'rb')
    kanal, hiz, n = w.getnchannels(), w.getframerate(), w.getnframes()
    t = array.array('h')
    t.frombytes(w.readframes(n))
    w.close()
    return [[t[i] for i in range(k, len(t), kanal)] for k in range(kanal)], hiz


def en_iyi_kayma(a, b, bas, bit):
    sonuc = None
    for kay in range(-160, 161):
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

    print("A) duraklatma baska kaynagi bozuyor mu")
    ref, hiz = al("out/14_ref.wav")
    tepe = max(max(abs(x) for x in ref[0]), max(abs(x) for x in ref[1]))
    print("     referans tepe %d" % tepe)
    kontrol(tepe > 300, "hayatta kalan kaynak duyulur (referans)")

    for ad, dosya in (("bir kaynak", "out/14_bir.wav"), ("400 kaynak", "out/14_cok.wav")):
        k, _ = al(dosya)
        n = min(len(ref[0]), len(k[0]))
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
                kay = en_iyi_kayma(ref[1], k[1], bas, min(n - 160, bas + 2048))
                print("     %s: sonrasinda en iyi kayma %+d (RMS %.3f)" % (ad, kay[0], kay[1]))
        kontrol(ayrilma < 0,
                "%s duraklayinca hayatta kalan kaynak BIREBIR ayni" % ad)

    print("")
    print("B) duyulur bir kaynagi duraklatmak basamak uretiyor mu")
    y, hiz2 = al("out/14_duyulur.wav")
    sag = y[1]
    duraklama = (int(hiz2 * 0.300) // BLOK) * BLOK
    devam = (int(hiz2 * 0.600) // BLOK) * BLOK
    print("     duraklama ~%.1f ms, devam ~%.1f ms"
          % (1000.0 * duraklama / hiz2, 1000.0 * devam / hiz2))

    onces = sag[BLOK:duraklama]
    ptepe = max((abs(x) for x in onces), default=0)
    print("     duraklama oncesi tepe %d" % ptepe)
    kontrol(ptepe > 300, "duraklamadan once duyulur")

    mesru = ptepe * 2.0 * math.pi * FREKANS / hiz2
    print("     mesru ornek basi egim %.1f" % mesru)

    en = 0
    nerede = 0
    for j in range(1, len(sag)):
        d = abs(sag[j] - sag[j - 1])
        if d > en:
            en, nerede = d, j
    print("     en buyuk atlama %d @ %.2f ms = mesrunun %.1f kati"
          % (en, 1000.0 * nerede / hiz2, en / mesru if mesru else 0))
    kontrol(en <= 2.0 * mesru, "duraklatma/devam basamak uretmiyor")

    """Silence while paused is the point of pausing - asserted so a pause that
    merely lowered the volume would not pass."""
    """The window starts AFTER the fade, not one block after the request.
    Measured envelope: block 28 (the request) is still at full level, block
    29 carries the fade tail at 1438, and block 30 onward is exactly zero -
    the fade starts a block late because the clock read on the game thread
    belongs to a block the mixer has already rendered. The first version of
    this check began inside that tail and called the engine broken for it."""
    sonum = int(hiz2 * 10 / 1000)
    ic_bas = duraklama + sonum + 3 * BLOK
    ic = sag[ic_bas:devam - BLOK]
    itepe = max((abs(x) for x in ic), default=0)
    print("     duraklamisken tepe %d (pencere %.1f ms den itibaren)"
          % (itepe, 1000.0 * ic_bas / hiz2))
    kontrol(itepe == 0, "duraklamisken TAM sessiz")

    sonra = sag[devam + BLOK:]
    stepe = max((abs(x) for x in sonra), default=0)
    print("     devam sonrasi tepe %d" % stepe)
    kontrol(stepe > 300, "devam ettikten sonra yine duyulur")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
