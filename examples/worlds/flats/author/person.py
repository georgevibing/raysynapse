# SPDX-License-Identifier: MIT
# Makes the driver of Salt Flats from MakeHuman's CC0 mesh, shapes and textures. The person is invented.
#
#   blender -b --factory-startup -P person.py -- MAKEHUMAN PACK OUTPUT
#
# MAKEHUMAN is a checkout of the makehuman repository and PACK the unpacked system assets. sources.json
# names both. OUTPUT receives driver.glb. Hair, pores and the eyeballs are made here.
import json
import math
import os
import sys

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree
from mathutils.kdtree import KDTree

core, pack, output = [os.path.abspath(p) for p in sys.argv[sys.argv.index("--") + 1:][:3]]
data = os.path.join(core, "makehuman", "data")
os.makedirs(output, exist_ok=True)
random = np.random.default_rng(7)
bpy.ops.wm.read_factory_settings(use_empty=True)


# ---- Reading ---------------------------------------------------------------------------------
def load_obj(path):
    points, uvs, faces, group = [], [], [], ""
    for line in open(path, encoding="utf8"):
        word = line.split()
        if not word:
            continue
        if word[0] == "v":
            points.append([float(x) for x in word[1:4]])
        elif word[0] == "vt":
            uvs.append([float(x) for x in word[1:3]])
        elif word[0] == "g":
            group = word[1]
        elif word[0] == "f":
            corners = [c.split("/") for c in word[1:]]
            faces.append((group, [int(c[0]) - 1 for c in corners], [int(c[1]) - 1 for c in corners]))
    return np.array(points), np.array(uvs), faces


base, base_uv, base_faces = load_obj(os.path.join(data, "3dobjs", "base.obj"))


def shape(name, weight):
    for line in open(os.path.join(data, "targets", name + ".target"), encoding="utf8"):
        if line[0] != "#" and line.strip():
            i, x, y, z = line.split()
            base[int(i)] += weight * np.array([float(x), float(y), float(z)])


def both(name, weight, uneven=0.0):
    folder, part = name.split("/")
    shape(f"{folder}/l-{part}", weight * (1 + uneven))
    shape(f"{folder}/r-{part}", weight * (1 - uneven))


# ---- The person ------------------------------------------------------------------------------
shape("macrodetails/universal-female-young-averagemuscle-averageweight", 1)
for origin, share in (("african", .42), ("asian", .2), ("caucasian", .38)):
    shape(f"macrodetails/{origin}-female-young", share)
shape("head/head-oval", .5)
shape("head/head-age-incr", .12)
shape("head/head-scale-depth-incr", .1)
both("cheek/cheek-bones-incr", .45, .06)
both("cheek/cheek-volume-decr", .22, -.1)
shape("chin/chin-width-decr", .22)
shape("chin/chin-bones-decr", .4)
shape("forehead/forehead-scale-vert-decr", .2)
shape("chin/chin-prominent-incr", .16)
shape("nose/nose-width2-decr", .2)
shape("nose/nose-hump-incr", .12)
shape("nose/nose-point-width-decr", .18)
shape("nose/nose-nostrils-width-decr", .2)
shape("mouth/mouth-upperlip-volume-incr", .25)
shape("mouth/mouth-lowerlip-volume-incr", .2)
shape("mouth/mouth-scale-horiz-incr", .15)
shape("mouth/mouth-angles-up", .34)
both("eyes/eye-height2-decr", .05, .3)
both("eyes/eye-corner2-up", .2, .08)
shape("eyebrows/eyebrows-angle-up", .35)
shape("eyebrows/eyebrows-trans-up", .12)
shape("neck/neck-scale-horiz-decr", .15)

bones = json.load(open(os.path.join(data, "rigs", "default.mhskel"), encoding="utf8"))
names = list(bones["bones"])
index = {n: i for i, n in enumerate(names)}
joint = {n: base[bones["joints"][n + "____head"]].mean(0) for n in names}
tail = {n: base[bones["joints"][n + "____tail"]].mean(0) for n in names}
weights = np.zeros((len(base), len(names)))
for n, pairs in json.load(open(os.path.join(data, "rigs", "default_weights.mhw"), encoding="utf8"))["weights"].items():
    for i, w in pairs:
        weights[i, index[n]] = w
total = weights.sum(1, keepdims=True)
weights = np.divide(weights, total, out=np.zeros_like(weights), where=total > 0)
weights[total[:, 0] == 0, index["root"]] = 1


# Clothes, lashes and brows name three points of the body and a distance from them.
def fit(folder, name):
    path = os.path.join(pack, folder, name)
    points, uvs, faces = load_obj(os.path.join(path, name + ".obj"))
    scale, rows, hidden, part = [1, 1, 1], [], [], ""
    for line in open(os.path.join(path, name + ".mhclo"), encoding="utf8"):
        word = line.split()
        if not word or word[0][0] == "#":
            continue
        if word[0][1:] == "_scale":
            axis = "xyz".index(word[0][0])
            scale[axis] = abs(base[int(word[1])][axis] - base[int(word[2])][axis]) / float(word[3])
        elif word[0] == "verts":
            part = "verts"
        elif word[0] == "delete_verts":
            part = "delete"
        elif part == "verts" and word[0].lstrip("-").isdigit():
            rows.append([float(x) for x in word])
        elif part == "delete":
            last = None
            span = False
            for x in word:
                if x == "-":
                    span = True
                    continue
                hidden.extend(range(last + 1, int(x) + 1) if span else [int(x)])
                last, span = int(x), False
    place, bind = np.zeros((len(rows), 3)), np.zeros((len(rows), len(names)))
    for i, r in enumerate(rows):
        if len(r) == 1:
            place[i], bind[i] = base[int(r[0])], weights[int(r[0])]
            continue
        at, share, offset = [int(x) for x in r[:3]], np.array(r[3:6]), np.array(r[6:9])
        place[i] = share @ base[at] + offset * scale
        kept = np.clip(share, 0, None)
        bind[i] = kept @ weights[at] / kept.sum()
    return {"points": place, "uv": uvs, "faces": faces, "weights": bind, "hidden": set(hidden)}


