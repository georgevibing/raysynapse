# SPDX-License-Identifier: MIT
# Makes the evening of Salt Flats from "Belfast Sunset (Pure Sky)", Poly Haven, CC0.
#
#   python sky.py belfast_sunset_puresky_4k.hdr examples/worlds/flats/evening.hdr
#
# Turns the sun to +X, scales the light so that an exposure of one suits it, and puts the lit salt
# below the horizon, so that the ground throws its light back up at faces and paint.
import math
import sys

import numpy as np

WIDTH, HEIGHT = 3072, 1536
SUN = np.array([5.2, 2.75, 1.25])  # What Lighting::radiance holds in scene.hpp.
RISE = math.radians(9)
SALT = np.array([.80, .775, .74])


def read(path):
    data = open(path, "rb").read()
    at = data.index(b"\n\n") + 2
    end = data.index(b"\n", at)
    word = data[at:end].split()
    height, width = int(word[1]), int(word[3])
    at = end + 1
    out = np.zeros((height, width, 4), np.uint8)
    for y in range(height):
        assert data[at] == 2 and data[at + 1] == 2 and data[at + 2] * 256 + data[at + 3] == width
        at += 4
        for c in range(4):
            x = 0
            while x < width:
                n = data[at]
                if n > 128:
                    out[y, x:x + n - 128, c] = data[at + 1]
                    x, at = x + n - 128, at + 2
                else:
                    out[y, x:x + n, c] = np.frombuffer(data, np.uint8, n, at + 1)
                    x, at = x + n, at + 1 + n
    return out[..., :3].astype(np.float64) * np.ldexp(1.0, out[..., 3].astype(int) - 136)[..., None]


def write(path, a):
    peak = a.max(-1)
    m, e = np.frexp(np.maximum(peak, 1e-9))
    code = np.zeros((*a.shape[:2], 4), np.uint8)
    # Seven bits of each colour. The eighth is noise of the camera and does not compress.
    code[..., :3] = np.minimum(np.round(a / peak[..., None] * m[..., None] * 128) * 2, 255)
    code[..., 3] = e + 128
    out = bytearray(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + f"-Y {a.shape[0]} +X {a.shape[1]}\n".encode())
    for row in code:
        out += bytes([2, 2, a.shape[1] >> 8, a.shape[1] & 255])
        for c in range(4):
            line, x = row[:, c], 0
            edges = np.flatnonzero(np.diff(line)) + 1
            starts, ends = np.concatenate([[0], edges]), np.concatenate([edges, [len(line)]])
            loose = []
            for s, t in zip(starts.tolist(), ends.tolist()):
                if t - s >= 4:
                    for i in range(0, len(loose), 128):
                        out += bytes([len(loose[i:i + 128])]) + bytes(loose[i:i + 128])
                    loose = []
                    while s < t:
                        n = min(127, t - s)
                        out += bytes([128 + n, line[s]])
                        s += n
                else:
                    loose += line[s:t].tolist()
            for i in range(0, len(loose), 128):
                out += bytes([len(loose[i:i + 128])]) + bytes(loose[i:i + 128])
    open(path, "wb").write(out)


sky = read(sys.argv[1])
h, w = sky.shape[:2]
light = sky.sum(-1)
y, x = np.unravel_index(light.argmax(), light.shape)
print("brightest", light.max(), "at", x / w * 360, "degrees across and", 90 - (y + .5) / h * 180, "up")
sky = np.roll(sky, w // 2 - x, 1)  # The middle of the picture is +X.
rows = ((np.arange(HEIGHT) + .5) * h / HEIGHT - .5)
cols = ((np.arange(WIDTH) + .5) * w / WIDTH - .5)
r0, c0 = np.clip(rows.astype(int), 0, h - 2), cols.astype(int) % w
fr, fc = (rows - r0)[:, None, None], (cols - c0)[None, :, None]
sky = (sky[r0][:, c0] * (1 - fc) + sky[r0][:, (c0 + 1) % w] * fc) * (1 - fr) + (sky[r0 + 1][:, c0] * (1 - fc) + sky[r0 + 1][:, (c0 + 1) % w] * fc) * fr
up = np.cos((np.arange(HEIGHT) + .5) / HEIGHT * math.pi)
solid = np.sin((np.arange(HEIGHT) + .5) / HEIGHT * math.pi) * math.pi / HEIGHT * 2 * math.pi / WIDTH
half = HEIGHT // 2
falls = (sky[:half].sum(1) * (up * solid)[:half, None]).sum(0)
sky *= 1.6 / falls.mean() * np.array([1.06, 1.0, .84])  # The camera set its white for the shade.
falls = (sky[:half].sum(1) * (up * solid)[:half, None]).sum(0)
print("light on the ground from the sky", falls.round(3), "from the sun", (SUN * math.sin(RISE)).round(3), "highest", sky.max())
ground = SALT * (falls + SUN * math.sin(RISE)) / math.pi
near = sky[half - 6:half - 2].mean(0)
near = np.stack([np.convolve(np.concatenate([near[-60:, c], near[:, c], near[:60, c]]), np.ones(121) / 121, "valid") for c in range(3)], -1)
fade = np.exp(-np.arange(HEIGHT - half) / 14)[:, None, None]  # Haze joins the edge of the ground to the sky.
sky[half:] = ground * (1 - fade) + near[None] * fade
sky[half - 3:half] = near[None] * .5 + sky[half - 3:half] * .5
write(sys.argv[2], sky)
print("ground", ground.round(3), "horizon", near.mean(0).round(3))
