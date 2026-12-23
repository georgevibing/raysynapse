# SPDX-License-Identifier: MIT
"""Modelling tools for the Night Shift props and characters. Blender 5.1.

All coordinates are metres, +Y up and +Z towards the viewer, as in the game. A Mesh is one
surface with UVs in metres. A Model is one node of the finished file and collects meshes with
their materials. write() stores the models in a GLB, with a skin when joints are given.
"""
from math import cos, pi, sin, sqrt, tau
from pathlib import Path
import json
import struct

import bmesh
import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

art = Path(__file__).resolve().parent.parent / 'art'


# Placement ---------------------------------------------------------------------------------
class Place:
    """A 4 x 4 transform. Place @ Place combines, Place @ mesh returns a moved copy."""

    def __init__(self, m):
        self.m = np.asarray(m, float)

    def __matmul__(self, other):
        return Place(self.m @ other.m) if isinstance(other, Place) else other.moved(self.m)


def at(x=0, y=0, z=0):
    m = np.eye(4)
    m[:3, 3] = x, y, z
    return Place(m)


def turn(axis, degrees):
    c, s = cos(degrees * pi / 180), sin(degrees * pi / 180)
    m = np.eye(4)
    i, j = {'X': (1, 2), 'Y': (2, 0), 'Z': (0, 1)}[axis]
    m[i, i] = m[j, j] = c
    m[i, j], m[j, i] = -s, s
    return Place(m)


def size(x, y=None, z=None):
    return Place(np.diag((x, x if y is None else y, x if z is None else z, 1)))


def frame(origin, up, forward=(0, 0, 1)):
    """A placement whose +Y runs along up and whose +Z leans to forward."""
    y = np.asarray(up, float) / np.linalg.norm(up)
    f = np.asarray(forward, float)
    if abs(y @ f) > .98 * np.linalg.norm(f):
        f = np.array((1., 0, 0))
    x = np.cross(y, f)
    x /= np.linalg.norm(x)
    m = np.eye(4)
    m[:3, 0], m[:3, 1], m[:3, 2], m[:3, 3] = x, y, np.cross(x, y), origin
    return Place(m)


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-12)


