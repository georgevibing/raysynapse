# SPDX-License-Identifier: MIT
"""The front of the glacier, icebergs, floes and pancake ice. Plain Python with numpy, scipy and Pillow.

    python ice.py SCAN_FOLDER OUT_FOLDER

Colours of the points: red = how open to the sky, green = how blue and dense, blue = snow, alpha = 1 when it floats,
below that the dirt in the glacier, 0 to 0.4.
The texture coordinates of a floating piece are the place of its middle on the water, so shaders/ice.slang can move it
as one body."""
import os
import sys
import numpy as np
from scipy import ndimage, sparse, spatial

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import Glb, cells, fbm, mix, noise, smooth, tau
from land import Land, scan


def spread(number, seed):
    """An even random value for each number of cells()."""
    x = np.sin(np.asarray(number, float) * 91.37 + seed * 17.13) * 43758.5453
    return x - np.floor(x)


def grid_mesh(p):
    rows, cols = p.shape[:2]
    i, j = np.meshgrid(np.arange(rows - 1), np.arange(cols - 1), indexing='ij')
    a, b, c, d = i * cols + j, i * cols + j + 1, (i + 1) * cols + j, (i + 1) * cols + j + 1
    # The shorter diagonal keeps sharp blocks sharp.
    q = p.reshape(-1, 3)
    one = np.linalg.norm(q[a] - q[d], axis=-1) < np.linalg.norm(q[b] - q[c], axis=-1)
    t1 = np.where(one[..., None], np.stack([a, c, d], -1), np.stack([a, c, b], -1))
    t2 = np.where(one[..., None], np.stack([a, d, b], -1), np.stack([b, c, d], -1))
    return np.concatenate([t1.reshape(-1, 3), t2.reshape(-1, 3)])


def normals_of(p, tri):
    f = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
    n = np.zeros_like(p)
    for k in range(3):
        np.add.at(n, tri[:, k], f)
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)


