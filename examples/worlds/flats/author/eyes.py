# SPDX-License-Identifier: MIT
"""Shapes and paints the driver's eyes for a close shot: ball, iris, lids, lashes and tear duct.

eyes.mjs runs it. IN holds the face at rest, OUT receives the new parts. Lengths are millimetres from the middle of
an eye: x away from the nose, y up, z out of the face. Both eyes are built as a left eye and the right one is mirrored.
The skin takes its colour from the face around it. Everything else here comes from numbers.

    python3 eyes.py IN OUT
"""
import json
import os
import sys

import numpy as np
from PIL import Image

source, output = sys.argv[1:3]
rng = np.random.default_rng(11)
info = json.load(open(os.path.join(source, "face.json")))

# ---- Measures --------------------------------------------------------------------------------
DEEP = info["deep"]          # The middle of the ball lies this far in front of the joint of the body it comes from.
BALL, CORNEA, IRIS = 13.6, 7.8, 5.9  # Radii of the ball, of the cornea and of the iris, which shows 11.8 mm across.
IRIS_UV, PUPIL = .30, .30    # Radius of the iris in its picture, and of the painted pupil over that of the iris.
SHUT = info["shut"]          # Degrees that a lid turns in a full blink.
RAISE = info["raise"]        # Degrees that the lower lid comes up to meet it.
CENTRE = np.array([-.3, .85])
RING = np.array([19.2, 11.4])  # Half the size of the piece of skin that is made new.
COLUMNS = 160
WIDE, HIGH = 46.0, 28.0      # Of the skin in one half of its picture.

smooth = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((np.asarray(x, float) - a) / (b - a), 0, 1))
mix = lambda a, b, t: a + (b - a) * t
bell = lambda x, s: np.exp(-(np.asarray(x, float) / s) ** 2)


def spline(points, closed=False):
    """A cubic through the points, by the length between them. Returns f(t) for t from 0 to 1."""
    p = np.array(points, float)
    if closed:
        p = np.vstack([p, p[:1]])
    s = np.concatenate([[0], np.cumsum(np.sqrt(np.linalg.norm(np.diff(p[:, :2], axis=0), axis=1)))])
    h, n = np.diff(s), len(p)
    a, b = np.zeros((n, n)), np.zeros((n, p.shape[1]))
    slope = np.diff(p, axis=0) / h[:, None]
    for i in range(1, n - 1):
        a[i, i - 1:i + 2] = h[i - 1], 2 * (h[i - 1] + h[i]), h[i]
        b[i] = 6 * (slope[i] - slope[i - 1])
    if closed:
        a[0, 0], a[0, 1], a[0, n - 2] = 2 * (h[0] + h[-1]), h[0], h[-1]
        b[0] = 6 * (slope[0] - slope[-1])
        a[-1, 0], a[-1, -1] = 1, -1
    else:
        a[0, 0] = a[-1, -1] = 1
    m = np.linalg.solve(a, b)

    def f(t):
        x = np.asarray(t, float) * s[-1]
        i = np.clip(np.searchsorted(s, x, side="right") - 1, 0, n - 2)
        u, d = (x - s[i])[:, None], h[i][:, None]
        return p[i] + u * (slope[i] - d * (2 * m[i] + m[i + 1]) / 6) + u * u * m[i] / 2 + u ** 3 * (m[i + 1] - m[i]) / (6 * d)
    return f


# ---- The edge of the opening -----------------------------------------------------------------
# From the tear duct along the upper lid to the outer corner and back along the lower one.
edge = spline([(-13.35, -1.75), (-12.7, -1.05), (-11.6, -.35), (-10, .95), (-7.6, 2.75), (-4.6, 4.05), (-1.2, 4.55), (2.4, 4.4), (5.9, 3.65),
               (8.9, 2.45), (11.2, 1.1), (12.5, .1), (12.75, -.45), (12.2, -.95), (10.6, -2.1), (8.2, -3.45), (5.2, -4.5), (1.8, -5.0),
               (-1.8, -4.85), (-5.2, -4.2), (-8.3, -3.35), (-10.6, -2.75), (-12.2, -2.5), (-13.1, -2.2)], closed=True)
fine = edge(np.linspace(0, 1, 6001))[:-1]
step = np.linalg.norm(np.roll(fine, -1, 0) - fine, axis=1)
cross = lambda a, b: a[:, 0] * b[:, 1] - a[:, 1] * b[:, 0]
turn = np.abs(cross(np.roll(fine, -1, 0) - fine, fine - np.roll(fine, 1, 0))) / step ** 2 / step  # More columns where it bends.
walk = np.concatenate([[0], np.cumsum(step * (1 + np.clip(turn, 0, 2) * 1.3))])
place = np.interp(np.arange(COLUMNS) / COLUMNS * walk[-1], walk, np.arange(6001))
rim = np.array([np.interp(place, np.arange(6001), np.append(fine[:, k], fine[0, k])) for k in range(2)]).T
tip = int(np.argmax(rim[:, 0]))  # The outer corner.
above = np.arange(COLUMNS) <= tip
tangent = np.roll(rim, -1, 0) - np.roll(rim, 1, 0)
tangent /= np.linalg.norm(tangent, axis=1, keepdims=True)
away = np.stack([-tangent[:, 1], tangent[:, 0]], 1)  # Out of the opening, over the skin.
if (away * rim).sum() < 0:
    away = -away
upper_at = lambda x: np.interp(x, rim[:tip + 1, 0], rim[:tip + 1, 1])
low = np.vstack([rim[tip:], rim[:1]])[::-1]
lower_at = lambda x: np.interp(x, low[:, 0], low[:, 1])
upness = smooth(-1.6, 1.6, rim[:, 1] - np.interp(rim[:, 0], [-13.35, 12.75], [-1.75, -.45]))  # 1 on the upper lid.


def cornea(r):  # Height of the front of the eye above the middle of the ball.
    top = np.sqrt(BALL ** 2 - IRIS ** 2) + CORNEA - np.sqrt(CORNEA ** 2 - IRIS ** 2)
    return np.where(r < IRIS, top - CORNEA + np.sqrt(np.maximum(CORNEA ** 2 - r * r, 0)), np.sqrt(np.maximum(BALL ** 2 - r * r, 0)))


# How far the inner edge of the lid lies from the middle of the ball, and how thick the lid is.
bulge = smooth(9.5, 3.5, np.abs(rim[:, 0]))
hold = mix(13.72, mix(14.02, 14.35, upness), bulge)
thick = mix(1.25, 1.5, upness)
lift = 3.1 * smooth(-6.5, -13.2, rim[:, 0]) ** 1.3  # The inner corner lies in front of the ball. The tear duct fills the gap.
rim_z = np.sqrt(np.maximum((hold + thick) ** 2 - (rim ** 2).sum(1), 9)) + lift
rim3 = np.column_stack([rim, rim_z])
radial = rim3 / np.linalg.norm(rim3, axis=1, keepdims=True)

