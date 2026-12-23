# SPDX-License-Identifier: MIT
"""The research station on its stilts, the boat at its pier and the wind turbine. Plain Python with numpy.

    python station.py SCAN_FOLDER OUT_FOLDER

In here x runs along the platform toward the water, y is up and z toward the camera, in metres. The deck is at y = 0."""
import os
import sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import Glb, fbm, noise, smooth, tau
from land import scan

STEEL, PAINT, WOOD, GLOW, SNOW, ICE = 'Steel', 'Paint', 'Wood', 'Glow', 'Snow', 'Icicle'
YELLOW, RED, WHITE, DARK, GREY, RUST, NAVY = (.78, .46, .055), (.50, .045, .025), (.74, .75, .74), (.060, .066, .074), (.30, .32, .34), (.22, .10, .055), (.035, .070, .13)


class Shop:
    """Collects parts by material. Each part brings points, normals, texture places in metres and a tint."""
    def __init__(self):
        self.parts = {}
        self.at = np.eye(4)

    def add(self, material, p, n, tri, uv, tint=(1, 1, 1)):
        a = self.at
        n = np.where(np.linalg.norm(n, axis=1, keepdims=True) < 1e-6, [0., 1, 0], n)  # Where a shape ends in a point or an edge.
        p, n = p @ a[:3, :3].T + a[:3, 3], n @ a[:3, :3].T
        self.parts.setdefault(material, []).append((p, n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9), np.asarray(tri), uv, np.broadcast_to(tint, (len(p), 3))))

    def frame(self, at=(0, 0, 0), turn=0., tilt=0., size=1.):
        c, s, e, f = np.cos(turn), np.sin(turn), np.cos(tilt), np.sin(tilt)
        m = np.eye(4)
        m[:3, :3] = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]]) @ np.array([[1, 0, 0], [0, e, -f], [0, f, e]]) * size
        m[:3, 3] = at
        shop = Shop()
        shop.parts, shop.at = self.parts, self.at @ m
        return shop

    # ---- Shapes ----
    def box(self, material, middle, size, tint=(1, 1, 1), edge=.02, scale=2., axis=None):
        """A box with cut edges. The cut is part of the smooth normals, so light catches it."""
        half = np.asarray(size, float) / 2
        e = min(edge, half.min() * .9)
        p, n, tri, uv = [], [], [], []
        for ax in range(3):
            for side in (1, -1):
                u, v = (ax + 1) % 3, (ax + 2) % 3
                k = len(p) * 0 + sum(len(q) for q in p)
                q = np.zeros((4, 3))
                q[:, ax] = side * half[ax]
                q[:, u] = np.array([-1, 1, 1, -1]) * (half[u] - e)
                q[:, v] = np.array([-1, -1, 1, 1]) * (half[v] - e)
                m = np.zeros((4, 3))
                m[:, ax] = side
                p.append(q), n.append(m)
                tri += [[k, k + 1, k + 2], [k, k + 2, k + 3]] if side > 0 else [[k, k + 2, k + 1], [k, k + 3, k + 2]]
                w = q + middle
                uv.append(np.stack([w[:, 0] + w[:, 2] if ax != 1 else w[:, 0], -w[:, 1] if ax != 1 else w[:, 2]], 1) / scale if axis != 'turn' else
                          np.stack([-w[:, 1] if ax != 1 else w[:, 2], w[:, 0] + w[:, 2] if ax != 1 else w[:, 0]], 1) / scale)
        p, n, uv = np.concatenate(p), np.concatenate(n), np.concatenate(uv)
        # Cut edges join the faces: twelve strips and eight corners, found by their places.
        corner = {}
        for i, (q, m) in enumerate(zip(p, n)):
            corner.setdefault(tuple(np.sign(q).astype(int)), []).append(i)
        def face(a, b, c):
            g = np.cross(p[b] - p[a], p[c] - p[a])
            tri.append([a, b, c] if g @ (p[a] + p[b] + p[c]) > 0 else [a, c, b])
        for ids in corner.values():
            face(*ids)
        for ax in range(3):
            for s1 in (1, -1):
                for s2 in (1, -1):
                    a, b = [0, 0, 0], [0, 0, 0]
                    u, v = (ax + 1) % 3, (ax + 2) % 3
                    a[ax], b[ax] = 1, -1
                    a[u] = b[u] = s1
                    a[v] = b[v] = s2
                    pick = lambda key, face_ax: next(i for i in corner[tuple(key)] if abs(n[i][face_ax]) > .5)
                    q = [pick(a, u), pick(a, v), pick(b, v), pick(b, u)]
                    face(q[0], q[1], q[2])
                    face(q[0], q[2], q[3])
        n = n + .0
        self.add(material, p + middle, n, tri, uv, tint)

    def tube(self, material, points, radius, tint=(1, 1, 1), sides=8, scale=1.5, caps=True):
        """A round bar along points. radius is a number or one for each point."""
        c = np.asarray(points, float)
        r = np.broadcast_to(np.asarray(radius, float), (len(c),))
        t = np.gradient(c, axis=0) if len(c) > 2 else np.repeat((c[-1] - c[0])[None], len(c), 0)
        t /= np.maximum(np.linalg.norm(t, axis=1, keepdims=True), 1e-9)
        side = np.cross(t, [0, 1, 0]) if abs(t[0][1]) < .9 else np.cross(t, [1, 0, 0])
        side /= np.maximum(np.linalg.norm(side, axis=1, keepdims=True), 1e-9)
        up = np.cross(side, t)
        a = np.linspace(0, tau, sides + 1)
        o = np.cos(a)[None, :, None] * side[:, None] + np.sin(a)[None, :, None] * up[:, None]
        p = c[:, None] + o * r[:, None, None]
        run = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))])
        uv = np.stack(np.broadcast_arrays(a[None] / tau * max(1, round(tau * r.mean() / scale)), run[:, None] / scale), -1)
        i, j = np.meshgrid(np.arange(len(c) - 1), np.arange(sides), indexing='ij')
        k = sides + 1
        q0, q1, q2, q3 = i * k + j, i * k + j + 1, (i + 1) * k + j, (i + 1) * k + j + 1
        tri = np.concatenate([np.stack([q0, q1, q2], -1).reshape(-1, 3), np.stack([q1, q3, q2], -1).reshape(-1, 3)])
        self.add(material, p.reshape(-1, 3), o.reshape(-1, 3), self.outward(p.reshape(-1, 3), o.reshape(-1, 3), tri), uv.reshape(-1, 2), tint)
        if caps:
            for end, s in ((0, -1), (len(c) - 1, 1)):
                if r[end] < .004:
                    continue
                q = np.concatenate([c[end][None], p[end][:-1]])
                m = np.repeat((t[end] * s)[None], len(q), 0)
                f = np.array([[0, 1 + e, 1 + (e + 1) % sides] for e in range(sides)])
                self.add(material, q, m, self.outward(q, m, f), (q[:, ::2] - c[end][::2]) / scale, tint)

    @staticmethod
    def outward(p, n, tri):
        g = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
        flip = (g * n[tri[:, 0]]).sum(1) < 0
        return np.where(flip[:, None], tri[:, ::-1], tri)

    def lathe(self, material, profile, middle=(0, 0, 0), tint=(1, 1, 1), sides=24, scale=1.5):
        """Turns points (radius, height) round the upright axis."""
        q = np.asarray(profile, float)
        a = np.linspace(0, tau, sides + 1)
        p = np.stack([q[:, None, 0] * np.cos(a), np.broadcast_to(q[:, None, 1], (len(q), len(a))), q[:, None, 0] * np.sin(a)], -1)
        d = np.gradient(q, axis=0)
        n = np.stack([d[:, None, 1] * np.cos(a), np.broadcast_to(-d[:, None, 0], (len(q), len(a))), d[:, None, 1] * np.sin(a)], -1)
        i, j = np.meshgrid(np.arange(len(q) - 1), np.arange(sides), indexing='ij')
        k = sides + 1
        q0, q1, q2, q3 = i * k + j, i * k + j + 1, (i + 1) * k + j, (i + 1) * k + j + 1
        tri = np.concatenate([np.stack([q0, q1, q2], -1).reshape(-1, 3), np.stack([q1, q3, q2], -1).reshape(-1, 3)])
        run = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))])
        uv = np.stack(np.broadcast_arrays(a[None] / tau * max(1, round(tau * q[:, 0].max() / scale)), run[:, None] / scale), -1)
        p, n = p.reshape(-1, 3), n.reshape(-1, 3)
        self.add(material, p + middle, n, self.outward(p, n, tri), uv.reshape(-1, 2), tint)

    def snow(self, middle, size, seed=0, thick=.16):
        """A soft layer of snow on something flat, thin and uneven at its edges."""
        w, d = size
        nx, nz = max(6, int(w / .45)), max(5, int(d / .45))
        x, z = np.meshgrid(np.linspace(-1, 1, nx), np.linspace(-1, 1, nz), indexing='ij')
        edge = np.minimum(1 - np.abs(x), (1 - np.abs(z)) * d / w) * w / 2
        rough = fbm(x * w * .45 + seed * 9, z * d * .45, octaves=4, seed=seed)
        h = thick * smooth(0, .32, edge) * (1 + .9 * rough) - .03 * (edge <= 0)
        over = 1 + .05 * noise(x * w * .8, z * d * .8, seed=seed + 1) * (edge < .3)
        p = np.stack([x * w / 2 * over, h, z * d / 2 * over], -1)
        gx, gz = np.gradient(h, axis=0) / (w / (nx - 1)), np.gradient(h, axis=1) / (d / (nz - 1))
        n = np.stack([-gx, np.ones_like(h), -gz], -1)
        i, j = np.meshgrid(np.arange(nx - 1), np.arange(nz - 1), indexing='ij')
        q0, q1, q2, q3 = i * nz + j, i * nz + j + 1, (i + 1) * nz + j, (i + 1) * nz + j + 1
        tri = np.concatenate([np.stack([q0, q1, q2], -1).reshape(-1, 3), np.stack([q1, q3, q2], -1).reshape(-1, 3)])
        p, n = p.reshape(-1, 3), n.reshape(-1, 3)
        self.add(SNOW, p + middle, n, self.outward(p, n, tri), (p[:, ::2] + np.asarray(middle)[::2]) / 2, (.80, .86, .93))

    def icicles(self, a, b, seed, share=.7, longest=.75):
        """Icicles along an edge from a to b."""
        rng = np.random.default_rng(seed)
        a, b = np.asarray(a, float), np.asarray(b, float)
        count = int(np.linalg.norm(b - a) / .16)
        for k in range(count):
            t = (k + rng.random()) / count
            long = longest * rng.random() ** 2.2 * (.35 + .65 * (noise(t * 7, seed, seed=5) > -.15))
            if rng.random() > share or long < .05:
                continue
            p, r = a + (b - a) * t, .010 + .030 * long
            bend = rng.normal(0, .012, 2)
            self.tube(ICE, [p, p + [bend[0], -long * .45, bend[1]], p + [bend[0], -long, bend[1]]], [r, r * .62, .002], sides=5, caps=False)

    def lamp(self, at, size=.11, colour=(1., .60, .25)):
        """A caged bulb under a small shade."""
        at = np.asarray(at, float)
        self.lathe(GLOW, [(0, -size), (size * .7, -size * .8), (size, 0), (size * .7, size * .7), (0, size * .9)], at, colour, 10)
        self.lathe(PAINT, [(size * .3, size * 1.9), (size * .5, size * 1.4), (size * 2.1, size * .7), (size * 2.0, size * .6)], at, DARK, 12)

    def rail(self, points, tint=YELLOW, height=1.08, toe=True):
        """Railing with posts, two bars and a toe board."""
        c = np.asarray(points, float)
        for a, b in zip(c, c[1:]):
            long = np.linalg.norm(b - a)
            for t in np.linspace(0, 1, max(2, int(round(long / 1.5)) + 1)):
                p = a + (b - a) * t
                self.tube(PAINT, [p, p + [0, height, 0]], .026, tint, 6)
            for h in (height, height * .55):
                self.tube(PAINT, [a + [0, h, 0], b + [0, h, 0]], .024 if h < height else .030, tint, 6)
            if toe:
                m, d = (a + b) / 2 + [0, .08, 0], b - a
                self.frame(m, np.arctan2(-d[2], d[0])).box(PAINT, (0, 0, 0), (long, .13, .02), tint, .004)


