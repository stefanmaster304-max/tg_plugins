"""Asserts that pitch reaches the audio and leaves no discontinuity.

THE FREQUENCY CHECK COMES FIRST and it is the load-bearing one. Pitch was a
pure stub before this change - it stored what the game wrote and applied none
of it - and a stub produces exactly the same step numbers as a perfect
implementation, because in both cases nothing happens to the waveform. So the
first thing to establish is that the pitch is doing something at all: 95% of
480 Hz is 456 Hz, and the render is asked directly.

Only then does a clean step reading mean anything. The claim it answers is the
game's own comment (sound_pool.nvgt:337), which blamed "the SetPitch call
itself" for a jump 75 times the median and concluded the front/back pitch cue
had to be given up.
"""
import math
import sys

from frekans_kontrol import frekans
from wav_kontrol import oku

GENLIK = 0.5
FREKANS = 480.0


def en_buyuk_atlama(yol):
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None, None
    en = 0.0
    for c in range(kanal):
        kol = ornek[c::kanal]
        for j in range(1, len(kol)):
            d = abs(kol[j] - kol[j - 1])
            if d > en:
                en = d
    return en, hiz


def olc_frekans(yol, bas_ms, son_ms):
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None
    kol = ornek[0::kanal]
    kol = kol[int(bas_ms * hiz / 1000.0):int(son_ms * hiz / 1000.0)]
    return frekans(kol, hiz) if len(kol) > hiz // 100 else None


def main():
    gecen = basarisiz = 0

    """A sine's own largest per-sample change. Nothing the pitch does may
    exceed it; a discontinuity would, by a lot - the comment reports 75x."""
    mesru = GENLIK * 2.0 * math.pi * FREKANS / 48000.0
    print("   mesru maksimum %.4f (0.5 genlikli %.0f Hz sinus)" % (mesru, FREKANS))

    """POSITIVE CONTROL FIRST: without it every clean verdict below is equally
    consistent with the pitch never being applied."""
    f_once = olc_frekans("out/23_pitch_bir.wav", 300, 1200)
    f_sonra = olc_frekans("out/23_pitch_bir.wav", 1400, 2200)
    if f_once is None or f_sonra is None:
        print("FAIL frekans olculemedi")
        return 1
    print("   pitch 100 -> %.1f Hz,  pitch 95 -> %.1f Hz  (beklenen %.0f ve %.0f)"
          % (f_once, f_sonra, FREKANS, FREKANS * 0.95))
    if abs(f_once - FREKANS) < 8.0 and abs(f_sonra - FREKANS * 0.95) < 8.0:
        print("OK   pitch gercekten sese ulasiyor (480 -> 456 Hz olculdu)")
        gecen += 1
    else:
        print("FAIL pitch sese ulasmiyor - asagidaki temiz sonuclar anlamsiz")
        basarisiz += 1

    for ad, aciklama in (("sabit", "hic pitch yazilmayan (taban)"),
                         ("bir", "tek 100->95 degisimi"),
                         ("cok", "100 ms'de bir, 20 degisim")):
        atlama, _ = en_buyuk_atlama("out/23_pitch_%s.wav" % ad)
        if atlama is None:
            print("FAIL okunamadi: %s" % ad)
            basarisiz += 1
            continue
        oran = atlama / mesru
        print("   %-6s en buyuk atlama %.4f = mesrunun %.2f kati   (%s)"
              % (ad, atlama, oran, aciklama))
        """1.5 leaves room for quantisation in the 16 bit file while staying far
        under anything a real discontinuity would produce."""
        if oran < 1.5:
            print("OK   %s: sureksizlik yok" % ad)
            gecen += 1
        else:
            print("FAIL %s: sureksizlik var (mesrunun %.2f kati)" % (ad, oran))
            basarisiz += 1

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
