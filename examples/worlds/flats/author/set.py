# SPDX-License-Identifier: MIT
# Makes the ground, the turntable and the hills of Salt Flats. Nothing here comes from elsewhere.
#
#   blender -b --factory-startup -P set.py -- OUTPUT
import math
import os
import sys

import bpy
import numpy as np

output = os.path.abspath(sys.argv[sys.argv.index("--") + 1])
os.makedirs(output, exist_ok=True)
random = np.random.default_rng(11)
bpy.ops.wm.read_factory_settings(use_empty=True)


def write(name, pixels, colour=False):
    h, w = pixels.shape[:2]
    full = np.ones((h, w, 4), np.float32)
    full[..., :pixels.shape[2]] = np.clip(pixels, 0, 1)
    i = bpy.data.images.new(name, w, h, alpha=True)
    i.colorspace_settings.name = "sRGB" if colour else "Non-Color"
    i.pixels.foreach_set(full.ravel())
    i.filepath_raw = os.path.join(output, name + ".png")
    i.file_format = "PNG"
    i.save()
    i.source = "FILE"
    return i


def blur(a, sigma):
    y, x = np.fft.fftfreq(a.shape[0])[:, None], np.fft.rfftfreq(a.shape[1])[None]
    return np.fft.irfft2(np.fft.rfft2(a) * np.exp(-2 * (math.pi * sigma) ** 2 * (x * x + y * y)), a.shape)


def noise(n, sigma):
    a = blur(random.normal(size=(n, n)), sigma)
    return a / a.std()