def window(shop, x, y, wide, tall, seed, lit=1.):
    """A deep window in a wall that looks toward +z, with a small warm room behind the glass."""
    rng = np.random.default_rng(seed)
    f = .07
    for sx in (-1, 1):
        shop.box(PAINT, (x + sx * (wide / 2 + f / 2), y, .03), (f, tall + 2 * f, .16), DARK, .012)
    for sy in (-1, 1):
        shop.box(PAINT, (x, y + sy * (tall / 2 + f / 2), .03), (wide, f, .16), DARK, .012)
    shop.box(PAINT, (x, y - tall / 2 - f - .02, .10), (wide + .22, .045, .18), DARK, .01)
    if wide > 1:
        shop.box(PAINT, (x, y, .0), (.045, tall, .07), DARK, .008)
    warm = np.array([1., .56, .22]) * lit
    # The room: walls that glow with lamp light, darker toward the floor, with furniture in front.
    d = 1.1
    p = np.array([[-1, -1, -d], [1, -1, -d], [1, 1, -d], [-1, 1, -d], [-1, -1, 0], [-1, 1, 0], [1, -1, 0], [1, 1, 0]], float) * [wide / 2, tall / 2, 1] + [x, y, -.03]
    for ids, n, k in (((0, 1, 2, 3), (0, 0, 1), .62), ((4, 0, 3, 5), (1, 0, 0), .42), ((1, 6, 7, 2), (-1, 0, 0), .42), ((3, 2, 7, 5), (0, -1, 0), .95), ((4, 6, 1, 0), (0, 1, 0), .16)):
        q = p[list(ids)]
        m = np.repeat(np.array(n, float)[None], 4, 0)
        t = shop.outward(q, m, np.array([[0, 1, 2], [0, 2, 3]]))
        shade = np.array([.55, .55, 1.1, 1.1])[:, None] if k in (.62, .42) else np.ones((4, 1))
        shop.add(GLOW, q, m, t, np.zeros((4, 2)), np.clip(warm * k * shade, 0, 1))
    shop.lathe(GLOW, [(0, -.05), (.07, -.03), (.09, .03), (0, .09)], (x + rng.uniform(-.3, .3) * wide, y + tall * .28, -.55), np.clip(warm * [1, 1.25, 1.7], 0, 1), 10)
    for _ in range(3):  # Shelves, screens and chairs as dark shapes.
        w, h = rng.uniform(.18, .45) * wide, rng.uniform(.2, .55) * tall
        shop.box(GLOW, (x + rng.uniform(-.35, .35) * wide, y - tall / 2 + h / 2, -rng.uniform(.4, .95)), (w, h, .10), warm * rng.uniform(.05, .16), .01)


