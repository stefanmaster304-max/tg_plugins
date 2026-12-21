"""Runs the whole tg_audio test suite and prints one line per test.

Every test gets a fresh render: a stale wav from a previous run has twice
caused a wrong conclusion in this project, so the output files are deleted
before anything runs.

Scripts named kulak_* are NOT run here. They play on the real sound card and
only a person can judge them; a suite that played audio would also block for
its duration.
"""
import glob
import io
import os
import re
import subprocess
import sys

NVGT = r"C:\nvgt\nvgt.exe"


def kos(komut):
    r = subprocess.run(komut, capture_output=True, text=True, timeout=600)
    return (r.stdout or "") + (r.stderr or "")


def main():
    os.chdir(os.path.dirname(os.path.abspath(__file__)))
    for f in glob.glob("out/*.wav"):
        os.remove(f)
    """Regenerated when ANY expected file is missing, not just when the folder
    is empty. The old check only fired on a fresh checkout, so a newly added
    tone would never reach a machine that already had the previous set - and
    the test needing it would fail on a missing file instead of on a finding.
    The expected names are read from ton_uret.py so the two cannot drift."""
    beklenen = re.findall(r'yaz\("(audio/[^"]+)"', io.open(
        "ton_uret.py", encoding="utf-8").read())
    if not beklenen or any(not os.path.exists(f) for f in beklenen):
        kos([sys.executable, "ton_uret.py"])

    """The pack fixture is regenerated on the same terms, and it was MISSING
    from this check for long enough to cost a diagnosis: audio/paket was an
    empty directory and audio/paket.mapk a 48-byte stub, so 16_paket came back
    12/12 red and 31_akis 11 red - on a build whose only change was to a
    comment. Four reds of unknown origin is exactly the state in which a real
    regression hides, and these two were read as "pre-existing" twice before
    anyone looked. The names are read from paket_uret.py so the two cannot
    drift; a directory counts as present only if it holds something, since
    king's own open() CREATES a missing directory and would otherwise satisfy
    this check with the emptiness it just made."""
    paket_yollari = re.findall(r'^(?:KLASOR|KAPSAYICI) = "([^"]+)"', io.open(
        "paket_uret.py", encoding="utf-8").read(), re.M)
    if not paket_yollari or any(not os.path.exists(f) or (
            os.path.isdir(f) and not os.listdir(f)) for f in paket_yollari):
        kos([sys.executable, "paket_uret.py"])

    """40_stereo_kaynak's fixtures live in out/stereo/ (out/ is not in git
    and the wav cleanup above only touches out/*.wav), rebuilt on the same
    terms: any file stereo_uret.py lists that is missing."""
    stereo_dosyalari = re.findall(r'"([a-z0-9_]+\.wav)"', io.open(
        "stereo_uret.py", encoding="utf-8").read().split("DOSYALAR = ", 1)[1]
        .split("]", 1)[0])
    if not stereo_dosyalari or any(not os.path.exists(os.path.join(
            "out", "stereo", f)) for f in stereo_dosyalari):
        kos([sys.executable, "stereo_uret.py"])

    """39_yansima's bursts, out/yansima/, on the same terms."""
    yansima_dosyalari = re.findall(r'"([a-z0-9_]+\.wav)"', io.open(
        "yansima_uret.py", encoding="utf-8").read().split("DOSYALAR = ", 1)[1]
        .split("]", 1)[0])
    if not yansima_dosyalari or any(not os.path.exists(os.path.join(
            "out", "yansima", f)) for f in yansima_dosyalari):
        kos([sys.executable, "yansima_uret.py"])

    betikler = sorted(glob.glob("[0-9]*.nvgt"))
    gecen = basarisiz = 0
    for b in betikler:
        ad = os.path.splitext(b)[0]
        cikti = kos([NVGT, "-q", b])
        sonuc = [l for l in cikti.splitlines() if l.startswith("SONUC")]
        """UYARI counts as a failure. A warning that only prints is a check
        that cannot fail: 07's pass-through warning printed while the on and
        ustte cases rendered balanced and passed anyway."""
        kotu = [l for l in cikti.splitlines()
                if "system exception" in l or "ERROR" in l or "UYARI" in l]
        """These render instead of asserting in-script; the assertion lives
        in python because only python can read the wav back."""
        ek = {"04b_stop_fade": ["basamak_kontrol.py", "out/04b_kesme.wav"],
              "04b_dsp": ["basamak_kontrol.py", "out/04b_dsp.wav"],
              "04c_shutdown_fade": ["basamak_kontrol.py", "out/04c_kapanis.wav"],
              "07_hrtf_direction": ["yon_kontrol.py"],
              "07b_motion": ["hareket_kontrol.py"],
              "07c_listener_motion": ["dinleyici_kontrol.py"],
              "08_distance": ["mesafe_kontrol.py"],
              "08b_out_of_range": ["menzil_kontrol.py"],
              "08c_stress": ["yuk_kontrol.py"],
              "09_lifetime": ["yasam_kontrol.py"],
              "11_toplu_kapatma": ["toplu_kontrol.py"],
              "12_akis_surekliligi": ["akis_kontrol.py"],
              "13_yakalama": ["yakalama_kontrol.py"],
              "14_duraklatma": ["duraklatma_kontrol.py"],
              "15_oyun_api": [],
              "16_paket": [],
              "17_pan": ["pan_kontrol.py"],
              "22_kazanc_modu": ["kazanc_kontrol.py"],
              "23_pitch": ["pitch_kontrol.py"],
              "24_adim_parametreleri": ["adim_kontrol.py"],
              "25_okluzyon_sorgu": [],
              "26_okluzyon_filtresi": ["biquad_kontrol.py"],
              "27_okluzyon_uctan_uca": ["okluzyon_kontrol.py"],
              "30_dinleyici_ortami": ["ortam_kontrol.py"],
              "33_bus": ["bus_kontrol.py"],
              "35_matris_mirasi": ["matris_kontrol.py"],
              "36_api_etkileri": ["etki_kontrol.py"],
              "39_yansima": ["yansima_kontrol.py"],
              "40_stereo_kaynak": ["stereo_kontrol.py"],
              "40b_steam_dogrudan": ["steam_kontrol.py"],
              "43_sahne_yaricap": ["yaricap_kontrol.py"],
              "28_harita_okluzyon": [],
              "18_legacy_mesafe": [],
              "19_yakin_alan": []}
        """04b renders two files: one without a spatialiser and one with.
        Both are checked, because the two go through different code - the DSP
        sits after the fader, so the fade is convolved with the HRIR."""
        if ad == "04b_stop_fade":
            cikti3 = kos([sys.executable] + ek["04b_dsp"])
            sonuc += [l for l in cikti3.splitlines() if l.startswith("SONUC")]
            kotu += [l for l in cikti3.splitlines() if l.startswith("  BASAMAK")]
        if ad in ek:
            cikti2 = kos([sys.executable] + ek[ad])
            """Both results are COMBINED, not replaced. Replacing hid the
            script's own checks entirely: a check added to 07 never showed up
            in the total because the python checker's line overwrote it."""
            sonuc += [l for l in cikti2.splitlines() if l.startswith("SONUC")]
            kotu += [l for l in cikti2.splitlines()
                     if l.startswith("  BASAMAK") or l.startswith("FAIL")]
        gp = gf = 0
        for l in sonuc:
            for parca in l.split():
                if parca.startswith("pass="):
                    gp += int(parca[5:])
                elif parca.startswith("fail="):
                    gf += int(parca[5:])
        satir = "SONUC pass=%d fail=%d" % (gp, gf) if sonuc else "SONUC YOK"
        if sonuc and gf == 0 and not kotu:
            gecen += 1
            print("OK    %-22s %s" % (ad, satir))
        else:
            basarisiz += 1
            print("FAIL  %-22s %s" % (ad, satir))
            for l in kotu[:4]:
                print("        " + l.strip())
            """THE WHOLE OUTPUT OF A FAILING TEST IS KEPT, and the reason is
            this run's own history: four reds sat in this suite for days,
            twice dismissed as "pre-existing", and every one of them turned
            out to be explainable in seconds once its full output was read -
            a missing pack fixture, test litter that froze two checks, and a
            stale expectation. The four printed lines above are a summary;
            a red whose cause is unknown is exactly where a real regression
            hides. One file per failing test, overwritten each run."""
            try:
                dok = os.path.join("out", ad + "_cikti.txt")
                with io.open(dok, "w", encoding="utf-8", errors="replace") as fh:
                    fh.write(cikti)
                    if ad in ek and ek[ad]:
                        fh.write("\n--- python kontrolu ---\n")
                        fh.write(cikti2)
                print("        (tam cikti: %s)" % dok)
            except Exception as e:
                print("        (tam cikti yazilamadi: %s)" % e)
    print("")
    print("TAKIM gecen=%d basarisiz=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
