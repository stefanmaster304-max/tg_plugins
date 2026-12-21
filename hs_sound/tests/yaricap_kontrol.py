"""Reads 43_sahne_yaricap's burst renders back: merging the boxes into chunk
meshes must not change the reflections.

43_parca0 traces one mesh per box, 43_parca16 the same room merged into
chunks of 16, 43_kuru the same render with reflections off. The dry path is
the same in all three, so (on - kuru) is exactly what the reflections added.
The window is the burst onset (first sample above 1e-3 in the dry render) to
1.5 s after it. Both reflection renders must carry a real tail (well above
silence) and agree within 1.5 dB in level; a mesh layout that lost or
doubled a surface would move it by more."""
import math

from wav_kontrol import oku


def yukle(ad):
    kanal, hiz, ornek = oku("out/43_%s.wav" % ad)
    return kanal, hiz, ornek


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

    kanal, hiz, kuru = yukle("kuru")
    _, _, p0 = yukle("parca0")
    _, _, p16 = yukle("parca16")
    bas = next((i for i, v in enumerate(kuru) if abs(v) > 1e-3), None)
    kontrol(bas is not None, "the dry render has the burst")
    if bas is None:
        print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
        return
    bas -= bas % kanal
    son = min(len(kuru), len(p0), len(p16), bas + int(1.5 * hiz) * kanal)

    def yansima_rms(on):
        t = 0.0
        for i in range(bas, son):
            d = on[i] - kuru[i]
            t += d * d
        return math.sqrt(t / max(1, son - bas))

    r0 = yansima_rms(p0)
    r16 = yansima_rms(p16)
    db0 = 20 * math.log10(max(r0, 1e-12))
    db16 = 20 * math.log10(max(r16, 1e-12))
    print("   reflections alone: one mesh per box %.2f dBFS, chunks of 16 %.2f dBFS" % (db0, db16))
    kontrol(db0 > -60, "one mesh per box reflects (%.2f dBFS)" % db0)
    kontrol(db16 > -60, "chunks of 16 reflect (%.2f dBFS)" % db16)
    kontrol(abs(db0 - db16) < 1.5, "the same level within 1.5 dB (%.2f dB apart)" % abs(db0 - db16))
    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))


main()
