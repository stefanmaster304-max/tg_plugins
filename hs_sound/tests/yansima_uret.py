"""Generates the fixtures for 39_yansima into out/yansima/.

Kept in out/ for the same reason as stereo_uret.py: audio/ belongs to
ton_uret.py, out/ is not in git, and tum_testler.py deletes out/*.wav only,
so the set survives a run and is rebuilt when any file is missing.

THE BURST: 0.5 s of silence, 100 ms of noise, then silence to 3.1 s. The lead
silence is what lets the test give a sound its reflection slot and wait for a
simulation run to cover it BEFORE anything is heard, so the burst is the
first thing the reflection effect convolves. Noise rather than a tone: a
broadband burst excites the whole impulse response, and its onset is easy to
find in the render."""
import os
import random
import struct

HIZ = 48000
KLASOR = "out/yansima"

"""Read by tum_testler.py to decide whether to regenerate: keep it in step
with what main() writes."""
DOSYALAR = ["patlama_mono.wav", "patlama_sol.wav", "patlama_kisa.wav"]


def wav(yol, kanallar):
    n = len(kanallar[0])
    k = len(kanallar)
    veri = bytearray()
    for i in range(n):
        for c in range(k):
            s = int(max(-1.0, min(1.0, kanallar[c][i])) * 32767)
            veri += struct.pack("<h", s)
    blok = k * 2
    govde = bytes(veri)
    with open(yol, "wb") as f:
        f.write(b"RIFF")
        f.write(struct.pack("<I", 36 + len(govde)))
        f.write(b"WAVEfmt ")
        f.write(struct.pack("<IHHIIHH", 16, 1, k, HIZ, HIZ * blok, blok, 16))
        f.write(b"data")
        f.write(struct.pack("<I", len(govde)))
        f.write(govde)
    print("yazildi", yol, k, "kanal")


def main():
    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    os.makedirs(KLASOR, exist_ok=True)
    a = random.Random(7)
    sessiz = int(HIZ * 0.5)
    patlama = int(HIZ * 0.1)
    kuyruk = int(HIZ * 2.5)
    p = [0.0] * sessiz + [a.uniform(-0.4, 0.4) for _ in range(patlama)] + [0.0] * kuyruk
    wav(os.path.join(KLASOR, "patlama_mono.wav"), [p])
    wav(os.path.join(KLASOR, "patlama_sol.wav"), [p, [0.0] * len(p)])
    """A ONE-SHOT THAT ENDS: the same lead silence and burst and nothing
    after, so the channel ends with the burst and the reflections have to ring
    out without it."""
    wav(os.path.join(KLASOR, "patlama_kisa.wav"), [p[:sessiz + patlama]])


if __name__ == "__main__":
    main()
