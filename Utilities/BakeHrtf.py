"""Bakes a SOFA SimpleFreeFieldHRIR file into the .plAudioHrtf format plasma.audio loads.

The built-in set (Assets/Hrtf/Default.plAudioHrtf) is made from SADIE II subject D2 (KEMAR), 48 kHz, 256 taps:

    python BakeHrtf.py D2_48K_24bit_256tap_FIR_SOFA.sofa ../Assets/Hrtf/Default.plAudioHrtf

The SOFA file is in D2_HRIR_SOFA.zip of the SADIE II database (https://www.york.ac.uk/sadie-project/database.html,
Apache-2.0). Needs numpy, scipy and h5py.

What the bake does:
- picks the measured direction closest to each vertex of a geodesic sphere (--subdivisions, 3 = 642 vertices,
  about 8 degrees apart), so the set is evenly dense and small;
- turns every response into its minimum-phase version (real cepstrum) and cuts it to --taps with a short fade, so
  three neighbouring responses blend without comb filtering;
- measures the interaural delay (sub-sample, by cross-correlation below 1.5 kHz) and stores it apart from the
  responses, less the small delay the minimum-phase pair has of its own: the ear that hears first gets 0, the other
  ear the rest, so the rendered pair has the measured delay;
- triangulates the chosen directions (convex hull, faces wound outwards).

Directions are stored in listener space: +x forward, +y right, +z up. SOFA azimuth turns to the left.

File layout (little-endian), version 1:
    char[4] 'PLHR'; uint32 version, sample rate, IR length, direction count, face count
    uint32 + utf-8 bytes: name; uint32 + utf-8 bytes: source and licence text
    per direction: float32 x, y, z, left delay, right delay (delays in frames at the set's sample rate)
    per face: uint16 a, b, c
    per direction: float32 left IR[IR length], right IR[IR length]
"""

import argparse
import struct
import sys

import h5py
import numpy as np
from scipy.spatial import ConvexHull


def geodesic_sphere(subdivisions):
    t = (1.0 + 5.0 ** 0.5) / 2.0
    verts = [(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t), (0, 1, -t),
             (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)]
    faces = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2),
             (10, 7, 6), (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11),
             (6, 2, 10), (8, 6, 7), (9, 8, 1)]
    verts = [np.array(v, dtype=np.float64) / np.linalg.norm(v) for v in verts]
    for _ in range(subdivisions):
        cache = {}

        def mid(a, b):
            key = (min(a, b), max(a, b))
            if key not in cache:
                m = verts[a] + verts[b]
                verts.append(m / np.linalg.norm(m))
                cache[key] = len(verts) - 1
            return cache[key]

        new_faces = []
        for a, b, c in faces:
            ab, bc, ca = mid(a, b), mid(b, c), mid(c, a)
            new_faces += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
        faces = new_faces
    return np.array(verts)


def sofa_directions(positions):
    az = np.radians(positions[:, 0])
    el = np.radians(positions[:, 1])
    # SOFA: x forward, y left, z up; ours: y right
    return np.stack([np.cos(el) * np.cos(az), -np.cos(el) * np.sin(az), np.sin(el)], axis=1)


def interaural_delay(left, right, rate, max_ms=1.0):
    """Frames by which the right ear lags the left (negative when the right ear hears first).

    Cross-correlation of both ears below 1.5 kHz, where the delay dominates, refined to a fraction of a frame with
    a parabola through the peak. The SADIE responses are close to linear phase and ring before their onset, so a
    level threshold does not find the arrival reliably.
    """
    size = 4096
    freqs = np.fft.rfftfreq(size, 1.0 / rate)
    lowpass = np.where(freqs < 1500.0, 1.0, 0.0)
    xl = np.fft.rfft(left, size) * lowpass
    xr = np.fft.rfft(right, size) * lowpass
    corr = np.fft.irfft(np.conj(xl) * xr, size)
    max_lag = int(rate * max_ms / 1000.0)
    lags = np.concatenate([np.arange(0, max_lag + 1), np.arange(-max_lag, 0)])
    values = np.concatenate([corr[:max_lag + 1], corr[-max_lag:]])
    k = int(np.argmax(values))
    lag = float(lags[k])
    if 0 < k < len(values) - 1 and lags[k - 1] == lags[k] - 1 and lags[k + 1] == lags[k] + 1:
        a, b, c = values[k - 1], values[k], values[k + 1]
        denom = a - 2.0 * b + c
        if abs(denom) > 1e-12:
            lag += 0.5 * (a - c) / denom
    return lag


