# SPDX-License-Identifier: MIT
"""The surroundings of the inlet as one small picture, put together from eight views of the scene itself. Plain Python.

    worlds.exe --world meridian --time 5.2 --size 1024x1024 --variant around0 --capture FOLDER/around0.png   (0 to 7)
    python surroundings.py FOLDER around.bin
    worlds.exe --world meridian --author FOLDER        turns around.bin into light.bin, see ../light.hpp"""
import os
import sys
import numpy as np
from PIL import Image

W, H = 512, 256


def directions(w, h):
    """+Y up, +X in the middle of the picture, +Z at three quarters, as raysynapse::materials::bakeEnvironment wants it."""
    a = 2 * np.pi * ((np.arange(w) + .5) / w - .5)
    b = np.pi * (np.arange(h) + .5) / h
    B, A = np.meshgrid(b, a, indexing='ij')
    return np.stack([np.cos(A) * np.sin(B), np.cos(B), np.sin(A) * np.sin(B)], -1)


def stitch(folder, over=4):
    d = directions(W * over, H * over)
    light, weight = np.zeros_like(d), np.zeros(d.shape[:2])
    for k in range(8):
        im = np.asarray(Image.open(os.path.join(folder, f'around{k}.png')).convert('RGB')).astype(np.float32) / 255
        im = np.where(im < .04045, im / 12.92, ((im + .055) / 1.055) ** 2.4)
        im = im / (1 - np.minimum(im, .97))  # Undoes the curve that these views are drawn with.
        a, up = np.pi / 2 * (k % 4), 0 if k < 4 else 1.1
        f = np.array([np.sin(a) * np.cos(up), np.sin(up), -np.cos(a) * np.cos(up)])
        r = np.array([np.cos(a), 0, np.sin(a)])
        u = np.cross(r, f)
        z = d @ f
        x, y = d @ r / np.maximum(z, 1e-6), d @ u / np.maximum(z, 1e-6)
        inside = np.minimum(1 - np.abs(x), 1 - np.abs(y)) * (z > 0)
        n = im.shape[0]
        i, j = np.clip(((1 - y) / 2 * n).astype(int), 0, n - 1), np.clip(((1 + x) / 2 * n).astype(int), 0, n - 1)
        w = np.clip(inside * 6, 0, 1)
        light += im[i, j] * w[..., None]
        weight += w
    light = light / np.maximum(weight, 1e-6)[..., None]
    light[weight < 1e-3] = [.002, .006, .009]  # Straight down is dark water.
    # The curtains get more strength, as in long exposures over water: long green streaks.
    r, g, b = np.moveaxis(light, -1, 0)
    curtain = np.clip((g - 1.6 * np.maximum(r, .6 * b) - .010) / .03, 0, 1) * np.clip((d[..., 1] - .12) / .06, 0, 1)
    light = light * (1 + 1.6 * curtain[..., None])
    return light.reshape(H, over, W, over, 3).mean((1, 3))


def pack(light, path):
    top = np.maximum(light.max(-1), 1e-9)
    e = np.ceil(np.log2(top * 256 / 255))
    out = np.empty((H, W, 4), np.uint8)
    out[..., :3] = np.clip(np.round(light / np.exp2(e)[..., None] * 256), 0, 255)
    out[..., 3] = np.clip(e + 128, 0, 255)
    out.tofile(path)


if __name__ == '__main__':
    source, target = sys.argv[1:3]
    pack(stitch(source), target)
