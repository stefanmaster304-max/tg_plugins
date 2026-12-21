"""Checks the capture against the NRT wavwriter, which is known good.

The capture taps the tail of the master group, so it sees the same signal FMOD
writes itself. Agreement has to be exact: this is the instrument that every
device-side claim will rest on, and an instrument that quietly loses or
duplicates samples would put seams in its own recordings that read exactly
like the defect being hunted.

The criterion is MAX per-sample difference, not RMS and not bit equality.
Bit equality turned out to be unreachable: FMOD's wavwriter rounds float to
16 bit by a rule that is not documented, and matching truncation to rounding
took the difference from RMS 0.75 to 0.21 but not to zero. Chasing the last
LSB would be guessing at an implementation detail.
    
So the question becomes what this instrument actually has to guarantee: that
it cannot FABRICATE a seam. A rounding difference of one LSB is spread evenly
across the file and is 90 dB below the burst being hunted, so it cannot. But a
single sample off by more than one LSB means a dropped block, a duplicated
block or a torn write - every failure that would matter. Max difference is
therefore the strong form of the assertion, and RMS would have hidden exactly
the localised failure that counts.

A small constant offset is allowed and reported, because the two writers can
start on different blocks - but only a constant one.
"""
import array
import sys
import wave

ARAMA = 4096


def al(yol):
    w = wave.open(yol, 'rb')
    kanal, genislik, hiz, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
    t = array.array('h')
    t.frombytes(w.readframes(n))
    w.close()
    return kanal, hiz, t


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

    rk, rhiz, ref = al("out/13_ref.wav")
    ck, chiz, cap = al("out/13_cap.wav")
    print("     referans %d kanal %d Hz %d ornek" % (rk, rhiz, len(ref)))
    print("     yakalama %d kanal %d Hz %d ornek" % (ck, chiz, len(cap)))
    kontrol(ck == rk, "kanal sayisi ayni")
    kontrol(chiz == rhiz, "ornekleme hizi ayni")

    """A loud reference before any agreement claim: two silent files agree
    perfectly and prove nothing at all."""
    rtepe = max((abs(x) for x in ref), default=0)
    ctepe = max((abs(x) for x in cap), default=0)
    print("     referans tepe %d, yakalama tepe %d" % (rtepe, ctepe))
    kontrol(rtepe > 300, "referans gercekten duyulur")
    kontrol(ctepe > 300, "yakalama gercekten duyulur")

    """Find the single offset at which the capture matches, searching only a
    few blocks: a large offset would mean frames were lost, not merely that
    the writers started apart."""
    n = min(len(ref), len(cap))
    if n < 8192:
        kontrol(False, "karsilastirmaya yetecek ornek var")
        print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
        return 1

    pencere = 4096
    bas = n // 3
    en_iyi = None
    for kay in range(0, ARAMA):
        for yon in (1, -1):
            k = kay * yon
            if bas + k < 0 or bas + k + pencere > len(cap):
                continue
            kotu = 0
            for j in range(pencere):
                if abs(cap[bas + k + j] - ref[bas + j]) > 1:
                    kotu += 1
                    break
            if kotu == 0:
                en_iyi = k
                break
        if en_iyi is not None:
            break

    if en_iyi is None:
        print("     hicbir kaymada birebir eslesme yok")
        """Report how close it got, so a faithful-but-scaled capture is
        distinguishable from a broken one."""
        en_az = None
        for kay in range(-ARAMA, ARAMA):
            if bas + kay < 0 or bas + kay + 512 > len(cap):
                continue
            t = 0
            for j in range(512):
                d = cap[bas + kay + j] - ref[bas + j]
                t += d * d
            r = (float(t) / 512) ** 0.5
            if en_az is None or r < en_az[1]:
                en_az = (kay, r)
        print("     en iyi kayma %+d, RMS fark %.2f" % en_az)
        kontrol(False, "yakalama referansla BIREBIR ayni")
    else:
        print("     birebir eslesme kaymasi %+d ornek (%.3f ms)"
              % (en_iyi, 1000.0 * en_iyi / (rhiz * rk)))
        """Having found the offset, verify it over the WHOLE overlap rather
        than only the window that found it."""
        bas2 = max(0, -en_iyi)
        uzunluk = min(len(ref) - bas2, len(cap) - bas2 - en_iyi)
        en_fark = 0
        nerede = -1
        bir_lsb = 0
        for j in range(bas2, bas2 + uzunluk):
            f = abs(cap[j + en_iyi] - ref[j])
            if f == 1:
                bir_lsb += 1
            if f > en_fark:
                en_fark = f
                nerede = j
        print("     tum ortak bolge %d ornek: azami sapma %d LSB, 1 LSB sapan %d (%%%.2f)"
              % (uzunluk, en_fark, bir_lsb, 100.0 * bir_lsb / uzunluk))
        if en_fark > 1:
            print("     1 LSB den buyuk ilk sapma ornek %d" % nerede)
        kontrol(en_fark <= 1, "yakalama referanstan 1 LSB den fazla sapmiyor")

    print("SONUC pass=%d fail=%d" % (gecen, basarisiz))
    return 1 if basarisiz else 0


if __name__ == "__main__":
    sys.exit(main())