def smooth(a, b, t):
    t = np.clip((np.asarray(t, float) - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


# Curves ------------------------------------------------------------------------------------
def spline(points, n, closed=False):
    """Centripetal-free Catmull-Rom through the points, n samples a span."""
    p = np.asarray(points, float)
    count = len(p)
    spans = count if closed else count - 1
    out = []
    for i in range(spans):
        if closed:
            a, b, c, d = (p[(i + k) % count] for k in (-1, 0, 1, 2))
        else:
            b, c = p[i], p[i + 1]
            a = p[i - 1] if i else 2 * b - c
            d = p[i + 2] if i + 2 < count else 2 * c - b
        for t in np.arange(n) / n:
            out.append(.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t
                             + (3 * b - 3 * c + d - a) * t ** 3))
    if not closed:
        out.append(p[-1])
    return np.array(out)


def fillet(points, radius, n=3, closed=False):
    """Round the corners of a polyline. A third entry in a point overrides the radius."""
    n = max(2, n - 1)
    p = [np.asarray(q[:len(q) if len(q) == 2 else 2], float) for q in points]
    r = [q[2] if len(q) > 2 else radius for q in points]
    out = []
    for i, q in enumerate(p):
        if not closed and i in (0, len(p) - 1) or r[i] <= 0:
            out.append(q)
            continue
        a, b = p[i - 1] - q, p[(i + 1) % len(p)] - q
        la, lb = np.linalg.norm(a), np.linalg.norm(b)
        a, b = a / la, b / lb
        half = .5 * np.arccos(np.clip(a @ b, -1, 1))
        if half > .5 * pi - .02:
            out.append(q)
            continue
        cut = min(r[i] / np.tan(half), .49 * la, .49 * lb)
        for t in np.arange(n + 1) / n:  # A quadratic arc is close enough at these sizes.
            out.append((1 - t) ** 2 * (q + a * cut) + 2 * t * (1 - t) * q + t * t * (q + b * cut))
    return np.array(out)


def circle(r, n=32, x=0, y=0, start=0, squash=1):
    a = start + np.arange(n) / n * tau
    return np.stack((x + r * np.cos(a), y + r * squash * np.sin(a)), -1)


# Surfaces ----------------------------------------------------------------------------------
class Mesh:
    def __init__(self, v, faces, uv=None, sharp=38):
        self.v = np.asarray(v, float).reshape(-1, 3)
        self.faces = [tuple(int(i) for i in f) for f in faces]
        self.uv = uv  # One (u, v) in metres per face corner, or None for a box projection.
        self.sharp = sharp
        self.weights = None  # {joint: strength per vertex}
        self.corners = None  # Ready normals: (normal per corner, corners of the triangles, vertex per corner)
        self.shapes = None  # Blend shapes: [(position per vertex, normal per corner)]

    def moved(self, a):
        out = Mesh(self.v @ a[:3, :3].T + a[:3, 3], self.faces, self.uv, self.sharp)
        if np.linalg.det(a[:3, :3]) < 0:
            out.faces = [f[::-1] for f in self.faces]
            out.uv = [c[::-1] for c in self.uv] if self.uv is not None else None
        out.weights = self.weights
        return out

    def warp(self, move):
        """Move every vertex with a function of an (n, 3) array."""
        self.v = np.asarray(move(self.v.copy()), float)
        return self

    def also(self, other):
        base = len(self.v)
        if (self.uv is None) != (other.uv is None):
            self.uv, other.uv = self.projected(), other.projected()
        out = Mesh(np.concatenate((self.v, other.v)),
                   self.faces + [tuple(i + base for i in f) for f in other.faces],
                   None if self.uv is None else self.uv + other.uv, self.sharp)
        return out

    def projected(self):
        """Box projection. The grain follows the longest side of each face."""
        out = []
        for f in self.faces:
            p = self.v[list(f)]
            n = np.zeros(3)
            for i in range(len(f)):
                n += np.cross(p[i], p[(i + 1) % len(f)])
            axis = int(np.argmax(np.abs(n)))
            u, w = ((2, 1), (0, 2), (0, 1))[axis]
            out.append([(q[u], q[w]) for q in p])
        return out


def join(meshes):
    out = meshes[0]
    for m in meshes[1:]:
        out = out.also(m)
    return out


def grid(fn, nu, nv, wrap=False, flip=False, sharp=60, span=None):
    """fn(u, v) for u and v in 0 to 1 gives points. wrap joins u = 1 to u = 0."""
    columns = nu if wrap else nu + 1
    u, v = np.meshgrid(np.arange(columns) / nu, np.arange(nv + 1) / nv)
    p = np.stack(np.broadcast_arrays(*fn(u, v)), -1).reshape(-1, 3)
    q = p.reshape(nv + 1, columns, 3)
    # Metres along both directions, measured on the surface, keep the weave even.
    ring = np.concatenate((q, q[:, :1]), 1) if wrap else q
    du = np.linalg.norm(np.diff(ring, axis=1), axis=-1).mean(0)
    dv = np.linalg.norm(np.diff(q, axis=0), axis=-1).mean(1)
    if span:
        du = np.full(nu, span / nu)
    U, V = np.concatenate(([0], np.cumsum(du))), np.concatenate(([0], np.cumsum(dv)))
    faces, uv = [], []
    for j in range(nv):
        for i in range(nu):
            k = (i + 1) % columns
            f = (j * columns + i, j * columns + k, (j + 1) * columns + k, (j + 1) * columns + i)
            t = [(U[i], V[j]), (U[i + 1], V[j]), (U[i + 1], V[j + 1]), (U[i], V[j + 1])]
            faces.append(f[::-1] if flip else f)
            uv.append(t[::-1] if flip else t)
    return Mesh(p, faces, uv, sharp)


def loft(path, radii, n, flip=False, sharp=80, front=(0, 0, 1)):
    """Skin a tube over a path. radii(angle, distance) gives its half sizes towards front and
    across. Angle 0 faces front. Returns the mesh, and the angle and distance of each vertex."""
    p = np.asarray(path, float)
    m = len(p)
    s = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))))
    t = np.gradient(p, axis=0)
    t /= np.linalg.norm(t, axis=1, keepdims=True)
    a = np.asarray(front, float) - t * (t @ np.asarray(front, float))[:, None]
    a /= np.linalg.norm(a, axis=1, keepdims=True)
    b = np.cross(t, a)

    def surface(u, v):
        w, k = u * tau, np.rint(v * (m - 1)).astype(int)
        f, g = radii(w, s[k])
        q = p[k] + (f * np.cos(w))[..., None] * a[k] + (g * np.sin(w))[..., None] * b[k]
        return q[..., 0], q[..., 1], q[..., 2]
    out = grid(surface, n, m - 1, wrap=True, flip=flip, sharp=sharp)
    angle = np.tile(np.arange(n) / n * tau, m)
    return out, angle, np.repeat(s, n)