def bumps(height, strength):
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * .5 * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * .5 * strength
    n = np.stack([-dx, -dy, np.ones_like(dx)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * .5 + .5


# ---- Salt ------------------------------------------------------------------------------------
# Plates of about 1.3 m with raised ridges between them, on a tile of 8 m that repeats.
N, TILE = 2048, 8.0
cells = 6
gy, gx = np.mgrid[0:cells, 0:cells]
seeds = np.stack([(gx + .5 * (gy % 2) + .5 + random.uniform(-.24, .24, gx.shape)), (gy + .5 + random.uniform(-.24, .24, gx.shape))], -1).reshape(-1, 2) / cells
y, x = (np.mgrid[0:N, 0:N] + .5) / N
wander = .006
px, py = x + noise(N, 40) * wander + noise(N, 9) * wander * .22, y + noise(N, 40) * wander + noise(N, 9) * wander * .22
first, second = np.full((N, N), 9.), np.full((N, N), 9.)
for s in seeds:
    dx, dy = (px - s[0] + .5) % 1 - .5, (py - s[1] + .5) % 1 - .5
    d = np.sqrt(dx * dx + dy * dy)
    closer = d < first
    second = np.where(closer, first, np.minimum(second, d))
    first = np.where(closer, d, first)
gap = (second - first) * TILE  # Metres to the ridge, about twice.
rough = noise(N, 1.2) * .3 + noise(N, 3) * .4 + noise(N, 8) * .4
ridge = np.exp(-(gap / .05) ** 2) * (1 + .35 * noise(N, 5)) + .35 * np.exp(-(gap / .16) ** 2)
crust = np.clip(noise(N, 2.2) + 1.2 * np.exp(-(gap / .12) ** 2) - 1.2, 0, 2)
height = ridge * 5.5 + crust * 1.1 + rough * .55 + noise(N, 60) * 1.2
salt_normal = write("salt-normal", bumps(height, .55))
tone = 1 - .035 * np.clip(noise(N, 24), -2, 2) - .05 * np.exp(-((gap - .16) / .06) ** 2) + .03 * ridge
warm = .5 + .5 * np.tanh(noise(N, 90))
albedo = np.stack([.905 * tone, (.885 - .012 * warm) * tone, (.865 - .035 * warm) * tone], -1) - (rough * .012)[..., None]
salt_albedo = write("salt-albedo", albedo, True)
shade = np.clip(1 - .3 * np.clip(blur(height, 6) - height, 0, 1.5), 0, 1)
salt_orm = write("salt-orm", np.stack([shade, np.clip(.72 - .16 * np.clip(crust, 0, 1) + .05 * rough, .3, 1), np.zeros((N, N))], -1))

# ---- Steel -----------------------------------------------------------------------------------
M = 1024
lines = random.normal(size=(M, 1)) * .6 + blur(random.normal(size=(M, M)) * np.ones((M, M)), .1) * 0
lines = lines + random.normal(size=(M, 1)).repeat(M, 1) * .4
smear = noise(M, 30)
steel_orm = write("steel-orm", np.stack([np.ones((M, M)), np.clip(.34 + .025 * lines + .035 * smear, .1, 1), np.ones((M, M))], -1))


# Dark paint with grit in it, on a tile of 1.2 m. Feet and tyres have polished it in places.
grit = np.clip(noise(M, 1.1) - .55, 0, 2)
deck_normal = write("deck-normal", bumps(grit * 1.1 + noise(M, 3) * .12, .5))
worn = np.clip(.5 + .5 * noise(M, 22) + .25 * noise(M, 6), 0, 1)
deck_orm = write("deck-orm", np.stack([np.ones((M, M)), np.clip(.46 + .17 * worn - .06 * grit, .2, 1), np.zeros((M, M))], -1))


# ---- Materials and meshes --------------------------------------------------------------------
def surface(name, albedo=None, normal=None, orm=None, colour=(1, 1, 1, 1), rough=.5, metal=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nodes, links = m.node_tree.nodes, m.node_tree.links
    shader = nodes["Principled BSDF"]
    shader.inputs["Base Color"].default_value = colour
    shader.inputs["Roughness"].default_value = rough
    shader.inputs["Metallic"].default_value = metal
    m.use_backface_culling = True

    def picture(image):
        t = nodes.new("ShaderNodeTexImage")
        t.image = image
        return t.outputs["Color"]
    if albedo:
        links.new(picture(albedo), shader.inputs["Base Color"])
    if normal:
        bump = nodes.new("ShaderNodeNormalMap")
        links.new(picture(normal), bump.inputs["Color"])
        links.new(bump.outputs["Normal"], shader.inputs["Normal"])
    if orm:
        split = nodes.new("ShaderNodeSeparateColor")
        links.new(picture(orm), split.inputs["Color"])
        links.new(split.outputs["Green"], shader.inputs["Roughness"])
        links.new(split.outputs["Blue"], shader.inputs["Metallic"])
        group = bpy.data.node_groups.get("glTF Material Output") or bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
        if "Occlusion" not in [i.name for i in group.interface.items_tree]:
            group.interface.new_socket("Occlusion", in_out="INPUT", socket_type="NodeSocketFloat")
        out = nodes.new("ShaderNodeGroup")
        out.node_tree = group
        links.new(split.outputs["Red"], out.inputs["Occlusion"])
    return m


def mesh(name, verts, faces, uvs, material, smooth=True):  # Blender's axes. One texture place for each corner.
    m = bpy.data.meshes.new(name)
    m.from_pydata(verts, [], faces)
    m.uv_layers.new(name="UVMap").data.foreach_set("uv", np.array(uvs, np.float32).ravel())
    m.polygons.foreach_set("use_smooth", [smooth] * len(m.polygons))
    m.materials.append(material)
    o = bpy.data.objects.new(name, m)
    bpy.context.scene.collection.objects.link(o)
    return o


def lathe(name, profile, spokes, material, uv, smooth=True, first=0, last=1):
    verts, faces, uvs = [], [], []
    closed = last - first == 1
    count = spokes if closed else spokes + 1
    for r, z in profile:
        for j in range(count):
            a = 2 * math.pi * (first + (last - first) * j / spokes)
            verts.append((r * math.cos(a), r * math.sin(a), z))
    for i in range(len(profile) - 1):
        for j in range(spokes):
            k = (j + 1) % count
            faces.append((i * count + j, (i + 1) * count + j, (i + 1) * count + k, i * count + k))
            for ring, spoke in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)):
                uvs.append(uv(profile[ring], first + (last - first) * spoke / spokes))
    return mesh(name, verts, faces, uvs, material, smooth)


flat = lambda p, a: (p[0] * math.cos(2 * math.pi * a) / TILE, p[0] * math.sin(2 * math.pi * a) / TILE)
salt = surface("salt", salt_albedo, salt_normal, salt_orm)
lathe("ground", [(.01, 0), (4, 0), (14, 0), (60, 0), (240, 0), (820, 0)], 96, salt, flat)
steel = surface("steel", orm=steel_orm, colour=(.56, .55, .54, 1), metal=1.0)
deck = surface("deck", normal=deck_normal, orm=deck_orm, colour=(.036, .038, .043, 1))
dark = surface("rim", colour=(.018, .018, .02, 1), rough=.42)
R, H, plates = 3.3, .14, 12
flat_ = lambda p, a: (p[0] * math.cos(2 * math.pi * a) / 1.2, p[0] * math.sin(2 * math.pi * a) / 1.2)
round_ = lambda p, a: (a * plates, p[0] / R * 2)  # The brushing goes round: u along it, v across.
for k in range(plates):  # Plates with a narrow gap and a soft edge that catches the light.
    gap_ = .0016
    a0, a1 = k / plates + gap_ * .5, (k + 1) / plates - gap_ * .5
    lathe(f"plate{k}", [(1.14, H - .003), (1.143, H), (2.72, H), (2.723, H - .003)], 16, deck, flat_, first=a0, last=a1)
lathe("hub", [(.004, H), (1.0, H), (1.003, H - .003)], 96, deck, flat_)
for r0, r1 in ((1.008, 1.132), (2.732, R - .06)):  # Two rings of bare metal, brushed round.
    lathe("ring", [(r0, H - .003), (r0 + .003, H + .001), (r1 - .003, H + .001), (r1, H - .003)], 160, steel, round_)
lathe("under", [(.9, H - .006), (R - .05, H - .006)], 96, dark, round_)
lathe("rim", [(R - .05, H - .03), (R - .05, H + .004), (R - .042, H + .008), (R - .012, H + .008), (R, H - .004), (R, .02), (R - .03, 0)], 160, dark, round_)

steps = 1440
angle = np.arange(steps) / steps * 2 * math.pi
for name, away, high, colour in (("hills", 800, 5, (.10, .09, .105, 1)), ("range", 1700, 17, (.17, .15, .175, 1))):  # The far range is paler.
    tall = sum(random.uniform(.4, 1) / k ** 1.05 * np.sin(k * angle + random.uniform(0, 7)) for k in range(2, 260))
    tall = np.clip((tall - tall.mean()) / tall.std() * high * 1.1 + high * .9, -1, 40)
    verts = [(away * math.cos(a), away * math.sin(a), -2) for a in angle] + [(1.015 * away * math.cos(a), 1.015 * away * math.sin(a), float(t)) for a, t in zip(angle, tall)]
    faces = [((j + 1) % steps, j, steps + j, steps + (j + 1) % steps) for j in range(steps)]
    mesh(name, verts, faces, [(0, 0)] * (4 * steps), surface(name, colour=colour, rough=1))

for o in bpy.context.scene.collection.objects:
    print(o.name, len(o.data.polygons))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(output, "set.blend"))
bpy.ops.export_scene.gltf(filepath=os.path.join(output, "set.glb"), export_format="GLB", export_yup=True, export_animations=False)
