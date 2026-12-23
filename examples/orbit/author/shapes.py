# SPDX-License-Identifier: MIT
"""Small modelling kit for lagoon.py. Pure Python lists until a model is finished.

Z is up and +X is forward, in game units. Every face keeps its own material, colour and
UVs, so painted bands stay sharp. `finish` adds corner normals and ambient occlusion."""
import math
import random

import bpy
from mathutils import Matrix, Vector, noise
from mathutils.bvhtree import BVHTree

TAU = 2 * math.pi


def rgb(code):
    """sRGB 0xRRGGBB to linear."""
    c = [((code >> s) & 255) / 255 for s in (16, 8, 0)]
    return tuple(x / 12.92 if x <= .04045 else ((x + .055) / 1.055) ** 2.4 for x in c)


def mix(a, b, t):
    t = min(1., max(0., t))
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def smooth(a, b, x):
    t = min(1., max(0., (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def fbm(p, octaves=4):
    return noise.fractal(Vector(p), 1., 2., octaves, noise_basis="PERLIN_ORIGINAL")


class Shape:
    def __init__(self):
        self.v, self.f, self.uv, self.col, self.mat = [], [], [], [], []

    def add(self, other, m=None):
        """Appends another shape through a transform."""
        base = len(self.v)
        self.v += [m @ p for p in other.v] if m else other.v
        flip = m is not None and m.to_3x3().determinant() < 0
        for f, uv in zip(other.f, other.uv):
            f = [i + base for i in f]
            self.f.append(f[::-1] if flip else f)
            self.uv.append(uv[::-1] if flip else uv)
        self.col += [c[::-1] if flip and isinstance(c, list) else c for c in other.col]
        self.mat += other.mat
        return self

    def face(self, ids, uv, col, mat):
        self.f.append(list(ids))
        self.uv.append(list(uv))
        self.col.append(col)
        self.mat.append(mat)

    def shade(self, f):
        """Recolours each corner from its own place, for gradients without steps."""
        for i, ids in enumerate(self.f):
            self.col[i] = [f(self.v[j], self.col[i]) for j in ids]
        return self

    def paint(self, f):
        """Recolours each face from its centre and colour."""
        for i, ids in enumerate(self.f):
            c = sum((self.v[j] for j in ids), Vector()) / len(ids)
            self.col[i] = f(c, self.col[i])
        return self

    def warp(self, f):
        self.v = [Vector(f(p)) for p in self.v]
        return self


def at(x=0, y=0, z=0, rx=0, ry=0, rz=0, s=1):
    m = Matrix.Translation((x, y, z)) @ Matrix.Rotation(rz, 4, "Z") @ Matrix.Rotation(ry, 4, "Y") @ \
        Matrix.Rotation(rx, 4, "X")
    return m @ (Matrix.Diagonal((*s, 1)) if isinstance(s, tuple) else Matrix.Scale(s, 4))


def towards(p, d, roll=0):
    """Places a model whose axis is Z so that it points along d."""
    q = Vector(d).normalized().to_track_quat("Z", "Y")
    return Matrix.Translation(p) @ q.to_matrix().to_4x4() @ Matrix.Rotation(roll, 4, "Z")


def grid(rows, mat, col, closed_u=False, uv=None, flip=False):
    """Skins a list of equally long point rows. col may be a colour or f(row, column)."""
    s = Shape()
    n = len(rows[0])
    s.v = [Vector(p) for r in rows for p in r]
    along = [0.]
    for a, b in zip(rows, rows[1:]):
        along.append(along[-1] + max((Vector(p) - Vector(q)).length for p, q in zip(a, b)))
    middle = max(rows, key=lambda r: sum((Vector(p) - Vector(q)).length for p, q in zip(r, r[1:])))
    across = [0.]
    for i in range(1, n + 1):
        across.append(across[-1] + (Vector(middle[i % n]) - Vector(middle[i - 1])).length)
    for j in range(len(rows) - 1):
        for i in range(n if closed_u else n - 1):
            k = (i + 1) % n
            ids = [j * n + i, j * n + k, (j + 1) * n + k, (j + 1) * n + i]
            t = [(across[i], along[j]), (across[i + 1], along[j]), (across[i + 1], along[j + 1]),
                 (across[i], along[j + 1])]
            if uv:
                t = [uv(*p) for p in t]
            pts = {tuple(round(c, 6) for c in s.v[a]) for a in ids}
            if len(pts) < 3:
                continue
            if flip:
                ids, t = ids[::-1], t[::-1]
            s.face(ids, t, col(j, i) if callable(col) else col, mat)
    return s


def lathe(profile, seg, mat, col, uv=None, wobble=None):
    """Turns (radius, height) pairs round Z. Heights that rise make the outside."""
    rows = []
    for j, (r, z) in enumerate(profile):
        rows.append([(r * math.cos(TAU * i / seg), r * math.sin(TAU * i / seg), z) for i in range(seg)])
    if wobble:
        rows = [[wobble(Vector(p)) for p in r] for r in rows]
    return grid(rows, mat, col, True, uv)


def arc(cx, cz, r, a, b, n):
    """Points of a circle section for a lathe profile. Angles in degrees from +R."""
    return [(max(0., cx + r * math.cos(math.radians(a + (b - a) * i / n))),
             cz + r * math.sin(math.radians(a + (b - a) * i / n))) for i in range(n + 1)]


def ball(r, seg, rings, mat, col, squash=1.):
    return lathe([(max(0., r * math.sin(math.pi * i / rings)), -r * squash * math.cos(math.pi * i / rings))
                  for i in range(rings + 1)], seg, mat, col)


def dome(r, seg, rings, mat, col, h=None):
    h = h or r
    return lathe([(max(0., r * math.cos(math.pi / 2 * i / rings)), h * math.sin(math.pi / 2 * i / rings))
                  for i in range(rings + 1)], seg, mat, col)


def rod(r, h, seg, mat, col, bevel=.0, r2=None):
    """A cylinder from z = 0 to h with rounded ends."""
    r2 = r if r2 is None else r2
    b = bevel or min(r, h) * .18
    return lathe([(0, 0), (r - b, 0), (r - b * .3, b * .3), (r, b), (r2, h - b), (r2 - b * .3, h - b * .3), (r2 - b, h),
                  (0, h)], seg, mat, col)


def torus(r, t, seg, ring, mat, col, squash=1.):
    rows = [[((r + t * math.cos(TAU * i / ring)) * math.cos(TAU * j / seg),
              (r + t * math.cos(TAU * i / ring)) * math.sin(TAU * j / seg),
              t * squash * math.sin(TAU * i / ring)) for i in range(ring)] for j in range(seg)]
    return grid(rows + [rows[0]], mat, col, True, flip=True)


def tube(points, radius, ring, mat, col, cap=True, uv=None):
    """A round tube through points. radius may be f(t) for t in [0, 1]."""
    p = [Vector(q) for q in points]
    rows = []
    n = None
    for i, q in enumerate(p):
        d = (p[min(i + 1, len(p) - 1)] - p[max(i - 1, 0)]).normalized()
        if n is None:
            n = d.orthogonal().normalized()
        n = (n - d * n.dot(d)).normalized()
        b = d.cross(n)
        t = i / (len(p) - 1)
        r = radius(t) if callable(radius) else radius
        rows.append([q + (n * math.cos(TAU * k / ring) + b * math.sin(TAU * k / ring)) * r for k in range(ring)])
    if cap:
        rows = [[p[0]] * ring] + rows + [[p[-1]] * ring]
    return grid(rows, mat, col, True, uv)


def sweep(path, profile, mat, col, closed=True, uv=None):
    """Moves a closed (out, up) profile along a level path. Out points right of travel."""
    p = [Vector(q) for q in path]
    n = len(p)
    rows = []
    for i, q in enumerate(p):
        a, b = (p[i - 1], p[(i + 1) % n]) if closed else (p[max(i - 1, 0)], p[min(i + 1, n - 1)])
        d = b - a
        d.z = 0
        d.normalize()
        out = Vector((d.y, -d.x, 0))
        rows.append([q + out * u + Vector((0, 0, w)) for u, w in profile])
    if closed:
        rows.append(rows[0])
    return grid(rows, mat, col, True, uv, True)


def rounded(w, h, r, n=2):
    """Counter-clockwise rounded rectangle for sweep, centred."""
    out = []
    for cx, cy, a in ((w / 2 - r, h / 2 - r, 0), (-w / 2 + r, h / 2 - r, 90), (-w / 2 + r, -h / 2 + r, 180),
                      (w / 2 - r, -h / 2 + r, 270)):
        out += [(cx + r * math.cos(math.radians(a + 90 * i / n)), cy + r * math.sin(math.radians(a + 90 * i / n)))
                for i in range(n + 1)]
    return out


def box(sx, sy, sz, mat, col, bevel=.02, n=2):
    """A box with rounded edges, centred."""
    s = Shape()
    h = Vector((sx, sy, sz)) / 2
    r = min(bevel, *(c * .98 for c in h))
    index = {}

    def point(p):
        inner = Vector(max(-h[k] + r, min(h[k] - r, p[k])) for k in range(3))
        d = p - inner
        q = inner + (d.normalized() * r if d.length > 1e-9 else d)
        key = tuple(round(c, 6) for c in q)
        if key not in index:
            index[key] = len(s.v)
            s.v.append(q)
        return index[key]

    def cuts(e):
        a = [-e + r * (1 - math.tan(math.pi / 4 * (1 - i / n))) for i in range(n + 1)]
        return a + [-c for c in reversed(a)]
    for axis in range(3):
        u, v = (axis + 1) % 3, (axis + 2) % 3
        cu, cv = cuts(h[u]), cuts(h[v])
        for sign in (-1, 1):
            for i in range(len(cu) - 1):
                for j in range(len(cv) - 1):
                    ids, t = [], []
                    for a, b in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)):
                        p = Vector((0, 0, 0))
                        p[axis], p[u], p[v] = sign * h[axis], cu[a], cv[b]
                        ids.append(point(p))
                        t.append((cu[a], cv[b]))
                    if len(set(ids)) < 3:
                        continue
                    if sign < 0:
                        ids, t = ids[::-1], t[::-1]
                    s.face(ids, t, col, mat)
    return s


def slab(outline, z0, z1, mat, col, bevel=.02, n=2, top=None, bottom=True):
    """Extrudes a counter-clockwise outline and rounds its rims. top(p) can raise the lid."""
    o = [Vector((x, y, 0)) for x, y in outline]
    m = len(o)
    inward = []
    for i in range(m):
        d = (o[(i + 1) % m] - o[i - 1]).normalized()
        inward.append(Vector((-d.y, d.x, 0)))

    def ring(inset, z):
        return [p + q * inset + Vector((0, 0, z)) for p, q in zip(o, inward)]
    rows = []
    if bottom:
        rows += [ring(bevel * (1 - math.sin(math.pi / 2 * i / n)), z0 + bevel * (1 - math.cos(math.pi / 2 * i / n)))
                 for i in range(n + 1)]
    else:
        rows.append(ring(0, z0))
    rows += [ring(bevel * (1 - math.cos(math.pi / 2 * i / n)), z1 - bevel * (1 - math.sin(math.pi / 2 * i / n)))
             for i in range(n + 1)]
    centre = sum(o, Vector()) / m
    last = rows[-1]
    for k in (.66, .33, 0.):
        rows.append([centre + (p - centre).to_2d().to_3d() * k + Vector((0, 0, z1)) for p in last])
    if top:
        for j in range(len(rows)):
            if rows[j][0].z > (z0 + z1) / 2:
                rows[j] = [p + Vector((0, 0, top(p))) for p in rows[j]]
    s = grid(rows, mat, col, True)
    if bottom:
        s.face(list(range(m))[::-1], [(p.x, p.y) for p in o][::-1], col if not callable(col) else col(0, 0), mat)
    return s


def rivets(points, r, mat, col, seg=6):
    """Small domes. points holds (position, outward direction)."""
    s = Shape()
    d = dome(r, seg, 2, mat, col, r * .7)
    for p, n in points:
        s.add(d, towards(p, n))
    return s


def around(n, r, z, phase=0.):
    return [(Vector((r * math.cos(TAU * (i + phase) / n), r * math.sin(TAU * (i + phase) / n), z)),
             Vector((math.cos(TAU * (i + phase) / n), math.sin(TAU * (i + phase) / n), 0))) for i in range(n)]


# Texture repeats per game unit for box projected materials.
SCALE = {"Paint": .9, "Brass": .9, "Rock": .36, "Coral": 1.6, "Leaf": 1, "Gloss": 1, "Lamp": 1, "Rubber": 1.6,
         "Skin": 1, "Sand": .16}


def finish(name, shape, occluders=None, crease=42., rays=40, reach=1.2, floor=None, ao=1., project=()):
    """Turns a shape into a mesh object with corner normals, colour and occlusion in alpha."""
    weld, order, remap = {}, [], []
    for p in shape.v:
        key = tuple(round(c * 20000) for c in p)
        if key not in weld:
            weld[key] = len(order)
            order.append(p)
        remap.append(weld[key])
    faces, uvs, cols, mats = [], [], [], []
    for f, uv, c, m in zip(shape.f, shape.uv, shape.col, shape.mat):
        ids, t, k = [], [], []
        for i, u, q in zip(f, uv, c if isinstance(c, list) else [c] * len(f)):
            if remap[i] not in ids:
                ids.append(remap[i])
                t.append(u)
                k.append(q)
        if len(ids) > 2:
            faces.append(ids)
            uvs.append(t)
            cols.append(k)
            mats.append(m)
    # Area weighted corner normals. Faces that meet at more than the crease angle stay apart.
    area = []
    for f in faces:
        n = Vector()
        o = order[f[0]]
        for a, b in zip(f[1:], f[2:]):
            n += (order[a] - o).cross(order[b] - o)
        area.append(n)
    unit = [n.normalized() if n.length > 1e-12 else Vector((0, 0, 1)) for n in area]
    touching = [[] for _ in order]
    for i, f in enumerate(faces):
        for v in f:
            touching[v].append(i)
    limit = math.cos(math.radians(crease))
    normals = []
    for i, f in enumerate(faces):
        for v in f:
            n = Vector()
            for k in touching[v]:
                if unit[k].dot(unit[i]) > limit:
                    n += area[k]
            normals.append(n.normalized() if n.length > 1e-12 else unit[i])
    # Occlusion once per vertex and mean direction.
    rng = random.Random(7)
    dirs = []
    for i in range(rays):
        z = (i + .5) / rays
        a = i * 2.399963
        r = math.sqrt(1 - z)
        dirs.append(Vector((r * math.cos(a), r * math.sin(a), math.sqrt(z))))
    pts, tris = list(order), list(faces)
    for other in occluders or ():
        base = len(pts)
        pts += other.v
        tris += [[i + base for i in f] for f in other.f]
    tree = BVHTree.FromPolygons(pts, tris)
    shade = {}
    corner = 0
    light = []
    for f in faces:
        for v in f:
            n = normals[corner]
            corner += 1
            key = (v, round(n.x * 2), round(n.y * 2), round(n.z * 2))
            if key not in shade:
                q = n.to_track_quat("Z", "Y").to_matrix() @ Matrix.Rotation(rng.random() * TAU, 3, "Z")
                o = order[v] + n * .006
                hit = 0.
                for d in dirs:
                    w = q @ d
                    if floor is not None and w.z < -1e-3 and (floor - o.z) / w.z < reach and o.z > floor:
                        hit += 1
                        continue
                    _, _, _, far = tree.ray_cast(o, w, reach)
                    if far is not None:
                        hit += 1 - (far / reach) ** 1.5 * .6
                shade[key] = 1 - ao * hit / rays
            light.append(shade[key])
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([p[:] for p in order], [], faces)
    names = sorted(set(mats))
    for m in names:
        mesh.materials.append(bpy.data.materials.get(m) or bpy.data.materials.new(m))
    mesh.polygons.foreach_set("material_index", [names.index(m) for m in mats])
    layer = mesh.uv_layers.new(name="UVMap")
    flat = []
    for f, t, m, n in zip(faces, uvs, mats, unit):
        k = SCALE.get(m, 1)
        if m in ("Rock", "Coral", "Paint", "Brass", "Rubber") or m in project:
            a = max(range(3), key=lambda c: abs(n[c]))
            u, w = ((1, 2), (0, 2), (0, 1))[a]
            t = [(order[v][u] + .37 * order[v][a], order[v][w] + .21 * order[v][a]) for v in f]
        for a, b in t:
            flat += [a * k, b * k]
    layer.data.foreach_set("uv", flat)
    color = mesh.color_attributes.new("Color", "FLOAT_COLOR", "CORNER")
    data = []
    i = 0
    for corners in cols:
        for c in corners:
            data += [min(1., max(0., c[0])), min(1., max(0., c[1])), min(1., max(0., c[2])), max(.02, light[i])]
            i += 1
    color.data.foreach_set("color", data)
    mesh.color_attributes.active_color = color
    mesh.polygons.foreach_set("use_smooth", [True] * len(faces))
    mesh.normals_split_custom_set([n[:] for n in normals])
    mesh.validate()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    tris = sum(len(f) - 2 for f in faces)
    print(f"{name}: {tris} triangles, {len(order)} points, {len(names)} materials")
    return obj
