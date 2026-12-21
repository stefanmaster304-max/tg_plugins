"""Asserts that RAMPA removes the gain step and that the detector can see one.

The second half is the point. A test that only checked "RAMPA is smooth" would
pass equally well on a detector that cannot see a step at all, and this project
has shipped three such detectors against the crackle before noticing. So DUZ is
rendered alongside and must come out DIRTY: legacy's exact method, flat gain on
a floored distance, measured in legacy itself at 4.87 and here as the control.

The measure is the largest sample-to-sample jump as a multiple of the largest
jump the signal could make at its LOCAL amplitude - level-independent, because
the source is moving away and a fixed threshold would go slack exactly where
the signal gets quiet. For a 0.8 dB step on 110 Hz material the prediction is
6.11; legacy measured 4.87 and our DUZ 5.06, the shortfall being that a step
landing near a zero crossing displaces almost nothing.
"""
import sys

from mesafe_basamak_kontrol import analiz
from wav_kontrol import oku

FREKANS = 110.0
"""RAMPA spreads the step over a block, so what is left is the waveform's own
motion; 2.0 leaves room for the window-sampled local amplitude without
admitting a real step, which reads above 4."""
TEMIZ = 2.0
KIRLI = 3.0


def olc(yol):
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None
    en = 0.0
    for c in range(kanal):
        oran, _, _, _, _ = analiz(ornek[c::kanal], hiz, FREKANS)
        en = max(en, oran)
    return en


def main():
    gecen = basarisiz = 0

    duz = olc("out/22_basamak_duz.wav")
    rampa = olc("out/22_basamak_rampa.wav")
    if duz is None or rampa is None:
        print("FAIL render okunamadi")
        return 1

    print("   DUZ   (legacy birebir) oran %.2f" % duz)
    print("   RAMPA                  oran %.2f" % rampa)

    """POSITIVE CONTROL FIRST: if this fails, every clean verdict below is
    meaningless and the detector is what needs fixing, not the engine."""
    if duz > KIRLI:
        print("OK   dedektor basamagi goruyor (DUZ %.2f > %.1f)" % (duz, KIRLI))
        gecen += 1
    else:
        print("FAIL dedektor basamagi GORMUYOR (DUZ %.2f <= %.1f) - temiz sonuclar anlamsiz"
              % (duz, KIRLI))
        basarisiz += 1

    if rampa < TEMIZ:
        print("OK   RAMPA basamagi kaldiriyor (%.2f < %.1f)" % (rampa, TEMIZ))
        gecen += 1
    else:
        print("FAIL RAMPA'da basamak var (%.2f >= %.1f)" % (rampa, TEMIZ))
        basarisiz += 1

    if duz > rampa * 2.0:
        print("OK   iki mod ayirt edilebilir (%.2f vs %.2f)" % (duz, rampa))
        gecen += 1
    else:
        print("FAIL iki mod ayirt edilemiyor (%.2f vs %.2f)" % (duz, rampa))
        basarisiz += 1

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