def front(columns=640, wall=44, back=26):
    """The cliff of ice: tall blocks that lean and stand at different depths, towers, fallen parts and caves."""
    az = np.radians(np.linspace(-34, 52, columns))
    v = np.concatenate([np.linspace(0, 1, wall), 1 + np.linspace(0, 1, back + 1)[1:] ** 1.35])
    V, A = np.meshgrid(v, az, indexing='ij')
    # The columns of the grid wander. Straight ones would show wherever a block stands before the next.
    A = A + (az[1] - az[0]) * (3.2 * noise(A * 322 * .16, V * 5.5, seed=51) + 1.3 * noise(A * 322 * .5, V * 15, seed=52)) * smooth(1.5, 1.05, V)
    base = Land.front(A)
    s, deg = A * 322, np.degrees(A)
    bay = lambda at, wide: np.exp(-((deg - at) / wide) ** 2)
    # Where the front has come down lately it stands lower and farther back, with a slope of blocks before it.
    fallen = np.clip(bay(-6.5, 2.6) + .75 * bay(13.5, 2.0) + .9 * bay(27, 2.4) + .5 * bay(-21, 1.6), 0, 1)

    def blocks(s, y):
        """Depth toward the eye, height of the block tops, and how close the next crack is, 0 to 1."""
        w = s + 3.0 * fbm(s * .045, y * .06, octaves=2, seed=1) + .16 * y
        out, tops, crack = 0, 0, 0
        for size, tall, deep, high, gap, seed in ((27., 90., 13., 15., 5.0, 1), (10.5, 30., 6.0, 8., 2.6, 2), (4.2, 9., 2.8, 3.6, 1.1, 3)):
            d1, d2, number = cells(w / size + seed * 7.3, y / tall + .13 * w / size, seed=seed)
            a, b, c = spread(number, seed), spread(number, seed + 5), spread(number, seed + 9)
            # Each block has a face of its own that turns a little to one side and leans.
            out = out + deep * (a - .5) + (b - .5) * deep * 1.1 * np.sin(w / size * tau * .5 + c * tau) * .5
            tops = tops + high * (c - .5)
            line = np.exp(-((d2 - d1) * size / (.12 * size + .25)) ** 2)
            out = out - gap * line * (.25 + .75 * smooth(4, 30, y))
            crack = np.maximum(crack, line * min(1, gap / 3))
        return out, tops, crack
    _, tops, _ = blocks(s, np.full_like(s, 34.))
    height = np.maximum(35 + tops + 7 * fbm(s * .013, 7, octaves=2, seed=6) - 17 * fallen, 9)
    height = ndimage.gaussian_filter1d(height, 1.6, axis=1)  # No spikes one column wide.
    y = np.where(V <= 1, -1.2 + (height + 1.2) * V, height)
    out, _, crack = blocks(s, y)
    # Caves where rivers leave the ice.
    cave = np.zeros_like(s)
    for at, wide, tall in ((-13.2, 9., 13.), (6.2, 6.5, 9.), (20.5, 11., 15.)):
        u = (s - np.radians(at) * 322) / (wide * (1 + .25 * noise(y * .3, at, seed=14)))
        cave = np.maximum(cave, smooth(1.05, .72, np.hypot(u, np.maximum(y, 0) / tall)))
    out = np.maximum(out, -8.5) - 9 * cave - 13 * fallen * smooth(2, 16, y)
    rough = .9 * fbm(s * .22, y * .20, octaves=4, seed=11, ridged=True) + 1.3 * fbm(s * .9, y * .7, octaves=2, seed=12)
    under = -2.6 * np.exp(-((y - .6) / 1.3) ** 2) - .035 * np.maximum(y - 6, 0)
    out = ndimage.gaussian_filter(out, (.8, 1.25)) + rough  # Every step takes a few columns.
    out = out * smooth(-1, 3, y) + under
    # Behind the edge lies snow: drifts, sagging bridges over crevasses and a few blocks, and it meets the field of the land.
    # Its shape knows nothing of the edge before it, otherwise the edge would be drawn out backwards into stripes.
    run = np.maximum(V - 1, 0) * 92
    rr = base + run
    gx, gz = rr * np.sin(A), -rr * np.cos(A)
    field = 36 + run * .055 + 5 * fbm(gx * .012, gz * .012, octaves=4, seed=5) + 1.5 * fbm(gx * .07, gz * .03, octaves=3, seed=9)
    warp = run + 7 * fbm(s * .03, run * .03, octaves=3, seed=21)
    d1, d2, number = cells(s / 19, warp / 8.5, seed=22)
    split = np.exp(-((d2 - d1) / .13) ** 2)
    low = ndimage.gaussian_filter1d(np.broadcast_to(fallen[:1], V.shape), 6, axis=1)
    sag = 15 * low * np.exp(-run / 30) + 4 * np.exp(-run / 14)
    top = field - sag + 2.6 * fbm(gx * .055, gz * .055, octaves=4, seed=23) + (spread(number, 3) - .5) * 3.0 * smooth(60, 30, run) - 4.5 * split * smooth(70, 40, run) + .5
    top = np.where(run > 78, top - (run - 78) * .6, top)
    ease = smooth(0, 1, run / (5 + 4 * noise(s * .11, 5, seed=24)))
    y = np.where(V > 1, mix(height, top, ease), y)
    r = base - np.where(V <= 1, out, out[wall - 1][None] * (1 - smooth(0, 14, run)) - run)
    p = np.stack([r * np.sin(A), y, -r * np.cos(A)], -1)
    tri = grid_mesh(p)
    q = p.reshape(-1, 3)
    n = normals_of(q, tri)
    toward = -q / np.linalg.norm(q, axis=1, keepdims=True) + [0, .6, 0]
    if (n * toward).sum() < 0:
        tri, n = tri[:, ::-1], -n
    # Open to the sky: how far the point stands out from its surroundings.
    here = np.where(V <= 1, out, top - field)
    open_ = np.clip(.66 + (here - ndimage.gaussian_filter(here, (5, 11))) * .10 + (here - ndimage.gaussian_filter(here, (2, 3))) * .22, .08, 1) * (1 - .85 * cave)
    dense = np.clip(.20 + .30 * fbm(s * .035, y * .05, octaves=4, seed=31) + .62 * crack + .55 * cave + .25 * smooth(7, 0, y) + .25 * fallen - .15 * smooth(22, 40, y), 0, 1)
    dense = np.where(V > 1, dense * .5, dense)
    nx = n[:, 1].reshape(V.shape)
    snow = np.where(V > 1, smooth(.30, .60, nx), smooth(.5, .85, nx) * smooth(-11, -2, y - height))
    # Bands of stones and dust that the glacier carries, bent by its flow.
    layer = y + 5 * np.sin(s * .021 + 1) + 3 * fbm(s * .03, y * .05, octaves=3, seed=41)
    dirt = np.exp(-((layer - 15) / .9) ** 2) + .7 * np.exp(-((layer - 18.6) / .5) ** 2) + .8 * np.exp(-((layer - 6.5) / 1.2) ** 2)
    dirt = np.clip(dirt * smooth(-.10, .30, fbm(s * .02, 3, octaves=3, seed=42)) + .5 * fallen * smooth(.0, .4, fbm(s * .3, y * .3, octaves=3, seed=43)), 0, 1) * (V <= 1)
    return q, tri, n, np.stack([open_, dense, snow, .4 * dirt], -1).reshape(-1, 4), np.zeros((len(q), 2))


