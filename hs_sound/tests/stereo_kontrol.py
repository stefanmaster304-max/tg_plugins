"""Reads 40_stereo_kaynak's renders back and asserts what the stereo chain
promised. Every number is printed, pass or fail: the point of this suite is
the measurement, and a bare OK hides how close a check came.

LEVELS over 100..500 ms of each render. Not to the end of the file: shutdown
appends ~60 ms of digital silence after the 600 ms render, and an RMS taken
over it read the near-field level 0.51 dB low on a render that matched the
source to 2.5e-5 sample for sample.

THE OLD PATH, which every comparison is against. Before the stereo chain a
stereo file was averaged to mono and spatialised as one source. Two facts make
the mono renders the reference without a second build:
  - an L=R file averaged to exactly its own channel, while a MONO file reaches
    the DSP through FMOD's 1 -> 2 upmix at -3.01 dB per channel. So the old
    level of an L=R file is the mono render + 3.0103 dB;
  - a file with a signal in one channel only averaged to half of it: the mono
    render - 3.0103 dB, with the same image.
Both were checked against a build of the previous source: +3.01 and -3.01 dB
in both ears.

WHAT THE CHAIN SHOULD DO, from Steam Audio measured in isolation: at full
blend (3 units and beyond) it averages the two channels, so the output IS the
old output; at blend 0 (on the source) it passes the stereo through; between
the two it blends."""
import math
import sys

from wav_kontrol import oku

BAS_S = 0.1
SON_S = 0.5
YUKARI = 20.0 * math.log10(2.0 ** 0.5)   # FMOD's mono upmix, 3.0103 dB


def kanallar(ad):
    kanal, hiz, ornek = oku("out/40_%s.wav" % ad)
    if kanal < 2:
        raise SystemExit("stereo degil: " + ad)
    ornek = ornek[int(hiz * BAS_S) * kanal:int(hiz * SON_S) * kanal]
    return ornek[0::kanal], ornek[1::kanal], hiz


def rms(x):
    return (sum(v * v for v in x) / len(x)) ** 0.5 if x else 0.0


def db(a, b):
    return 20.0 * math.log10((a + 1e-12) / (b + 1e-12))


def seviye(ad):
    s, r, _ = kanallar(ad)
    return rms(s), rms(r)


def ild(ad):
    """Left minus right, dB. Positive = louder on the left."""
    s, r = seviye(ad)
    return db(s, r)


