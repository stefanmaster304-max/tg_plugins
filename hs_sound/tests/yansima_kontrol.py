"""Reads 39_yansima's renders back and asserts what the reflection path
promised. Every number is printed, pass or fail.

WINDOWS. The burst onset is the first sample above 1e-3 in either ear; the
burst is the 100 ms after it; the TAIL is 50..600 ms after the burst ENDS, so
the dry burst itself is never part of it. Levels are RMS over both ears.

HASHES. 39_hash_mono / 39_hash_stereo repeat 40_stereo_kaynak's
ton_mono / ton_lr render at 3 units, with the simulator built and a room
loaded but reflections off. The constants are the hashes of those two renders
made by the build BEFORE the reflection path existed (fcc3d97, the same bytes
40_stereo_kaynak produced with it), so equality is a cross-build proof that
everything-off output is bit-identical.

CLICKS. Counted on the REFLECTIONS ALONE, (on - off): the dry path is
identical in both renders (proved by the gain-0 check), so the difference is
exactly what the reflection path added. A sample of it whose second
difference is larger than a sum of 440 Hz components at that signal's own
peak can produce, with a 4x margin - 4 * peak * (2 pi 440 / rate)^2 - is a
click the reflections made. Measuring the sum instead let the louder
reflected signal raise the threshold over the dry path's own events."""
import hashlib
import math
import sys

from wav_kontrol import oku

ESKI_MONO = "1ab0a81180e6055bfbb65e6412c5d8282f11d77c243cb5f9f780839ba68b428d"
ESKI_STEREO = "72885b1635ae029688cf0bbe034826126b4366687ac68f6290391c5fc8382333"
"""The same two renders on the HRTF-off flat path, made by fcc3d97 too."""
ESKI_DUZ_MONO = "c6a48446266652654f0952f0bb46491c3495dc95ca86da57295adf2814451479"
ESKI_DUZ_STEREO = "8159c4fc76ec7478a8d4b8db95068fa8ed3b7a20567c7e7eb26f286059637ad2"


def kanallar(ad):
    kanal, hiz, ornek = oku("out/39_%s.wav" % ad)
    if kanal < 2:
        raise SystemExit("stereo degil: " + ad)
    return ornek[0::kanal], ornek[1::kanal], hiz


def baslangic(s, r):
    for i in range(len(s)):
        if abs(s[i]) > 1e-3 or abs(r[i]) > 1e-3:
            return i
    return -1


def rms(x):
    return (sum(v * v for v in x) / len(x)) ** 0.5 if x else 0.0


def db(a, b):
    return 20.0 * math.log10((a + 1e-15) / (b + 1e-15))


def kuyruk(ad):
    """(tail / burst dB, left tail rms, right tail rms, onset, burst rms)"""
    s, r, hiz = kanallar(ad)
    b = baslangic(s, r)
    if b < 0:
        return None
    p0, p1 = b, b + int(0.1 * hiz)
    k0, k1 = p1 + int(0.05 * hiz), p1 + int(0.6 * hiz)
    patlama = rms(s[p0:p1] + r[p0:p1])
    ks, kr = rms(s[k0:k1]), rms(r[k0:k1])
    return db(rms(s[k0:k1] + r[k0:k1]), patlama), ks, kr, b, patlama


def tik_say(s, r, hiz):
    """(count, peak, first event ms) of second-difference events."""
    tepe = max(max(abs(v) for v in s), max(abs(v) for v in r))
    w = 2.0 * math.pi * 440.0 / hiz
    esik = 4.0 * tepe * w * w
    n = 0
    ilk = -1.0
    for kol in (s, r):
        for i in range(2, len(kol)):
            if abs(kol[i] - 2.0 * kol[i - 1] + kol[i - 2]) > esik:
                n += 1
                if ilk < 0 or 1000.0 * i / hiz < ilk:
                    ilk = 1000.0 * i / hiz
    return n, tepe, ilk


