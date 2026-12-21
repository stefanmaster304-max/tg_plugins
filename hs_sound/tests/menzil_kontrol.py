"""Asserts that nothing leaks in from beyond the audible range.

The direct effect interpolates its gain, which is what keeps a moving source
free of staircases. The same property is a hazard at the start of a sound: if
the effect's internal gain began at unity and glided toward the requested
value, a source beyond the audible range would burst at full level for the
length of the glide. That is leakage from something that should never be
heard.

Measured instead of assumed, in both directions:
  A  starts out of range -> must be silent from the very first block
  B  starts in range     -> the reference for what full level is
  C  starts out of range, moves in -> silent, then a glide with no step
"""
import math
import sys

from wav_kontrol import oku

GENLIK = 0.25
FREKANS = 440.0


def kolon(yol):
    kanal, hiz, ornek = oku(yol)
    return ornek[0::kanal], hiz


def tepe(kol):
    return max((abs(x) for x in kol), default=0.0)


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

    a, hiz = kolon("out/08b_A.wav")
    b, _ = kolon("out/08b_B.wav")
    c, _ = kolon("out/08b_C.wav")

    tb = tepe(b)
    ta = tepe(a)
    print("     menzil ici tepe %.6f, menzil disi tepe %.6f" % (tb, ta))
    kontrol(tb > 0.1, "menzil icindeki kaynak duyulur (referans)")
    kontrol(ta == 0.0, "menzil disinda baslayan kaynak TAM sessiz")

    """The burst, if it existed, would be at the very start - so the first
    150 ms is checked on its own rather than trusting the whole-file peak."""
    pen = int(hiz * 0.15)
    kontrol(tepe(a[:pen]) == 0.0, "ilk 150 ms de sessiz (patlama yok)")

    """C: silent before the move, audible after, and no step anywhere."""
    """tga_render(300) renders 28 blocks = 14336 samples = 298.67 ms, not
    300 ms, so a 0.30 s window reached 63 samples past the transition and into
    the glide. It passed only because of the one-or-two-block head offset
    FMOD's wavwriter adds. Derived from the block size instead of the
    requested milliseconds."""
    gecis = (int(hiz * 0.300) // 512) * 512
    kontrol(tepe(c[:gecis - 1]) == 0.0, "menzil disindayken sessiz")
    kontrol(tepe(c[gecis:]) > 0.1, "menzile girdikten sonra duyulur")

    mesru = GENLIK * 2.0 * math.pi * FREKANS / hiz
    en = 0.0
    nerede = 0
    for j in range(1, len(c)):
        d = abs(c[j] - c[j - 1])
        if d > en:
            en = d
            nerede = j
    print("     menzile girerken en buyuk atlama %.4f @ %.1f ms, mesru %.4f"
          % (en, 1000.0 * nerede / hiz, mesru))
    kontrol(en <= 2.0 * mesru, "menzile giris basamak uretmiyor")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
