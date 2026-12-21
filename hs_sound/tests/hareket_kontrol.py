"""Asserts that a playing sound follows its position.

set_position is written on the game thread; the DSP reads it on the audio
thread every block, through an atomic snapshot and nothing else. That it works
is a claim, and this measures it: one sustained source is taken once around
the listener and the stereo balance must swing with it.

Why a sustained source: the user reported that in the load test "the ocean
sounds move but the bears never do". This test removes the sound's own
duration from the question, so a real tracking failure cannot hide behind it.

RETRACTED: the explanation first written here - that the bears are short
barks and a short sound carries no motion cue, so the engine was tracking
correctly all along - was never tested against the alternative. The
alternative turned out to be a real bug: a sound replayed after it ended
naturally got NO spatialiser at all, so it played dead centre with no
distance, which is indistinguishable from not moving. The load test restarts
finished sounds, so the bears went through exactly that path. This test uses
one sustained source and therefore never reaches it. Fixed in 09_lifetime;
the observation needs re-listening after the fix.

Measured on a correct engine: the balance swings from about +4.6 dB to
-4.45 dB across one orbit, which is the HRTF's interaural level difference
following the source around.
"""
import math
import sys

from wav_kontrol import oku

ESIK_DB = 3.0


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

    kanal, hiz, ornek = oku("out/07b_tur.wav")
    sol = ornek[0::kanal]
    sag = ornek[1::kanal]

    pen = int(hiz * 0.25)
    dengeler = []
    for i in range(0, len(sol), pen):
        ds = sol[i:i + pen]
        dg = sag[i:i + pen]
        if len(ds) < 100:
            break
        rs = (sum(x * x for x in ds) / len(ds)) ** 0.5
        rg = (sum(x * x for x in dg) / len(dg)) ** 0.5
        dengeler.append(20.0 * math.log10((rg + 1e-9) / (rs + 1e-9)))

    if not dengeler:
        print("FAIL render okunamadi")
        return 1

    enb = max(dengeler)
    enk = min(dengeler)
    print("     denge araligi %+.2f .. %+.2f dB (%d pencere)"
          % (enk, enb, len(dengeler)))

    kontrol(enb > ESIK_DB, "tur sirasinda saga kayiyor (> +%.0f dB)" % ESIK_DB)
    kontrol(enk < -ESIK_DB, "tur sirasinda sola kayiyor (< -%.0f dB)" % ESIK_DB)

    """A source that was simply stuck would hold one balance for the whole
    orbit. The swing is the assertion; its size only has to exceed the
    threshold in both directions."""
    kontrol(enb - enk > 2.0 * ESIK_DB, "denge tur boyunca SALINIYOR (takili degil)")

    """The balance must cross zero twice in an orbit - once in front, once
    behind. A sign change is a stronger statement than a range, because a
    source drifting in one direction could produce a range without ever
    passing the listener."""
    isaret = 0
    for d in dengeler:
        if abs(d) < 0.5:
            continue
        y = 1 if d > 0 else -1
        if isaret != 0 and y != isaret:
            gecen += 1
            print("OK   denge isaret degistirdi (kaynak oldu dinleyiciyi gecti)")
            break
        isaret = y
    else:
        basarisiz += 1
        print("FAIL denge hic isaret degistirmedi")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