def door(shop, x, y0):
    shop.box(PAINT, (x, y0 + 1.05, .02), (.98, 2.14, .10), DARK, .02)
    shop.box(PAINT, (x, y0 + 1.03, .06), (.82, 1.98, .06), RED, .03)
    shop.box(GLOW, (x, y0 + 1.52, .095), (.30, .42, .012), (.80, .44, .17), .01)
    shop.tube(PAINT, [(x + .30, y0 + 1.0, .10), (x + .30, y0 + 1.0, .16), (x + .18, y0 + 1.0, .16)], .014, GREY, 6)
    shop.box(STEEL, (x, y0 + 2.30, .32), (1.4, .06, .66), GREY, .015)
    shop.lamp((x + .72, y0 + 2.12, .16), .085)


def module(shop, x0, x1, z0, z1, tall, tint, windows, doors, seed):
    """A housing module: ribbed walls, corner posts, a skirt, a low roof with snow and ice."""
    w, d, mx, mz = x1 - x0, z1 - z0, (x0 + x1) / 2, (z0 + z1) / 2
    lift = .42
    y = lift + tall / 2
    # The front wall is cut into panels round the windows, so the rooms behind them are real.
    holes = sorted([(x - ww / 2, x + ww / 2, wy - wt / 2, wy + wt / 2) for x, wy, ww, wt in windows])
    edges = [x0]
    for a, b, *_ in holes:
        edges += [a, b]
    edges.append(x1)
    for k in range(0, len(edges), 2):
        a, b = edges[k], edges[k + 1]
        if b - a > .01:
            shop.box(STEEL, ((a + b) / 2, y, z1 - .05), (b - a, tall, .10), tint, .008, 1.6)
    for a, b, lo, hi in holes:
        shop.box(STEEL, ((a + b) / 2, (lift + lo) / 2, z1 - .05), (b - a, lo - lift, .10), tint, .008, 1.6)
        shop.box(STEEL, ((a + b) / 2, (hi + lift + tall) / 2, z1 - .05), (b - a, lift + tall - hi, .10), tint, .008, 1.6)
    for x in (x0 + .05, x1 - .05):
        shop.box(STEEL, (x, y, mz), (.10, tall, d - .2), tint, .008, 1.6)
    shop.box(STEEL, (mx, y, z0 + .05), (w, tall, .10), tint, .008, 1.6)
    for x in np.arange(x0, x1 + .1, w / max(1, round(w / 3))):  # Seams between panels.
        shop.box(PAINT, (np.clip(x, x0 + .05, x1 - .05), y, z1 + .015), (.11, tall + .06, .06), DARK, .012)
    for x in (x0, x1):
        for z in (z0, z1):
            shop.box(PAINT, (x, y, z), (.17, tall + .10, .17), DARK, .02)
    shop.box(PAINT, (mx, lift - .06, mz), (w + .16, .18, d + .16), DARK, .02)
    shop.box(PAINT, (mx, lift + tall + .05, mz), (w + .42, .13, d + .42), DARK, .025)
    shop.box(STEEL, (mx, lift + tall + .16, mz), (w + .2, .10, d + .2), GREY, .02, 1.6, 'turn')
    shop.snow((mx, lift + tall + .20, mz), (w + .30, d + .30), seed, .26)
    shop.icicles((x0 - .18, lift + tall, z1 + .2), (x1 + .18, lift + tall, z1 + .2), seed + 1, .75, .55)
    shop.icicles((x1 + .2, lift + tall, z0), (x1 + .2, lift + tall, z1 + .2), seed + 2, .7, .5)
    for k in range(int(w / 2.2)):  # Feet.
        x = x0 + .8 + k * 2.2
        for z in (z0 + .3, z1 - .3):
            shop.box(PAINT, (x, lift / 2 - .08, z), (.16, lift - .1, .16), DARK, .015)
    front = shop.frame((0, 0, z1))
    for k, (x, wy, ww, wt) in enumerate(windows):
        window(front, x, wy, ww, wt, seed * 13 + k, .8 + .2 * ((seed + k) % 2))
    for x in doors:
        door(front, x, lift - .02)
    shop.tube(PAINT, [(x0 + .4, lift + .25, z1 + .06), (x1 - .4, lift + .25, z1 + .06)], .025, GREY, 6)
    # Vents, a flue and boxes for cables.
    rng = np.random.default_rng(seed)
    for _ in range(int(w / 3)):
        x = rng.uniform(x0 + .7, x1 - .7)
        shop.lathe(STEEL, [(.09, 0), (.09, .45), (.17, .47), (.17, .56), (.02, .64)], (x, lift + tall + .18, rng.uniform(z0 + .6, z1 - .8)), GREY, 12)
    shop.box(PAINT, (x0 + .55, lift + 1.2, z1 + .10), (.42, .60, .20), GREY, .02)