angle = np.unwrap(np.arctan2((rim[:, 1] + .3) / 4.9, (rim[:, 0] + .3) / 13.1))
ring = CENTRE + RING * np.stack([np.cos(angle), np.sin(angle)], 1)
length = np.linalg.norm(ring - rim, axis=1)
crease_at = np.interp(rim[:, 0], [-13, -10, -6, 0, 6, 10, 13], [1.7, 2.3, 3.1, 3.55, 3.4, 2.9, 2.4])
crease = upness * smooth(-12.6, -8, rim[:, 0]) * smooth(13.2, 10, rim[:, 0])


# ---- The face it goes into -------------------------------------------------------------------
class Face:
    """The skin round one eye, seen from the front: its height, its place in the picture of the face and its normals."""
    K = 16  # Points for a millimetre.
    LOW = np.array([-23., -14.])

    def __init__(self, side):
        v = np.fromfile(os.path.join(source, f"face.{side}.v"), "<f4").reshape(-1, 8).astype(float)
        t = np.fromfile(os.path.join(source, f"face.{side}.i"), "<u4").reshape(-1, 3)
        w, h = 46 * self.K, 30 * self.K
        self.v, self.t = v, t
        self.map = np.full((h, w, 6), np.nan)  # z, normal, u, v
        depth = np.full((h, w), -1e9)
        p = (v[:, :2] - self.LOW) * self.K - .5
        near = ((v[t][:, :, :2] > self.LOW) & (v[t][:, :, :2] < self.LOW + [46, 30])).all(2).all(1)
        for tri in t[near]:
            a, b, c = p[tri]
            d = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
            if d <= 1e-9:
                continue
            x0, y0 = np.maximum(np.floor(np.min([a, b, c], 0)), 0).astype(int)
            x1, y1 = np.minimum(np.ceil(np.max([a, b, c], 0)), [w - 1, h - 1]).astype(int)
            y, x = np.mgrid[y0:y1 + 1, x0:x1 + 1]
            r = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / d
            q = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / d
            inside = (r >= -1e-6) & (q >= -1e-6) & (r + q <= 1 + 1e-6)
            if not inside.any():
                continue
            y, x, r, q = y[inside], x[inside], r[inside][:, None], q[inside][:, None]
            value = v[tri[0], 2:] * (1 - r - q) + v[tri[1], 2:] * r + v[tri[2], 2:] * q
            first = value[:, 0] > depth[y, x]
            depth[y[first], x[first]] = value[first, 0]
            self.map[y[first], x[first]] = value[first]
        gap = np.isnan(self.map[..., 0])
        self.whole = ~gap
        self.map[gap] = 0
        soft = blur(self.map * ~gap[..., None], 6) / np.maximum(blur((~gap).astype(float)[..., None], 6), 1e-4)
        self.map[gap] = soft[gap]

    def at(self, p):  # Between the four nearest points.
        q = np.clip((np.asarray(p) - self.LOW) * self.K - .5, 0, [46 * self.K - 1.01, 30 * self.K - 1.01])
        i = q.astype(int)
        f = q - i
        m, x, y = self.map, i[..., 0], i[..., 1]
        fx, fy = f[..., :1], f[..., 1:]
        return (m[y, x] * (1 - fx) + m[y, x + 1] * fx) * (1 - fy) + (m[y + 1, x] * (1 - fx) + m[y + 1, x + 1] * fx) * fy


def blur(a, sigma, axes=(0, 1)):
    a = np.asarray(a, float)
    for axis in axes:
        s = sigma[axis] if isinstance(sigma, tuple) else sigma
        if s <= 0:
            continue
        n = int(3 * s) + 1
        k = bell(np.arange(-n, n + 1), s * 2 ** .5)
        k /= k.sum()
        pad = [(0, 0)] * a.ndim
        pad[axis] = (n, n)
        c = np.pad(a, pad, mode="edge")
        size = c.shape[axis]
        shape = [1] * a.ndim
        shape[axis] = -1
        full = np.fft.irfft(np.fft.rfft(c, size + 2 * n, axis) * np.fft.rfft(k, size + 2 * n).reshape(shape), size + 2 * n, axis)
        a = np.take(full, np.arange(2 * n, 2 * n + a.shape[axis]), axis)
    return a


def noise(h, w, sigma):  # Even noise of one size, about -1 to 1.
    n = blur(rng.standard_normal((h, w)), sigma)
    return n / n.std() / 2


# ---- The skin of the lids --------------------------------------------------------------------
# Rows from the ring in the old skin to the edge, round the edge, over it and down behind it.
ROUND = .42  # Radius of the edge itself.
skin_rows = np.concatenate([np.linspace(1, .62, 7)[:-1], np.linspace(.62, .16, 15)[:-1], np.linspace(.16, 0, 5)])


def lids(face):
    rows, turns, uv, kinds = [], [], [], []
    sphere = np.sqrt(np.maximum((hold + thick) ** 2 - (rim ** 2).sum(1), 9))
    follow = smooth(13, 8.5, np.abs(rim[:, 0]))
    for s in skin_rows:
        far = ROUND + s * (length - ROUND)
        p = mix(rim + away * ROUND, ring, s)
        old = face.at(p)[:, 0] - DEEP
        shell = np.sqrt(np.maximum((hold + thick) ** 2 - (p ** 2).sum(1), 4))
        new = rim_z + (shell - sphere) * mix(.45, 1, follow)
        start = mix(0, mix(1.6, crease_at * .82, upness), follow)
        stop = np.minimum(mix(6.5, mix(5.2, 6.7, upness), follow), length * .97)
        z = mix(new, old, smooth(start, stop, far))
        rows.append(np.column_stack([p, z]))
        turns.append(far)
        uv.append(p)
        kinds.append("skin")
    for a in np.radians([25, 50, 72, 90]):
        p = rim3 + np.column_stack([away * ROUND, np.zeros(COLUMNS)]) * (1 - np.sin(a)) - radial * ROUND * (1 - np.cos(a))
        rows.append(p)
        turns.append(np.full(COLUMNS, ROUND * (1 - np.sin(a))))
        uv.append(rim + away * ROUND * (1 - np.sin(a)) - away * .25 * (1 - np.cos(a)))
        kinds.append("edge")
    # Over the edge to the ball. The way inwards counts as distance in the picture too.
    room = np.minimum(1, np.maximum(upper_at(rim[:, 0]) - lower_at(rim[:, 0]), .35) / 5.6)
    for k, d in enumerate((.65, .9, 1.15, 1.4)):
        q = rim3 - radial * (thick * d / 1.4 + lift * .55 * (d / 1.4) ** 2)[:, None]
        if k == 3:
            q = q + np.column_stack([away * .12, np.zeros(COLUMNS)])
        rows.append(q)
        turns.append(np.zeros(COLUMNS))
        uv.append(rim - away * (d * room)[:, None])
        kinds.append("edge")
    for d, out in ((1.75, .7), (2.1, 2.0)):  # Behind the lid, inside the ball.
        q = rim3 + np.column_stack([away * out, np.zeros(COLUMNS)])
        q *= (BALL - .15 - out * .25 + lift * .3)[:, None] / np.linalg.norm(q, axis=1, keepdims=True)
        rows.append(q)
        turns.append(np.zeros(COLUMNS))
        uv.append(rim - away * (d * room)[:, None])
        kinds.append("edge")
    grid = np.array(rows)
    count = len(skin_rows)
    calm = smooth(.45, mix(1.1, 2.2, follow), np.array(turns[:count]))[1:-1]  # The old skin is uneven, and has a fold below the inner corner.
    for _ in range(150):
        z = grid[:count, :, 2]
        z[1:-1] += calm * (.2 * (np.roll(z, 1, 1) + np.roll(z, -1, 1))[1:-1] + .1 * (z[:-2] + z[2:]) - .6 * z[1:-1])
    for r in range(count):  # The upper lid folds into a crease. The skin above it is full. The lower lid is a little round.
        t = turns[r]
        grid[r, :, 2] += crease * (1.75 * bell(t - crease_at - 2.0, 1.7) * smooth(length, length * .65, t) - .30 * bell(t - crease_at, .6))
        grid[r, :, 2] += (1 - upness) * follow * (.30 * bell(t - 1.7, 1.1) - .10 * bell(t - 4.0, .7) * smooth(length, length * .85, t))
    return grid, np.array(turns), np.array(uv)


