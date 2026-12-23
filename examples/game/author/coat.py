# SPDX-License-Identifier: MIT
"""The clerk's coat: cut from flat patterns, sewn, dressed on the body and moved through the salute.

Every panel is a flat outline filled with even triangles, so the pattern gives the direction of the
weave. cloth.py lets the coat settle with the arms down and then follows the arms of salute.json,
which holds the joints as the game moves them. The settled coat is the mesh of the clerk. The coat
at a few moments of the salute becomes a set of shapes that the game blends by time, on top of the
same joints as before. Points are in the bind pose unless a name says posed.

The simulation takes minutes on a small computer, so cloth.bin holds its result. stored() reads it
and simulates again only if a script or the salute has changed since.
"""
from functools import cache
from hashlib import sha256
from math import cos, pi, sin, sqrt, tau
from pathlib import Path
import json
import zlib

import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree
from mathutils.geometry import delaunay_2d_cdt

import kit
from cloth import Cloth, Field, capsules, edges_of, spans
from kit import grid, smooth, spline, unit, wrap
from sleeve import Sleeve, faults

ARM = .205  # Half the distance between the shoulder joints.
STEP = .0078  # Length of a triangle's side.
# Seconds after the start of the salute at which the game holds a shape. The first and last are
# the settled coat.
MOMENTS = (.10, .20, .26, .32, .38, .45, .54, 1.30, 2.04, 2.14, 2.22, 2.30, 2.38, 2.48, 2.90)


# The figure under the coat -------------------------------------------------------------------
_height = [.826, .850, .862, .876, .935, 1.00, 1.06, 1.10, 1.135, 1.165, 1.187, 1.201, 1.211, 1.221, 1.232, 1.243, 1.252, 1.258]
_half = [.1330, .1290, .1312, .1346, .1400, .1480, .1550, .1610, .1700, .1850, .2020, .2130, .2130, .1960, .1690, .1370, .1050, .0840]
_depth = [.1010, .0985, .1005, .1040, .1095, .1180, .1245, .1255, .1215, .1140, .1060, .0990, .0940, .0890, .0840, .0790, .0745, .0700]
_table = spline(np.stack((_height, _half, _depth), -1), 24)
LOW, NECK = .8300, 1.2570


def torso(a, y, grow=0.):
    """The coat at an angle from the front and a height, before it settles."""
    w, d = np.interp(y, _table[:, 0], _table[:, 1]), np.interp(y, _table[:, 0], _table[:, 2])
    power = np.interp(y, [.83, 1., 1.19, 1.25], [2.3, 2.45, 2.4, 2.1])
    c, s = np.cos(a), np.sin(a)
    z, x = np.sign(c) * np.abs(c) ** (2 / power), np.sign(s) * np.abs(s) ** (2 / power)
    # A padded chest on both sides of the closure and shoulder blades behind.
    chest = .0110 * np.exp(-((y - 1.110) / .062) ** 2) * np.exp(-((np.abs(wrap(a)) - .46) / .34) ** 2)
    blade = .0040 * np.exp(-((y - 1.13) / .060) ** 2) * np.exp(-((np.abs(wrap(a)) - 2.5) / .35) ** 2)
    return (w + grow) * x, y, (d + grow + chest + blade) * z + .004


def figure(a, y):
    """The body inside, without the arms. The coat is wider at the shoulders, where they begin."""
    x, y, z = torso(a, y, -.0045)
    wide = np.interp(y, [1.10, 1.15, 1.18, 1.20, 1.22, 1.24, 1.26, 1.30], [.165, .158, .150, .138, .118, .098, .080, .070])
    return x * np.minimum(1, wide / np.interp(y, _table[:, 0], _table[:, 1])), y, z


def side(z, y):
    """The angle on the +X half whose depth is z."""
    a = np.linspace(.02, pi - .02, 900)
    _, _, q = torso(a, np.full(900, y))
    return np.interp(-z, -q, a)


# Arms at a moment ----------------------------------------------------------------------------
def quat_matrix(q):
    x, y, z, w = np.asarray(q, float) / np.linalg.norm(q)
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def product(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return np.array((aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz))


def slerp(a, b, t):
    a, b = np.asarray(a, float), np.asarray(b, float)
    dot = a @ b
    if dot < 0:
        b, dot = -b, -dot
    if dot > .9999:
        q = a + (b - a) * t
    else:
        w = np.arccos(dot)
        q = (np.sin((1 - t) * w) * a + np.sin(t * w) * b) / np.sin(w)
    return q / np.linalg.norm(q)


def about(rotation, bind, posed):
    m = np.eye(4)
    m[:3, :3] = rotation
    m[:3, 3] = posed - rotation @ bind
    return m


class Salute:
    """The joints of both arms, in the frame of the chest."""

    def __init__(self):
        data = json.loads((Path(__file__).with_name('salute.json')).read_text(encoding='utf8'))
        rows = np.array(data['rows'])
        self.time, self.raised = rows[:, 0], rows[:, 1]
        self.part = {n: rows[:, 2 + 7 * i:9 + 7 * i] for i, n in enumerate(data['names'])}

    def at(self, t):
        t = np.clip(t, self.time[0], self.time[-1])
        k = min(int(np.searchsorted(self.time, t, 'right')) - 1, len(self.time) - 2)
        f = (t - self.time[k]) / (self.time[k + 1] - self.time[k])
        out = {'Chest': np.eye(4)}
        still = np.array((0, 0, 0, 1.))
        for tag, s in (('L', 1), ('R', -1)):
            def joint(name):
                a, b = self.part[f'{name}.{tag}'][k], self.part[f'{name}.{tag}'][k + 1]
                return slerp(a[:4], b[:4], f), a[4:] + (b[4:] - a[4:]) * f
            shoulder, elbow, wrist = (np.array((ARM * s, y, 0)) for y in (1.18, .96, .80))
            q, p = joint('Arm')
            twist = np.array((0, q[1], 0, q[3]))
            twist = twist / np.linalg.norm(twist)
            swing = product(q, twist * (-1, -1, -1, 1))
            arm = about(quat_matrix(q), shoulder, p)
            out[f'Shoulder.{tag}'] = about(quat_matrix(swing), shoulder, p)
            out[f'Deltoid.{tag}'] = about(quat_matrix(slerp(still, swing, .5)), shoulder, p)
            out[f'Arm.{tag}'] = arm
            r, e = joint('Forearm')
            out[f'Forearm.{tag}'] = about(quat_matrix(r), elbow, e)
            bend = product(q * (-1, -1, -1, 1), r)
            out[f'Elbow.{tag}'] = arm @ about(quat_matrix(slerp(still, bend, .5)), elbow, elbow)
            r, e = joint('Glove')
            out[f'Glove.{tag}'] = about(quat_matrix(r), wrist, e)
        return out


def blended(weights, joints, count):
    """One 4 x 4 matrix a vertex."""
    out = np.zeros((count, 4, 4))
    for name, w in weights.items():
        out += np.asarray(w)[:, None, None] * joints[name]
    return out


def moved(m, p):
    return np.einsum('nij,nj->ni', m[:, :3, :3], p) + m[:, :3, 3]


def unmoved(m, p):
    return np.linalg.solve(m[:, :3, :3], (p - m[:, :3, 3])[..., None])[..., 0]


# Patterns ------------------------------------------------------------------------------------
def fill(outline, holes=(), lines=(), step=STEP):
    """Even triangles inside a flat outline. Points on the borders and lines stay as given and
    come first, in the order outline, holes, lines."""
    rings = [np.asarray(r, float) for r in (outline, *holes)]
    paths = [np.asarray(r, float) for r in lines]
    fixed = np.concatenate(rings + paths)
    borders, first = [], 0
    for r in rings:
        borders += [(first + i, first + (i + 1) % len(r)) for i in range(len(r))]
        first += len(r)
    for r in paths:
        borders += [(first + i, first + i + 1) for i in range(len(r) - 1)]
        first += len(r)

    def inside(p, ring):
        a, b = ring, np.roll(ring, -1, 0)
        up = (a[:, 1] > p[:, 1:2]) != (b[:, 1] > p[:, 1:2])
        x = a[:, 0] + (p[:, 1:2] - a[:, 1]) * (b[:, 0] - a[:, 0]) / np.where(b[:, 1] == a[:, 1], 1e-12, b[:, 1] - a[:, 1])
        return (up & (p[:, :1] < x)).sum(1) % 2 == 1
    low, high = rings[0].min(0), rings[0].max(0)
    rows = np.arange(low[1], high[1], step * sqrt(.75))
    middle = .5 * (low[0] + high[0])
    reach = int((high[0] - low[0]) / step / 2) + 2
    points = np.array([(middle + step * (i + .5 * (n % 2)), y) for n, y in enumerate(rows) for i in range(-reach, reach + 1)])
    keep = inside(points, rings[0])
    for h in rings[1:]:
        keep &= ~inside(points, h)
    points = points[keep]
    a, b = fixed[[i for i, _ in borders]], fixed[[j for _, j in borders]]
    way = b - a
    clear = np.ones(len(points), bool)
    for k in range(0, len(points), 512):
        p = points[k:k + 512, None]
        t = np.clip(((p - a) * way).sum(-1) / np.maximum((way * way).sum(-1), 1e-15), 0, 1)
        clear[k:k + 512] = np.linalg.norm(p - a - t[..., None] * way, axis=-1).min(1) > .55 * step
    points = np.concatenate((fixed, points[clear]))
    # Coordinates near 1 suit the tolerance of the triangulation.
    scale = 1 / (high - low).max()
    done = delaunay_2d_cdt([Vector(p) for p in ((points - low) * scale).tolist()], borders, [], 0, 1e-7)
    if len(done[0]) != len(points):
        raise RuntimeError(f'A pattern lost points: {len(points)} became {len(done[0])}')
    faces = np.array([[done[3][i][0] for i in f] for f in done[2]])
    centre = points[faces].mean(1)
    keep = inside(centre, rings[0])
    for h in rings[1:]:
        keep &= ~inside(centre, h)
    return points, faces[keep]


def even(path, step=STEP, closed=False, count=None):
    """Points at equal distances along a polyline."""
    p = np.asarray(path, float)
    if closed:
        p = np.concatenate((p, p[:1]))
    s = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))))
    n = count or max(2, int(round(s[-1] / step)))
    t = np.linspace(0, s[-1], n + 1)
    out = np.stack([np.interp(t, s, p[:, k]) for k in range(p.shape[1])], -1)
    return out[:-1] if closed else out


