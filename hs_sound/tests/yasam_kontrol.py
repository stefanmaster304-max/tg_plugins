"""Asserts that the spatialiser survives every way a channel can be replaced.

Every render here places the source at 300 units with the maximum distance at
220, so the engine's own model says the attenuation is exactly 0. Any output
at all is the defect, and identical left and right additionally proves there
was no HRTF in the path.

This is checked on the rendered audio rather than through the pass-through
counter, because the counter cannot see this class: when no DSP is attached
there is no callback, so nothing counts. The counter read 0 in every one of
these runs while the output was at full scale.

Checked on both channels. An engine whose job is to make the two channels
differ should never be measured on one of them.
"""
import sys

from wav_kontrol import oku

"""Three 16-bit LSB. The attenuation is exactly 0, so a correct render is
digital silence; the slack only covers the quantisation floor a decaying
signal lands on."""
ESIK = 3.0 / 32768.0


def tepeler(yol, bas_ms=0.0, son_ms=None):
    kanal, hiz, ornek = oku(yol)
    sol = ornek[0::kanal]
    sag = ornek[1::kanal]
    b = int(hiz * bas_ms / 1000.0)
    s = len(sol) if son_ms is None else min(len(sol), int(hiz * son_ms / 1000.0))
    sol = sol[b:s]
    sag = sag[b:s]
    if not sol:
        return None
    return (max(abs(x) for x in sol), max(abs(x) for x in sag))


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

    durumlar = [
        ("A stop() sonrasi yeniden calma", "out/09_A.wav", 0.0, None),
        ("B DOGAL bitis sonrasi yeniden calma", "out/09_B.wav", 1250.0, None),
        ("C calarken tekrar play()", "out/09_C.wav", 350.0, None),
        ("D son tanitici dusuyor", "out/09_D.wav", 0.0, None),
        ("E 2e19 koordinat", "out/09_E.wav", 0.0, None),
    ]
    for ad, yol, bas, son in durumlar:
        t = tepeler(yol, bas, son)
        if t is None:
            kontrol(False, ad + ": render okunamadi")
            continue
        print("     %-36s tepe_sol=%.6f tepe_sag=%.6f" % (ad, t[0], t[1]))
        kontrol(max(t) <= ESIK, ad + ": menzil disinda sessiz")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
