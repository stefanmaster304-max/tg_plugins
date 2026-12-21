"""Asserts that a rendered file contains no step.

A step is a sample-to-sample jump larger than the signal can produce on its
own. For a sine of amplitude A at frequency f rendered at rate r, the largest
legitimate per-sample change is A * 2*pi*f / r. The threshold is twice that:
it can never flag the signal, and it cannot miss a cut to zero from anywhere
near the peak.

The POSITION of each event is printed, not just a verdict. Position is what
identified which call was responsible: steps at 298.7/746.7/1194.7 ms were the
three stop() calls, one at 1642.7 ms was close() while playing, and one at
309.3 ms was the engine shutting down mid-playback. A bare pass/fail would
have said "broken" three times and never said what to fix.

Usage: basamak_kontrol.py <wav> [genlik] [frekans]
"""
import math
import sys

from wav_kontrol import oku


def main():
    yol = sys.argv[1]
    genlik = float(sys.argv[2]) if len(sys.argv) > 2 else 0.84
    frekans = float(sys.argv[3]) if len(sys.argv) > 3 else 440.0
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        print("FAIL render okunamadi: " + yol)
        return 1
    """Both channels: a step in the right ear only would otherwise be
    invisible, and this engine exists to make the two ears differ."""
    kollar = [ornek[0::kanal]]
    if kanal > 1:
        kollar.append(ornek[1::kanal])
    mesru = genlik * 2.0 * math.pi * frekans / hiz
    esik = 2.0 * mesru
    olay = []
    en = 0.0
    for kol in kollar:
        for j in range(1, len(kol)):
            d = abs(kol[j] - kol[j - 1])
            if d > en:
                en = d
            if d > esik:
                olay.append((1000.0 * j / hiz, d))
    olay.sort()
    kol = kollar[0]
    print("kare=%d mesru_maksimum=%.4f esik=%.4f en_buyuk_atlama=%.4f"
          % (len(kol), mesru, esik, en))
    for ms, d in olay[:10]:
        print("  BASAMAK %7.1f ms  atlama %.4f" % (ms, d))
    if olay:
        print("SONUC pass=0 fail=1  (%d basamak)" % len(olay))
        return 1
    print("SONUC pass=1 fail=0")
    return 0


if __name__ == "__main__":
    sys.exit(main())