def wrap(angle):
    """To the range -pi to pi."""
    return (np.asarray(angle) + pi) % tau - pi


def ridge(x, width):
    """A soft fold: steep on one side, long on the other."""
    x = np.asarray(x) / width
    return np.exp(-np.where(x < 0, x * 1.9, x) ** 2)


def lathe(profile, n=40, start=0, arc=tau, tooth=None, sharp=38):
    """Turn (radius, height) pairs about +Y, listed from the bottom outside to the top."""
    if not tooth and n > 14:  # Smooth normals hide the sides. The largest radius sets how many show.
        n = max(12, min(n, int(round(n * (.52 + 4.2 * max(q[0] for q in profile))))))
    p = np.asarray(profile, float)
    whole = abs(arc - tau) < 1e-6
    columns = n if whole else n + 1
    angle = start + arc * np.arange(columns) / n
    v, ring = [], []
    for r, h in p:
        if r < 1e-6 and whole:
            ring.append([len(v)] * columns)
            v.append((0, h, 0))
            continue
        ring.append(list(range(len(v), len(v) + columns)))
        for i, a in enumerate(angle):
            k = r * (1 + tooth(a, h)) if tooth else r
            v.append((k * sin(a), h, k * cos(a)))
    reach = p[:, 0].max()
    along = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))))
    faces, uv = [], []
    for j in range(len(p) - 1):
        for i in range(n):
            k = (i + 1) % columns
            f = [ring[j][i], ring[j][k], ring[j + 1][k], ring[j + 1][i]]
            a, b = start + arc * i / n, start + arc * (i + 1) / n
            t = [(a * reach, along[j]), (b * reach, along[j]), (b * reach, along[j + 1]), (a * reach, along[j + 1])]
            keep = [x for x in range(4) if f[x] not in f[:x]]
            if len(keep) > 2:
                faces.append(tuple(f[x] for x in keep))
                uv.append([t[x] for x in keep])
    return Mesh(v, faces, uv, sharp)


def tube(path, radius, n=12, closed=False, caps=True, squash=1, twist=0, sharp=50):
    """Sweep a round or oval section along a path. radius may change along it."""
    n = max(5, round(.72 * n)) if n > 6 else n
    p = np.asarray(path, float)
    m = len(p)
    r = np.broadcast_to(np.asarray(radius, float), (m,))
    t = np.roll(p, -1, 0) - np.roll(p, 1, 0) if closed else np.gradient(p, axis=0)
    t /= np.linalg.norm(t, axis=1, keepdims=True)
    side = np.cross(t[0], (0, 1, 0) if abs(t[0][1]) < .9 else (1, 0, 0))
    side /= np.linalg.norm(side)
    frames = []
    for i in range(m):
        side = side - t[i] * (side @ t[i])
        side /= np.linalg.norm(side)
        frames.append((side.copy(), np.cross(t[i], side)))
    drift = 0
    if closed:  # Spread the leftover rotation over the loop so its ends meet.
        a, b = frames[0]
        s = frames[-1][0] - t[0] * (frames[-1][0] @ t[0])
        drift = -np.arctan2(s @ b, s @ a)
    v = []
    for i in range(m):
        a, b = frames[i]
        for k in range(n):
            w = tau * k / n + drift * i / m + twist * i / m
            v.append(p[i] + r[i] * (a * cos(w) + b * squash * sin(w)))
    along = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(np.concatenate((p, p[:1])), axis=0), axis=1))))
    reach = tau * r.max() / n
    faces, uv = [], []
    for i in range(m if closed else m - 1):
        for k in range(n):
            j, l = (i + 1) % m, (k + 1) % n
            faces.append((i * n + k, i * n + l, j * n + l, j * n + k))
            uv.append([(k * reach, along[i]), ((k + 1) * reach, along[i]),
                       ((k + 1) * reach, along[i + 1]), (k * reach, along[i + 1])])
    out = Mesh(v, faces, uv, sharp)
    if caps and not closed:
        for i, order in ((0, range(n - 1, -1, -1)), (m - 1, range(n))):
            out.faces.append(tuple(i * n + k for k in order))
            out.uv.append([(r[i] * cos(tau * k / n), r[i] * sin(tau * k / n)) for k in order])
    return out


