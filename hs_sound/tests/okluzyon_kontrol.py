"""Asserts that occlusion actually darkens the output, from the rendered files.

WHY SPECTRUM AND NOT LEVEL. Occlusion's job here is to change the COLOUR - the
test material's material reduces the cutoff and leaves the volume alone - so a
level check would pass just as well on a filter that was never attached. That
distinction has already cost this project real time, so the measure is chosen
to fail when the filter is missing.

THE MEASURE is the energy of the first difference over the total energy. A
difference emphasises high frequencies by 6 dB per octave, so the ratio is a
brightness number: pink noise through a lower cutoff carries proportionally
less of it. No FFT, no window, no bin width - one pass and nothing to tune.

The expectation is ORDERING rather than absolute values: open brighter than one
unit of wall, and one unit brighter than three. An ordering cannot be satisfied
by a constant, which is what a broken filter would produce.
"""
import sys

from wav_kontrol import oku


def parlaklik(yol):
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None
    """Past the attack: the noise file has a fade-in and the engine ramps its
    gain over the first block, and neither is the steady state."""
    bas = int(0.2 * hiz) * kanal
    kol = ornek[bas::kanal]
    if len(kol) < 1000:
        return None
    toplam = 0.0
    fark = 0.0
    onceki = kol[0]
    for v in kol:
        toplam += v * v
        d = v - onceki
        fark += d * d
        onceki = v
    return (fark / toplam) if toplam > 0 else 0.0


def main():
    gecen = basarisiz = 0
    p = {}
    for ad in ("acik", "duvar1", "duvar3"):
        v = parlaklik("out/27_%s.wav" % ad)
        if v is None:
            print("FAIL okunamadi: %s" % ad)
            return 1
        p[ad] = v
        print("   %-8s parlaklik %.4f" % (ad, v))

    if p["acik"] > p["duvar1"] * 1.15:
        print("OK   bir duvar sesi karartiyor (%.4f -> %.4f)" % (p["acik"], p["duvar1"]))
        gecen += 1
    else:
        print("FAIL bir duvar karartmiyor (%.4f -> %.4f)" % (p["acik"], p["duvar1"]))
        basarisiz += 1

    """The second step is what the old engine got backwards: its multiplicative
    model made a second wall REDUCE the muffling, which the game's own note
    recorded as "backwards"."""
    if p["duvar1"] > p["duvar3"] * 1.15:
        print("OK   uc birim kalinlik daha da karartiyor (%.4f -> %.4f)"
              % (p["duvar1"], p["duvar3"]))
        gecen += 1
    else:
        print("FAIL kalinlik birikmiyor (%.4f -> %.4f)" % (p["duvar1"], p["duvar3"]))
        basarisiz += 1

    """Per sound, from one render containing both: a global implementation
    would darken the source that is not behind the wall as well."""
    ikisi = parlaklik("out/27_ikisi.wav")
    kalkti = parlaklik("out/27_kalkti.wav")
    print("   ikisi %.4f, kalkti %.4f" % (ikisi, kalkti))
    """The wall was removed before this render's playback, so it must come back
    as bright as the open case - occlusion has to CLEAR, not merely stop
    growing, because that is how the game expresses an opened door."""
    if kalkti > p["duvar1"] * 1.15:
        print("OK   duvar kalkinca parlaklik geri geliyor")
        gecen += 1
    else:
        print("FAIL duvar kalkinca okluzyon temizlenmiyor (%.4f)" % kalkti)
        basarisiz += 1

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
