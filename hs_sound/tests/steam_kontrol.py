"""Reads 40b_steam_dogrudan's renders back and asserts what the switchable
direct path promised. Every number is printed, pass or fail.

LEVEL is RMS over both ears from 400 to 1200 ms: past the file's onset and
the first blocks, and before the shutdown fade that follows the render.

CLICKS are counted on (render - hand render) with yansima_kontrol's
second-difference detector (440 Hz, 4x margin): what steam, or the toggle,
added to the hand path. The bound is Task 3's: no more than 5% of the hand
path's own events.

THE BYPASS. 40b_hash_* play a sound behind the wall with steam on for 400 ms,
then hand; 40b_ref_* are hand throughout. Equal samples once the glide is over
prove the bypassed chain is the hand chain; 39_yansima's own hash check
against the fcc3d97 constants proves hand mode is the build before."""
import math
import sys

from wav_kontrol import oku
from yansima_kontrol import tik_say


def kanallar(ad):
    kanal, hiz, ornek = oku("out/40b_%s.wav" % ad)
    if kanal < 2:
        raise SystemExit("stereo degil: " + ad)
    return ornek[0::kanal], ornek[1::kanal], hiz


def rms(x):
    return (sum(v * v for v in x) / len(x)) ** 0.5 if x else 0.0


def db(a, b):
    return 20.0 * math.log10((a + 1e-15) / (b + 1e-15))


