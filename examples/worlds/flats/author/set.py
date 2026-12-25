# SPDX-License-Identifier: MIT
# Makes the salt, the turntable, the mountains and the lamps and tyres of the car. Nothing here comes from elsewhere.
# Needs Python with NumPy and Pillow. parts.mjs writes the triangles of the two models, which shade the table.
#
#   node parts.mjs ../car.glb OUTPUT/car && node parts.mjs ../driver.glb OUTPUT/driver
#   python set.py OUTPUT
#   node pack.mjs OUTPUT/set.glb ../set.glb, and the same for trim.glb and flare.glb
#
# Metres, Y up, as in scene.hpp. Pictures are arrays with the first row at the smallest z.
import io
import json
import math
import os
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

output = os.path.abspath(sys.argv[1])
here = os.path.dirname(os.path.abspath(__file__))
random = np.random.default_rng(11)
pi = math.pi
TABLE = .14                                           # As in scene.hpp.
CAR, DRIVER, TURN = (-.62, -.2), (1.42, .95), 22      # Where they stand on the table, and the driver's turn in degrees.


# ---- Pictures --------------------------------------------------------------------------------
def blur(a, sigma):
    y, x = np.fft.fftfreq(a.shape[0])[:, None], np.fft.rfftfreq(a.shape[1])[None]
    return np.fft.irfft2(np.fft.rfft2(a) * np.exp(-2 * (pi * sigma) ** 2 * (x * x + y * y)), a.shape)


def noise(shape, sigma):  # Repeats at the edges. A spread of one.
    a = blur(random.normal(size=(shape, shape) if isinstance(shape, int) else shape), sigma)
    return a / a.std()


def step(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def bumps(height, texel):  # Height and texel in the same unit.
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / (2 * texel)
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) / (2 * texel)
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * .5 + .5


def png(pixels, linear=True):  # Colours come in linear light and are stored as sRGB.
    a = np.clip(pixels, 0, 1)
    if not linear:
        a = np.where(a < .0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - .055)
    f = io.BytesIO()
    Image.fromarray(np.round(a * 255).astype(np.uint8)).save(f, "PNG", compress_level=1)
    return f.getvalue()


def grey(value, of):
    return np.repeat(np.asarray(value)[..., None], 3, -1) * np.asarray(of)