# The armhole is an upright oval on the side of the chest.
HOLE, LOOP = (.002, 1.1455, .0530, .0605), 46
BICEP = 1.0580


def armhole(q):
    """Height and depth of the armhole. q = 0 faces front, a quarter turn is the top."""
    return HOLE[0] + HOLE[2] * np.cos(q), HOLE[1] + HOLE[3] * np.sin(q)


def edge_x(y):
    """The front panel's border."""
    y = np.asarray(y, float)
    return np.where(y < 1.19, .0700 + .02 * (y - .87), .0764 - .20 * (y - 1.19))


class Body:
    """The chest pattern: x runs round the body from the middle of the front, y along it."""

    def __init__(self):
        self.y, self.a = np.linspace(LOW, NECK, 220), np.linspace(0, pi, 241)
        a, y = np.meshgrid(self.a, self.y)
        p = np.stack(torso(a, y), -1)
        self.around = np.concatenate((np.zeros((len(self.y), 1)), np.cumsum(np.linalg.norm(np.diff(p, axis=1), axis=-1), 1)), 1)
        self.radius = self.around[:, -1] / pi
        self.along = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=-1).mean(1))))

    def flat(self, a, y):
        a, y = np.broadcast_arrays(np.asarray(a, float), np.asarray(y, float))
        i = np.clip(np.interp(y, self.y, np.arange(len(self.y))), 0, len(self.y) - 1.001)
        j = np.clip(np.abs(a) / pi * 240, 0, 239.999)
        r, c = i.astype(int), j.astype(int)
        f, g = i - r, j - c
        s = (self.around[r, c] * (1 - g) + self.around[r, c + 1] * g) * (1 - f) + (self.around[r + 1, c] * (1 - g) + self.around[r + 1, c + 1] * g) * f
        return np.stack((np.sign(a) * s, np.interp(y, self.y, self.along)), -1)

    def solid(self, p):
        y = np.interp(p[:, 1], self.along, self.y)
        i = np.clip(np.interp(y, self.y, np.arange(len(self.y))), 0, len(self.y) - 1.001)
        out = np.empty(len(p))
        for n, (s, k) in enumerate(zip(p[:, 0], i)):
            r, f = int(k), k - int(k)
            out[n] = np.sign(s) * np.interp(abs(s), self.around[r] * (1 - f) + self.around[r + 1] * f, self.a)
        return out, y


def cut_body():
    body = Body()
    rows = np.interp(even(np.stack((0 * body.along, body.along), -1))[:, 1], body.along, body.y)
    left, right = body.flat(np.full(len(rows), -pi), rows), body.flat(np.full(len(rows), pi), rows)
    def level(y):
        n = int(round(tau * np.interp(y, body.y, body.radius) / STEP))
        return body.flat(np.linspace(-pi, pi, n + 1)[1:-1], np.full(n - 1, y))
    outline = np.concatenate((level(LOW), right, level(NECK)[::-1], left[::-1]))
    # Equal steps round the armhole in space.
    q = np.linspace(0, tau, 721)
    z, y = armhole(q)
    a = np.array([side(k, h) for k, h in zip(z, y)])
    ring = np.stack(torso(a, y), -1)
    s = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(ring, axis=0), axis=1))))
    turn = np.interp(np.arange(LOOP) / LOOP * s[-1], s, q)
    z, y = armhole(turn)
    a = np.array([side(k, h) for k, h in zip(z, y)])
    holes = [body.flat(a, y), body.flat(-a, y)]
    # Seams that the triangles must follow: the borders of the front panel.
    levels = np.linspace(LOW + .004, NECK - .004, int((NECK - LOW) / STEP))
    lines = []
    for sign in (1, -1):
        front = []
        for h in levels:
            t = np.linspace(0, 1.3, 300)
            x, _, _ = torso(t, np.full(300, h))
            front.append(np.interp(edge_x(h), x, t))
        lines.append(even(body.flat(sign * np.array(front), levels)))
    points, faces = fill(outline, holes, lines)
    a, y = body.solid(points)
    solid = np.stack(torso(a, y), -1)
    n = len(outline)
    count = len(level(LOW))
    right_ids = count + np.arange(len(rows))
    left_ids = n - 1 - np.arange(len(rows))
    hole_ids = [n + np.arange(LOOP), n + LOOP + np.arange(LOOP)]
    return dict(flat=points, faces=faces, solid=solid, a=a, y=y, sew=(right_ids, left_ids), holes=hole_ids, turn=turn, body=body)


def room(w, y, right):
    """How much longer than the figure the sleeve is cut: a gusset under the arm, a curve that
    follows the relaxed elbow, and room over the right elbow, which bends in the salute."""
    under = np.clip(-np.sin(w), 0, 1) ** 2 * smooth(.985, 1.045, y)
    back = -np.cos(w + .8)
    return .60 * under + (.13 * back + .34 * right * np.clip(back, 0, 1) ** 1.3) * np.exp(-((np.asarray(y) - .930) / .045) ** 2)