def minimum_phase(ir, taps, fft_size=8192):
    spectrum = np.fft.fft(ir, fft_size)
    log_mag = np.log(np.maximum(np.abs(spectrum), 1e-9))
    cep = np.fft.ifft(log_mag).real
    fold = np.zeros(fft_size)
    fold[0] = cep[0]
    fold[1:fft_size // 2] = 2.0 * cep[1:fft_size // 2]
    fold[fft_size // 2] = cep[fft_size // 2]
    out = np.fft.ifft(np.exp(np.fft.fft(fold))).real[:taps]
    fade = min(32, taps // 4)
    out[-fade:] *= 0.5 * (1.0 + np.cos(np.linspace(0.0, np.pi, fade)))
    return out


def write_string(f, text):
    data = text.encode("utf-8")
    f.write(struct.pack("<I", len(data)))
    f.write(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("sofa")
    parser.add_argument("output")
    parser.add_argument("--subdivisions", type=int, default=3)
    parser.add_argument("--taps", type=int, default=256)
    parser.add_argument("--name", default="SADIE II KEMAR (D2)")
    args = parser.parse_args()

    with h5py.File(args.sofa, "r") as sofa:
        convention = sofa.attrs.get("SOFAConventions", b"").decode()
        if convention != "SimpleFreeFieldHRIR":
            sys.exit(f"{args.sofa}: convention '{convention}', expected SimpleFreeFieldHRIR")
        irs = sofa["Data.IR"][:]
        rate = int(sofa["Data.SamplingRate"][0])
        directions = sofa_directions(sofa["SourcePosition"][:])
        licence = sofa.attrs.get("License", b"").decode()
        title = sofa.attrs.get("DatabaseName", b"").decode() + " " + sofa.attrs.get("ListenerShortName", b"").decode()

    if irs.shape[1] != 2:
        sys.exit(f"{args.sofa}: {irs.shape[1]} receivers, expected 2")

    # the measured direction closest to each geodesic vertex, without repeats
    chosen = sorted({int(np.argmax(directions @ v)) for v in geodesic_sphere(args.subdivisions)})
    dirs = directions[chosen]
    dirs /= np.linalg.norm(dirs, axis=1, keepdims=True)

    min_phase = np.array([[minimum_phase(irs[i, e], args.taps) for e in range(2)] for i in chosen], dtype=np.float32)

    # The rendered pair must arrive with the measured interaural delay. The far ear's minimum-phase response is itself
    # a little slower at low frequencies than the near ear's, so the stored delay is what is left after that; the ear
    # that hears first starts at 0.
    measured = np.array([interaural_delay(irs[i, 0], irs[i, 1], rate) for i in chosen])
    own = np.array([interaural_delay(min_phase[k, 0], min_phase[k, 1], rate) for k in range(len(chosen))])
    itds = measured - own
    delays = np.stack([np.maximum(0.0, -itds), np.maximum(0.0, itds)], axis=1)

    hull = ConvexHull(dirs)
    faces = []
    for a, b, c in hull.simplices:
        normal = np.cross(dirs[b] - dirs[a], dirs[c] - dirs[a])
        if normal @ (dirs[a] + dirs[b] + dirs[c]) < 0.0:
            b, c = c, b
        faces.append((a, b, c))

    with open(args.output, "wb") as f:
        f.write(b"PLHR")
        f.write(struct.pack("<5I", 1, rate, args.taps, len(chosen), len(faces)))
        write_string(f, args.name)
        write_string(f, f"{title.strip()}, {args.sofa.replace(chr(92), '/').split('/')[-1]}. {licence}")
        for d, (dl, dr) in zip(dirs, delays):
            f.write(struct.pack("<5f", d[0], d[1], d[2], dl, dr))
        for a, b, c in faces:
            f.write(struct.pack("<3H", a, b, c))
        f.write(min_phase.astype("<f4").tobytes())

    print(f"{len(chosen)} directions, {len(faces)} faces, {args.taps} taps at {rate} Hz, "
          f"measured ITD {measured.min() / rate * 1000.0:.3f}..{measured.max() / rate * 1000.0:.3f} ms, "
          f"stored {itds.min() / rate * 1000.0:.3f}..{itds.max() / rate * 1000.0:.3f} ms -> {args.output}")


if __name__ == "__main__":
    main()
