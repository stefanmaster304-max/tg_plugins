"""35_matris_mirasi.nvgt olcumu: bir sesin dengesi ondan ONCE calani
tasimamali. YALNIZ OKUMA.

pencere1    20 .. 380 ms     olculen ses, kirletilmemis
kirletici  450 .. 640        konumsuz, panli (kontrol kolunda pan 0)
pencere3  1050 .. 1420       TAZE bir ses nesnesi, pan 0, ayni dosya

Olculen sey pencere3 ile pencere1 arasindaki FARK, mutlak denge degil: HRTF'nin
kendi kucuk asimetrisi boylece sadelesiyor ve konumlu kol da ayni esikle
olculebiliyor.

Kirleticinin KENDI dengesi de kontrol ediliyor: pani oldurup mirasi da
kaldiran bir degisiklik aksi halde sessizce gecer. Beklenen buyukluk
legacy'nin yasasindan, 10^(-5*|pan|) -> pan 0.2'de 20 dB.
"""
import math
import struct
import wave
from pathlib import Path

OUT = Path(__file__).parent / "out"
PAY = 0.3

gecen = basarisiz = 0


def check(kosul, ad):
    global gecen, basarisiz
    if kosul:
        gecen += 1
    else:
        basarisiz += 1
        print("FAIL %s" % ad)


def load(path):
    with wave.open(str(path), "rb") as w:
        ch = w.getnchannels()
        sr = w.getframerate()
        raw = w.readframes(w.getnframes())
    vals = struct.unpack("<%dh" % (len(raw) // 2), raw)
    return vals[0::ch], vals[1::ch], sr


def db(xs):
    if not xs:
        return float("-inf")
    s = sum(float(x) * float(x) for x in xs) / len(xs)
    return 20.0 * math.log10(math.sqrt(s) / 32768.0) if s > 0 else float("-inf")


def olc(ad):
    """Her pencere icin (denge, seviye). SEVIYE DE SART, ve bu olculdu: konumlu
    bir sesin DENGESI miras alinan matristen etkilenmiyor cunku matris
    spatialiser DSP'sinin GIRISINE dusuyor ve DSP iki kanali birlestiriyor --
    cikis dengesi HRTF'nin kendi dengesi olur. Kazanc ise birlesiyor:
    gl=1.0, gr=0.1 -> (1.0+0.1)/2 = 0.55 -> -5.19 dB, ve bozuk yapida tam
    5.19 dB olculdu. Yalniz dengeye bakan bir kontrol konumlu kolu GECIRIYORDU
    (probe_dsp_koruma)."""
    p = OUT / ad
    if not p.exists():
        print("FAIL %s render edilmemis" % ad)
        return None
    l, r, sr = load(p)
    out = []
    for bas, bit in ((20, 380), (450, 640), (1050, 1420)):
        a, b = int(sr * bas / 1000.0), int(sr * bit / 1000.0)
        dl, dr = db(l[a:b]), db(r[a:b])
        """Seviye iki kanalin GUC ortalamasi, dB ortalamasi degil: bir kanal
        -40 dB'ye inerken dB ortalamasi onu asiri cezalandirir."""
        guc = (10.0 ** (dl / 10.0) + 10.0 ** (dr / 10.0)) / 2.0
        sev = 10.0 * math.log10(guc) if guc > 0 else float("-inf")
        out.append((dl - dr, sev))
    print("  %-16s denge p1=%+6.2f p3=%+6.2f (miras %+5.2f) | seviye p1=%7.2f p3=%7.2f (miras %+5.2f) dB"
          % (ad, out[0][0], out[2][0], out[2][0] - out[0][0],
             out[0][1], out[2][1], out[2][1] - out[0][1]))
    return out


for ad, kirletici_beklenen in (("35_sol.wav", 20.0),
                               ("35_sag.wav", -20.0),
                               ("35_konumlu.wav", 20.0),
                               ("35_kontrol.wav", 0.0)):
    d = olc(ad)
    if d is None:
        basarisiz += 1
        continue
    """Miras alinan DENGE: bozuk yapida konumsuz kollar burada dusuyor
    (+/-20.00 dB)."""
    check(abs(d[2][0] - d[0][0]) <= PAY,
          "%s miras alinan denge (%+0.2f dB)" % (ad, d[2][0] - d[0][0]))
    """Miras alinan SEVIYE: bozuk yapida KONUMLU kol burada dusuyor (5.19 dB),
    cunku DSP matrisi dengeye degil kazanca ceviriyor."""
    check(abs(d[2][1] - d[0][1]) <= PAY,
          "%s miras alinan seviye (%+0.2f dB)" % (ad, d[2][1] - d[0][1]))
    """Kirleticinin kendi pani: sifirlama onu da oldurduyse bu duser."""
    check(abs(d[1][0] - kirletici_beklenen) <= PAY,
          "%s kirleticinin kendi pani (beklenen %+0.1f, gelen %+0.2f)"
          % (ad, kirletici_beklenen, d[1][0]))

print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