def cut_sleeve(sign, turn, ring):
    """ring holds the armhole in space at the angles turn, on the +X side."""
    cx, rx, rz = ARM + .0020, .0525, .0545
    end = .8340
    q = np.concatenate((turn, turn[:1] + tau))
    hole = np.concatenate((ring, ring[:1]))

    def rail(w):
        """From the ring round the upper arm to the armhole, for an angle in 0 to a full turn."""
        a = np.array((cx + rx * sin(w), BICEP, HOLE[0] + rz * cos(w)))
        b = np.array([np.interp(w % tau if w < q[0] else w, q, hole[:, k]) for k in range(3)])
        up = .5 + .5 * sin(w)
        t = np.linspace(0, 1, 60)[:, None]
        gap = np.linalg.norm(b - a)
        ta, tb = np.array((0, 1.10 * gap, 0)), np.array((-.75 * up, 1. - .25 * up, 0)) * gap
        return (2 * t ** 3 - 3 * t ** 2 + 1) * a + (t ** 3 - 2 * t ** 2 + t) * ta + (3 * t ** 2 - 2 * t ** 3) * b + (t ** 3 - t ** 2) * tb
    # The pattern is cut open under the arm.
    start = -.5 * pi
    around = rx * 1.02
    fan = np.linspace(start, start + tau, 145)
    rails = np.array([rail(w % tau) for w in fan])
    reach = np.linalg.norm(np.diff(rails, axis=1), axis=-1).sum(1)
    along = np.concatenate((np.zeros((len(fan), 1)), np.cumsum(np.linalg.norm(np.diff(rails, axis=1), axis=-1), 1)), 1)

    order = np.argsort((turn - start) % tau)
    w = start + (turn[order] - start) % tau
    first = order[0]
    # Repeat the lowest point of the armhole at both ends of the cap.
    w = np.concatenate((w, [w[0] + tau]))
    ids = np.concatenate((order, [first]))
    cap = np.stack(((w - start) * around, np.interp(w, fan, reach)), -1)
    drop = np.linspace(BICEP - end, 0, int(round((BICEP - end) / STEP)) + 1)[1:]
    low, high = cap[0], cap[-1]
    def edge(x, top):
        n = max(1, int(round((top + BICEP - end) / STEP)))
        return np.stack((np.full(n - 1, x), np.linspace(end - BICEP, top, n + 1)[1:-1]), -1)
    left, right = edge(low[0], low[1]), edge(high[0], high[1])
    n = int(round((high[0] - low[0]) / STEP))
    bottom = np.stack((np.linspace(low[0], high[0], n + 1), np.full(n + 1, end - BICEP)), -1)
    outline = np.concatenate((bottom, right, cap[::-1], left[::-1]))
    points, faces = fill(outline)
    w = start + points[:, 0] / around
    h = points[:, 1]
    # Radius of the tube below the ring round the upper arm.
    d = np.maximum(-h, 0)
    k = np.interp(d, [0, .05, .10, .15, .20, .24], [1, .985, .955, .925, .90, .90])
    # Soft folds run out from the front of the elbow, where the arm bends.
    bend, fold = np.abs(wrap(w)), 0
    for height, level, slope in ((.0036, .996, .030), (.0052, .966, .024), (.0050, .934, .016), (.0034, .902, .022)):
        fold = fold + height * np.exp(-((level - (BICEP + h) - slope * np.sin(w + .5) + .006 * bend) / .0120) ** 2) * np.exp(-(bend / 1.6) ** 2)
    solid = np.stack((cx + (rx * k + fold) * np.sin(w), BICEP + h, HOLE[0] + (rz * k + fold) * np.cos(w)), -1)
    tube = np.stack(((cx - ARM + rx * k * np.sin(w)) * sign, 0 * h, HOLE[0] + rz * k * np.cos(w)), -1)
    top = h > 0
    turned = start + (w - start) % tau  # The seam lies a little past a full turn.
    f = np.interp(turned, fan, np.arange(len(fan)))
    i = np.minimum(f.astype(int), len(fan) - 2)
    f = f - i
    for v in np.flatnonzero(top):
        p = 0
        for j, share in ((i[v], 1 - f[v]), (i[v] + 1, f[v])):
            t = h[v] / np.interp(turned[v], fan, reach) * reach[j]
            p = p + share * np.array([np.interp(t, along[j], rails[j, :, c]) for c in range(3)])
        solid[v] = p
    progress = np.where(top, h / np.interp(turned, fan, reach), 0)
    # The weave runs through the extra length.
    levels = np.linspace(0, 1, 65)[:, None]
    span = h - (end - BICEP)
    extra = room(w[None], end + levels * span, sign < 0).mean(0) * span
    flat = points + np.stack((0 * h, extra), -1)
    solid[:, 0] *= sign
    if sign < 0:
        faces = faces[:, ::-1]
    m = len(bottom)
    count = len(points[:len(outline)])
    cap_ids = m + len(right) + np.arange(len(cap))[::-1]  # In the order of w.
    left_ids = np.concatenate(([0], count - 1 - np.arange(len(left))))
    right_ids = np.concatenate(([m - 1], m + np.arange(len(right))))
    return dict(flat=flat, faces=faces, solid=solid, tube=tube, w=w, h=h, progress=progress, cap=(cap_ids, ids), sew=(right_ids, left_ids))


# Sewing --------------------------------------------------------------------------------------
class Coat:
    """Panels joined into one mesh. id_* gives the sewn vertex of every pattern point."""

    def __init__(self):
        b = cut_body()
        ring = b['solid'][b['holes'][0]]
        sleeves = {s: cut_sleeve(s, b['turn'], ring) for s in (1, -1)}
        count = len(b['flat'])
        ids = [np.arange(count)]
        ids[0][b['sew'][1]] = ids[0][b['sew'][0]]
        for n, s in enumerate((1, -1)):
            p = sleeves[s]
            mine = count + np.arange(len(p['flat']))
            mine[p['sew'][1]] = mine[p['sew'][0]]
            cap, ring_ids = p['cap']
            mine[cap] = b['holes'][n][ring_ids]
            ids.append(mine)
            count += len(p['flat'])
        flat = np.concatenate((b['flat'], sleeves[1]['flat'], sleeves[-1]['flat']))
        solid = np.concatenate((b['solid'], sleeves[1]['solid'], sleeves[-1]['solid']))
        every = np.concatenate(ids)
        used, place = np.unique(every, return_inverse=True)
        self.x = solid[used]
        self.panel_faces = [b['faces'], sleeves[1]['faces'], sleeves[-1]['faces']]
        sizes = np.cumsum([0, len(b['flat']), len(sleeves[1]['flat'])])
        self.faces, self.uv, self.panel = [], [], []
        for n, f in enumerate(self.panel_faces):
            f = f + sizes[n]
            self.faces.append(place[f])
            self.uv.append(flat[f])
            self.panel.append(np.full(len(f), n))
        self.faces, self.uv, self.panel = (np.concatenate(k) for k in (self.faces, self.uv, self.panel))
        n = len(self.x)
        # What each vertex knows of its pattern. Vertices of the armhole belong to the body.
        self.a, self.y, self.around = np.full(n, np.nan), self.x[:, 1].copy(), np.zeros(n)
        self.progress, self.w, self.sleeve = np.ones(n), np.zeros(n), np.zeros(n, int)
        self.tube = np.zeros((n, 3))  # Round the bone of the arm, below the armhole.
        where = place[sizes[0]:sizes[1]]
        self.a[where], self.y[where], self.around[where] = b['a'], b['y'], b['flat'][:, 0]
        for k, s in ((1, 1), (2, -1)):
            p = sleeves[s]
            where = place[sizes[k]:sizes[k] + len(p['flat'])]
            on = np.isnan(self.a[where])
            self.progress[where[on]], self.w[where[on]] = p['progress'][on], p['w'][on]
            self.sleeve[where[on]], self.tube[where[on]] = s, p['tube'][on]
        self.hole = {s: place[b['holes'][k]] for k, s in enumerate((1, -1))}
        self.weights = self.bind()
        print(f'Coat: {n} points, {len(self.faces)} triangles')

    @classmethod
    def read(cls, parts):
        """The coat from the parts that simulated() lists."""
        coat = cls.__new__(cls)
        for name in ('x', 'faces', 'uv', 'panel', 'a', 'y', 'around', 'progress', 'w', 'sleeve', 'tube'):
            setattr(coat, name, parts[name])
        coat.a = np.where(coat.sleeve == 0, coat.a, np.nan)
        coat.hole = {1: parts['hole'][0], -1: parts['hole'][1]}
        coat.weights = coat.bind()
        return coat

    def bind(self):
        n = len(self.x)
        out = {'Chest': np.zeros(n)}
        for s, tag in ((1, 'L'), (-1, 'R')):
            on = self.sleeve == s
            t, y = self.progress, self.x[:, 1]
            # Near the armhole the chest follows the shoulder a little.
            ring = self.x[self.hole[s]]
            near = np.sqrt(((self.x[:, None, 1:] - ring[None, :, 1:]) ** 2).sum(-1)).min(1)
            near = np.sqrt(near ** 2 + np.maximum(0, abs(ring[:, 0]).min() - s * self.x[:, 0]) ** 2)
            share = np.where(self.sleeve == 0, .42 * smooth(.070, 0, near) * (s * self.x[:, 0] > .05), 0)
            share = np.where(on, .42 + .58 * smooth(1, .30, t), share)
            full = np.where(on, smooth(.75, .05, t), 0)
            half = share - full * share
            full = full * share
            twisted = np.where(on, smooth(1.090, .985, y) * (t <= .3), 0)
            e = smooth(.997, .923, y) * on
            u, h, f = np.clip(1 - 2 * e, 0, 1), 1 - np.abs(2 * e - 1), np.clip(2 * e - 1, 0, 1)
            out[f'Deltoid.{tag}'] = half
            out[f'Shoulder.{tag}'] = full * (1 - twisted)
            out[f'Arm.{tag}'], out[f'Elbow.{tag}'], out[f'Forearm.{tag}'] = full * twisted * u, full * twisted * h, full * twisted * f
        out['Chest'] = 1 - sum(v for k, v in out.items() if k != 'Chest')
        return out

    def normals(self, x):
        p = x[self.faces]
        n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
        corner = self.faces.ravel()
        out = np.stack([np.bincount(corner, np.repeat(n[:, k], 3), len(x)) for k in range(3)], -1)
        return out / np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-12)


# Dressing and moving -------------------------------------------------------------------------
SLIP = .020  # The sleeve slides back from the wrist in the salute.
LIFT = .0056  # The front panel lies this high on the coat.
SHARP = .0010  # A point may stand this far out of the middle of its neighbours.