def stilts(shop, x0, x1, z0, z1, ground):
    """Timber and steel legs down to the rock and the sea bed, with braces."""
    xs, zs = np.linspace(x0 + .5, x1 - .5, 8), np.linspace(z0 + .4, z1 - .4, 3)
    for z in zs:
        for a, b in zip(xs, xs[1:]):
            shop.box(PAINT, ((a + b) / 2, -.50, z), (b - a, .34, .20), DARK, .02)
    for x in xs:
        shop.box(PAINT, (x, -.24, (z0 + z1) / 2), (.20, .22, z1 - z0), DARK, .02)
        feet = [ground(x, z) for z in zs]
        for z, low in zip(zs, feet):
            shop.tube(WOOD, [(x, -.6, z), (x, low * .5, z), (x, low - .6, z)], [.17, .18, .19], (.42, .36, .32), 10, 1.2)
            shop.lathe(PAINT, [(.24, -.9), (.24, -.62), (.20, -.60)], (x, 0, z), DARK, 10)
            if low < -4.4:  # Ice collects where the tide wets the leg.
                shop.lathe(SNOW, [(.19, .55), (.27, .30), (.33, .05), (.25, -.3)], (x, -5.3, z), (.55, .74, .82), 10)
        for (za, la), (zb, lb) in zip(zip(zs, feet), zip(zs[1:], feet[1:])):
            shop.tube(PAINT, [(x, -.7, za), (x, max(lb + .5, -4.6), zb)], .055, RUST, 6)
            shop.tube(PAINT, [(x, -.7, zb), (x, max(la + .5, -4.6), za)], .055, RUST, 6)
    for z in (zs[0], zs[-1]):
        for a, b in zip(xs, xs[1:]):
            la, lb = ground(a, z), ground(b, z)
            shop.tube(PAINT, [(a, -.7, z), (b, max(lb + .5, -4.6), z)], .055, RUST, 6)
            shop.tube(PAINT, [(b, -.7, z), (a, max(la + .5, -4.6), z)], .055, RUST, 6)


