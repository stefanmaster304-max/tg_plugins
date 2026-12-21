"""Asserts that tearing down a crowd of sources does not step the output.

The user hears one pop at the moment a crowd is torn down. Three device-side
explanations were measured and eliminated (drain blocking, virtual-channel
revival, the pass-through fallback), which leaves the teardown itself: a 10 ms
fade per channel, 400 of them set up in one loop. A fade whose start clock has
already passed does not fade - the channel stops abruptly.

An abrupt stop is a sample-level discontinuity, so it is measured here rather
than guessed at from a description.

The threshold is derived from the signal itself, not chosen. A 440 Hz sine of
peak A cannot move faster than A * 2*pi*f / rate between samples; anything
past twice that is not the waveform, it is a seam. Picking a fixed number
instead would make this test pass or fail on the volume setting.
"""
import math
import sys

from wav_kontrol import oku

FREKANS = 440.0
KAPANIS_MS = 300.0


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

    kanal, hiz, ornek = oku("out/11_toplu.wav")
    kontrol(kanal == 2, "cikti stereo")
    sol = ornek[0::kanal]
    sag = ornek[1::kanal]
    kontrol(len(sol) > 0, "cikti bos degil")

    """The close lands on a block boundary, not on the requested millisecond:
    tga_render renders whole 512-sample blocks. Deriving the index from the
    block size is what keeps the window from straddling the transition - the
    same mistake menzil_kontrol.py already had to be corrected for."""
    blok = 512
    kapanis = (int(hiz * KAPANIS_MS / 1000.0) // blok) * blok
    kontrol(len(sol) > kapanis + blok, "kapanis noktasi dosyanin icinde")

    """Reference peak from the crowd window, excluding the first block: the
    very start of a render carries the engine's own ramp-up."""
    onces = sol[blok:kapanis] + sag[blok:kapanis]
    tepe = max((abs(x) for x in onces), default=0.0)
    print("     kalabalik tepesi %.6f" % tepe)
    kontrol(tepe > 0.01, "kalabalik duyulur seviyede (referans)")

    mesru = tepe * 2.0 * math.pi * FREKANS / hiz
    print("     mesru ornek basi egim %.6f" % mesru)

    """Measured across the whole file, both channels, so a seam anywhere is
    caught - but the location is reported, because a step AT the close is the
    hypothesis and a step elsewhere would be a different bug."""
    en = 0.0
    nerede = 0
    hangi = ""
    for ad, kol in (("sol", sol), ("sag", sag)):
        for j in range(1, len(kol)):
            d = abs(kol[j] - kol[j - 1])
            if d > en:
                en, nerede, hangi = d, j, ad
    print("     en buyuk atlama %.6f  @ %.2f ms  (%s)  mesrunun %.1f kati"
          % (en, 1000.0 * nerede / hiz, hangi, (en / mesru) if mesru else 0.0))
    print("     kapanis anı      @ %.2f ms" % (1000.0 * kapanis / hiz))

    kontrol(en <= 2.0 * mesru, "toplu kapatma basamak uretmiyor")

    """The marker must survive the teardown. A 'no step' result would be
    trivially true if everything went silent, so this is asserted and not
    assumed."""
    son = sol[kapanis + blok * 4:] + sag[kapanis + blok * 4:]
    son_tepe = max((abs(x) for x in son), default=0.0)
    print("     kapanistan sonraki tepe %.6f" % son_tepe)
    kontrol(son_tepe > 0.001, "isaret kapanistan sonra hala caliyor")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
