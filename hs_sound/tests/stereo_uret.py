"""Generates the fixtures for 40_stereo_kaynak into out/stereo/.

Kept out of audio/ on purpose: that folder is the generated set ton_uret.py
owns, and these files exist only for one test. out/ is ignored by git, and
tum_testler.py deletes out/*.wav only (not subfolders), so the set survives a
run and is rebuilt here when any file is missing.

THREE KINDS OF MATERIAL, each for the question it can answer:

  noise, one channel      the direction tests. A tone's interaural level
                          difference depends on where it sits against the
                          HRTF's notches - the default HRTF is 2 dB louder on
                          the left STRAIGHT AHEAD at 1 kHz, measured - while
                          broadband noise averages that out.
  250 Hz and 1 kHz tones  the level match. Chosen against an earlier design
                          that summed two directional copies of one signal - a
                          comb filter with its notch near 2 kHz at 3 units -
                          which 250 Hz passed and 1 kHz did not. The chain now
                          feeds one 2-channel effect and both must match.
  decorrelated noise      two seeds, the material on which the near field (each
                          channel to its own ear) and the averaged far image
                          differ in power.

The one-channel 1 kHz tones also serve the near-field test, which compares the
waveform sample for sample: a tone can be regenerated in the checker."""
import math
import os
import random
import struct

HIZ = 48000
SANIYE = 3.0
GENLIK = 0.5
FREKANS = 1000.0
KLASOR = "out/stereo"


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


def yaz(ad, kanallar):
    wav(os.path.join(KLASOR, ad), kanallar)


"""Read by tum_testler.py to decide whether to regenerate: keep it in step
with what main() writes."""
DOSYALAR = ["ton_sol.wav", "ton_sag.wav", "ton_lr.wav", "ton_mono.wav",
            "ton250_lr.wav", "ton250_mono.wav",
            "gurultu_sol.wav", "gurultu_sag.wav", "gurultu_lr.wav",
            "gurultu_mono.wav", "gurultu_lr_ayri.wav"]


def ton(frekans, n):
    return [GENLIK * math.sin(2.0 * math.pi * frekans * i / HIZ) for i in range(n)]


def main():
    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    os.makedirs(KLASOR, exist_ok=True)
    n = int(HIZ * SANIYE)
    sifir = [0.0] * n
    t = ton(FREKANS, n)
    yaz("ton_sol.wav", [t, sifir])
    yaz("ton_sag.wav", [sifir, t])
    yaz("ton_lr.wav", [t, t])
    yaz("ton_mono.wav", [t])
    t = ton(250.0, n)
    yaz("ton250_lr.wav", [t, t])
    yaz("ton250_mono.wav", [t])
    a = random.Random(1)
    g = [a.uniform(-0.4, 0.4) for _ in range(n)]
    yaz("gurultu_sol.wav", [g, sifir])
    yaz("gurultu_sag.wav", [sifir, g])
    yaz("gurultu_lr.wav", [g, g])
    yaz("gurultu_mono.wav", [g])
    b = random.Random(2)
    yaz("gurultu_lr_ayri.wav", [g, [b.uniform(-0.4, 0.4) for _ in range(n)]])


if __name__ == "__main__":
    main()
