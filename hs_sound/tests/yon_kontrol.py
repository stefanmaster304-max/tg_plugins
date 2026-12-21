"""Asserts that 07_hrtf_direction's renders are actually spatialised.

A source on the right must be louder in the right ear and vice versa. The
threshold is 3 dB: the HRTF's own interaural level difference at the sides
measured about 4-5 dB in this game, so 3 dB sits under that while staying
clearly above any noise - it proves a direction cue exists without asserting
a particular HRTF's exact magnitude.

Also checks for NaN, and checks it the only way that works: a NaN compares
false against everything, so the test is "is the value inside a sane range",
never "is it not NaN". A range check written the other way round
(value > huge -> fail) passes NaN silently, and a NaN entering the binaural
effect poisons its state permanently.
"""
import math
import sys

from wav_kontrol import oku

ESIK_DB = 3.0


def olc(yol):
    kanal, hiz, ornek = oku(yol)
    if kanal < 2:
        return None
    sol = ornek[0::kanal]
    sag = ornek[1::kanal]
    rs = (sum(x * x for x in sol) / len(sol)) ** 0.5 if sol else 0.0
    rr = (sum(x * x for x in sag) / len(sag)) ** 0.5 if sag else 0.0
    ts = max((abs(x) for x in sol), default=0.0)
    tr = max((abs(x) for x in sag), default=0.0)
    return {"rms_sol": rs, "rms_sag": rr, "tepe_sol": ts, "tepe_sag": tr}


def db(a, b):
    return 20.0 * math.log10((a + 1e-9) / (b + 1e-9))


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

    d = {}
    for ad in ("sag", "sol", "on", "ustte", "mono"):
        m = olc("out/07_%s.wav" % ad)
        if m is None:
            print("FAIL out/07_%s.wav okunamadi" % ad)
            basarisiz += 1
            continue
        d[ad] = m

    if "sag" in d:
        f = db(d["sag"]["rms_sag"], d["sag"]["rms_sol"])
        print("     sagdaki kaynak: sag-sol = %+.2f dB" % f)
        kontrol(f > ESIK_DB, "sagdaki kaynak sag kulakta daha yuksek (>%.0f dB)" % ESIK_DB)
    if "sol" in d:
        f = db(d["sol"]["rms_sag"], d["sol"]["rms_sol"])
        print("     soldaki kaynak: sag-sol = %+.2f dB" % f)
        kontrol(f < -ESIK_DB, "soldaki kaynak sol kulakta daha yuksek (<-%.0f dB)" % ESIK_DB)
    if "on" in d:
        f = db(d["on"]["rms_sag"], d["on"]["rms_sol"])
        print("     ondeki kaynak:  sag-sol = %+.2f dB" % f)
        """Dead ahead is symmetric: both ears get the same level. 1.5 dB of
        slack because a measured HRIR is not perfectly symmetric."""
        kontrol(abs(f) < 1.5, "ondeki kaynak iki kulakta dengeli (|fark| < 1.5 dB)")

    """NaN and runaway output. Written as 'inside a sane range' so NaN fails:
    every comparison against NaN is false."""
    for ad, m in d.items():
        for anahtar in ("rms_sol", "rms_sag", "tepe_sol", "tepe_sag"):
            v = m[anahtar]
            kontrol(0.0 <= v < 4.0, "%s %s sonlu ve makul (%.4f)" % (ad, anahtar, v))

    """Review Focus 1, rendered side. The pure-math side is solid in
    05_space_state, but here the only assertion used to be a range check that
    0.0 satisfies - so a distance-0 source rendering pure SILENCE passed. The
    degenerate direction returns straight ahead, so this render must be both
    audible AND balanced, and it must match the front-facing case."""
    if "ustte" in d and "on" in d:
        tu = max(d["ustte"]["tepe_sol"], d["ustte"]["tepe_sag"])
        print("     mesafe 0 tepe %.6f, onde duran kaynak tepe %.6f"
              % (tu, max(d["on"]["tepe_sol"], d["on"]["tepe_sag"])))
        kontrol(tu > 0.1, "mesafe 0 kaynak SESSIZ DEGIL")
        f = db(d["ustte"]["rms_sag"], d["ustte"]["rms_sol"])
        kontrol(abs(f) < 1.5, "mesafe 0 kaynak dengeli (dejenere yon ileri donuyor)")
        """LEVEL is deliberately NOT compared any more, only direction.

        This used to assert that a source at distance 0 came out at the same
        level as one in front, which held only because the 1/r model had a
        flat zone inside its reference distance - every distance from 0 to 15
        gave full gain. The game's actual model (linear in dB, king's default)
        has no flat zone: distance 0 is 0 dB and the front source, being
        further away, is quieter. The old assertion was testing the flat zone,
        not the degenerate direction.

        What matters here is that a zero-distance source is audible and
        BALANCED, which the two checks above establish - the degenerate
        direction falls back to straight ahead rather than producing a NaN or
        a hard pan."""
        orn = abs(db(d["ustte"]["rms_sol"], d["on"]["rms_sol"]))
        print("     mesafe 0 ile on arasindaki fark %.3f dB (seviye kiyaslanmiyor)" % orn)

    if "mono" in d:
        kontrol(d["mono"]["rms_sol"] > 0.001 or d["mono"]["rms_sag"] > 0.001,
                "mono kaynak sessiz degil")
        f = db(d["mono"]["rms_sag"], d["mono"]["rms_sol"])
        print("     mono kaynak:    sag-sol = %+.2f dB" % f)
        kontrol(f > ESIK_DB, "mono kaynak da yone gore uzamsallastirildi")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
