# SPDX-License-Identifier: MIT
"""Makes headphones.inc, the table that places sounds around a listener with headphones.

    python -m venv venv && venv/bin/pip install numpy scipy pyfive
    venv/bin/python engine/sound/headphones.py D1_48K_24bit_256tap_FIR_SOFA.sofa engine/sound/headphones.inc

The input is subject D1, a dummy head, of the SADIE II database by the University of York (Apache License 2.0),
https://zenodo.org/records/12092466. NOTICES.md names the file and its hash.

What an ear hears from a direction is a delay and a filter. The filters of all directions are close to weighted
sums of a few shared ones: 0.9 dB off on average, where two people differ by several. So a mixer runs the shared
filters once, and a sound only needs its delay and weights.
"""
import hashlib
import sys

import numpy as np
import pyfive
from numpy.fft import fft, ifft, irfft, rfft
from scipy.spatial import cKDTree

RATE, SIZE = 48000, 1024
FILTERS, TAPS, STEP = 8, 64, 10  # Degrees between two directions of the table.


def fit(short, share, hertz):
    """The shared filters and what each direction takes of them. Errors count as the ear hears them: relative to the
    loudness of that tone from that direction, and evenly over the bands of hearing."""
    heard = rfft(short, SIZE, axis=1)
    band = np.where((hertz >= 60) & (hertz <= 17000), 1, 1e-2) / np.sqrt(24.7 * (4.37 * hertz / 1000 + 1))
    # The start: the largest common parts.
    tones = np.concatenate([heard.real * band, heard.imag * band], 1)
    scale = np.sqrt(share) / np.sqrt((tones**2).sum(1))
    left = np.linalg.svd(tones * scale[:, None], full_matrices=False)[0][:, :FILTERS]
    shared = np.linalg.qr(((left.T * scale) @ short).T)[0].T
    count = band / np.maximum(np.abs(heard), 0.05)
    wave = rfft(np.eye(TAPS), SIZE, axis=1)

    def weigh():
        parts, out = rfft(shared, SIZE, axis=1), np.zeros((len(short), FILTERS))
        for i in range(len(short)):
            part, want = parts * count[i], heard[i] * count[i]
            out[i] = np.linalg.solve((part @ part.conj().T).real + 1e-9 * np.eye(FILTERS), (part.conj() @ want).real)
        return out

    for _ in range(4):  # Better filters for these weights, then better weights for these filters.
        weights = weigh()
        square, right = np.zeros((FILTERS * TAPS, FILTERS * TAPS)), np.zeros(FILTERS * TAPS)
        for i in range(0, len(short), 4):
            power = count[i] ** 2 * share[i]
            square += np.kron(np.outer(weights[i], weights[i]), ((wave * power) @ wave.conj().T).real)
            right += np.kron(weights[i], ((wave.conj() * power) @ heard[i]).real)
        square += 1e-9 * np.trace(square) / len(square) * np.eye(len(square))
        shared = np.linalg.qr(np.linalg.solve(square, right).reshape(FILTERS, TAPS).T)[0].T
    return shared, weigh()