def tower(shop, x, z, base, top, wide):
    """A lattice tower with a red lamp."""
    corners = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    levels = np.linspace(0, 1, 7)
    at = lambda k, t: np.array([x + corners[k][0] * wide * (1 - .55 * t), base + (top - base) * t, z + corners[k][1] * wide * (1 - .55 * t)])
    for k in range(4):
        shop.tube(PAINT, [at(k, 0), at(k, 1)], .055, DARK, 6)
        for a, b in zip(levels, levels[1:]):
            shop.tube(PAINT, [at(k, a), at((k + 1) % 4, b)], .028, DARK, 5)
            shop.tube(PAINT, [at((k + 1) % 4, a), at(k, b)], .028, DARK, 5)
            shop.tube(PAINT, [at(k, b), at((k + 1) % 4, b)], .030, DARK, 5)
    shop.box(PAINT, (x, top + .05, z), (wide * 1.5, .08, wide * 1.5), DARK, .02)
    r = wide * .70
    shop.rail([(x - r, top + .08, z + r), (x + r, top + .08, z + r), (x + r, top + .08, z - r), (x - r, top + .08, z - r), (x - r, top + .08, z + r)], DARK, .7, False)
    shop.lathe(PAINT, [(.20, 0), (.20, .30), (.26, .32), (.26, .38)], (x, top + .08, z), DARK, 12)
    shop.lathe(GLOW, [(.20, 0), (.24, .10), (.24, .30), (.14, .44), (0, .48)], (x, top + .46, z), (1., .02, .015), 16)


def turbine(shop):
    """Three blades and the hub, as an object of its own that turns round z."""
    for k in range(3):
        a = tau * k / 3
        way, side = np.array([np.sin(a), np.cos(a), 0]), np.array([np.cos(a), -np.sin(a), 0])
        rows, t = [], np.concatenate([np.linspace(0, .2, 4), np.linspace(.3, 1, 9)])
        for u in t:
            chord = np.interp(u, [0, .08, .22, 1], [.16, .17, .42, .10])
            twist = np.interp(u, [0, .2, 1], [.5, .35, .03])
            thick = np.interp(u, [0, .08, .22, 1], [.16, .15, .075, .012])
            c = np.linspace(0, tau, 15)
            q = np.stack([np.cos(c) * chord / 2 - chord * .12 * (u > .1), np.sin(c) * thick / 2 * (1 + .5 * np.cos(c) * (u > .1))], 1)
            q = q @ np.array([[np.cos(twist), np.sin(twist)], [-np.sin(twist), np.cos(twist)]])
            rows.append(way * (.22 + u * 3.6) + q[:, :1] * side + q[:, 1:] * [0, 0, 1])
        p = np.stack(rows)
        o = p - p.mean(1, keepdims=True)
        n = np.cross(np.gradient(p, axis=1), np.gradient(p, axis=0))
        n = np.where((n * o).sum(-1, keepdims=True) < 0, -n, n)
        i, j = np.meshgrid(np.arange(len(t) - 1), np.arange(14), indexing='ij')
        q0, q1, q2, q3 = i * 15 + j, i * 15 + j + 1, (i + 1) * 15 + j, (i + 1) * 15 + j + 1
        tri = np.concatenate([np.stack([q0, q1, q2], -1).reshape(-1, 3), np.stack([q1, q3, q2], -1).reshape(-1, 3)])
        red = np.where(np.repeat(t, 15)[:, None] > .82, np.array(RED), np.array(WHITE))
        p, n = p.reshape(-1, 3), n.reshape(-1, 3)
        shop.add(PAINT, p, n, shop.outward(p, n, tri), p[:, :2] / 2, red)
    nose = shop.frame((0, 0, 0), 0, np.pi / 2)
    nose.lathe(PAINT, [(0, .42), (.14, .36), (.24, .18), (.26, -.05), (.24, -.16)], (0, 0, 0), RED, 18)


