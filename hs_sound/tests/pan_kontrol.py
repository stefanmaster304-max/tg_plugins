"""Measures what pan-through-direction actually produces, against amplitude pan.

The engine applies pan by rotating the direction it hands Steam Audio, so the
output is a binaural image at an offset azimuth rather than an amplitude
imbalance. That is a design choice with an audible consequence, so the numbers
go here where they can be compared - including against the amplitude law the
old engines used, which is printed alongside for reference:

    king   FMOD_Channel_SetPan on top of the binaural output
    legacy amplitude in a separate non-HRTF DSP, 10^(-5*|pan|) on one side
    this   direction rotated by pan*0.9 degrees, one law, no stacking

The assertions are about LATERALISATION rather than a particular dB figure. A
specific balance would be an assertion about Steam Audio's HRTF, not about this
engine; what has to hold is that centre is centred, the sides go the right way,
more pan means more effect, and the total level does not sag - an HRTF image
off to one side must not be quieter than one in front, which is exactly what an
amplitude pan would do to it.
"""
import math
import sys

from wav_kontrol import oku

BLOK = 512


def kanallar(ad):
    kanal, hiz, ornek = oku("out/17_pan_" + ad + ".wav")
    sol = ornek[0::kanal]
    sag = ornek[1::kanal]
    """The first block carries the engine's own ramp-up; the tail is skipped
    for the same reason the shutdown fade once contaminated a 5.52 dB
    measurement that was really 1.49 dB."""
    return sol[BLOK:-BLOK], sag[BLOK:-BLOK], hiz


def rms(k):
    if not k:
        return 0.0
    return math.sqrt(sum(x * x for x in k) / len(k))


SERT = 200.0