# ---- How the lids move -----------------------------------------------------------------------
def turned(p, degrees):  # Down is positive.
    a = np.radians(degrees)
    q = np.array(p, float)
    q[..., 1] = p[..., 1] * np.cos(a) - p[..., 2] * np.sin(a)
    q[..., 2] = p[..., 1] * np.sin(a) + p[..., 2] * np.cos(a)
    return q


def shut_by(p, share):  # A share of a full turn, made of a joint that turns all of it and one that turns half.
    share = np.asarray(share)[..., None]
    whole, half = np.clip(2 * share - 1, 0, 1), 1 - np.abs(2 * share - 1)
    return p * (1 - whole - half) + turned(p, SHUT) * whole + turned(p, SHUT / 2) * half


under_reach = smooth(-13.2, -7, rim[:, 0]) * smooth(12.7, 8, rim[:, 0])
closed_low = np.vstack([rim3[tip:], rim3[:1]])[::-1]
raised = closed_low * (1 - under_reach[np.r_[tip:COLUMNS, 0]][::-1][:, None]) + turned(closed_low, -RAISE) * under_reach[np.r_[tip:COLUMNS, 0]][::-1][:, None]
meet = np.interp(rim[:, 0], raised[:, 0], raised[:, 1])
shares = np.linspace(0, 1, 512)
path = np.stack([shut_by(rim3, np.full(COLUMNS, s))[:, 1] for s in shares])
reach = np.array([np.interp(-(meet[k] - .10), -path[:, k], shares) if above[k] else 0 for k in range(COLUMNS)])
print("the lids meet with shares of", reach[above].max().round(3), "at most and", reach[above][[0, -1]].round(3), "in the corners")


def bind(grid, turns):
    """Shares of joints for every point of the lids: whole turn, half turn, lower lid and brow."""
    share = np.zeros(turns.shape)
    for r in range(len(turns)):
        fall = 1 - smooth(crease_at * .45, length * .97, turns[r])
        share[r] = np.where(above, reach * fall, 0)
    whole, half = np.clip(2 * share - 1, 0, 1), 1 - np.abs(2 * share - 1)
    low_share = np.where(above, 0, under_reach) * (1 - smooth(.8, 5.0, turns))
    brow = lift_of(grid[..., 0], grid[..., 1]) * (1 - whole - half) * (1 - low_share)
    return np.stack([whole, half, low_share, brow], -1)


def lift_of(x, y):  # As in eyes.mjs, for the skin that stays.
    return smooth(-24, -10, x) * smooth(30, 12, x) * smooth(7, 17, y) * smooth(48, 25, y)


# ---- Pictures --------------------------------------------------------------------------------
def picture(path):
    return np.asarray(Image.open(os.path.join(source, path)).convert("RGB"), float) / 255


def sample(im, uv):
    h, w = im.shape[:2]
    q = np.clip(uv % 1 * [w, h] - .5, 0, [w - 1.01, h - 1.01])
    i, f = q.astype(int), q % 1
    x, y = i[..., 0], i[..., 1]
    fx, fy = f[..., :1], f[..., 1:]
    return (im[y, x] * (1 - fx) + im[y, x + 1] * fx) * (1 - fy) + (im[y + 1, x] * (1 - fx) + im[y + 1, x + 1] * fx) * fy


def resize(a, w, h):
    a = np.asarray(a, np.float32)
    if a.ndim == 2:
        return np.asarray(Image.fromarray(a).resize((w, h), Image.BICUBIC))
    return np.dstack([np.asarray(Image.fromarray(a[..., k]).resize((w, h), Image.BICUBIC)) for k in range(a.shape[2])])


def write(name, a, quality=92):
    Image.fromarray((np.clip(a, 0, 1) * 255 + .5).astype(np.uint8)).save(os.path.join(output, name + ".webp"), quality=quality, method=6)


def relief(height, dx, dy):  # A normal map from heights, all in millimetres. Green points up, as glTF asks.
    gx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / (2 * dx)
    gy = (np.roll(height, 1, 0) - np.roll(height, -1, 0)) / (2 * dy)
    n = np.dstack([-gx, -gy, np.ones_like(gx)])
    return n / np.linalg.norm(n, axis=2, keepdims=True) * .5 + .5


face_colour, face_orm = picture("face-albedo.webp"), picture("face-orm.webp")
TW, TH = 1024, 512  # One half of the picture of the lids.
LOW = CENTRE - [WIDE / 2, HIGH / 2]


def to_uv(p, side):  # The left eye has the upper half.
    q = (np.asarray(p) - LOW) / [WIDE, HIGH]
    return np.stack([q[..., 0], (1 - q[..., 1]) * .5 + (0 if side == "L" else .5)], -1)


def distance():
    """Millimetres from the edge for each point of the picture, below zero in the opening, and the place along it."""
    w, h = TW // 2, TH // 2
    y, x = np.mgrid[0:h, 0:w]
    p = np.stack([(x + .5) / w * WIDE + LOW[0], (1 - (y + .5) / h) * HIGH + LOW[1]], -1).reshape(-1, 2)
    dense = fine[::8]
    best, where = np.full(len(p), 1e9), np.zeros(len(p))
    for i in range(0, len(p), 8192):
        d = ((p[i:i + 8192, None] - dense[None]) ** 2).sum(2)
        k = d.argmin(1)
        best[i:i + 8192], where[i:i + 8192] = np.sqrt(d[np.arange(len(k)), k]), k / len(dense)
    a, b = fine, np.roll(fine, -1, 0)
    odd = np.zeros(len(p), bool)
    for (ax, ay), (bx, by) in zip(a[::4], np.roll(a[::4], -1, 0)):
        meets = (ay > p[:, 1]) != (by > p[:, 1])
        odd[meets] ^= p[meets, 0] < (bx - ax) * (p[meets, 1] - ay) / (by - ay) + ax
    best = np.where(odd, -best, best).reshape(h, w)
    return resize(best, TW, TH), np.asarray(Image.fromarray(where.reshape(h, w).astype(np.float32)).resize((TW, TH), Image.NEAREST))


