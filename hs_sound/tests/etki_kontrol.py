"""36_api_etkileri.nvgt seviye olcumu: "basarili" donen cagri bir sey de
yapiyor mu. YALNIZ OKUMA.

pencere 1     20 ..  280 ms   ses miksere BAGLI, mikser -40 dB
pencere 2    350 ..  610      AYNI ses, AYNI seviye, mikser YOK  (referans)
pencere 3    680 ..  940      AYNI seviye + set_fx("$amp:fader:2")
pencere 4   1000 .. 1260      push_memory ile yuklenen ses

Pencere 2 referanstir ve pencere 1 ile 3'un seviyesi onunla AYNI kurulur:
aradaki tek fark olculen cagrinin kendisi olmali, yoksa olculen sey volume
olur. Ilk olcumde pencere 3'te -12 dB vardi ve "set_fx cikisi degistiriyor"
sonucunun neredeyse tamami o volume farkindan geliyordu.

Seviye iki kanalin GUC ortalamasi, dB ortalamasi degil.
"""
import math
import struct
import wave
from pathlib import Path

OUT = Path(__file__).parent / "out"
P = OUT / "36_etki.wav"

gecen = basarisiz = 0


def check(kosul, ad):
    global gecen, basarisiz
    if kosul:
        gecen += 1
    else:
        basarisiz += 1
        print("FAIL %s" % ad)


if not P.exists():
    print("FAIL render yok: %s" % P)
    print("SONUC pass=0 fail=1")
    raise SystemExit(0)

with wave.open(str(P), "rb") as w:
    ch, sr = w.getnchannels(), w.getframerate()
    raw = w.readframes(w.getnframes())
vals = struct.unpack("<%dh" % (len(raw) // 2), raw)
L, R = vals[0::ch], vals[1::ch]


def seviye(bas, bit):
    a, b = int(sr * bas / 1000.0), int(sr * bit / 1000.0)
    l, r = L[a:b], R[a:b]
    if not l:
        return float("-inf")
    s = (sum(float(x) * x for x in l) + sum(float(x) * x for x in r)) / (2.0 * len(l))
    return 10.0 * math.log10(s / (32768.0 ** 2)) if s > 0 else float("-inf")


mikserli = seviye(20, 280)
referans = seviye(350, 610)
fxli = seviye(680, 940)
push = seviye(1000, 1260)
print("  mikserli=%.2f  referans=%.2f  fxli=%.2f  push=%.2f dB"
      % (mikserli, referans, fxli, push))

"""Mikser -40 dB yazildi. Tam -40 beklenmiyor (pencere kenarlarinda rampa var),
ama 20 dB'den fazla dusmek ZORUNDA: 'biraz dustu' ile 'baglandi' ayni sey
degil, ve esigi gevsek tutmak baglanmamis bir mikseri gecirirdi."""
dus = mikserli - referans
check(dus < -20.0, "set_mixer ETKILI: mikser seviyesi sese geciyor (%+0.2f dB)" % dus)

"""fx'in yonu degil VARLIGI pinli: fader:2'nin kazanci surum/parametre
yorumuna bagli, ama SIFIR olamaz -- sifir 'fx hic takilmadi' demek."""
fxf = fxli - referans
check(abs(fxf) > 0.5, "set_fx ETKILI: cikis degisti (%+0.2f dB)" % fxf)

"""push_memory'nin verisi gercekten calmali: sessizlik 'veri motora girmedi'
demek ve play_looped yine true donerdi."""
check(push > -60.0, "push_memory ETKILI: push edilen veri duyuluyor (%0.2f dB)" % push)

print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