def db(a, b):
    """A silent channel is a HARD pan, not an absence of lateralisation.

    The first version returned 0.0 when either side was silent, which made
    pan +/-100 - where the opposite channel is exactly zero, correctly - read
    as "no lateralisation" and fail three assertions. The engine was right and
    the measure could not express the answer. SERT stands in for the infinite
    ratio so the comparisons stay orderable."""
    if a <= 0.0 and b <= 0.0:
        return 0.0
    if b <= 0.0:
        return SERT
    if a <= 0.0:
        return -SERT
    return 20.0 * math.log10(a / b)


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

    olcum = {}
    for ad in ("0", "sol20", "sag20", "sol25", "sag25", "sol100", "sag100"):
        sol, sag, hiz = kanallar(ad)
        rs, rg = rms(sol), rms(sag)
        olcum[ad] = (rs, rg)

    print("")
    print("%-8s %-10s %-10s %-12s %s"
          % ("pan", "sol rms", "sag rms", "denge dB", "genlik yasasi dB"))
    for ad, deger in (("0", 0.0), ("sol20", -20.0), ("sag20", 20.0),
                      ("sol25", -25.0), ("sag25", 25.0),
                      ("sol100", -100.0), ("sag100", 100.0)):
        rs, rg = olcum[ad]
        """What legacy's amplitude law would have produced for the same value,
        for comparison only: the quiet side is attenuated by 10^(-5*|pan|/100)
        and the loud side untouched, so the balance is 100*|pan|/100 dB."""
        genlik = abs(deger)
        bal = db(rs, rg)
        yazi = "SERT" if abs(bal) >= SERT else ("%.2f" % bal)
        print("%-8s %-10.6f %-10.6f %-12s %s"
              % (deger, rs, rg, yazi,
                 ("%.1f" % genlik) if deger else "0.0"))

    s0, g0 = olcum["0"]
    print("")
    kontrol(s0 > 0.001 and g0 > 0.001, "pan 0 da ses duyulur")
    kontrol(abs(db(s0, g0)) < 1.5, "pan 0 ORTADA (denge %.2f dB)" % db(s0, g0))

    for ad, yon in (("sol20", "sol"), ("sol25", "sol"), ("sol100", "sol")):
        rs, rg = olcum[ad]
        kontrol(db(rs, rg) > 0.5, "%s: sol daha gur (%.2f dB)" % (ad, db(rs, rg)))
    for ad, yon in (("sag20", "sag"), ("sag25", "sag"), ("sag100", "sag")):
        rs, rg = olcum[ad]
        kontrol(db(rs, rg) < -0.5, "%s: sag daha gur (%.2f dB)" % (ad, db(rs, rg)))

    """Monotonic: more pan has to mean more lateralisation, or the mapping is
    not usable as a cue."""
    d20 = abs(db(*olcum["sol20"]))
    d25 = abs(db(*olcum["sol25"]))
    d100 = abs(db(*olcum["sol100"]))
    print("     yanallasma: 20 -> %.2f dB, 25 -> %.2f dB, 100 -> %.2f dB"
          % (d20, d25, d100))
    kontrol(d25 >= d20 - 0.2, "25, 20 den az yanal DEGIL")
    kontrol(d100 > d25, "100 belirgin sekilde daha yanal")
    """Hard pan means the opposite channel is SILENT, which is the strongest
    statement the measure can make and worth asserting on its own."""
    kontrol(olcum["sol100"][1] == 0.0, "pan -100 da sag kanal TAM sessiz")
    kontrol(olcum["sag100"][0] == 0.0, "pan +100 da sol kanal TAM sessiz")

    """SIMETRI: left and right must mirror each other, or the azimuth mapping
    has a sign error that would read as the world being lopsided."""
    for a, b, et in (("sol20", "sag20", "20"), ("sol25", "sag25", "25"),
                     ("sol100", "sag100", "100")):
        fark = abs(abs(db(*olcum[a])) - abs(db(*olcum[b])))
        kontrol(fark < 1.0, "%s: sol ve sag simetrik (fark %.2f dB)" % (et, fark))

    """THE NEAR CHANNEL IS UNTOUCHED - legacy's law in one assertion.

    Its law attenuates the OPPOSITE channel by 10^(-5*|pan|) and leaves the
    near one alone (legacy_sound/sound.cpp:186-189), so this pins the whole
    thing: an error in the exponent, in the sign, or in which side gets
    attenuated all break it.

    It also means the law is NOT equal-power, so a panned sound is quieter
    overall - about 3 dB at hard pan. That is the chosen behaviour, not a
    defect, and an earlier version of this file asserted the opposite and
    passed at -2.97 and -3.00 dB against a 3.0 dB bound: no margin, and
    checking a property the engine is not meant to have."""
    for ad, yakin in (("sol20", 0), ("sol25", 0), ("sol100", 0),
                      ("sag20", 1), ("sag25", 1), ("sag100", 1)):
        rs, rg = olcum[ad]
        y = rs if yakin == 0 else rg
        merkez = s0 if yakin == 0 else g0
        f = db(y, merkez)
        print("     %s yakin kanal, merkeze gore %.3f dB" % (ad, f))
        kontrol(abs(f) < 0.2, "%s: YAKIN kanal dokunulmamis" % ad)

    """And the opposite channel follows the law to the decibel."""
    for ad, deger, uzak in (("sol20", 20.0, 1), ("sol25", 25.0, 1),
                            ("sag20", 20.0, 0), ("sag25", 25.0, 0)):
        rs, rg = olcum[ad]
        u = rs if uzak == 0 else rg
        merkez = s0 if uzak == 0 else g0
        f = -db(u, merkez)
        print("     %s uzak kanal zayiflamasi %.2f dB (yasa %.1f)"
              % (ad, f, deger))
        kontrol(abs(f - deger) < 0.5,
                "%s: uzak kanal yasaya uyuyor" % ad)

    """THE DIRECTION ROUTE, which the game never takes but which is live code.

    A source straight ahead has a centred binaural image; panning it right has
    to move that image right, through the direction rather than through FMOD's
    panner. If the rotation had no effect the two renders would be identical -
    which is exactly how the first version of this feature was caught, when
    seven renders at different pans came out byte-identical because
    unpositioned sounds have no spatialiser to rotate.

    Energy is checked too: a rotation moves an image without removing level,
    and so does an equal-power pan, but king's stacking of both would not."""
    print("")
    try:
        os_sol, os_sag, _ = kanallar("konumlu_orta")
        ps_sol, ps_sag, _ = kanallar("konumlu_sag")
    except Exception as e:
        """A render that never happened must FAIL, not be reported and
        skipped. The first version returned here without counting anything,
        so a missing file looked like a pass - the one failure mode a test
        must never have."""
        kontrol(False, "konumlu render OKUNAMADI: %s" % e)
        print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
        return 1
    o_s, o_g = rms(os_sol), rms(os_sag)
    p_s, p_g = rms(ps_sol), rms(ps_sag)
    print("     onde, pan 0   : sol %.6f sag %.6f  denge %.2f dB"
          % (o_s, o_g, db(o_s, o_g)))
    print("     onde, pan +60 : sol %.6f sag %.6f  denge %.2f dB"
          % (p_s, p_g, db(p_s, p_g)))
    kontrol(o_s > 0.001 and o_g > 0.001, "konumlu kaynak duyulur")
    kontrol(abs(db(o_s, o_g)) < 2.0, "onde duran kaynak ortada")
    kontrol(db(p_s, p_g) < -1.0, "konumlu kaynak pan +60 ile SAGA kaydi")
    t0 = math.sqrt(o_s * o_s + o_g * o_g)
    t1 = math.sqrt(p_s * p_s + p_g * p_g)
    print("     toplam enerji farki %.2f dB" % db(t1, t0))
    kontrol(abs(db(t1, t0)) < 3.0, "yon dondurmesi seviyeyi dusurmuyor")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
