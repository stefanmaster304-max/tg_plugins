"""Asserts the LISTENER'S MEDIUM reaches the audio, from the rendered files.

WHY SPECTRUM AND NOT LEVEL. STW does not attenuate world sounds underwater -
its vol = stage*5-100 drives `submerged`, the mixer of the ambience loop that
fades in, not the world - so the medium changes colour and nothing else. A
level check would pass just as well on a filter that was never attached.

WHY GOERTZEL AND NOT A BRIGHTNESS RATIO. The first version of this file used
the first-difference energy that okluzyon_kontrol.py uses, and it reported
0.0001 against 0.0001 for two scenes that differ - a pass on rounding noise.
That measure emphasises highs by 6 dB an octave, so once the cutoff is 350 Hz
there are no highs left for it to weigh and it sits on its floor. The detector
has to have resolution in the band that SURVIVES, which is the same lesson this
project already wrote down once: a detector is chosen for the material, and the
wrong one hides the defect rather than finding it.

So energy is measured AT chosen frequencies - one inside the surviving band and
one above it - and the ratio between them is the colour. Goertzel is exact at a
chosen frequency, needs no FFT, no window and no bin width, and keeps its
resolution from 20 kHz down to a few hundred Hz.

WHAT EACH CASE IS FOR:

  d0          a source at the listener's own position. The path there is zero
              units long and the near gate skips the walk, so if the dry and
              submerged renders do not differ, the case the user reported twice
              is not reachable at all.

  su1343 vs   the depth. 1343 Hz was the first attempt's value and the user
  su350       said it was still not muffled enough; 350 is STW's measured
              figure. The ratio must show 350 as the darker of the two, or the
              correction did not land.

  gecis       the medium switches on 300 ms in. The glide belongs to the
              listener crossing the surface, so the colour must fall over a
              RANGE of windows (one window would be a step, heard as a click)
              and must then SETTLE - the old engine's per-call stepping crept
              on for seconds.

A sound BEHIND A WALL underwater is deliberately not compared here. With the
medium at 350 Hz and the wall's own cutoff at 2500, the medium dominates
completely and the two outputs are genuinely almost identical - which is what
water really does. The claim worth testing is that the path filter KEEPS ITS
RANGE rather than being dragged to the floor, and that is a statement about the
cutoff values; 30_dinleyici_ortami asserts it there (0 with no wall, 2500 with
one, where the shared-filter version put both at the 150 Hz floor).

Usage: ortam_kontrol.py
"""
import math
import os
import sys

from wav_kontrol import oku

"""One band inside what survives a 350 Hz lowpass and one well above it. The
ratio of the two is a colour with resolution across the whole sweep this test
drives.

SEVERAL BINS PER BAND, not one. A single Goertzel bin on noise is a
one-degree-of-freedom estimate and swings by its own size - measured, three
adjacent windows of the transition read 0.055, 2.885, 0.056. Averaging bins
divides that variance by their count, and nine of them is enough for the
steady-state comparisons below."""
BANT_ALT = [200.0, 225.0, 250.0, 275.0, 300.0, 325.0, 350.0, 375.0, 400.0]
BANT_UST = [1200.0, 1350.0, 1500.0, 1650.0, 1800.0, 1950.0, 2100.0, 2250.0, 2400.0]


def goertzel(kol, hiz, frekans):
    """Energy at one frequency, exactly, in one pass."""
    n = len(kol)
    if n < 64:
        return None
    k = 2.0 * math.cos(2.0 * math.pi * frekans / hiz)
    s1 = s2 = 0.0
    for v in kol:
        s0 = v + k * s1 - s2
        s2 = s1
        s1 = s0
    return (s1 * s1 + s2 * s2 - k * s1 * s2) / (n * n)


