# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Makes runtime/src/audio/head_response_kemar.inc from the MIT Media Lab's KEMAR measurements.

    cook_head_response.py compact.zip OUT.inc

compact.zip: https://sound.media.mit.edu/resources/KEMAR/compact.zip (Bill Gardner and Keith Martin, "HRTF Measurements of a
KEMAR Dummy-Head Microphone", MIT Media Lab Perceptual Computing Technical Report 280, 1994; "provided without any usage
restrictions", the authors to be cited). One pinna, mirrored: a file holds the left and the right ear for a source at one
elevation and an azimuth from 0 to 180 degrees right of ahead.

For each of one ear's 710 directions, by the source's azimuth as that ear has it (positive: its own side):
  - the delay: where the response rises to a tenth of its peak, at 16 times the rate, from the earliest of them all;
  - the filter: its magnitude over the whole sphere's mean power (a head that colours nothing on average, so a sound with a
    place and one with none have one tone), flat under 250 Hz where the loudspeaker measured nothing, as 64 taps of
    minimum phase at 44.1 kHz.
"""
import io
import re
import sys
import zipfile

import numpy as np

RATE, TAPS, FFT, UNIT = 44100, 64, 2048, 8192


def minimum_phase(magnitude):
    """The minimum-phase response of `magnitude` (FFT // 2 + 1 values), by the cepstrum."""
    full = np.concatenate([magnitude, magnitude[-2:0:-1]])
    cepstrum = np.fft.ifft(np.log(np.maximum(full, 1e-6))).real
    fold = np.zeros(FFT)
    fold[0], fold[FFT // 2] = 1.0, 1.0
    fold[1:FFT // 2] = 2.0
    return np.fft.ifft(np.exp(np.fft.fft(cepstrum * fold))).real


def onset(response):
    """Samples before the response rises to a tenth of its peak."""
    fine = np.fft.irfft(np.fft.rfft(response, 256), 256 * 16) * 16
    peak = np.abs(fine).max()
    return int(np.argmax(np.abs(fine) >= 0.1 * peak)) / 16.0


def main(source, out):
    ear = {}  # (elevation, azimuth as the ear has it) -> the response
    with zipfile.ZipFile(source) as z:
        for name in z.namelist():
            m = re.search(r"H(-?\d+)e(\d+)a\.(wav|dat)$", name)
            if not m:
                continue
            data = z.read(name)
            if m[3] == "wav":
                at = data.index(b"data") + 8
                pair = np.frombuffer(data[at:at + 512], "<i2")
            else:
                pair = np.frombuffer(data[:512], ">i2")
            pair = pair.reshape(128, 2) / 32768.0
            elevation, azimuth = int(m[1]), int(m[2])
            ear[elevation, azimuth] = pair[:, 1]
            if azimuth not in (0, 180):
                ear[elevation, 360 - azimuth] = pair[:, 0]
    rings = sorted({e for e, _ in ear})
    order = [(e, a) for e in rings for a in sorted(a for f, a in ear if f == e)]
    counts = [sum(1 for e, _ in order if e == r) for r in rings]
    assert rings == list(range(-40, 91, 10)) and counts == [56, 60, 72, 72, 72, 72, 72, 60, 56, 45, 36, 24, 12, 1], counts
    magnitude = {k: np.abs(np.fft.rfft(v, FFT)) for k, v in ear.items()}
    # The sphere's mean power: each ring by its band's area (the lowest takes the cap under it).
    weights = {}
    for r, n in zip(rings, counts):
        low = -90 if r == -40 else r - 5
        high = min(r + 5, 90)
        weights[r] = (np.sin(np.radians(high)) - np.sin(np.radians(low))) / n
    mean = np.sqrt(sum(weights[e] * magnitude[e, a] ** 2 for e, a in order) / sum(weights[e] for e, _ in order))
    hz = np.fft.rfftfreq(FFT, 1 / RATE)
    low = int(np.searchsorted(hz, 250.0))
    high = int(np.searchsorted(hz, 18000.0))
    first = min(onset(v) for v in ear.values())
    delays, taps = [], []
    for key in order:
        shape = magnitude[key] / mean
        # Under 250 Hz every head is in the way of nothing: to 1 as the frequency falls.
        t = np.arange(low) / low
        shape[:low] = (1.0 - t) + t * shape[low]
        shape[high:] = shape[high]
        h = minimum_phase(shape)[:TAPS]
        h[TAPS - 16:] *= 0.5 + 0.5 * np.cos(np.pi * (np.arange(16) + 1) / 16)
        h *= 1.0 / h.sum()  # all of it at 0 Hz
        taps.append(np.clip(np.round(h * UNIT), -32768, 32767).astype(int))
        delays.append(onset(ear[key]) - first)
    text = io.StringIO()
    text.write("// Made by tools/dev/cook_head_response.py from the MIT Media Lab's KEMAR measurements (Bill Gardner and Keith Martin, 1994).\n")
    text.write(f"// One ear: {len(order)} directions in rings of elevation, each {TAPS} taps at {RATE} Hz in 1/{UNIT}, and delays in 1/256 of a sample.\n")
    text.write(f"inline constexpr int kKemarRate = {RATE}, kKemarTaps = {TAPS}, kKemarUnit = {UNIT}, kKemarDirections = {len(order)};\n")
    text.write(f"inline constexpr short kKemarRings[{len(rings)}][2] = {{" + ", ".join(f"{{{r}, {n}}}" for r, n in zip(rings, counts)) + "};\n")
    text.write(f"inline constexpr short kKemarDelays[{len(order)}] = {{\n")
    flat = [int(round(d * 256)) for d in delays]
    for i in range(0, len(flat), 20):
        text.write("    " + ", ".join(map(str, flat[i:i + 20])) + ",\n")
    text.write(f"}};\ninline constexpr short kKemarResponse[{len(order)}][{TAPS}] = {{\n")
    for h in taps:
        text.write("    {" + ", ".join(map(str, h)) + "},\n")
    text.write("};\n")
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text.getvalue())
    by = dict(zip(order, delays))
    print(f"{len(order)} directions, {len(text.getvalue())} bytes; across the head {by[0, 270] - by[0, 90]:.2f} samples "
          f"({(by[0, 270] - by[0, 90]) / RATE * 1e6:.0f} us)")


if __name__ == "__main__":
    main(*sys.argv[1:])
