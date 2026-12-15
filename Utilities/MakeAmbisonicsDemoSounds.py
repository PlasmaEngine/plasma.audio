"""Generates the ambisonic sounds of the Ambisonics Demo sample (Samples/AmbisonicsDemo/Sounds).

One recording, written the ways ambisonic files come:

  Chimes_foa_ambix.wav    order 1, ambiX (ACN, SN3D), 4 channels
  Chimes_hoa2_ambix.wav   order 2, ambiX, 9 channels
  Chimes_hoa3_ambix.wav   order 3, ambiX, 16 channels
  Chimes_foa_fuma.wav     order 1, FuMa B-format (W X Y Z, W at -3 dB), 4 channels
  Chimes_hoa3_n3d.wav     order 3, ACN with N3D scaling, 16 channels

The recording is eight struck chimes around the horizon, one a second, rising in pitch as they go round
counter-clockwise from the front, in an 8-second loop. The lower orders are the same field cut to their channels, and
the FuMa and N3D files are the order-1 and order-3 fields converted, so once the import has converted them to ambiX
they are the same as Chimes_foa_ambix and Chimes_hoa3_ambix, within 16-bit rounding. The file names carry the
format the way the clip import guesses it (plAudioAmbisonics::GuessFormatFromFileName).

  Carousel_hoa3_ambix.wav order 3, ambiX: four different sounds held at the front, left, back and right, a 4-second
                          loop. On a turning emitter the whole field turns, and the four sounds circle the listener.

Everything is synthesised here, so the sample needs no third-party audio. Levels: each field's omnidirectional channel
(W) at -24 dB RMS, and no channel of any of the files above -3 dBFS. All the chime files share one gain.

Usage: python MakeAmbisonicsDemoSounds.py [output folder]   (default: ../Samples/AmbisonicsDemo/Sounds)
Needs only the Python standard library.
"""

import math
import os
import random
import sys

from MakeAmbiDemoSounds import RATE, chime, sn3d, write_wav

ORDER = 3
CHANNELS = (ORDER + 1) ** 2
SECONDS = 8.0
CAROUSEL_SECONDS = 4.0

# the degree of each ACN channel
DEGREE = [int(math.isqrt(n)) for n in range(CHANNELS)]


def empty_field(seconds=SECONDS):
    return [[0.0] * int(RATE * seconds) for _ in range(CHANNELS)]


def add_fixed(field, start, mono, direction):
    """Encodes mono at a fixed direction (azimuth counter-clockwise from the front, elevation), starting at start
    seconds; anything past the loop's end wraps to its start."""
    gains = sn3d(*direction)
    i0 = int(start * RATE)
    frames = len(field[0])
    for c in range(CHANNELS):
        g = gains[c]
        ch = field[c]
        for k, v in enumerate(mono):
            ch[(i0 + k) % frames] += g * v


def make_chimes(rng):
    """Eight chimes on the horizon, every 45 degrees counter-clockwise from the front, one a second, a pentatonic
    scale rising as they go round."""
    field = empty_field()
    pitches = [523.25, 587.33, 659.26, 783.99, 880.0, 1046.5, 1174.66, 1318.51]
    for i, pitch in enumerate(pitches):
        add_fixed(field, i * 1.0 + 0.1, [0.5 * v for v in chime(rng, pitch)], (45.0 * i, 0.0))
    return field


def pulse_tone(frequency, pulses_per_second, seconds):
    """A tone that swells and fades pulses_per_second times a second; whole cycles over the loop, so it is seamless."""
    n = int(seconds * RATE)
    out = []
    for i in range(n):
        t = i / RATE
        env = 0.5 - 0.5 * math.cos(2 * math.pi * pulses_per_second * t)
        v = math.sin(2 * math.pi * frequency * t) + 0.3 * math.sin(2 * math.pi * 2 * frequency * t)
        out.append(env * env * v)
    return out


def shaker(rng, hits_per_second, seconds):
    """Bright noise bursts, hits_per_second of them a second."""
    n = int(seconds * RATE)
    period = int(RATE / hits_per_second)
    out = []
    prev = 0.0
    for i in range(n):
        x = rng.uniform(-1.0, 1.0)
        hp = x - prev
        prev = x
        k = i % period
        env = math.exp(-k / (0.025 * RATE))
        out.append(0.6 * env * hp)
    return out