def chunk(rng, size, tall, res=(34, 22), sides=13, keel=.55, melt=1.):
    """A piece of glacier ice: broken faces, softened by the water, undercut at the waterline."""
    # Points spread evenly over a ball, in no order. Rings that meet in a pole would show as a fan on the finished ice.
    count = int(res[0] * res[1] * .8)
    b, a = np.arcsin(1 - (2 * np.arange(count) + 1) / count), np.arange(count) * 2.39996323
    d = np.stack([np.cos(b) * np.cos(a), np.sin(b), np.cos(b) * np.sin(a)], -1) + rng.normal(size=(count, 3)) * .55 / np.sqrt(count)
    d /= np.linalg.norm(d, axis=1, keepdims=True)
    hull = spatial.ConvexHull(d)
    tri = hull.simplices.copy()
    turned = (np.cross(d[tri[:, 1]] - d[tri[:, 0]], d[tri[:, 2]] - d[tri[:, 0]]) * d[tri[:, 0]]).sum(1) < 0
    tri[turned] = tri[turned][:, ::-1]
    d = d[:, None]
    n = rng.normal(size=(sides, 3)) * [1, .85, 1]
    n /= np.linalg.norm(n, axis=1, keepdims=True)
    k = rng.uniform(.62, 1.1, sides)
    reach = np.maximum(d @ n.T, 1e-3) / k
    r = 1 / (reach ** 14).sum(-1) ** (1 / 14)  # A soft smallest distance to the faces.
    r = np.minimum(r, 1.35)
    o = rng.uniform(0, 90, 3)
    r = r * (1 + .30 * fbm(d[..., 0] * 1.7 + o[0], d[..., 1] * 1.7 + o[1], d[..., 2] * 1.7 + o[2], octaves=5, seed=3, ridged=True)
             + .20 * fbm(d[..., 0] * 5 + o[1], d[..., 1] * 5, d[..., 2] * 5 + o[0], octaves=4, seed=4))
    p = d * r[..., None] * np.array([size * .5, 1, size * .5 * rng.uniform(.62, 1)])
    p[..., 1] = np.where(p[..., 1] > 0, p[..., 1] * tall, p[..., 1] * tall * keel)
    top = noise(p[..., 0] / size * 5 + o[0], p[..., 2] / size * 5 + o[2], seed=6) + .6 * noise(p[..., 0] / size * 11 + o[0], p[..., 2] / size * 11, seed=7)
    p[..., 1] *= 1 + .30 * (np.round(np.clip(top, -1, 1) * 2.5) / 2.5 * .6 + top * .4) * (p[..., 1] > 0)  # Broken blocks on top.
    y = p[..., 1] / tall
    cut = 1 - .16 * melt * np.exp(-((y - .10) / .10) ** 2) + .10 * melt * np.exp(-((y + .10) / .12) ** 2)
    p[..., 0] *= cut
    p[..., 2] *= cut
    q = p.reshape(-1, 3)
    nn = normals_of(q, tri)
    nn = nn / np.maximum(np.linalg.norm(nn, axis=1, keepdims=True), 1e-9)
    if (nn * q).sum() < 0:
        tri, nn = tri[:, ::-1], -nn
    area = np.linalg.norm(np.cross(q[tri[:, 1]] - q[tri[:, 0]], q[tri[:, 2]] - q[tri[:, 0]]), axis=1)
    tri = tri[area > 1e-10]
    h = q[:, 1] / tall
    i, j = np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]]).T
    around = sparse.coo_matrix((np.ones(len(i) * 2), (np.r_[i, j], np.r_[j, i])), shape=(count, count)).tocsr()
    many, mean = np.maximum(np.asarray(around.sum(1)).ravel(), 1), r.ravel()
    for _ in range(4):
        mean = .4 * mean + .6 * (around @ mean) / many
    hollow = np.clip(.75 + 1.6 * (r.ravel() - mean), .2, 1)
    dense = np.clip(.55 - .55 * h + .5 * noise(q[:, 0] * 1.3 / size + o[0], h * 2, q[:, 2] * 1.3 / size + o[2], seed=5), .05, 1)
    snow = smooth(.35, .75, nn[:, 1]) * smooth(.15, .4, h)
    return q, tri, nn, np.stack([hollow, dense, snow, np.ones(len(q))], 1)


