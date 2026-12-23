"""Blender 5.1. Render three conifers, straight from the side: colour with a clear sky, then the way each
needle faces. surfaces.py packs both.

blender -b --factory-startup -P conifers.py -- BRANCH.png FOLDER"""
import bpy, sys, random, os
import numpy as np
from math import *
from mathutils import Vector
branch, out = sys.argv[sys.argv.index('--') + 1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
S = bpy.context.scene

# A drawn branch, cut out by its alpha and tinted by each card.
leaf = bpy.data.materials.new('leaf')
leaf.use_nodes = True
T = leaf.node_tree
N = T.nodes
N.clear()
o = N.new('ShaderNodeOutputMaterial')
tr = N.new('ShaderNodeBsdfTransparent')
mix = N.new('ShaderNodeMixShader')
t = N.new('ShaderNodeTexImage')
t.image = bpy.data.images.load(branch)
g = N.new('ShaderNodeMath')
g.operation = 'GREATER_THAN'
g.inputs[1].default_value = 0.45
T.links.new(t.outputs['Alpha'], g.inputs[0])
T.links.new(g.outputs[0], mix.inputs[0])
T.links.new(tr.outputs[0], mix.inputs[1])
d = N.new('ShaderNodeBsdfDiffuse')
at = N.new('ShaderNodeAttribute')
at.attribute_name = 'tone'
mu = N.new('ShaderNodeMix')
mu.data_type = 'RGBA'
mu.blend_type = 'MULTIPLY'
mu.inputs['Factor'].default_value = 1
T.links.new(t.outputs['Color'], mu.inputs[6])
T.links.new(at.outputs['Color'], mu.inputs[7])
T.links.new(mu.outputs[2], d.inputs[0])
T.links.new(d.outputs[0], mix.inputs[2])
T.links.new(mix.outputs[0], o.inputs[0])
bark = bpy.data.materials.new('bark')
bark.use_nodes = True
b = bark.node_tree.nodes['Principled BSDF']
b.inputs['Base Color'].default_value = (0.08, 0.055, 0.04, 1)
b.inputs['Roughness'].default_value = 1

def tree(x0, seed, spread, bare, H, power):
    r = random.Random(seed)
    vs, fs, uv, tone = ([], [], [], [])
    W = 60

    def card(b, tip, s, half, k):
        n = len(vs)
        vs.extend([b - s * half, b + s * half, tip + s * half * 0.8, tip - s * half * 0.8])
        fs.append([n, n + 1, n + 2, n + 3])
        uv.extend([(0, 0), (1, 0), (1, 1), (0, 1)])
        tone.extend([k] * 4)
    for i in range(W):
        t = min(0.985, max(0, (i + r.uniform(-0.3, 0.3)) / (W - 1)))
        z = H * (bare + (1 - bare) * t)
        R = spread * (1 - t) ** power * r.uniform(0.7, 1.12) + 0.05 * (1 - t) + 0.002
        c = 9 if t < 0.6 else 7
        for j in range(c):
            an = tau * (j + r.uniform(-0.35, 0.35)) / c + i * 2.4
            d = Vector((cos(an), sin(an), 0))
            s = Vector((-sin(an), cos(an), 0))
            dr = -0.62 + 1.0 * t + r.uniform(-0.12, 0.12)
            reach = R * r.uniform(0.72, 1.1)
            p0 = Vector((x0, 0, z))
            n = max(1, round(reach / 0.085))
            for q in range(n):
                u = (q + 0.45) / n
                c0 = p0 + d * reach * u + Vector((0, 0, reach * (dr * u + 0.3 * u * u)))
                L = min(0.17, 0.028 + 0.06 * (1 - t) + reach * 0.3) * r.uniform(0.8, 1.15)
                for side in (-1, 0, 1):
                    dd = (d * (0.8 if side else 1) + s * side * 0.75 + Vector((0, 0, dr * 0.55 + r.uniform(-0.28, 0.08)))).normalized()
                    ss = dd.cross(Vector((r.uniform(-0.6, 0.6), r.uniform(-0.6, 0.6), 1))).normalized()
                    k = (0.5 + 0.55 * u) * r.uniform(0.72, 1.18)
                    card(c0 - dd * L * 0.15, c0 + dd * L, ss, L * 0.34, (k, k * 1.02, k * 0.9, 1))
    # Short shoots close to the trunk fill the crown.
    for q in range(420):
        t = r.uniform(0.25, 0.98)
        an = r.uniform(0, tau)
        d = Vector((cos(an), sin(an), r.uniform(-0.1, 1.1))).normalized()
        p0 = Vector((x0, 0, H * (bare + (1 - bare) * t)))
        L = 0.018 + 0.15 * (1 - t)
        s = d.cross(Vector((r.uniform(-1, 1), r.uniform(-1, 1), 1))).normalized()
        k = r.uniform(0.45, 0.9)
        card(p0, p0 + d * L * 1.5, s, L * 0.42, (k, k, k * 0.9, 1))
    for q in range(5):
        card(Vector((x0, 0, H * 0.95)), Vector((x0 + r.uniform(-0.02, 0.02), r.uniform(-0.02, 0.02), H * 1.03)), Vector((cos(q), sin(q), 0)), 0.025, (1, 1, 0.9, 1))
    me = bpy.data.meshes.new('t')
    me.from_pydata(vs, [], fs)
    l = me.uv_layers.new()
    l.data.foreach_set('uv', [c for p in uv for c in p])
    at = me.color_attributes.new('tone', 'FLOAT_COLOR', 'POINT')
    at.data.foreach_set('color', [c for p in tone for c in p])
    me.materials.append(leaf)
    S.collection.objects.link(bpy.data.objects.new('t', me))
    bpy.ops.mesh.primitive_cone_add(vertices=12, radius1=0.03, radius2=0.003, depth=H, location=(x0, 0, H / 2))
    bpy.context.object.data.materials.append(bark)
tree(-0.7, 4, 0.315, 0.02, 2.0, 0.8)
tree(0, 11, 0.275, 0.03, 1.97, 0.66)
tree(0.7, 23, 0.245, 0.06, 1.93, 0.92)

# Straight from the side in even white light.
cam = bpy.data.cameras.new('C')
cam.type = 'ORTHO'
cam.ortho_scale = 2.3
co = bpy.data.objects.new('C', cam)
S.collection.objects.link(co)
co.location = (0, -6, 1.02)
co.rotation_euler = (pi / 2, 0, 0)
S.camera = co
S.world = bpy.data.worlds.new('W')
S.world.use_nodes = True
bg = S.world.node_tree.nodes['Background']
bg.inputs[0].default_value = (1, 1, 1, 1)
bg.inputs[1].default_value = 1.3
S.render.engine = 'CYCLES'
S.cycles.samples = 128
S.cycles.transparent_max_bounces = 64
S.cycles.max_bounces = 3
S.render.film_transparent = True
S.view_settings.view_transform = 'Standard'
S.render.resolution_x = S.render.resolution_y = 1024
S.cycles.filter_width = 1.0
S.render.image_settings.file_format = 'OPEN_EXR'
S.render.image_settings.color_mode = 'RGBA'
S.render.filepath = out + '/conifer-colour.exr'
bpy.ops.render.render(write_still=True)

# Once more with the direction of each surface as its light.

for m in (leaf, bark):
    T = m.node_tree
    N = T.nodes
    g = N.new('ShaderNodeNewGeometry')
    mu = N.new('ShaderNodeVectorMath')
    mu.operation = 'MULTIPLY_ADD'
    mu.inputs[1].default_value = (0.5, 0.5, 0.5)
    mu.inputs[2].default_value = (0.5, 0.5, 0.5)
    T.links.new(g.outputs['Normal'], mu.inputs[0])
    e = N.new('ShaderNodeEmission')
    T.links.new(mu.outputs[0], e.inputs[0])
    if m is leaf:
        T.links.new(e.outputs[0], next((n for n in N if n.type == 'MIX_SHADER')).inputs[2])
    else:
        T.links.new(e.outputs[0], next((n for n in N if n.type == 'OUTPUT_MATERIAL')).inputs[0])
bg.inputs[1].default_value = 0
S.cycles.max_bounces = 0
S.render.filepath = out + '/conifer-normal.exr'
bpy.ops.render.render(write_still=True)
for n in ('colour', 'normal'):
    im = bpy.data.images.load(out + f'/conifer-{n}.exr')
    w, h = im.size
    p = np.empty(w * h * 4, np.float32)
    im.pixels.foreach_get(p)
    np.save(out + f'/conifer-{n}.npy', p.reshape(h, w, 4)[::-1])