def rounded(path, radius, n=10, ends=3):
    """A tube with domed ends."""
    p = np.asarray(path, float)
    a, b = p[0] - p[1], p[-1] - p[-2]
    a, b = a / np.linalg.norm(a), b / np.linalg.norm(b)
    s = np.sin(np.arange(ends, 0, -1) / ends * pi / 2 * .97)
    head = [p[0] + a * radius * k for k in s]
    tail = [p[-1] + b * radius * k for k in s[::-1]]
    c = np.sqrt(1 - s * s)
    r = np.concatenate((radius * c, np.full(len(p), radius), radius * c[::-1]))
    return tube(np.concatenate((head, p, tail)), r, n)


def rope(path, radius, strands=3, pitch=.012, n=6, closed=False, twist=1):
    """Laid cord. Every strand winds about the path."""
    p = np.asarray(path, float)
    ends = np.concatenate((p, p[:1])) if closed else p
    length = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(ends, axis=0), axis=1))))
    turns = max(1, round(length[-1] / pitch)) if closed else length[-1] / pitch
    m = max(int(turns * 8), len(p))
    s = np.arange(m) / m if closed else np.linspace(0, 1, m)
    fine = np.stack([np.interp(s * length[-1], length, ends[:, k]) for k in range(3)], -1)
    t = np.roll(fine, -1, 0) - np.roll(fine, 1, 0) if closed else np.gradient(fine, axis=0)
    t /= np.linalg.norm(t, axis=1, keepdims=True)
    ref = np.where(np.abs(t[:, 1:2]) < .9, [[0., 1, 0]], [[1., 0, 0]])
    a = np.cross(t, ref)
    a /= np.linalg.norm(a, axis=1, keepdims=True)
    b = np.cross(t, a)
    core = radius / (1 + 1 / sin(pi / strands)) if strands > 2 else radius / 2
    lay, thick = radius - core, core * 1.12
    out = []
    for k in range(strands):
        w = (twist * tau * (s * turns + k / strands))[:, None]
        out.append(tube(fine + lay * (a * np.cos(w) + b * np.sin(w)), thick, n, closed))
    return join(out)


