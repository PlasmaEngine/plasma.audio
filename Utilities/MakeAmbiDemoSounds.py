"""Generates the ambisonic sounds of the HRTF demo sample (Samples/HrtfDemo/Sounds).

AmbiBed.wav  a third-order ambiX bed (16 channels, ACN order, SN3D), a seamless 8-second loop: wind that circles the
             horizon once per loop, six struck chimes at fixed directions around and above the listener, and a soft
             shimmer from high overhead. Played as an ambisonic clip it stays fixed in the world while the listener
             turns, so turning the head (or the camera) moves the chimes around you.
Swarm.wav    a short soft chirp, mono, a seamless 4-second loop, for the demo component's swarm of looping sources.

Everything is synthesised here, so the sample needs no third-party audio. Levels: the bed's omnidirectional channel
(W) at -24 dB RMS and every channel peaking below -3 dBFS; the swarm sound at -18 dB RMS like the other demo sounds
(its event plays it 30 dB down, so 128 of them together stay below one foreground source).

Usage: python MakeAmbiDemoSounds.py [output folder]   (default: ../Samples/HrtfDemo/Sounds next to this script)
Needs only the Python standard library.
"""

import math
import os
import random
import struct
import sys
import wave

RATE = 48000
ORDER = 3
CHANNELS = (ORDER + 1) ** 2

# directions move slowly: the harmonics are evaluated once per block and held
BLOCK = 64


def sn3d(azimuth_deg, elevation_deg):
    """ambiX (ACN, SN3D) gains up to order 3 for a direction; azimuth counter-clockwise from the front (left is +90)."""
    az = math.radians(azimuth_deg)
    el = math.radians(elevation_deg)
    x = math.cos(el) * math.cos(az)
    y = math.cos(el) * math.sin(az)
    z = math.sin(el)
    s3 = math.sqrt(3.0)
    return [
        1.0,
        y,
        z,
        x,
        s3 * x * y,
        s3 * y * z,
        0.5 * (3.0 * z * z - 1.0),
        s3 * x * z,
        0.5 * s3 * (x * x - y * y),
        math.sqrt(5.0 / 8.0) * y * (3.0 * x * x - y * y),
        math.sqrt(15.0) * x * y * z,
        math.sqrt(3.0 / 8.0) * y * (5.0 * z * z - 1.0),
        0.5 * z * (5.0 * z * z - 3.0),
        math.sqrt(3.0 / 8.0) * x * (5.0 * z * z - 1.0),
        0.5 * math.sqrt(15.0) * z * (x * x - y * y),
        math.sqrt(5.0 / 8.0) * x * (x * x - 3.0 * y * y),
    ]


class FieldLoop:
    """A loop of 16 channels; anything written past the end wraps to the start, so the loop is seamless."""

    def __init__(self, seconds):
        self.n = int(RATE * seconds)
        self.ch = [[0.0] * self.n for _ in range(CHANNELS)]

    def add(self, start, mono, direction):
        """Encodes mono at start seconds; direction is (azimuth, elevation) or a function of the loop time."""
        i0 = int(start * RATE)
        gains = None
        for k, v in enumerate(mono):
            if k % BLOCK == 0:
                t = ((i0 + k) % self.n) / RATE
                gains = sn3d(*(direction(t) if callable(direction) else direction))
            i = (i0 + k) % self.n
            for c in range(CHANNELS):
                self.ch[c][i] += gains[c] * v


def chime(rng, fundamental, seconds=3.0):
    """A struck chime: inharmonic partials with their own decays, and a short noisy strike."""
    ratios = [(1.0, 1.0, 1.4), (2.76, 0.45, 0.9), (5.40, 0.25, 0.5), (8.93, 0.12, 0.3)]
    out = []
    for i in range(int(seconds * RATE)):
        t = i / RATE
        env = min(1.0, t / 0.002)
        v = sum(a * math.exp(-t / d) * math.sin(2 * math.pi * fundamental * r * t) for r, a, d in ratios)
        if t < 0.01:
            v += 0.3 * rng.uniform(-1.0, 1.0) * (1.0 - t / 0.01)
        out.append(env * v)
    return out