def tik(ad, kuru="hareket_kapali"):
    """Clicks of the reflections alone: (ad - kuru)."""
    s1, r1, hiz = kanallar(ad)
    s0, r0, _ = kanallar(kuru)
    m = min(len(s1), len(s0))
    return tik_say([s1[i] - s0[i] for i in range(m)], [r1[i] - r0[i] for i in range(m)], hiz)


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

    k = {}
    for ad in ("oda", "bos", "kapali_oda", "sag", "sol", "sag_kapali", "sol_kapali", "kesik", "duz",
               "stereo", "stereo_kapali"):
        k[ad] = kuyruk(ad)
        if k[ad] is None:
            kontrol(False, "%s: no burst found" % ad)
        else:
            print("     %-14s kuyruk/patlama %+7.1f dB  (sol %.2e, sag %.2e)" % (ad, k[ad][0], k[ad][1], k[ad][2]))
    if any(v is None for v in k.values()):
        print("")
        print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
        return 1

    kontrol(k["oda"][0] > -40.0, "(a) room, reflections on: tail > -40 dB")
    kontrol(k["bos"][0] < -70.0, "(b) no boxes: tail < -70 dB")
    kontrol(k["kapali_oda"][0] < -70.0, "(c) room, reflections off: tail < -70 dB")
    def yansiyan(on, off):
        """Per ear RMS of (on - off) over the burst and 700 ms after its onset:
        the dry path is identical in both renders, so this is the reflections
        alone - the single wall's reflection arrives inside the burst."""
        s1, r1, hiz = kanallar(on)
        s0, r0, _ = kanallar(off)
        b1 = baslangic(s1, r1)
        b0 = baslangic(s0, r0)
        n = int(0.7 * hiz)
        ds = [s1[b1 + i] - s0[b0 + i] for i in range(n)]
        dr = [r1[b1 + i] - r0[b0 + i] for i in range(n)]
        return rms(ds), rms(dr)

    ys = yansiyan("sag", "sag_kapali")
    yl = yansiyan("sol", "sol_kapali")
    sag = db(ys[1], ys[0])
    sol = db(yl[0], yl[1])
    print("     tek duvar: sag kulak - sol kulak %+.1f dB; donuk dinleyicide sol - sag %+.1f dB" % (sag, sol))
    kontrol(sag >= 3.0, "(d) wall on the right: right ear >= 3 dB above left")
    kontrol(sol >= 3.0, "(d) listener turned round: the wall is on the left, left ear >= 3 dB above right")
    kontrol(k["kesik"][0] > -40.0, "(e) attenuation 0 during the tail: the tail survives (> -40 dB)")
    kontrol(k["duz"][0] > -40.0, "(f) HRTF off: the flat path has a tail (> -40 dB)")
    kontrol(k["stereo"][0] > -40.0, "(j) stereo L-only file: tail > -40 dB")

    """DRY UNCHANGED: the same render with the reflection path fully running
    but mixed at gain 0 must be the reflections-off render, every sample."""
    for on, off in (("oda_g0", "kapali_oda"), ("stereo_g0", "stereo_kapali")):
        s1, r1, hiz = kanallar(on)
        s0, r0, _ = kanallar(off)
        n = min(len(s1), len(s0))
        fark = max(max(abs(s1[i] - s0[i]), abs(r1[i] - r0[i])) for i in range(n))
        print("     %s / %s: en buyuk fark %.2e (%d / %d kare)" % (on, off, fark, len(s1), len(s0)))
        kontrol(len(s1) == len(s0) and fark == 0.0, "(j) %s: dry path unchanged (identical to reflections off)" % on)

    """NaN / Inf in any render. One check per render, so a bad one is a FAIL
and the summary line cannot pass regardless."""
    temiz = True
    for ad in ("oda", "bos", "kapali_oda", "sag", "sol", "kesik", "duz", "stereo", "stereo_kapali",
               "hareket_kapali", "hareket_acik", "hareket_gecis", "duckrampa"):
        s, r, _ = kanallar(ad)
        kotu = sum(1 for v in s + r if not math.isfinite(v))
        tepe = max(max(abs(v) for v in s), max(abs(v) for v in r))
        if kotu or tepe >= 0.99:
            temiz = False
            print("     (g) %s: %d non-finite samples, peak %.4f" % (ad, kotu, tepe))
    kontrol(temiz, "(g) no NaN/Inf or clipping in any render")

    s0, r0, hiz0 = kanallar("hareket_kapali")
    n0, t0, i0 = tik_say(s0, r0, hiz0)
    n1, t1, i1 = tik("hareket_acik")
    n2, t2, i2 = tik("hareket_gecis")
    print("     tik: kuru yol %d (tepe %.3f); yalniz yansima: acik %d (tepe %.3f, ilk %.1f ms), "
          "her 200 ms gecis %d (tepe %.3f, ilk %.1f ms)" % (n0, t0, n1, t1, i1, n2, t2, i2))
    kontrol(n1 <= n0 * 0.05, "(h) moving source: the reflections add no more than 5% of the dry path's clicks")
    kontrol(n2 <= n0 * 0.05, "(i) toggling every 200 ms: the reflections add no more than 5% of the dry path's clicks")

    """THE REFLECTIONS FOLLOW THE WORLD BUS. Same timeline as the room render,
    so its tail window is used as is: at bus volume 50 the tail is the room's
    -6.02 dB (+/-1.5 dB: each render's simulation is its own Monte Carlo
    run), at volume 0 or duck 0 it is silent."""
    b0 = k["oda"][3]
    s, r, hiz = kanallar("oda")
    k0, k1 = b0 + int(0.15 * hiz), b0 + int(0.7 * hiz)
    oda_k = rms(s[k0:k1] + r[k0:k1])
    for ad in ("bus50", "bus0", "duck0"):
        s, r, _ = kanallar(ad)
        v = rms(s[k0:k1] + r[k0:k1])
        print("     %s kuyruk / oda kuyrugu %+.1f dB (rms %.2e)" % (ad, db(v, oda_k), v))
        if ad == "bus50":
            kontrol(abs(db(v, oda_k) + 6.02) < 1.5, "(n) world bus at 50: reflections -6 dB (+/-1.5)")
        else:
            kontrol(v < 1e-6, "(n) world bus %s: reflections silent" % ("volume 0" if ad == "bus0" else "duck 0"))

    """A DUCK RAMP REACHES THE REFLECTIONS. The world bus ducks to 0 from
150 to 450 ms after the onset; the dry burst ended at 100 ms, so both
windows hold reflections alone. Mid-ramp (250-350 ms) the tail is lower
than the room's by more than 1 dB but still there (above -30 dB): a ramp,
not a step. From 500 ms on it is silent."""
    s, r, hiz = kanallar("duckrampa")
    b = baslangic(s, r)
    so, ro, _ = kanallar("oda")
    bo = k["oda"][3]
    def pencere(x, y, bas, a, z):
        return rms(x[bas + int(a * hiz):bas + int(z * hiz)] + y[bas + int(a * hiz):bas + int(z * hiz)])
    orta = db(pencere(s, r, b, 0.25, 0.35), pencere(so, ro, bo, 0.25, 0.35))
    son = pencere(s, r, b, 0.5, 0.7)
    print("     duck rampasi: orta / oda %+.1f dB, sonrasi rms %.2e" % (orta, son))
    kontrol(-30.0 < orta < -1.0, "(n) a duck ramp: the tail falls gradually mid-ramp (-30..-1 dB)")
    kontrol(son < 1e-6, "(n) a duck ramp: silent once the ramp is done")

    """THE TAIL OUTLIVES THE CHANNEL. A one-shot that ends with its burst,
    and a looping tone stopped 320 ms into the render: what follows the end
    is the reflections alone (the dry path stops), and it must be there."""
    kb = kuyruk("biten")
    if kb is None:
        kontrol(False, "(l) one-shot that ends: no burst found")
    else:
        print("     biten tek atis: kuyruk/patlama %+.1f dB" % kb[0])
        kontrol(kb[0] > -40.0, "(l) a one-shot that ends: its reflections ring out (> -40 dB)")
    s, r, hiz = kanallar("durdurulan")
    dur = int(0.32 * hiz)
    once = rms(s[dur - int(0.2 * hiz):dur] + r[dur - int(0.2 * hiz):dur])
    sonra = rms(s[dur + int(0.1 * hiz):dur + int(0.6 * hiz)] + r[dur + int(0.1 * hiz):dur + int(0.6 * hiz)])
    print("     stop(): 100-600 ms sonrasi / oncesi %+.1f dB" % db(sonra, once))
    kontrol(db(sonra, once) > -40.0, "(m) stop(): the reflections ring out after the dry sound stops (> -40 dB)")

    for ad, eski in (("hash_mono", ESKI_MONO), ("hash_stereo", ESKI_STEREO),
                     ("hash_duz_mono", ESKI_DUZ_MONO), ("hash_duz_stereo", ESKI_DUZ_STEREO)):
        with open("out/39_%s.wav" % ad, "rb") as f:
            h = hashlib.sha256(f.read()).hexdigest()
        print("     %s %s" % (ad, h))
        kontrol(h == eski, "(k) %s: everything off is bit-identical to the build before reflections" % ad)

    print("")
    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
