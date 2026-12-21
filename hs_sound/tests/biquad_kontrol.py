"""Checks the biquad against an independent implementation, and the clamp.

TWO NUMBERS WERE ASSERTED RATHER THAN SHOWN, and this measures both.

THE 0.5 in b0 = (1 - cos w0)/2, and every other constant in the coefficient
formula. The engine's filter is dumped running on its own tone with no FMOD, no
HRTF and no distance gain, so what is in the file IS the filter. The same RBJ
cookbook formula is implemented here from scratch and run in Direct Form I over
the same input. A sample-for-sample match validates the coefficients AND the
state update - the latter being the whole reason DF-I was chosen, and the part
a coefficient comparison on its own would miss.

THE 0.45 Nyquist clamp. The arithmetic says that at exactly 0.5 the normalised
frequency is Nyquist, so sin(w0) = sin(pi) = 0, alpha = 0, a0 = 1, and the
poles land ON the unit circle: marginally stable, ringing indefinitely. Each
clamp setting asked for a cutoff of 24000 Hz at 48 kHz and got pulled back to
its own limit, so the files show what each limit does. A degenerate filter
shows up as an output that does not settle, or one far louder than its input.
"""
import math
import struct
import sys

from wav_kontrol import oku


def oku_float(yol):
    """wav_kontrol.oku rather than the stdlib wave module: the dump is IEEE
    float (format tag 3) and wave refuses it outright, while oku already has a
    32-bit float branch that returns the samples unscaled - which is what a
    comparison against a reference needs."""
    kanal, hiz, ornek = oku(yol)
    if kanal != 1:
        raise SystemExit("mono beklendi, %d kanal bulundu" % kanal)
    return ornek, hiz


def rbj_df1(ton_hz, fc, q, sr, n):
    """The reference: RBJ lowpass coefficients, Direct Form I, written here
    from the published formula with nothing shared with the engine."""
    w0 = 2.0 * math.pi * fc / sr
    cw = math.cos(w0)
    alpha = math.sin(w0) / (2.0 * q)
    a0 = 1.0 + alpha
    b0 = ((1.0 - cw) * 0.5) / a0
    b1 = (1.0 - cw) / a0
    b2 = b0
    a1 = (-2.0 * cw) / a0
    a2 = (1.0 - alpha) / a0
    """Seeded the way the engine seeds it: a lowpass has unity DC gain, so
    filling the history with the current sample makes the filter behave as
    though it had always been seeing that value."""
    ilk = 0.5 * math.sin(0.0)
    x1 = x2 = y1 = y2 = ilk
    out = []
    for i in range(n):
        x = 0.5 * math.sin(2.0 * math.pi * ton_hz * i / sr)
        y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1 = x1, x
        y2, y1 = y1, y
        out.append(y)
    return out


def karsilastir(ad, fc, q, ton=440.0):
    bizim, sr = oku_float("out/26_%s.wav" % ad)
    ref = rbj_df1(ton, fc, q, float(sr), len(bizim))
    en = 0.0
    yer = 0
    for i in range(len(bizim)):
        f = abs(bizim[i] - ref[i])
        if f > en:
            en, yer = f, i
    tepe = max(abs(v) for v in ref) or 1.0
    return en, en / tepe, yer, sr


def kelepce_olc(ad):
    """A degenerate filter does not settle. The tail's level against the
    input's tells it: a lowpass fed a 440 Hz tone with the cutoff up near
    Nyquist should pass it at roughly unity, not amplify it."""
    v, sr = oku_float("out/26_%s.wav" % ad)
    yarim = len(v) // 2
    tepe_son = max(abs(x) for x in v[yarim:])
    tepe_ilk = max(abs(x) for x in v[:yarim])
    return tepe_ilk, tepe_son


