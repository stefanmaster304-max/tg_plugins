"""Generates the synthetic test files. Synthetic on purpose: a real game sound
has its own envelope and spectrum, and a measurement taken on one cannot
distinguish the engine's behaviour from the file's content."""
import math
import random
import struct


def yaz(yol, hiz, kanal, saniye, frekans, genlik=0.5, fade_ms=0.0):
    """fade_ms matters more than it looks. A sine starting at phase zero has
    no step in its SAMPLE VALUES - it rises from 0.0 exactly as the waveform
    does - so a step detector reports it clean. But its ENERGY starts
    instantly: silence to full amplitude in one sample is a broadband
    transient, and it is audible as a click at every start.

    That cost half a morning. The user heard a pop on every onset, the
    offline render showed a flawless onset, and two eliminations (the
    spatialiser, then the load/close path) were spent before a controlled
    test - same engine, same path, only the attack differing - showed the
    tone itself was the source. Real game sounds never did it; they have an
    attack.

    So listening material gets a fade and measurement material does not,
    and the choice is explicit rather than accidental."""
    n = int(hiz * saniye)
    fn = int(hiz * fade_ms / 1000.0)
    veri = bytearray()
    for i in range(n):
        v = genlik * math.sin(2.0 * math.pi * frekans * i / hiz)
        if fn > 0 and i < fn:
            v *= i / float(fn)
        s = int(max(-1.0, min(1.0, v)) * 32767)
        for _ in range(kanal):
            veri += struct.pack("<h", s)
    blok = kanal * 2
    govde = bytes(veri)
    with open(yol, "wb") as f:
        f.write(b"RIFF")
        f.write(struct.pack("<I", 36 + len(govde)))
        f.write(b"WAVEfmt ")
        f.write(struct.pack("<IHHIIHH", 16, 1, kanal, hiz, hiz * blok, blok, 16))
        f.write(b"data")
        f.write(struct.pack("<I", len(govde)))
        f.write(govde)
    print("yazildi", yol, hiz, "Hz", kanal, "kanal", saniye, "s", frekans, "Hz")


def gurultu(yol, hiz, kanal, saniye, tepe=0.9, cekirdek=20261006):
    """Broadband material, which is the only thing that can tell a real
    artefact from a tonal one.

    The user established the distinction by ear: the pop is plainly audible on
    a tone and absent on broadband noise. Measurement agrees in both
    directions - the SetDelay seam measured 6.05x the shape ratio on a tone and
    left noise statistics identical to an undisturbed render - so the two
    materials answer different questions and the suite needs both.

    It also matters that the real recording of the artefact is broadband: on
    that file the shape-ratio detector found nothing at all (median ratio 0.72)
    while block peak/RMS found the burst immediately. A detector has to be
    chosen against the material it will run on, and that cannot be done with
    only tones to test it.

    Pink-ish rather than white, since real ambience falls off with frequency,
    by Paul Kellett's one-pole cascade. Seeded, because a measurement that
    cannot be repeated on the same material is not a measurement."""
    random.seed(cekirdek)
    n = int(hiz * saniye)
    kanallar = []
    for _ in range(kanal):
        b = [0.0] * 7
        cik = []
        for _ in range(n):
            w = random.uniform(-1.0, 1.0)
            b[0] = 0.99886 * b[0] + w * 0.0555179
            b[1] = 0.99332 * b[1] + w * 0.0750759
            b[2] = 0.96900 * b[2] + w * 0.1538520
            b[3] = 0.86650 * b[3] + w * 0.3104856
            b[4] = 0.55000 * b[4] + w * 0.5329522
            b[5] = -0.7616 * b[5] - w * 0.0168980
            cik.append((b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362) * 0.11)
            b[6] = w * 0.115926
        kanallar.append(cik)

    """Normalised to a known peak so a level assertion means something."""
    en = max(max(abs(x) for x in k) for k in kanallar) or 1.0
    k_olcek = tepe / en
    veri = bytearray()
    for i in range(n):
        for k in kanallar:
            s = int(max(-1.0, min(1.0, k[i] * k_olcek)) * 32767)
            veri += struct.pack("<h", s)
    blok = kanal * 2
    govde = bytes(veri)
    with open(yol, "wb") as f:
        f.write(b"RIFF")
        f.write(struct.pack("<I", 36 + len(govde)))
        f.write(b"WAVEfmt ")
        f.write(struct.pack("<IHHIIHH", 16, 1, kanal, hiz, hiz * blok, blok, 16))
        f.write(b"data")
        f.write(struct.pack("<I", len(govde)))
        f.write(govde)
    print("yazildi", yol, hiz, "Hz", kanal, "kanal", saniye, "s pembe gurultu, tepe", tepe)


if __name__ == "__main__":
    yaz("audio/tone440_st_48k.wav", 48000, 2, 1.0, 440.0)
    yaz("audio/tone440_mono_48k.wav", 48000, 1, 1.0, 440.0)
    yaz("audio/tone440_st_44k.wav", 44100, 2, 1.0, 440.0)
    # Listening files: 5 ms fade, so an ear test cannot manufacture the
    # very artefact it is listening for.
    yaz("audio/tone440_st_48k_10s.wav", 48000, 2, 10.0, 440.0, 0.5, 5.0)
    yaz("audio/tone440_fade5.wav", 48000, 2, 10.0, 440.0, 0.5, 5.0)
    yaz("audio/tone440_ani_10s.wav", 48000, 2, 10.0, 440.0, 0.5, 0.0)
    """A LOW tone, because a gain step is a multiplicative discontinuity and
    how much it sticks out depends entirely on the signal's own slope. A 0.8 dB
    step - what legacy's floored distance produces when the integer distance
    changes - multiplies the waveform by 0.912 in one sample, a jump of 0.088
    times the local amplitude. The largest slope a sine produces on its own is
    A*2*pi*f/r: at 440 Hz that is 0.058A, so the step is only 1.5 times the
    signal's own motion and hides inside it. At 110 Hz it is 0.0131A and the
    same step is 6.7 times the signal's motion.

    So 440 Hz is the WRONG material for judging a gain step and would return a
    clean verdict on a click that bass content would expose. This file is the
    worst case the material can offer."""
    yaz("audio/tone110_st_48k_10s.wav", 48000, 2, 10.0, 110.0, 0.5, 5.0)
    """480 Hz because that is the frequency the game's pitch measurement used
    (sound_pool.nvgt:337), so a reading here is comparable to the 75x jump that
    comment reports."""
    yaz("audio/tone480_st_48k_10s.wav", 48000, 2, 10.0, 480.0, 0.5, 5.0)

    """2000 Hz, for measuring an ENVELOPE rather than a spectrum. A single
    Goertzel bin on noise is a one-degree-of-freedom estimate, so a 60 ms
    window of it swings by its own size - measured, the medium's transition
    envelope read 2.88 where its neighbours read 0.05, which is the detector
    and not the signal. A tone well above the submerged cutoff falls smoothly
    and monotonically as the filter closes, and its level needs no spectral
    estimate at all."""
    yaz("audio/tone2000_st_48k_10s.wav", 48000, 2, 10.0, 2000.0, 0.5, 5.0)
    # Broadband counterpart, for the questions a tone cannot answer.
    gurultu("audio/gurultu_st_48k_10s.wav", 48000, 2, 10.0)