def chirps(seconds):
    """Rising bird-like chirps, two every second."""
    n = int(seconds * RATE)
    out = [0.0] * n
    length = int(0.08 * RATE)
    for start in range(0, n, RATE // 2):
        phase = 0.0
        for k in range(length):
            f = 2200.0 + 2000.0 * (k / length)
            phase += 2 * math.pi * f / RATE
            out[(start + k) % n] += (math.sin(math.pi * k / length) ** 2) * math.sin(phase)
    return out


def plucks(seconds):
    """A plucked low string, two notes a second alternating a fifth apart."""
    n = int(seconds * RATE)
    out = [0.0] * n
    notes = [196.0, 293.66]
    step = RATE // 2
    for j, start in enumerate(range(0, n, step)):
        f = notes[j % 2]
        for k in range(step):
            t = k / RATE
            env = math.exp(-t / 0.12)
            out[(start + k) % n] += env * (math.sin(2 * math.pi * f * t) + 0.5 * math.sin(2 * math.pi * 2 * f * t) + 0.25 * math.sin(2 * math.pi * 3 * f * t))
    return out


def make_carousel(rng):
    """Four sounds held at the front, left, back and right."""
    field = empty_field(CAROUSEL_SECONDS)
    sources = [
        (pulse_tone(660.0, 2.0, CAROUSEL_SECONDS), (0.0, 0.0)),   # front: a swelling tone
        (shaker(rng, 8.0, CAROUSEL_SECONDS), (90.0, 0.0)),        # left: a shaker
        (chirps(CAROUSEL_SECONDS), (180.0, 0.0)),                 # back: chirps
        (plucks(CAROUSEL_SECONDS), (-90.0, 0.0)),                 # right: plucked strings
    ]
    for mono, direction in sources:
        rms = math.sqrt(sum(v * v for v in mono) / len(mono)) or 1.0
        add_fixed(field, 0.0, [v / rms for v in mono], direction)
    return field


def w_gain(field):
    """The gain that puts W at -24 dB RMS."""
    w = field[0]
    rms = math.sqrt(sum(v * v for v in w) / len(w)) or 1.0
    return 10 ** (-24.0 / 20) / rms


def limit_gain(gain, channel_sets):
    """Lowers the gain until no channel of any of the files peaks above -3 dBFS."""
    peak = max(abs(v) for channels in channel_sets for ch in channels for v in ch) * gain
    limit = 10 ** (-3.0 / 20)
    return gain * limit / peak if peak > limit else gain


def to_fuma_order1(field):
    """FuMa order 1: W X Y Z, W scaled by 1/sqrt(2) (plAudioAmbisonics converts it back with sqrt(2))."""
    return [[v / math.sqrt(2.0) for v in field[0]], field[3], field[1], field[2]]


def to_n3d(field):
    """N3D: every channel of degree l scaled by sqrt(2l + 1)."""
    return [[v * math.sqrt(2 * DEGREE[c] + 1) for v in field[c]] for c in range(CHANNELS)]


def scaled(channels, gain):
    return [[v * gain for v in ch] for ch in channels]


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "Samples", "AmbisonicsDemo", "Sounds")
    os.makedirs(out_dir, exist_ok=True)

    # fixed seeds: the files are reproducible
    chimes = make_chimes(random.Random(3092))
    fuma = to_fuma_order1(chimes)
    n3d = to_n3d(chimes)
    gain = limit_gain(w_gain(chimes), [chimes, fuma, n3d])

    files = {
        "Chimes_foa_ambix.wav": chimes[:4],
        "Chimes_hoa2_ambix.wav": chimes[:9],
        "Chimes_hoa3_ambix.wav": chimes,
        "Chimes_foa_fuma.wav": fuma,
        "Chimes_hoa3_n3d.wav": n3d,
    }
    for name, channels in files.items():
        path = os.path.join(out_dir, name)
        write_wav(path, scaled(channels, gain))
        print("wrote", os.path.normpath(path))

    carousel = make_carousel(random.Random(3093))
    path = os.path.join(out_dir, "Carousel_hoa3_ambix.wav")
    write_wav(path, scaled(carousel, limit_gain(w_gain(carousel), [carousel])))
    print("wrote", os.path.normpath(path))


if __name__ == "__main__":
    main()
