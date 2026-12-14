"""Check the known three-tone sequence in a deskbot test WAV."""

import math
import struct
import sys
import wave


def amplitude(samples, hz):
    # Goertzel recurrence for a single frequency bin.
    factor = 2 * math.cos(math.tau * hz / 16000)
    a = b = 0.0
    for x in samples:
        a, b = x + factor * a - b, a
    return 2 * math.hypot(a - factor * b / 2, b * math.sin(math.tau * hz / 16000)) / len(samples)


def check(path):
    with wave.open(path, "rb") as wav:
        if wav.getparams()[:4] != (1, 2, 16000, 80000):
            raise ValueError(wav.getparams())
        pcm = struct.unpack("<80000h", wav.readframes(80000))
    clipped = sum(x in (-32768, 32767) for x in pcm)
    print(f"Peak {max(map(abs, pcm))}, rail samples {clipped}")
    passed = clipped == 0
    for index, hz in enumerate((500, 1000, 750)):
        start = index * 16000 + 12000
        tone = pcm[start:start + 4800]
        gap = pcm[start + 8800:start + 10400]
        peak = max(range(100, 4001, 10), key=lambda f: amplitude(tone, f))
        gain = 20 * math.log10(max(amplitude(tone, hz), 1e-6) / max(amplitude(gap, hz), 1e-6))
        print(f"Expected {hz} Hz, peak {peak} Hz, tone over gap {gain:.1f} dB")
        passed &= peak == hz and gain >= 10
    return passed


if __name__ == "__main__":
    sys.exit(0 if check(sys.argv[1]) else 1)
