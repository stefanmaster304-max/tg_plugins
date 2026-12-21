"""Measures how deeply the envelope is modulated, in dB.

A gain step is a one-off event and the per-sample detector finds it. Quantisation
chatter is different: a source hovering on a threshold crosses it repeatedly, so
the harm is a REPEATING level swing - a tremolo - and the number that describes
it is the peak-to-peak depth of the envelope, not the size of any one jump.

Window peaks in dB, then the spread between the quiet and loud ends of the
steady part. The first 200 ms is dropped because the sound's own attack lives
there and would set the range on its own.

Usage: titreme_kontrol.py <wav> [pencere]
"""
import math
import sys

from wav_kontrol import oku

ATLA_MS = 200.0


def main():
    yol = sys.argv[1]
    pencere = int(sys.argv[2]) if len(sys.argv) > 2 else 512
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        print("FAIL render okunamadi: " + yol)
        return 1

    kol = ornek[0::kanal]
    bas = int(ATLA_MS * hiz / 1000.0)
    kol = kol[bas:]
    n = len(kol) // pencere
    if n < 8:
        print("FAIL render cok kisa")
        return 1

    db = []
    for b in range(n):
        t = max(abs(v) for v in kol[b * pencere:(b + 1) * pencere])
        if t > 0:
            db.append(20.0 * math.log10(t))
    if not db:
        print("FAIL cikti sessiz")
        return 1

    """Percentiles rather than min/max: one odd window should not define the
    depth, and the shutdown fade can clip the tail of the render."""
    s = sorted(db)
    p5 = s[int(0.05 * len(s))]
    p95 = s[int(0.95 * len(s)) - 1]
    derinlik = p95 - p5

    print("%s" % yol)
    print("  %d pencere, zarf %.2f .. %.2f dB" % (len(db), p5, p95))
    print("  => MODULASYON DERINLIGI %.3f dB" % derinlik)
    return 0


if __name__ == "__main__":
    sys.exit(main())