# ---- A small writer of GLB files -------------------------------------------------------------
class Model:
    def __init__(self):
        self.bin, self.views, self.accessors, self.meshes, self.nodes, self.materials, self.images = bytearray(), [], [], [], [], {}, []

    def view(self, data):
        self.bin += bytes(-len(self.bin) % 4)
        self.views.append({"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)})
        self.bin += data
        return len(self.views) - 1

    def picture(self, name, data):
        self.images.append({"name": name, "mimeType": "image/png", "bufferView": self.view(data)})
        return {"index": len(self.images) - 1}

    def material(self, name, colour=(1, 1, 1), rough=1., metal=0., albedo=None, normal=None, orm=None, glow=None, clear=False):
        def picture(kind, data):
            return self.picture(f"{name}-{kind}", data)
        m = {"name": name, "pbrMetallicRoughness": {"baseColorFactor": [*colour, 1], "roughnessFactor": rough, "metallicFactor": metal}}
        if albedo is not None:
            m["pbrMetallicRoughness"]["baseColorTexture"] = picture("albedo", png(albedo, False))
        if clear:
            m["alphaMode"] = "BLEND"
        if normal is not None:
            m["normalTexture"] = picture("normal", png(normal))
        if orm is not None:
            both = picture("orm", png(orm))
            m["pbrMetallicRoughness"]["metallicRoughnessTexture"] = m["occlusionTexture"] = both
        if glow is not None:
            top = max(glow)
            m["emissiveFactor"] = [g / top for g in glow]
            m["extensions"] = {"KHR_materials_emissive_strength": {"emissiveStrength": top}}
        self.materials[name] = (len(self.materials), m)

    def like(self, name, other, **change):  # The same pictures with other factors.
        m = json.loads(json.dumps(self.materials[other][1]))
        m["name"] = name
        m["pbrMetallicRoughness"].update(change)
        self.materials[name] = (len(self.materials), m)

    def mesh(self, name, material, place, triangles, uv=None, normal=None):
        place, triangles = np.asarray(place, np.float32), np.asarray(triangles, np.uint32)
        if normal is None:
            normal = np.zeros_like(place, np.float64)
            a, b, c = (place[triangles[:, k]].astype(np.float64) for k in range(3))
            face = np.cross(b - a, c - a)
            for k in range(3):
                np.add.at(normal, triangles[:, k], face)
        normal = np.asarray(normal, np.float64)
        normal = normal / np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-12)
        uv = np.zeros((len(place), 2)) if uv is None else uv

        def accessor(data, kind, code, **more):
            self.accessors.append({"bufferView": self.view(data.tobytes()), "componentType": code, "count": len(data) if kind != "SCALAR" else data.size, "type": kind, **more})
            return len(self.accessors) - 1
        self.meshes.append({"name": name, "primitives": [{"material": self.materials[material][0], "indices": accessor(triangles.ravel(), "SCALAR", 5125), "attributes": {
            "POSITION": accessor(place, "VEC3", 5126, min=place.min(0).tolist(), max=place.max(0).tolist()),
            "NORMAL": accessor(normal.astype(np.float32), "VEC3", 5126), "TEXCOORD_0": accessor(np.asarray(uv, np.float32), "VEC2", 5126)}}]})
        self.nodes.append({"name": name, "mesh": len(self.meshes) - 1})

    def save(self, path):
        used = ["KHR_materials_emissive_strength"] if any("extensions" in m for _, m in self.materials.values()) else []
        head = {"asset": {"version": "2.0", "generator": "set.py"}, "scene": 0, "scenes": [{"nodes": list(range(len(self.nodes)))}], "nodes": self.nodes,
                "meshes": self.meshes, "materials": [m for _, m in self.materials.values()], "accessors": self.accessors, "bufferViews": self.views,
                "buffers": [{"byteLength": len(self.bin)}]}
        if self.images:
            head |= {"images": self.images, "textures": [{"source": i} for i in range(len(self.images))]}
        if used:
            head["extensionsUsed"] = used
        text = json.dumps(head).encode()
        text += b" " * (-len(text) % 4)
        self.bin += bytes(-len(self.bin) % 4)
        with open(path, "wb") as f:
            f.write(struct.pack("<4sIIII", b"glTF", 2, 28 + len(text) + len(self.bin), len(text), 0x4E4F534A) + text)
            f.write(struct.pack("<II", len(self.bin), 0x004E4942) + self.bin)
        print(os.path.basename(path), sum(self.accessors[m["primitives"][0]["indices"]]["count"] // 3 for m in self.meshes), "triangles")


stage, trim, flare = Model(), Model(), Model()

# ---- Salt ------------------------------------------------------------------------------------
# Plates of about 1.3 m with raised ridges between them, on a tile of 8 m that repeats.
N, TILE, CELLS = 2048, 8., 6
gy, gx = np.mgrid[0:CELLS, 0:CELLS]
seeds = np.stack([(gx + .5 * (gy % 2) + .5 + random.uniform(-.26, .26, gx.shape)), (gy + .5 + random.uniform(-.26, .26, gx.shape))], -1).reshape(-1, 2) / CELLS % 1
wander = [noise(N, 46) * .0042 + noise(N, 11) * .0011 for _ in range(2)]
y, x = (np.mgrid[0:N, 0:N] + .5) / N
first, second = np.full((N, N), 9.), np.full((N, N), 9.)
for s in seeds:
    dx, dy = (x + wander[0] - s[0] + .5) % 1 - .5, (y + wander[1] - s[1] + .5) % 1 - .5
    d = np.sqrt(dx * dx + dy * dy)
    second = np.where(d < first, first, np.minimum(second, d))
    first = np.minimum(first, d)
gap = (second - first) * TILE  # Metres to the ridge, about twice.
fine, small, broad = noise(N, .8), noise(N, 2.4), noise(N, 9)
crest = np.exp(-(gap / .05) ** 2) * np.clip(1 + .45 * noise(N, 5), .1, 2)
shoulder = np.exp(-(gap / .17) ** 2)
crumbs = np.clip(noise(N, 1.7) + 1.5 * shoulder - 1.35, 0, 2) * (.4 + .6 * step(-.5, 1, noise(N, 40)))  # Loose crystals gather along the ridges.
vein = np.exp(-(noise(N, 14) / .055) ** 2) * step(.1, .5, gap) * step(-.3, .8, noise(N, 60))  # Hair cracks.
height = .0062 * crest + .004 * shoulder + .0021 * crumbs + .00042 * fine + .0008 * small + .0016 * broad - .0011 * vein
stain = np.clip(.5 * np.exp(-((gap - .2) / .11) ** 2) + .35 * step(.2, 2, noise(N, 30)) + .5 * vein, 0, 1)  # Dust settles beside the ridges.
tone = 1 - .035 * noise(N, 26) - .05 * np.clip(-fine, 0, 2) + .10 * crest + .05 * np.clip(crumbs, 0, 1)
salt = grey(tone, (.735, .715, .69)) * (1 - stain[..., None] * np.array([.20, .25, .32]))
shade = np.clip(1 - 130 * np.clip(blur(height, 5) - height, 0, .005), .35, 1)
stage.material("salt", albedo=salt, normal=bumps(height, TILE / N), orm=np.stack([shade, np.clip(.80 - .16 * np.clip(crumbs, 0, 1) - .10 * crest + .05 * small, .35, 1), np.zeros((N, N))], -1))
stage.like("damp", "salt", baseColorFactor=[.60, .57, .55, 1], roughnessFactor=.55)
stage.material("brine", (.115, .098, .092), .03)


def cell(s):  # The corners of one plate, by cutting a square with the middle line to every neighbour.
    shape = [np.array(p) for p in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    for q in seeds:
        for ox in (-1, 0, 1):
            for oy in (-1, 0, 1):
                d = q + (ox, oy) - s
                if d @ d < 1e-9 or d @ d > .5:
                    continue
                kept, limit = [], d @ d / 2
                for a, b in zip(shape, shape[1:] + shape[:1]):
                    u, v = a @ d - limit, b @ d - limit
                    if u <= 0:
                        kept.append(a)
                    if u * v < 0:
                        kept.append(a + (b - a) * u / (u - v))
                shape = kept
    shape = [p for p, q in zip(shape, shape[1:] + shape[:1]) if np.linalg.norm(p - q) > 1e-5]
    return np.array(shape) + s


waves = [(random.uniform(0, 2 * pi), random.uniform(0, 2 * pi), 2 * pi / size, power) for size, power in ((31, 1.), (19, .9), (12.5, .8), (7.3, .6), (4.1, .35)) for _ in range(3)]
wide = [(random.uniform(0, 2 * pi), random.uniform(0, 2 * pi), size) for size in (9, 14, 21, 32, 50, 78, 120, 190, 300) for _ in range(4)]


def wet(px, pz):  # Where water stands. About zero on average.
    return sum(power * np.sin((px * np.cos(a) + pz * np.sin(a)) * k + b) for a, b, k, power in waves) / 2.2


def rough(px, pz):  # Repeats nowhere. The same for both plates that share a ridge.
    return .5 * np.sin(px * 7.1 + 2.3 * np.sin(pz * 5.3)) + .5 * np.sin(pz * 8.3 + 1.9 * np.sin(px * 6.1 + 1)) + .35 * np.sin(px * 23 + pz * 17) + .3 * np.sin(px * 47 + 2 * np.sin(pz * 11)) * np.sin(pz * 41 + 2 * np.sin(px * 13))


NEAR = 27.
shapes = [cell(s) for s in seeds]
bend = [w[np.minimum((np.arange(256) + .5) * N // 256, N - 1).astype(int)][:, np.minimum((np.arange(256) + .5) * N // 256, N - 1).astype(int)] for w in wander]
ground = {"salt": ([], []), "damp": ([], [])}
span = int(NEAR / TILE) + 2
for ty in range(-span, span):
    for tx in range(-span, span):
        for s, shape in zip(seeds, shapes):
            middle = (s + (tx, ty)) * TILE
            away = np.hypot(*middle)
            if away > NEAR or away < 2.2:
                continue
            ring = []
            for a, b in zip(shape, np.roll(shape, -1, 0)):
                flip = tuple(a.round(6)) > tuple(b.round(6))
                p, q = (b, a) if flip else (a, b)  # Both plates cut their common edge in the same places.
                far, length = np.hypot(*((p + q) / 2 + (tx, ty))) * TILE, np.linalg.norm(q - p) * TILE
                cuts = max(1, round(length / (.045 if far < 5.6 else .10 if far < 7.5 else .24 if far < 14 else .9)))
                line = p + (q - p) * (np.arange(cuts + 1) / cuts)[:, None]
                ring.append((line[::-1] if flip else line)[:-1])
            ring = np.concatenate(ring)
            i, j = (ring[:, 1] % 1 * 256).astype(int) % 256, (ring[:, 0] % 1 * 256).astype(int) % 256
            edge = (ring - np.stack([bend[0][i, j], bend[1][i, j]], -1) + (tx, ty)) * TILE
            level = wet(*middle) + 1.1 * step(7.5, 4.5, away) - .10
            pool = level > .30                       # A plate under water, a plate that dries out, or a dry one.
            half = -.25 < level <= .30
            layers = [(1, .021 + .008 * rough(*edge.T)), (.93, None), (.83, None), (.5, None), (.0, None)]
            deep = {True: (.004, -.010, -.016, -.018)}.get(pool, (.007, .004, -.006, -.011) if half else (.008, .004, .005, .006))
            points, heights = [edge], [layers[0][1]]
            for (scale, _), h in zip(layers[1:-1], deep):
                p = middle + (edge - middle) * scale
                p = middle + (p - middle) * (1 + .03 * rough(*(p.T * 1.7))[:, None])
                points.append(p)
                heights.append(h + (.0035 if scale > .8 else .005) * rough(*p.T))
            if away > 14:                            # Two rings are enough from here on.
                points, heights = [points[0], points[2]], [heights[0], heights[2]]
            n, base = len(edge), sum(len(p) for p in ground["damp" if half else "salt"][0])
            verts = np.concatenate([np.concatenate([p, np.asarray(h)[:, None]], 1) for p, h in zip(points, heights)] + [[[*middle, deep[-1]]]])
            k = np.arange(n)
            faces = []
            for r in range(len(points) - 1):
                o, m = r * n, (r + 1) * n
                faces += [np.stack([o + k, m + k, m + (k + 1) % n], -1), np.stack([o + k, m + (k + 1) % n, o + (k + 1) % n], -1)]
            faces.append(np.stack([(len(points) - 1) * n + k, np.full(n, len(points) * n), (len(points) - 1) * n + (k + 1) % n], -1))
            kind = ground["damp" if half else "salt"]
            kind[0].append(verts)
            kind[1].append(np.concatenate(faces) + base)


def lay(name, material, flat, faces, soft):
    place = np.stack([flat[:, 0], flat[:, 2], flat[:, 1]], -1)
    a, b, c = (place[faces[:, k]] for k in range(3))
    faces = np.where((np.cross(b - a, c - a)[:, 1] < 0)[:, None], faces[:, ::-1], faces)
    grad = np.stack([(rough(flat[:, 0] + .01, flat[:, 1]) - rough(flat[:, 0] - .01, flat[:, 1])) / .02, (rough(flat[:, 0], flat[:, 1] + .01) - rough(flat[:, 0], flat[:, 1] - .01)) / .02], -1)
    normal = np.stack([-soft * grad[:, 0], np.ones(len(flat)), -soft * grad[:, 1]], -1)  # The normal map holds the ridges.
    stage.mesh(name, material, place, faces, flat[:, :2] / TILE, normal)


for kind, (verts, faces) in ground.items():
    lay(kind, kind, np.concatenate(verts), np.concatenate(faces), .0035)
rings, spokes = [NEAR - 1.2], 288  # From here to the mountains the shores follow the noise alone.
while rings[-1] < 850:
    rings.append(rings[-1] * 1.042)
r, a = np.meshgrid(rings, np.arange(spokes) / spokes * 2 * pi, indexing="ij")
px, pz = r * np.cos(a), r * np.sin(a)
grow = 1 + (r - NEAR) / 60
# Only waves that the mesh can follow at that distance, so that no shore shows its steps.
shore = sum(step(.13 * r, .24 * r, size) * step(1.6 * r + 20, .7 * r + 20, size) * np.sin((px * np.cos(a_) + pz * np.sin(a_)) * 2 * pi / size + b_) for a_, b_, size in wide) * .42
flat = np.stack([px, pz, np.clip(-(shore - .25) * .02, -.02, .03) * grow], -1).reshape(-1, 3)
j, i = np.meshgrid(np.arange(spokes), np.arange(len(rings) - 1))
o = i * spokes
quads = np.stack([o + j, o + spokes + j, o + spokes + (j + 1) % spokes, o + (j + 1) % spokes], -1).reshape(-1, 4)
lay("plain", "salt", flat, np.concatenate([quads[:, [0, 1, 2]], quads[:, [0, 2, 3]]]), 0)
turn_ = np.arange(480) / 480 * 2 * pi  # Salt has crept up the foot of the table.
foot = []
for radius, high in ((3.285, .044), (3.315, .030), (3.35, .012), (3.42, .001), (3.52, -.012)):
    creep = rough(radius * np.cos(turn_) * 1.3, radius * np.sin(turn_) * 1.3)
    out_ = radius + (.035 * creep if radius > 3.33 else 0)
    foot.append(np.stack([out_ * np.cos(turn_), out_ * np.sin(turn_), high * (1 + .5 * creep) - .004 * (radius > 3.4) * creep], -1))
j, i = np.meshgrid(np.arange(480), np.arange(4))
o = i * 480
quads = np.stack([o + j, o + 480 + j, o + 480 + (j + 1) % 480, o + (j + 1) % 480], -1).reshape(-1, 4)
lay("foot", "salt", np.concatenate(foot), np.concatenate([quads[:, [0, 1, 2]], quads[:, [0, 2, 3]]]), .0035)
a = np.arange(96) / 96 * 2 * pi  # One sheet of water at y = 0. The salt stands out of it.
sheet = np.concatenate([np.stack([q * np.cos(a), np.zeros(96), q * np.sin(a)], -1) for q in (3.1, 12, 60, 855)])
quads = np.concatenate([np.stack([k * 96 + np.arange(96), k * 96 + (np.arange(96) + 1) % 96, (k + 1) * 96 + (np.arange(96) + 1) % 96, (k + 1) * 96 + np.arange(96)], -1) for k in range(3)])
stage.mesh("brine", "brine", sheet, np.concatenate([quads[:, [0, 1, 2]], quads[:, [0, 2, 3]]]), sheet[:, [0, 2]] / TILE, np.tile([0, 1, 0], (len(sheet), 1)))

# ---- Mountains -------------------------------------------------------------------------------
# Worn ridges on a ring from 560 to 860 m, lower where the sun stands.
def lattice(u, v, seed):  # Smooth noise that repeats after 512 steps of u.
    table = np.random.default_rng(seed).uniform(-1, 1, (512, 512))
    iu, iv = np.floor(u).astype(int), np.floor(v).astype(int)
    fu, fv = u - iu, v - iv
    fu, fv = fu * fu * fu * (fu * (fu * 6 - 15) + 10), fv * fv * fv * (fv * (fv * 6 - 15) + 10)
    g = lambda p, q: table[(iv + q) % 512, (iu + p) % 512]
    return (g(0, 0) * (1 - fu) + g(1, 0) * fu) * (1 - fv) + (g(0, 1) * (1 - fu) + g(1, 1) * fu) * fv


def peaks(u, depth):  # u from 0 to 1 round the horizon, depth from 0 at the foot to 1.
    ridge, total, power, bend_ = 0, 0, 1., 0
    for octave in range(7):
        n = 2 ** octave * 16
        if n > 512:
            break
        layer = 1 - np.abs(lattice(u * n + bend_, depth * n * .11 + octave * 7.3, 40 + octave)) * 1.5
        ridge, total, power = ridge + layer * power * (1 if octave < 2 else np.clip(ridge / total, 0, 1)), total + power, power * .52
        bend_ = .25 * layer * 0
    big = .5 + .5 * lattice(u * 8, np.full_like(u, 3.7), 77) + .25 * lattice(u * 16, np.full_like(u, 9.1), 78)
    sun = .5 + .5 * np.cos(2 * pi * u)               # One towards the sun at +X.
    return np.clip(ridge / total, 0, 1.2) ** 1.5 * np.clip(big, .06, 1.3) * (1 - .72 * sun ** 2) * 118 * step(0, .62, depth) * (1 - .30 * step(.7, 1, depth))


SIDE, DEEP = 1150, 17
u, depth = np.meshgrid(np.arange(SIDE + 1) / SIDE, (np.arange(DEEP) / (DEEP - 1)) ** 1.15)
tall = peaks(u % 1, depth)
away = 560 + 296 * depth
place = np.stack([away * np.cos(2 * pi * u), tall - .6, away * np.sin(2 * pi * u)], -1).reshape(-1, 3)
i, j = np.meshgrid(np.arange(DEEP - 1), np.arange(SIDE), indexing="ij")
o = (i * (SIDE + 1) + j).ravel()
faces = np.concatenate([np.stack([o, o + 1, o + SIDE + 2], -1), np.stack([o, o + SIDE + 2, o + SIDE + 1], -1)])
a, b, c = (place[faces[:, k]] for k in range(3))
if np.cross(b - a, c - a)[:, 1].mean() < 0:
    faces = faces[:, ::-1]
W, H = 2048, 128  # Bands of rock, scree in the gullies and a dusting of salt at the foot.
pu, pd = np.meshgrid((np.arange(W) + .5) / W, (np.arange(H) + .5) / H)
up = peaks(pu, pd)
gully = up - blur(np.concatenate([up, up[::-1]]), 5)[:H]
band = .5 + .5 * np.sin(up * 1.1 + 2.2 * lattice(pu * 32, pd * 6, 5) + 1.4 * lattice(pu * 128, pd * 20, 6))
rock = np.stack([.125 + .05 * band, .092 + .026 * band, .080 + .014 * band], -1) * (1 + .055 * np.clip(gully, -6, 6) + .12 * lattice(pu * 512, pd * 90, 9))[..., None]
rock = rock + (np.array([.52, .49, .47]) - rock) * (step(3.5, 0, up + 2 * lattice(pu * 256, pd * 30, 8)) * .35)[..., None]
stage.material("range", albedo=rock)
stage.mesh("range", "range", place, faces, np.stack([u, depth], -1).reshape(-1, 2))

# ---- The table -------------------------------------------------------------------------------
R, DECK, M = 3.3, 5.56, 2048  # One picture for the whole deck, 5.56 m wide.


def read(name):
    folder = os.path.join(output, name)
    for k, material in enumerate(json.load(open(os.path.join(folder, "parts.json")))):
        yield material, np.fromfile(f"{folder}/{k}.corners", np.float32).reshape(-1, 6), np.fromfile(f"{folder}/{k}.triangles", np.uint32).reshape(-1, 3)


def scatter(name, count):  # Points spread evenly over a model.
    corners = [(v[t][..., :3], m) for m, v, t in read(name) if m not in ("Glass", "lash", "brow")]
    tri = np.concatenate([c for c, _ in corners])
    size = np.linalg.norm(np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), axis=1)
    pick = tri[random.choice(len(tri), count, p=size / size.sum())]
    p, q = random.uniform(size=(2, count, 1))
    p, q = np.where(p + q > 1, 1 - p, p), np.where(p + q > 1, 1 - q, q)
    return pick[:, 0] + (pick[:, 1] - pick[:, 0]) * p + (pick[:, 2] - pick[:, 0]) * q


body, person, t = scatter("car", 500_000), scatter("driver", 90_000), math.radians(TURN)
person = np.stack([person[:, 0] * math.cos(t) + person[:, 2] * math.sin(t), person[:, 1], -person[:, 0] * math.sin(t) + person[:, 2] * math.cos(t)], -1)
solid = np.concatenate([body + (CAR[0], 0, CAR[1]), person + (DRIVER[0], 0, DRIVER[1])]).astype(np.float32)
A, open_, whole = 256, 0, 0  # How much of the sky each place on the deck sees past the car and the driver.
for ray in range(160):
    lift = math.sqrt((ray + .5) / 160)               # More rays from above, as a level floor weighs them.
    turn_ = ray * 2.399963
    lean = math.sqrt(1 - lift * lift) / lift
    hit = np.zeros(A * A, bool)
    q = ((solid[:, [0, 2]] - solid[:, 1:2] * lean * np.array([math.cos(turn_), math.sin(turn_)], np.float32)) / DECK + .5) * A
    q = q[((q >= 0) & (q < A)).all(1)].astype(int)
    hit[q[:, 1] * A + q[:, 0]] = True
    open_, whole = open_ + ~hit, whole + 1
seen = np.asarray(Image.fromarray(blur((open_ / whole).reshape(A, A), .9).astype(np.float32)).resize((M // 2, M // 2), Image.BICUBIC))
seen = np.clip(.05 + .95 * seen, 0, 1)

y, x = ((np.mgrid[0:M, 0:M] + .5) / M - .5) * DECK
out_ = np.hypot(x, y)
grit, cloud = noise(M, .9), .6 * noise(M, 60) + .4 * noise(M, 20)
powder = .5 * noise(M, 130) + .3 * noise(M, 42) + .2 * noise(M, 13) + .16 * noise(M, 4) + .14 * grit  # From drifts down to grains.
dust = .035 + .05 * step(-.8, 2, powder) + .34 * step(1.95, 2.95, out_ + .22 * powder) ** 1.6  # Blown in from the edge.
turned = np.arctan2(y, x) * 6 / pi  # Twelve plates. Dust stays in the gaps.
dust += .42 * np.exp(-(np.abs(turned - np.round(turned)) * pi / 6 * out_ / .016) ** 2) * (out_ > 1.13) * step(-1, 1, noise(M, 5))
for side in (-.982, .982):  # The car rolled in from the back with salt on its tyres.
    across = x - (CAR[0] + side)
    for start, stop in ((-2.8, CAR[1] - 1.31), (CAR[1] - 1.31, CAR[1] + 1.48)):
        lane = step(.135, .12, np.abs(across)) * step(stop, stop - .05, y) * (y > start)
        lug = step(.1, .35, np.sin((y + np.abs(across) * .8) * 2 * pi / .052)) * step(.006, .012, np.abs(np.abs(across) - .062))
        dust += lane * lug * step(-1.1, .9, noise(M, 5) + .8 * noise(M, 40)) * (.62 if stop < -1 else .34) * step(3.2, .4, stop - y)
prints = Image.new("L", (M, M))
draw = ImageDraw.Draw(prints)
start, end = np.array([2.62, 1.72]), np.array(DRIVER) + (.12, .10)
way = (end - start) / np.linalg.norm(end - start)
for k in range(5):  # And the driver walked in from the side.
    at = start + (end - start) * k / 4.6 + np.array([-way[1], way[0]]) * (.085 if k % 2 else -.085)
    for along, wide, long in ((.055, .046, .085), (-.085, .034, .045)):
        c = at + way * along
        ring = [((c + way * long * math.cos(q) + np.array([-way[1], way[0]]) * wide * math.sin(q)) / DECK + .5) * M for q in np.linspace(0, 2 * pi, 28)]
        draw.polygon([tuple(p) for p in ring], fill=int(210 - 24 * k))
tread = np.asarray(prints) / 255. * step(-.2, .3, np.sin((x * way[0] + y * way[1]) * 2 * pi / .017))
dust += .55 * tread * step(-1.3, .6, noise(M, 4))
dust = np.clip(dust + .05 * np.clip(grit - 1.2, 0, 2), 0, .85)
arcs = np.clip(np.sin(out_ * 900 + 3 * noise(M, 90)) * noise((M, M), 1.) - 1.1, 0, 2) * step(.3, 1.5, noise(M, 30))  # Fine scratches from sweeping.
paint = grey(1 + .10 * cloud + .3 * arcs, (.021, .022, .025))
albedo = paint + (np.array([.60, .575, .55]) - paint) * dust[..., None]
worn = np.clip(.40 + .035 * cloud + .02 * grit + .45 * dust - .08 * arcs, .22, 1)
half = lambda q: q.reshape(M // 2, 2, M // 2, 2).mean((1, 3))
stage.material("deck", albedo=albedo, normal=bumps(blur(.00016 * np.clip(grit, -.6, 2.2) + .0003 * dust, .6), DECK / M), orm=np.stack([seen, half(worn), np.zeros((M // 2, M // 2))], -1))
K = 512
lines = random.normal(size=(K, 1)).repeat(K, 1)
stage.material("steel", (.60, .59, .58), 1, 1, orm=np.stack([np.ones((K, K)), np.clip(.27 + .035 * lines + .02 * noise(K, 24), .1, 1), np.ones((K, K))], -1))
stage.material("rim", (.016, .016, .018), .34)
stage.material("bolt", (.42, .41, .40), .30, 1)


def lathe(name, profile, spokes, material, uv, first=0., last=1., at=(0, 0, 0)):  # Points of radius and height, turned round the middle.
    closed, count = last - first == 1, spokes + 1
    turn_ = 2 * pi * (first + (last - first) * np.arange(count) / spokes)
    place = np.concatenate([np.stack([r * np.cos(turn_), np.full(count, h), r * np.sin(turn_)], -1) for r, h in profile]) + at
    share = np.tile(first + (last - first) * np.arange(count) / spokes, len(profile))
    radius = np.repeat([r for r, _ in profile], count)
    i, j = np.meshgrid(np.arange(len(profile) - 1), np.arange(spokes), indexing="ij")
    o = (i * count + j).ravel()
    faces = np.concatenate([np.stack([o, o + 1, o + count + 1], -1), np.stack([o, o + count + 1, o + count], -1)])
    normal = np.zeros_like(place)
    a, b, c = (place[faces[:, k]] for k in range(3))
    for k in range(3):
        np.add.at(normal, faces[:, k], np.cross(b - a, c - a))
    if closed:
        ends = np.arange(len(profile)) * count
        normal[ends] = normal[ends + spokes] = normal[ends] + normal[ends + spokes]
    stage.mesh(name, material, place, faces, uv(place, radius, share), normal)


plane = lambda p, r, a: np.stack([p[:, 0], p[:, 2]], -1) / DECK + .5
brushed = lambda p, r, a: np.stack([a * 12, r / R * 6], -1)  # The brushing goes round: u along it, v across.
for k in range(12):  # Plates with a narrow gap and a soft edge that catches the light.
    slit = .0013
    lathe(f"plate{k}", [(1.14, TABLE - .003), (1.143, TABLE), (2.72, TABLE), (2.723, TABLE - .003)], 16, "deck", plane, k / 12 + slit / 2, (k + 1) / 12 - slit / 2)
lathe("hub", [(.004, TABLE), (1., TABLE), (1.003, TABLE - .003)], 96, "deck", plane)
for r0, r1 in ((1.008, 1.132), (2.732, R - .06)):  # Two rings of bare metal, brushed round.
    lathe("ring", [(r0, TABLE - .003), (r0 + .003, TABLE + .001), (r1 - .003, TABLE + .001), (r1, TABLE - .003)], 160, "steel", brushed)
lathe("under", [(.9, TABLE - .006), (R - .05, TABLE - .006)], 96, "rim", brushed)
lathe("rim", [(R - .05, TABLE - .03), (R - .05, TABLE + .004), (R - .042, TABLE + .008), (R - .012, TABLE + .008), (R, TABLE - .004), (R, .092), (R - .012, .086), (R - .012, .078), (R, .072), (R, -.02)], 192, "rim", brushed)
place, faces, normals = [], [], []
for radius, many, size in ((2.79, 72, .0095), (3.18, 72, .0095), (1.07, 24, .0085)):  # Round heads with a hexagon in them.
    for k in range(many):
        q = 2 * pi * (k + .5) / many
        at = np.array([radius * math.cos(q), TABLE + .001, radius * math.sin(q)])
        base = sum(len(p) for p in place)
        w = np.arange(12) / 12 * 2 * pi
        inner = np.arange(12) // 2 * 2 / 12 * 2 * pi + np.arange(12) % 2 * pi / 6
        loops = [(size, 0, w, 1.), (size * .86, .0042, w, .35), (size * .5, .0046, inner, 0.), (size * .47, .001, inner, 0.)]
        for rad, lift, ang, tilt in loops:
            place.append(at + np.stack([rad * np.cos(ang), np.full(12, lift), rad * np.sin(ang)], -1))
            normals.append(np.stack([tilt * np.cos(ang), np.full(12, 1 - .7 * tilt), tilt * np.sin(ang)], -1))
        place.append(at[None] + (0, .001, 0))
        normals.append([[0, 1, 0]])
        n = np.arange(12)
        for o in range(3):
            faces += [np.stack([o * 12 + n, (o + 1) * 12 + (n + 1) % 12, o * 12 + (n + 1) % 12], -1) + base, np.stack([o * 12 + n, (o + 1) * 12 + n, (o + 1) * 12 + (n + 1) % 12], -1) + base]
        faces.append(np.stack([36 + n, np.full(12, 48), 36 + (n + 1) % 12], -1) + base)
stage.mesh("bolts", "bolt", np.concatenate(place), np.concatenate(faces), None, np.concatenate(normals))
stage.save(os.path.join(output, "set.glb"))

# ---- What the car lacks: lamps with something in them, and the sides of the tyres --------------
car = {}
for material, corners, triangles in read("car"):
    car[material] = (corners, triangles)


def surface(corners, triangles, u, v, facing):  # The outer point of a small curved sheet over a plane, for each u and v.
    centre, right, up = facing
    q = corners[:, :3] - centre
    flat = np.stack([q @ right, q @ up], -1)
    front = np.cross(right, up)
    best = np.full(u.shape, -np.inf)
    for a, b, c in triangles:
        p0, p1, p2 = flat[a], flat[b], flat[c]
        area = (p1[0] - p0[0]) * (p2[1] - p0[1]) - (p1[1] - p0[1]) * (p2[0] - p0[0])
        if abs(area) < 1e-12:
            continue
        s = ((u - p0[0]) * (p2[1] - p0[1]) - (v - p0[1]) * (p2[0] - p0[0])) / area
        t_ = ((p1[0] - p0[0]) * (v - p0[1]) - (p1[1] - p0[1]) * (u - p0[0])) / area
        inside = (s >= -1e-4) & (t_ >= -1e-4) & (s + t_ <= 1.0001)
        depth_ = (q[a] @ front) * (1 - s - t_) + (q[b] @ front) * s + (q[c] @ front) * t_
        best = np.where(inside, np.maximum(best, depth_), best)
    return best, front


def cells(name, material, source, side, count, tall_, glow_gap, line):
    corners, triangles = car[source]
    keep = np.sign(corners[triangles[:, 0], 0]) == side
    triangles = triangles[keep]
    p = corners[np.unique(triangles), :3]
    centre = p.mean(0)
    right = np.linalg.svd(p - centre, full_matrices=False)[2][0]
    right *= np.sign(right[0])
    outward = np.array([0, .45, 1.]) if centre[2] > 0 else np.array([0, .45, -1.])
    up = np.cross(outward, right)
    up /= np.linalg.norm(up)
    if up[1] < 0:
        up = -up
    if np.cross(right, up) @ outward < 0:
        right = -right
    along = (p - centre) @ right
    lo, hi = along.min(), along.max()
    fine_ = np.linspace(-.05, .05, 201)
    place, faces = [], []

    def patch(u0, u1, low, high, nu, nv):
        us = np.linspace(u0, u1, nu)
        rows = []
        for u_ in us:
            deep_, front = surface(corners, triangles, np.full(201, u_), fine_, (centre, right, up))
            ok = np.isfinite(deep_)
            if ok.sum() < 3:
                return
            bottom, top = fine_[ok][0], fine_[ok][-1]
            v_ = bottom + (top - bottom) * np.linspace(low, high, nv)
            d = np.interp(v_, fine_[ok], deep_[ok])
            rows.append(centre + u_ * right + v_[:, None] * up + (d + .0007)[:, None] * front)
        base = sum(len(q) for q in place)
        place.append(np.concatenate(rows))
        for i_ in range(nu - 1):
            for j_ in range(nv - 1):
                o = base + i_ * nv + j_
                faces.extend([(o, o + nv, o + nv + 1), (o, o + nv + 1, o + 1)])
    if line:
        patch(lo + .02 * (hi - lo), hi - .02 * (hi - lo), *line, 40, 2)
    else:
        pitch = (hi - lo) * .92 / count
        for k in range(count):
            patch(lo + (hi - lo) * .04 + pitch * (k + glow_gap / 2), lo + (hi - lo) * .04 + pitch * (k + 1 - glow_gap / 2), *tall_, 4, 3)
    trim.mesh(name, material, np.concatenate(place), np.array(faces))


trim.material("lamp", (.02, .02, .02), .2, glow=(23, 25, 28))
trim.material("strip", (.02, .02, .02), .2, glow=(8.5, 9.6, 11.5))
trim.material("tail", (.02, .002, .002), .2, glow=(16, .55, .28))
for side in (-1, 1):
    cells("lamps", "lamp", "Headlight", side, 9, (.42, .84), .34, None)
    cells("strips", "strip", "Headlight", side, 1, None, 0, (.12, .26))
    cells("tails", "tail", "Brakelight", side, 16, (.25, .8), .22, None)

W, H = 2048, 256  # A third of the way round, from the wheel to the tread.
v, u = np.mgrid[0:H, 0:W] / np.array([H, W])[:, None, None]
relief = np.zeros((H, W))
for at, wide, high in ((.07, .018, .8), (.13, .010, .5), (.62, .010, .6), (.90, .012, .8), (.945, .010, .6)):
    relief += high * np.exp(-((v - at) / wide) ** 4)
relief += .35 * step(.66, .68, v) * step(.88, .86, v) * (np.sin(u * 2 * pi * 150) > 0)  # Fine teeth on the shoulder.
words = Image.new("L", (W, H))
face = ImageFont.truetype(os.path.join(here, "../../../starter/template/fonts/NotoSans.ttf"), 104)
ImageDraw.Draw(words).text((90, 52), "R A Y S Y N A P S E", 255, face, stroke_width=3)
ImageDraw.Draw(words).text((1290, 76), "245/35 R20  95Y", 255, face.font_variant(size=66), stroke_width=1)
relief += np.asarray(words)[::-1] / 255. * .9     # The top of the letters points at the tread.
relief = blur(relief, .8)
scuff = step(-.6, 2.2, noise((H, W), 9)) * (.35 + .65 * step(.55, 1, v))
rubber = grey(1 + .25 * np.clip(relief, 0, 1), (.0125, .0125, .013)) + scuff[..., None] * np.array([.055, .052, .048]) * (.4 + .6 * (1 - np.clip(relief, 0, 1)))[..., None]
trim.material("tyre", albedo=rubber, normal=bumps(relief * .0007 + .00005 * noise((H, W), 1), .11 / H), orm=np.stack([np.clip(.7 + .3 * relief, 0, 1), np.clip(.62 + .22 * scuff - .08 * relief, 0, 1), np.zeros((H, W))], -1))
corners, _ = car["Tireside"]
for side in (-1, 1):
    for end_ in (-1, 1):
        q = corners[(np.sign(corners[:, 0]) == side) & (np.sign(corners[:, 2]) == end_)]
        centre = (q[:, :3].min(0) + q[:, :3].max(0)) / 2
        axle = np.linalg.svd(q[:, :3] - centre, full_matrices=False)[2][2]
        axle *= np.sign(axle[0]) * side
        off = (q[:, :3] - centre) @ axle
        rad = np.linalg.norm(q[:, :3] - centre - off[:, None] * axle, axis=1)
        q, off, rad = q[off > 0], off[off > 0], rad[off > 0]
        order = np.argsort(rad)
        knots, inverse = np.unique(rad[order].round(3), return_inverse=True)
        lift = np.array([off[order][inverse == k].max() for k in range(len(knots))])
        profile = np.linspace(knots[0] + .001, knots[-1] - .001, 9)
        bulge = np.interp(profile, knots, lift) + .0012 + .004 * np.sin(np.linspace(0, pi, 9))
        ahead = np.cross((0, 1, 0), axle)
        ahead /= np.linalg.norm(ahead)
        above = np.cross(axle, ahead)
        w = np.arange(97) / 96 * 2 * pi
        place = np.concatenate([centre + b * axle + r_ * (np.cos(w)[:, None] * ahead + np.sin(w)[:, None] * above) for r_, b in zip(profile, bulge)])
        uv = np.stack([np.tile(-w / (2 * pi) * 3, 9), np.repeat(np.linspace(0, 1, 9), 97)], -1)
        i, j = np.meshgrid(np.arange(8), np.arange(96), indexing="ij")
        o = (i * 97 + j).ravel()
        faces = np.concatenate([np.stack([o, o + 97, o + 98], -1), np.stack([o, o + 98, o + 1], -1)])
        a, b, c = (place[faces[:, k]] for k in range(3))
        if (np.cross(b - a, c - a) @ axle).mean() < 0:
            faces = faces[:, ::-1]
        trim.mesh("tyre", "tyre", place, faces, uv)
trim.save(os.path.join(output, "trim.glb"))

# ---- What a lens makes of a bright lamp --------------------------------------------------------
# A card that faces the camera: a soft glow, a long flat streak and a few faint rays.
S = 512
v, u = (np.mgrid[0:S, 0:S] + .5) / S * 2 - 1
r = np.hypot(u, v)
edge = step(1, .72, np.abs(u)) * step(1, .72, np.abs(v)) * step(1, .8, r)
angle = np.arctan2(v, u)
rays = sum(size * np.exp(-np.abs(np.sin(angle - at)) * r / .0045) * np.exp(-r / far_) for at, size, far_ in ((.62, .10, .16), (1.31, .05, .10), (2.05, .07, .13), (2.72, .06, .11)))
light = (.30 * np.exp(-r / .060) + .055 * np.exp(-r / .22)) * step(1, .05, r) + rays + \
    .34 * np.exp(-np.abs(v) / .0055) * np.exp(-np.abs(u) / .32) + .07 * np.exp(-np.abs(v) / .03) * np.exp(-np.abs(u) / .36)
light = np.clip(light * edge, 0, 1)
card = io.BytesIO()  # Shared between the light and how much it covers, so that no steps show in the dark parts.
Image.fromarray(np.dstack([np.zeros((S, S, 3)), light ** .55 * 255]).round().astype(np.uint8)).save(card, "PNG")
flare.material("flare", glow=(11, 12.4, 15), clear=True)
flare.materials["flare"][1]["pbrMetallicRoughness"]["baseColorTexture"] = flare.picture("flare-albedo", card.getvalue())
flare.materials["flare"][1]["emissiveTexture"] = flare.picture("flare-glow", png(np.repeat(light[..., None] ** .45, 3, 2), False))
flare.mesh("flare", "flare", [(-.5, -.5, 0), (.5, -.5, 0), (.5, .5, 0), (-.5, .5, 0)], [(0, 1, 2), (0, 2, 3)], [(0, 1), (1, 1), (1, 0), (0, 0)])
flare.save(os.path.join(output, "flare.glb"))