far, along = distance()
yy, xx = np.mgrid[0:TH, 0:TW]
px, py = (xx + .5) / TW * WIDE + LOW[0], (1 - (yy + .5) / TH) * HIGH + LOW[1]
where = along * len(fine)
lid_up = np.interp(where, np.arange(len(fine)), smooth(-1.6, 1.6, fine[:, 1] - np.interp(fine[:, 0], [-13.35, 12.75], [-1.75, -.45])))
fold_at = np.interp(px, [-13, -10, -6, 0, 6, 10, 13], [1.7, 2.3, 3.1, 3.55, 3.4, 2.9, 2.4])
fold = lid_up * smooth(-12.6, -8, px) * smooth(13.2, 10, px)


def paint(face):
    old = face.at(np.stack([px, py], -1))
    colour = sample(face_colour, old[..., 4:6])
    rough = sample(face_orm, old[..., 4:6])[..., 1]
    # The photograph has its own lids and lashes. Skin from further out grows over them.
    good = smooth(.74, .97, np.hypot((px - CENTRE[0]) / RING[0], (py - CENTRE[1]) / RING[1])) * smooth(.16, .30, colour.mean(-1))
    fill, weight = np.zeros_like(colour), np.zeros(good.shape)
    smooth_rough = np.zeros(good.shape)
    for s in (18, 45, 110):
        g = blur(good, s)
        take = np.clip(g * 6, 0, 1) * (1 - weight)
        fill += take[..., None] * blur(colour * good[..., None], s) / np.maximum(g, 1e-5)[..., None]
        smooth_rough += take * blur(rough * good, s) / np.maximum(g, 1e-5)
        weight += take
    fill /= weight[..., None]
    smooth_rough /= weight
    grain = .55 * noise(TH, TW, 2.2) + .6 * noise(TH, TW, 7) + .6 * noise(TH, TW, 22)
    fill = fill * (1 + .028 * grain[..., None] * [1, 1.15, 1.2])
    colour = mix(fill, colour, good[..., None])
    rough = mix(smooth_rough + .03 * noise(TH, TW, 5), rough, good)

    # Thin skin over the eye is a little darker and redder. The fold and the roots of the lashes keep a shade.
    lid_skin = lid_up * smooth(5.0, 2.6, far)
    colour = colour * mix(1, np.array([.93, .84, .80]), lid_skin[..., None])
    lower_skin = (1 - lid_up) * smooth(4.6, .6, far)
    colour = colour * mix(1, np.array([.98, .885, .87]), lower_skin[..., None])
    colour = colour * mix(1, np.array([.78, .66, .62]), (fold * bell(far - fold_at, .5))[..., None])
    root = smooth(1.0, .15, far) * smooth(-.35, .1, far)
    colour = colour * mix(1, np.array([.50, .40, .37]), (root * mix(.35, .95, lid_up))[..., None])
    corner = np.maximum(bell(np.hypot(px + 13.3, py + 1.9), 2.4), .55 * bell(np.hypot(px - 13.0, py + .5), 2.0))
    colour = colour * mix(1, np.array([.95, .76, .72]), corner[..., None])
    # The edge: skin, then wet pink flesh.
    inner = smooth(mix(-.05, -.45, lid_up), mix(-.75, -1.15, lid_up), far)
    flesh = np.array([.74, .475, .425]) * (1 + .06 * noise(TH, TW, 4)[..., None] + .05 * noise(TH, TW, 1.6)[..., None])
    colour = mix(colour, flesh, inner[..., None])
    colour = mix(colour, np.array([.55, .20, .17]), smooth(-1.35, -2.2, far)[..., None])
    rough = mix(rough, .60, smooth(5.5, 3.0, far) * .75)
    rough = mix(rough, .24, inner)
    # Shade from above lies on the skin under the brow. The rest comes from the shadow and the ambient occlusion of the scene.
    shade = 1 - .45 * fold * bell(far - fold_at, .35) - .35 * smooth(-.5, -1.6, far)
    return colour, np.dstack([shade, rough, np.zeros_like(rough)])


def skin_height():
    dots = noise(TH, TW, 1.5)
    pores = -.011 * np.clip(noise(TH, TW, 2.6) + .15 * dots, .25, 2) + .0025 * noise(TH, TW, 5)
    # Fine lines along the lids. They bend with the edge and break off.
    line = np.zeros((TH, TW))
    for wave, size in ((.42, .010), (.66, .013), (1.05, .012)):
        warp = far + .30 * noise(TH, TW, 26) + .10 * noise(TH, TW, 9)
        line -= size * np.clip(np.cos(2 * np.pi * warp / wave), .35, 1) * np.clip(.6 + noise(TH, TW, (9)) * .5 + .6 * noise(TH, TW, 30), 0, 1.4)
    zone = smooth(.3, 1.0, far) * np.maximum(lid_up * smooth(6.2, 3.8, far), (1 - lid_up) * .8 * smooth(6.0, 2.5, far))
    creep = np.zeros((TH, TW))  # Lines that leave the outer corner.
    for a, bend, size in ((-.30, .02, .018), (-.05, -.015, .02), (.22, -.03, .016)):
        t = px - 13.6
        creep -= size * bell(py + .4 - (a * t + bend * t * t), .16) * smooth(.2, 1.4, t) * smooth(6.2, 3.0, t)
    wet = smooth(.1, -.4, far)
    return (pores * (1 - .55 * zone) + line * zone + creep) * (1 - wet) + .004 * noise(TH, TW, 3) * wet


halves = {}
for side in "LR":
    face = Face(side)
    halves[side] = (face, *paint(face), skin_height())
write("lids-albedo", np.vstack([halves[s][1] for s in "LR"]))
write("lids-orm", resize(np.vstack([halves[s][2] for s in "LR"]), 512, 512))
write("lids-normal", np.vstack([relief(halves[s][3], WIDE / TW, HIGH / TH) for s in "LR"]), 94)


