"""How long is the tail after a source jumps out of range?

The engine runs the full chain for 64 blocks past the point where the gain
reaches zero, because the direct effect's own gain was measured to glide for
"about 300 ms". This reads the rendered output and says what the tail actually
is: where it starts, where it truly ends, and whether the 64-block grace
period is sized to the real decay or to a guess.

Exact zero is the thing to look for, not a threshold. The short circuit writes
hard zeros, so the question is when the chain's own output stopped being
distinguishable from them - and a tolerance would blur exactly that.
"""
import struct
import sys
import wave

"""The file comes in as an argument: the modes render to different names and
copying this script per mode is how two stale duplicates got created."""
YOL = "out/menzil_suzulme.wav"
import sys as _s
"""The probe prints the block it jumped at; passing it in beats hardcoding a
number that tga_render's rounding can move."""
ATLAMA_BLOK = int(_s.argv[1]) if len(_s.argv) > 1 else 19
BLOK = 512


def oku(yol):
    with wave.open(yol, "rb") as w:
        n, ch, sw, sr = w.getnframes(), w.getnchannels(), w.getsampwidth(), w.getframerate()
        ham = w.readframes(n)
    if sw != 2:
        raise SystemExit("16 bit beklendi, %d byte bulundu" % sw)
    ornek = struct.unpack("<%dh" % (len(ham) // 2), ham)
    """Peak of the two channels per frame: the tail may sit in either, and a
    sum would let opposite signs hide it."""
    return [max(abs(ornek[i * ch]), abs(ornek[i * ch + 1])) for i in range(n)], sr


def main():
    try:
        tepe, sr = oku(sys.argv[2] if len(sys.argv) > 2 else YOL)
    except FileNotFoundError:
        raise SystemExit("UYARI: dosya yok, once probe'u kos")

    atlama = ATLAMA_BLOK * BLOK
    if len(tepe) <= atlama:
        raise SystemExit("UYARI: render atlama noktasina ulasmamis")

    menzilde = max(tepe[:atlama]) if atlama else 0
    kuyruk = tepe[atlama:]

    """The last sample that is not exactly zero IS the end of the tail."""
    son = -1
    for i in range(len(kuyruk) - 1, -1, -1):
        if kuyruk[i] != 0:
            son = i
            break

    print("menzilde tepe        %d LSB" % menzilde)
    if son < 0:
        print("kuyruk               YOK - cikti atlamadan sonra aninda sifir")
        print("=> lutuf suresi gereksiz: susturma zaten anlik")
        return

    print("kuyruk uzunlugu      %d ornek = %.1f ms = %.1f blok"
          % (son + 1, (son + 1) * 1000.0 / sr, (son + 1) / float(BLOK)))
    print("kuyrukta tepe        %d LSB" % max(kuyruk[:son + 1]))

    """Where the tail falls under one LSB of the in-range level tells us how
    much of the grace period is spent on something inaudible."""
    esik = max(1, menzilde // 1000)
    altina = next((i for i in range(son + 1) if all(v <= esik for v in kuyruk[i:son + 1])), son + 1)
    print("-60 dB alti          %d ornek = %.1f ms icinde (esik %d LSB)"
          % (altina, altina * 1000.0 / sr, esik))

    lutuf = 64 * BLOK
    print("")
    print("lutuf suresi         %d ornek = %.1f ms" % (lutuf, lutuf * 1000.0 / sr))
    if son + 1 <= lutuf:
        print("=> lutuf GERCEK kuyrugun %.1f kati; fazlasi bosa giden konvolusyon"
              % (lutuf / float(son + 1)))
    else:
        print("=> UYARI: kuyruk lutuf suresinden UZUN, kisa devre kuyrugu kesiyor")


if __name__ == "__main__":
    sys.exit(main())