def pancake(rng, size, frost, m=44):
    """A thin floe of young ice: a grey, half clear plate whose edge has been crumbled and pushed up by its neighbours.
    frost is how much of it is white."""
    rings = np.array([0, .30, .55, .72, .82, .88, .93, .97, 1., .99, .96, .88])
    lift = np.array([.052, .050, .052, .050, .054, .070, .078, .066, .042, .012, -.05, -.10])
    a = np.linspace(0, tau, m, endpoint=False)
    o = rng.uniform(0, 90)
    k = int(rng.integers(5, 8))
    turn = np.sort(np.linspace(0, tau, k, endpoint=False) + rng.uniform(-.4, .4, k))
    reach = 1 / np.maximum((np.cos(a[:, None] - turn) / rng.uniform(.80, 1.02, k)).max(1), .7)  # Corners, worn by rubbing.
    edge = mix(reach, np.ones(m), .35) * (1 + .13 * fbm(np.cos(a) * 2.5 + o, np.sin(a) * 2.5, octaves=4, seed=8)) * np.sqrt(1 + .45 * np.cos(a + o) ** 2)
    R, A = np.meshgrid(rings, a, indexing='ij')
    x, z = R * np.cos(A) * edge * size / 2, R * np.sin(A) * edge * size / 2
    crumbs = np.clip(.5 + 1.1 * fbm(np.cos(A) * 4 + o, np.sin(A) * 4, R * 3, octaves=3, seed=4), 0, 1.3)
    ridge = np.exp(-((R - .92) / .055) ** 2)
    y = lift[:, None] - .024 * ridge * (1 - crumbs) + .035 * ridge * np.maximum(crumbs - .7, 0) + .016 * fbm(x * 4 + o, z * 4, octaves=3, seed=9) * (R < .97)
    q = np.stack([x, y, z], -1).reshape(-1, 3)
    i, j = np.meshgrid(np.arange(len(rings) - 1), np.arange(m), indexing='ij')
    b0, b1, b2, b3 = i * m + j, i * m + (j + 1) % m, (i + 1) * m + j, (i + 1) * m + (j + 1) % m
    tri = np.concatenate([np.stack([b0, b1, b2], -1).reshape(-1, 3), np.stack([b1, b3, b2], -1).reshape(-1, 3)])
    n = normals_of(q, tri)
    if n[:m * 3, 1].sum() < 0:
        tri, n = tri[:, ::-1], -n
    n[:m] = [0, 1, 0]
    blotch = fbm(q[:, 0] * 1.9 / size + o, q[:, 2] * 1.9 / size, octaves=4, seed=11)
    white = np.clip(frost + .55 * blotch + (.22 * ridge * crumbs).ravel(), 0, 1)
    colour = np.stack([np.ones(len(q)), np.full(len(q), .30), white, np.full(len(q), .75)], 1)
    colour[q[:, 1] < .01, 1:3] = [.5, 0]
    return q, tri, n, colour


