#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prints the expected values adpcm_test.cpp checks, from decoders other than sonarlib's.

The disc-stream vector is decoded by FFmpeg's adpcm_dtk decoder (through its adp demuxer), an implementation
separate from Dolphin's. The DSP-ADPCM vector is decoded by the model below, written from the hardware's formula
frame by frame rather than by nibble address; FFmpeg's adpcm_thp is not a reference, as it leaves out the
hardware's rounding. Both inputs come from splitmix64, as the test makes them. Needs ffmpeg on PATH."""
import os
import struct
import subprocess
import tempfile

MASK = (1 << 64) - 1


class SplitMix64:
    def __init__(self, seed):
        self.state = seed

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK
        return z ^ (z >> 31)


def fnv1a(data):
    h = 0xCBF29CE484222325
    for byte in data:
        h = ((h ^ byte) * 0x100000001B3) & MASK
    return h


def stream_vector():
    """64 blocks of random bytes, each block's bytes 2 and 3 repeating its headers."""
    random = SplitMix64(0x5354524D)
    data = bytearray()
    for _ in range(64):
        block = bytearray(random.next() & 0xFF for _ in range(32))
        block[2], block[3] = block[0], block[1]
        data += block
    with tempfile.TemporaryDirectory() as tmp:
        src, dst = os.path.join(tmp, "in.adp"), os.path.join(tmp, "out.raw")
        with open(src, "wb") as f:
            f.write(data)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "adp", "-i", src, "-f", "s16le", "-c:a", "pcm_s16le",
                        dst], check=True)
        with open(dst, "rb") as f:
            pcm = f.read()
    return pcm


def dsp_vector():
    """40 frames of random bytes, four in five with scales below 12, and eight stable predictor pairs."""
    random = SplitMix64(0x44535041)
    frames = 40
    data = bytearray(random.next() & 0xFF for _ in range(frames * 8))
    coefs = []
    for _ in range(8):
        # y = a1 y1 + a2 y2 is stable for |a2| < 1 and |a1| < 1 - a2; the pair is 2048 a1, 2048 a2.
        c2 = random.next() % 3601 - 1800
        limit = (2048 - c2) * 95 // 100
        c1 = random.next() % (2 * limit + 1) - limit
        coefs += [c1, c2]
    for f in range(frames):
        if f % 5:
            data[f * 8] = (data[f * 8] & 0xF0) | (data[f * 8] % 12)
    out, yn1, yn2 = [], 0, 0
    for f in range(frames):
        header = data[f * 8]
        c1, c2 = coefs[(header >> 4 & 7) * 2], coefs[(header >> 4 & 7) * 2 + 1]
        for k in range(14):
            byte = data[f * 8 + 1 + k // 2]
            nibble = byte >> 4 if k % 2 == 0 else byte & 0xF
            nibble -= 16 if nibble >= 8 else 0
            value = (((nibble << (header & 0xF)) << 11) + 1024 + c1 * yn1 + c2 * yn2) >> 11
            value = max(-32768, min(32767, value))
            out.append(value)
            yn1, yn2 = value, yn1
    return coefs, struct.pack("<%dh" % len(out), *out)


def report(name, pcm, spots):
    samples = struct.unpack("<%dh" % (len(pcm) // 2), pcm)
    print(f"{name}: {len(samples)} samples, fnv1a {fnv1a(pcm):#018x}")
    print(f"  samples at {spots}: {[samples[i] for i in spots]}")
    print(f"  saturated: {sum(1 for v in samples if v in (-32768, 32767))}")


report("stream", stream_vector(), [0, 1, 2, 3, 55, 56, 57, 1000, 1001, 3583])
coefs, pcm = dsp_vector()
print(f"dsp coefs: {coefs}")
report("dsp", pcm, [0, 1, 13, 14, 15, 100, 300, 559])