def dress(coat, salute, moments=MOMENTS):
    """Returns the settled coat and its shapes in the frame of the chest, one a moment."""
    return finish(coat, salute, simulate(coat, salute, moments), moments)


def simulate(coat, salute, moments=MOMENTS, small=12):
    """The raw cloth at each moment."""
    n = len(coat.x)
    edges, across = edges_of(coat.faces)
    x0 = coat.x
    # Where the collar, the belt and the cuffs hold the cloth.
    on = coat.sleeve != 0
    collar, waist, cuff = fastened(coat)
    held = np.flatnonzero(collar | waist | cuff)
    cloth = Cloth(x0, coat.faces, held)
    rest = np.linalg.norm(x0[edges[:, 0]] - x0[edges[:, 1]], axis=1)
    middle = .5 * (x0[edges[:, 0]] + x0[edges[:, 1]])
    way = np.abs(x0[edges[:, 0], 1] - x0[edges[:, 1], 1]) / rest
    body_edge = ~on[edges[:, 0]] & ~on[edges[:, 1]]
    # A little more cloth than the figure needs: above the belt, and along the sleeves.
    # The belt gathers the wider sides, so folds can run from the waist to a raised arm.
    outside = np.nan_to_num(np.abs(coat.a))[edges].mean(1)
    side = smooth(.62, .95, outside) * smooth(2.7, 2.2, outside) * smooth(1.10, .98, middle[:, 1])
    # A gusset under the arm and room over the elbow let the arm rise without stretching the wool.
    right = x0[edges[:, 0], 0] < 0
    more = .5 * (room(coat.w[edges[:, 0]], x0[edges[:, 0], 1], right) + room(coat.w[edges[:, 1]], x0[edges[:, 1], 1], right))
    ease = np.where(body_edge, .002 - .016 * way + .025 * side * (1 - way), way * (more - .010) + .004 * (1 - way))
    cloth.link(edges, rest * (1 + ease), 2e-8)
    bend = np.linalg.norm(x0[across[:, 0]] - x0[across[:, 1]], axis=1)
    far = spans(x0, edges)
    further = spans(x0, far)
    # The canvas in the front of the coat is stiffer than the wool of the sleeves.
    stiff = ~on[across[:, 0]] & ~on[across[:, 1]] & (np.cos(np.nan_to_num(coat.a[across[:, 0]])) > .55)
    cloth.link(across, bend, np.where(stiff, 6e-6, 1.2e-5))
    cloth.link(far, np.linalg.norm(x0[far[:, 0]] - x0[far[:, 1]], axis=1), np.where(on[far[:, 0]], 1.6e-5, 1.0e-5), push=True)
    cloth.link(further, .985 * np.linalg.norm(x0[further[:, 0]] - x0[further[:, 1]], axis=1), np.where(on[further[:, 0]], 8e-5, 3e-5), push=True)

    inner = grid(lambda u, v: figure(u * tau, LOW - .01 + (NECK + .03 - LOW + .01) * v), 72, 44, wrap=True)
    count = len(inner.v)
    points = np.concatenate((inner.v, [(0, LOW - .02, .004), (0, NECK + .03, .004)]))
    faces = [f for q in inner.faces for f in ((q[0], q[1], q[2]), (q[0], q[2], q[3]))]
    faces += [(count, (i + 1) % 72, i) for i in range(72)] + [(count + 1, count - 72 + i, count - 72 + (i + 1) % 72) for i in range(72)]
    field = Field(BVHTree.FromPolygons(points.tolist(), faces), (-.20, .80, -.17), (.20, 1.31, .18))
    # Upper arm and forearm, in the bind pose: ends and radii.
    limbs = [((0, 1.166, 0), (0, .965, .0), .0385, .0360, 'Arm'), ((0, .960, 0), (0, .80, 0), .0360, .0330, 'Forearm')]
    girdle = (.100, 1.208, 0)  # Joins the chest and the arm, so a raised arm leaves no hollow beside the neck.
    sides = [(s, tag, np.flatnonzero((coat.sleeve == s) | (~on & (s * x0[:, 0] > .070)))) for s, tag in ((1, 'L'), (-1, 'R'))]
    top = np.where(on, .0025, 0.)

    def rigid(t):
        joints = salute.at(t)
        limb = {}
        for s, tag in ((1, 'L'), (-1, 'R')):
            # Bulk in the bend of the elbow, so that the cloth there folds but never closes.
            shoulder, elbow, wrist = (joints[f'{j}.{tag}'][:3, :3] @ (s * ARM, y, 0) + joints[f'{j}.{tag}'][:3, 3] for j, y in (('Arm', 1.18), ('Arm', .96), ('Forearm', .80)))
            up, down = unit(shoulder - elbow), unit(wrist - elbow)
            shut = float(smooth(-.80, .15, up @ down))
            crook = elbow + unit(up + down) * .036 * shut if shut > 0 else elbow
            limb[tag] = [np.array([np.array((s * girdle[0], *girdle[1:])) + .6 * (joints[f'Arm.{tag}'][:3, :3] @ (s * ARM, 1.18, 0) + joints[f'Arm.{tag}'][:3, 3] - (s * ARM, 1.18, 0)) if k == 0 else joints[f'Arm.{tag}'][:3, :3] @ (s * ARM, *limbs[0][0][1:]) + joints[f'Arm.{tag}'][:3, 3]] +[joints[f'{j}.{tag}'][:3, :3] @ ((s * ARM, *e[1:])) + joints[f'{j}.{tag}'][:3, 3] for *ends, _, _, j in limbs for e in (ends[k],)] + [elbow if k == 0 else crook]) for k in (0, 1)]
        target = moved(blended(coat.weights, joints, n), x0 + np.where(cuff & (coat.sleeve < 0), SLIP * np.interp(t, salute.time, salute.raised), 0)[:, None] * (0, 1, 0))
        return limb, target
    ra, rb = np.array([.0350] + [k[2] for k in limbs] + [.030]), np.array([.0385] + [k[3] for k in limbs] + [.030])
    valence = np.bincount(edges.ravel(), minlength=n)
    weight = np.where(on, 1.5, 2.)  # The chest is lined and stands by itself.
    slack = np.where(on, .070, .010 + .035 * smooth(.055, .130, np.abs(x0[:, 0])))

    def solve(t0, t1, dt):
        (la, xa), (lb, xb) = rigid(t0), rigid(t1)

        def body(x, before, part):
            x[held] = (xa + (xb - xa) * part)[held]
            # Out of the chest. The sleeves rest on the coat, not in it.
            free = cloth.w > 0
            d, out = field(x)
            deep = np.maximum(top - d, 0) * free
            x += deep[:, None] * out
            grip = np.clip(deep * 60, 0, .35)[:, None]
            x -= grip * ((x - before) - np.einsum('ij,ij->i', x - before, out)[:, None] * out)
            for s, tag, near in sides:
                a, b = (la[tag][k] + (lb[tag][k] - la[tag][k]) * part for k in (0, 1))
                d, out, _ = capsules(x[near], a, b, ra, rb)
                deep = np.maximum(.0015 - d, 0) * free[near]
                x[near] += deep[:, None] * out
            # No thread strays far from its joint.
            goal = xa + (xb - xa) * part
            far = x - goal
            size = np.linalg.norm(far, axis=1)
            over = size > slack
            x[over] = goal[over] + far[over] * (slack[over] / size[over])[:, None]
            return x
        cloth.step(dt, small, body, gravity=weight)
        # Thick wool cannot close a crease to a slit. Round the sharpest corners a little.
        out, bent = hollow(coat, cloth.x, edges, valence)
        soft = np.maximum(0, 1 - SHARP / np.maximum(np.abs(bent), 1e-9)) * (cloth.w > 0) * .6
        cloth.x = cloth.x + (soft * bent)[:, None] * out

    start = np.array(moments[0])
    # Move the arms from the bind pose to the first pose by blending the targets.
    limb, target = rigid(start)
    cloth.x = target.copy()
    for k in range(75):
        solve(start, start, 1 / 60)
        if k < 45:
            cloth.v *= .90
    settled = cloth.x.copy()
    # Only the right side moves in the salute.
    cloth.hold(np.flatnonzero(x0[:, 0] > .050))
    sides.pop(0)
    cloth.keep_apart(np.flatnonzero((x0[:, 0] < -.09) & (x0[:, 1] > .85)), .0052)
    shapes = [settled]
    t = float(start)
    for goal in moments[1:-1]:
        while t < goal - 1e-6:
            step = min(1 / 90, goal - t)
            solve(t, t + step, step)
            t += step
        shapes.append(cloth.x.copy())
    return shapes + [settled]