def plate(rng, size, thick, tilt, m=44):
    """A broken piece of sea ice: a flat top with snow, sharp corners, layered sides. thick is what stands above the water."""
    o = rng.uniform(0, 90)
    a = np.linspace(0, tau, m, endpoint=False)
    k = int(rng.integers(5, 8))
    turn = np.sort(np.linspace(0, tau, k, endpoint=False) + rng.uniform(-.35, .35, k))
    reach = 1 / np.maximum((np.cos(a[:, None] - turn) / rng.uniform(.72, 1.05, k)).max(1), .6)
    edge = reach * (1 + .10 * fbm(np.cos(a) * 3 + o, np.sin(a) * 3, octaves=4, seed=8)) * np.sqrt(1 + .5 * np.cos(a + o) ** 2)
    rings = np.array([0, .3, .55, .75, .90, .975, 1., .985, 1.0, .955, .99, .90, .80])
    level = np.array([1, 1, 1, 1, 1, .97, .84, .62, .48, .22, .06, -.25, -.7])
    R, A = np.meshgrid(rings, a, indexing='ij')
    x, z = R * np.cos(A) * edge * size / 2, R * np.sin(A) * edge * size / 2
    drift = .16 * fbm(x * .9 + o, z * .5, octaves=4, seed=9) + .10 * noise(x * .5 + o, z * .5, seed=10)
    side = .06 * size * noise(A * 5 + o, level[:, None] * 5, seed=12) * ((rings[:, None] > .95) | (level[:, None] < .9))
    x, z = x + side * np.cos(A), z + side * np.sin(A)
    y = level[:, None] * thick + drift * (level[:, None] > .98) * smooth(1, .7, R)
    y = y + (x * np.cos(o) + z * np.sin(o)) * np.tan(np.radians(tilt))
    q = np.stack([x, y, z], -1).reshape(-1, 3)
    i, j = np.meshgrid(np.arange(len(rings) - 1), np.arange(m), indexing='ij')
    b0, b1, b2, b3 = i * m + j, i * m + (j + 1) % m, (i + 1) * m + j, (i + 1) * m + (j + 1) % m
    tri = np.concatenate([np.stack([b0, b1, b2], -1).reshape(-1, 3), np.stack([b1, b3, b2], -1).reshape(-1, 3)])
    n = normals_of(q, tri)
    if n[:m * 3, 1].sum() < 0:
        tri, n = tri[:, ::-1], -n
    n[:m] = n[:m].mean(0) / np.linalg.norm(n[:m].mean(0))
    flat, wet = np.repeat(level > .9, m), smooth(.20, .02, q[:, 1])
    dense = np.where(flat, .2, .42 + .35 * noise(q[:, 0] * 2 + o, q[:, 1] * 9, seed=13)) + .3 * wet
    snow = np.where(flat, .75 + .5 * noise(q[:, 0] * 1.1 + o, q[:, 2] * .6, seed=14), .12) * (1 - wet)
    return q, tri, n, np.stack([np.where(flat, 1, .75), np.clip(dense, 0, .85), np.clip(snow, 0, 1), np.ones(len(q))], 1)