# ---- The pose --------------------------------------------------------------------------------
def turn(axis, degrees):
    return np.array(Matrix.Rotation(math.radians(degrees), 3, Vector(axis)))


def toward(start, end):
    return np.array(Vector(start).rotation_difference(Vector(end)).to_matrix())


rotation = {}


def carried(n):  # How the joints above n turn it.
    n = bones["bones"][n]["parent"]
    return carried(n) @ rotation.get(n, np.eye(3)) if n else np.eye(3)


def aim(first, last, target):  # Turn the limb between two joints to a direction in the world.
    rotation[first] = toward(joint[last] - joint[first], carried(first).T @ np.array(target, float))


# The weight rests on the right leg. The hip sinks over the loose left knee and the shoulders lean back against it.
rotation["root"] = turn((0, 0, 1), -5)
for n in ("spine04", "spine03", "spine02"):
    rotation[n] = turn((0, 0, 1), 2.6)
rotation["neck01"] = turn((0, 0, 1), -2.8)
aim("upperleg01.R", "lowerleg01.R", (.05, -1, .02))
aim("lowerleg01.R", "foot.R", (.02, -1, -.05))
aim("upperleg01.L", "lowerleg01.L", (.13, -1, .27))
aim("lowerleg01.L", "foot.L", (.10, -1, -.13))
for side, out in (("L", 16), ("R", -6)):  # Flat soles, the toes of the loose leg turned out.
    rotation[f"foot.{side}"] = carried(f"foot.{side}").T @ turn((0, 1, 0), out)
for side, s in (("L", 1), ("R", -1)):
    rotation[f"clavicle.{side}"] = turn((0, 0, 1), -s * 3)
    aim(f"upperarm01.{side}", f"lowerarm01.{side}", (s * .25, -1, -.08 if s > 0 else -.02))
    aim(f"lowerarm01.{side}", f"wrist.{side}", (s * .13, -1, .34 if s > 0 else .16))
    rotation[f"wrist.{side}"] = turn((0, 1, 0), -s * 20)
    for finger in range(2, 6):
        for part, bend in ((1, 10 + 3 * s), (2, 20 + 3 * s), (3, 12)):
            rotation[f"finger{finger}-{part}.{side}"] = turn((.25 * s, 0, 1), -s * (bend + 2 * finger))
placed = {}


def place(n):
    if n not in placed:
        parent = bones["bones"][n]["parent"]
        r, t = place(parent) if parent else (np.eye(3), np.zeros(3))
        own = rotation.get(n)
        placed[n] = (r, t) if own is None else (r @ own, t + r @ (joint[n] - own @ joint[n]))
    return placed[n]


frames = [place(n) for n in names]
turns, shifts = np.array([f[0] for f in frames]), np.array([f[1] for f in frames])


def posed(points, bind):
    return np.einsum("vb,bij,vj->vi", bind, turns, points) + bind @ shifts


shoes = fit("clothes", "shoes05")
shifts[:, 1] -= posed(shoes["points"], shoes["weights"])[:, 1].min()  # The soles stand on the ground.

# The joints that move while the world plays. All others are part of the pose above.
play = {"root": None, "chest": "root", "neck": "chest", "head": "neck", "eye.L": "head", "eye.R": "head",
        "lid.L": "head", "lid.R": "head"}
at = {"root": joint["root"], "chest": joint["spine02"], "neck": joint["neck01"], "head": joint["head"],
      "eye.L": joint["eye.L"], "eye.R": joint["eye.R"], "lid.L": joint["eye.L"], "lid.R": joint["eye.R"]}
at = {n: posed(p[None], np.eye(len(names))[[index[{"chest": "spine02", "neck": "neck01", "lid.L": "eye.L", "lid.R": "eye.R"}.get(n, n)]]])[0]
      for n, p in at.items()}


def runtime(n):
    if n in ("eye.L", "eye.R"):
        return n
    if n in ("orbicularis03.L", "orbicularis03.R"):
        return "lid." + n[-1]
    while n:
        if n == "head":
            return "head"
        if n.startswith("neck"):
            return "neck"
        if n in ("spine01", "spine02"):
            return "chest"
        n = bones["bones"][n]["parent"]
    return "root"


play_names = list(play)
fold = np.zeros((len(names), len(play_names)))
for i, n in enumerate(names):
    fold[i, play_names.index(runtime(n))] = 1

lashes, brows = fit("eyelashes", "eyelashes01"), fit("eyebrows", "eyebrow001")
suit = fit("clothes", "male_worksuit01")
body = {"points": base, "uv": base_uv, "weights": weights,
        "faces": [f for f in base_faces if f[0] == "body" and not all(i in suit["hidden"] or i in shoes["hidden"] for i in f[1])]}
for part in (body, lashes, brows, suit, shoes):
    part["points"] = posed(part["points"], part["weights"])
    part["weights"] = part["weights"] @ fold


# ---- Meshes ----------------------------------------------------------------------------------
METRE = .1  # MakeHuman counts in decimetres.


def blend(p):  # To Blender's axes. The exporter turns them back.
    return (p[0] * METRE, -p[2] * METRE, p[1] * METRE)