def boat(shop):
    """A work boat of 10 m with a cabin. x is forward, the waterline is y = 0."""
    s, k = np.linspace(0, 1, 25), np.linspace(0, 1, 13)
    S, K = np.meshgrid(s, k, indexing='ij')
    beam = 1.55 * np.minimum(1, 1.12 * (1 - np.clip((S - .45) / .56, 0, 1) ** 2.3)) * (.90 + .10 * smooth(0, .15, S))
    sheer = 1.05 + .62 * np.clip((S - .35) / .65, 0, 1) ** 2 + .06 * (1 - S) ** 2
    keel = -.62 + .55 * np.clip((S - .80) / .20, 0, 1) ** 2
    y = keel + (sheer - keel) * K
    z = beam * np.clip(K * 1.02, 0, 1) ** (.42 + .35 * S)
    x = -5 + 10 * S + .55 * K * smooth(.7, 1, S)
    for side in (1, -1):
        p = np.stack([x, y, z * side], -1)
        n = np.cross(np.gradient(p, axis=0), np.gradient(p, axis=1)) * -side
        n = np.where((n * [0, 0, side]).sum(-1, keepdims=True) < 0, -n, n)
        i, j = np.meshgrid(np.arange(24), np.arange(12), indexing='ij')
        q0, q1, q2, q3 = i * 13 + j, i * 13 + j + 1, (i + 1) * 13 + j, (i + 1) * 13 + j + 1
        tri = np.concatenate([np.stack([q0, q1, q2], -1).reshape(-1, 3), np.stack([q1, q3, q2], -1).reshape(-1, 3)])
        tint = np.where((K > .80)[..., None], np.array(WHITE), np.where((K > .47)[..., None], np.array([.52, .10, .03]), np.array([.05, .055, .06])))
        p, n = p.reshape(-1, 3), n.reshape(-1, 3)
        shop.add(PAINT, p, n, shop.outward(p, n, tri), np.stack([p[:, 0], p[:, 1]], 1) / 2, tint.reshape(-1, 3))
        edge = np.stack([x[:, -1], y[:, -1] + .02, z[:, -1] * side], 1)
        shop.tube(PAINT, edge, .055, DARK, 8)
        shop.tube(PAINT, edge + [0, -.34, .03 * side], .04, DARK, 6)
        for e in edge[2:22:4]:  # Tyres as fenders.
            m = shop.frame(e + [0, -.45, .10 * side])
            a = np.linspace(0, tau, 17)
            m.tube(PAINT, np.stack([np.cos(a) * .24, np.sin(a) * .24, 0 * a], 1), .085, (.018, .018, .02), 7, caps=False)
        top = edge[12:] + [0, 0, -.10 * side]
        shop.tube(PAINT, top + [0, .62, 0], .020, GREY, 6)
        for e in top[::3]:
            shop.tube(PAINT, [e, e + [0, .62, 0]], .018, GREY, 6)
    # Deck, transom and cabin.
    p = np.concatenate([np.stack([x[:, 9], y[:, 9], z[:, 9] * side], 1) for side in (1, -1)])
    n = np.repeat([[0., 1, 0]], len(p), 0)
    i = np.arange(24)
    tri = np.concatenate([np.stack([i, i + 1, i + 25], 1), np.stack([i + 1, i + 26, i + 25], 1)])
    shop.add(WOOD, p, n, shop.outward(p, n, tri), p[:, ::2] / 1.6, (.55, .52, .50))
    shop.box(PAINT, (-4.98, .35, 0), (.08, 1.4, 2.75), WHITE, .02)
    cab = shop.frame((-.6, .62, 0))
    cab.box(PAINT, (0, .42, 0), (3.5, .85, 2.1), WHITE, .05)
    for zz in (1, -1):
        for xx in (-1.62, -.55, .55, 1.55):
            cab.box(PAINT, (xx, 1.22, zz * .98), (.12, .80, .08), WHITE, .02)
    for xx in (-1.66, 1.62):
        for zz in (-.95, 0, .95):
            cab.box(PAINT, (xx, 1.22, zz), (.08, .80, .10), WHITE, .02)
    cab.box(GLOW, (0, 1.20, 0), (2.9, .66, 1.55), (.34, .17, .06), .02)
    cab.box(PAINT, (.05, 1.68, 0), (3.9, .11, 2.4), WHITE, .04)
    cab.snow((.0, 1.73, 0), (3.6, 2.2), 91, .12)
    cab.icicles((-1.8, 1.62, 1.2), (1.9, 1.62, 1.2), 92, .6, .28)
    cab.tube(PAINT, [(-.6, 1.7, 0), (-.6, 3.7, 0)], [.05, .03], GREY, 8)
    cab.tube(PAINT, [(-.6, 3.1, -.7), (-.6, 3.1, .7)], .025, GREY, 6)
    cab.box(PAINT, (-.6, 3.34, 0), (.12, .10, 1.1), WHITE, .03)
    cab.lamp((-.6, 3.8, 0), .07, (1., .82, .55))
    cab.lamp((1.95, 1.5, .8), .07)
    shop.box(WOOD, (-3.5, .78, .3), (1.1, .5, 1.2), (.6, .55, .5), .03)
    shop.lathe(PAINT, [(.0, .62), (.27, .60), (.29, .3), (.27, 0)], (-2.7, .52, -.75), RED, 14)
    shop.box(PAINT, (3.2, 1.05, 0), (.7, .35, .5), GREY, .04)