# ---- The iris and the white ------------------------------------------------------------------
def iris(size=1024):
    turns_, rings_ = 3072, 420  # Round it and from the middle out.
    r = np.linspace(0, 1, rings_)[:, None]
    a = np.arange(turns_) / turns_
    wave = lambda count, seed: sum(np.cos(2 * np.pi * (k * a + p)) * w for k, p, w in zip(count, np.random.default_rng(seed).random(len(count)), 1 / np.sqrt(np.arange(1, len(count) + 1))))
    ruffle = .515 + .018 * wave([5, 9, 14, 23, 37], 3)[None]  # Where the inner part meets the outer one.
    height, light = np.zeros((rings_, turns_)), np.zeros((rings_, turns_))

    def strand(start, stop, at, wide, bright, sway, bend):
        i = np.arange(int(start * rings_), min(int(stop * rings_), rings_))
        if len(i) < 8:
            return
        u = (i - i[0]) / (len(i) - 1)
        middle = (at + sway * np.sin(u * np.pi * bend + at * 40) + .25 * sway * np.sin(u * 17 + at * 90)) * turns_
        thick_ = wide * (.55 + .45 * np.sin(np.pi * u) ** .5)
        for o in range(-9, 10):
            c = np.floor(middle).astype(int) + o
            v = bell(c + .5 - middle, thick_) * np.minimum(1, np.minimum(u, 1 - u) * 7) * bright
            np.maximum.at(height, (i, c % turns_), v)
            np.add.at(light, (i, c % turns_), v * .5)
    draw = np.random.default_rng(5)
    for _ in range(620):  # Long strands of the outer part, in bundles.
        at = draw.random()
        strand(draw.uniform(.44, .62), draw.uniform(.80, .99), at, draw.uniform(2.2, 5.0), draw.uniform(.35, 1), draw.normal(0, .0035), draw.uniform(.6, 1.6))
    for _ in range(420):  # Short ones of the inner part.
        strand(draw.uniform(.27, .33), draw.uniform(.44, .56), draw.random(), draw.uniform(2.2, 4.6), draw.uniform(.3, .9), draw.normal(0, .002), 1)
    for _ in range(240):
        s = draw.uniform(.5, .85)
        strand(s, s + draw.uniform(.08, .25), draw.random(), draw.uniform(1.4, 2.6), draw.uniform(.6, 1.1), draw.normal(0, .003), 1)
    light = np.clip(blur(np.pad(light, ((0, 0), (32, 32)), mode="wrap"), (1.2, .7))[:, 32:-32], 0, 1.6)
    height = blur(np.pad(height, ((0, 0), (32, 32)), mode="wrap"), (1.5, .9))[:, 32:-32]
    # Gaps between the strands, where the ground shows, mostly just outside the ruffle.
    gaps = np.zeros((rings_, turns_))
    for _ in range(46):
        at, out, long_, wide = draw.random(), draw.uniform(.55, .74) if draw.random() < .75 else draw.uniform(.38, .48), draw.uniform(.045, .11), draw.uniform(.004, .009)
        d = np.abs((a - at + .5) % 1 - .5) / wide
        lens = 1 - ((r - out) / long_) ** 2 - d[None] ** 2
        gaps = np.maximum(gaps, smooth(0, .95, lens) * draw.uniform(.4, 1))
    ridge = bell(r - ruffle, .030)
    broken = np.clip(.5 + .6 * wave([3, 7, 12, 19], 13), 0, 1)[None]
    furrow = np.zeros((rings_, turns_))  # Rings where the outer part folds.
    for out in (.70, .79, .87):
        cut = smooth(-.2, .5, wave([1, 2, 3, 5], int(out * 100)))[None]
        furrow = np.maximum(furrow, bell(r - out - .008 * wave([2, 3, 7], int(out * 200))[None], .009) * cut)
    cloud = blur(np.random.default_rng(8).standard_normal((rings_, turns_ + 600)), (24, 60))[:, 300:-300]
    cloud /= cloud.std() * 2

    dark, brown, gold, copper = (np.array(c) / 255 for c in ((34, 21, 14), (92, 61, 37), (166, 121, 76), (120, 72, 38)))
    base = mix(copper, brown, smooth(.36, .60, r + .05 * cloud)[..., None])
    bright = np.clip(.16 + .72 * light + .22 * cloud + .15 * ridge * broken, 0, 1.25)[..., None]
    colour = mix(dark, base, np.clip(bright * 1.55, 0, 1))
    colour = mix(colour, mix(copper * 1.12, gold, smooth(.42, .58, r)[..., None]), np.clip(bright - .52, 0, 1) * 1.25)
    colour = colour * (1 - .42 * gaps[..., None]) * (1 - .20 * furrow[..., None])
    colour = colour * mix(1, np.array([.34, .28, .27]), smooth(.84, .985, r + .012 * wave([3, 8, 21, 40], 9)[None] + .02 * cloud)[..., None])  # The dark ring.
    ruff = smooth(PUPIL + .035, PUPIL + .008, r + .006 * wave([31, 47, 64, 90], 6)[None])
    colour = mix(colour, np.array([.10, .05, .03]), ruff[..., None])
    colour = mix(colour, np.array([.012, .009, .008]), smooth(PUPIL + .012, PUPIL - .004, r)[..., None])
    deep = .10 * height + .07 * ridge * broken - .10 * gaps - .05 * furrow - .25 * smooth(PUPIL + .05, PUPIL, r) + .05 * cloud
    deep = deep * smooth(1, .93, r) * smooth(PUPIL - .02, PUPIL + .05, r)

    # Onto the picture of the eye from the front.
    y, x = np.mgrid[0:size, 0:size]
    x, y = (x + .5) / size - .5, .5 - (y + .5) / size
    q, t = np.hypot(x, y) / IRIS_UV, np.arctan2(y, x) / (2 * np.pi) % 1

    def polar(f):
        i, j = np.clip(q, 0, 1) * (rings_ - 1.001), t * turns_
        i0, j0 = i.astype(int), j.astype(int)
        fi, fj = i - i0, j - j0
        if f.ndim == 3:
            fi, fj = fi[..., None], fj[..., None]
        j0, j1 = j0 % turns_, (j0 + 1) % turns_
        return (f[i0, j0] * (1 - fj) + f[i0, j1] * fj) * (1 - fi) + (f[i0 + 1, j0] * (1 - fj) + f[i0 + 1, j1] * fj) * fi

    # The white: warm, never pure, redder and veined towards the corners, which lie left and right.
    out = np.clip((q - 1) / (.5 / IRIS_UV - 1), 0, 1)
    side = np.abs(np.cos(2 * np.pi * t))
    white = np.ones((size, size, 3)) * [.735, .690, .660]
    white *= 1 + .018 * noise(size, size, 22)[..., None] + .012 * noise(size, size, 6)[..., None]
    white = white * mix(1, np.array([.97, .87, .82]), (smooth(.18, .75, out) * (.25 + .75 * side))[..., None])
    white = white * mix(1, np.array([.93, .66, .60]), (smooth(.34, .62, out) * smooth(-.55, -.95, np.cos(2 * np.pi * t)))[..., None])  # The fold beside the tear duct.
    vein = np.zeros((size, size))

    def grow(angle_, reach_, heading, wide, left, strength):
        while left > 0 and .07 < reach_ < .98:
            radius = (IRIS_UV + reach_ * (.5 - IRIS_UV)) * size
            cx, cy = size / 2 + radius * np.cos(angle_), size / 2 - radius * np.sin(angle_)
            i, j = int(cx), int(cy)
            if 4 < i < size - 5 and 4 < j < size - 5:
                yy_, xx_ = np.mgrid[j - 4:j + 5, i - 4:i + 5]
                np.maximum(vein[j - 4:j + 5, i - 4:i + 5], strength * bell(np.hypot(xx_ - cx, yy_ - cy), wide), out=vein[j - 4:j + 5, i - 4:i + 5])
            heading += draw.normal(0, .22) - .05 * heading
            reach_ -= np.cos(heading) * 1.0 / ((.5 - IRIS_UV) * size)
            angle_ += np.sin(heading) * 1.0 / radius
            left -= 1
            if draw.random() < .014 and wide > .6:
                grow(angle_, reach_, heading + draw.choice([-1, 1]) * draw.uniform(.5, 1.0), wide * .72, left * .6, strength * .8)
            strength *= .996
    for _ in range(34):
        a0 = draw.choice([0, np.pi]) + draw.normal(0, .55)
        grow(a0, draw.uniform(.55, .97), draw.normal(0, .5), draw.uniform(.6, 1.05), draw.uniform(50, 190), draw.uniform(.14, .42))
    white = white * (1 - blur(vein, .6)[..., None] * [.16, .56, .58])
    ringed = smooth(1.12, .99, q)  # The clear front begins as a soft grey edge.
    white = white * mix(1, np.array([.60, .56, .56]), (ringed ** 1.6)[..., None])
    inside = smooth(1.012, .985, q)
    picture_ = mix(white, polar(colour), inside[..., None])
    relief_ = polar(deep) * inside + .012 * noise(size, size, 9) * (1 - inside)
    unit = IRIS / (IRIS_UV * size)
    return picture_, relief(blur(relief_, .8), unit, unit)


