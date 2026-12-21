"""Asserts the BUS TREE from the rendered files: what is a child of what, that
the two gains multiply, and that the medium filter moved up a level correctly.

WHY LEVELS AND NOT SPECTRUM. A group's parentage cannot be read back from FMOD
through this plugin's API, so it is measured instead: halve `diegetic` and both
of its children must halve while music does not. That is a statement about
amplitude, and an RMS over a steady region has no estimator variance to argue
with - unlike the single Goertzel bin that once read 0.055 and 2.885 on
neighbouring windows of the same signal. 30_dinleyici_ortami already holds down
the medium's COLOUR; the question here is routing.

WHY A 2 kHz TONE. It is the same material the transition scene uses, for the
same reason: with the medium at 350 Hz the filter shows up directly as a level
drop, so one detector covers both the gain checks and the filter checks. A
noise file would have forced a spectral estimate on the filter cases.

THE LAST WINDOWS ARE DROPPED. The engine fades the master bus to silence over
10 ms before it goes away (tga_engine.h, tga_master_fade_out) because shutting
down mid-sound left a 0.4826 jump to zero, so the tail of every offline render
is on its way down by design. Measured once already in ortam_kontrol.py, where
a settle check failed at 65% on the fade the engine is supposed to do.

WHAT EACH CASE PROVES:

  dgt50_world    diegetic is world's parent. Halving the parent halves it.
  dgt50_amb      diegetic is ALSO ambience's parent - the whole reason the
                 parent exists, because the sleep duck needs ambience and world
                 on separate knobs while both stay under one filter.
  dgt50_muzik    music is NOT under diegetic, so the medium can never reach it
                 and a world duck can never touch it.
  carpim         the player gain and the duck are two numbers, not one: 50 x 50
                 has to read 0.25. With one value the second write would
                 overwrite the first and this would read 0.5.
  ui_duck0       the sleep case in one scene - world ducked to silence, the
                 interface untouched.
  ortam_amb      THE REGRESSION GUARD for moving the DSP off the world group.
                 If someone moves it back, this is the check that fails.
  rampa          the duck glides instead of stepping. A step is a click, and
                 the ramp lives in the engine so no caller writes the fade loop
                 by hand the way night.nvgt does.

Usage: bus_kontrol.py
"""
import os
import sys

from wav_kontrol import oku


def rms(yol, bas_s=0.25, kuyruk_atla=0.06):
    """Level over the steady region: past the engine's gain ramp at the start
    and short of the shutdown fade at the end."""
    if not os.path.exists(yol):
        return None
    kanal, hiz, ornek = oku(yol)
    if not kanal or not hiz:
        return None
    n = len(ornek) // kanal
    bas = int(bas_s * hiz)
    son = n - int(kuyruk_atla * hiz)
    if son - bas < 2048:
        return None
    t = 0.0
    sayi = 0
    for i in range(bas, son):
        v = ornek[i * kanal]
        t += v * v
        sayi += 1
    return (t / sayi) ** 0.5 if sayi else None


