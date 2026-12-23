# SPDX-License-Identifier: MIT
# Maps for the land, the metal, the concrete and the rock. A map that never fills the screen is small,
# because the blocks of the maps are the largest part of the download.
#   python textures.py SCANS OUT_FOLDER
# SCANS holds pictures from Poly Haven, as sources.json lists them.
import sys

import numpy as np
from PIL import Image
from scipy import ndimage as nd


def tile_noise(n, cell, seed, octaves=4):
    r = np.random.default_rng(seed)
    out, weight = np.zeros((n, n)), 1.
    for _ in range(octaves):
        k = max(2, int(n / cell))
        g = r.random((k, k))
        at = np.arange(n) / n * k
        out += weight * nd.map_coordinates(g, np.meshgrid(at, at, indexing="ij"), order=3, mode="grid-wrap")
        cell, weight = cell / 2, weight * .55
    lo, hi = np.percentile(out, [1, 99])
    return np.clip((out - lo) / (hi - lo), 0, 1)


def field(n, cell, seed):
    """Smooth noise with mean 0 and deviation 1 that repeats."""
    g = nd.gaussian_filter(np.random.default_rng(seed).random((n, n)), cell, mode="wrap")
    return (g - g.mean()) / g.std()


def blow(h, hop, steps, climb, wide, side, soft, lee):
    """Grains hop downwind, towards higher rows. Those that start on a crest fly farther, those in the
    trough stay, and what gets too steep slides. Ripples grow by themselves, fork and merge."""
    n = len(h)
    row, col = np.meshgrid(np.arange(n), np.arange(n), indexing="ij")
    for _ in range(steps):
        slope = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / 2
        lift = .26 * np.clip(1 + 2.2 * slope, .05, 2.6)
        fly = np.clip(hop * wide + climb * h, 1.5, hop * 3)
        y, x = row + fly, col + fly * side
        y0, x0 = np.floor(y).astype(int), np.floor(x).astype(int)
        a, b = y - y0, x - x0
        fall = np.zeros(n * n)
        for dy, dx, w in ((0, 0, (1 - a) * (1 - b)), (1, 0, a * (1 - b)), (0, 1, (1 - a) * b), (1, 1, a * b)):
            fall += np.bincount((((y0 + dy) % n) * n + (x0 + dx) % n).ravel(), (lift * w).ravel(), n * n)
        h = nd.gaussian_filter(h - lift + fall.reshape(n, n), soft, mode="wrap")
        for _ in range(2):
            give = np.clip(h - np.roll(h, -1, 0) - lee, 0, None) * .3
            h = h - give + np.roll(give, 1, 0)
        h -= h.mean()
    return h


def ripples(n, seed):
    """Height of wind ripples, about 60 on the tile. First coarse, then with twice the points."""
    m = n // 2
    h = nd.gaussian_filter(np.random.default_rng(seed).random((m, m)) - .5, 1, mode="wrap") * 2
    wide, side = 1 + .085 * field(m, m / 16, seed + 1), .20 * field(m, m / 11, seed + 2)
    h = blow(h, 5.2, 200, 3.2, wide, side, (.62, .95), .62)
    finer = lambda a: nd.zoom(np.pad(a, 4, mode="wrap"), 2, order=3, grid_mode=True, mode="nearest")[8:-8, 8:-8]
    h = blow(finer(h) * 2, 10.4, 24, 3.2, finer(wide), finer(side), (.7, 1.0), .62)
    h = h - nd.gaussian_filter(h, 36, mode="wrap")
    size = np.sqrt(nd.gaussian_filter(h * h, 22, mode="wrap"))
    return np.clip(h / (size + .25) ** .62, -3.2, 3.2)