eye_colour, eye_relief = iris()
write("eye-albedo", eye_colour, 94)
write("eye-normal", resize(eye_relief, 512, 512), 94)
# The shade of the lids on the ball: dark at the lid and gone a few millimetres further. Upper lid left, lower lid right.
fade = np.linspace(1, 0, 32)[:, None] ** 1.15 * np.repeat([[.90, .62]], 8, 1).reshape(1, 16)
fade[-1] = 0
Image.fromarray((np.dstack([np.ones((32, 16, 3)) * [.10, .04, .02], fade]) * 255).astype(np.uint8)).save(os.path.join(output, "shade.png"))

# ---- Parts -----------------------------------------------------------------------------------
JOINTS = ["head", "eye", "lid", "fold", "lash", "under", "brow"]
parts = {}


def normals(points, triangles):
    n = np.zeros_like(points)
    a, b, c = points[triangles[:, 0]], points[triangles[:, 1]], points[triangles[:, 2]]
    f = np.cross(b - a, c - a)
    for k in range(3):
        np.add.at(n, triangles[:, k], f)
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)


def add(name, side, points, normal, uv, shares_, triangles):
    """shares_ maps a joint to a share for each point. The rest stays with the head."""
    points, normal, triangles = np.array(points, float), np.array(normal, float), np.array(triangles)
    points[:, 2] += DEEP
    if side == "R":  # The mirror image.
        points[:, 0] *= -1
        normal[:, 0] *= -1
        triangles = triangles[:, ::-1]
    w = np.zeros((len(points), len(JOINTS)))
    for joint, share in shares_.items():
        w[:, JOINTS.index(joint)] = share
    w[:, 0] = np.maximum(1 - w[:, 1:].sum(1), 0)
    parts.setdefault(name, []).append((side, points, normal, uv, w, triangles))


def sheet(rows, columns, closed):  # Triangles of a grid. Rows come first.
    out = []
    for r in range(rows - 1):
        for c in range(columns if closed else columns - 1):
            a, b = r * columns + c, r * columns + (c + 1) % columns
            out += [(a, b, a + columns), (b, b + columns, a + columns)]
    return np.array(out)


def facing(points, triangles):  # Front sides look out of the face.
    a, b, c = points[triangles[:, 0]], points[triangles[:, 1]], points[triangles[:, 2]]
    return triangles if np.cross(b - a, c - a)[:, 2].sum() > 0 else triangles[:, ::-1]


def fill(outer, inner):
    """Triangles between two rings, seen from the front. The points of the inner one count on from the outer one."""
    p = np.vstack([outer[:, :2], inner[:, :2]])
    turn_ = lambda q: (q[:, 0] * np.roll(q[:, 1], -1) - np.roll(q[:, 0], -1) * q[:, 1]).sum()
    o, n = np.arange(len(outer)), np.arange(len(inner)) + len(outer)
    o, n = o if turn_(p[o]) > 0 else o[::-1], n if turn_(p[n]) < 0 else n[::-1]
    gap = np.linalg.norm(p[o][:, None] - p[n][None], axis=2)
    i, j = np.unravel_index(gap.argmin(), gap.shape)
    path_ = list(np.roll(o, -i)) + [o[i]] + list(np.roll(n, -j)) + [n[j]]  # One line round both, over a bridge.
    area = lambda a, b, c: (b[..., 0] - a[..., 0]) * (c[..., 1] - a[..., 1]) - (c[..., 0] - a[..., 0]) * (b[..., 1] - a[..., 1])
    out = []
    while len(path_) > 2:
        q = p[path_]
        a, b, c = np.roll(q, 1, 0), q, np.roll(q, -1, 0)
        cost = np.where(area(a, b, c) > 1e-9, np.linalg.norm(c - a, axis=1), np.inf)  # The shortest cut first.
        for k in np.argsort(cost):
            if not np.isfinite(cost[k]):
                raise ValueError("The rings cross")
            d, e_, f = a[k], b[k], c[k]
            inside_ = (area(d, e_, q) > 1e-9) & (area(e_, f, q) > 1e-9) & (area(f, d, q) > -1e-9)
            if not inside_.any():
                break
        out.append((path_[k - 1], path_[k], path_[(k + 1) % len(path_)]))
        del path_[k]
    return np.array(out)


