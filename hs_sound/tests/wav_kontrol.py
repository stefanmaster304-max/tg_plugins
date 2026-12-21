"""Reads a 16-bit or 32-bit float PCM wav and prints the measurements the
tests assert on. Prints key=value lines so a test can grep one value without
parsing the rest."""
import struct
import sys


def oku(yol):
    with open(yol, "rb") as f:
        ham = f.read()
    i = 12
    kanal = hiz = bit = None
    bas = uz = None
    while i + 8 <= len(ham):
        ad = ham[i:i + 4]
        boy = struct.unpack_from("<I", ham, i + 4)[0]
        govde = i + 8
        if ad == b"fmt ":
            bicim, kanal, hiz = struct.unpack_from("<HHI", ham, govde)
            bit = struct.unpack_from("<H", ham, govde + 14)[0]
        elif ad == b"data":
            bas, uz = govde, boy
        i = govde + boy + (boy & 1)
    if bas is None:
        raise SystemExit("data parcasi yok: " + yol)
    """A truncated data chunk is normal for a file a renderer was still
    writing when the process exited, so the declared length is clamped to
    what is actually on disk rather than trusted."""
    uz = min(uz, len(ham) - bas)
    if bit == 16:
        n = uz // 2
        ornek = [x / 32768.0 for x in struct.unpack_from("<%dh" % n, ham, bas)]
    elif bit == 32:
        n = uz // 4
        ornek = list(struct.unpack_from("<%df" % n, ham, bas))
    else:
        raise SystemExit("desteklenmeyen bit derinligi: %r" % bit)
    return kanal, hiz, ornek


def enbuyuk_atlama(kol):
    en = 0.0
    for j in range(1, len(kol)):
        d = abs(kol[j] - kol[j - 1])
        if d > en:
            en = d
    return en


def main():
    kanal, hiz, ornek = oku(sys.argv[1])
    kare = len(ornek) // kanal if kanal else 0
    print("kanal=%d" % kanal)
    print("hiz=%d" % hiz)
    print("kare=%d" % kare)
    for c in range(min(kanal, 2)):
        kol = ornek[c::kanal]
        tepe = max((abs(x) for x in kol), default=0.0)
        rms = (sum(x * x for x in kol) / len(kol)) ** 0.5 if kol else 0.0
        ad = "sol" if c == 0 else "sag"
        print("tepe_%s=%.6f" % (ad, tepe))
        print("rms_%s=%.6f" % (ad, rms))
    """A click at the boundary is a step from or to silence. Measured as the
    largest single-sample jump inside the first and last 64 frames."""
    """BOTH channels. Measuring one of them in an engine whose whole job is to
    make the two differ leaves a right-ear-only step invisible, and the review
    found every detector here reading channel 0 alone."""
    kol0 = ornek[0::kanal] if kanal else []
    kol1 = ornek[1::kanal] if kanal > 1 else kol0
    print("ilk_basamak=%.6f" % max(enbuyuk_atlama(kol0[:64]), enbuyuk_atlama(kol1[:64])))
    print("son_basamak=%.6f" % max(enbuyuk_atlama(kol0[-64:]), enbuyuk_atlama(kol1[-64:])))
    """The first/last window only catches a boundary at the very ends of the
    file. A sound stopped in the MIDDLE of the waveform jumps from its
    instantaneous value to zero somewhere inside the stream, and that step is
    invisible to the two windows above - a measurement hole found by listening
    to repeated start/stop. This reports the largest jump anywhere, and where
    it is, so a step can be located rather than only detected."""
    en = 0.0
    nerede = 0
    for kol in (kol0, kol1):
        for j in range(1, len(kol)):
            dd = abs(kol[j] - kol[j - 1])
            if dd > en:
                en = dd
                nerede = j
    print("max_basamak=%.6f" % en)
    print("max_basamak_kare=%d" % nerede)
    print("max_basamak_ms=%.1f" % (1000.0 * nerede / hiz if hiz else 0.0))


if __name__ == "__main__":
    main()