def zarf(yol, pencere_ms=30):
    """RMS per window, for the ramp."""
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
        t = 0.0
        for k in range(i, i + adim):
            v = ornek[k * kanal]
            t += v * v
        out.append((t / adim) ** 0.5)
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

    def oran(ad, yol, ref, hedef, pay, aciklama):
        """One ratio against an expected value. `pay` is generous on purpose:
        the claim is which gain reached the mix, not a calibration."""
        a = rms(yol)
        if a is None or ref is None or ref <= 0:
            kontrol(ad, False, "(dosya okunamadi: %s)" % yol)
            return None
        o = a / ref
        kontrol(ad, abs(o - hedef) <= pay,
                "(%s, oran %.4f, beklenen %.2f +/- %.2f)" % (aciklama, o, hedef, pay))
        return o

    ref = rms("out/33_ref.wav")
    amb_ref = rms("out/33_amb_ref.wav")
    muzik_ref = rms("out/33_muzik_ref.wav")
    ui_ref = rms("out/33_ui_ref.wav")
    voice_ref = rms("out/33_voice_ref.wav")
    hepsi = (ref, amb_ref, muzik_ref, ui_ref, voice_ref)
    kontrol("bes referans sahnesi de okundu ve sessiz degil",
            None not in hepsi and min(x for x in hepsi if x is not None) > 0.0,
            "(world %.5f amb %.5f muzik %.5f ui %.5f voice %.5f)"
            % tuple(x or 0 for x in hepsi))
    if None in hepsi:
        print("SONUC pass=%d fail=%d" % (gecen, basarisiz + 1))
        return 1

    """All five buses carry the same tone at the same gain, so if any of them
    were routed somewhere with a gain on it the references would already
    disagree. This is the baseline the ratios below are read against."""
    en_az = min(hepsi)
    en_cok = max(hepsi)
    kontrol("varsayilan kazancla bes bus AYNI seviyede",
            en_cok <= en_az * 1.02,
            "(en az %.5f, en cok %.5f, yayilim %.2f%%)"
            % (en_az, en_cok, (en_cok - en_az) / en_az * 100.0))

    print("")
    print("-- HIYERARSI")
    oran("diegetic=50 world'u YARIYA indiriyor", "out/33_dgt50_world.wav",
         ref, 0.5, 0.03, "world diegetic'in cocugu")
    oran("diegetic=50 ambience'i DA yariya indiriyor", "out/33_dgt50_amb.wav",
         amb_ref, 0.5, 0.03, "ambience de diegetic'in cocugu")
    oran("diegetic=50 muzige DOKUNMUYOR", "out/33_dgt50_muzik.wav",
         muzik_ref, 1.0, 0.03, "muzik diegetic'in DISINDA")
    """Voice is a child as well - the user's call: underwater and behind a wall
    speech does not get through in real life either. It keeps its own duck knob
    by being world's SIBLING, which the next case checks."""
    oran("diegetic=50 sesli sohbeti DE yariya indiriyor", "out/33_dgt50_voice.wav",
         voice_ref, 0.5, 0.03, "voice de diegetic'in cocugu")
    oran("world duck=0 sesli sohbete DOKUNMUYOR", "out/33_voice_world_duck0.wav",
         voice_ref, 1.0, 0.03, "voice world'un KARDESI, kendisi degil")

    print("")
    print("-- IKI KAZANC CARPILIYOR")
    oran("volume 50 x duck 50 = 25", "out/33_carpim.wav",
         ref, 0.25, 0.03, "tek deger olsaydi 0.5 okurdu")

    print("")
    print("-- DUCK SIZMIYOR")
    oran("world duck=0 iken arayuz TAM", "out/33_ui_duck0.wav",
         ui_ref, 1.0, 0.03, "uykuda menu duyuluyor")

    print("")
    print("-- ORTAM FILTRESI, TASINDIKTAN SONRA")
    """A 2 kHz tone against a 350 Hz lowpass: what survives is a small
    fraction, and the threshold is loose because the claim is "the filter
    reached it", not how many dB it took off."""
    oran("world HALA boguluyor", "out/33_ortam_world.wav",
         ref, 0.0, 0.15, "filtre world'u buluyor")
    oran("ambience ARTIK boguluyor -- DSP tasimasinin bekcisi",
         "out/33_ortam_amb.wav", amb_ref, 0.0, 0.15,
         "filtre diegetic'te, world'de degil")
    oran("sesli sohbet su altinda BOGULUYOR", "out/33_ortam_voice.wav",
         voice_ref, 0.0, 0.15, "suda konusma gecmez")
    oran("muzik MUAF", "out/33_ortam_muzik.wav", muzik_ref, 1.0, 0.05,
         "muzik su altinda boguklasmiyor")
    oran("arayuz MUAF", "out/33_ortam_ui.wav", ui_ref, 1.0, 0.05,
         "menu klik'i su altinda da kuru")

    print("")
    print("-- DUCK RAMPASI")
    z, pencere = zarf("out/33_rampa.wav")
    gecerli = z is not None and len(z) > 20
    kontrol("rampa zarfi okundu", gecerli, "(%d pencere)" % (len(z) if z else 0))
    if gecerli:
        """The duck is requested at 300 ms and takes 400 ms, so windows before
        300 are full, windows past 700 are at 20%, and the ones between are the
        glide. The shutdown fade is dropped first."""
        z = z[:-2]
        i_bas = int(300 / pencere)
        i_son = int(700 / pencere) + 1
        once = z[max(0, i_bas - 3):i_bas]
        sonra = z[i_son:]
        kontrol("rampa oncesi ve sonrasi pencere var",
                len(once) >= 2 and len(sonra) >= 2,
                "(%d once, %d sonra)" % (len(once), len(sonra)))
        if len(once) >= 2 and len(sonra) >= 2:
            ust = sum(once) / len(once)
            alt = sum(sonra) / len(sonra)
            kontrol("duck 100 -> 20 uygulandi", abs(alt / ust - 0.2) <= 0.04,
                    "(rms %.5f -> %.5f, oran %.4f)" % (ust, alt, alt / ust))
            """A step would put the whole fall inside one window. The ramp has
            to spread it, so several windows must sit strictly between."""
            arada = [v for v in z[i_bas:i_son] if alt * 1.15 < v < ust * 0.85]
            kontrol("rampa ADIM degil, suzuluyor", len(arada) >= 3,
                    "(%d pencere arada, pencere %d ms)" % (len(arada), pencere))
            """And it has to finish rather than creep on: the windows after the
            requested duration must agree with each other."""
            if max(sonra) > 0:
                yayilim = (max(sonra) - min(sonra)) / max(sonra)
                kontrol("rampa OTURUYOR, surunmuyor", yayilim < 0.08,
                        "(son pencereler yayilimi %.1f%%)" % (yayilim * 100.0))
            """Monotone: a duck that came back up on the way down would be
            heard as a wobble."""
            kuyruk = z[i_bas:i_son]
            ters = sum(1 for a, b in zip(kuyruk, kuyruk[1:]) if b > a * 1.05)
            kontrol("rampa tek yonlu", ters == 0, "(%d ters pencere)" % ters)

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