def station(ground):
    shop = Shop()
    x0, x1, z0, z1 = -14.5, 14.5, -5.2, 5.2
    # Deck of planks on beams, with a snowy edge.
    for k, z in enumerate(np.arange(z0 + .15, z1, .30)):
        shop.box(WOOD, ((x0 + x1) / 2, -.07, z), (x1 - x0, .09, .27), np.array([.62, .57, .52]) * (.8 + .4 * ((k * 7) % 5) / 5), .012, 1.8)
    shop.box(PAINT, (0, -.22, z1 + .03), (x1 - x0 + .1, .32, .08), DARK, .015)
    shop.box(PAINT, (0, -.22, z0 - .03), (x1 - x0 + .1, .32, .08), DARK, .015)
    for x in (x0 - .03, x1 + .03):
        shop.box(PAINT, (x, -.22, 0), (.08, .32, z1 - z0), DARK, .015)
    shop.icicles((x0, -.38, z1 + .07), (x1, -.38, z1 + .07), 1, .8, 1.15)
    shop.icicles((x1 + .07, -.38, z1), (x1 + .07, -.38, z0), 2, .75, .9)
    stilts(shop, x0, x1, z0, z1, ground)
    module(shop, -13.4, -5.6, -4.3, .6, 2.75, (.60, .52, .44), [(-11.6, 1.95, 1.5, 1.05), (-8.9, 1.95, 1.5, 1.05)], [-6.7], 3)
    module(shop, -4.6, 9.2, -4.4, -.2, 2.95, (.66, .68, .70), [(-3.0, 2.0, 1.5, 1.05), (-1.0, 2.0, 1.5, 1.05), (3.4, 2.0, 1.7, 1.05), (5.6, 2.0, 1.7, 1.05), (7.8, 2.0, 1.5, 1.05)], [1.2], 5)
    module(shop, -4.0, 1.2, -4.2, -.9, 2.1, (.50, .36, .26), [], [], 9) if False else None
    shop.box(STEEL, (-5.1, 1.7, -2.2), (1.0, 2.3, 1.7), GREY, .03, 1.6)  # Passage between the houses.
    upper = shop.frame((-1.6, 3.55, -2.4))  # A lookout on the roof.
    module(upper, -2.4, 2.4, -1.5, 1.3, 2.0, (.52, .36, .27), [(-1.2, 1.55, 1.3, .8), (1.0, 1.55, 1.5, .8)], [], 7)
    tower(shop, -6.6, -2.6, 3.4, 9.0, .85)
    # Radome on a ring.
    shop.lathe(PAINT, [(1.0, 0), (1.0, .5), (.85, .55)], (6.6, 3.6, -2.3), GREY, 24)
    a = np.linspace(-1.05, np.pi / 2, 22)
    shop.lathe(PAINT, np.stack([np.cos(a) * 1.35, np.sin(a) * 1.35], 1), (6.6, 5.25, -2.3), (.80, .82, .83), 36)
    for k in range(10):
        b = np.linspace(-.9, 1.5, 15)
        shop.tube(PAINT, np.stack([np.cos(b) * 1.355 * np.cos(tau * k / 10) + 6.6, np.sin(b) * 1.355 + 5.25, np.cos(b) * 1.355 * np.sin(tau * k / 10) - 2.3], 1), .012, (.62, .64, .66), 5, caps=False)
    # Masts with antennas and stays.
    for x, z, h in ((-3.9, -3.9, 12.6), (3.0, -4.4, 8.4)):
        shop.tube(PAINT, [(x, 3.4, z), (x, h * .6, z), (x, h, z)], [.06, .045, .02], GREY, 8)
        for k in range(3):
            y = h - .5 - k * .8
            shop.tube(PAINT, [(x - .75 + .12 * k, y, z), (x + .75 - .12 * k, y, z)], .016, GREY, 5)
        for dx, dz in ((-3, 3), (3.2, 3), (0, -.8)):
            shop.tube(PAINT, [(x, h * .82, z), (x + dx, 3.7, z + dz)], .010, GREY, 4)
    dish = shop.frame((9.9, 1.3, -3.4), .7, .9)
    r = np.linspace(0, 1, 9)
    dish.lathe(PAINT, np.concatenate([np.stack([r * .95, r ** 2 * .28], 1), np.stack([r[::-1] * .95, r[::-1] ** 2 * .28 - .03], 1)]), (0, 0, 0), WHITE, 24)
    dish.tube(PAINT, [(0, 0, 0), (0, .62, 0)], [.03, .05], GREY, 8)
    shop.tube(PAINT, [(9.9, 0, -3.4), (9.9, 1.3, -3.4)], .09, GREY, 10)
    # Wind turbine mast. The rotor is an object of its own.
    shop.tube(PAINT, [(12.6, 0, -2.6), (12.6, 5, -2.6), (12.6, 9.4, -2.6)], [.26, .20, .14], WHITE, 18)
    shop.frame((12.6, 9.55, -2.35), 0, np.pi / 2).lathe(PAINT, [(0, .55), (.18, .5), (.25, .2), (.25, -.55), (.15, -.95), (0, -1.0)], (0, 0, 0), WHITE, 18)
    # Railings, stairs to the shore and a ladder to the boat.
    shop.rail([(-8.2, 0, z1), (x0, 0, z1), (x0, 0, z0)])
    shop.rail([(-6.4, 0, z1), (8.6, 0, z1)])
    shop.rail([(10.2, 0, z1), (x1, 0, z1), (x1, 0, z0), (x0, 0, z0)])
    run, drop = 5.4, 4.2
    for side in (0, 1.7):
        a, b = np.array([-8.2 + side, 0, z1]), np.array([-8.2 + side, -drop, z1 + run])
        shop.tube(PAINT, [a, b], .075, YELLOW, 6)
        for t in np.linspace(0, 1, 6):
            p = a + (b - a) * t
            shop.tube(PAINT, [p, p + [0, 1.05, 0]], .024, YELLOW, 6)
        for h in (.55, 1.05):
            shop.tube(PAINT, [a + [0, h, 0], b + [0, h, 0]], .027, YELLOW, 6)
    for k in range(20):
        t = (k + .5) / 20
        shop.box(STEEL, (-7.35, -drop * t, z1 + run * t), (1.62, .05, .27), GREY, .01, .8)
        shop.snow((-7.35, -drop * t + .025, z1 + run * t), (1.35, .24), 40 + k, .06)
    for x in (9.1, 9.7):
        shop.tube(PAINT, [(x, 1.0, z1 + .05), (x, -5.3, z1 + .05)], .035, YELLOW, 6)
    for y in np.arange(-5.2, .2, .32):
        shop.tube(PAINT, [(9.1, y, z1 + .05), (9.7, y, z1 + .05)], .020, YELLOW, 6)
    # A small landing stage for the boat.
    for z in np.arange(z1 + .5, z1 + 2.2, .3):
        shop.box(WOOD, (9.6, -4.45, z), (7.6, .08, .26), (.52, .48, .44), .01, 1.8)
    for x in (6.1, 9.6, 13.1):
        for z in (z1 + .5, z1 + 2.1):
            shop.tube(WOOD, [(x, -3.7, z), (x, -7, z)], .13, (.42, .36, .32), 9, 1.2)
    shop.snow((8.2, -4.40, z1 + 1.3), (4.2, 1.5), 71, .09)
    # Life on deck: drums, crates, gas bottles, a coil of rope, a snow shovel, drifts against the walls.
    rng = np.random.default_rng(4)
    for x, z, tint in ((-12.6, 2.2, NAVY), (-11.9, 2.5, RED), (-12.3, 2.9, NAVY), (10.6, 1.8, RED), (11.3, 2.0, GREY)):
        shop.lathe(PAINT, [(0, .88), (.27, .88), (.29, .86), (.28, .60), (.30, .58), (.28, .56), (.28, .32), (.30, .30), (.28, .28), (.29, .02), (.27, 0)], (x, 0, z), tint, 18)
    for x, z, s in ((-10.2, 2.6, .8), (-9.4, 2.4, .6), (-10.0, 2.55, .5), (4.5, 1.6, .7), (5.4, 1.8, .9), (12.8, 2.8, .8), (-1.6, 3.6, .55)):
        y = s / 2 if (x, z) != (-10.0, 2.55) else .8 + s / 2
        f = shop.frame((x, y, z), rng.uniform(-.4, .4))
        f.box(WOOD, (0, 0, 0), (s * 1.3, s, s), (.62, .55, .45), .015, 1.1)
        for sx in (-1, 1):
            f.box(WOOD, (sx * s * .5, 0, 0), (.07, s + .03, s + .03), (.40, .34, .28), .01, 1.1)
        f.snow((0, s / 2, 0), (s * 1.25, s * .95), int(rng.integers(100)), .08)
    for k in range(4):
        shop.lathe(PAINT, [(.10, 0), (.11, .05), (.11, 1.1), (.05, 1.25), (.04, 1.38)], (.2 + k * .27, 0, .35), RED if k % 2 else GREY, 12)
    a = np.linspace(0, tau * 5, 90)
    shop.tube(WOOD, np.stack([8.0 + np.cos(a) * (.34 - .02 * a / tau), .05 + .035 * a / tau, 3.4 + np.sin(a) * (.34 - .02 * a / tau)], 1), .022, (.75, .66, .48), 6)
    for x, z, w, d, k in ((-9.5, 1.1, 7.2, 1.2, 21), (2.2, .45, 13., 1.5, 22), (0, -4.8, 28, .8, 23), (-12.9, 4.4, 2.6, 1.3, 24), (5.5, 4.6, 8., 1.0, 25), (12.4, 3.9, 3.4, 2.2, 26)):
        shop.snow((x, -.02, z), (w, d), k, .17)
    for x in (-13.9, -4.5, 3.5, 13.9):
        shop.tube(PAINT, [(x, 0, z1 - .05), (x, 2.5, z1 - .05), (x, 2.62, z1 + .16)], .03, DARK, 7)
        shop.lamp((x, 2.42, z1 + .22), .10)
    shop.lamp((9.4, -2.6, z1 + .30), .10)
    return shop


