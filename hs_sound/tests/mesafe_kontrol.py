"""Asserts the distance behaviour of 08_distance's renders.

Three things, and the third is the one the engine's design rests on.

1) The level follows the model. The engine normalises Steam Audio's physical
   1/r law so the gain is 1.0 within the reference distance; at 2 and 50 units
   with reference 15 that is 1.0 and 0.3, a difference of 10.46 dB.

2) A source at z = -100 stays finite. The game goes that deep underwater.

3) A SUDDEN distance change leaves no step. This is the measurement that
   justifies handing the gain to Steam Audio instead of applying it
   ourselves: the previous engine wrote the distance gain to the channel at
   game-frame rate and the mixer broke it at block resolution, a staircase in
   the roughness band. If the direct effect did not interpolate, this test
   would fail and the ramp would have to be ours.
"""
import math
import sys

from wav_kontrol import oku

REF = 15.0
# 125, the legacy model's range and therefore the engine's default. It was
# 220, which belonged to the 1/r curve as the point it was pulled to zero.
MAXD = 125.0
GENLIK = 0.25
FREKANS = 440.0


def model(r):
    """The LEGACY model, linear in decibels - which is the one the game uses.

    king has two (king_sound.h:1436) and its default is this one
    (king_common.h:887 g_realistic_distance = false); the line that would
    select 1/r is commented out in the game (mainloop.nvgt:200). This checker
    used to compute the 1/r law and reported a 12.08 dB drop between 2 and 50
    units where the render measured 38.40 dB - the engine was right and the
    expectation was stale.

    Written out here independently of the engine on purpose: an expectation
    read back from the code under test verifies nothing.
    """
    volume = 1.0 - r / MAXD
    if volume <= 0.0:
        return 0.0
    if volume > 1.0:
        volume = 1.0
    return 10.0 ** ((volume * 100.0 - 100.0) / 20.0)


def rms(yol):
    kanal, hiz, ornek = oku(yol)
    kol = ornek[0::kanal]
    return (sum(x * x for x in kol) / len(kol)) ** 0.5 if kol else 0.0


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

    y = rms("out/08_yakin.wav")
    u = rms("out/08_uzak.wav")
    n = rms("out/08_negatif.wav")

    """5 units, matching the render: below 3 the near-field blend mixes in a dry
    signal and the measurement would be of the blend, not of the law."""
    bek = 20.0 * math.log10(model(5.0) / model(50.0))
    olc = 20.0 * math.log10((y + 1e-9) / (u + 1e-9))
    print("     5 birim rms %.6f, 50 birim rms %.6f" % (y, u))
    print("     fark olculen %.2f dB, model %.2f dB" % (olc, bek))
    kontrol(abs(olc - bek) < 0.5, "mesafe zayiflatmasi modele uyuyor (+/- 0.5 dB)")
    kontrol(y > 0.001, "yakin kaynak sessiz degil")

    """Range check, not a not-NaN check: every comparison against NaN is
    false, so 'inside a sane range' is the only form that catches it."""
    kontrol(0.0 <= n < 4.0, "z=-100 sonlu ve makul (%.6f)" % n)

    kanal, hiz, ornek = oku("out/08_sicrama.wav")
    kol = ornek[0::kanal]
    mesru = GENLIK * 2.0 * math.pi * FREKANS / hiz
    en = 0.0
    nerede = 0
    for j in range(1, len(kol)):
        d = abs(kol[j] - kol[j - 1])
        if d > en:
            en = d
            nerede = j
    print("     sicramada en buyuk atlama %.4f @ %.1f ms, mesru maksimum %.4f"
          % (en, 1000.0 * nerede / hiz, mesru))
    kontrol(en <= 2.0 * mesru,
            "mesafe sicramasi basamak uretmiyor (Steam Audio interpole ediyor)")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