def fastened(coat):
    """Where the collar, the belt and the cuffs hold the cloth."""
    on = coat.sleeve != 0
    return ~on & (coat.y > 1.2480), ~on & (coat.y < .8610), on & (coat.x[:, 1] < .8520)


def finish(coat, salute, shapes, moments=MOMENTS):
    """Take the grain out of the cloth, set the elbows in and press the long folds."""
    x0, on = coat.x, coat.sleeve != 0
    edges, _ = edges_of(coat.faces)
    valence = np.bincount(edges.ravel(), minlength=len(x0))
    collar, waist, cuff = fastened(coat)
    even_out = Evener(x0, coat.faces, edges)
    free = 1. * ~(collar | waist | cuff)
    limb = free * on * smooth(.75, .35, coat.progress)
    shapes = [even_out(polish(coat, x, edges, valence, free), limb, 26) for x in shapes]
    arms = [Sleeve(coat, s, ARM, coat.tube) for s in (1, -1)]
    for k, m in enumerate(moments):
        joints, slip = salute.at(m), SLIP * float(np.interp(m, salute.time, salute.raised))
        for arm in arms:
            shapes[k] = arm.bend(shapes[k], joints, slip if arm.sign < 0 else 0)
        # Where the swept sleeve runs into the simulated one.
        shapes[k] = even_out(shapes[k], limb * smooth(.965, 1.000, x0[:, 1]) * smooth(1.100, 1.060, x0[:, 1]), 10, steps=(.5,))
    normals = [coat.normals(x) for x in shapes]
    return [x + n * folds(coat, float(np.interp(m, salute.time, salute.raised)))[:, None] for m, x, n in zip(moments, shapes, normals)]


def hollow(coat, x, edges, valence):
    """The normal of each point, and how far its neighbours lie in front of it on average.
    Sideways differences only come from uneven triangles and would warp the weave."""
    mean = np.stack([np.bincount(edges[:, 0], x[edges[:, 1], k], len(x)) + np.bincount(edges[:, 1], x[edges[:, 0], k], len(x)) for k in range(3)], -1)
    out = coat.normals(x)
    return out, np.einsum('ij,ij->i', mean / valence[:, None] - x, out)


def polish(coat, x, edges, valence, free, rounds=10):
    """Remove the grain of the triangles but keep the volume (Taubin, 1995)."""
    for step in (.52, -.54) * rounds:
        out, bent = hollow(coat, x, edges, valence)
        x = x + (step * free * bent)[:, None] * out
    return x


class Evener:
    """Removes folds that are narrower than thick wool allows. Cotangent weights of the pattern
    leave its points where they are on the cloth."""

    def __init__(self, x0, faces, edges):
        self.edges, n = edges, len(x0)
        weight = np.zeros(len(edges))
        place = {tuple(e): k for k, e in enumerate(np.sort(edges, 1).tolist())}
        for k in range(3):
            i, j, o = faces[:, k], faces[:, (k + 1) % 3], faces[:, (k + 2) % 3]
            a, b = x0[i] - x0[o], x0[j] - x0[o]
            cot = np.einsum('ij,ij->i', a, b) / np.maximum(np.linalg.norm(np.cross(a, b), axis=1), 1e-12)
            np.add.at(weight, [place[p, q] if p < q else place[q, p] for p, q in zip(i.tolist(), j.tolist())], .5 * cot)
        self.weight = np.maximum(weight, .03)
        self.total = np.bincount(edges.ravel(), np.repeat(self.weight, 2), n)

    def around(self, points, rings):
        """The share of each vertex near the given ones, which falls to 0 over some rings."""
        i, j = self.edges.T
        share = np.zeros(len(self.total))
        share[points] = 1
        level = share.copy()
        for k in range(1, rings + 1):
            wider = share.copy()
            np.maximum.at(wider, i, share[j])
            np.maximum.at(wider, j, share[i])
            level = np.maximum(level, np.where((wider > 0) & (share == 0), 1 - k / (rings + 1), 0))
            share = wider
        return level

    def __call__(self, x, free, rounds, steps=(.52, -.54)):
        """Two steps keep the volume. One step draws the cloth tight."""
        i, j = self.edges.T
        for step in steps * rounds:
            mean = np.stack([np.bincount(i, self.weight * x[j, k], len(x)) + np.bincount(j, self.weight * x[i, k], len(x)) for k in range(3)], -1)
            x = x + (step * free)[:, None] * (mean / self.total[:, None] - x)
        return x


# Long folds from the armpit and the shoulder to the buttons and the belt: points on the pattern
# (distance round the body from the middle of the front, height), then how high and how wide.
PULLS = (
    ((-.150, 1.112), (-.112, 1.104), (-.066, 1.074), .0046, .0120),
    ((-.152, 1.092), (-.116, 1.050), (-.074, .984), .0050, .0145),
    ((-.166, 1.080), (-.146, 1.000), (-.112, .900), .0040, .0175),
    ((-.150, 1.214), (-.112, 1.176), (-.074, 1.146), .0042, .0125))


def folds(coat, raised):
    """Height of the folds that the solver's triangles are too large to form by themselves:
    gathers over the belt, and the pull of a raised right arm."""
    body = np.flatnonzero(coat.sleeve == 0)
    p = np.stack((coat.around[body], coat.y[body]), -1)
    out = np.zeros(len(coat.x))
    pulled = float(smooth(.30, 1, raised))

    def ridge(line, height, width, start=.12):
        q = spline(np.asarray(line, float), 24)
        d = p[:, None] - q[None]
        k = np.argmin((d * d).sum(-1), 1)
        way = np.gradient(q, axis=0)[k]
        way /= np.linalg.norm(way, axis=1, keepdims=True)
        d = d[np.arange(len(p)), k]
        across = d[:, 0] * way[:, 1] - d[:, 1] * way[:, 0]
        beyond = np.abs((d * way).sum(1))
        t = k / (len(q) - 1)
        size = height * smooth(0, start, t) * smooth(1, .45, t) * np.exp(-(beyond / width) ** 2)
        x = np.where(across < 0, across * 1.3, across) / width
        out[body] += size * (np.exp(-x * x) - .30 * np.exp(-(np.abs(x) - 1.7) ** 2))
    if pulled > 0:
        for *line, height, width in PULLS:
            ridge(line, height * pulled, width)
    for s in (-1, 1):
        for n, (x, rise) in enumerate(((.030, .030), (.054, .044), (.092, .058), (.118, .040), (.146, .062), (.176, .046), (.214, .060), (.250, .040))):
            loose = 1 - .75 * pulled * (s < 0)
            ridge(((s * x, .858), (s * (x + .004), .862 + .5 * rise), (s * (x + .012 - .006 * (n % 3)), .866 + rise)), .0019 * loose, .0095, start=.02)
    return out


# Tailoring -----------------------------------------------------------------------------------
BOARD_AT = (.0980, .1040, .0185)  # Where a shoulder board begins, its length and half width.


def sheet(u, v, du=0, dv=0):
    """The terms of a smooth sheet, or of its slope along u or v."""
    a = {0: (1 + 0 * u, u, u ** 2), 1: (0 * u, 1 + 0 * u, 2 * u)}[du]
    b = {0: (1 + 0 * v, v, v ** 2), 1: (0 * v, 1 + 0 * v, 2 * v)}[dv]
    return np.stack([p * q for p in a for q in b], -1)


def raised_border(y):
    """The front panel lies flat under the belt."""
    return .0014 + (LIFT - .0014) * smooth(.864, .892, np.asarray(y, float))