def box(w, h, d, bevel=.001, n=2, cuts=0):
    """A box centred on the origin with rounded edges."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1)
    for v in bm.verts:
        v.co = (v.co.x * w, v.co.y * h, v.co.z * d)
    if cuts:
        bmesh.ops.subdivide_edges(bm, edges=bm.edges[:], cuts=cuts, use_grid_fill=True)
    if bevel:
        edges = [e for e in bm.edges if e.calc_face_angle(0) > .5]
        bmesh.ops.bevel(bm, geom=edges, offset=min(bevel, .45 * min(w, h, d)), segments=n, profile=.5,
                        affect='EDGES', clamp_overlap=True)
    return from_bmesh(bm)


def from_bmesh(bm, sharp=38):
    bm.verts.index_update()
    out = Mesh([v.co[:] for v in bm.verts], [[v.index for v in f.verts] for f in bm.faces], None, sharp)
    bm.free()
    return out


def plate(outline, depth, bevel=.0008, holes=(), n=2, sharp=38):
    """Cut a flat shape in XY, depth along Z, with rounded rims. Holes are outlines too."""
    curve = bpy.data.curves.new('plate', 'CURVE')
    curve.dimensions = '2D'
    curve.fill_mode = 'BOTH'
    curve.extrude = max(.5 * depth - bevel, 0)
    curve.bevel_depth = bevel
    curve.bevel_resolution = max(n - 1, 0)
    curve.offset = -bevel
    for line in (outline, *holes):
        s = curve.splines.new('POLY')
        s.points.add(len(line) - 1)
        s.points.foreach_set('co', np.concatenate((np.asarray(line, float),
                                                   np.zeros((len(line), 1)), np.ones((len(line), 1))), 1).ravel())
        s.use_cyclic_u = True
    obj = bpy.data.objects.new('plate', curve)
    bpy.context.scene.collection.objects.link(obj)
    bpy.context.view_layer.update()
    mesh = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
    bm = bmesh.new()
    bm.from_mesh(mesh)
    bmesh.ops.remove_doubles(bm, verts=bm.verts[:], dist=1e-6)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.curves.remove(curve)
    return from_bmesh(bm, sharp)


def ball(r, n=24, rings=12, low=-pi / 2, high=pi / 2):
    a = np.linspace(low, high, rings + 1)
    return lathe(np.stack((np.maximum(r * np.cos(a), 0) * (np.abs(np.abs(a) - pi / 2) > 1e-6), r * np.sin(a)), -1), n, sharp=70)


def dome(r, h, n=16, rings=4, lip=0):
    """A button or rivet head on the XZ plane."""
    a = np.linspace(0, pi / 2, rings + 1)
    p = [(r * cos(x) if x < pi / 2 - 1e-6 else 0, lip + h * sin(x)) for x in a]
    return lathe(([(r, 0)] if lip else []) + p, n, sharp=50)


def bolt(r, h, sides=6):
    """Hexagon head with a turned top and washer."""
    hexagon = plate(circle(r, sides), h, .12 * h, n=2)
    head = at(0, .5 * h + .18 * h, 0) @ turn('X', -90) @ hexagon
    return head.also(lathe([(1.35 * r, 0), (1.35 * r, .12 * h), (1.28 * r, .2 * h), (0, .2 * h)], 20))


def screw(r, h, angle=0):
    """Slotted dome head."""
    top = dome(r, h, 18, 4, .15 * h)
    top.warp(lambda v: v)
    slot = at(0, h * 1.02, 0) @ turn('Y', angle) @ box(1.7 * r, .35 * h, .24 * r, 0)
    return top, slot


# Models ------------------------------------------------------------------------------------
materials = {}


def material(name, colour=(1, 1, 1), rough=.5, metal=0, maps=None, tile=.25, normal=1., glow=None,
             both=False, picture=None, orm=None, relief=None, stretch=(1, 1)):
    """maps names a set in art/. rough and metal then scale that set's roughness map."""
    files = {}
    if maps:
        files = {'base': art / f'{maps}.jpg', 'normal': art / f'{maps}-normal.jpg', 'orm': art / f'{maps}-orm.jpg'}
        files = {k: f for k, f in files.items() if f.exists()}
    for slot, file in (('base', picture), ('orm', orm), ('normal', relief)):
        if file:
            files[slot] = art / file
    materials[name] = dict(name=name, colour=[min(c, 1.) for c in colour], rough=min(rough, 1.), metal=metal, files=files, tile=tile,
                           normal=normal, glow=glow, both=both, stretch=stretch, fixed=picture is not None or orm is not None)
    return name


class Model:
    """One node. joint names the bone of everything that has no weights of its own."""

    def __init__(self, name, joint=None):
        self.name, self.joint, self.pieces = name, joint, []

    def add(self, finish, *meshes, joint=None, shade=1.):
        if finish not in materials:
            raise KeyError(finish)
        for m in meshes:
            self.pieces.append((finish, m, joint or self.joint, shade))
        return self

    def extend(self, other, placement=None):
        for finish, m, joint, shade in other.pieces:
            self.pieces.append((finish, placement @ m if placement is not None else m, joint, shade))
        return self


def corner_normals(piece):
    """Area-weighted normals that break at sharp edges, from Blender."""
    mesh = bpy.data.meshes.new('normals')
    mesh.from_pydata(piece.v, [], piece.faces)
    bm = bmesh.new()
    bm.from_mesh(mesh)
    limit = piece.sharp * pi / 180
    for f in bm.faces:
        f.smooth = True
    for e in bm.edges:
        e.smooth = len(e.link_faces) != 2 or e.calc_face_angle(0) < limit
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new('normals', mesh)
    bpy.context.scene.collection.objects.link(obj)
    w = obj.modifiers.new('Weighted', 'WEIGHTED_NORMAL')
    w.mode = 'FACE_AREA_WITH_ANGLE'
    w.keep_sharp = True
    done = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
    done.calc_loop_triangles()
    n = np.empty(len(done.loops) * 3, np.float32)
    done.corner_normals.foreach_get('vector', n)
    tri = np.empty(len(done.loop_triangles) * 3, np.int32)
    done.loop_triangles.foreach_get('loops', tri)
    vertex = np.empty(len(done.loops), np.int32)
    done.loops.foreach_get('vertex_index', vertex)
    n = n.reshape(-1, 3).copy()
    lost = ~(np.linalg.norm(n, axis=1) > .5)  # Corners of folded or tiny faces.
    if lost.any():
        n[lost] = np.nan_to_num(n[lost]) + (0, 1, 0)
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(mesh)
    return n, tri.copy(), vertex.copy()