def mesh(name, part, faces=None, levels=0, material=None, pieces=None):
    faces = part["faces"] if faces is None else faces
    used = sorted({i for f in faces for i in f[1]})
    where = {v: i for i, v in enumerate(used)}
    m = bpy.data.meshes.new(name)
    m.from_pydata([blend(part["points"][v]) for v in used], [], [[where[i] for i in f[1]] for f in faces])
    layer = m.uv_layers.new(name="UVMap")
    layer.data.foreach_set("uv", np.array([part["uv"][t] for f in faces for t in f[2]]).ravel())
    m.polygons.foreach_set("use_smooth", [True] * len(m.polygons))
    if pieces:
        for _ in set(pieces):
            m.materials.append(None)
        m.polygons.foreach_set("material_index", pieces)
    o = bpy.data.objects.new(name, m)
    bpy.context.scene.collection.objects.link(o)
    for g, n in enumerate(play_names):
        group = o.vertex_groups.new(name=n)
        for v in used:
            if part["weights"][v, g] > .001:
                group.add([where[v]], float(part["weights"][v, g]), "REPLACE")
    if levels:
        change = o.modifiers.new("smooth", "SUBSURF")
        change.levels = change.render_levels = levels
        done = bpy.data.meshes.new_from_object(o.evaluated_get(bpy.context.evaluated_depsgraph_get()))
        o.modifiers.clear()
        o.data = done
    if material:
        o.data.materials.clear()
        o.data.materials.append(material)
    return o


def surface(name, albedo=None, normal=None, orm=None, colour=(1, 1, 1, 1), rough=.5, cutoff=None, soft=False, both_sides=False):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nodes, links = m.node_tree.nodes, m.node_tree.links
    shader = nodes["Principled BSDF"]
    shader.inputs["Base Color"].default_value = colour
    shader.inputs["Roughness"].default_value = rough
    shader.inputs["Metallic"].default_value = 0
    m.use_backface_culling = not both_sides
    if albedo:
        t = nodes.new("ShaderNodeTexImage")
        t.image = albedo
        links.new(t.outputs["Color"], shader.inputs["Base Color"])
        if soft:
            links.new(t.outputs["Alpha"], shader.inputs["Alpha"])
        elif cutoff:  # The exporter reads this comparison as an alpha test.
            test = nodes.new("ShaderNodeMath")
            test.operation = "GREATER_THAN"
            test.inputs[1].default_value = cutoff
            links.new(t.outputs["Alpha"], test.inputs[0])
            links.new(test.outputs[0], shader.inputs["Alpha"])
    if normal:
        t = nodes.new("ShaderNodeTexImage")
        t.image = normal
        bump = nodes.new("ShaderNodeNormalMap")
        links.new(t.outputs["Color"], bump.inputs["Color"])
        links.new(bump.outputs["Normal"], shader.inputs["Normal"])
    if orm:
        t = nodes.new("ShaderNodeTexImage")
        t.image = orm
        split = nodes.new("ShaderNodeSeparateColor")
        links.new(t.outputs["Color"], split.inputs["Color"])
        links.new(split.outputs["Green"], shader.inputs["Roughness"])
        group = bpy.data.node_groups.get("glTF Material Output") or bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
        if "Occlusion" not in [i.name for i in group.interface.items_tree]:
            group.interface.new_socket("Occlusion", in_out="INPUT", socket_type="NodeSocketFloat")
        out = nodes.new("ShaderNodeGroup")
        out.node_tree = group
        links.new(split.outputs["Red"], out.inputs["Occlusion"])
    return m


# ---- Pictures --------------------------------------------------------------------------------
def read(path):  # Rows from the bottom, values as stored.
    i = bpy.data.images.load(path)
    i.colorspace_settings.name = "Non-Color"
    out = np.empty(i.size[0] * i.size[1] * 4, np.float32)
    i.pixels.foreach_get(out)
    out = out.reshape(i.size[1], i.size[0], 4)
    bpy.data.images.remove(i)
    return out


def write(name, pixels, colour=False, kind="PNG"):
    h, w = pixels.shape[:2]
    full = np.ones((h, w, 4), np.float32)
    full[..., :pixels.shape[2]] = np.clip(pixels, 0, 1)
    i = bpy.data.images.new(name, w, h, alpha=True)
    i.colorspace_settings.name = "sRGB" if colour else "Non-Color"
    i.pixels.foreach_set(full.ravel())
    i.filepath_raw = os.path.join(output, name + (".png" if kind == "PNG" else ".jpg"))
    i.file_format = kind
    i.save()
    i.source = "FILE"
    return i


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
    a = a if a.ndim == 3 else a[..., None]
    out = (a[y0][:, x0] * (1 - fx) + a[y0][:, x1] * fx) * (1 - fy) + (a[y1][:, x0] * (1 - fx) + a[y1][:, x1] * fx) * fy
    return out.astype(np.float32)


