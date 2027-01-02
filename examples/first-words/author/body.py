# SPDX-License-Identifier: MIT
# Shapes and poses the speaker from MakeHuman's CC0 mesh, dresses her and grows her hair. The person is invented.
#
#   blender -b --factory-startup -t 4 -P body.py -- DOWNLOADS WORK [shapes]
#
# DOWNLOADS holds the files that sources.json names. WORK receives one .npz for each part, with its shape keys, the
# joints and the pictures. "shapes" leaves the pictures of an earlier run as they are, which is much quicker. eyes.py makes the eyes and lids from them, motion.py the clips and pack.mjs the model.
import json
import math
import os
import sys

import bpy
import numpy as np
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from base import METRE, SHAPES, Person
from teeth import dentition, enamel

packs, work = [os.path.abspath(p) for p in sys.argv[sys.argv.index("--") + 1:][:2]]
PICTURES = "shapes" not in sys.argv
os.makedirs(work, exist_ok=True)
random = np.random.default_rng(7)
bpy.ops.wm.read_factory_settings(use_empty=True)
SYSTEM = "makehuman_system_assets"
me = Person(os.path.join(packs, "makehuman"), packs)
names, index, joint = me.names, me.index, me.joint
smooth = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((np.asarray(x, float) - a) / (b - a), 0, 1))


# ---- The pose --------------------------------------------------------------------------------
# Standing, with the arms a little away from the body. All joints of the model rest without a turn of their own.
def turn(axis, degrees):
    return np.array(Matrix.Rotation(math.radians(degrees), 3, Vector(axis)))


def toward(start, end):
    return np.array(Vector(start).rotation_difference(Vector(end)).to_matrix())


rotation = {}


def carried(n):  # How the joints above n turn it.
    n = me.parent(n)
    return carried(n) @ rotation.get(n, np.eye(3)) if n else np.eye(3)


def aim(first, last, target):  # Turn the limb between two joints to a direction in the world.
    rotation[first] = toward(joint[last] - joint[first], carried(first).T @ np.array(target, float))


for side, s in (("L", 1), ("R", -1)):
    aim(f"upperleg01.{side}", f"lowerleg01.{side}", (s * .055, -1, .035))
    aim(f"lowerleg01.{side}", f"foot.{side}", (s * .03, -1, -.055))
    rotation[f"foot.{side}"] = carried(f"foot.{side}").T @ turn((0, 1, 0), s * 3)
    rotation[f"clavicle.{side}"] = turn((0, 0, 1), -s * 3)
    aim(f"upperarm01.{side}", f"lowerarm01.{side}", (s * .36, -1, -.04))
    aim(f"lowerarm01.{side}", f"wrist.{side}", (s * .20, -1, .20))
    rotation[f"wrist.{side}"] = turn((0, 1, 0), -s * 14)
    palm = (-.707 * s, -.707, 0)
    for finger in range(2, 6):  # Loose fingers: bent, more so towards the little one, and close together.
        for part, bend in ((1, 13), (2, 27), (3, 11)):
            rotation[f"finger{finger}-{part}.{side}"] = turn((.25 * s, 0, 1), -s * (bend + 2.6 * finger)) @ (turn(palm, s * (-5, -1, 3, 7)[finger - 2]) if part == 1 else np.eye(3))
    for part, bend in ((1, 9), (2, 12), (3, 14)):
        rotation[f"finger1-{part}.{side}"] = turn(palm, -s * bend)
placed = {}


def place(n):
    if n not in placed:
        parent = me.parent(n)
        r, t = place(parent) if parent else (np.eye(3), np.zeros(3))
        own = rotation.get(n)
        placed[n] = (r, t) if own is None else (r @ own, t + r @ (joint[n] - own @ joint[n]))
    return placed[n]


frames = [place(n) for n in names]
turns, shifts = np.array([f[0] for f in frames]), np.array([f[1] for f in frames])


def posed(points, bind):
    return np.einsum("vb,bij,vj->vi", bind, turns, points) + bind @ shifts


shoes = me.fit(SYSTEM, "clothes", "shoes05")
shifts[:, 1] -= posed(shoes["points"], shoes["weights"])[:, 1].min()  # The soles stand on the ground.

# ---- The joints of the model -----------------------------------------------------------------
# name: (parent, the joint of MakeHuman where it sits, the joints of MakeHuman whose skin it moves and how much of it)
play = {"hips": (None, "spine05", {"root": 1, "pelvis.L": 1, "pelvis.R": 1, "spine05": 1}),
        "spine": ("hips", "spine04", {"spine04": 1, "spine03": 1}),
        "chest": ("spine", "spine02", {"spine02": 1, "breast.L": 1, "breast.R": 1}),
        "upperChest": ("chest", "spine01", {"spine01": 1}),
        "neck": ("upperChest", "neck01", {"neck01": 1, "neck02": .7, "neck03": .25}),
        "head": ("neck", "head", {"neck02": .3, "neck03": .75, "head": 1})}
for s in "LR":
    play |= {f"eye.{s}": ("head", f"eye.{s}", {f"eye.{s}": 1}),
             f"shoulder.{s}": ("upperChest", f"clavicle.{s}", {f"clavicle.{s}": 1, f"shoulder01.{s}": 1}),
             f"upperArm.{s}": (f"shoulder.{s}", f"upperarm01.{s}", {f"upperarm01.{s}": 1, f"upperarm02.{s}": 1}),
             f"lowerArm.{s}": (f"upperArm.{s}", f"lowerarm01.{s}", {f"lowerarm01.{s}": 1, f"lowerarm02.{s}": 1}),
             f"hand.{s}": (f"lowerArm.{s}", f"wrist.{s}", {f"wrist.{s}": 1, **{f"metacarpal{k}.{s}": 1 for k in range(1, 5)}})}
    for finger, name in enumerate(("thumb", "index", "middle", "ring", "little"), 1):
        for part in (1, 2, 3):
            play[f"{name}{part}.{s}"] = (f"{name}{part - 1}.{s}" if part > 1 else f"hand.{s}", f"finger{finger}-{part}.{s}", {f"finger{finger}-{part}.{s}": 1})
    play |= {f"upperLeg.{s}": ("hips", f"upperleg01.{s}", {f"upperleg01.{s}": 1, f"upperleg02.{s}": 1}),
             f"lowerLeg.{s}": (f"upperLeg.{s}", f"lowerleg01.{s}", {f"lowerleg01.{s}": 1, f"lowerleg02.{s}": 1}),
             f"foot.{s}": (f"lowerLeg.{s}", f"foot.{s}", {f"foot.{s}": 1}),
             f"toes.{s}": (f"foot.{s}", f"toe2-1.{s}", {n: 1 for n in names if n.startswith("toe") and n.endswith(s)})}
TAIL_JOINTS = 6
play |= {f"hair.{k}": (f"hair.{k - 1}" if k > 1 else "head", "head", {}) for k in range(1, TAIL_JOINTS + 1)}
play_names = list(play)
fold = np.zeros((len(names), len(play)))
for k, (_, _, moves) in enumerate(play.values()):
    for n, share in moves.items():
        fold[index[n], k] = share
for i, n in enumerate(names):  # What is left belongs to the face, which the shape keys move.
    if not fold[i].any():
        fold[i, play_names.index("head")] = 1
at = {n: posed(joint[source][None], np.eye(len(names))[[index[source]]])[0] for n, (_, source, _) in play.items()}

for s in "LR":  # An eye turns about the middle of its ball.
    ball = me.points[sorted({i for f in me.faces if f[0] == f"helper-{s.lower()}-eye" for i in f[1]})]
    at[f"eye.{s}"] = posed((ball.min(0) + ball.max(0))[None] / 2, np.eye(len(names))[[index["head"]]])[0]

jeans = me.fit(SYSTEM, "clothes", "female_casualsuit01")
knit = me.fit("shirts01", "clothes", "toigo_fisherman_sweater")
brows = me.fit(SYSTEM, "eyebrows", "eyebrow012")
teeth, tongue = me.fit(SYSTEM, "teeth", "teeth_base"), me.fit(SYSTEM, "tongue", "tongue01")
body = {"points": me.points, "uv": me.uv, "weights": me.weights, "units": me.units, "faces": [f for f in me.faces if f[0] == "body"]}
for part in (body, brows, jeans, knit, shoes, teeth, tongue):
    part["points"] = posed(part["points"], part["weights"])
    part["weights"] = part["weights"] @ fold