def grit(n, seed):
    """The grain of the ground: speckle, coarse dark grains and a few pebbles. Each pebble has its light
    side towards low rows, where the sun and the ring stand, and a small shadow on the other."""
    r = np.random.default_rng(seed)
    blur = lambda a, by: nd.gaussian_filter(a, by, mode="wrap")
    unit = lambda a: (a - a.mean()) / a.std()
    out = .5 + .085 * unit(blur(r.random((n, n)), .75)) + .05 * unit(blur(r.random((n, n)), 1.8))
    dots = np.zeros((n, n))
    np.add.at(dots, (r.integers(0, n, 26000), r.integers(0, n, 26000)), r.choice([-1, -1, -1, 1], 26000) * r.uniform(.4, 1, 26000))
    out += blur(dots, .8) * 1.15
    y, x = np.meshgrid(np.arange(-28, 29), np.arange(-28, 29), indexing="ij")
    for size, count in ((1.7, 1500), (2.8, 420), (4.6, 90), (7.5, 16)):
        for _ in range(count):
            s, w, e, t = size * r.uniform(.75, 1.3), r.uniform(.75, 1.35), r.uniform(.7, 1.1), r.uniform(0, 3.14)
            u, v = (x * np.cos(t) + y * np.sin(t)) / w, (-x * np.sin(t) + y * np.cos(t)) / e
            q = np.sqrt(u * u + v * v) / s + .10 * np.sin(3 * np.arctan2(v, u) + t * 5)
            body = np.clip((1.05 - q) * s * .8, 0, 1)
            tone = r.uniform(.30, .55) + .38 * np.clip(-(y / s) * .9 + .05, 0, 1) * np.clip(1.25 - q * .3, 0, 1)
            shade = np.clip((1 - np.sqrt((x / w) ** 2 + ((y - 1.5 * s) / 2.1) ** 2) / s) * 1.6, 0, 1) * (1 - body)
            cy, cx = r.integers(0, n, 2)
            at = (cy + y) % n, (cx + x) % n
            out[at] = out[at] * (1 - .62 * shade) * (1 - body) + tone * body
    return np.clip(out, 0, 1)


def carry(a, dy, dx):
    y, x = np.meshgrid(np.arange(len(a)), np.arange(len(a)), indexing="ij")
    return nd.map_coordinates(a, [y - dy, x - dx], order=1, mode="grid-wrap")


def threads(n, seed):
    """Sand that the wind drives over the ground in fine threads. They run along the rows."""
    r = np.random.default_rng(seed)
    blur = lambda dy, dx: nd.gaussian_filter(r.random((n, n)), (dy, dx), mode="wrap")
    unit = lambda a: (a - a.mean()) / a.std()
    fine = .8 * unit(blur(.8, 70)) + .7 * unit(blur(1.7, 38)) + .75 * unit(blur(3.6, 120))
    gust = unit(unit(blur(26, 150)) + .8 * unit(blur(12, 60)))
    a = fine + .95 * gust
    low, high = np.percentile(a, [48, 99.7])
    a = np.clip((a - low) / (high - low), 0, 1) ** 1.25
    return carry(a, 16 * unit(blur(60, 90)) + 4 * unit(blur(18, 34)), 0)


def cloud(n, seed):
    """Torn clouds: noise that a swirling wind has carried along for a while."""
    r = np.random.default_rng(seed)
    unit = lambda a: (a - a.mean()) / a.std()
    noise = lambda cell: unit(nd.gaussian_filter(r.random((n, n)), cell, mode="wrap"))
    a = sum(.62 ** o * noise(56 / 2 ** o) for o in range(7))
    p = noise(34) + .55 * noise(14) + .3 * noise(6)
    vy, vx = np.roll(p, -1, 1) - np.roll(p, 1, 1), np.roll(p, 1, 0) - np.roll(p, -1, 0)
    speed = np.sqrt(vx ** 2 + vy ** 2).mean()
    for _ in range(26):
        a = carry(a, vy / speed * 2, vx / speed * 2 + .6)
    a = unit(a) + .35 * unit(noise(5) + .7 * noise(2.5) + .49 * noise(1.25))
    low, high = np.percentile(a, [2, 99.5])
    return np.clip((a - low) / (high - low), 0, 1)