def fark(a, b, ofset=0.0):
    """Per ear dB(a) - dB(b) - ofset."""
    sa, ra = seviye(a)
    sb, rb = seviye(b)
    return db(sa, sb) - ofset, db(ra, rb) - ofset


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

    """1. ONE CHANNEL, SOURCE STRAIGHT AHEAD. On the source the file's own
    stereo; from the blend distance on, exactly the old image and level."""
    for d in ("0", "1.5", "3", "10"):
        print("     gurultu onde %-4s L-only sol-sag %+7.2f dB, R-only %+7.2f dB, eski yol %+6.2f dB"
              % (d, ild("gsol_" + d), ild("gsag_" + d), ild("gmono_" + d)))
    for d in ("3", "10"):
        for kaynak, eti in (("gsol_", "L-only"), ("gsag_", "R-only")):
            fs, fr = fark(kaynak + d, "gmono_" + d, -YUKARI)
            print("     %s / eski yol, %-3s sol %+.3f dB, sag %+.3f dB" % (eti, d, fs, fr))
            kontrol(abs(fs) < 0.2 and abs(fr) < 0.2,
                    "%s mesafe %s: eski yolun goruntusu ve seviyesi (+/-0.2 dB)" % (eti, d))
    fs, fr = fark("gsol_yan", "gmono_yan", -YUKARI)
    print("     L-only / eski yol, 60 derece 10 birim: sol %+.3f dB, sag %+.3f dB" % (fs, fr))
    kontrol(abs(fs) < 0.2 and abs(fr) < 0.2, "L-only 60 derecede eski yolun seviyesi (+/-0.2 dB)")

    """2. WIDTH: total on the source, partial at 1.5 units (blend 0.5), gone
    at 3 - where Steam Audio averages the channels."""
    y = {d: ild("gsol_" + d) - ild("gsag_" + d) for d in ("1.5", "3", "10")}
    print("     L-only ile R-only arasi fark: 1.5 birimde %.2f dB, 3'te %.2f dB, 10'da %.2f dB"
          % (y["1.5"], y["3"], y["10"]))
    kontrol(y["1.5"] > 3.0, "1.5 birimde stereo izi var (> 3 dB)")
    kontrol(abs(y["3"]) < 0.2 and abs(y["10"]) < 0.2, "3 ve 10 birimde genislik yok, eski goruntu (< 0.2 dB)")
    print("     1 kHz ton, L-only sol-sag: 0 -> %+.1f, 1.5 -> %+.2f, 3 -> %+.2f dB (eski yol 3'te %+.2f)"
          % (ild("tsol_0"), ild("tsol_1.5"), ild("tsol_3"), ild("tmono_3")))

    """3. NEAR FIELD: at distance 0 the output IS the file. Channel volume
    -6 dB, distance gain at 0 is unity: the left ear carries
    10^(-6/20) * the tone and the right ear nothing - and the same sample for
    sample, the tone regenerated here and aligned by the best lag."""
    beklenen = 10 ** (-6.0 / 20.0) * 0.5 / math.sqrt(2.0)
    s0, r0 = seviye("tsol_0")
    s0r, r0r = seviye("tsag_0")
    print("     mesafe 0, L-only: sol %+.3f dB, sag %.1f dB (beklenene gore)"
          % (db(s0, beklenen), db(r0, beklenen)))
    print("     mesafe 0, R-only: sag %+.3f dB, sol %.1f dB" % (db(r0r, beklenen), db(s0r, beklenen)))
    kontrol(abs(db(s0, beklenen)) < 0.1, "mesafe 0: L sol kulakta orijinal seviyede (+/-0.1 dB)")
    kontrol(abs(db(r0r, beklenen)) < 0.1, "mesafe 0: R sag kulakta orijinal seviyede (+/-0.1 dB)")
    kontrol(db(r0, beklenen) < -60.0, "mesafe 0: L sag kulaga sizmiyor (< -60 dB)")
    kontrol(db(s0r, beklenen) < -60.0, "mesafe 0: R sol kulaga sizmiyor (< -60 dB)")
    sol, _, hiz = kanallar("tsol_0")
    g = 10 ** (-6.0 / 20.0) * 0.5
    bas = int(hiz * BAS_S)
    en_iyi = None
    for gec in range(0, 48):
        hata = max(abs(sol[i] - g * math.sin(2.0 * math.pi * 1000.0 * (i + bas - gec) / hiz))
                   for i in range(0, 4800))
        if en_iyi is None or hata < en_iyi:
            en_iyi = hata
    print("     mesafe 0, sol kulak ile orijinal ton arasi en buyuk fark: %.6f" % en_iyi)
    kontrol(en_iyi < 2e-3, "mesafe 0: sol kulak orijinal dalga bicimi (fark < 2e-3)")

    """4. LEVEL: an L=R file against the old path, every material, every
    distance, +/-0.5 dB. The two-chain design this replaced lost up to 4.75 dB
    here (a comb between two directions); one 2-channel effect has none."""
    for ad in ("0", "1.5", "3", "10"):
        for on, eti in (("t250", "250 Hz"), ("t", "1 kHz "), ("g", "gurultu")):
            fs, fr = fark(on + "lr_" + ad, on + "mono_" + ad, YUKARI)
            print("     %s L=R / eski yol, %-4s sol %+.3f dB, sag %+.3f dB" % (eti, ad, fs, fr))
            kontrol(abs(fs) < 0.5 and abs(fr) < 0.5,
                    "%s L=R eski seviyede, mesafe %s (+/-0.5 dB)" % (eti.strip(), ad))
    fs, fr = fark("glr_yan", "gmono_yan", YUKARI)
    print("     gurultu L=R / eski yol, 60 derece: sol %+.3f dB, sag %+.3f dB" % (fs, fr))
    kontrol(abs(fs) < 0.5 and abs(fr) < 0.5, "gurultu L=R eski seviyede, 60 derece (+/-0.5 dB)")

    """5. HRTF OFF: built to behave like the binaural path - the file itself
    on the source, the old (averaged, panned) output from the blend distance
    on."""
    for d in ("0", "1.5", "3", "10"):
        fs, fr = fark("duz_tlr_" + d, "duz_tmono_" + d, YUKARI)
        print("     duz yol, %-4s L-only sol-sag %+7.2f dB | L=R / eski yol sol %+.3f, sag %+.3f dB"
              % (d, ild("duz_tsol_" + d), fs, fr))
        kontrol(abs(fs) < 0.5 and abs(fr) < 0.5, "duz yol: L=R eski seviyede, mesafe %s (+/-0.5 dB)" % d)
    s0, r0 = seviye("duz_tsol_0")
    kontrol(db(r0, s0) < -60.0, "duz yol mesafe 0: L yalniz sol kulakta (< -60 dB)")
    kontrol(abs(ild("duz_tsol_3")) < 0.1, "duz yol 3 birim: L-only onde ortada, eski yol gibi (< 0.1 dB)")

    """6. DECORRELATED NOISE, reported: the near field plays each channel to
    its own ear at full level, the far image is the average (-3 dB in power
    per ear for uncorrelated channels), so this prints how much quieter the
    far image is than the near one beyond the distance law (-2.4 dB at 3)."""
    a0 = seviye("gayri_0")
    a3 = seviye("gayri_3")
    print("     ilintisiz gurultu: mesafe 3 / mesafe 0 = sol %+.2f dB, sag %+.2f dB "
          "(mesafe yasasi -2.40 dB)" % (db(a3[0], a0[0]), db(a3[1], a0[1])))

    for ad in ("gsol_3", "gsag_3", "gsol_1.5", "tsol_0", "tsag_0", "tlr_3",
               "glr_3", "tlr_0", "duz_tlr_3", "gayri_0", "gayri_3"):
        s, r, _ = kanallar(ad)
        tepe = max(max(abs(v) for v in s), max(abs(v) for v in r))
        if not (0.0 < tepe < 0.99):
            kontrol(False, "%s tepe %.4f: sessiz, NaN ya da kirpilmis" % (ad, tepe))

    print("")
    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