# ---- Islands of the layout -------------------------------------------------------------------
def islands(part):
    parent = {}

    def root(i):
        while parent.setdefault(i, i) != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    for f in part["faces"]:
        for t in f[2][1:]:
            parent[root(t)] = root(f[2][0])
    out = {}
    for f in part["faces"]:
        out.setdefault(root(f[2][0]), []).append(f)
    return list(out.values())


def box(part, faces):
    p, t = part["points"][sorted({i for f in faces for i in f[1]})], part["uv"][sorted({i for f in faces for i in f[2]})]
    return p.min(0), p.max(0), t.min(0), t.max(0)


pieces = {}
for fs in islands(body):
    middle = np.mean([body["uv"][t] for f in fs for t in f[2]], 0)
    where = min((("trunk", (.35, .6)), ("face", (.85, .48)), ("hand.L", (.66, .1)), ("hand.R", (.45, .1)), ("foot.L", (.28, .09)), ("foot.R", (.1, .09)),
                 ("mouth", (.84, .07)), ("socket.L", (.045, .59)), ("socket.R", (.12, .59))), key=lambda x: np.hypot(*(np.array(x[1]) - middle)))[0]
    pieces[where] = fs
collar = at["neck"]
near = lambda f: all(np.hypot(p[0] - collar[0], p[2] - collar[2] - .2) < 1.15 and p[1] > collar[1] - .75 for p in body["points"][f[1]])
pieces["neck"] = [f for f in pieces["trunk"] if near(f)]
for s in "LR":  # The arm shows a little way up the sleeve.
    end, way = at[f"hand.{s}"], at[f"lowerArm.{s}"] - at[f"hand.{s}"]
    way = way / np.linalg.norm(way)
    pieces[f"wrist.{s}"] = [f for f in pieces["trunk"] if (body["weights"][f[1]][:, play_names.index(f"lowerArm.{s}")] > .3).all() and ((body["points"][f[1]] - end) @ way < 1.0).all()]
print({k: len(v) for k, v in pieces.items()})
legs = [fs for fs in islands(jeans) if box(jeans, fs)[1][1] < at["spine"][1] + .8]
legs = [f for fs in legs for f in fs]
print("jeans", len(legs), "faces", *[b.round(2) for b in box(jeans, legs)[:2]], "sweater", *[b.round(2) for b in box(knit, knit["faces"])[:2]])


# ---- Meshes ----------------------------------------------------------------------------------
blender = lambda p: np.column_stack([p[:, 0], -p[:, 2], p[:, 1]])  # To Blender's axes, and back.
upright = lambda p: np.column_stack([p[:, 0], p[:, 2], -p[:, 1]])


class Mesh:
    """Faces of a part in Blender, refined. Shape keys move the mesh before it is refined, so they stay smooth."""

    def __init__(self, name, part, faces=None, levels=0, pieces=None):
        self.name, self.part, self.levels, self.shaped = name, part, levels, None
        faces = part["faces"] if faces is None else faces
        self.used = np.array(sorted({i for f in faces for i in f[1]}))
        where = {v: i for i, v in enumerate(self.used)}
        m = bpy.data.meshes.new(name)
        m.from_pydata(blender(part["points"][self.used] * METRE).tolist(), [], [[where[i] for i in f[1]] for f in faces])
        layer = m.uv_layers.new(name="UVMap")
        layer.data.foreach_set("uv", np.array([part["uv"][t] for f in faces for t in f[2]]).ravel())
        m.polygons.foreach_set("use_smooth", [True] * len(m.polygons))
        if pieces is not None:
            for _ in range(int(max(pieces)) + 1):
                m.materials.append(None)
            m.polygons.foreach_set("material_index", pieces)
        self.object = bpy.data.objects.new(name, m)
        bpy.context.scene.collection.objects.link(self.object)
        for k in range(part["weights"].shape[1]):
            w = part["weights"][self.used, k]
            if w.max() > .001:
                group = self.object.vertex_groups.new(name=play_names[k])
                for i in np.nonzero(w > .001)[0]:
                    group.add([int(i)], float(w[i]), "REPLACE")
        if levels:
            change = self.object.modifiers.new("smooth", "SUBSURF")
            change.levels = change.render_levels = levels

    def move(self, weights=None):  # weights: shares of the shape keys.
        p = self.part["points"][self.used].copy()
        for n, w in (weights or {}).items():
            p += w * self.part["units"][n][self.used]
        self.object.data.vertices.foreach_set("co", blender(p * METRE).ravel())
        self.object.data.update()

    def read(self):
        m = self.object.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
        p, n = np.empty(len(m.vertices) * 3), np.empty(len(m.vertices) * 3, np.float32)
        m.vertices.foreach_get("co", p)
        m.vertex_normals.foreach_get("vector", n)
        return m, upright(p.reshape(-1, 3)), upright(n.reshape(-1, 3))

    def bend(self):  # What each shape key does to every point and to its normal.
        if self.shaped is None:
            _, points, normals = self.read()
            points, normals, self.shaped = points.copy(), normals.copy(), {}
            for n in SHAPES:
                if np.abs(self.part["units"][n][self.used]).max() < .0015:
                    continue
                self.move({n: 1})
                _, p, q = self.read()
                self.shaped[n] = ((p - points).astype(np.float32), (q - normals).astype(np.float32))
            self.move()
        return self.shaped

    def save(self, name=None, piece=None, shapes=False, uv=None):
        """One point for each place in the picture, with what the shape keys do to it."""
        name = name or self.name
        self.move()
        shaped = self.bend() if shapes else {}
        m, points, normals = self.read()
        m.calc_loop_triangles()
        count = len(m.loop_triangles)
        corner, loops, uvs, piece_of = np.empty(count * 3, int), np.empty(len(m.loops), int), np.empty(len(m.loops) * 2), np.empty(count, int)
        m.loop_triangles.foreach_get("loops", corner)
        m.loop_triangles.foreach_get("material_index", piece_of)
        m.loops.foreach_get("vertex_index", loops)
        m.uv_layers[0].data.foreach_get("uv", uvs)
        uvs = uvs.reshape(-1, 2)
        weights = np.zeros((len(points), len(play_names)))
        groups = [play_names.index(g.name) for g in self.object.vertex_groups]
        for i, v in enumerate(m.vertices):
            for g in v.groups:
                weights[i, groups[g.group]] = g.weight
        if piece is not None:
            corner = corner[np.repeat(piece_of == piece, 3)]
        key = np.column_stack([loops[corner], np.round(uvs[corner] * 1e5)]).astype(int)
        unique, first, back = np.unique(key, axis=0, return_index=True, return_inverse=True)
        source, flat = unique[:, 0], uvs[corner[first]]
        out = {"P": points[source], "N": normals[source], "UV": flat if uv is None else uv(flat), "W": weights[source], "T": back.reshape(-1, 3)}
        kept = [n for n, (d, _) in shaped.items() if np.abs(d[source]).max() > 5e-5]
        if kept:
            out |= {"D": np.array([shaped[n][0][source] for n in kept]), "DN": np.array([shaped[n][1][source] for n in kept]), "shapes": np.array(kept)}
        return keep(name, out)


saved = {}


def keep(name, part):
    np.savez(os.path.join(work, name + ".npz"), **{**part, "UV": part["UV"] * [1, -1] + [0, 1]})  # glTF counts from the top.
    print(name, len(part["P"]), "points", len(part["T"]), "triangles", len(part.get("shapes", [])), "shapes")
    saved[name] = part
    return part


# ---- Pictures --------------------------------------------------------------------------------
def read(path):  # Rows from the bottom, values as stored.
    i = bpy.data.images.load(path)
    i.colorspace_settings.name = "Non-Color"
    out = np.empty(i.size[0] * i.size[1] * 4, np.float32)
    i.pixels.foreach_get(out)
    out = out.reshape(i.size[1], i.size[0], 4)
    bpy.data.images.remove(i)
    return out