def bant(kol, hiz, frekanslar):
    """Mean energy over a band's bins."""
    toplam = 0.0
    n = 0
    for f in frekanslar:
        e = goertzel(kol, hiz, f)
        if e is None:
            return None
        toplam += e
        n += 1
    return (toplam / n) if n else None


def renk_dilim(ornek, kanal, bas, son, hiz):
    """E(upper band) / E(lower band): lower means darker. A lowpass at 350 Hz
    takes the upper band down and leaves the lower one, so the ratio tracks the
    cutoff rather than the level."""
    kol = ornek[bas * kanal:son * kanal:kanal]
    ust = bant(kol, hiz, BANT_UST)
    alt = bant(kol, hiz, BANT_ALT)
    if ust is None or alt is None or alt <= 0:
        return None
    return ust / alt


def rms_zarf(yol, pencere_ms=60):
    """THE ENVELOPE, as a level rather than a spectrum. The transition scene
    renders a 2000 Hz tone, well above the submerged cutoff, so the filter
    closing shows up directly in how loud it is - and a level has no estimator
    variance to fight. Measured on noise with one bin, the same envelope swung
    by its own size between neighbouring windows."""
    if not os.path.exists(yol):
        return None, None
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None, None
    adim = int(hiz * pencere_ms / 1000.0)
    n = len(ornek) // kanal
    out = []
    i = 0
    while i + adim <= n:
        kol = ornek[i * kanal:(i + adim) * kanal:kanal]
        t = 0.0
        for v in kol:
            t += v * v
        out.append((t / len(kol)) ** 0.5)
        i += adim
    return out, pencere_ms


def renk(yol, bas_s=0.25):
    if not os.path.exists(yol):
        return None
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None
    n = len(ornek) // kanal
    """Past the attack: the noise file fades in and the engine ramps its gain
    over the first block, and neither is the steady state."""
    bas = int(bas_s * hiz)
    if n - bas < 2048:
        return None
    return renk_dilim(ornek, kanal, bas, n, hiz)


def zarf(yol, pencere_ms=60):
    if not os.path.exists(yol):
        return None, None
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None, None
    adim = int(hiz * pencere_ms / 1000.0)
    n = len(ornek) // kanal
    out = []
    i = 0
    while i + adim <= n:
        r = renk_dilim(ornek, kanal, i, i + adim, hiz)
        out.append(r)
        i += adim
    return out, pencere_ms