def rays(count):
    """Cosine-weighted directions about +Z, the same for every vertex."""
    i = np.arange(count) + .5
    r, a = np.sqrt(i / count), pi * (1 + sqrt(5)) * i
    return np.stack((r * np.cos(a), r * np.sin(a), np.sqrt(1 - r * r)), -1)


def occlude(models, reach=.09, count=40, ground=None, floor=.18, blockers=(), power=1.):
    """Darkness of crevices and contacts in the vertex colour, by tracing the assembled models.

    models is [(model, placement)]. ground is the height of a surface below them."""
    points, faces = [], []
    for model, placement in [*models, *blockers]:
        m = placement.m
        for _, piece, _, _ in model.pieces:
            base = len(points)
            points.extend((piece.v @ m[:3, :3].T + m[:3, 3]).tolist())
            faces.extend(tuple(base + i for i in f) for f in piece.faces)
    if ground is not None:
        base = len(points)
        points.extend([(-9, ground, -9), (-9, ground, 9), (9, ground, 9), (9, ground, -9)])
        faces.append((base, base + 1, base + 2, base + 3))
    tree = BVHTree.FromPolygons(points, faces)
    fan = rays(count)
    for model, placement in models:
        m = placement.m
        for _, piece, _, _ in model.pieces:
            v = piece.v @ m[:3, :3].T + m[:3, 3]
            n = np.zeros_like(v)
            for f in piece.faces:
                p = v[list(f)]
                w = np.cross(p[1] - p[0], p[2] - p[0]) if len(f) < 5 else sum(
                    np.cross(p[i] - p[0], p[i + 1] - p[0]) for i in range(1, len(f) - 1))
                n[list(f)] += w
            n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
            shade = np.empty(len(v))
            for i, (p, up) in enumerate(zip(v, n)):
                a = np.cross(up, (0, 1, 0) if abs(up[1]) < .9 else (1, 0, 0))
                a /= max(np.linalg.norm(a), 1e-9)
                d = fan @ np.stack((a, np.cross(up, a), up))
                start = Vector(p + up * 4e-4)
                hit = 0.
                for q in d:
                    distance = tree.ray_cast(start, Vector(q), reach)[3]
                    if distance is not None:
                        hit += 1 - (distance / reach) ** 1.5
                shade[i] = 1 - hit / count
            piece.shade = (floor + (1 - floor) * np.clip(shade * 1.12, 0, 1) ** power) * getattr(piece, 'tone', 1.)
            if getattr(piece, 'raised', False):  # What is half sunk in a surface keeps its light.
                piece.shade = np.maximum(piece.shade, .90)