def write(name, pixels, colour=False):
    h, w = pixels.shape[:2]
    full = np.ones((h, w, 4), np.float32)
    full[..., :pixels.shape[2]] = np.clip(pixels, 0, 1)
    i = bpy.data.images.new(name, w, h, alpha=True)
    i.colorspace_settings.name = "sRGB" if colour else "Non-Color"
    i.pixels.foreach_set(full.ravel())
    i.filepath_raw = os.path.join(work, name + ".png")
    i.file_format = "PNG"
    i.save()
    bpy.data.images.remove(i)


def blur(a, sigma):
    h, w = a.shape[:2]
    y, x = np.fft.fftfreq(h)[:, None], np.fft.rfftfreq(w)[None]
    k = np.exp(-2 * (math.pi * sigma) ** 2 * (x * x + y * y))
    return np.fft.irfft2(np.fft.rfft2(a, axes=(0, 1)) * (k if a.ndim == 2 else k[..., None]), (h, w), axes=(0, 1)).astype(np.float32)


def resize(a, h, w):
    y, x = (np.arange(h) + .5) * a.shape[0] / h - .5, (np.arange(w) + .5) * a.shape[1] / w - .5
    y0, x0 = np.clip(np.floor(y).astype(int), 0, a.shape[0] - 1), np.clip(np.floor(x).astype(int), 0, a.shape[1] - 1)
    y1, x1 = np.minimum(y0 + 1, a.shape[0] - 1), np.minimum(x0 + 1, a.shape[1] - 1)
    fy, fx = np.clip(y - y0, 0, 1)[:, None, None], np.clip(x - x0, 0, 1)[None, :, None]
    flat = a.ndim == 2
    a = a[..., None] if flat else a
    out = (a[y0][:, x0] * (1 - fx) + a[y0][:, x1] * fx) * (1 - fy) + (a[y1][:, x0] * (1 - fx) + a[y1][:, x1] * fx) * fy
    return (out[..., 0] if flat else out).astype(np.float32)