def main():
    gecen = basarisiz = 0

    def kontrol(ad, kosul, bilgi=""):
        nonlocal gecen, basarisiz
        if kosul:
            gecen += 1
            print("OK   %s %s" % (ad, bilgi))
        else:
            basarisiz += 1
            print("FAIL %s %s" % (ad, bilgi))

    kuru = renk("out/30_kuru_d0.wav")
    su = renk("out/30_su_d0.wav")
    kontrol("mesafe sifir: iki dosya da okundu", kuru is not None and su is not None)
    if kuru is not None and su is not None:
        kontrol("MESAFE SIFIRDA ortam boguyor", su < kuru * 0.25,
                "(renk %.5f -> %.5f, oran %.4f)" % (kuru, su, su / kuru if kuru else 0))

    orta = renk("out/30_su1343_d0.wav")
    kontrol("derinlik karsilastirmasi okundu", orta is not None and su is not None)
    if orta is not None and su is not None and kuru is not None:
        kontrol("1343 Hz de boguyordu", orta < kuru * 0.6,
                "(renk %.5f)" % orta)
        kontrol("ama 350 Hz DAHA COK boguyor -- duzeltme ulasti", su < orta * 0.5,
                "(1343 -> %.5f, 350 -> %.5f, oran %.3f)"
                % (orta, su, su / orta if orta else 0))

    """THE REPORTED BUG. The player's own clap, gun shot and item-use sound are
    played with no position, so they never get a spatialiser - and while the
    medium lived there, nothing could reach them. Measured on a sound that
    never calls set_position."""
    sk = renk("out/30_stat_kuru.wav")
    ss = renk("out/30_stat_su.wav")
    kontrol("konumsuz ses: iki dosya da okundu", sk is not None and ss is not None)
    if sk is not None and ss is not None:
        kontrol("KONUMU OLMAYAN ses de boguluyor", ss < sk * 0.25,
                "(renk %.5f -> %.5f, oran %.4f)" % (sk, ss, ss / sk if sk else 0))

    """The exemption. An exemption nothing checks is one that quietly stops
    working, and the user asked for it by name: the volume-change sounds must
    not be muffled."""
    az = renk("out/30_arayuz_su.wav")
    kontrol("arayuz dosyasi okundu", az is not None)
    if az is not None and sk is not None:
        kontrol("ARAYUZ sesi muaf, su altinda da kuru", az > sk * 0.8,
                "(kuru %.5f -> arayuz %.5f)" % (sk, az))

    ikisi = renk("out/30_ikisi_su.wav")
    kontrol("global sahne okundu ve sessiz degil", ikisi is not None and ikisi > 0.0,
            "(renk %.5f)" % (ikisi or 0))
    if ikisi is not None and kuru is not None:
        kontrol("iki kaynak BIRLIKTE boguluyor", ikisi < kuru * 0.25,
                "(renk %.5f)" % ikisi)

    z, pencere = rms_zarf("out/30_gecis.wav")
    gecerli = z is not None and len(z) > 12
    kontrol("gecis zarfi okundu", gecerli, "(%d pencere)" % (len(z) if z else 0))
    if gecerli:
        """The switch lands at 300 ms. Windows before it are dry, the last ones
        are submerged, and the ones between are the glide."""
        i_anahtar = int(300 / pencere)
        kuru_z = z[max(0, i_anahtar - 2):i_anahtar]
        """THE LAST WINDOWS ARE THE SHUTDOWN FADE, not the sweep. The engine
        fades the master bus to silence over 10 ms before it goes away
        (tga_engine.h, tga_master_fade_out) because shutting down mid-sound
        left a 0.4826 jump to zero, so the final window of every offline render
        is on its way down by design. Measured here: the envelope sat at
        0.010394 from 960 ms to 1440 ms and the last window read 0.003642 -
        the settle check failed at 65% on the fade the engine is supposed to
        do. Dropped rather than tolerated, so a real creep would still fail."""
        z = z[:-2]
        son_z = z[-3:]
        kontrol("gecisten sonra 2 kHz ton KISILIYOR", min(kuru_z) > max(son_z) * 2.0,
                "(rms %.5f -> %.5f)" % (sum(kuru_z) / len(kuru_z),
                                        sum(son_z) / len(son_z)))
        ust = min(kuru_z)
        alt = max(son_z)
        """A step would put the whole fall inside one window. The glide has to
        spread it, so several windows must sit strictly between the two levels."""
        arada = [v for v in z[i_anahtar:] if alt * 1.1 < v < ust * 0.9]
        kontrol("gecis ADIM degil, suzuluyor", len(arada) >= 2,
                "(%d pencere arada, pencere %d ms)" % (len(arada), pencere))
        """And it has to FINISH. The old engine advanced its cutoff once per
        set_position, so a sweep froze when the player stopped moving and crept
        on with every later step; the last windows agreeing is what rules that
        out."""
        if max(son_z) > 0:
            yayilim = (max(son_z) - min(son_z)) / max(son_z)
            kontrol("gecis OTURUYOR, surunmuyor", yayilim < 0.15,
                    "(son uc pencere yayilimi %.1f%%)" % (yayilim * 100))
        """Monotone: the sweep must not come back up on the way down."""
        kuyruk = z[i_anahtar:]
        ters = sum(1 for a, b in zip(kuyruk, kuyruk[1:]) if b > a * 1.08)
        kontrol("suzulme tek yonlu", ters == 0, "(%d ters pencere)" % ters)

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