def wind(rng, seconds):
    """Wind: noise through two one-pole low-passes with a slowly breathing level; seamless over the loop."""
    n = int(seconds * RATE)
    out = []
    lp1 = lp2 = 0.0
    for i in range(n + RATE):  # one second of run-in, so the filters have settled where the loop starts
        lp1 += 0.05 * (rng.uniform(-1.0, 1.0) - lp1)
        lp2 += 0.05 * (lp1 - lp2)
        out.append(lp1 - 0.6 * lp2)
    out = out[RATE:]
    # the run-in's end and the loop's start are different noise: a crossfade over the last 100 ms makes the seam smooth
    fade = int(0.1 * RATE)
    head = out[:fade]
    for k in range(fade):
        w = k / fade
        out[n - fade + k] = out[n - fade + k] * (1.0 - w) + head[k] * w
    return [v * (0.7 + 0.3 * math.sin(2 * math.pi * 2.0 * i / n)) for i, v in enumerate(out)]


def shimmer(rng, seconds):
    """A soft high shimmer: band-passed noise with a slow tremolo."""
    n = int(seconds * RATE)
    out = []
    lp = hp_in = hp_out = 0.0
    for i in range(n):
        x = rng.uniform(-1.0, 1.0)
        hp_out = 0.9 * (hp_out + x - hp_in)
        hp_in = x
        lp += 0.5 * (hp_out - lp)
        out.append(lp * (0.6 + 0.4 * math.sin(2 * math.pi * 4.0 * i / n)))
    return out


def make_bed(rng):
    seconds = 8.0
    field = FieldLoop(seconds)

    # wind once around the horizon per loop, a little above it
    field.add(0.0, wind(rng, seconds), lambda t: (360.0 * t / seconds, 10.0))

    # chimes at fixed directions: front-left, right, behind and high, back-left, left and overhead
    chimes = [
        (0.3, 880.0, (30.0, 5.0)),
        (1.6, 660.0, (-100.0, 0.0)),
        (2.9, 990.0, (180.0, 25.0)),
        (4.2, 740.0, (140.0, -10.0)),
        (5.5, 1175.0, (90.0, 0.0)),
        (6.8, 1320.0, (0.0, 70.0)),
    ]
    for start, fundamental, direction in chimes:
        field.add(start, [0.5 * v for v in chime(rng, fundamental)], direction)

    field.add(0.0, [0.15 * v for v in shimmer(rng, seconds)], (-45.0, 65.0))

    # W at -24 dB RMS, and no channel above -3 dBFS
    w = field.ch[0]
    rms = math.sqrt(sum(v * v for v in w) / len(w)) or 1.0
    gain = 10 ** (-24.0 / 20) / rms
    peak = max(abs(v) for ch in field.ch for v in ch) * gain
    limit = 10 ** (-3.0 / 20)
    if peak > limit:
        gain *= limit / peak
    return [[v * gain for v in ch] for ch in field.ch]


def make_swarm(rng):
    """A firefly-like chirp: two short rising sine sweeps with a little breath, the rest of the 4 s silent-ish."""
    n = int(4.0 * RATE)
    out = [0.0] * n
    for start in (0.4, 0.62):
        i0 = int(start * RATE)
        length = int(0.09 * RATE)
        phase = 0.0
        for k in range(length):
            t = k / RATE
            f = 2600.0 + 1800.0 * (k / length)
            phase += 2 * math.pi * f / RATE
            env = math.sin(math.pi * k / length) ** 2
            out[i0 + k] += env * (math.sin(phase) + 0.15 * rng.uniform(-1.0, 1.0))
    rms = math.sqrt(sum(v * v for v in out) / n) or 1.0
    gain = 10 ** (-18.0 / 20) / rms
    peak = max(abs(v) for v in out) * gain
    if peak > 10 ** (-1.0 / 20):
        gain *= 10 ** (-1.0 / 20) / peak
    return [v * gain for v in out]


def write_wav(path, channels):
    frames = len(channels[0])
    with wave.open(path, "wb") as w:
        w.setnchannels(len(channels))
        w.setsampwidth(2)
        w.setframerate(RATE)
        data = bytearray()
        for i in range(frames):
            for ch in channels:
                data += struct.pack("<h", max(-32767, min(32767, int(round(ch[i] * 32767)))))
        w.writeframes(bytes(data))


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "Samples", "HrtfDemo", "Sounds")
    os.makedirs(out_dir, exist_ok=True)

    path = os.path.join(out_dir, "AmbiBed.wav")
    write_wav(path, make_bed(random.Random(3090)))  # fixed seeds: the files are reproducible
    print("wrote", os.path.normpath(path))

    path = os.path.join(out_dir, "Swarm.wav")
    write_wav(path, [make_swarm(random.Random(3091))])
    print("wrote", os.path.normpath(path))


if __name__ == "__main__":
    main()