def dashes(n, seed):
    """Single grains in flight, drawn out along the rows."""
    r = np.random.default_rng(seed)
    out = np.zeros((n, n))
    for long, count, power in ((2.2, 5200, 1.), (4.5, 2400, .9), (9, 900, .8)):
        a = np.zeros((n, n))
        np.add.at(a, (r.integers(0, n, count), r.integers(0, n, count)), r.uniform(.35, 1, count))
        a = nd.gaussian_filter(a, (.62, long), mode="wrap")
        out = np.maximum(out, a / a.max() * power)
    return np.clip(out * 1.5, 0, 1)


def scan(folder, name, size, mode="RGB"):
    return np.asarray(Image.open(f"{folder}/{name}.jpg").convert(mode).resize((size, size), Image.LANCZOS)) / 255.


def metal(rocks, out, n):
    """Plates with welds, dents and rust. Colour stays neutral, the shader tints it."""
    color, bump, arm = (scan(rocks, f"metal_plate_02_{k}", n) for k in ("Diffuse", "nor_gl", "arm"))
    paint, fine = scan(rocks, "rusty_metal_04_Diffuse", n), scan(rocks, "rusty_metal_04_nor_gl", n)
    red = paint[..., 0] - .5 * (paint[..., 1] + paint[..., 2])
    red = np.clip((red - np.percentile(red, 5)) / (np.percentile(red, 97) - np.percentile(red, 5)), 0, 1)
    wide = tile_noise(n, n // 4, 21, 5)
    rust = np.clip(.62 * red + .55 * wide - .12, 0, 1)
    slope = (bump[..., :2] - .5) * 1.0 + (fine[..., :2] - .5) * .45
    save(out, "metal", [np.clip(color[..., i] * 1.0, 0, 1) for i in range(3)])
    save(out, "metal_normal", [.5 + slope[..., 0], .5 + slope[..., 1], np.full((n, n), 1.)])
    save(out, "metal_data", [arm[..., 0], arm[..., 1], rust])


def stone(rocks, out, scan_name, name, n, small):
    color, bump = (scan(rocks, f"{scan_name}_{k}", n) for k in ("Diffuse", "nor_gl"))
    save(out, name, [color[..., i] for i in range(3)])
    save(out, f"{name}_normal", [bump[..., i] for i in range(3)])
    arm, high = scan(rocks, f"{scan_name}_arm", small), scan(rocks, f"{scan_name}_Displacement", small, "L")
    save(out, f"{name}_data", [arm[..., 0], arm[..., 1], high])


def save(folder, name, channels, quality=88):
    Image.fromarray(np.round(np.clip(np.dstack(channels), 0, 1) * 255).astype(np.uint8)).save(f"{folder}/{name}.webp", quality=quality, alpha_quality=70, method=6, exact=True)


if __name__ == "__main__":
    rocks, out, n = sys.argv[1], sys.argv[2], 1024
    h = ripples(n, 6) * .62
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / 2
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / 2
    size = np.sqrt(1 + gx * gx + gy * gy)
    rough = np.asarray(Image.open(f"{rocks}/cliff_side_Displacement.jpg").convert("L").resize((n, n), Image.LANCZOS)) / 255.
    save(out, "land_normal", [.5 - .5 * gx / size, .5 - .5 * gy / size, rough])
    lo, hi = np.percentile(h, [.5, 99.5])
    save(out, "land_data", [(h - lo) / (hi - lo), grit(n, 34), tile_noise(n, 256, 8)])
    drawn = threads(n, 31)
    save(out, "land_rock", [*(scan(rocks, "cliff_side_Diffuse", n)[..., i] for i in range(3)), drawn])
    save(out, "dust", [drawn, cloud(n, 32), dashes(n, 33)], 80)
    metal(rocks, out, 1024)
    stone(rocks, out, "concrete_layers", "concrete", 512, 512)
    stone(rocks, out, "rock_face_03", "rock", 1024, 512)