# Chosen by eye for the first picture and for the leap. Blocks: x, z, width, height above the water.
BERGS = [(-1.3, -31.7, 2.5, .62), (14.4, -20.6, 3.8, 1.25), (10.0, -12.4, 2.9, 1.05), (20.4, -37.5, 3.1, .75), (-13, -51, 3., .8), (30, -70, 8.5, 3.0), (-17, -100, 8, 2.6),
         (54, -118, 15, 6.4), (24, -150, 10, 3.0), (80, -170, 18, 7.5), (-32, -186, 13, 4.4), (45, -222, 15, 5.0)]
# Plates: x, z, width, thickness, tilt in degrees.
PLATES = [(-7.4, -25.6, 3.1, .34, 4), (17.6, -28.6, 4.2, .42, 6), (12.4, -46, 5.6, .55, 5), (-9.5, -62, 6.4, .6, 3), (33, -52, 5.2, .5, 7), (-3.6, -13.6, 1.5, .20, 5), (2.2, -78, 7.5, .7, 4),
          (26, -96, 8, .8, 6), (-24, -128, 9, .9, 5), (17.2, -31.4, 2.0, .3, 9)]
# Pancakes in groups that rub against each other: x, z of the group, its reach, pieces, size of the largest.
CAKES = [(9.4, -21.5, 1.9, 7, 1.5), (-1.9, -20.8, 1.3, 5, 1.0), (4.2, -15.2, 1.1, 4, .95), (10.6, -34, 2.4, 8, 1.9), (-11.5, -37, 2.2, 6, 1.7), (3.8, -41, 2.4, 6, 1.9),
         (22, -60, 3.4, 8, 2.6), (-7, -82, 4, 8, 3.0), (7.4, -11.8, .7, 3, .7)]
# Wind and tide gather small ice into bands: points along each, then width and pieces.
BANDS = [([(-13, -27), (-9.6, -23), (-6.4, -18), (-4.4, -13.6), (-3.4, -9.6)], .75, 190), ([(21, -21), (16.5, -23.5), (13, -29), (12.5, -37), (15, -47)], 1.3, 190),
         ([(-30, -84), (-17, -74), (-4, -72), (9, -79), (21, -90), (38, -94)], 3.2, 210), ([(-40, -150), (-14, -136), (16, -128), (48, -141), (84, -138)], 6, 170),
         ([(8.6, -8.9), (10.8, -10.4), (13.4, -11.2), (17, -11.6)], .6, 70)]