def seviye(ad):
    s, r, hiz = kanallar(ad)
    a, z = int(0.4 * hiz), int(1.2 * hiz)
    return rms(s[a:z] + r[a:z]), rms(s[a:z]), rms(r[a:z])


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

    for m in ("1", "5", "20"):
        e = seviye("el_" + m)[0]
        st = seviye("steam_" + m)[0]
        print("     %s m: el %.4e, steam %.4e, fark %+.3f dB" % (m, e, st, db(st, e)))
        kontrol(abs(db(st, e)) <= 0.5, "(c) steam with no scene equals hand within 0.5 dB at %s m" % m)
    e = seviye("yan_el")[0]
    st = seviye("yan_steam")[0]
    print("     yan duvar 5 m: fark %+.3f dB" % db(st, e))
    kontrol(abs(db(st, e)) <= 0.5, "(c) steam with a wall off the path equals hand within 0.5 dB")

    bos = seviye("bos_steam")[0]
    duvar = seviye("duvar_steam")[0]
    print("     duvar: steam %+.1f dB against no wall" % db(duvar, bos))
    kontrol(db(duvar, bos) <= -10.0, "(a) 0.5 m concrete in steam mode: >= 10 dB lower")

    s1, r1, _ = kanallar("el_duvar")
    s0, r0, _ = kanallar("el_5")
    esit = len(s1) == len(s0) and all(s1[i] == s0[i] and r1[i] == r0[i] for i in range(len(s1)))
    kontrol(esit, "(b) hand mode with the wall and no script occlusion: identical to no wall")

    y = seviye("duvar_yansima")[0]
    print("     duvar + yansima: %+.1f dB against no wall" % db(y, bos))
    kontrol(db(y, bos) <= -10.0, "(e) steam with reflections on: the dry path is still >= 10 dB lower")

    b = seviye("st_bos")
    d = seviye("st_duvar")
    print("     stereo: sol %+.1f dB, sag %+.1f dB" % (db(d[1], b[1]), db(d[2], b[2])))
    kontrol(db(d[1], b[1]) <= -10.0 and db(d[2], b[2]) <= -10.0, "(f) stereo source behind the wall: both channels >= 10 dB lower")

    temiz = True
    for ad in ("el_1", "el_5", "el_20", "steam_1", "steam_5", "steam_20", "bos_steam", "duvar_steam",
               "duvar_yansima", "st_bos", "st_duvar", "hareket_el", "hareket_steam", "hareket_gecis",
               "betik_el", "betik_gecis", "canli_duvar", "canli_bos",
               "dur_duvar", "dur_bos", "ui_duvar", "ui_bos", "muzik_duvar", "muzik_bos", "ortam_duvar",
               "ses_duvar", "kapi_ic", "kapi_bos", "kapi_arka", "zemin_bos", "zemin_duz", "zemin_blok",
               "blok_ic_bos", "blok_ic"):
        s, r, _ = kanallar(ad)
        kotu = sum(1 for v in s + r if not math.isfinite(v))
        tepe = max(max(abs(v) for v in s), max(abs(v) for v in r))
        if kotu or tepe >= 0.99:
            temiz = False
            print("     %s: %d non-finite samples, peak %.4f" % (ad, kotu, tepe))
    kontrol(temiz, "no NaN/Inf or clipping in any render")

    for ad, el in (("hareket_steam", "hareket_el"), ("hareket_gecis", "hareket_el"),
                   ("betik_gecis", "betik_el")):
        s0, r0, hiz = kanallar(el)
        n0, t0, _ = tik_say(s0, r0, hiz)
        s1, r1, _ = kanallar(ad)
        m = min(len(s1), len(s0))
        n, t, ilk = tik_say([s1[i] - s0[i] for i in range(m)], [r1[i] - r0[i] for i in range(m)], hiz)
        print("     tik: %s %d (tepe %.3f); %s - el: %d (tepe %.3f, ilk %.1f ms)" % (el, n0, t0, ad, n, t, ilk))
        kontrol(n <= n0 * 0.05, "(d) %s adds no more than 5%% of the %s render's clicks" % (ad, el))

    """The toggle with the script's occlusion on moves the level by 20 dB each
    time: 10 ms windows, the largest change between neighbours. A step in one
    block puts most of the 20 dB between two windows; the glide's largest
    single block is its first, 8% of the gap (+4.7 dB from -20 dB)."""
    s, r, hiz = kanallar("betik_gecis")
    w = int(0.01 * hiz)
    seviyeler = [20.0 * math.log10(rms(s[i:i + w] + r[i:i + w]) + 1e-12)
                 for i in range(int(0.05 * hiz), int(1.95 * hiz) - w, w)]
    adim = max(abs(seviyeler[i] - seviyeler[i - 1]) for i in range(1, len(seviyeler)))
    print("     betik okluzyonuyla gecis: en buyuk 10 ms adim %.2f dB (aralik %.1f..%.1f dB)"
          % (adim, min(seviyeler), max(seviyeler)))
    kontrol(max(seviyeler) - min(seviyeler) >= 15.0, "the toggle with script occlusion moves the level (>= 15 dB)")
    kontrol(adim <= 6.0, "the toggle with script occlusion glides: no 10 ms step above 6 dB")

    """ONSET, live-like: the sound's first 20 ms from the first non-zero sample
    of the no-wall render, with no simulator frame after play()."""
    s, r, hiz = kanallar("canli_bos")
    bas = next(i for i in range(len(s)) if abs(s[i]) + abs(r[i]) > 1e-6)
    z = bas + int(0.02 * hiz)
    b = rms(s[bas:z] + r[bas:z])
    s, r, _ = kanallar("canli_duvar")
    d = rms(s[bas:z] + r[bas:z])
    print("     ilk 20 ms (%.1f ms'den): duvar %+.1f dB" % (1000.0 * bas / hiz, db(d, b)))
    kontrol(db(d, b) <= -10.0, "onset: the first 20 ms behind the wall are already >= 10 dB lower")

    """STOP behind the wall: nothing after the stop may be louder than the
    tone was behind the wall before it, and the fade's own 40 ms stay as far
    below the no-wall fade as the wall puts the tone."""
    s, r, hiz = kanallar("dur_duvar")
    a, o, son = int(0.30 * hiz), int(0.48 * hiz), int(0.58 * hiz)
    once = max(max(abs(v) for v in s[a:o]), max(abs(v) for v in r[a:o]))
    sonra = max(max(abs(v) for v in s[o:son]), max(abs(v) for v in r[o:son]))
    f1, f2 = int(0.49 * hiz), int(0.53 * hiz)
    fd = rms(s[f1:f2] + r[f1:f2])
    s, r, _ = kanallar("dur_bos")
    fb = rms(s[f1:f2] + r[f1:f2])
    print("     stop: tepe once %.3e, sonra %.3e (x%.2f); fade %+.1f dB against no wall"
          % (once, sonra, sonra / (once + 1e-15), db(fd, fb)))
    kontrol(sonra <= 1.25 * once, "stop behind the wall: no tick above the occluded level")
    kontrol(db(fd, fb) <= -10.0, "stop behind the wall: the fade is >= 10 dB below the no-wall fade")

    """Steam occludes the diegetic buses only."""
    for bus, ad in (("ui", "ui"), ("music", "muzik")):
        e = seviye(ad + "_bos")[0]
        d = seviye(ad + "_duvar")[0]
        print("     %s: duvar %+.3f dB" % (bus, db(d, e)))
        kontrol(abs(db(d, e)) <= 0.5, "a positioned %s sound behind the wall in steam mode is not attenuated" % bus)
    for bus, ad in (("ambience", "ortam"), ("voice", "ses")):
        d = seviye(ad + "_duvar")[0]
        print("     %s: duvar %+.1f dB" % (bus, db(d, bos)))
        kontrol(db(d, bos) <= -10.0, "an %s sound behind the wall in steam mode is >= 10 dB lower" % bus)

    """A source inside a scene box (a door closing in its own cell) is moved
to where the line to the listener leaves the box: the box no longer muffles
its own sound, and a source behind the door is still behind it."""
    e = seviye("kapi_bos")[0]
    d = seviye("kapi_ic")[0]
    print("     kapinin icinde: %+.2f dB against no door" % db(d, e))
    kontrol(abs(db(d, e)) <= 1.0, "a source at the centre of a closed door box: within 1 dB of no door")
    d = seviye("kapi_arka")[0]
    print("     kapinin arkasinda: %+.1f dB against no door" % db(d, bos))
    kontrol(db(d, bos) <= -10.0, "a source behind the door is still >= 10 dB lower")

    """THE FLOOR UNDER THE PLAYER (darkness_and_dead feeds a platform as a
plane or slab whose top is at z -0.5, half a cell below the player): rays at
z 0 must not touch it, and a source inside the slab is moved out of it."""
    e = seviye("zemin_bos")[0]
    for ad, ne in (("zemin_duz", "a flat floor plane"), ("zemin_blok", "a solid slab")):
        d = seviye(ad)[0]
        print("     %s: %+.3f dB against no floor" % (ad, db(d, e)))
        kontrol(abs(db(d, e)) <= 0.5, "source and listener at z 0 over %s at z -0.5: within 0.5 dB of no floor" % ne)
    e = seviye("blok_ic_bos")[0]
    d = seviye("blok_ic")[0]
    print("     blok icinde (8, 3, -3): %+.3f dB against no slab" % db(d, e))
    kontrol(abs(db(d, e)) <= 1.0, "a source inside the slab: within 1 dB of no slab (moved to its top face)")

    """THE BYPASS. Steam for the first 400 ms (the sound occluded), then hand:
    from 1.5 s on - the glide back to 1 is over by ~1.3 s, the HRTF's memory of
    the occluded input long before the end - the samples equal hand mode's."""
    for ad in ("mono", "stereo", "duz_mono"):
        s1, r1, hiz = kanallar("hash_" + ad)
        s0, r0, _ = kanallar("ref_" + ad)
        a, z = int(0.10 * hiz), int(0.35 * hiz)
        ilk = db(rms(s1[a:z] + r1[a:z]), rms(s0[a:z] + r0[a:z]))
        a, z = int(1.5 * hiz), int(1.95 * hiz)
        esit = len(s1) == len(s0) and s1[a:z] == s0[a:z] and r1[a:z] == r0[a:z]
        fark = sum(1 for i in range(a, min(z, len(s1), len(s0))) if s1[i] != s0[i] or r1[i] != r0[i])
        print("     %s: steam bolumu %+.1f dB, 1.5-1.95 s farkli ornek %d" % (ad, ilk, fark))
        kontrol(ilk <= -10.0, "%s: steam occluded the sound before the switch to hand" % ad)
        kontrol(esit, "%s: after the switch to hand the samples equal hand mode's exactly" % ad)

    print("")
    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
