# SPDX-License-Identifier: MIT
# Builds the desert of Heliopause: dunes from dunes.py, mesas that water and time have cut, and the
# few large dunes that lead the eye to the gate. Writes ../land.bin with two height grids.
#   python dunes.py dunes.npy && python land.py dunes.npy ../land.bin [preview folder]
import struct
import sys

import numpy as np
from scipy import ndimage as nd

from dunes import REPOSE, grow, slide

SEED = 11
OUTER, WIDE = 1025, 1.5  # Samples and metres between them.
INNER, FINE = 1025, .25
WIND = 90  # Steps of wind over the fine grid.
MIDDLE = (0, 28)  # World x and z in the middle of the fine grid.
# The first camera of the route. The large dunes are placed as this camera sees them.
EYE, AHEAD, FOCAL = np.array([29.5, 75.5]), .572, 1481


def seen(px, distance):
    """World x and z of a pixel column in the first picture (1672 wide) at a distance."""
    a = np.arctan((px - 836) / FOCAL)
    ahead, right = np.array([-np.sin(AHEAD), -np.cos(AHEAD)]), np.array([np.cos(AHEAD), -np.sin(AHEAD)])
    return EYE + distance * (np.cos(a) * ahead + np.sin(a) * right)


def noise(shape, cell, seed, octaves=1, gain=.5):
    """Smooth noise around 0 whose largest bumps are cell samples wide."""
    out, weight, total = np.zeros(shape), 1, 0
    for o in range(octaves):
        r = np.random.default_rng(seed * 101 + o)
        n = max(3, int(shape[0] / cell) + 4)
        grid = r.random((n, n)) - .5
        y = np.arange(shape[0]) / cell + 1.3
        x = np.arange(shape[1]) / cell + 1.7
        out += weight * nd.map_coordinates(grid, np.meshgrid(y, x, indexing="ij"), order=3, mode="wrap")
        total += weight
        cell, weight = cell / 2.03, weight * gain
    return out / total * 2


