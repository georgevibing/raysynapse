# SPDX-License-Identifier: MIT
# Grows sand dunes the way wind does (Werner 1995): slabs of sand hop downwind, settle in the wind
# shadow of a crest and slide where the slope passes the angle of repose. The field repeats in
# both directions. The wind blows along the columns of the array, towards higher rows.
#   python dunes.py OUT.npy [steps]
import sys

import numpy as np

SIDE = 1024
REPOSE, SHADE = np.tan(np.radians(33)), np.tan(np.radians(15))
DEPTH, SLAB = 4.4, .32  # Mean depth of the sand and height of a slab, in cells.


def shadow(h):
    """True where a crest upwind hides the ground from the wind. Heights are in cells."""
    top = np.roll(h - SHADE, 1, 0)
    reach = 1
    while reach < 64:  # Doubles the distance looked back each time.
        top = np.maximum(top, np.roll(top, reach, 0) - SHADE * reach)
        reach *= 2
    return top > h + 1e-6


def slide(h, limit=REPOSE, rounds=6, free=None, wrap=True):
    """Moves sand downhill until no slope passes the limit. free, 0 to 1, marks where it may move."""
    def shift(a, dy, dx):
        b = np.roll(a, (dy, dx), (0, 1))
        if not wrap:  # Nothing crosses the border.
            if dy: b[0 if dy > 0 else -1] = a[0 if dy > 0 else -1]
            if dx: b[:, 0 if dx > 0 else -1] = a[:, 0 if dx > 0 else -1]
        return b
    for _ in range(rounds):
        most = 0
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (-1, -1), (1, -1), (-1, 1)):
            over = h - shift(h, -dy, -dx) - limit * np.hypot(dy, dx)
            give = np.where(over > 0, over * .22, 0)
            if free is not None:
                give *= free
            h = h - give + np.roll(give, (dy, dx), (0, 1))
            most = max(most, float(give.max()))
        if most < 2e-3:
            break
    return h


def grow(h, steps, seed=4, pick=.3, slab=SLAB, report=0):
    """Lets the wind blow over the heights h, which are in cells."""
    r = np.random.default_rng(seed)
    n, m = h.shape
    rows, cols = np.divmod(np.arange(h.size), m)
    h = h.astype(np.float32)
    for step in range(steps):
        dark = shadow(h)
        lift = np.flatnonzero((r.random(h.size) < pick) & ~dark.ravel() & (h.ravel() > slab))
        y, x = rows[lift], cols[lift]
        np.add.at(h, (y, x), -slab)
        drift = r.random(len(x)) < .16  # A little sideways spread keeps the crests curved.
        x = (x + drift * r.choice((-1, 1), len(x))) % m
        for _ in range(12):
            y = (y + 5) % n
            land = dark[y, x] | (r.random(len(y)) < np.where(h[y, x] > slab, .6, .35))
            np.add.at(h, (y[land], x[land]), slab)
            y, x = y[~land], x[~land]
            if not len(y):
                break
        np.add.at(h, (y, x), slab)
        h = slide(h, rounds=2)
        if report and step % report == 0:
            print(step, round(float(h.std()), 3), round(float(h.max()), 2), flush=True)
    return h


if __name__ == "__main__":
    start = DEPTH + .5 * np.random.default_rng(4).random((SIDE, SIDE))
    steps = int(sys.argv[2]) if len(sys.argv) > 2 else 700
    np.save(sys.argv[1], slide(grow(start, steps, report=100), rounds=60).astype(np.float32))
