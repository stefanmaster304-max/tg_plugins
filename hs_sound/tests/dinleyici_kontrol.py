"""Asserts the engine's behaviour while the LISTENER moves.

This is the scenario that matters most. In the previous engine the crackle
appeared specifically when the listener moved - that was the user's first
report - and moving a source is a different path: when the listener moves,
every source's direction and distance changes at once, and when the listener
merely turns, the distance never changes and only the direction does.

Four renders:
  A  source fixed, listener orbits it        -> balance swings, no step
  B  source fixed, listener turns in place   -> distance constant, so the
     LEVEL must stay nearly constant and only the balance may move
  C  source fixed, listener walks to and fro -> level changes smoothly
  D  twenty sources, listener walks and turns among them -> twenty parameter
     sets changing per frame, still no step

MEASUREMENT WINDOWS EXCLUDE BOTH ENDS. The start carries the file's fade-in
and the direct effect's gain ramp; the end carries the master fade-out that
shutdown performs. A first version of this analysis ran past the rotation and
counted the shutdown fade as direction-dependent level, reporting 5.52 dB
where the real figure was 1.49 dB. A balance measurement is immune - a fade
attenuates both channels equally and the ratio survives - but anything
measuring LEVEL has to cut both ends.

THE STEP THRESHOLD IS SELF-CALIBRATING. A single 440 Hz sine at peak p can
change by at most p*2*pi*f/rate between samples, but twenty coherent sines
sum to twenty times the amplitude and the bound scales with them. The peak is
therefore taken from the render itself rather than assumed, so the same
detector works for one source and for twenty.
"""
import math
import sys

from wav_kontrol import oku

FREKANS = 440.0
BAS_MS = 350.0
SON_MS = 500.0


def yukle(yol):
    kanal, hiz, ornek = oku(yol)
    return ornek[0::kanal], ornek[1::kanal], hiz


def kirp(kol, hiz):
    b = int(hiz * BAS_MS / 1000.0)
    s = len(kol) - int(hiz * SON_MS / 1000.0)
    return kol[b:s] if s > b else kol


def pencereler(sol, sag, hiz, pen_ms=200.0):
    pen = int(hiz * pen_ms / 1000.0)
    denge = []
    seviye = []
    for i in range(0, len(sol), pen):
        ds = sol[i:i + pen]
        dg = sag[i:i + pen]
        if len(ds) < 100:
            break
        rs = (sum(x * x for x in ds) / len(ds)) ** 0.5
        rg = (sum(x * x for x in dg) / len(dg)) ** 0.5
        if rs < 1e-7 and rg < 1e-7:
            continue
        denge.append(20.0 * math.log10((rg + 1e-9) / (rs + 1e-9)))
        seviye.append((rs * rs + rg * rg) ** 0.5)
    return denge, seviye


def en_buyuk_atlama(kol):
    en = 0.0
    nerede = 0
    for j in range(1, len(kol)):
        d = abs(kol[j] - kol[j - 1])
        if d > en:
            en = d
            nerede = j
    return en, nerede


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

    def basamak_kontrol(yol, ad):
        sol, sag, hiz = yukle(yol)
        """Both channels, and the peak from both: a right-ear-only step would
        otherwise be invisible in an engine built to make the ears differ."""
        tepe = max(max((abs(x) for x in sol), default=0.0),
                   max((abs(x) for x in sag), default=0.0))
        if tepe <= 0.0:
            kontrol(False, ad + ": render sessiz")
            return
        mesru = tepe * 2.0 * math.pi * FREKANS / hiz
        es, ns = en_buyuk_atlama(sol)
        eg, ng = en_buyuk_atlama(sag)
        en, nerede = (es, ns) if es >= eg else (eg, ng)
        print("     %s en buyuk atlama %.4f @ %.0f ms, mesru %.4f"
              % (ad, en, 1000.0 * nerede / hiz, mesru))
        kontrol(en <= 2.0 * mesru, ad + ": basamak yok")

    sol, sag, hiz = yukle("out/07c_A.wav")
    da, _ = pencereler(kirp(sol, hiz), kirp(sag, hiz), hiz)
    print("     A denge %+.2f..%+.2f dB" % (min(da), max(da)))
    kontrol(max(da) > 3.0 and min(da) < -3.0, "A: dinleyici tur atarken denge iki yone de kayiyor")
    basamak_kontrol("out/07c_A.wav", "A")

    sol, sag, hiz = yukle("out/07c_B.wav")
    db_, sb = pencereler(kirp(sol, hiz), kirp(sag, hiz), hiz)
    sal = 20.0 * math.log10(max(sb) / (min(sb) + 1e-12))
    print("     B denge %+.2f..%+.2f dB, TOPLAM seviye salinimi %.2f dB"
          % (min(db_), max(db_), sal))
    kontrol(max(db_) > 3.0 and min(db_) < -3.0, "B: yerinde donerken denge iki yone de kayiyor")
    """Distance never changes in B, so the level should not either. 3 dB of
    slack: a real head does attenuate the far ear more than it boosts the
    near one, so some direction-dependent total energy is correct. Measured
    1.49 dB for a tone."""
    kontrol(sal < 3.0, "B: mesafe sabitken seviye de neredeyse sabit (< 3 dB)")
    basamak_kontrol("out/07c_B.wav", "B")

    sol, sag, hiz = yukle("out/07c_C.wav")
    dc, sc = pencereler(kirp(sol, hiz), kirp(sag, hiz), hiz)
    salc = 20.0 * math.log10(max(sc) / (min(sc) + 1e-12))
    print("     C denge %+.2f..%+.2f dB, seviye salinimi %.2f dB"
          % (min(dc), max(dc), salc))
    kontrol(salc > 10.0, "C: dinleyici yaklasip uzaklasirken seviye belirgin degisiyor")
    kontrol(abs(max(dc)) < 1.5 and abs(min(dc)) < 1.5,
            "C: dumduz onde kalirken denge dengeli kaliyor")
    basamak_kontrol("out/07c_C.wav", "C")

    basamak_kontrol("out/07c_D.wav", "D (20 kaynak)")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