def step(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def steepen(h, cell, push):
    """The top of a dune travels faster than its foot, so the lee side falls over into a slip
    face. The wind blows along the rows, towards +z."""
    z = np.arange(h.shape[0]) * cell
    low = nd.minimum_filter1d(h, int(60 / cell), axis=0, mode="nearest")
    low = nd.gaussian_filter(low, 12 / cell)
    out = np.empty_like(h)
    for i in range(h.shape[1]):
        ahead = z + push * np.maximum(h[:, i] - low[:, i], 0)
        front = np.maximum.accumulate(ahead)
        keep = ahead >= front - 1e-9  # What the front has overrun is buried.
        out[:, i] = np.interp(z, ahead[keep], h[keep, i])
    return out


def rain(h, cell, drops, seed, free, steps=70):
    """Many drops run downhill at once. Each takes some ground where it is fast and leaves it where it slows."""
    r = np.random.default_rng(seed)
    n = h.shape[0]
    candidates = np.flatnonzero(free.ravel() > .02)
    for part in range(drops // 60000):
        gy, gx = np.gradient(h, cell)
        at = r.choice(candidates, 60000)
        y, x = (at // n).astype(float), (at % n).astype(float)
        vy, vx, load = np.zeros(len(at)), np.zeros(len(at)), np.zeros(len(at))
        change = np.zeros_like(h)
        for _ in range(steps):
            iy, ix = y.astype(int).clip(0, n - 1), x.astype(int).clip(0, n - 1)
            sy, sx = -gy[iy, ix], -gx[iy, ix]
            vy, vx = vy * .55 + sy * .9, vx * .55 + sx * .9
            speed = np.hypot(vy, vx) + 1e-6
            room = np.minimum(speed, 1.6) * .05
            take = (room - load) * np.where(load < room, .22, .10) * (.25 + .75 * free[iy, ix])
            np.add.at(change, (iy, ix), -take)
            load += take
            y, x = y + vy / speed * .9, x + vx / speed * .9
            inside = (y > 1) & (y < n - 2) & (x > 1) & (x < n - 2)
            y, x, vy, vx, load = y[inside], x[inside], vy[inside], vx[inside], load[inside]
        h = h + nd.gaussian_filter(change, .6)
    return h


# Mesas: angle from the gate axis (0 looks to -z, positive to the left), distance, half length,
# half width, turn of the long side, height. The first ones stand in the pictures of the route.
MESAS = [
    (0.93, 291, 83, 46, 0.5, 33), (0.8, 400, 63, 52, 0.2, 36), (0.62, 455, 86, 48, 1.3, 27), (0.46, 585, 108, 50, 1.5, 21),
    (0.27, 635, 94, 42, 1.7, 18), (0.05, 565, 81, 46, 1.4, 22), (-0.16, 475, 76, 52, 1.2, 28), (-0.42, 385, 67, 50, 0.8, 34),
    (1.3, 305, 72, 58, 0.1, 39), (1.75, 345, 94, 62, 2.9, 42), (2.2, 385, 77, 64, 2.4, 36), (2.75, 355, 86, 55, 1.6, 31),
    (-2.9, 415, 99, 66, 1.4, 40), (-2.35, 365, 74, 60, 0.8, 35), (-1.85, 325, 83, 58, 0.2, 41), (-1.3, 355, 76, 62, 2.9, 38),
    (-0.85, 345, 70, 48, 2.4, 33), (-0.62, 545, 99, 60, 2.2, 41), (1.02, 545, 117, 60, 1, 46), (1.5, 585, 108, 70, 0, 52),
    (2.5, 615, 108, 70, 0.6, 50), (-2.6, 635, 108, 70, 2.5, 50), (-1.6, 585, 117, 70, 0, 52), (-1.05, 625, 90, 60, 2.6, 46),
]


def mesas(x, z):
    """Height of the rock above the plain and a mask of where it is bare."""
    shape = x.shape
    wx, wz = x + 30 * noise(shape, 60, 3, 3), z + 30 * noise(shape, 60, 4, 3)
    d, top = np.full(shape, -1e3), np.zeros(shape)
    for a, far, length, width, turn, high in MESAS:
        dx, dz = wx + np.sin(a) * far, wz + np.cos(a) * far
        u, v = dx * np.cos(turn) + dz * np.sin(turn), -dx * np.sin(turn) + dz * np.cos(turn)
        q = ((np.abs(u) / length) ** 3 + (np.abs(v) / width) ** 3) ** (1 / 3)
        near = (1 - q) * width
        top = np.where(near > d, high, top)
        d = np.maximum(d, near)
    top = nd.gaussian_filter(top, 4) * (1 + .22 * noise(shape, 50, 12, 2))
    # Water cuts gullies into the rim. They are narrow at the top and open below.
    d = d + 30 * (np.abs(noise(shape, 34, 6, 2)) - .24) + 15 * (np.abs(noise(shape, 13, 7, 2)) - .22) + 5 * (np.abs(noise(shape, 5, 8)) - .2)
    f = lambda a0, b0: step(a0, b0, d)
    rock = .46 * np.clip((d + 32) / 36, 0, 1) ** 1.25 + .29 * f(2, 8) + .04 * f(8, 19) + .17 * f(19, 24) + .04 * f(24, 70)
    return top * rock, f(-3, 6)


def wide(dunes):
    n, half = OUTER, (OUTER - 1) / 2 * WIDE
    axis = np.arange(n) * WIDE - half
    x, z = np.meshgrid(axis, axis + MIDDLE[1])
    rock, hard = mesas(x, z)
    rock = rain(rock, WIDE, 480000, SEED, step(1, 8, rock))
    loose = np.where(hard > .5, .03, 1.)
    rock = slide(rock / WIDE, np.tan(np.radians(36)), 30, loose, False) * WIDE
    steep = np.hypot(*np.gradient(rock, WIDE))
    bare = nd.gaussian_filter((steep > .70).astype(float), .8) * step(2, 6, rock)
    sand = nd.gaussian_filter(dunes, 1.6)  # The pile is rough, wind is not.
    sand = (sand - np.percentile(sand, 1)) * WIDE * .30  # Real dunes are ten times as long as high.
    r = np.hypot(x, z - 20)
    calm = step(35, 170, r)  # Near the gate the large dunes below take over.
    sand = sand * (.8 + .5 * noise(x.shape, 160, 21, 2)) * (1 - .9 * step(2, 12, rock)) * (.12 + .88 * calm)
    sand = steepen(sand, WIDE, 2.4)
    plain = (3.0 * noise(x.shape, 170, 22, 2) - .8) * step(60, 200, r)
    return plain * (1 - .6 * step(2, 12, rock)) + sand + rock, bare


# Large dunes: (pixel column, distance, height) along each crest in the first picture.
CRESTS = [
    [(150, 60, .4), (330, 49, 1.9), (480, 43, 2.3), (640, 37, 2.0), (880, 32, 1.6), (1100, 30, 1.5), (1400, 27, 1.3), (1672, 25, 1.1), (1900, 23, .3)],
    [(560, 64, .3), (760, 56, 1.5), (900, 51, 1.9), (1050, 49, 1.7), (1250, 47, .9), (1380, 46, .2)],
    [(1050, 41, .2), (1250, 38, 1.0), (1480, 36, 1.4), (1700, 35, 1.7), (1950, 35, .5)],
    [(-500, 88, .5), (-200, 82, 3.4), (80, 76, 3.8), (300, 72, 3.0), (520, 70, 1.4), (640, 70, .2)],
    [(-700, 52, .4), (-420, 48, 2.0), (-150, 43, 2.3), (60, 39, 1.2), (180, 37, .2)],
]


def crest(points, x, z, seed):
    way = np.array([[*seen(px, d), h] for px, d, h in points])
    way = way[np.argsort(way[:, 0])]
    row = x[0]
    # A smooth line through the points, with the small bends that wind leaves.
    at = nd.gaussian_filter1d(np.interp(row, way[:, 0], way[:, 1]), 3 / FINE)
    high = nd.gaussian_filter1d(np.interp(row, way[:, 0], way[:, 2], left=0, right=0), 2.5 / FINE)
    r = np.random.default_rng(seed)
    for wave, size in ((23, 1.1), (11, .5), (5, .12)):
        at = at + size * np.sin(row * 2 * np.pi / wave + r.random() * 7)
    back = (z - at) / np.maximum(12.5 * high, 1)
    rise = np.where(back < 0, np.maximum(1 + back, 0), 0)
    rise = rise * rise * (3 - 2 * rise) * .55 + rise * .45  # Steepest halfway, still rising at the brink.
    fall = high - (z - at) * REPOSE
    return np.where(z < at, high * rise, np.maximum(fall, 0))


# One long ramp of sand leans against each foundation: side, crest as (x, z, height), away from the
# gate and towards the camera, where the wind draws it out into a tail.
RAMPS = [
    (-1, [(29, 1, .2), (25, 4.8, 1.3), (20, 7.4, 1.9), (15, 10.3, 1.75), (10.5, 14.2, 1.1), (7, 19, .45), (4.5, 24, 0)]),
    (1, [(31, 2, .3), (27, 5.6, 1.5), (22, 8.2, 1.7), (17, 9.8, 1.35), (12.5, 12.2, .85), (9, 16, .4), (7, 20, 0)]),
]


def banks(x, z, h):
    """Sand that the wind has piled against the foundations. The crest is sharp: behind it the sand
    lies flat up to the wall, before it the slip face falls to the desert."""
    top = np.full_like(h, -99)
    low = nd.gaussian_filter(h, 8)
    for side, points in RAMPS:
        way = np.array(points)[::-1]
        a = side * x
        at = nd.gaussian_filter1d(np.interp(a[0], way[:, 0], way[:, 1]), 1.5 / FINE)
        high = np.interp(a[0], way[:, 0], way[:, 2], left=0, right=0)
        high = nd.gaussian_filter1d(high, 1.4 / FINE)
        at = at + .35 * np.sin(x[0] * 1.1 + side) + .18 * np.sin(x[0] * 2.3)
        # The crest runs at a slant, so distance across it is shorter than along z.
        slant = 1 / np.sqrt(1 + np.gradient(at, FINE) ** 2)
        d = (z - at) * slant
        rise = high * np.clip(1 + (z - at) / 13, 0, 1) ** .8
        top = np.maximum(top, low + np.where(d < 0, rise, high - d * REPOSE) - 99 * (high < .02))
    return top


def near(outer, dunes):
    n = INNER
    axis = (np.arange(n) - (n - 1) / 2) * FINE
    x, z = np.meshgrid(axis + MIDDLE[0], axis + MIDDLE[1])
    grid = (np.arange(n) - (n - 1) / 2) * FINE / WIDE + (OUTER - 1) / 2
    base = nd.map_coordinates(outer, np.meshgrid(grid, grid, indexing="ij"), order=3)
    border = np.maximum(np.abs(x - MIDDLE[0]), np.abs(z - MIDDLE[1]))
    inside = 1 - step(96, 122, border)
    # The floor of the basin, a hollow through the gate and drifts against its feet.
    h = base + .35 * noise(x.shape, 100, 31, 2)
    feet = np.exp(-(((x + 15) / 7) ** 2 + ((z - 4) / 8) ** 2)) + np.exp(-(((x - 17) / 7) ** 2 + ((z - 4) / 8) ** 2))
    h = h + .9 * feet + .6 * np.exp(-((x / 9) ** 2 + ((z + 9) / 7) ** 2)) - .5 * np.exp(-((x / 8) ** 2 + ((z - 2) / 9) ** 2))
    for i, points in enumerate(CRESTS):
        h = h + crest(points, x, z, i) * (1 - .25 * np.clip(h, 0, 1))
    # Dunes a third as large as those on the plain fill the space between.
    some = nd.map_coordinates(nd.gaussian_filter(dunes, 1.8), [z / .62 + 300, x / .62 + 480], order=3, mode="wrap") * .62 * .19
    r = np.hypot(x / 1.3, z + 6)
    h = h + (some - 1.0) * step(9, 40, r) * (.75 + .9 * noise(x.shape, 120, 33, 2)).clip(.1, 1.3)
    h = nd.gaussian_filter(h, 2)
    # The wind blows over the whole for a while. It joins the dunes, bends their crests and leaves
    # small dunes on their backs.
    low = h.min()
    blown = grow((h - low) / FINE + 3, WIND, 9, .22, .24)
    blown = nd.gaussian_filter(blown, 3.4) * FINE
    blown = steepen(blown, FINE, 2.3)
    blown = slide(blown / FINE, REPOSE, 60, None, False) * FINE
    blown = nd.gaussian_filter(blown, .4)
    blown += np.mean(h) - np.mean(blown)
    blown = np.maximum(blown, banks(x, z, blown))
    # The rover stands on an even back of a dune that falls gently towards the camera.
    even = np.exp(-(((x - 12.4) / 6.0) ** 2 + ((z - 56) / 5.0) ** 2) ** 2)
    middle = np.argmin((x[0] - 11.7) ** 2), np.argmin((z[:, 0] - 54.9) ** 2)
    flat = nd.gaussian_filter(blown, 14)[middle[1], middle[0]] + .25 - .045 * (z - 54.9) - .02 * (x - 11.7)
    blown += (flat - blown) * even
    blown = slide(blown / FINE, REPOSE, 40, None, False) * FINE
    return base * (1 - inside) + blown * inside, x, z


# What stands in the wind: x, z and size in metres. shaders/sand.slang knows the larger ones as well. props.py puts
# the things there on the ground as it is before the drifts, so that they sit in the sand.
STANDS = [(6.6, 61.2, 2.7), (-3.6, 57.6, 3.2), (-14, 44, 3.2), (30, 47, 2.2), (1.6, 29.4, 2.4), (19.5, 21, 1.7), (38, 34, 3.0), (-4.6, 47.5, 3.6),
          (26.5, 24, 2.6), (-31, 24, 3.6), (28.2, 43.4, 1.8), (20.2, 54.6, 1.2), (3.5, 13, 1.3), (14.6, 50.6, 1.5), (24, 30.5, 1.8)]


def drifts(h, x, z):
    """Sand settles in the still air behind a thing, in two low wings that meet in a tail, and in a bank
    before it. Between the bank and the thing the wind keeps a hollow."""
    for k, (a, b, size) in enumerate(STANDS):
        r = np.random.default_rng(300 + k)
        bow = r.uniform(-.25, .25)
        v = (z - b) / size
        u = (x - a) / size - .18 * v - bow * np.clip(v, 0, 9) ** 2 * .05
        length = r.uniform(4.2, 6)
        behind = np.clip(1 - v / length, 0, 1) ** 1.4 * step(-.9, .5, v)
        wide = .62 * np.clip(1 - .55 * v / length, .3, 1)
        wings = np.maximum(np.exp(-((np.abs(u) - .55 * np.clip(1 - v / 2.6, 0, 1)) / (wide * .6)) ** 2), .55 * np.exp(-(u / wide) ** 2))
        bank = .55 * np.exp(-((np.hypot(u, v * 1.1) - 1.55) / .42) ** 2) * step(.1, -.7, v)
        hollow = -.30 * np.exp(-((np.hypot(u, v) - 1.0) / .22) ** 2) * step(.5, -.6, v)
        h = h + .17 * size * (behind * wings + bank + hollow)
    # Low sand against the wheels of the rover.
    for along in (-1.17, 0, 1.17):
        for side in (-.78, .78):
            a, b = 11.7 - .530 * along + .848 * side, 54.4 + .848 * along + .530 * side
            h = h + .13 * np.exp(-((x - a - .06) ** 2 / .16 + (z - b - .22) ** 2 / .20))
    return slide(h / FINE, REPOSE, 12, None, False) * FINE


def slope(h, cell):
    gy, gx = np.gradient(h, cell)
    return np.hypot(gy, gx), gy


def openness(h, cell, reach=(1, 2, 4, 8, 16, 32)):
    """Share of the sky that a point sees, 0 to 1."""
    total = np.zeros_like(h)
    ways = [(0, 1), (1, 1), (1, 0), (1, -1), (0, -1), (-1, -1), (-1, 0), (-1, 1)]
    for dy, dx in ways:
        top = np.zeros_like(h)
        for r in reach:
            other = nd.shift(h, (dy * r, dx * r), order=0, mode="nearest")
            top = np.maximum(top, (other - h) / (cell * r * np.hypot(dy, dx)))
        total += 1 - top / np.sqrt(1 + top * top)
    return total / len(ways)


def weights(h, cell, bare):
    """Red bare rock, green slip face, blue the windy side of a crest, alpha open sky."""
    s, along = slope(h, cell)
    slip = step(.50, .60, nd.gaussian_filter(s, .7)) * (along < 0)
    soft = nd.gaussian_filter(h, 2.2 / cell)
    brink = step(.02, .22, (h - soft)) * (1 - slip)
    return np.dstack([bare, slip * (1 - bare), brink * (1 - bare), openness(h, cell)])


def pack(f, h, cell, corner, w):
    low, high = float(h.min()), float(h.max())
    scale = (high - low) / 65535
    codes = np.round((h - low) / scale).astype(np.uint16)
    f.write(struct.pack("<2I6f", h.shape[1], h.shape[0], cell, corner[0], low, corner[1], scale, 0))
    # Differences along a row are small numbers, which pack well.
    change = np.diff(codes.astype(np.int32), axis=1, prepend=0).astype(np.uint16)
    f.write((change >> 8).astype(np.uint8).tobytes() + (change & 255).astype(np.uint8).tobytes())
    # A mask needs no more than 32 steps and every second point.
    w = nd.gaussian_filter(np.clip(w, 0, 1), (.7, .7, 0))[::2, ::2]
    w = np.round(w * 31).astype(np.uint8) * 8
    for k in range(4):
        f.write(np.diff(w[:, :, k].astype(np.int16), axis=1, prepend=0).astype(np.uint8).tobytes())


if __name__ == "__main__":
    dunes = np.pad(np.load(sys.argv[1]).astype(float), (0, 1), mode="wrap")
    outer, bare = wide(dunes)
    inner, x, z = near(outer, dunes)
    if len(sys.argv) > 3:
        np.save(sys.argv[3] + "/outer.npy", outer)
        np.save(sys.argv[3] + "/inner.npy", inner)
    inner = drifts(inner, x, z)
    # Under the fine grid the wide one lies a little lower and is never seen.
    n = OUTER
    axis = (np.arange(n) - (n - 1) / 2) * WIDE
    a, b = np.meshgrid(axis, axis)
    under = 1 - step(116, 126, np.maximum(np.abs(a), np.abs(b)))
    with open(sys.argv[2], "wb") as f:
        f.write(b"LAND")
        half = (INNER - 1) / 2 * FINE
        pack(f, inner, FINE, (MIDDLE[0] - half, MIDDLE[1] - half), weights(inner, FINE, np.zeros_like(inner)))
        half = (OUTER - 1) / 2 * WIDE
        pack(f, outer - 1.2 * under, WIDE, (MIDDLE[0] - half, MIDDLE[1] - half), weights(outer, WIDE, bare))
    print("inner", inner.min(), inner.max(), "outer", outer.min(), outer.max())