kept = {}
for side in "LR":
    face = halves[side][0]
    v, t = face.v, face.t
    # Take the old skin out, inside the ring and behind the lids.
    e = ((v[:, 0] - CENTRE[0]) / RING[0]) ** 2 + ((v[:, 1] - CENTRE[1]) / RING[1]) ** 2
    inside = (e < 1.09) & (v[:, 2] > -6)
    behind = (np.abs(v[:, 0]) < 16) & (np.abs(v[:, 1]) < 9) & (np.linalg.norm(v[:, :3], axis=1) < 17)
    gone = (inside | behind)[t].any(1)
    spot = {}
    key = np.array([spot.setdefault(tuple(np.round(p, 3)), i) for i, p in enumerate(v[:, :3])])  # Points on a seam of the picture count as one.
    while True:
        count = {}
        for a, b, c in key[t[gone]]:
            for q in ((a, b), (b, c), (c, a)):
                count[q] = count.get(q, 0) + 1
        starts = [a for (a, b) in count if (b, a) not in count]
        double = {a for a in starts if starts.count(a) > 1}  # Two holes that touch in one point become one.
        if not double:
            break
        gone |= np.isin(key[t], list(double)).any(1)
    kept[side] = np.nonzero(gone)[0]
    border = {a: b for (a, b) in count if (b, a) not in count}
    loops, left = [], dict(border)
    while left:
        start = next(iter(left))
        loop = [start]
        while loop[-1] in left:
            n = left.pop(loop[-1])
            if n == start:
                break
            loop.append(n)
        loops.append(loop)
    # The old skin ends behind the lids. Only the ring outside matters.
    loops = [l for l in loops if len(l) > 2]
    outer = max(loops, key=lambda l: np.ptp(v[l][:, 0]))
    print(side, "takes out", int(gone.sum()), "triangles. Rings of", [len(l) for l in loops], "points. Its edge has", len(outer))
    ring_points = v[outer]
    if cross(np.roll(ring_points[:, :2], -1, 0) - CENTRE, ring_points[:, :2] - CENTRE).sum() > 0:
        ring_points = ring_points[::-1]

    grid, turns, flat = lids(face)
    rows = len(grid)
    weights = bind(grid, turns)
    points = grid.reshape(-1, 3)
    triangles = facing(points[: len(skin_rows) * COLUMNS], sheet(len(skin_rows), COLUMNS, True))
    whole = sheet(rows, COLUMNS, True)
    if not np.array_equal(triangles[0], whole[0]):
        whole = whole[:, ::-1]
    n = normals(points, whole)
    soft = n.reshape(rows, COLUMNS, 3)  # Even light on the skin, without a hard line along a fold.
    for _ in range(6):
        part_ = soft[: len(skin_rows)]
        part_[1:-3] = (.5 * part_ + .125 * (np.roll(part_, 1, 1) + np.roll(part_, -1, 1) + np.roll(part_, 1, 0) + np.roll(part_, -1, 0)))[1:-3]
    # The rows in the old skin keep its light.
    was = face.at(points[: 6 * COLUMNS, :2])[:, 1:4]
    keep = np.repeat(np.clip(1 - np.arange(6) / 5, 0, 1), COLUMNS)[:, None]
    n[: 6 * COLUMNS] = mix(n[: 6 * COLUMNS], was, keep)
    n /= np.linalg.norm(n, axis=1, keepdims=True)
    rim_ring = np.column_stack([ring_points[:, :2], ring_points[:, 2] - DEEP])
    first = fill(rim_ring, grid[0])
    rest_ = len(rim_ring)
    all_points = np.vstack([rim_ring, points])
    all_normals = np.vstack([ring_points[:, 3:6], n])
    all_uv = np.vstack([to_uv(ring_points[:, :2], side), to_uv(flat.reshape(-1, 2), side)])
    w = weights.reshape(-1, 4)
    rim_brow = lift_of(ring_points[:, 0], ring_points[:, 1])
    shares_ = {"lid": np.append(np.zeros(rest_), w[:, 0]), "fold": np.append(np.zeros(rest_), w[:, 1]),
               "under": np.append(np.zeros(rest_), w[:, 2]), "brow": np.append(rim_brow, w[:, 3])}
    # A narrow hem below the old skin, so that no gap shows where the two meet.
    aside = rim_ring[:, :2] - CENTRE
    hem = rim_ring - ring_points[:, 3:6] * .12 + np.column_stack([aside / np.linalg.norm(aside, axis=1, keepdims=True), np.zeros(rest_)]) * .5
    all_points, all_normals = np.vstack([all_points, hem]), np.vstack([all_normals, ring_points[:, 3:6]])
    all_uv = np.vstack([all_uv, all_uv[:rest_]])
    shares_ = {k: np.append(x, x[:rest_]) for k, x in shares_.items()}
    a, b = np.arange(rest_), np.roll(np.arange(rest_), -1)
    o = len(all_points) - rest_
    seam = facing(all_points, np.vstack([np.column_stack([a, b, a + o]), np.column_stack([b, b + o, a + o])]))
    add("lids", side, all_points, all_normals, all_uv, shares_, np.vstack([first, whole + rest_, seam]))

    # The tear duct. Its colour is that of the wet edge.
    def pebble(middle, size, tilt, lean, uv_at, bumps):
        a, b = np.meshgrid(np.linspace(0, 2 * np.pi, 25)[:-1], np.linspace(0, np.pi, 13))
        p = np.stack([np.sin(b) * np.cos(a), np.sin(b) * np.sin(a), np.cos(b)], -1)
        p = p * (1 + bumps * np.sin(5 * a + 2) * np.sin(3 * b) * np.sin(b))[..., None] * size
        c, s = np.cos(tilt), np.sin(tilt)
        p = np.stack([p[..., 0] * c - p[..., 1] * s, p[..., 0] * s + p[..., 1] * c, p[..., 2]], -1)
        c, s = np.cos(lean), np.sin(lean)
        p = np.stack([p[..., 0] * c - p[..., 2] * s, p[..., 1], p[..., 0] * s + p[..., 2] * c], -1).reshape(-1, 3) + middle
        t_ = sheet(13, 24, True)
        n_ = normals(p, t_)
        if (n_ * (p - middle)).sum() < 0:
            t_, n_ = t_[:, ::-1], -n_
        flat_ = np.stack([np.cos(a) * .9, np.sin(a) * .22], -1).reshape(-1, 2) * np.sin(b).reshape(-1, 1) + uv_at
        add("lids", side, p, n_, to_uv(flat_, side), {}, t_)
    pebble([-11.35, -1.55, 9.0], [1.85, 1.0, 1.5], .16, -.45, [-9.9, -1.0], .05)

    # The ball. Its rings lie closer where the clear front begins.
    theta = np.concatenate([np.arcsin(np.linspace(0, 1, 20) * IRIS / BALL), np.radians(np.array([27.2, 28.8, 31, 34, 38, 43, 49, 56, 64, 73, 84, 98]))])
    spokes = 72
    limb = np.arcsin(IRIS / BALL)
    ball, ball_uv = [], []
    for q in theta:
        r = BALL * np.sin(q)
        z = cornea(r) if q <= limb + 1e-9 else BALL * np.cos(q)
        far_ = IRIS_UV * r / IRIS if q <= limb + 1e-9 else mix(IRIS_UV, .495, ((q - limb) / (theta[-1] - limb)) ** .82)
        for j in range(spokes):
            a = 2 * np.pi * j / spokes
            ball.append((r * np.cos(a), r * np.sin(a), z))
            ball_uv.append((.5 + far_ * np.cos(a), .5 - far_ * np.sin(a)))
    ball = np.array(ball)
    t_ = facing(ball, sheet(len(theta), spokes, True))
    a, b, c = ball[t_[:, 0]], ball[t_[:, 1]], ball[t_[:, 2]]
    t_ = t_[np.linalg.norm(np.cross(b - a, c - a), axis=1) > 1e-9]
    n_ = normals(ball, t_)
    n_[:spokes] = [0, 0, 1]
    add("eye", side, ball, n_, np.array(ball_uv), {"eye": np.ones(len(ball))}, t_)

    # A thin dark film on the ball along both lids: the shade that they and the lashes throw.
    for top in (True, False):
        cols = np.nonzero(above)[0][2:-2] if top else np.nonzero(~above)[0][2:-2]
        room = np.minimum(1, (upper_at(rim[cols, 0]) - lower_at(rim[cols, 0])) / 6)[:, None]
        film, film_uv = [], []
        for r, down in enumerate((-.7, 0, .5, 1.1, 1.9, 2.9, 4.2) if top else (-.7, 0, .3, .6, 1.0, 1.5, 2.1)):
            p2 = rim[cols] - away[cols] * down * room
            # High enough to stay in front of the clear part when the eye looks aside.
            film.append(np.column_stack([p2, cornea(np.maximum(np.hypot(p2[:, 0], p2[:, 1]) - 1.7, 0)) + .10]))
            film_uv.append(np.column_stack([np.full(len(cols), .25 if top else .75), np.full(len(cols), (r + .1) / 6.2)]))
        film, share = np.array(film).reshape(-1, 3), np.tile(reach[cols], 7)
        moves = {"lid": np.clip(2 * share - 1, 0, 1), "fold": 1 - np.abs(2 * share - 1)} if top else {"under": np.tile(under_reach[cols], 7)}
        add("shade", side, film, film / np.linalg.norm(film, axis=1, keepdims=True), np.array(film_uv).reshape(-1, 2), moves, facing(film, sheet(7, len(cols), False)))

    # ---- Lashes: curved spikes with three sides. They grow in uneven rows and lean together in groups.
    hair = np.random.default_rng(21 if side == "L" else 22)
    lines = np.cumsum(np.concatenate([[0], np.linalg.norm(np.diff(np.vstack([rim, rim[:1]]), axis=0), axis=1)]))
    P, N, T = [], [], []
    W = {k: [] for k in ("lid", "fold", "lash", "under")}
    for top, number, groups in ((True, 118, 31), (False, 52, 19)):
        a, b = (lines[0] + 2.6, lines[tip] - .3) if top else (lines[tip] + .8, lines[-1] - 5.0)
        heads = a + (b - a) * (np.arange(groups) + .5 + hair.uniform(-.38, .38, groups)) / groups
        long_ = hair.uniform(.72, 1.1, groups)
        for k in range(number):
            s = np.clip(a + (b - a) * (k + .5 + hair.uniform(-.7, .7)) / number, a, b)
            c = np.interp(s, lines[:-1], np.arange(COLUMNS))
            i, f = int(c) % COLUMNS, c % 1
            at = lambda q: q[i] * (1 - f) + q[(i + 1) % COLUMNS] * f
            m3, out2, e_r = at(rim3), np.append(at(away), 0), at(radial)
            u = np.clip((m3[0] + 13) / 25.6, 0, 1)
            group = int(np.argmin(np.abs(heads - s)))
            root = m3 + out2 * ROUND * hair.uniform(.05, .6) - e_r * hair.uniform(.05, .5)
            size = (mix(4.2, 7.6, smooth(0, .66, u)) * (1 - .2 * smooth(.9, 1, u)) if top else mix(1.9, 3.7, smooth(.05, .7, u)))
            size *= long_[group] * hair.uniform(.62, 1.05) if hair.random() > .12 else .5
            fan = mix(-.40, .80, u ** 1.2) + hair.normal(0, .05) if top else mix(-.35, .65, u) + hair.normal(0, .10)
            tip_pull = (heads[group] - s) * (.92 if top else .8) / size  # The tips of a group meet.
            aside = np.array([1, 0, 0.])
            along_ = np.append(at(tangent), 0)
            if top:  # Out and a little down, then up in a curl.
                begin, end = e_r - out2 * .42 + aside * fan * .6, e_r * .80 + out2 * hair.uniform(.62, 1.0) + aside * fan
            else:
                begin, end = e_r + out2 * .35 + aside * fan * .5, e_r * .75 + out2 * .80 + aside * fan * .8
            begin, end = begin / np.linalg.norm(begin), end / np.linalg.norm(end) + along_ * tip_pull * 1.6
            steps, here = 8, root.copy()
            wide = (.066 if top else .046) * hair.uniform(.8, 1.2)
            share, low_ = float(at(reach)) if top else 0, float(at(under_reach)) if not top else 0
            base = len(P)
            for q in range(steps):
                g = q / (steps - 1)
                d = mix(begin, end, g ** .9)
                d /= np.linalg.norm(d)
                if q:
                    here = here + d * size / (steps - 1)
                across = np.cross(d, e_r + .4 * out2)
                across /= np.linalg.norm(across)
                front = np.cross(across, d)
                front = front if front @ e_r > 0 else -front
                w_ = wide * (1 - g ** 1.5) + .010
                for turn_ in (90, 210, 330):
                    n_ = across * np.cos(np.radians(turn_)) + front * np.sin(np.radians(turn_))
                    P.append(here + n_ * w_)
                    N.append(n_)
                    hang = g ** 1.2
                    W["lid"].append(max(2 * share - 1, 0) * (1 - hang))
                    W["fold"].append(1 - abs(2 * share - 1) if top else 0)
                    W["lash"].append(max(2 * share - 1, 0) * hang)
                    W["under"].append(low_)
                if q:
                    for e_ in range(3):
                        o, n0, n1 = base + 3 * q, e_, (e_ + 1) % 3
                        T += [(o - 3 + n0, o + n0, o - 3 + n1), (o - 3 + n1, o + n0, o + n1)]
    add("lash", side, np.array(P), np.array(N), np.full((len(P), 2), .5), {k: np.array(x) for k, x in W.items()}, np.array(T))

listing = {}
for name, pieces in parts.items():
    for side, p, n, uv, w, t in pieces:
        k = f"{name}.{side}.{len([x for x in listing if x.startswith(name + '.' + side)])}"
        np.column_stack([p, n, uv, w]).astype("<f4").tofile(os.path.join(output, k + ".v"))
        t.astype("<u4").tofile(os.path.join(output, k + ".i"))
        listing[k] = {"part": name, "side": side, "points": len(p), "triangles": len(t)}
for side in "LR":
    kept[side].astype("<u4").tofile(os.path.join(output, f"gone.{side}"))
json.dump({"joints": JOINTS, "parts": listing}, open(os.path.join(output, "parts.json"), "w"))
for name in parts:
    print(name, sum(len(p[1]) for p in parts[name]), "points", sum(len(p[5]) for p in parts[name]), "triangles")