def write(g, looks, name, shop):
    total = 0
    for material, parts in shop.parts.items():
        at, p, n, t, uv, c = 0, [], [], [], [], []
        for a, b, tri, u, tint in parts:
            p.append(a), n.append(b), t.append(tri + at), uv.append(u), c.append(tint)
            at += len(a)
        t = np.concatenate(t)
        total += len(t)
        g.mesh(name + ' ' + material, looks[material], np.concatenate(p), t, np.concatenate(n), np.concatenate(uv), np.concatenate(c))
    print(name, total)


if __name__ == '__main__':
    scans, out = sys.argv[1:3]
    os.makedirs(out, exist_ok=True)
    g, size = Glb(), 256
    def maps(name, colour, metal=None):
        rough = scan(scans, name, 'Roughness', size)[..., 0]
        try:
            shade = scan(scans, name, 'AmbientOcclusion', size)[..., 0]
        except FileNotFoundError:
            shade = np.ones_like(rough)
        shiny = scan(scans, name, 'Metalness', size)[..., 0] if metal is None else np.full_like(rough, metal)
        return dict(base=g.image(colour, quality=86), normal=g.image(scan(scans, name, 'NormalGL', size), quality=93), orm=g.image(np.dstack([shade, rough, shiny]), quality=86))
    paint = scan(scans, 'PaintedMetal001', 'Color', size)
    grey = paint.max(-1, keepdims=True)  # Any paint can be tinted: scratches stay dark.
    paint = np.repeat(np.clip(grey / np.percentile(grey, 80), 0, 1), 3, -1)
    looks = {STEEL: g.material(STEEL, **maps('CorrugatedSteel005', np.clip(scan(scans, 'CorrugatedSteel005', 'Color', size) * 1.25, 0, 1), .25)),
             PAINT: g.material(PAINT, **maps('PaintedMetal001', paint, 0.)),
             WOOD: g.material(WOOD, **maps('Planks037A', np.clip(scan(scans, 'Planks037A', 'Color', size) * 1.3, 0, 1), 0.)),
             SNOW: g.material(SNOW, rough=.75), ICE: g.material(ICE, (.55, .74, .82), .12), GLOW: g.material(GLOW, rough=.6)}
    # How far the ground lies below the deck, along the platform.
    ground = lambda x, z: float(np.interp(x, [-15, -9, -3, 3, 9, 15], [-3.3, -3.9, -4.6, -5.6, -6.6, -7.2]) - .12 * z)
    write(g, looks, 'Station', station(ground))
    g.save(os.path.join(out, 'station.glb'))
    # What moves is a model of its own. The player gives it the pictures of the station by the names of the materials.
    for name, build in (('Rotor', turbine), ('Boat', boat)):
        g, shop = Glb(), Shop()
        build(shop)
        write(g, {m: g.material(m) for m in shop.parts}, name, shop)
        g.save(os.path.join(out, name.lower() + '.glb'))