def main(source, target):
    file = pyfive.File(source, "r")
    measured, at = file["Data.IR"][:], file["SourcePosition"][:]
    assert measured.shape == (8802, 2, 256) and file["Data.SamplingRate"][:][0] == RATE
    azimuth, height = np.radians(at[:, 0]), np.radians(at[:, 1])  # To the left and up.
    way = np.stack([np.cos(height) * np.cos(azimuth), np.cos(height) * np.sin(azimuth), np.sin(height)], 1)
    # The right ear hears what the left one hears from the mirrored side.
    mirror = np.argmax(way @ (way * [1, -1, 1]).T, axis=0)
    loud = np.abs(rfft(measured, SIZE, axis=2))
    loud = np.sqrt((loud[:, 0] ** 2 + loud[mirror, 1] ** 2) / 2)
    points = np.random.default_rng(1).normal(size=(200000, 3))
    points /= np.linalg.norm(points, axis=1)[:, None]
    share = np.maximum(np.bincount(cKDTree(way).query(points)[1], minlength=len(way)), .2)  # Of all directions.
    share /= share.sum()

    # Sound from everywhere at once keeps its colour, and what is too low for the measurement passes unchanged.
    hertz = np.arange(SIZE // 2 + 1) * RATE / SIZE
    loud = np.exp(np.log(loud / np.sqrt(share @ loud**2)) * np.clip((hertz - 60) / 140, 0, 1))
    # The shortest filter with that loudness (minimum phase).
    cepstrum = irfft(np.log(np.maximum(loud, 1e-4)), axis=1)
    fold = np.zeros(SIZE)
    fold[0] = fold[SIZE // 2] = 1
    fold[1 : SIZE // 2] = 2
    short = irfft(np.exp(rfft(cepstrum * fold, axis=1)), axis=1)

    def delay(ear, filters):  # Where the measurement fits the filter best, to an eighth of a sample.
        spectrum = fft(ear, SIZE) * np.conj(fft(filters, SIZE)) * (np.abs(np.fft.fftfreq(SIZE, 1 / RATE)) < 4000)
        fine = np.zeros((len(ear), SIZE * 8), complex)
        fine[:, : SIZE // 2], fine[:, -SIZE // 2 :] = spectrum[:, : SIZE // 2], spectrum[:, -SIZE // 2 :]
        return (np.argmax(np.roll(ifft(fine, axis=1).real, SIZE * 4, 1), 1) - SIZE * 4) / 8

    late = (delay(measured[:, 0], short) + delay(measured[:, 1], short[mirror])[mirror]) / 2

    fade = np.ones(TAPS)
    fade[-TAPS // 4 :] = np.cos(np.linspace(0, np.pi / 2, TAPS // 4)) ** 2
    short = short[:, :TAPS] * fade
    shared, weights = fit(short, share, hertz)

    turns, heights = 360 // STEP, 180 // STEP + 1
    a, h = np.meshgrid(np.radians(np.arange(turns) * STEP), np.radians(np.arange(heights) * STEP - 90))
    grid = np.stack([np.cos(h) * np.cos(a), np.cos(h) * np.sin(a), np.sin(h)], -1).reshape(-1, 3)
    distance, near = cKDTree(way).query(grid, 60)
    mean = np.exp(-0.5 * (distance / (np.radians(STEP) * 0.35)) ** 2) * share[near]
    mean /= mean.sum(1)[:, None]
    weights, late = np.einsum("ij,ijk->ik", mean, weights[near]), np.einsum("ij,ij->i", mean, late[near])
    late -= late.min()

    # A sound in front is as loud as one from two speakers: 3 dB down in each ear.
    unit = np.abs(weights).max(0)
    shared = shared * unit[:, None] / np.sqrt(2)
    table = np.concatenate([np.round(weights / unit * 32767), np.round(late * 256)[:, None]], 1).astype(int)
    digest = hashlib.sha256(open(source, "rb").read()).hexdigest()
    with open(target, "w") as out:
        out.write("// Made by headphones.py from SADIE II, subject D1 (University of York, Apache License 2.0). Do not edit.\n")
        out.write(f"// Input SHA-256 {digest}\n")
        out.write(f"constexpr unsigned FILTERS = {FILTERS}, TAPS = {TAPS}, TURNS = {turns}, HEIGHTS = {heights};\n")
        out.write(f"constexpr float DELAY = {late.max():.4f}f; // Samples, the longest in the table.\n")
        out.write("constexpr float filters[FILTERS][TAPS]{\n")
        for row in shared:
            out.write("    {" + ", ".join(f"{x:.6e}f" for x in row) + "},\n")
        out.write("};\n// For the left ear. Heights from below to above, then turns to the left from the front.\n")
        out.write("// The weight of each filter in 1/32767 and the delay in 1/256 of a sample.\n")
        out.write("constexpr std::int16_t directions[HEIGHTS * TURNS][FILTERS + 1]{\n")
        for row in table:
            out.write("    {" + ", ".join(map(str, row)) + "},\n")
        out.write("};\n")


if __name__ == "__main__":
    main(*sys.argv[1:])
