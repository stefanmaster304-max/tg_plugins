"""Prints a block-by-block peak profile of a rendered wav.

Written because two assumptions about WHERE the signal sits turned out to be
worth checking rather than reasoning about: a probe that jumps a source out of
range at block 20 reported the output as exactly zero from that sample on,
which would be an 8260 LSB discontinuity in one sample - possible, but far
more likely to mean the transition is not where the arithmetic said it was.

A profile answers that without a hypothesis: it shows where the signal starts,
where it ends, and whether anything fades.
"""
import struct
import sys
import wave

BLOK = 512


def main():
    yol = sys.argv[1] if len(sys.argv) > 1 else "out/menzil_suzulme.wav"
    with wave.open(yol, "rb") as w:
        n, ch, sw, sr = w.getnframes(), w.getnchannels(), w.getsampwidth(), w.getframerate()
        ham = w.readframes(n)
    ornek = struct.unpack("<%dh" % (len(ham) // 2), ham)
    tepe = [max(abs(ornek[i * ch]), abs(ornek[i * ch + 1])) for i in range(n)]

    print("%s: %d kare, %d kanal, %d Hz (%.0f blok)"
          % (yol, n, ch, sr, n / float(BLOK)))
    print("")
    print("blok   ornek    tepe   dB")
    """Only the blocks where something CHANGES are printed: a run of identical
    peaks says nothing that its first line did not."""
    onceki = None
    for b in range(0, n // BLOK):
        dilim = tepe[b * BLOK:(b + 1) * BLOK]
        t = max(dilim)
        db = -999.0 if t == 0 else 20.0 * (len(str(t)) * 0)  # placeholder
        import math
        db = -999.0 if t == 0 else 20.0 * math.log10(t / 32768.0)
        if onceki is None or t != onceki:
            print("%4d  %7d  %6d  %7.1f" % (b, b * BLOK, t, db))
        onceki = t
    print("")
    sifirdan_sonra = next((i for i in range(len(tepe)) if all(v == 0 for v in tepe[i:])), len(tepe))
    print("son sifir olmayan ornek: %d (%.1f ms, blok %.1f)"
          % (sifirdan_sonra - 1, (sifirdan_sonra) * 1000.0 / sr, sifirdan_sonra / float(BLOK)))


if __name__ == "__main__":
    sys.exit(main())
