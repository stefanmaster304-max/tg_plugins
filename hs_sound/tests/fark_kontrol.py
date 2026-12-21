"""Compares two renders window by window, in dB, to isolate one variable.

Written for a case where the quantity of interest is buried under a much larger
one: a 0.8 dB gain step cannot be seen in a render where the listener is also
spinning, because the HRTF swings each channel's level by far more than that as
the source travels round the head.

But if two renders differ ONLY in the gain, the HRTF contribution is identical
in both and the per-window difference between them is the gain and nothing
else. A constant difference means the variable under test changed nothing; a
difference that jumps means it did, and by how much.

Usage: fark_kontrol.py <wav_a> <wav_b> [pencere]
"""
import math
import sys

from wav_kontrol import oku

ATLA_MS = 200.0


def zarf(yol, pencere):
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None, None
    bas = int(ATLA_MS * hiz / 1000.0)
    """Both channels summed in power: a difference that lives in one ear only
    would otherwise cancel, and the gain applies to both."""
    n = (len(ornek) // kanal - bas) // pencere
    out = []
    for b in range(n):
        g = 0.0
        for i in range(pencere):
            k = (bas + b * pencere + i) * kanal
            for c in range(kanal):
                g += ornek[k + c] * ornek[k + c]
        out.append(-200.0 if g <= 0 else 10.0 * math.log10(g / (pencere * kanal)))
    return out, hiz


def main():
    pencere = int(sys.argv[3]) if len(sys.argv) > 3 else 512
    a, hiz = zarf(sys.argv[1], pencere)
    b, _ = zarf(sys.argv[2], pencere)
    if a is None or b is None:
        print("FAIL render okunamadi")
        return 1

    n = min(len(a), len(b))
    fark = [a[i] - b[i] for i in range(n)]
    s = sorted(fark)
    p5 = s[int(0.05 * n)]
    p95 = s[int(0.95 * n) - 1]
    yayilim = p95 - p5

    print("%s  -  %s" % (sys.argv[1], sys.argv[2]))
    print("  %d pencere, fark %.3f .. %.3f dB" % (n, p5, p95))
    print("  => FARKIN YAYILIMI %.3f dB" % yayilim)

    """Where the difference moves is as informative as how much: a gain that
    flips across a threshold does it at the rate the threshold is crossed."""
    atlamalar = [(i * pencere * 1000.0 / hiz, fark[i] - fark[i - 1])
                 for i in range(1, n) if abs(fark[i] - fark[i - 1]) > 0.2]
    if atlamalar:
        print("  0.2 dB ustu %d gecis:" % len(atlamalar))
        for t, d in atlamalar[:12]:
            print("     %7.1f ms   %+6.2f dB" % (t, d))
        if len(atlamalar) > 12:
            print("     ... (%d tane daha)" % (len(atlamalar) - 12))
    else:
        print("  gecis yok - fark sabit")
    return 0


if __name__ == "__main__":
    sys.exit(main())