# GLB ---------------------------------------------------------------------------------------
def write(path, models, joints=None, shapes=()):
    """joints is [(name, parent index or -1, world position)] for a skinned file. Its materials
    keep only their names. The game draws them with the maps of the still models. shapes names
    the blend shapes that the meshes with shapes hold."""
    blob, views, accessors, images, textures, slots, meshes, nodes = bytearray(), [], [], [], [], [], [], []

    def view(data, target=None):
        while len(blob) % 4:
            blob.append(0)
        views.append({'buffer': 0, 'byteOffset': len(blob), 'byteLength': len(data), **({'target': target} if target else {})})
        blob.extend(data)
        return len(views) - 1

    def accessor(a, kind, code, target=None, bounds=False, norm=False):
        a = np.ascontiguousarray(a)
        entry = {'bufferView': view(a.tobytes(), target), 'componentType': code, 'count': len(a), 'type': kind}
        if norm:
            entry['normalized'] = True
        if bounds:
            entry['min'], entry['max'] = a.min(0).tolist(), a.max(0).tolist()
        accessors.append(entry)
        return len(accessors) - 1

    pictures = {}

    def texture(file):
        if file not in pictures:
            kind = 'image/png' if file.suffix == '.png' else 'image/jpeg'
            images.append({'name': file.stem, 'mimeType': kind, 'bufferView': view(file.read_bytes())})
            textures.append({'source': len(images) - 1, 'sampler': 0})
            pictures[file] = len(textures) - 1
        return {'index': pictures[file]}

    used = []
    total = 0
    for model in models:
        groups = {}
        for finish, piece, joint, shade in model.pieces:
            groups.setdefault(finish, []).append((piece, joint, shade))
        primitives = []
        for finish, pieces in groups.items():
            info = materials[finish]
            if finish not in used:
                used.append(finish)
                slot = {'name': finish, 'pbrMetallicRoughness': {
                    'baseColorFactor': [*map(float, info['colour']), 1.], 'roughnessFactor': info['rough'],
                    'metallicFactor': info['metal']}}
                if 'base' in info['files'] and not joints:
                    slot['pbrMetallicRoughness']['baseColorTexture'] = texture(info['files']['base'])
                if 'orm' in info['files'] and not joints:
                    slot['pbrMetallicRoughness']['metallicRoughnessTexture'] = texture(info['files']['orm'])
                    if info['files']['orm'].suffix == '.png':
                        # Its alpha carries a glow. The importer keeps a map that holds occlusion too.
                        slot['occlusionTexture'] = texture(info['files']['orm'])
                if 'normal' in info['files'] and not joints:
                    slot['normalTexture'] = {**texture(info['files']['normal']), 'scale': info['normal']}
                if info['glow']:
                    power = max(info['glow'])
                    slot['emissiveFactor'] = [c / max(power, 1) for c in info['glow']]
                    if power > 1:
                        slot['extensions'] = {'KHR_materials_emissive_strength': {'emissiveStrength': power}}
                if info['both']:
                    slot['doubleSided'] = True
                slots.append(slot)
            rows, index, moves = [], [], []
            for number, (piece, joint, shade) in enumerate(pieces):
                n, tri, vertex = piece.corners or corner_normals(piece)
                uv = np.array([c for f in (piece.uv if piece.uv is not None else piece.projected()) for c in f])
                if not info['fixed']:
                    uv = uv * info['stretch'] / info['tile'] + ((.377 * number) % 1, (.619 * number) % 1)
                uv = np.stack((uv[:, 0], 1 - uv[:, 1]), -1)
                tint = getattr(piece, 'shade', np.ones(len(piece.v)))[vertex] * shade
                row = [piece.v[vertex], n, uv, tint[:, None]]
                if joints:
                    names = [j[0] for j in joints]
                    w = np.zeros((len(piece.v), len(names)))
                    for name, strength in (piece.weights or {joint: 1.}).items():
                        w[:, names.index(name)] += strength
                    order = np.argsort(-w, 1)[:, :4]
                    value = np.take_along_axis(w, order, 1)
                    value /= value.sum(1, keepdims=True)
                    order = np.where(value > 0, order, 0)
                    row += [order[vertex], value[vertex]]
                rows.append(np.concatenate(row, 1).astype(np.float32))
                if shapes:
                    still = (np.zeros((len(vertex), 6)),) * len(shapes)
                    moves.append(np.stack([np.concatenate((v[vertex] - piece.v[vertex], k - n), 1) for v, k in piece.shapes] if piece.shapes else still, 1))
                index.append(tri + sum(len(r) for r in rows[:-1]))
            data = np.concatenate(rows)
            # Fewer mantissa bits make the packed file smaller. The steps are 4 um and 1/2048.
            data[:, :3] = np.rint(data[:, :3] * 262144) / 262144
            data[:, 3:6] = np.rint(data[:, 3:6] * 1024) / 1024
            data[:, 6:8] = np.rint(data[:, 6:8] * 8192) / 8192
            data[:, 8] = np.rint(data[:, 8] * 63) / 63
            if shapes:  # Points that a shape moves stay apart when their shapes differ.
                moves = np.concatenate(moves)
                moves[..., :3] = np.rint(moves[..., :3] * 32768) / 32768
                moves[..., 3:] = np.rint(moves[..., 3:] * 256) / 256
                moves[(np.abs(moves[..., :3]).max(-1) < 2e-4) & (np.abs(moves[..., 3:]).max(-1) < .04)] = 0
                width = data.shape[1]
                data = np.concatenate((data, moves.reshape(len(data), -1).astype(np.float32)), 1)
            data, inverse = np.unique(data, axis=0, return_inverse=True)
            tri = inverse.reshape(-1)[np.concatenate(index)].reshape(-1, 3)
            tri = tri[(tri[:, 0] != tri[:, 1]) & (tri[:, 1] != tri[:, 2]) & (tri[:, 0] != tri[:, 2])]
            p = data[:, :3]
            area = np.linalg.norm(np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]]), axis=1)
            tri = tri[area > 1e-12]
            seen, order = np.unique(tri.ravel(), return_index=True)
            seen = seen[np.argsort(order)]  # First use first, for the vertex cache.
            remap = np.empty(len(data), int)
            remap[seen] = np.arange(len(seen))
            data, tri = data[seen], remap[tri]
            normals = data[:, 3:6] / np.linalg.norm(data[:, 3:6], axis=1, keepdims=True)
            attributes = {'POSITION': accessor(data[:, :3], 'VEC3', 5126, 34962, True),
                          'NORMAL': accessor(normals, 'VEC3', 5126, 34962),
                          'TEXCOORD_0': accessor(data[:, 6:8], 'VEC2', 5126, 34962),
                          'COLOR_0': accessor(np.concatenate((np.repeat(data[:, 8:9], 3, 1), np.ones((len(data), 1), np.float32)), 1),
                                              'VEC4', 5126, 34962)}
            if joints:
                attributes['JOINTS_0'] = accessor(data[:, 9:13].astype(np.uint16), 'VEC4', 5123, 34962)
                attributes['WEIGHTS_0'] = accessor(data[:, 13:17], 'VEC4', 5126, 34962)
            primitives.append({'attributes': attributes, 'material': used.index(finish),
                               'indices': accessor(tri.ravel().astype(np.uint32), 'SCALAR', 5125, 34963)})
            if shapes:
                moves = data[:, width:].reshape(len(data), len(shapes), 6)
                primitives[-1]['targets'] = [{'POSITION': accessor(moves[:, k, :3], 'VEC3', 5126, None, True), 'NORMAL': accessor(moves[:, k, 3:], 'VEC3', 5126)}
                                             if np.any(moves[:, k]) else {} for k in range(len(shapes))]
            total += len(tri)
        meshes.append({'name': model.name, 'primitives': primitives, **({'extras': {'targetNames': list(shapes)}} if shapes else {})})
        nodes.append({'name': model.name, 'mesh': len(meshes) - 1, **({'skin': 0} if joints else {})})
        print(f'{model.name}: {sum(accessors[p["indices"]]["count"] for p in primitives) // 3} triangles')
    roots = list(range(len(nodes)))
    doc = {'asset': {'version': '2.0', 'generator': 'Night Shift author/kit.py'}, 'scene': 0,
           'extensionsUsed': ['KHR_materials_emissive_strength'],
           'samplers': [{'magFilter': 9729, 'minFilter': 9987, 'wrapS': 10497, 'wrapT': 10497}],
           'images': images, 'textures': textures, 'materials': slots, 'meshes': meshes, 'nodes': nodes}
    if joints:
        first = len(nodes)
        inverse = []
        for i, (name, parent, position) in enumerate(joints):
            base = joints[parent][2] if parent >= 0 else (0, 0, 0)
            children = [first + k for k, j in enumerate(joints) if j[1] == i]
            nodes.append({'name': name, 'translation': [float(a - b) for a, b in zip(position, base)],
                          **({'children': children} if children else {})})
            m = np.eye(4, dtype=np.float32)
            m[3, :3] = -np.asarray(position)  # Column-major storage.
            inverse.append(m.ravel())
        doc['skins'] = [{'joints': list(range(first, len(nodes))), 'skeleton': first,
                         'inverseBindMatrices': accessor(np.array(inverse), 'MAT4', 5126)}]
        roots.append(first)
    doc['scenes'] = [{'nodes': roots}]
    doc['accessors'], doc['bufferViews'] = accessors, views
    while len(blob) % 4:
        blob.append(0)
    doc['buffers'] = [{'byteLength': len(blob)}]
    if not images:
        for key in ('images', 'textures', 'samplers'):
            doc.pop(key)
    text = json.dumps(doc, separators=(',', ':')).encode()
    text += b' ' * (-len(text) % 4)
    Path(path).write_bytes(struct.pack('<4sII', b'glTF', 2, 28 + len(text) + len(blob)) +
                           struct.pack('<I4s', len(text), b'JSON') + text +
                           struct.pack('<I4s', len(blob), b'BIN\0') + bytes(blob))
    print(f'Wrote {Path(path).name}, {total} triangles, {len(blob) / 1e6:.1f} MB')