class Tailor:
    """Adds the coat and what is sewn to it to a skinned model, with one shape a moment. pressed
    says that the shapes went through a tailor before."""

    def __init__(self, coat, salute, posed, moments=MOMENTS, pressed=False):
        self.coat, self.posed, self.moments = coat, list(posed[:len(moments) - 1]), moments
        self.joints = [salute.at(t) for t in moments[:-1]]
        self.raised = [float(np.interp(t, salute.time, salute.raised)) for t in moments[:-1]]
        if not pressed:
            # The left side only follows its joints.
            still = coat.x[:, 0] > .0499
            first = blended(coat.weights, self.joints[0], len(coat.x))
            bind = unmoved(first, posed[0])
            for joints, x in zip(self.joints[1:], self.posed[1:]):
                x[still] = moved(blended(coat.weights, joints, len(x)), bind)[still]
            for s in (-1, 1):
                self.press(s)
            self.mend(salute)
        self.normals = [coat.normals(x) for x in self.posed]
        self.start = coat.normals(coat.x)
        self.tree = BVHTree.FromPolygons(coat.x.tolist(), coat.faces.tolist())
        self.names = [f'{t:.2f}' for t in moments[1:-1]]

    def check(self, salute, between=1):
        """The faults of both sleeves as the game draws them: at each shape and between two."""
        coat, n = self.coat, len(self.coat.x)
        sleeve = (coat.sleeve[coat.faces] != 0).any(1)
        bind = [unmoved(blended(coat.weights, j, n), x) for j, x in zip(self.joints, self.posed)]
        bind.append(bind[0])
        found = []
        for k in range(len(bind) - 1):
            for f in np.arange(between + 1) / (between + 1):
                t = self.moments[k] + (self.moments[k + 1] - self.moments[k]) * f
                x = moved(blended(coat.weights, salute.at(t), n), bind[k] + (bind[k + 1] - bind[k]) * f)
                found.append((t, k, f, *faults(x, coat.faces, sleeve)))
        return found

    def mend(self, salute, rounds=40):
        """Draw the cloth tight wherever a sleeve cuts through itself, until none does."""
        coat = self.coat
        even_out = Evener(coat.x, coat.faces, edges_of(coat.faces)[0])
        for turn in range(rounds):
            found = self.check(salute)
            if turn % 8 == 0 or not any(len(pairs) + len(flipped) for *_, pairs, flipped in found):
                print(f'Sleeves after {turn} repairs, crossing + turned triangles:', '; '.join(f'{t:.2f} s {len(p)} + {len(q)}' for t, _, _, p, q in found))
            touched = {}
            for _, k, f, pairs, flipped in found:
                points = coat.faces[np.concatenate((pairs.ravel(), flipped)).astype(int)].ravel()
                for shape in {k, (k + (f > 0)) % len(self.posed)}:
                    touched.setdefault(shape, []).append(points)
            clean = True
            for shape, points in touched.items():
                points = np.unique(np.concatenate(points))
                if len(points):
                    clean = False
                    share = even_out.around(points, 4 + turn // 8)
                    self.posed[shape] = even_out(self.posed[shape], share, 4, steps=(.5,))
            if clean:
                return
        raise RuntimeError('A sleeve of the coat still cuts through itself')

    def press(self, s):
        """The cloth under a shoulder board is stiff: it stays a smooth sheet in every pose."""
        x = self.coat.x
        u = (s * x[:, 0] - BOARD_AT[0]) / BOARD_AT[1]
        v = s * (x[:, 2] - .010 - .012 * u) / BOARD_AT[2]
        above = x[:, 1] > 1.165
        inside = above & (u > -.02) & (u < 1.02) & (np.abs(v) < 1.05)
        off = np.hypot(np.maximum(np.maximum(-u, u - 1), 0) * BOARD_AT[1], np.maximum(np.abs(v) - 1, 0) * BOARD_AT[2])
        share = smooth(.016, .001, off) * above
        near = np.flatnonzero(share > 0)
        q, r = np.clip(u[near], -.12, 1.12), np.clip(v[near], -1.7, 1.7)
        t, fit = sheet(u[inside], v[inside]), sheet(q, r)
        for posed in self.posed:
            k = np.linalg.lstsq(t, posed[inside], rcond=None)[0]
            normal = unit(np.cross(sheet(q, r, 0, 1) @ k, sheet(q, r, 1, 0) @ k)) * s
            normal *= np.sign(normal[:, 1:2].mean())
            high = np.einsum('ij,ij->i', posed[near] - fit @ k, normal)
            posed[near] -= normal * (high * share[near])[:, None]

    def shaped(self, mesh, weights, posed, corners=None, turns=None):
        """Store a mesh from its positions in every pose. corners holds normals per face corner
        in every pose. turns holds rotations per vertex from the first pose instead."""
        n = len(posed[0])
        mesh.weights = {k: np.asarray(w) for k, w in weights.items() if np.any(np.asarray(w) > 1e-4)}
        if corners is None:
            mesh.v = posed[0]
            first, tri, vertex = kit.corner_normals(mesh)
            corners = [np.einsum('nij,nj->ni', t[vertex], first) if t is not None else first for t in turns]
        else:
            tri, vertex = np.arange(3 * len(mesh.faces)), np.asarray(mesh.faces).ravel()
        shapes = []
        for joints, x, normal in zip(self.joints, posed, corners):
            m = blended(mesh.weights, joints, n)
            shapes.append((unmoved(m, x), unit(np.einsum('nji,nj->ni', m[vertex][:, :3, :3], normal))))
        mesh.v = shapes[0][0]
        mesh.corners = (shapes[0][1], tri, vertex)
        mesh.shapes = shapes[1:]
        mesh.posed = posed
        return mesh

    def fixed(self, mesh, joint, slide=None):
        """A rigid piece on one joint. slide moves it along Y as the hand is raised."""
        n = len(mesh.v)
        first, tri, vertex = kit.corner_normals(mesh)
        mesh.corners = (first, tri, vertex)
        mesh.weights = {joint: np.ones(n)}
        mesh.shapes = [(mesh.v + np.array((0, (slide or 0) * r, 0)), first) for r in self.raised[1:]]
        mesh.posed = [moved(np.broadcast_to(j[joint], (n, 4, 4)), mesh.v + np.array((0, (slide or 0) * r, 0))) for j, r in zip(self.joints, self.raised)]
        return mesh

    # Places on the cloth ---------------------------------------------------------------------
    def find(self, points):
        """The triangle below each point of the unworn coat, its shares and the offset there."""
        tri, share, local = np.empty(len(points), int), np.empty((len(points), 3)), np.empty((len(points), 3))
        f = self.coat.faces
        for i, p in enumerate(points):
            where, _, k, _ = self.tree.find_nearest(p)
            a, b, c = self.coat.x[f[k]]
            v0, v1, v2 = b - a, c - a, np.array(where) - a
            d00, d01, d11, d20, d21 = v0 @ v0, v0 @ v1, v1 @ v1, v2 @ v0, v2 @ v1
            low = d00 * d11 - d01 * d01
            v, w = (d11 * d20 - d01 * d21) / low, (d00 * d21 - d01 * d20) / low
            tri[i], share[i] = k, (1 - v - w, v, w)
        frames, base = self.frames(self.coat.x, self.start, tri, share)
        local = np.einsum('nji,nj->ni', frames, points - base)
        return tri, share, local

    def frames(self, x, normals, tri, share):
        f = self.coat.faces[tri]
        base = np.einsum('nk,nkj->nj', share, x[f])
        n = unit(np.einsum('nk,nkj->nj', share, normals[f]))
        t = x[f[:, 1]] - x[f[:, 0]]
        t = unit(t - n * np.einsum('ij,ij->i', t, n)[:, None])
        return np.stack((t, np.cross(n, t), n), -1), base

    def weights(self, tri, share):
        f = self.coat.faces[tri]
        return {k: np.einsum('nk,nk->n', share, np.asarray(w)[f]) for k, w in self.coat.weights.items()}

    def follow(self, mesh):
        """Bend a piece with the cloth below it."""
        tri, share, local = self.find(mesh.v)
        posed, turns, first = [], [], None
        for x, n in zip(self.posed, self.normals):
            frames, base = self.frames(x, n, tri, share)
            posed.append(base + np.einsum('nij,nj->ni', frames, local))
            first = frames if first is None else first
            turns.append(np.einsum('nij,nkj->nik', frames, first))
        return self.shaped(mesh, self.weights(tri, share), posed, turns=turns)

    def patch(self, centre, radius):
        """How the cloth around a point turns and moves: a rotation and a shift for each pose."""
        d = np.linalg.norm(self.coat.x - centre, axis=1)
        k = np.argsort(d)[:max(8, int((d < radius).sum()))]
        a = self.coat.x[k]
        out = []
        for x in self.posed:
            b = x[k]
            u, _, v = np.linalg.svd((a - a.mean(0)).T @ (b - b.mean(0)))
            r = v.T @ np.diag((1, 1, np.sign(np.linalg.det(v.T @ u.T)))) @ u.T
            out.append((r, b.mean(0) - r @ a.mean(0)))
        return out, {n: float(np.mean(np.asarray(w)[k])) for n, w in self.coat.weights.items()}

    def carry(self, meshes, moves, weights):
        """Move stiff pieces with one rotation and shift for each pose."""
        out = []
        for mesh in meshes:
            n = len(mesh.v)
            start = mesh.v.copy()
            posed = [start @ r.T + t for r, t in moves]
            turns = [np.broadcast_to(r @ moves[0][0].T, (n, 3, 3)) for r, _ in moves]
            out.append(self.shaped(mesh, {k: np.full(n, w) for k, w in weights.items()}, posed, turns=turns))
        return out

    def lay(self, meshes, places, size):
        """Lay stiff, bendable pieces on the cloth in every pose. A piece is drawn flat: x from 0
        to size[0] and z from -size[1] to size[1], with y up. places are the points of the
        unworn coat below a regular sheet of that size, shaped (along, across, 3)."""
        rows, columns = places.shape[:2]
        tri, share, _ = self.find(places.reshape(-1, 3))
        u, v = np.meshgrid(np.linspace(0, 1, rows), np.linspace(-1, 1, columns), indexing='ij')
        terms = sheet
        t = terms(u.ravel(), v.ravel())
        f = self.coat.faces[tri]
        w = self.weights(tri, share)
        weights = {k: float(np.mean(x)) for k, x in w.items()}
        sheets = []
        for x in self.posed:
            p = np.einsum('nk,nkj->nj', share, x[f])
            k = np.linalg.lstsq(t, p, rcond=None)[0]
            normal = unit(np.cross(terms(u.ravel(), v.ravel(), 0, 1) @ k, terms(u.ravel(), v.ravel(), 1, 0) @ k))
            rise = np.quantile(np.einsum('ij,ij->i', p - t @ k, normal), .60)
            sheets.append((k, rise))
        out = []
        for mesh in meshes:
            n = len(mesh.v)
            a, b, h = mesh.v[:, 0] / size[0], mesh.v[:, 2] / size[1], mesh.v[:, 1]
            posed, frames = [], []
            for k, rise in sheets:
                # Past the ends of the sheet the piece runs straight on.
                q, r = np.clip(a, 0, 1), np.clip(b, -1, 1)
                along, across = terms(q, r, 1, 0) @ k, terms(q, r, 0, 1) @ k
                normal = unit(np.cross(across, along))
                posed.append(terms(q, r) @ k + along * (a - q)[:, None] + across * (b - r)[:, None] + normal * (h + rise)[:, None])
                way = unit(along)
                frames.append(np.stack((way, normal, np.cross(way, normal)), -1))
            turns = [np.einsum('nij,nkj->nik', x, frames[0]) for x in frames]
            out.append(self.shaped(mesh, {k: np.full(n, w) for k, w in weights.items()}, posed, turns=turns))
        return out

    # The coat --------------------------------------------------------------------------------
    def cloth(self, buttons=()):
        """The panels, with a seam at the armholes and a front panel that lies on top."""
        c = self.coat
        f = c.faces
        body = c.panel == 0
        centre = c.x[f].mean(1)
        height = c.y[f].mean(1)
        border = edge_x(height)
        front = body & (np.abs(centre[:, 0]) < border) & (centre[:, 2] > 0)
        layers = [np.where(front, 3, c.panel) == k for k in range(4)]
        seam = np.zeros(len(c.x))
        for ring in c.hole.values():
            seam[ring] = 1
        states = []
        for x, n in zip(self.posed, self.normals):
            states.append((x - n * (.0016 * seam)[:, None], n))
        out = []
        for k, pick in enumerate(layers):
            faces = f[pick]
            used, faces = np.unique(faces, return_inverse=True)
            faces = faces.reshape(-1, 3)
            lift = raised_border(c.y[used]) if k == 3 else 0.
            pull = np.zeros(len(used))
            if k == 3:
                # The buttons sit in shallow dents, with a short pull towards the border.
                for bx, by in buttons:
                    dx, dy = c.x[used, 0] - bx, c.x[used, 1] - by
                    pull -= .0024 * np.exp(-(dx * dx + dy * dy) / .011 ** 2)
                    outward = dx * np.sign(bx)
                    pull += .0022 * np.exp(-((dy + .10 * outward) / .0075) ** 2) * smooth(.003, .008, outward) * smooth(.017, .010, outward)
            posed, corners = [], []
            for x, n in states:
                p = x[used] + n[used] * (lift + pull)[:, None]
                q = p[faces]
                own = np.zeros_like(p)
                across = np.cross(q[:, 1] - q[:, 0], q[:, 2] - q[:, 0])
                for j in range(3):
                    np.add.at(own, faces[:, j], across)
                own = unit(own)
                soft = unit(own + (.35 + 3 * seam[used])[:, None] * n[used]) if k != 3 else own
                posed.append(p)
                corners.append(soft[faces.ravel()])
            uv = [[tuple(t) for t in tri] for tri in c.uv[pick]]
            mesh = kit.Mesh(posed[0], faces, uv, 180)
            weights = {n: np.asarray(w)[used] for n, w in c.weights.items()}
            out.append(self.shaped(mesh, weights, posed, corners=corners))
            if k < 3:
                out[-1].points = used
        # The rolled border of the front panel.
        edges = {}
        for tri in f[front]:
            for a, b in ((0, 1), (1, 2), (2, 0)):
                i, j = int(tri[a]), int(tri[b])
                edges[(i, j)] = edges.get((i, j), 0) + 1
        rim = [(i, j) for i, j in edges if (j, i) not in edges]
        rim = [(i, j) for i, j in rim if LOW + .002 < min(c.y[i], c.y[j]) and max(c.y[i], c.y[j]) < NECK - .002]
        used = sorted({i for e in rim for i in e})
        place = {v: k for k, v in enumerate(used)}
        used = np.array(used)
        # Its thickness, and the piping that is sewn into the edge.
        out += [self.trim(rim, used, place, states, p) for p in (
            ((0., -.0004), (0., .0010), (-.0014, .0016), (-.0040, .0016), (-.0070, .0012)),
            ((-.0006, -.0022), (.0010, -.0019), (.0017, -.0008), (.0017, .0006), (.0010, .0018), (-.0004, .0024), (-.0016, .0020)))]
        # Shade beside the raised border. occlude() multiplies it with what it finds.
        out[0].tone = np.where(np.isin(np.unique(f[layers[0]]), used), .45, 1.)
        return out

    def trim(self, rim, used, place, states, profile):
        """Sweep a profile (height above the panel, distance outward) along its border."""
        c = self.coat
        lift = raised_border(c.y[used])
        rows = len(profile)
        faces, uv = [], []
        for i, j in rim:
            for r in range(rows - 1):
                a, b = place[i] * rows + r, place[j] * rows + r
                faces.append((b, a, a + 1, b + 1))
                uv.append([(c.y[j], r * .0015), (c.y[i], r * .0015), (c.y[i], (r + 1) * .0015), (c.y[j], (r + 1) * .0015)])
        posed, frames = [], []
        for x, n in states:
            way = np.zeros((len(used), 3))
            for i, j in rim:
                e = unit(x[j] - x[i])
                way[place[i]] += e
                way[place[j]] += e
            nn = n[used]
            way = unit(way - nn * np.einsum('ij,ij->i', way, nn)[:, None])
            out_ = np.cross(way, nn)
            posed.append(np.stack([x[used] + nn * (lift + up)[:, None] + out_ * o for up, o in profile], 1).reshape(-1, 3))
            frames.append(np.repeat(np.stack((way, out_, nn), -1), rows, 0))
        mesh = kit.Mesh(posed[0], faces, uv, 80)
        weights = {n: np.repeat(np.asarray(w)[used], rows) for n, w in c.weights.items()}
        return self.shaped(mesh, weights, posed, turns=[np.einsum('nij,nkj->nik', t, frames[0]) for t in frames])


# Below the belt ------------------------------------------------------------------------------
class Skirt:
    """The part below the belt: one panel wrapped round the hips that closes on the right front.
    It hangs from the belt over the hips and thighs until it comes to rest."""
    TOP, HEM = .8480, .6560

    def __init__(self, hung=None, columns=150, rows=25):
        self.columns, self.rows = columns, rows
        # From the outer edge on the right front, across the front to the left and round the back.
        self.first, self.last = -.52, tau - .10
        u, v = np.meshgrid(np.linspace(0, 1, columns + 1), np.linspace(0, 1, rows + 1))
        a = self.first + (self.last - self.first) * u
        self.outer = smooth(.55, .30, a) * .0044  # The upper layer of the closure.
        w, d = .1285 + .0460 * v ** .85, .0965 + .0490 * v ** .85
        side = np.abs(np.sin(a)) ** 2
        wave = v ** .8 * (.0062 * np.sin(8 * a + .4) * (.25 + .75 * side) + .0030 * np.sin(13 * a + 1.1) + .0060 * np.sin(5 * a) * (np.cos(a) < -.3))
        power = 2.3
        c, s = np.cos(a), np.sin(a)
        z, x = np.sign(c) * np.abs(c) ** (2 / power), np.sign(s) * np.abs(s) ** (2 / power)
        g = self.outer + wave
        p = np.stack(((w + g) * x, self.TOP - (self.TOP - self.HEM) * v, (d + g) * z + .004), -1)
        self.a, self.v = a, v
        k = np.arange((rows + 1) * (columns + 1)).reshape(rows + 1, columns + 1)
        q = np.stack((k[1:, :-1], k[1:, 1:], k[:-1, 1:], k[:-1, :-1]), -1).reshape(-1, 4)
        odd = (np.add.outer(np.arange(rows), np.arange(columns)).ravel() % 2 == 1)[:, None]
        faces = np.concatenate((np.where(odd, q[:, (0, 1, 2)], q[:, (0, 1, 3)]), np.where(odd, q[:, (0, 2, 3)], q[:, (1, 2, 3)])))
        self.faces = faces
        self.p = self.drape(p.reshape(-1, 3)).reshape(p.shape) if hung is None else hung

    def drape(self, x0):
        edges, across = edges_of(self.faces)
        held = np.flatnonzero(self.v.ravel() < 1.5 / self.rows)
        cloth = Cloth(x0, self.faces, held)
        length = lambda e: np.linalg.norm(x0[e[:, 0]] - x0[e[:, 1]], axis=1)
        far = spans(x0, edges)
        further = spans(x0, far)
        cloth.link(edges, length(edges), 2e-8)
        cloth.link(across, length(across), 1.2e-5)
        cloth.link(far, length(far), 1.0e-5, push=True)
        cloth.link(further, .985 * length(further), 3e-5, push=True)
        layer = self.outer.ravel()
        a = np.array([(-.060, .800, 0), (-.088, .790, 0), (.088, .790, 0), (0, .835, .004)])
        b = np.array([(.060, .800, 0), (-.088, .470, 0), (.088, .470, 0), (0, .800, .004)])
        ra, rb = np.array([.080, .0670, .0670, .088]), np.array([.080, .0600, .0600, .084])

        def body(x, before, part):
            x[held] = x0[held]
            d, out, _ = capsules(x, a, b, ra, rb, .012)
            deep = np.maximum(layer + .001 - d, 0) * (cloth.w > 0)
            return x + deep[:, None] * out
        for k in range(110):
            cloth.step(1 / 60, 10, body)
            if k < 60:
                cloth.v *= .92
        return cloth.x

    def weights(self, p):
        x, y = p[:, 0], p[:, 1]
        swing = .86 * smooth(.812, .700, y)
        left = smooth(-.060, .060, x)
        belt = smooth(.800, .838, y)  # The belt turns with the chest.
        return {'Chest': belt, 'Pelvis': (1 - swing) * (1 - belt), 'Thigh.L': swing * left * (1 - belt), 'Thigh.R': swing * (1 - left) * (1 - belt)}

    def normals(self):
        q = self.p.reshape(-1, 3)[self.faces]
        n = np.zeros((self.p.size // 3, 3))
        across = np.cross(q[:, 1] - q[:, 0], q[:, 2] - q[:, 0])
        for k in range(3):
            np.add.at(n, self.faces[:, k], across)
        return unit(n).reshape(self.p.shape)

    def around(self, a, y):
        """Row and column for an angle and a height, as fractions."""
        return (self.TOP - np.asarray(y)) / (self.TOP - self.HEM) * self.rows, (np.asarray(a) - self.first) / (self.last - self.first) * self.columns

    def sample(self, field, i, j):
        i, j = np.clip(i, 0, self.rows - 1e-6), np.clip(j, 0, self.columns - 1e-6)
        r, c = i.astype(int), j.astype(int)
        f, g = (i - r)[..., None], (j - c)[..., None]
        return (field[r, c] * (1 - f) + field[r + 1, c] * f) * (1 - g) + (field[r, c + 1] * (1 - f) + field[r + 1, c + 1] * f) * g

    def place(self, mesh, a, y, lean=0.):
        """Lay a flat piece, drawn in XY, on the cloth around an angle and a height."""
        n = self.normals()
        width = np.linalg.norm(np.diff(self.p, axis=1), axis=-1).mean()
        i, j = self.around(a if a > self.first else a + tau, y)
        s = 1 if sin(a) >= 0 else -1
        x, h = mesh.v[:, 0] * cos(lean) - mesh.v[:, 1] * sin(lean), mesh.v[:, 0] * sin(lean) + mesh.v[:, 1] * cos(lean)
        i, j = i - h / (self.TOP - self.HEM) * self.rows, j + x / width
        mesh.v = self.sample(self.p, i, j) + unit(self.sample(n, i, j)) * mesh.v[:, 2:3]
        mesh.weights = self.weights(mesh.v)
        return mesh

    def meshes(self):
        """The cloth, its turned hem and front edge."""
        n = self.normals()
        p = self.p.reshape(-1, 3)
        step = np.linalg.norm(np.diff(self.p[-6], axis=0), axis=-1)
        across = np.concatenate(([0], np.cumsum(step)))
        flat = np.stack((np.tile(across, self.rows + 1), np.repeat(-np.arange(self.rows + 1) * (self.TOP - self.HEM) / self.rows, self.columns + 1)), -1)
        cloth = kit.Mesh(p, self.faces, [[tuple(flat[i]) for i in f] for f in self.faces], 180)
        out = [cloth]
        profile = ((.0, 0.), (-.0004, .0010), (-.0014, .0014), (-.0024, .0008), (-.0026, -.0060), (-.0026, -.0340))
        for line, normal, inward in ((self.p[-1], n[-1], unit(self.p[-2] - self.p[-1])), (self.p[:, 0], n[:, 0], unit(self.p[:, 1] - self.p[:, 0]))):
            rows = np.stack([line + normal * up - inward * o for up, o in profile])
            count = len(line)
            faces, uv = [], []
            for r in range(len(profile) - 1):
                for i in range(count - 1):
                    faces.append((r * count + i, (r + 1) * count + i, (r + 1) * count + i + 1, r * count + i + 1))
                    uv.append([(i * STEP, r * .002), (i * STEP, (r + 1) * .002), (i * STEP + STEP, (r + 1) * .002), (i * STEP + STEP, r * .002)])
            out.append(kit.Mesh(rows.reshape(-1, 3), faces, uv, 180))
        for m in out:
            m.weights = self.weights(m.v)
        return out


# The stored cloth ----------------------------------------------------------------------------
STORED = Path(__file__).with_name('cloth.bin')
FINE = 2. ** 20  # Stored steps in a metre.


def recipe():
    """The checksum of everything the simulation reads. Line endings do not count."""
    files = ('cloth.py', 'coat.py', 'kit.py', 'salute.json', 'sleeve.py')
    return sha256(b''.join(Path(__file__).with_name(f).read_bytes().replace(b'\r\n', b'\n') for f in files)).hexdigest()


def simulated():
    """Cut, dress and press the cloth. This is the slow part."""
    cut, salute = Coat(), Salute()
    posed = Tailor(cut, salute, dress(cut, salute)).posed
    return dict(x=cut.x, faces=cut.faces, uv=cut.uv, panel=cut.panel, a=np.nan_to_num(cut.a), y=cut.y, around=cut.around,
                progress=cut.progress, w=cut.w, sleeve=cut.sleeve, tube=cut.tube, hole=[cut.hole[1], cut.hole[-1]],
                posed=np.stack(posed), skirt=Skirt().p)


def pack(parts):
    """One line that names the arrays, then their values in whole steps. The differences between
    rows, sorted by byte, are what compresses best."""
    head, body = [], []
    for name, values in parts.items():
        values = np.asarray(values)
        real = values.dtype.kind == 'f'
        rows = np.rint(values * FINE if real else values).astype('<i4')
        head.append([name, real, rows.shape])
        change = np.concatenate((rows[:1], rows[1:] - rows[:-1]))
        body.append(np.ascontiguousarray(change).view('u1').reshape(-1, 4).T.tobytes())
    return json.dumps(head).encode() + b'\n' + zlib.compress(b''.join(body), 9)


def unpack(data):
    head, _, body = data.partition(b'\n')
    body, first, parts = np.frombuffer(zlib.decompress(body), 'u1'), 0, {}
    for name, real, shape in json.loads(head):
        size = 4 * int(np.prod(shape))
        change = np.ascontiguousarray(body[first:first + size].reshape(4, -1).T).view('<i4').reshape(shape)
        rows = np.cumsum(change, axis=0, dtype='<i4')
        parts[name] = rows / FINE if real else rows.astype(int)
        first += size
    return parts


def store():
    """Simulate the cloth and keep it. build.mjs --cloth calls this."""
    STORED.write_bytes(recipe().encode() + b'\n' + pack(simulated()))
    print(f'Stored {STORED.name}, {STORED.stat().st_size} bytes')


@cache
def stored():
    """The parts of simulated(). A fresh simulation is rounded in the same way, so both give the same clerk."""
    key, _, data = STORED.read_bytes().partition(b'\n') if STORED.exists() else (b'', b'', b'')
    if key.decode() != recipe():
        print('cloth.bin is older than the scripts. Simulating the cloth takes a few minutes. Run build.mjs with --cloth to store it.')
        data = pack(simulated())
    return unpack(data)
