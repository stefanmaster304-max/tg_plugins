"""Measures a render's actual frequency, by counting zero crossings.

THE POSITIVE CONTROL for the pitch measurement. Four pitch scenes all came back
with a largest sample-to-sample jump of exactly 0.0314 - the legitimate maximum
for a 0.5 amplitude 480 Hz sine - which reads as perfectly clean. But "clean"
and "nothing happened" produce identical numbers, and the pitch was a pure stub
until an hour ago: it stored what the game wrote and applied none of it, so the
probe's own "son pitch 95" line would have printed the same either way.

So the pitch has to be shown REACHING THE AUDIO. A 95% pitch on a 480 Hz tone
is 456 Hz, and a frequency is something a render can be asked directly.

Zero crossings rather than an FFT: the material is a single clean sine, where
counting sign changes is exact and needs no window, no bin width and no
interpolation between bins.

Usage: frekans_kontrol.py <wav> [bas_ms] [son_ms]
"""
import sys

from wav_kontrol import oku


def frekans(kol, hiz):
    """Crossings counted on the UPWARD direction only, so one cycle counts
    once however the waveform sits around zero."""
    n = 0
    for i in range(1, len(kol)):
        if kol[i - 1] < 0 and kol[i] >= 0:
            n += 1
    sure = len(kol) / float(hiz)
    return n / sure if sure > 0 else 0.0


def main():
    yol = sys.argv[1]
    bas_ms = float(sys.argv[2]) if len(sys.argv) > 2 else 0.0
    son_ms = float(sys.argv[3]) if len(sys.argv) > 3 else 0.0
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        print("FAIL render okunamadi: " + yol)
        return 1

    kol = ornek[0::kanal]
    if bas_ms > 0:
        kol = kol[int(bas_ms * hiz / 1000.0):]
    if son_ms > 0:
        kol = kol[:int((son_ms - bas_ms) * hiz / 1000.0)]
    if len(kol) < hiz // 100:
        print("FAIL pencere cok kisa")
        return 1

    f = frekans(kol, hiz)
    print("%s  [%.0f..%.0f ms]  olculen frekans %.1f Hz" % (yol, bas_ms, son_ms or -1, f))
    return 0


if __name__ == "__main__":
    sys.exit(main())
