"""Reads the gain steps straight off the envelope, independently of any
assumption about the signal's frequency.

The per-sample detector compares a jump against A*2*pi*f/r, so it depends on
knowing f. That dependence is a fair thing to question: after an HRTF the
output is not the pure tone that went in, and if it carries higher content the
legitimate slope is larger and the ratio is inflated.

This measures something else entirely. A gain step is a step in the ENVELOPE,
so taking the peak of each window in dB and differencing it needs no model of
the waveform at all - only that the window is longer than one period.

AND IT MAKES A FALSIFIABLE PREDICTION. For a source leaving at a constant
speed, a floored distance law steps when floor(d) changes, which for 2 units/s
starting at 2 units is every 500 ms exactly, by 1/125 of the range - 0.8 dB. A
continuous law declines smoothly and produces no steps at all. So:

    steps of ~0.8 dB at ~500 ms spacing   the floored law, as claimed
    a smooth decline                      no quantisation in the gain
    steps of another size or spacing       something other than the claim

Usage: zarf_basamak.py <wav> [pencere] [beklenen_aralik_ms] [sinir_ms]
"""
import math
import sys

from wav_kontrol import oku


def main():
    yol = sys.argv[1]
    pencere = int(sys.argv[2]) if len(sys.argv) > 2 else 512
    beklenen = float(sys.argv[3]) if len(sys.argv) > 3 else 500.0
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        print("FAIL render okunamadi: " + yol)
        return 1

    kol = ornek[0::kanal]
    """The analysis window is bounded, because the end of a render is not part
    of what is being measured: the engine's shutdown fade drops the output to
    silence, a legitimate -187 dB event that would dominate any average of
    step sizes. A first reading of this file reported a mean step of 21.93 dB
    for exactly that reason."""
    sinir_ms = float(sys.argv[4]) if len(sys.argv) > 4 else 0.0
    if sinir_ms > 0:
        kesim = int(sinir_ms * hiz / 1000.0)
        kol = kol[:kesim]
    n = len(kol) // pencere
    db = []
    for b in range(n):
        t = max(abs(v) for v in kol[b * pencere:(b + 1) * pencere])
        db.append(-200.0 if t <= 0 else 20.0 * math.log10(t))

    print("%s  pencere %d ornek (%.1f ms), %d pencere"
          % (yol, pencere, pencere * 1000.0 / hiz, n))

    """Only windows where the envelope moves by more than a tenth of a dB are
    interesting; a floored gain is FLAT between crossings, so the quiet
    stretches are themselves part of the evidence."""
    olaylar = []
    for b in range(1, n):
        d = db[b] - db[b - 1]
        if abs(d) > 0.1:
            olaylar.append((b * pencere * 1000.0 / hiz, d))

    if not olaylar:
        print("  zarf duz - hic basamak yok")
        return 0

    print("  zarf degisimi > 0.1 dB olan %d pencere:" % len(olaylar))
    for t, d in olaylar[:20]:
        print("     %7.1f ms   %+6.2f dB" % (t, d))
    if len(olaylar) > 20:
        print("     ... (%d tane daha)" % (len(olaylar) - 20))

    buyuk = [(t, d) for t, d in olaylar if abs(d) > 0.4]
    print("")
    print("  0.4 dB ustu basamak: %d tane" % len(buyuk))
    if len(buyuk) >= 2:
        araliklar = [buyuk[i][0] - buyuk[i - 1][0] for i in range(1, len(buyuk))]
        ort = sum(araliklar) / len(araliklar)
        boy = sum(abs(d) for _, d in buyuk) / len(buyuk)
        print("  ortalama aralik  %.1f ms   (floored yasa icin beklenen %.1f)" % (ort, beklenen))
        print("  ortalama boy     %.2f dB   (1/125 menzil icin beklenen 0.80)" % boy)
        sapma_aralik = abs(ort - beklenen) / beklenen * 100.0
        sapma_boy = abs(boy - 0.8) / 0.8 * 100.0
        print("  => aralik %%%.0f, boy %%%.0f sapma" % (sapma_aralik, sapma_boy))
    return 0


if __name__ == "__main__":
    sys.exit(main())
