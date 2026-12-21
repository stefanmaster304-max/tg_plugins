"""Measures the gain step in a render where the source moves away.

WHY NOT basamak_kontrol.py: that detector derives its threshold from a FIXED
amplitude (A*2*pi*f/r for a sine of amplitude A). Here the amplitude is falling
the whole time, by design - the source is moving away - so a fixed threshold is
too lax exactly where the signal is quiet, and the step we are hunting gets
quieter along with everything else. A level-independent measure is required.

THE MEASURE: for every sample, the jump |x[n] - x[n-1]| divided by the largest
jump the signal could legitimately make at its LOCAL amplitude. For a sine that
bound is a_local * 2*pi*f/r, and a_local is taken as the peak over a short
window around the sample. A ratio near 1 means the jump is indistinguishable
from the waveform's own motion; a ratio of 6 means a discontinuity six times
larger than anything the signal does by itself.

A 0.8 dB gain step - what flooring the distance produces at each integer
crossing - multiplies by 0.912, so it displaces the waveform by 0.088*a_local
and should land at a ratio of 0.088 / (2*pi*f/r): 1.5 at 440 Hz, 6.7 at 110 Hz.
Finding that predicted value confirms the step is the gain change and not
something else; finding a much larger one means something else is also wrong.

Usage: mesafe_basamak_kontrol.py <wav> [frekans]
"""
import math
import sys

from wav_kontrol import oku

PENCERE = 256   # samples each side for the local amplitude


def analiz(kol, hiz, frekans):
    egim_orani = 2.0 * math.pi * frekans / hiz
    n = len(kol)
    """A running window peak, computed once per sample position by stepping
    rather than re-scanning, because a per-sample rescan over a 192k-sample
    render is minutes of work for no extra accuracy."""
    en_oran = 0.0
    en_yer = 0
    en_fark = 0.0
    en_yerel = 0.0
    olaylar = []
    for j in range(1, n):
        a = max(0, j - PENCERE)
        b = min(n, j + PENCERE)
        """Sampled every 64 samples to keep this tractable; the local amplitude
        of a 110 Hz sine does not move meaningfully inside 64 samples."""
        if j % 64 == 1 or j == 1:
            yerel = max(abs(v) for v in kol[a:b])
        fark = abs(kol[j] - kol[j - 1])
        mesru = yerel * egim_orani
        if mesru <= 0:
            continue
        oran = fark / mesru
        if oran > en_oran:
            en_oran, en_yer, en_fark, en_yerel = oran, j, fark, yerel
        if oran > 2.0:
            olaylar.append((j, oran))
    return en_oran, en_yer, en_fark, en_yerel, olaylar


def main():
    yol = sys.argv[1]
    frekans = float(sys.argv[2]) if len(sys.argv) > 2 else 110.0
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        print("FAIL render okunamadi: " + yol)
        return 1

    beklenen = 0.088 / (2.0 * math.pi * frekans / hiz)
    print("%s  (%d kanal, %d Hz, %.1f s)" % (yol, kanal, hiz, len(ornek) / float(kanal) / hiz))
    print("  0.8 dB basamak icin beklenen oran: %.2f" % beklenen)

    en_genel = 0.0
    for c in range(kanal):
        kol = ornek[c::kanal]
        oran, yer, fark, yerel, olaylar = analiz(kol, hiz, frekans)
        en_genel = max(en_genel, oran)
        print("  kanal %d: en buyuk oran %.2f  (%.1f ms, atlama %.5f, yerel genlik %.5f)"
              % (c, oran, yer * 1000.0 / hiz, fark, yerel))
        if olaylar:
            """Count and spacing matter: one event is a transition, events
            every 500 ms at 2 units/s are the integer crossings, and events
            every block are a per-block staircase."""
            yerler = [y * 1000.0 / hiz for y, _ in olaylar]
            araliklar = [yerler[i] - yerler[i - 1] for i in range(1, len(yerler))]
            ort = sum(araliklar) / len(araliklar) if araliklar else 0.0
            print("           oran>2 olay sayisi %d, ortalama aralik %.1f ms"
                  % (len(olaylar), ort))
    print("  => EN BUYUK ORAN %.2f" % en_genel)
    return 0


if __name__ == "__main__":
    sys.exit(main())