def floes():
    rng = np.random.default_rng(8)
    parts = []

    def put(piece, x, z, turn):
        q, tri, n, c = piece
        w = np.array([[np.cos(turn), 0, np.sin(turn)], [0, 1, 0], [-np.sin(turn), 0, np.cos(turn)]])
        parts.append((q @ w.T + [x, 0, z], tri, n @ w.T, c, np.tile([x, z], (len(q), 1))))
    for x, z, size, tall in BERGS:
        put(chunk(rng, size, tall, (44, 26) if np.hypot(x, z) < 45 else (30, 18), sides=11 + int(rng.integers(0, 6))), x, z, rng.uniform(0, tau))
        for _ in range(8):  # Broken bits float beside it.
            a, d = rng.uniform(0, tau), size * rng.uniform(.58, .95)
            k = min(size, 7) * rng.uniform(.05, .20)
            put(chunk(rng, k, k * .34, (9, 6), 8), x + d * np.cos(a), z + d * np.sin(a) * .8, rng.uniform(0, tau))
    for x, z, size, thick, tilt in PLATES:
        put(plate(rng, size, thick, tilt), x, z, rng.uniform(0, tau))
    for x, z, wide, count, size in CAKES:
        done = []
        for _ in range(400):
            a, d = rng.uniform(0, tau), wide * rng.random() ** .6
            k = size * (1 if not done else rng.uniform(.35, .95))
            at = np.array([x + 1.5 * d * np.cos(a), z + d * np.sin(a)])
            if len(done) < count and all(np.hypot(*(at - b)) > .56 * (k + w) for b, w in done):
                done.append((at, k))
                put(pancake(rng, k, rng.uniform(.30, .62), 32 if np.hypot(x, z) < 30 else 16), *at, rng.uniform(0, tau))
    for line, wide, count in BANDS:
        line = np.array(line, float)
        k = np.linspace(0, len(line) - 1, 60)
        path = np.stack([np.interp(k, np.arange(len(line)), ndimage.gaussian_filter1d(line[:, i], .6, mode='nearest')) for i in (0, 1)], 1)
        done = 0
        while done < count:
            t = rng.uniform(0, 59)
            at = path[int(t)] + (path[min(int(t) + 1, 59)] - path[int(t)]) * (t % 1) + rng.normal(0, wide * .5, 2) * (1 + .5 * np.sin(t * .4))
            if fbm(at[0] * .9 / wide, at[1] * .9 / wide, octaves=2, seed=78) < rng.uniform(-.35, .10):
                continue
            size = wide * rng.uniform(.10, .26) * (1 + 1.6 * rng.random() ** 6)
            done += 1
            if rng.random() < .22:
                put(plate(rng, size * 1.9, size * .16, rng.uniform(0, 9), 16), *at, rng.uniform(0, tau)) if done % 3 == 0 else put(pancake(rng, size * 1.7, .6, 13), *at, rng.uniform(0, tau))
            else:
                put(chunk(rng, size, size * rng.uniform(.16, .36), (8, 5), 7), *at, rng.uniform(0, tau))
    # Far out near the ice they thicken into fields with leads between them.
    count = 0
    while count < 150:
        a, r = np.radians(rng.uniform(-28, 38)), rng.uniform(170, 302)
        x, z = r * np.sin(a), -r * np.cos(a)
        if fbm(x * .018 + 5, z * .035, octaves=2, seed=77) + .35 * smooth(230, 300, r) < rng.uniform(.0, .30):
            continue
        count += 1
        size = rng.uniform(1.5, 6.5)
        put(chunk(rng, size, size * rng.uniform(.10, .30), (9, 6), 9), x, z, rng.uniform(0, tau))
    # Blocks at the foot of the front, heaped where it has come down.
    for k in range(380):
        heap = [-6.5, 13.5, 27, -21][k % 4] if k % 5 < 3 else None
        deg = rng.normal(heap, 2.4) if heap is not None else rng.uniform(-30, 42)
        a = np.radians(deg)
        r = float(Land.front(a)) - (1 if heap is not None else 4) - abs(rng.normal(0, 9))
        size = rng.uniform(1.4, 4.5) * (1 + 1.6 * rng.random() ** 4)
        lift = max(0., 6 - (float(Land.front(a)) - r) * .5) * rng.random() if heap is not None else 0.
        q, tri, n, c = chunk(rng, size, size * rng.uniform(.3, .6), (7, 5), 7)
        put((q + [0, lift, 0], tri, n, c), r * np.sin(a), -r * np.cos(a), rng.uniform(0, tau))
    at, out = 0, [[], [], [], [], []]
    for q, tri, n, c, uv in parts:
        keep = tri[(q[tri][:, :, 1].max(1) > -.10)]  # What lies deeper is never seen.
        if not len(keep):
            continue
        used, index = np.unique(keep, return_inverse=True)
        for k, a in enumerate((q[used], index.reshape(-1, 3) + at, n[used], c[used], uv[used])):
            out[k].append(a)
        at += len(used)
    return [np.concatenate(a) for a in out]


if __name__ == '__main__':
    scans, out = sys.argv[1:3]
    os.makedirs(out, exist_ok=True)
    g = Glb()
    colour = scan(scans, 'Ice003', 'Color', 512)
    bump = np.dstack([scan(scans, 'Rock030', 'NormalDX', 512)[..., :2], scan(scans, 'Snow006', 'NormalDX', 512)[..., :2]])
    look = g.material('Ice', base=g.image(colour, quality=84), normal=g.image(bump, quality=90))
    for name, (p, tri, n, c, uv) in (('Front', front()), ('Floes', floes())):
        g.mesh(name, look, p, tri, n, uv, c)
        print(name, len(tri))
    g.save(os.path.join(out, 'ice.glb'))