def bumps(height, strength):  # Height in pixels to a tangent-space normal map.
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * .5 * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * .5 * strength
    n = np.stack([-dx, -dy, np.ones_like(dx)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * .5 + .5


# ---- The skin --------------------------------------------------------------------------------
# Head and neck are one island of the layout. They get a picture of their own.
parent = list(range(len(base_uv)))


def root(i):
    while parent[i] != i:
        parent[i] = parent[parent[i]]
        i = parent[i]
    return i


for f in base_faces:
    if f[0] == "body":
        for t in f[2][1:]:
            parent[root(t)] = root(f[2][0])
middle = min(range(len(base_uv)), key=lambda i: abs(base_uv[i][0] - .92) + abs(base_uv[i][1] - .485))
island = root(middle)
head_faces = [f for f in body["faces"] if root(f[2][0]) == island]
limb_faces = [f for f in body["faces"] if root(f[2][0]) != island]
corners = base_uv[sorted({t for f in head_faces for t in f[2]})]
low, high = corners.min(0) - .006, corners.max(0) + .006
print("head island", low, high, len(head_faces), "faces;", len(limb_faces), "on the limbs")

skins = [read(os.path.join(pack, "skins", n, p))[..., :3] for n, p in (
    ("young_african_female", "young_darkskinned_female_diffuse.png"),
    ("young_asian_female", "young_lightskinned_female_diffuse3.png"),
    ("young_caucasian_female2", "young_lightskinned_female_diffuse2.png"))]
skin = .5 * skins[0] + .28 * skins[1] + .22 * skins[2]
size = skin.shape[0]
crop = skin[int(low[1] * size):int(high[1] * size), int(low[0] * size):int(high[0] * size)]
H, W = 4096, 2048
large = resize(crop, H, W)
grey = large.mean(-1)
print("face picture", crop.shape, "to", H, W)


def cells(h, w, step, spread, sigma):  # Dots on a jittered grid, soft and of uneven depth.
    out = np.zeros((h, w), np.float32)
    y, x = np.mgrid[0:h // step, 0:w // step]
    y = ((y + .5 + (random.random(y.shape) - .5) * spread) * step).astype(int).clip(0, h - 1)
    x = ((x + .5 + (random.random(x.shape) - .5) * spread) * step).astype(int).clip(0, w - 1)
    out[y, x] = random.uniform(.25, 1, y.shape)
    return blur(out, sigma) * (2 * math.pi * sigma ** 2)


noise = random.normal(size=(H, W)).astype(np.float32)
creases = blur(noise, 2.2)
creases = np.abs(creases) / creases.std()
patches = blur(random.normal(size=(H, W)).astype(np.float32), 60)
patches = np.clip(.75 + .35 * patches / patches.std(), .3, 1.3)
relief = -cells(H, W, 9, .9, 1.5) * .9 - cells(H, W, 6, .9, 1.0) * .4 - .18 * np.clip(1.2 - creases, 0, 1)
painted = blur(grey, 1.2) - blur(grey, 9)  # Lips, lids and folds are in the photograph.
relief = relief * patches + painted * 22
face_relief = bumps(relief, 1.1)
face_colour = resize(large, H // 2, W // 2)  # Three skins together lose their freckles and blush, so bring some of that back.
face_colour = face_colour + .7 * (face_colour - np.dstack([blur(face_colour[..., i], 45) for i in range(3)])) + \
    .02 * resize(patches - .75, H // 2, W // 2) * np.array([1, -.35, -.3])
face_colour = face_colour * (1 + .05 * resize(relief / np.abs(relief).max(), H // 2, W // 2))
for sigma, much in ((3, .025), (14, .03)):  # Blood shows unevenly, more in green and blue than in red.
    blood = blur(random.normal(size=(H // 2, W // 2)).astype(np.float32), sigma)
    face_colour = face_colour * (1 - much * (blood / blood.std()).clip(-2, 2)[..., None] * np.array([.35, 1, 1.05]))
face_colour = face_colour * (1 - .22 * cells(H // 2, W // 2, 30, 1, 1.7).clip(0, 1)[..., None] * np.array([.6, 1, 1.2]))  # Faint freckles.
gloss = np.clip(.5 - .10 * resize(relief * patches, H // 2, W // 2)[..., 0], .34, .72)

limb_colour = resize(skin, 1024, 1024)
limb_height = -cells(1024, 1024, 5, .9, 1.0) * .5 + (blur(skin.mean(-1), 1) - blur(skin.mean(-1), 8))[::2, ::2] * 22
limb_relief = bumps(limb_height, .5)

for f in head_faces:
    for t in f[2]:
        parent[t] = island
moved = base_uv.copy()
own = [i for i in range(len(base_uv)) if root(i) == island]
moved[own] = (base_uv[own] - low) / (high - low)
body["uv"] = moved

# One surface for both, refined and then cut, so that neither a gap nor a step in the light shows at the neck.
whole = mesh("whole", body, head_faces + limb_faces, 2, pieces=[0] * len(head_faces) + [1] * len(limb_faces))


def spot(v):
    return tuple(round(x * 1e5) for x in v.co)


normal_at = {spot(v): v.normal.copy() for v in whole.data.vertices}


def cut(name, piece):
    o = whole.copy()
    o.name, o.data = name, whole.data.copy()
    o.data.name = name
    bpy.context.scene.collection.objects.link(o)
    b = bmesh.new()
    b.from_mesh(o.data)
    bmesh.ops.delete(b, geom=[f for f in b.faces if f.material_index != piece], context="FACES")
    b.to_mesh(o.data)
    b.free()
    o.data.polygons.foreach_set("material_index", [0] * len(o.data.polygons))
    o.data.materials.clear()
    o.data.normals_split_custom_set_from_vertices([normal_at[spot(v)] for v in o.data.vertices])
    return o


face, limbs = cut("face", 0), cut("limbs", 1)
bpy.data.objects.remove(whole)
seam = {spot(v) for v in face.data.vertices} & {spot(v) for v in limbs.data.vertices}

# ---- The eyes --------------------------------------------------------------------------------
# A ball of 12 mm with the bulge of a human cornea. The back is out of sight and left out.
eye_picture = .2 * read(os.path.join(pack, "eyes", "materials", "brownlight_eye.png"))[..., :3] + \
    .8 * read(os.path.join(pack, "eyes", "materials", "brown_eye.png"))[..., :3]
s = eye_picture.shape[0]
red = np.clip((eye_picture[..., 0] - eye_picture[..., 2] - .12) * 6, 0, 1)[..., None]  # The iris.
eye_picture = eye_picture * (1 - red) + red * eye_picture.mean(-1, keepdims=True) * np.array([1.45, .98, .62])
cx, cy, ball = int(.29 * s), int(.29 * s), int(.285 * s)
eye_colour = resize(eye_picture[cy - ball:cy + ball, cx - ball:cx + ball], 512, 512)
R, cornea, iris = .012, .0078, .0059


def eyeball(side):
    helper = np.array(sorted({i for f in base_faces if f[0] == f"helper-{side.lower()}-eye" for i in f[1]}))
    bind = np.zeros((1, len(names)))
    bind[0, index["eye." + side]] = 1
    points = posed(base[helper], np.repeat(bind, len(helper), 0)) * METRE
    centre, radius = (points.max(0) + points.min(0)) / 2, (points.max(0) - points.min(0)).max() / 2
    print("eye", side, "centre", centre.round(4), "radius", round(float(radius), 5))
    scale = radius / R
    verts, uvs, faces = [], [], []
    rings, spokes = 40, 64
    top = math.sqrt(R * R - iris * iris) + (cornea - math.sqrt(cornea ** 2 - iris ** 2))
    for i in range(rings + 1):
        angle = (i / rings) ** 1.15 * 1.85
        r, z = R * math.sin(angle), R * math.cos(angle)
        if angle < 1.2 and r < iris:
            z = top - cornea + math.sqrt(cornea ** 2 - r * r)
        for j in range(spokes):
            a = 2 * math.pi * j / spokes
            p = np.array([r * math.cos(a), r * math.sin(a), z]) * scale
            verts.append(centre + p)
            flat = min(angle / 1.85 * 1.02, 1) * .5 if angle > math.pi / 2 else r / R * .48
            mirror = 1 if side == "L" else -1
            uvs.append((.5 + mirror * flat * math.cos(a), .5 + flat * math.sin(a)))
    for i in range(rings):
        for j in range(spokes):
            a, b = i * spokes + j, i * spokes + (j + 1) % spokes
            quad = [a, a + spokes, b + spokes, b]
            faces.append(("", quad if i else quad[:3] if False else quad, quad))
    part = {"points": np.array(verts) / METRE, "uv": np.array(uvs), "faces": faces,
            "weights": np.repeat(np.eye(len(play_names))[[play_names.index("eye." + side)]], len(verts), 0)}
    at["eye." + side] = at["lid." + side] = centre / METRE
    return part


eyes = [eyeball("L"), eyeball("R")]
join = {"points": np.concatenate([e["points"] for e in eyes]), "uv": np.concatenate([e["uv"] for e in eyes]),
        "weights": np.concatenate([e["weights"] for e in eyes]), "faces": list(eyes[0]["faces"])}
n = len(eyes[0]["points"])
join["faces"] += [("", [i + n for i in f[1]], [i + n for i in f[2]]) for f in eyes[1]["faces"]]
eye = mesh("eyes", join)

# ---- The hair --------------------------------------------------------------------------------
# Four kinds of card side by side, from full to a few loose strands. Strands run along v.
def strands():
    h, w = 1024, 1024
    colour, cover = np.zeros((h, w, 3), np.float32), np.zeros((h, w), np.float32)
    height, depth = np.zeros((h, w), np.float32), np.zeros((h, w), np.float32)
    v = (np.arange(h) + .5) / h
    for card, count in enumerate((520, 300, 130, 26)):
        left, width = card * w // 4 + 10, w // 4 - 20
        for k in range(count):
            layer = k / count
            u = random.uniform(.03, .97)
            start, end = random.uniform(0, (.05, .13, .17, .12)[card]), random.uniform(.55, 1) if card else random.uniform(.8, 1)
            bend = random.normal(0, .02 + .02 * card) * np.sin(v * random.uniform(2, 5) + random.uniform(0, 6)) + \
                random.normal(0, .015 + .012 * card) * v ** 2
            x = left + np.clip(u + bend, .005, .995) * width
            thick = random.uniform(.8, 1.7) * np.clip((end - v) / .25, 0, 1) ** .5 * np.clip((v - start) / .07, 0, 1) ** .8
            deep = random.uniform(.3, 1) ** .7  # How far out this strand lies between its neighbours.
            tone = np.array([.29, .155, .08]) * random.uniform(.65, 1.3) * (1 + .5 * v[:, None] ** 2 * [1, .8, .5])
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
    for _ in range(24):  # Colour under the edges, so that filtering finds no black.
        empty = colour.sum(-1) == 0
        near = [np.roll(colour, s, a) for a in (0, 1) for s in (-1, 1)]
        filled = sum(near) / np.maximum(sum((x.sum(-1, keepdims=True) > 0) for x in near), 1)
        colour[empty] = filled[empty]
    return colour, cover, height, depth


colour, cover, height, depth = strands()
hair_albedo = write("hair-albedo", np.dstack([colour, cover]), True)
hair_normal = write("hair-normal", bumps(height, .35))
hair_orm = write("hair-orm", np.dstack([depth, np.full_like(depth, .3), np.zeros_like(depth)]))

# The skull as a distance from its middle in each direction, without the ears.
face.data.calc_loop_triangles()
skull = BVHTree.FromPolygons([v.co for v in face.data.vertices], [p.vertices for p in face.data.polygons])
crown = Vector(blend(at["head"])) + Vector((0, -.012, .045))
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
reach = np.maximum(blur(wrapped, 1.6)[rows:2 * rows], reach - .0005)  # Smooth, and never below the skin.


def ground(d):
    r = math.acos(max(-1, min(1, d.z))) / math.pi * (rows - 1)
    c = (math.atan2(d.y, d.x) / (2 * math.pi) % 1) * columns
    r0, c0 = min(int(r), rows - 2), int(c) % columns
    a = reach[r0, c0] * (1 - c % 1) + reach[r0, (c0 + 1) % columns] * (c % 1)
    b = reach[r0 + 1, c0] * (1 - c % 1) + reach[r0 + 1, (c0 + 1) % columns] * (c % 1)
    return a * (1 - r % 1) + b * (r % 1)


cards = {"points": [], "uv": [], "faces": [], "weights": [], "normals": []}
head_only = np.eye(len(play_names))[play_names.index("head")]


def card(path, across, facing, width, kind, across_steps=2, span=(0, 1), tip=.65):  # facing: where the hair as a whole faces.
    first = len(cards["points"])
    steps = len(path) - 1
    for i, p in enumerate(path):
        along = (path[min(i + 1, steps)] - path[max(i - 1, 0)]).normalized()
        side = (across[i] - along * across[i].dot(along)).normalized()
        for j in range(across_steps + 1):
            t = j / across_steps - .5
            w = width * (1 - (1 - tip) * (i / steps) ** 3)
            q = p + side * t * w - facing[i] * (abs(t) * 2) ** 2 * w * .1
            cards["normals"].append((facing[i] + side * t * .12).normalized())
            cards["points"].append(np.array([q.x, q.z, -q.y]) / METRE)
            cards["uv"].append(((kind + .04 + .92 * j / across_steps) / 4, span[0] + (span[1] - span[0]) * i / steps))
            cards["weights"].append(head_only)
    for i in range(steps):
        for j in range(across_steps):
            a = first + i * (across_steps + 1) + j
            quad = [a, a + 1, a + across_steps + 2, a + across_steps + 1]
            cards["faces"].append(("", quad, quad))


knot = Vector((0, .88, .48)).normalized()  # Where the tie sits: behind, above the middle.
tie = crown + knot * (ground(knot) + .014)


# Where the hair begins, in degrees down from the top, for a bearing from the forehead round to the nape: high
# over the brow, higher still at the temples, down before the ear, up over it and low behind.
LINE = ((0, 50), (10, 49.5), (20, 51), (30, 54), (40, 58), (48, 65), (56, 75), (63, 88), (69, 101), (76, 104),
        (83, 97), (90, 90), (100, 97), (112, 110), (125, 119), (140, 124), (180, 126))


def from_front(b):  # The bearing of the forehead is -90 degrees.
    return abs((math.degrees(b) + 90 + 180) % 360 - 180)


def hairline(b):
    return math.radians(np.interp(from_front(b), *zip(*LINE)) + 1.6 * math.sin(7 * b + 1) + 1.1 * math.sin(17 * b))


STEPS, TAIL = 11, 16  # Pieces of a card along its hair.
PART = .26  # The parting, beside the middle.


# Combed to the tie from a root on the skull. In front the hair falls to its side of the parting first,
# so it runs along the forehead. `loose` is how far from the hairline it stays, in radians.
def comb(start, lift, wander, loose=.02, falls=None):
    aside = falls or (1 if start.x > PART * max(0, 1 - max(start.y, 0) * 2) else -1)
    front = np.clip((.42 - start.y) / .75, 0, 1)
    front = front * front * (3 - 2 * front) * np.clip((start.z + .1) / .5, 0, 1)
    middle = (start + knot) * .5
    way = (middle.normalized() + Vector((aside * .95, -.16, -.22)) * float(front)).normalized()
    bent = way * 2 - middle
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
        path.append(crown + d * (ground(d) + rise))
        sides.append(d)
    out = []
    for i in range(STEPS + 1):
        along = (path[min(i + 1, STEPS)] - path[max(i - 1, 0)]).normalized()
        out.append(along.cross(sides[i]).normalized() * 1.0)
    return path, out, sides


def root_at(b, a):
    return Vector((math.sin(a) * math.cos(b), math.sin(a) * math.sin(b), math.cos(a)))


def parting(u, aside):  # From the forehead (0) to behind the top of the head (1), a hair's breadth to one side.
    y = -.70 + .95 * u
    x = PART * (1 - .55 * u) - aside * .03  # Rooted a little beyond it, so the scalp stays a thin line.
    return Vector((x, y, math.sqrt(max(0, 1 - x * x - y * y))))


for k in range(120):  # Close to the skull and dense all the way to the tie, so that no skin shows between the others.
    b = 2 * math.pi * k / 120
    for start in (.93 if from_front(b) > 80 else .8, .62):  # Its ends are blunt. Finer cards cover them at the brow.
        path, across, facing = comb(root_at(b, hairline(b) * start), .0004, 0, .06 if from_front(b) > 80 else .12)
        card(path, across, facing, .028, 0, span=(0, .74))
for layer, (count, lift, kind) in enumerate(((70, .0010, 0), (80, .0026, 1), (80, .0044, 1), (70, .0060, 2))):
    for aside in (-1, 1):  # From the parting.
        for k in range(count):
            u = (k + random.uniform(-.4, .4)) / count
            path, across, facing = comb(parting(min(max(u, 0), 1), aside), lift * random.uniform(.8, 1.25), random.normal(0, .015),
                                        random.uniform(.01, .10) + .03 * (3 - layer) * random.random(), aside)
            card(path, across, facing, random.uniform(.013, .021), kind, 1 + (kind < 2))
for layer, (count, lift, kind) in enumerate(((150, .0012, 1), (150, .0028, 1), (130, .0044, 2))):
    for k in range(count):  # From the hairline and from between.
        b = 2 * math.pi * (k + random.uniform(-.4, .4)) / count
        for ring in range(2 if layer < 2 else 1):
            a = hairline(b) * ((.93, .97, 1)[layer] if ring == 0 else random.uniform(.45, .8)) + random.normal(0, (.03, .04, .045)[layer])
            path, across, facing = comb(root_at(b, a), lift * random.uniform(.8, 1.25), random.normal(0, .02), random.uniform(0, .06))
            card(path, across, facing, random.uniform(.014, .021) * (1.25 if ring else .8), kind if ring or from_front(b) > 80 else 2, 1 + (kind < 2))
for k in range(420):  # Short loose hair at the edge.
    b = random.uniform(0, 2 * math.pi)
    path, across, facing = comb(root_at(b, hairline(b) + random.normal(.004, .022)), random.uniform(.0005, .004), random.normal(0, .05), random.uniform(-.03, .03))
    n = random.integers(4, 8)
    card(path[:n], across[:n], facing[:n], random.uniform(.004, .010), 3, 1)
for k in range(90):  # A few hairs that left the others and break the outline.
    b = random.uniform(0, 2 * math.pi)
    path, across, facing = comb(root_at(b, hairline(b) * random.uniform(.3, .95)), random.uniform(.006, .0105), random.normal(0, .04))
    card(path, across, facing, random.uniform(.008, .016), 3, 1)
for k in range(170):  # The tail bends down from the tie, widest in its upper half, with ends of many lengths.
    turn_ = random.uniform(0, 2 * math.pi)
    apart, spread, length = random.uniform(.002, .017), random.uniform(.5, 1), random.uniform(.17, .33)
    stiff, sway = random.uniform(5, 8), random.uniform(-.012, .012)
    middle = tie.copy()
    path, across, facing = [], [], []
    for i in range(TAIL + 1):
        t = i / TAIL
        fallen = math.pi / 2 * 1.05 * (1 - math.exp(-stiff * t))  # From straight back to straight down.
        out = Vector((math.cos(turn_), math.sin(turn_) * math.sin(fallen), math.sin(turn_) * math.cos(fallen)))
        facing.append((out + Vector((0, .3, .1))).normalized())
        path.append(middle + out * apart * (1 + spread * math.sin(math.pi * t ** .8) - .5 * t * t) + Vector((sway * t * t, 0, 0)))
        across.append(Vector((-math.sin(turn_), math.cos(turn_) * math.sin(fallen), math.cos(turn_) * math.cos(fallen))))
        middle += Vector((0, math.cos(fallen), -math.sin(fallen))) * length / TAIL
    card(path, across, facing, random.uniform(.011, .019), (0, 1, 2, 1, 2)[k % 5], 1 + (k % 5 == 0), tip=.25)
normals = cards.pop("normals")
for key in ("points", "uv", "weights"):
    cards[key] = np.array(cards[key])
hair = mesh("hair", cards, material=surface("hair", hair_albedo, hair_normal, hair_orm, cutoff=.4, both_sides=True))
hair.data.normals_split_custom_set_from_vertices(normals)  # Of the head, not of each card, so no step shows.
band = bpy.data.meshes.new("band")
bpy.ops.mesh.primitive_torus_add(major_radius=.0165, minor_radius=.0045, major_segments=32, minor_segments=12, location=tie, rotation=(math.radians(76), 0, 0))
band = bpy.context.object
band.name = band.data.name = "band"
band.data.polygons.foreach_set("use_smooth", [True] * len(band.data.polygons))
band.data.materials.append(surface("band", colour=(.03, .03, .035, 1), rough=.8))
band.vertex_groups.new(name="head").add(range(len(band.data.vertices)), 1, "REPLACE")

# ---- Clothes, lashes, brows ------------------------------------------------------------------
folder = os.path.join(pack, "clothes", "male_worksuit01", "male_worksuit01_")
cloth, shade, folds = read(folder + "diffuse.png")[..., :3], read(folder + "ao.png")[..., 0], read(folder + "normal.png")[..., :3]
blue = np.clip((cloth[..., 2] - cloth[..., 0]) * 4, 0, 1)[..., None]  # The dungarees. The shirt is white.
light = cloth.mean(-1, keepdims=True)
canvas = light * np.array([.40, .47, .50]) * 1.05
shirt = np.minimum(cloth, .8) * np.array([.80, .73, .62])
cloth = canvas * blue + shirt * (1 - blue)
weave = random.normal(size=cloth.shape[:2]).astype(np.float32)
cloth = cloth * (1 + .035 * weave[..., None])
# The shirt has few folds in its map. Soft creases across it, and the knit.
drape = sum(blur(random.normal(size=folds.shape[:2]).astype(np.float32), s) * s * g for s, g in ((22, 1), (48, 1.6), (9, .35)))
small = bumps(drape * 4.2 * (1 - .75 * resize(blue, *folds.shape[:2])[..., 0]) + .10 * random.normal(size=folds.shape[:2]).astype(np.float32), .6)
folds = np.concatenate([folds[..., :2] + small[..., :2] - .5, folds[..., 2:]], -1)
cloth_shade = np.dstack([resize(shade, 1024, 1024)[..., 0], np.full((1024, 1024), .85), np.zeros((1024, 1024))])
suit_mesh = mesh("suit", suit, levels=1)
folder = os.path.join(pack, "clothes", "shoes05")
shoe_picture = [f for f in os.listdir(folder) if "diffuse" in f][0]
shoe_mesh = mesh("shoes", shoes, material=surface("shoe", write("shoe-albedo", resize(read(os.path.join(folder, shoe_picture))[..., :3], 512, 512), True), rough=.6))
lash_mesh = mesh("lashes", lashes, material=surface("lash", write("lash-albedo", resize(read(os.path.join(pack, "eyelashes", "eyelashes01", "eyelashes01.png")), 512, 512), True), soft=True, rough=.6, both_sides=True))
brow_picture = resize(read(os.path.join(pack, "eyebrows", "eyebrow001", "eyebrow001.png")), 512, 512)
brow_picture[..., :3] = brow_picture[..., :3] * .5 + np.array([.10, .06, .04])
brow_mesh = mesh("brows", brows, material=surface("brow", write("brow-albedo", brow_picture, True), soft=True, rough=.6, both_sides=True))


# ---- Shade that a screen cannot see ----------------------------------------------------------
def bake(o, name, w, h, samples, kind="AO"):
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
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = samples
    scene.render.bake.margin = 16
    bpy.ops.object.bake(type=kind)
    out = np.empty(w * h * 4, np.float32)
    image.pixels.foreach_get(out)
    return out.reshape(h, w, 4)[..., :3] if kind == "POSITION" else out.reshape(h, w, 4)[..., 0]


world = bpy.data.worlds.new("world")
bpy.context.scene.world = world
world.light_settings.distance = .06
occluded = blur(bake(face, "face-shade", 1024, 2048, 48), .8)
where = bake(face, "face-place", 1024, 2048, 1, "POSITION")
borders = KDTree(len(seam))
for i, v in enumerate(seam):
    borders.insert(Vector(v) * 1e-5, i)
borders.balance()
coarse = where[4::8, 4::8]
near = np.array([borders.find(Vector(p))[2] for p in coarse.reshape(-1, 3).astype(float)], np.float32).reshape(coarse.shape[:2])
near = np.clip(resize(near[..., None], 2048, 1024)[..., 0] / .035, 0, 1)
occluded = 1 - (1 - occluded) * near * near * (3 - 2 * near)  # The body has no baked shade, so it ends before the seam.

# The roots, painted on the skin below the hair and a few millimetres beyond it. Without them the edge
# of the cards looks like the edge of a cap.
where = where - np.array(crown)
distance = np.maximum(np.linalg.norm(where, axis=-1), 1e-4)
tilt, side = np.arccos(np.clip(where[..., 2] / distance, -1, 1)), np.arctan2(where[..., 1], where[..., 0])
bearings_ = np.linspace(-math.pi, math.pi, 721)
edges = np.interp(side, bearings_, [hairline(b) for b in bearings_])
floor_ = reach[np.clip((tilt / math.pi * (rows - 1)).round().astype(int), 0, rows - 1), (side / (2 * math.pi) % 1 * columns).astype(int) % columns]
inside = np.where(distance < floor_ + .004, (edges - tilt) * .1, -1)  # Metres behind the hairline. The ears have none.
grown = np.clip((inside + .009) / .015, 0, 1) ** 1.5
hairs = blur(random.normal(size=grown.shape).astype(np.float32), .8)
grown = np.clip(grown + .55 * hairs / hairs.std() * grown * (1 - grown), 0, 1)[..., None] * .88


# What no one sees is one plain colour, so it costs nothing to download: outside the parts and under the hair.
def plain(pixels, seen, colour):
    h, w = pixels.shape[:2]
    keep = np.clip(resize(blur(seen.astype(np.float32), 3)[..., None], h, w) * 1.4, 0, 1)
    keep = np.where(keep < .02, 0, keep)
    return pixels * keep + np.array(colour, np.float32)[:pixels.shape[2]] * (1 - keep)


def covered(o, w, h):
    return np.abs(bake(o, o.name + "-seen", w, h, 1, "POSITION")).sum(-1) > 0


flat_normal = (.5, .5, 1)
seen = (np.abs(where + np.array(crown)).sum(-1) > 0) & (inside < .022)
face_colour = face_colour * (1 - grown) + np.array([.17, .10, .065]) * grown
face_albedo = write("face-albedo", plain(face_colour, seen, (.17, .10, .065)), True)
face_normal = write("face-normal", plain(face_relief, seen, flat_normal))
oily = np.exp(-(where[..., 0] / .02) ** 2) * (where[..., 1] < 0)  # Forehead, nose and chin shine more than the cheeks.
gloss = np.clip(resize(gloss, 2048, 1024)[..., 0] + .13 - .2 * oily, .32, .8)
hidden = grown[..., 0]  # The scalp lies in the shade of the hair and has no shine.
face_orm = write("face-orm", plain(np.dstack([occluded * (1 - .75 * hidden), gloss + (.9 - gloss) * hidden, np.zeros_like(occluded)]), seen, (.25, .9, 0)))
face.data.materials.clear()
face.data.materials.append(surface("face", face_albedo, face_normal, face_orm))
seen = covered(limbs, 1024, 1024)
limbs.data.materials.clear()
limbs.data.materials.append(surface("limb", write("limb-albedo", plain(limb_colour, seen, (.6, .42, .34)), True), write("limb-normal", plain(limb_relief, seen, flat_normal)), rough=.5))
seen = covered(suit_mesh, 1024, 1024)
suit_mesh.data.materials.clear()
suit_mesh.data.materials.append(surface("cloth", write("cloth-albedo", plain(cloth, seen, (.3, .3, .3)), True), write("cloth-normal", plain(resize(folds, 2048, 2048), seen, flat_normal)),
                                        write("cloth-orm", plain(cloth_shade, seen, (1, .85, 0))), both_sides=True))
world.light_settings.distance = .02
under = blur(bake(eye, "eye-shade", 256, 256, 64), 1.2) ** 1.7  # The lid and its lashes.
# The shadow of the sun is too coarse for a lid, so its shade is in the colour too.
eye_albedo = write("eye-albedo", eye_colour * (.68 + .32 * resize(under[..., None], 512, 512)), True)
eye.data.materials.clear()
eye.data.materials.append(surface("eye", eye_albedo, orm=write("eye-orm", np.dstack([under, np.full_like(under, .12), np.zeros_like(under)]))))

# ---- Joints and export -----------------------------------------------------------------------
rig = bpy.data.objects.new("driver", bpy.data.armatures.new("driver"))
bpy.context.scene.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
for n, up in play.items():
    b = rig.data.edit_bones.new(n)
    b.head = blend(at[n])
    b.tail = b.head + Vector((0, 0, .05))
    if up:
        b.parent = rig.data.edit_bones[up]
bpy.ops.object.mode_set(mode="OBJECT")
for o in list(bpy.context.scene.collection.objects):
    if o.type == "MESH":
        o.parent = rig
        o.modifiers.new("rig", "ARMATURE").object = rig
        print(o.name, len(o.data.vertices), "vertices", sum(len(p.vertices) - 2 for p in o.data.polygons), "triangles")
low_point = min((o.matrix_world @ v.co).z for o in bpy.context.scene.collection.objects if o.type == "MESH" for v in o.data.vertices)
rig.location.z = -low_point
# One breath. The model compiler keeps the joints of a model that has a clip.
bpy.context.scene.render.fps = 30
chest = rig.pose.bones["chest"]
chest.rotation_mode = "QUATERNION"
rig.animation_data_create().action = bpy.data.actions.new("breathe")
for frame, lean in ((0, 0), (54, 1), (108, 0)):
    chest.rotation_quaternion = Matrix.Rotation(math.radians(lean), 3, "X").to_quaternion()
    chest.keyframe_insert("rotation_quaternion", frame=frame)
bpy.context.scene.frame_end = 108
bpy.context.scene.frame_set(0)
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(output, "driver.blend"))
bpy.ops.export_scene.gltf(filepath=os.path.join(output, "driver.glb"), export_format="GLB", export_yup=True, export_skins=True,
                          export_animations=True, export_tangents=False, export_image_format="AUTO", export_all_influences=False)
print("wrote", os.path.join(output, "driver.glb"), os.path.getsize(os.path.join(output, "driver.glb")))