def bumps(height, strength):  # Height in pixels to a tangent-space normal map.
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * .5 * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * .5 * strength
    n = np.stack([-dx, -dy, np.ones_like(dx)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * .5 + .5


def cells(h, w, step, spread, sigma):  # Dots on a jittered grid, soft and of uneven depth.
    out = np.zeros((h, w), np.float32)
    y, x = np.mgrid[0:h // step, 0:w // step]
    y = ((y + .5 + (random.random(y.shape) - .5) * spread) * step).astype(int).clip(0, h - 1)
    x = ((x + .5 + (random.random(x.shape) - .5) * spread) * step).astype(int).clip(0, w - 1)
    out[y, x] = random.uniform(.25, 1, y.shape)
    return blur(out, sigma) * (2 * math.pi * sigma ** 2)


grain = lambda h, w, sigma: (lambda n: n / n.std())(blur(random.normal(size=(h, w)).astype(np.float32), sigma))


def stamp(mesh, values, w, h):  # Values of points painted into the picture of a part.
    uv, out, seen = mesh["UV"] * [w, h] - .5, np.zeros((h, w, values.shape[1])), np.zeros((h, w), bool)
    for tri in mesh["T"]:
        a, b, c = uv[tri]
        d = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(d) < 1e-12:
            continue
        x0, y0 = np.maximum(np.floor(np.minimum(np.minimum(a, b), c) - 1), 0).astype(int)
        x1, y1 = np.minimum(np.ceil(np.maximum(np.maximum(a, b), c) + 1), [w - 1, h - 1]).astype(int)
        y, x = np.mgrid[y0:y1 + 1, x0:x1 + 1]
        r = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / d
        q = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / d
        s = 1 - r - q
        edge = min(1.2 / max(math.sqrt(abs(d)), 1e-6), 1)  # A little over the edge, for filtering.
        inside = (r >= -edge) & (q >= -edge) & (s >= -edge)
        inner = (r >= 0) & (q >= 0) & (s >= 0)
        take = inside & (inner | ~seen[y0:y1 + 1, x0:x1 + 1])
        y, x = y[take], x[take]
        out[y, x] = s[take][:, None] * values[tri[0]] + r[take][:, None] * values[tri[1]] + q[take][:, None] * values[tri[2]]
        seen[y, x] |= inner[take]
        seen[y, x] = True
    return out, seen


# ---- The skin --------------------------------------------------------------------------------
skins = [read(os.path.join(packs, SYSTEM, "files", "skins", n, p))[..., :3] for n, p in (
    ("young_african_female", "young_darkskinned_female_diffuse.png"),
    ("young_asian_female", "young_lightskinned_female_diffuse3.png"),
    ("young_caucasian_female2", "young_lightskinned_female_diffuse2.png"))]
skin = .22 * skins[0] + .30 * skins[1] + .48 * skins[2]


def corners(faces, rim=.006):
    t = me.uv[sorted({t for f in faces for t in f[2]})]
    return t.min(0) - rim, t.max(0) + rim


def cropped(low, high, h, w):
    size = skin.shape[0]
    y, x = low[1] * size + (np.arange(h) + .5) / h * (high[1] - low[1]) * size - .5, low[0] * size + (np.arange(w) + .5) / w * (high[0] - low[0]) * size - .5
    padded = np.pad(skin, ((0, 1), (0, 1), (0, 0)), mode="edge")
    y0, x0 = np.clip(y.astype(int), 0, size - 1), np.clip(x.astype(int), 0, size - 1)
    fy, fx = (y - y0)[:, None, None].astype(np.float32), (x - x0)[None, :, None].astype(np.float32)
    row = lambda k: padded[k][:, x0] * (1 - fx) + padded[k][:, x0 + 1] * fx
    return row(y0) * (1 - fy) + row(y0 + 1) * fy


def treat(low, high, h, w, dot, freckles):
    """Colour, relief and gloss of a piece of skin. dot is the size of a pixel in shares of one on the face."""
    large = cropped(low, high, h, w)
    grey = large.mean(-1)
    s = lambda x: x / dot
    creases = np.abs(grain(h, w, s(2.2)))
    patches = np.clip(.75 + .35 * grain(h, w, s(60)), .3, 1.3)
    relief = -cells(h, w, max(3, round(s(9))), .9, s(1.5)) * .9 - cells(h, w, max(2, round(s(6))), .9, max(s(1.0), .6)) * .4 - .18 * np.clip(1.2 - creases, 0, 1)
    painted = blur(grey, s(1.2)) - blur(grey, s(9))  # Lips, lids and folds are in the photograph.
    relief = relief * patches + painted * 13
    colour = resize(large, h // 2, w // 2)  # Averaging three skins removes freckles and blush. Restore part of them.
    s = lambda x: x / dot / 2
    colour = colour + .6 * (colour - blur(colour, s(90))) + .02 * resize(patches - .75, h // 2, w // 2)[..., None] * np.array([1, -.35, -.3])
    colour = colour * (1 + .05 * resize(relief / np.abs(relief).max(), h // 2, w // 2)[..., None])
    for sigma, much in ((6, .025), (28, .03)):  # Blood shows unevenly, more in green and blue than in red.
        colour = colour * (1 - much * grain(h // 2, w // 2, s(sigma)).clip(-2, 2)[..., None] * np.array([.35, 1, 1.05]))
    colour = colour * (1 - freckles * cells(h // 2, w // 2, max(4, round(s(60))), 1, s(3.4)).clip(0, 1)[..., None] * np.array([.6, 1, 1.2]))
    gloss = np.clip(.5 - .10 * resize(relief * patches, h // 2, w // 2), .34, .72)
    return colour, bumps(relief, .42 * min(1, 1 / dot)), gloss


face_low, face_high = corners(pieces["face"])
H, W = 4096, 2048
if PICTURES:
    face_colour, face_relief, face_gloss = treat(face_low, face_high, H, W, 1, .16)
to_face = lambda uv: (uv - face_low) / (face_high - face_low)

# The face, the neck and the inside of the mouth are one surface, refined and then cut, so that neither a gap nor a
# step in the light shows. The body of the model is only made where the clothes leave it open.
order = ("face", "mouth", "neck")
whole = Mesh("whole", body, [f for n in order for f in pieces[n]], 2, np.repeat(np.arange(3), [len(pieces[n]) for n in order]))


def close_lips():
    """At rest the lips of the mesh stand up to a millimetre apart beside the middle. Bring them together."""
    for _ in range(3):
        whole.move()
        _, q, n = whole.read()
        q = q * 1000
        edge = np.array(sorted({i for f in pieces["mouth"] for i in f[1]} & {i for f in pieces["face"] for i in f[1]}))
        rim = body["points"][edge] * METRE * 1000
        height, front = rim[:, 1].mean(), rim[:, 2].max()
        close = (np.abs(q[:, 1] - height) < 9) & (q[:, 2] > front - 16) & (np.abs(q[:, 0]) < 27)
        x = np.arange(-24, 25.0)
        gap, upper_, lower_ = np.zeros(len(x)), np.zeros(len(x)), np.zeros(len(x))
        for k, at_ in enumerate(x):
            slice_ = close & (np.abs(q[:, 0] - at_) < 1.0)
            up, down = slice_ & (n[:, 1] < -.55), slice_ & (n[:, 1] > .55)
            if up.any() and down.any():
                upper_[k], lower_[k] = q[up, 1].min(), q[down, 1].max()
                gap[k] = upper_[k] - lower_[k]
        k = np.nonzero(upper_)[0]
        print("the lips stand", gap[k[2:-2]].max().round(2), "mm apart at most, over", x[k[0]], "to", x[k[-1]])
        want = np.where(upper_ != 0, np.clip(gap + .22, 0, 2), 0)
        line = (upper_ + lower_) / 2
        line[upper_ == 0] = np.interp(x[upper_ == 0], x[k], line[k])
        for v in whole.used:
            a = body["points"][v] * METRE * 1000
            if abs(a[0]) > 26 or a[2] < front - 18 or abs(a[1] - height) > 16:
                continue
            away = a[1] - np.interp(a[0], x, line)
            jaw = -me.units["jawOpen"][v][1]
            side = 1 if jaw < np.interp(abs(a[0]), [0, 10, 15, 19, 21.5], [.16, .15, .12, .119, .1225]) else -1  # The jaw carries the lower lip.
            body["points"][v][1] -= side * .5 * np.interp(a[0], x, want) * math.exp(-(away / 7) ** 2) / METRE / 1000


close_lips()
face = whole.save("face", 0, True, to_face)
mouth_low, mouth_high = corners(pieces["mouth"], .002)
mouth = whole.save("mouth", 1, True, lambda uv: (uv - mouth_low) / (mouth_high - mouth_low))
bpy.data.objects[whole.object.name].hide_render = True

# The neck, the hands and the wrists share a picture.
spots = {n: corners(pieces[n], .004 if n == "neck" else .003) for n in ("neck", "hand.L", "hand.R", "wrist.L", "wrist.R")}
ROOM = {"neck": ((0, .5), (.75, 1)), "wrist.L": ((.75, .5), (1, .75)), "wrist.R": ((.75, .75), (1, 1)), "hand.L": ((0, 0), (.5, .5)), "hand.R": ((.5, 0), (1, .5))}


def settle(n):  # From the layout of MakeHuman to the shared picture.
    (low, high), (a, b) = spots[n], np.array(ROOM[n])
    return lambda uv: (uv - low) / (high - low) * (b - a) + a


neck = whole.save("neck", 2, True, settle("neck"))
for s in "LR":
    names_ = f"hand.{s}", f"wrist.{s}"
    arm = Mesh("arm." + s, body, pieces[names_[0]] + pieces[names_[1]], 1, np.repeat([0, 1], [len(pieces[n]) for n in names_]))
    for k, n in enumerate(names_):
        arm.save(n, k, uv=settle(n))
LIMB = 2048
limb_colour, limb_relief = np.zeros((LIMB // 2, LIMB // 2, 3), np.float32), np.zeros((LIMB, LIMB, 3), np.float32)
limb_gloss = np.zeros((LIMB // 2, LIMB // 2), np.float32)
for n, (low, high) in spots.items() if PICTURES else ():
    (x0, y0), (x1, y1) = [[int(v * LIMB) for v in c] for c in ROOM[n]]
    dot = (high[0] - low[0]) / (x1 - x0) / ((face_high[0] - face_low[0]) / W)
    c, r, g = treat(low, high, y1 - y0, x1 - x0, dot, .10)
    limb_colour[y0 // 2:y1 // 2, x0 // 2:x1 // 2], limb_relief[y0:y1, x0:x1], limb_gloss[y0 // 2:y1 // 2, x0 // 2:x1 // 2] = c, r, g

# ---- The hair --------------------------------------------------------------------------------
# Four kinds of card side by side, from full to a few loose strands. Strands run along v.
def strands():
    h, w = 1024, 1024
    colour, cover = np.zeros((h, w, 3), np.float32), np.zeros((h, w), np.float32)
    height, depth = np.zeros((h, w), np.float32), np.zeros((h, w), np.float32)
    v = (np.arange(h) + .5) / h
    for card, count in enumerate((560, 330, 240, 38)):
        left, width = card * w // 4 + 10, w // 4 - 20
        for k in range(count):
            layer = k / count
            u = random.uniform(.03, .97)
            start, end = random.uniform(0, (.05, .13, 1, .12)[card]), random.uniform(.55, 1) if card else random.uniform(.8, 1)
            if card == 2:  # This kind lies at the hairline: a few strands begin at once, the others little by little.
                start = .28 * start ** .5
            bend = random.normal(0, .02 + .02 * card) * np.sin(v * random.uniform(2, 5) + random.uniform(0, 6)) + \
                random.normal(0, .015 + .012 * card) * v ** 2
            x = left + np.clip(u + bend, .005, .995) * width
            thick = (random.uniform(.8, 1.7) if card < 2 else random.uniform(.6, 1.15) * np.clip(.62 + (v - start) / .10 * .38, .62, 1) if card == 2 else random.uniform(.5, .85)) * np.clip((end - v) / .25, 0, 1) ** .5 * np.clip((v - start) / .07, 0, 1) ** .8
            deep = random.uniform(.3, 1) ** .7  # How far out this strand lies between its neighbours.
            tone = np.array([.36, .235, .15]) * random.uniform(.62, 1.32) * (1 + .4 * v[:, None] ** 2 * [1, .85, .6])
            if card == 1:
                thick = thick * np.clip(.5 + (v - start) / .10 * .5, .5, 1)
            if card:  # Hair is fine and light at the root. Dark roots would read as stubble.
                light = np.clip(1 - (v - .02) / .075, 0, 1) if card < 3 else np.clip(1.15 - v, 0, 1)
                tone = tone + (np.array([.60, .435, .335]) * random.uniform(.88, 1.1) - tone) * light[:, None] * .85
            for o in range(-2, 3):
                column = np.floor(x).astype(int) + o
                away = np.abs(column + .5 - x)
                here = np.clip(thick - away + .5, 0, 1)
                ok = (column >= card * w // 4) & (column < (card + 1) * w // 4) & (here > 0)
                r, c, a = np.nonzero(ok)[0], column[ok], here[ok][:, None]
                colour[r, c] = colour[r, c] * (1 - a) + tone[ok] * a
                cover[r, c] = np.maximum(cover[r, c], a[:, 0])
                height[r, c] = np.maximum(height[r, c] * (1 - a[:, 0]), (layer * 5 + np.sqrt(np.clip(1 - (away[ok] / 2) ** 2, 0, 1)) * 1.6) * a[:, 0])
                round_ = np.sqrt(np.clip(1 - (away[ok] / (thick[ok] + .6)) ** 2, 0, 1))
                depth[r, c] = depth[r, c] * (1 - a[:, 0]) + deep * (.35 + .65 * round_) * (.55 + .45 * layer) * a[:, 0]
    solid_ = np.clip((v - .03) / .05, 0, 1)[:, None] * np.clip((.84 - v) / .06, 0, 1)[:, None] > random.uniform(size=(h, w // 4 - 20))  # The full kind is closed, so neither sun nor scalp comes through.
    first = cover[:, 10:w // 4 - 10]
    under_ = colour[:, 10:w // 4 - 10]
    under_[(first < .5) & solid_] = np.array([.25, .16, .10])
    first[solid_] = 1
    for _ in range(24):  # Colour under the edges, so that filtering finds no black.
        empty = colour.sum(-1) == 0
        near_ = [np.roll(colour, s, a) for a in (0, 1) for s in (-1, 1)]
        filled = sum(near_) / np.maximum(sum((x.sum(-1, keepdims=True) > 0) for x in near_), 1)
        colour[empty] = filled[empty]
    return colour, cover, height, depth


colour, cover, height, depth = strands()
write("hair-albedo", np.dstack([colour, cover]), True)
write("hair-normal", bumps(height, .35))
write("hair-orm", np.dstack([depth, np.full_like(depth, .3), np.zeros_like(depth)]))
random = np.random.default_rng(8)

# The skull as a distance from its middle in each direction, without the ears.
skull = BVHTree.FromPolygons([Vector(p) for p in blender(face["P"])], [t.tolist() for t in face["T"]])
crown = Vector(blender(at["head"][None] * METRE)[0]) + Vector((0, -.012, .045))
rows, columns = 96, 192


def bearing(row, column):
    a, b = math.pi * row / (rows - 1), 2 * math.pi * column / columns
    return Vector((math.sin(a) * math.cos(b), math.sin(a) * math.sin(b), math.cos(a)))


reach = np.zeros((rows, columns), np.float32)
for r in range(rows):
    for c in range(columns):
        hits, start, d = [], crown.copy(), bearing(r, c)
        for _ in range(6):
            hit = skull.ray_cast(start, d)
            if hit[0] is None:
                break
            hits.append((hit[0] - crown).length)
            start = hit[0] + d * 1e-4
        reach[r, c] = hits[0] if hits else .1
for _ in range(2):  # Ears stand out. Take the lower of the ground on both sides.
    wide = np.stack([np.minimum(np.roll(reach, k, 1), np.roll(reach, -k, 1)) for k in (0, 7, 12)])
    level = np.maximum(wide[1], wide[2]) + .002
    bearings = np.abs(np.cos(2 * math.pi * np.arange(columns) / columns))[None, :]
    heights = np.arange(rows)[:, None] / (rows - 1)
    reach = np.where((reach > level) & (bearings > .8) & (heights > .5), level, reach)
wrapped = np.concatenate([reach[::-1], reach, reach[::-1]])
reach = np.clip(blur(wrapped, 1.6)[rows:2 * rows], reach - .0005, reach + np.where(heights > .6, .0012, .004))  # Smooth, close to the skin and never below it.


def ground(d):
    r = math.acos(max(-1, min(1, d.z))) / math.pi * (rows - 1)
    c = (math.atan2(d.y, d.x) / (2 * math.pi) % 1) * columns
    r0, c0 = min(int(r), rows - 2), int(c) % columns
    a = reach[r0, c0] * (1 - c % 1) + reach[r0, (c0 + 1) % columns] * (c % 1)
    b = reach[r0 + 1, c0] * (1 - c % 1) + reach[r0 + 1, (c0 + 1) % columns] * (c % 1)
    return a * (1 - r % 1) + b * (r % 1)


cards = {"P": [], "N": [], "UV": [], "W": [], "T": []}
of_head = np.eye(len(play))[play_names.index("head")]


def card(path, across, facing, width, kind, across_steps=1, span=(0, 1), tip=.65, weights=None):  # facing: where the hair as a whole faces.
    first, steps = len(cards["P"]), len(path) - 1
    for i, p in enumerate(path):
        along = (path[min(i + 1, steps)] - path[max(i - 1, 0)]).normalized()
        side = (across[i] - along * across[i].dot(along)).normalized()
        for j in range(across_steps + 1):
            t = j / across_steps - .5
            w = width * (1 - (1 - tip) * (i / steps) ** 3)
            q = p + side * t * w - facing[i] * ((abs(t) * 2) ** 2 - (across_steps == 1)) * w * .05
            cards["P"].append(q)
            cards["N"].append((facing[i] + side * t * .12).normalized())
            cards["UV"].append(((kind + .04 + .92 * j / across_steps) / 4, span[0] + (span[1] - span[0]) * i / steps))
            cards["W"].append(of_head if weights is None else weights[i])
    for i in range(steps):
        for j in range(across_steps):
            a = first + i * (across_steps + 1) + j
            cards["T"] += [(a, a + 1, a + across_steps + 2), (a, a + across_steps + 2, a + across_steps + 1)]


knot = Vector((0, .90, .43)).normalized()  # Where the tie sits: behind, above the middle.
tie = crown + knot * (ground(knot) + .013)
TIE_WAY = Vector((0, 1, -.18)).normalized()  # Along the hair where the tie holds it.

# Where the hair begins, in degrees down from the top, for a bearing from the forehead round to the nape: high
# over the brow, higher still at the temples, down before the ear, up over it and low behind.
LINE = ((0, 49), (10, 49), (20, 50.5), (30, 53.5), (40, 58), (48, 65), (56, 75), (63, 88), (69, 101), (76, 104),
        (83, 97), (90, 90), (100, 97), (112, 110), (125, 119), (140, 124), (180, 126))


def from_front(b):  # The bearing of the forehead is -90 degrees.
    return abs((math.degrees(b) + 90 + 180) % 360 - 180)


def hairline(b, uneven=1):
    return math.radians(np.interp(from_front(b), *zip(*LINE)) + uneven * (1.6 * math.sin(7 * b + 1) + 1.1 * math.sin(17 * b) + .8 * math.sin(31 * b + 2) + .6 * math.sin(53 * b)))


STEPS, TAIL = 8, 13  # Pieces of a card along its hair.
PART = -.22  # The parting, beside the middle.


# Combed to the tie from a root on the skull. In front the hair falls to its side of the parting first,
# so it runs along the forehead. `loose` is how far from the hairline it stays, in radians.
def comb(start, lift, wander, loose=.02, falls=None):
    aside = falls or (1 if start.x > PART * max(0, 1 - max(start.y, 0) * 2) else -1)
    front = np.clip((.42 - start.y) / .75, 0, 1)
    front = front * front * (3 - 2 * front) * np.clip((start.z + .1) / .5, 0, 1)
    middle = (start + knot) * .5
    way = (middle.normalized() + Vector((aside * .30, -.05, -.06)) * float(front)).normalized()
    bent = way * 2 - middle
    own = crown + start * ground(start) - tie
    own = (own - TIE_WAY * own.dot(TIE_WAY)).normalized()
    path, sides = [], []
    for i in range(STEPS + 1):
        t = (i / STEPS) ** .95
        d = (start * (1 - t) ** 2 + bent * 2 * t * (1 - t) + knot * t * t).normalized()
        d = (d + Vector((0, 0, 1)) * wander * math.sin(math.pi * t)).normalized()
        b, a = math.atan2(d.y, d.x), math.acos(d.z)
        if d.y < .3 and t > .02:  # Never over the forehead.
            most = hairline(b) - loose
            if a > most:
                a = most
                d = Vector((math.sin(a) * math.cos(b), math.sin(a) * math.sin(b), math.cos(a)))
        rise = lift * min(1, t * 4 + .1) * (1 - .6 * t ** 4) + .0010
        p, last = crown + d * (ground(d) + rise), float(smooth(.74, 1, t))  # At its end the hair leaves the head and runs into the tie, each on its own side.
        path.append(p.lerp(tie - TIE_WAY * .003 + own * (.0085 + lift * .5), last))
        sides.append(d.lerp(own, last).normalized())
    out = []
    for i in range(STEPS + 1):
        along = (path[min(i + 1, STEPS)] - path[max(i - 1, 0)]).normalized()
        out.append(along.cross(sides[i]).normalized())
    return path, out, sides


def root_at(b, a):
    return Vector((math.sin(a) * math.cos(b), math.sin(a) * math.sin(b), math.cos(a)))


def parting(u, aside):  # From the forehead (0) to behind the top of the head (1), a hair's breadth to one side.
    y = -.70 + .95 * u
    x = PART * (1 - .55 * u) - aside * .03  # Rooted a little beyond it, so the scalp stays a thin line.
    return Vector((x, y, math.sqrt(max(0, 1 - x * x - y * y))))


for k in range(80):  # Close to the skull and dense all the way to the tie, so that no skin shows between the others.
    b = 2 * math.pi * k / 80
    for start in (.93 if from_front(b) > 80 else .8, .62):  # Its ends are blunt. Finer cards cover them at the brow.
        path, across, facing = comb(root_at(b, hairline(b) * start), .0004, 0, .06 if from_front(b) > 80 else .12)
        card(path, across, facing, .025, 0, span=(0, .74))  # Narrow, or their flat sides stand off the temples.
for layer, (count, lift, kind) in enumerate(((28, .0010, 0), (34, .0026, 1), (34, .0044, 1), (30, .0060, 2))):
    for aside in (-1, 1):  # From the parting.
        for k in range(count):
            u = (k + random.uniform(-.4, .4)) / count
            path, across, facing = comb(parting(min(max(u, 0), 1), aside), lift * random.uniform(.8, 1.25), random.normal(0, .015),
                                        random.uniform(.01, .10) + .03 * (3 - layer) * random.random(), aside)
            card(path, across, facing, random.uniform(.021, .031), kind, 2 if layer > 1 else 1)
for layer, (count, lift, kind) in enumerate(((76, .0012, 1), (76, .0028, 1), (70, .0044, 2))):
    for k in range(count):  # From the hairline and from between.
        b = 2 * math.pi * (k + random.uniform(-.4, .4)) / count
        for ring in range(2 if layer < 1 else 1):
            a = hairline(b) * ((.93, .97, 1)[layer] if ring == 0 else random.uniform(.45, .8)) + random.normal(0, (.03, .04, .045)[layer])
            path, across, facing = comb(root_at(b, a), lift * random.uniform(.8, 1.25), random.normal(0, .02), random.uniform(0, .06))
            card(path, across, facing, random.uniform(.020, .029) * (1.25 if ring else .85), kind if ring or from_front(b) > 80 else 2, 2 if layer > 1 else 1)
for k in range(270):  # Fine short hair in front of the hairline and under the nape, so that neither ends in a hard edge. The last 105 are not drawn; they only advance the random generator, which keeps the tail unchanged.
    b = (-90 + (random.uniform(-104, 104) if k < 120 else 180 + random.uniform(-62, 62))) * math.pi / 180
    a, length = hairline(b) + math.radians(random.triangular(-5, -1, 2.6)), random.uniform(.016, .034)
    path, across, facing = comb(root_at(b, a), .0003, random.normal(0, .03), -.13)
    lean, gone, line_ = random.normal(0, .14), [0], []
    for p, q in zip(path, path[1:]):
        gone.append(gone[-1] + (q - p).length)
    for s in range(4):
        far = length * s / 3
        n = max(i for i in range(STEPS) if gone[i] <= far)
        line_.append((path[n].lerp(path[n + 1], (far - gone[n]) / (gone[n + 1] - gone[n])) + across[n] * lean * far * s / 3 + facing[n] * .0004 * (s / 3) ** 2, across[n], facing[n]))
    wide = random.uniform(.010, .018)
    if k < 165:
        card(*map(list, zip(*line_)), wide, 3, tip=.8)
for k in range(52):  # Single stray hairs that break the outline. The last 12 only advance the random generator.
    b = random.uniform(0, 2 * math.pi)
    path, across, facing = comb(root_at(b, hairline(b) * random.uniform(.3, .95)), random.uniform(.0052, .0072), random.normal(0, .03))
    wide = random.uniform(.007, .012)
    if k < 40:
        card(path, across, facing, wide, 3)

# The tail bends down from the tie, widest in its upper half, with ends of many lengths. Its joints lie on its middle:
# hair.1 at the tie and the last one at the tip. Each turns the piece below it.
LONG, STIFF = .33, 6.0


def tail_line(length, stiff, steps):
    p, out = tie.copy(), []
    for i in range(steps + 1):
        fallen = math.pi / 2 * 1.04 * (1 - math.exp(-stiff * i / steps))  # From straight back to straight down.
        out.append((p.copy(), fallen))
        p += Vector((0, math.cos(fallen), -math.sin(fallen))) * length / steps
    return out


line = [p for p, _ in tail_line(LONG, STIFF, 100)]
for k in range(TAIL_JOINTS):
    at[f"hair.{k + 1}"] = upright(np.array(line[round(100 * k / (TAIL_JOINTS - 1))])[None])[0] / METRE


def tail_weights(share):  # share: how far down the tail, 1 at the last joint. A joint turns its piece alone in the middle of it.
    w = np.zeros(len(play))
    s = np.clip(share * (TAIL_JOINTS - 1) - .5, 0, TAIL_JOINTS - 1)
    low, f = int(min(s, TAIL_JOINTS - 2)), 0
    f = min(s - low, 1)
    w[play_names.index(f"hair.{low + 1}")] += 1 - f
    w[play_names.index(f"hair.{low + 2}")] += f
    return w


for k in range(84):
    turn_ = random.uniform(0, 2 * math.pi)
    inner = k < 26  # A full middle, so that no light shows through the tail.
    apart, spread, length = random.uniform(.001, .007) if inner else random.uniform(.007, .017), random.uniform(.5, 1), random.uniform(.24, .37)
    sway, path, across, facing, weights = random.uniform(-.012, .012), [], [], [], []
    # The band draws the hair together where it begins.
    for i, (middle, fallen) in enumerate(tail_line(length, STIFF * length / LONG * random.uniform(.92, 1.08), TAIL)):
        t = i / TAIL
        out = Vector((math.cos(turn_), math.sin(turn_) * math.sin(fallen), math.sin(turn_) * math.cos(fallen)))
        facing.append((out + Vector((0, .3, .1))).normalized())
        path.append(middle + out * apart * (1 if i or inner else .5) * (1 + spread * math.sin(math.pi * t ** .8) - .5 * t * t) + Vector((sway * t * t, 0, 0)))
        across.append(Vector((-math.sin(turn_), math.cos(turn_) * math.sin(fallen), math.cos(turn_) * math.cos(fallen))))
        weights.append(tail_weights(t * length / LONG))
    card(path, across, facing, random.uniform(.015, .023), 0 if inner else (1, 2, 1, 2, 2)[k % 5], span=(0 if inner else .1, 1), tip=.25, weights=weights)  # Behind the light ends of the hairline.
hair = {k: np.array(v) for k, v in cards.items()}
a, b, c = [hair["P"][hair["T"][:, k]] for k in range(3)]  # The front of a card is the side that its light comes from.
back = (np.cross(b - a, c - a) * hair["N"][hair["T"]].sum(1)).sum(1) < 0
hair["T"][back] = hair["T"][back][:, ::-1]
hair["P"], hair["N"] = upright(hair["P"]), upright(hair["N"])
keep("hair", hair)


def ring(middle, axis, radius, thick, around, across):  # The band.
    axis = Vector(axis).normalized()
    a = axis.orthogonal().normalized()
    b, p, n, t = axis.cross(a), [], [], []
    for i in range(around):
        out = a * math.cos(2 * math.pi * i / around) + b * math.sin(2 * math.pi * i / around)
        for j in range(across):
            q = out * math.cos(2 * math.pi * j / across) + axis * math.sin(2 * math.pi * j / across) * 1.25
            p.append(middle + out * radius + q * thick)
            n.append(q.normalized())
            c, d = (i + 1) % around, (j + 1) % across
            t += [(i * across + j, c * across + j, c * across + d), (i * across + j, c * across + d, i * across + d)]
    p, n = upright(np.array(p)), upright(np.array(n))
    return {"P": p, "N": n, "UV": np.zeros((len(p), 2)), "W": np.repeat(of_head[None], len(p), 0), "T": np.array(t)}


keep("band", ring(tie + Vector((0, .004, 0)), TIE_WAY, .0150, .0042, 28, 8))

# ---- Clothes, brows and teeth ----------------------------------------------------------------
sweater = Mesh("sweater", knit, levels=1).save()
# Under the collar the skin draws back, so it never comes through the knit when the shoulders move.
over = BVHTree.FromPolygons([Vector(p) for p in sweater["P"]], [t.tolist() for t in sweater["T"]])
under = np.array([over.ray_cast(Vector(p - n * .008), Vector(n), .07)[0] is not None for p, n in zip(neck["P"], neck["N"].astype(float))])
open_ = neck["P"][~under]
deep_ = np.array([np.sqrt(((open_ - p) ** 2).sum(1).min()) if u else 0 for p, u in zip(neck["P"], under)])
neck["P"] = neck["P"] - neck["N"] * (.010 * smooth(.003, .020, deep_))[:, None]
neck["T"] = neck["T"][(deep_[neck["T"]] < .030).any(1)]
neck = keep("neck", neck)
low_leg, high_leg = np.array([0, 0]), np.array([.76, .575])
trousers = Mesh("jeans", jeans, legs, levels=1).save(uv=lambda uv: (uv - low_leg) / (high_leg - low_leg))
hem = jeans["points"][sorted({i for f in legs for i in f[1]}), 1].min()
shown_ = [f for f in shoes["faces"] if shoes["points"][f[1], 1].min() < hem + .12]  # The socks end inside the trousers.
boots = Mesh("shoes", shoes, shown_).save()
# Both brows take the finer of the two drawings. Their inner ends lie higher and thinner than in the drawing, which frowns.
p, sides_ = brows["points"] * METRE, {}
for f in brows["faces"]:
    for v, t in zip(f[1], f[2]):
        sides_.setdefault(p[v][0] > 0, {})[tuple(np.round(p[v] * [1 if p[v][0] < 0 else -1, 1, 1] * 1e4).astype(int))] = (v, t)
brows["uv"] = brows["uv"].copy()
twin = {v: brows["uv"][sides_[False][min(sides_[False], key=lambda q: sum((a - b) ** 2 for a, b in zip(q, where_)))][1]].copy() for where_, (v, _) in sides_[True].items()}
for f in brows["faces"]:
    for v, t in zip(f[1], f[2]):
        brows["uv"][t] = twin.get(v, brows["uv"][t])


def skin_at(x, y):  # How far the skin lies in front.
    return -skull.ray_cast(Vector((x, -.4, y)), Vector((0, 1, 0)))[0].y


for v in sorted({v for f in brows["faces"] for v in f[1]}):
    x, y, z = p[v]
    out = abs(x) * 1000
    middle = np.interp(out, [8, 14, 20, 26, 32, 38, 44, 50], [1503.9, 1505.7, 1507.0, 1507.9, 1508.7, 1508.5, 1506.9, 1504.3]) / 1000
    high = middle + (y - middle) * (1 - .30 * float(smooth(27, 9, out))) + .0030 * float(smooth(33, 8, out)) + (.0004 if x > 0 else 0)
    brows["points"][v] = np.array([x, high, z + skin_at(x, high) - skin_at(x, y)]) / METRE
brow = Mesh("brows", brows).save(shapes=True)
# The teeth are new (teeth.py). Those of MakeHuman only say how the jaw carries the lower row.
model = Mesh("teeth", teeth)
model.move()
stand, ride = model.read()[1].copy(), model.bend()
carries = np.linalg.norm(ride["jawOpen"][0], axis=1) > .002
line_ = body["points"][sorted({i for f in pieces["mouth"] for i in f[1]} & {i for f in pieces["face"] for i in f[1]})] * METRE * 1000
P, N, UV, T, low = dentition(line_[np.abs(line_[:, 0]) < 1][:, 1].mean() - .4, line_[:, 2].max() - 5.2)
P, by_three = P / 1000, lambda p: np.column_stack([p, np.ones(len(p))])
moves = {}
for n in ("jawOpen", "jawForward", "jawLeft", "jawRight"):
    m, *_ = np.linalg.lstsq(by_three(stand[carries]), ride[n][0][carries], rcond=None)
    q = N + N @ m[:3]
    moves[n] = ((by_three(P) @ m) * low[:, None], (q / np.linalg.norm(q, axis=1, keepdims=True) - N) * low[:, None])
weights = np.zeros((len(P), len(play)))
weights[:, play_names.index("head")] = 1
jaws = keep("teeth", {"P": P, "N": N, "UV": UV, "W": weights, "T": T, "D": np.array([d for d, _ in moves.values()], np.float32),
                      "DN": np.array([d for _, d in moves.values()], np.float32), "shapes": np.array(list(moves))})
lick = Mesh("tongue", tongue, levels=1).save(shapes=True)

json.dump({"joints": [{"name": n, "parent": up, "at": (at[n] * METRE).tolist()} for n, (up, _, _) in play.items()]}, open(os.path.join(work, "joints.json"), "w"), indent=1)
print("height", max(p["P"][:, 1].max() for p in saved.values()).round(3), "m")
if not PICTURES:
    sys.exit()

folder = os.path.join(packs, SYSTEM, "files")
folds = read(os.path.join(folder, "clothes", "female_casualsuit01", "female_casualsuit01_normal.png"))[: int(4096 * .575), : int(4096 * .76), :3]
denim = read(os.path.join(folder, "clothes", "female_casualsuit01", "female_casualsuit01_diffuse.png"))[: int(2048 * .575), : int(2048 * .76), :3]
shade = read(os.path.join(folder, "clothes", "female_casualsuit01", "female_casualsuit01_ao.png"))[: int(2048 * .575), : int(2048 * .76), 0]
denim = resize(denim, 1024, 1024)
denim = (denim.mean(-1, keepdims=True) * .35 + denim * .65) * np.array([.66, .66, .72])
weave = grain(1024, 1024, .7)
denim = denim * (1 + .05 * weave[..., None])
write("denim-albedo", denim, True)
write("denim-normal", resize(folds, 1024, 1024) + np.dstack([.03 * weave, .03 * np.roll(weave, 3, 1), np.zeros_like(weave)]))
write("denim-orm", np.dstack([resize(shade, 512, 512), np.full((512, 512), .85), np.zeros((512, 512))]))
write("shoe-albedo", resize(read(os.path.join(folder, "clothes", "shoes05", "shoes05_diffuse.png"))[..., :3], 512, 512), True)
hairs = resize(read(os.path.join(folder, "eyebrows", "eyebrow012", "eyebrow012.png")), 512, 512)
hairs[..., :3] = hairs[..., :3] * .5 + np.array([.13, .085, .055])
hairs[..., 3] *= (1 - .35 * smooth(.76, .90, np.arange(512) / 512) - .65 * smooth(.88, .95, np.arange(512) / 512))[None, :]  # Fewer hairs towards the nose.
write("brow-albedo", hairs, True)

# The knit of the sweater: ribs along the body and along the sleeves, each a row of stitches like braids.
size = 2048
sheets = sorted(islands(knit), key=lambda fs: -len(fs))
kind = np.zeros((size, size), np.int8)  # 1: ribs beside each other along u. 2: along v.
for fs in sheets:
    low, high = box(knit, fs)[2:]
    middle = box(knit, fs)[0][0] + box(knit, fs)[1][0]
    along_v = abs(middle) > 3  # A sleeve lies on its side.
    print("sheet", len(fs), low.round(3), high.round(3), "sleeve" if along_v else "body")
    tris = np.array([(f[2][0], f[2][k], f[2][k + 1]) for f in fs for k in range(1, len(f[2]) - 1)])
    _, seen = stamp({"UV": knit["uv"], "T": tris}, np.zeros((len(knit["uv"]), 1)), size, size)
    kind[seen] = 2 if along_v else 1
y, x = np.mgrid[0:size, 0:size].astype(np.float32)
RIB, STITCH = 17.0, 11.0  # Pixels.
wave = lambda across, along: (lambda r: np.sqrt(np.clip(np.cos(r), 0, 1)) + .55 * np.clip(np.cos(r), 0, 1) * np.abs(np.cos(math.pi * (along / STITCH + .9 * np.abs(np.sin(r))))))(2 * math.pi * across / RIB)
stitches = np.where(kind == 2, wave(y, x), wave(x, y))
soft = lambda s, g: grain(size, size, s) * g
drape = soft(44, 26) + soft(90, 34) + soft(18, 5)
fuzz = grain(size, size, 1.0)
write("cloth-normal", bumps(drape + stitches * 2.3 + fuzz * .16, .42))
wool = np.array([.335, .425, .40]) * (1 + .05 * grain(size, size, 3)[..., None] + .05 * fuzz[..., None]) * (.76 + .24 * np.clip(stitches, 0, 1.3) / 1.3)[..., None]
write("cloth-albedo", resize(wool, 1024, 1024), True)
knit_shade = resize(.55 + .45 * np.clip(stitches, 0, 1), 1024, 1024)


# ---- Ambient occlusion ----------------------------------------------------------------------
# Baked with the mouth open, so that the lips do not leave a dark line on each other.
def solid(name, part, pose=None):
    p = part["P"].copy()
    for n, w in (pose or {}).items():
        if n in part.get("shapes", []):
            p += w * part["D"][list(part["shapes"]).index(n)]
    m = bpy.data.meshes.new(name)
    m.from_pydata(blender(p).tolist(), [], part["T"].tolist())
    m.uv_layers.new(name="UVMap").data.foreach_set("uv", part["UV"][part["T"].ravel()].ravel())
    m.polygons.foreach_set("use_smooth", [True] * len(m.polygons))
    o = bpy.data.objects.new(name, m)
    bpy.context.scene.collection.objects.link(o)
    return o


for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
OPEN = {"jawOpen": .5, "mouthFunnel": .25}
solids = {n: solid(n, p, OPEN) for n, p in saved.items() if n not in ("brows",)}
world = bpy.data.worlds.new("world")
bpy.context.scene.world = world


def bake(name, w, h, samples, far):
    o = solids[name]
    image = bpy.data.images.new(name, w, h, float_buffer=True)
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    node = m.node_tree.nodes.new("ShaderNodeTexImage")
    node.image = image
    m.node_tree.nodes.active = node
    o.data.materials.clear()
    o.data.materials.append(m)
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    scene = bpy.context.scene
    scene.render.engine, scene.cycles.device, scene.cycles.samples = "CYCLES", "CPU", samples
    scene.render.threads_mode, scene.render.threads = "FIXED", 4
    scene.render.bake.margin = 12
    world.light_settings.distance = far
    bpy.ops.object.bake(type="AO")
    out = np.empty(w * h * 4, np.float32)
    image.pixels.foreach_get(out)
    return out.reshape(h, w, 4)[..., 0]


occluded = blur(bake("face", 1024, 2048, 40, .06), .8)

# The roots, painted on the skin below the hair and a few millimetres beyond it. Without them the edge
# of the cards looks like the edge of a cap.
place_of, seen = stamp(face, blender(face["P"]), 1024, 2048)
where = place_of - np.array(crown)
distance = np.maximum(np.linalg.norm(where, axis=-1), 1e-4)
tilt, side = np.arccos(np.clip(where[..., 2] / distance, -1, 1)), np.arctan2(where[..., 1], where[..., 0])
bearings_ = np.linspace(-math.pi, math.pi, 721)
edges = np.interp(side, bearings_, [hairline(b, .5) for b in bearings_])
floor_ = reach[np.clip((tilt / math.pi * (rows - 1)).round().astype(int), 0, rows - 1), (side / (2 * math.pi) % 1 * columns).astype(int) % columns]
inside = np.where(distance < floor_ + .004, (edges - tilt) * .1, -1)  # Metres behind the hairline. The ears have none.
inside = np.where(seen, inside, -1)
grown = blur(smooth(-.003, .013, inside), 2.5) * seen
fine = blur(random.normal(size=grown.shape).astype(np.float32), .8)
grown = np.clip(grown + .30 * fine / fine.std() * grown * (1 - grown), 0, 1)[..., None] * .88
below = place_of[..., 2] < crown.z - .05  # Under the ends at the nape the shade of the hair is soft.


# A plain colour outside the parts and under the hair, where the texture is never visible. It compresses well.
def plain(pixels, seen, colour):
    h, w = pixels.shape[:2]
    keep_ = np.clip(resize(blur(seen.astype(np.float32), 3), h, w) * 2.4, 0, 1)[..., None]
    keep_ = np.where(keep_ < .02, 0, keep_)
    return pixels * keep_ + np.array(colour, np.float32)[:pixels.shape[2]] * (1 - keep_)


flat_normal, dark = (.5, .5, 1), np.array([.20, .13, .09])
shown = seen & (inside < .022)
write("face-albedo", plain(face_colour * (1 - grown) + dark * grown, shown, dark), True)
write("face-normal", plain(face_relief, shown, flat_normal))
oily = np.exp(-(where[..., 0] / .02) ** 2) * (where[..., 1] < 0)  # Forehead, nose and chin shine more than the cheeks.
gloss = np.clip(face_gloss + .13 - .2 * oily, .32, .8)
hidden = grown[..., 0]  # The scalp lies in the shade of the hair and has no shine.
write("face-orm", plain(np.dstack([occluded * (1 - .75 * hidden), gloss + (.9 - gloss) * hidden, np.zeros_like(occluded)]), shown, (.25, .9, 0)))

limb_shade, limb_seen = np.ones((LIMB // 2, LIMB // 2), np.float32), np.zeros((LIMB // 2, LIMB // 2), bool)
for n in spots:
    (x0, y0), (x1, y1) = [[int(v * LIMB / 2) for v in c] for c in ROOM[n]]
    limb_shade[y0:y1, x0:x1] = blur(bake(n, LIMB // 2, LIMB // 2, 24, .06), .8)[y0:y1, x0:x1]
    limb_seen |= stamp(saved[n], np.zeros((len(saved[n]["P"]), 1)), LIMB // 2, LIMB // 2)[1]
write("limb-albedo", plain(limb_colour, limb_seen, (.6, .42, .34)), True)
write("limb-normal", plain(limb_relief, limb_seen, flat_normal))
write("limb-orm", plain(np.dstack([limb_shade, np.clip(limb_gloss + .1, .34, .8), np.zeros_like(limb_gloss)]), limb_seen, (1, .6, 0)))
write("cloth-orm", np.dstack([knit_shade * resize(blur(bake("sweater", 512, 512, 24, .12), 1), 1024, 1024), np.full((1024, 1024), .85), np.zeros((1024, 1024))]))

# The inside of the mouth: the colour of the lips where it begins, dark flesh further in. Teeth warm, gums wet.
deep = mouth["P"][:, 2] - mouth["P"][:, 2].max()
rim = {tuple(k) for k in np.round(face["P"] * 1e5).astype(int)}
border = np.array([tuple(k) in rim for k in np.round(mouth["P"] * 1e5).astype(int)])
away = np.sqrt(((mouth["P"][:, None] - mouth["P"][border][None]) ** 2).sum(2)).min(1) if border.any() else -deep
sample = lambda image, uv: image[np.clip((uv[:, 1] * image.shape[0]).astype(int), 0, image.shape[0] - 1), np.clip((uv[:, 0] * image.shape[1]).astype(int), 0, image.shape[1] - 1)]
lip = np.median(sample(face_colour, face["UV"][[tuple(k) in {tuple(q) for q in np.round(mouth["P"][border] * 1e5).astype(int)} for k in np.round(face["P"] * 1e5).astype(int)]]), 0)
print("the lips are", lip.round(2), "where the mouth begins,", int(border.sum()), "points on the edge,", (away.max() * 1000).round(1), "mm deep")
in_ = smooth(.001, .012, away)[:, None]
flesh, _ = stamp(mouth, lip * (1 - in_) + np.array([.50, .20, .18]) * in_, 256, 256)
wet = grain(256, 256, 2)[..., None]
write("mouth-albedo", flesh * (1 + .05 * wet), True)
write("mouth-orm", np.dstack([.35 + .65 * blur(bake("mouth", 256, 256, 40, .05), 1), np.full((256, 256), .42), np.zeros((256, 256))]))
teeth_colour, teeth_rough = enamel(1024, grain)
write("teeth-albedo", teeth_colour, True)
write("teeth-orm", np.dstack([blur(bake("teeth", 512, 512, 40, .035), .7), resize(teeth_rough, 512, 512), np.zeros((512, 512))]))
rough_tongue = resize(read(os.path.join(folder, "tongue", "tongue01", "tongue01_diffuse.png"))[..., :3], 512, 512)
write("tongue-albedo", (.55 * rough_tongue + .45 * rough_tongue.mean(-1, keepdims=True)) * np.array([.84, .60, .58]), True)
write("tongue-normal", bumps(-cells(512, 512, 5, .9, 1.2) * 1.0 + grain(512, 512, 6) * 1.2, .8))
write("tongue-orm", np.dstack([blur(bake("tongue", 256, 256, 40, .04), 1), np.full((256, 256), .34), np.zeros((256, 256))]))