def main():
    gecen = basarisiz = 0

    print("--- 0.5 ve formulun geri kalani: bagimsiz referansa karsi")
    for ad, fc, q in (("bq_ref2000", 2000.0, 0.3),
                      ("bq_ref700", 700.0, 0.3),
                      ("bq_ref700q7", 700.0, 0.707)):
        en, oran, yer, sr = karsilastir(ad, fc, q)
        print("   %-12s fc %5.0f Q %.3f: en buyuk fark %.3e (tepenin %.2e'si, ornek %d)"
              % (ad, fc, q, en, oran, yer))
        """float32 carries about 7 decimal digits, and the engine filters in
        float while the reference runs in double - so a match at 1e-6 of peak
        is exactly as close as the two can get."""
        if oran < 1e-5:
            print("OK   %s referansla birebir (float hassasiyeti icinde)" % ad)
            gecen += 1
        else:
            print("FAIL %s referanstan sapiyor (tepenin %.2e'si)" % (ad, oran))
            basarisiz += 1

    print("--- 0.45: Nyquist kelepcesi")
    for ad, k in (("bq_k50", 0.50), ("bq_k49", 0.49),
                  ("bq_k45", 0.45), ("bq_k40", 0.40)):
        ilk, son = kelepce_olc(ad)
        print("   kelepce %.2f: ilk yari tepe %.4f, son yari tepe %.4f  (giris 0.5)"
              % (k, ilk, son))
        """Above unity output from a lowpass fed a tone well below its cutoff
        means the filter is resonating rather than passing."""
        if son <= 0.75:
            print("OK   kelepce %.2f kararli (cikti girisi asmiyor)" % k)
            gecen += 1
        else:
            print("FAIL kelepce %.2f kararsiz (cikti %.4f)" % (k, son))
            basarisiz += 1

    print("--- kesim oynarken sureksizlik")
    from mesafe_basamak_kontrol import analiz
    for ad, aciklama in (("anlik", "glide 1.0, 16 ms'de bir tam siçrama"),
                         ("suzme", "varsayilan glide")):
        kanal, hiz, ornek = oku("out/26_%s.wav" % ad)
        en = 0.0
        olay = 0
        for c in range(kanal):
            oran, _, _, _, ol = analiz(ornek[c::kanal], hiz, 440.0)
            en = max(en, oran)
            olay += len([1 for _, r in ol if r > 3.0])
        print("   %-7s oran %.2f, >3 olay %d   (%s)" % (ad, en, olay, aciklama))
        """FMOD's own biquad measured 9.89 with 606 events under this exact
        sweep while BASS read 1.00 with none; 1.5 sits well clear of both."""
        if en < 1.5 and olay == 0:
            print("OK   %s: FMOD 9.89 verirken bizde sureksizlik yok" % ad)
            gecen += 1
        else:
            print("FAIL %s: sureksizlik var (oran %.2f, olay %d)" % (ad, en, olay))
            basarisiz += 1

    print("--- POZITIF KONTROL: filtre gercekten suzuyor mu")
    """Without this, a bypassed filter and a perfect one give identical step
    numbers - and the first version of this work shipped a 5.21 onset
    discontinuity that only surfaced because two glide settings produced
    byte-identical results."""
    seviye = {}
    for ad in ("acik", "kapali"):
        kanal, hiz, ornek = oku("out/26_%s.wav" % ad)
        bas = int(0.3 * hiz) * kanal
        seviye[ad] = max(abs(v) for v in ornek[bas:])
    oran_db = 20.0 * math.log10(seviye["acik"] / seviye["kapali"]) if seviye["kapali"] > 0 else 99.0
    print("   acik %.4f, kapali %.4f -> %.1f dB fark"
          % (seviye["acik"], seviye["kapali"], oran_db))
    """A 440 Hz tone through a 200 Hz lowpass at Q 0.3 loses a lot; through a
    20000 Hz one it loses nothing. Anything under 6 dB means the cutoff is not
    reaching the audio."""
    if oran_db > 6.0:
        print("OK   filtre gercekten suzuyor (kesim sese ulasiyor)")
        gecen += 1
    else:
        print("FAIL filtre suzmuyor - yukaridaki temiz sonuclar anlamsiz")
        basarisiz += 1

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
