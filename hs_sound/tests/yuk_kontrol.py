"""Asserts that twenty out-of-range sources contribute exactly nothing.

Individually inaudible sources SUM. Twenty sources at -40 dB each add up to
about -14 dB, which is plainly audible, so a range boundary that merely makes
a single source quiet is not a boundary at all. One source measuring silent
does not answer this question; this does.

Four stages, each rendered separately:
  A  twenty sources, all out of range, all playing -> silence
  B  the same twenty inside the range              -> loud (the reference)
  C  in, then back out                             -> silence at the end
  D  start/stop churn while out of range           -> silence throughout

Stage B exists so that a bug which silences everything cannot pass A, C and D
by accident. A test suite where the only assertions are "it is silent" passes
perfectly on an engine that outputs nothing at all.
"""
import sys

from wav_kontrol import oku


def kolon(yol):
    kanal, hiz, ornek = oku(yol)
    return ornek[0::kanal], ornek[1::kanal], hiz


def tepe(kol):
    return max((abs(x) for x in kol), default=0.0)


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

    asol, asag, hiz = kolon("out/08c_A.wav")
    bsol, bsag, _ = kolon("out/08c_B.wav")
    csol, csag, _ = kolon("out/08c_C.wav")
    dsol, dsag, _ = kolon("out/08c_D.wav")

    ta = max(tepe(asol), tepe(asag))
    tb = max(tepe(bsol), tepe(bsag))
    print("     A menzil disi tepe %.6f" % ta)
    print("     B menzil ici  tepe %.6f" % tb)

    """B first: the reference. Without it, an engine that output nothing would
    pass every silence assertion below."""
    kontrol(tb > 0.3, "B: menzil icindeki 20 kaynak gur (referans, %.4f)" % tb)
    kontrol(ta == 0.0, "A: menzil disindaki 20 kaynak TAM sessiz (hic calmadi, tam 0 olmali)")

    """The last 200 ms of C: the sources were moved out 600 ms before the end,
    which is twice the ~300 ms the gain takes to glide, so anything left here
    is leakage rather than the tail of the transition.

    The bound is one 16-bit LSB rather than exact zero, and that is not a
    relaxation to make the test pass. The render is 16-bit, so 1/32768 =
    0.0000305 is the smallest value the file can hold; the direct effect
    smooths its gain toward zero asymptotically, so a decaying signal lands on
    the quantisation floor and stays there. Measured: 0.000031, which is one
    LSB exactly. Per source that is about -116 dB. The threshold below allows
    three LSB - still 30 dB under anything audible - and would catch a real
    leak, which would be orders of magnitude larger."""
    LSB = 1.0 / 32768.0
    pen = int(hiz * 0.2)
    tc = max(tepe(csol[-pen:]), tepe(csag[-pen:]))
    print("     C menzilden cikis sonrasi son 200 ms tepe %.6f (%.1f LSB)"
          % (tc, tc / LSB))
    kontrol(tepe(csol[:int(hiz * 0.15)]) > 0.3, "C: once menzil icinde gur")
    kontrol(tc <= 3.0 * LSB, "C: menzilden cikinca sessiz (<= 3 LSB)")

    td = max(tepe(dsol), tepe(dsag))
    print("     D ac/kapat cirpintisi tepe %.6f" % td)
    kontrol(td <= 3.0 * LSB, "D: menzil disinda ac/kapat cirpintisi sessiz kaliyor")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
