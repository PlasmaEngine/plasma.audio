"""Generates the looping sounds of the HRTF demo sample (Samples/HrtfDemo/Sounds).

Every sound is synthesised here, so the sample needs no third-party audio. Each one is a seamless 4-second loop at
48 kHz, mono, 16-bit, with a timbre of its own so the listener can tell the sources apart, and enough content above
2 kHz for the HRTF's front/back and height cues to be heard (low-only sounds are hard to place for any HRTF).

Usage: python MakeHrtfDemoSounds.py [output folder]   (default: ../Samples/HrtfDemo/Sounds next to this script)
Needs only the Python standard library.
"""

import math
import os
import random
import struct
import sys
import wave

RATE = 48000
SECONDS = 4.0
N = int(RATE * SECONDS)


class Loop:
    """A buffer of one loop length; anything written past the end wraps to the start, so the loop is seamless."""

    def __init__(self):
        self.s = [0.0] * N

    def add(self, start, samples):
        i0 = int(start * RATE)
        for k, v in enumerate(samples):
            self.s[(i0 + k) % N] += v


def decay_tone(partials, seconds, attack=0.002):
    """Sum of decaying sines: partials = [(frequency, amplitude, decay time constant in seconds)]."""
    out = []
    for i in range(int(seconds * RATE)):
        t = i / RATE
        env = min(1.0, t / attack)
        out.append(env * sum(a * math.exp(-t / d) * math.sin(2 * math.pi * f * t) for f, a, d in partials))
    return out


def noise_burst(seconds, decay, rng, highpass=0.0):
    """White noise with an exponential decay, optionally through a one-pole high-pass (coefficient 0..1)."""
    out = []
    prev_in = prev_out = 0.0
    for i in range(int(seconds * RATE)):
        x = rng.uniform(-1.0, 1.0) * math.exp(-(i / RATE) / decay)
        if highpass > 0.0:
            y = highpass * (prev_out + x - prev_in)
            prev_in, prev_out = x, y
            x = y
        out.append(x)
    return out


def bell(rng):
    # front: a small struck bell, once a second
    loop = Loop()
    partials = [(880, 1.0, 0.45), (880 * 2.76, 0.7, 0.3), (880 * 5.40, 0.5, 0.15), (880 * 8.93, 0.3, 0.08)]
    strike = decay_tone(partials, 1.4)
    click = noise_burst(0.004, 0.001, rng, highpass=0.7)
    for beat in range(4):
        loop.add(beat * 1.0, strike)
        loop.add(beat * 1.0, [0.4 * c for c in click])
    return loop.s


def clock(rng):
    # behind: a wooden tick-tock, twice a second
    loop = Loop()
    tick = decay_tone([(1250, 1.0, 0.012), (2900, 0.6, 0.006)], 0.08, attack=0.0005)
    tock = decay_tone([(950, 1.0, 0.015), (2300, 0.6, 0.007)], 0.08, attack=0.0005)
    click = noise_burst(0.003, 0.0008, rng, highpass=0.8)
    for beat in range(8):
        loop.add(beat * 0.5, tick if beat % 2 == 0 else tock)
        loop.add(beat * 0.5, [0.5 * c for c in click])
    return loop.s


def shaker(rng):
    # left: a shaker in sixteenth notes with accents
    loop = Loop()
    accents = [1.0, 0.35, 0.6, 0.35]
    for step in range(32):
        burst = noise_burst(0.06, 0.018, rng, highpass=0.9)
        loop.add(step * 0.125, [accents[step % 4] * b for b in burst])
    return loop.s


def pluck(rng):
    # right: plucked strings (Karplus-Strong) playing a short pentatonic figure
    loop = Loop()
    notes = [392.0, 440.0, 523.25, 587.33, 659.25, 587.33, 523.25, 440.0]
    for step, f in enumerate(notes):
        period = int(RATE / f)
        buf = [rng.uniform(-1.0, 1.0) for _ in range(period)]
        out = []
        for i in range(int(0.9 * RATE)):
            v = buf[i % period]
            nxt = buf[(i + 1) % period]
            buf[i % period] = 0.996 * 0.5 * (v + nxt)
            out.append(v)
        loop.add(step * 0.5, out)
    return loop.s


def birds(rng):
    # above: bird-like chirps, upward sweeps in irregular groups
    loop = Loop()
    t = 0.05
    while t < SECONDS - 0.05:
        for _ in range(rng.choice([2, 3, 4])):
            f0 = rng.uniform(2600, 3400)
            f1 = f0 * rng.uniform(1.4, 1.8)
            dur = rng.uniform(0.05, 0.09)
            out = []
            phase = 0.0
            for i in range(int(dur * RATE)):
                x = i / (dur * RATE)
                f = f0 + (f1 - f0) * x
                phase += 2 * math.pi * f / RATE
                env = math.sin(math.pi * x) ** 2
                out.append(env * (math.sin(phase) + 0.25 * math.sin(2 * phase)))
            loop.add(t, out)
            t += dur + rng.uniform(0.03, 0.06)
        t += rng.uniform(0.35, 0.6)
    return loop.s


def drum(rng):
    # below: a deep drum with a brushed snare between the beats
    loop = Loop()
    kick = []
    phase = 0.0
    for i in range(int(0.5 * RATE)):
        t = i / RATE
        f = 48 + 90 * math.exp(-t / 0.03)
        phase += 2 * math.pi * f / RATE
        kick.append(math.exp(-t / 0.18) * math.sin(phase))
    for beat in range(4):
        loop.add(beat * 1.0, kick)
        brush = noise_burst(0.25, 0.07, rng, highpass=0.6)
        loop.add(beat * 1.0 + 0.5, [0.35 * b for b in brush])
    return loop.s


def buzz(rng):
    # orbit: a continuous buzzing drone; every frequency fits the loop a whole number of times
    out = []
    phase = 0.0
    lp = 0.0
    for i in range(N):
        t = i / RATE
        f = 150.0 + 6.0 * math.sin(2 * math.pi * 5.0 * t)  # 5 Hz vibrato
        phase += f / RATE
        saw = 2.0 * (phase % 1.0) - 1.0
        n = rng.uniform(-1.0, 1.0)
        lp += 0.35 * (n - lp)  # some breath above the saw
        am = 0.75 + 0.25 * math.sin(2 * math.pi * 8.0 * t)  # 8 Hz wing flutter
        out.append(am * (0.7 * saw + 0.5 * (n - lp)))
    return out


def normalise(samples, rms_db=-18.0, peak_db=-1.0):
    rms = math.sqrt(sum(v * v for v in samples) / len(samples)) or 1.0
    gain = 10 ** (rms_db / 20) / rms
    peak = max(abs(v) for v in samples) * gain
    limit = 10 ** (peak_db / 20)
    if peak > limit:
        gain *= limit / peak
    return [v * gain for v in samples]


def write_wav(path, samples):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", max(-32767, min(32767, int(round(v * 32767))))) for v in samples))


SOUNDS = {"Bell": bell, "Clock": clock, "Shaker": shaker, "Pluck": pluck, "Birds": birds, "Drum": drum, "Buzz": buzz}


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "Samples", "HrtfDemo", "Sounds")
    os.makedirs(out_dir, exist_ok=True)
    for i, (name, make) in enumerate(SOUNDS.items()):
        rng = random.Random(1200 + i)  # fixed seeds: the files are reproducible
        path = os.path.join(out_dir, name + ".wav")
        write_wav(path, normalise(make(rng)))
        print("wrote", os.path.normpath(path))


if __name__ == "__main__":
    main()
