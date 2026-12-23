"""Blender 5.1. Render real mountains around the terrace as one panorama with a clear sky, from 40 degrees
below the horizon to 20 above. Uses an NVIDIA card through OptiX, otherwise the processor.

blender -b --factory-startup -P mountains.py -- HEIGHTS.npy PANORAMA.npy"""
import bpy, sys, math
import numpy as np
from math import radians, cos, sin
heights, out = sys.argv[sys.argv.index('--') + 1:]
vx, vy = (816.0, 444.0)  # The place of the terrace in the height field, in cells.
up, heading = (60.0, 20.0)  # Metres above the ground, and degrees from north to the arrival view.
width, samples = (7168, 110)
CELL = 12.58  # Metres of one cell.
bpy.ops.wm.read_factory_settings(use_empty=True)
S = bpy.context.scene
rng = np.random.default_rng(5)
H = np.load(heights)
n = H.shape[0]

def smooth(a, k):
    for ax in (0, 1):
        a = (np.roll(a, k, ax) + a * 2 + np.roll(a, -k, ax)) / 4
    return a

def noise(size, cells, seed):
    r = np.random.default_rng(seed).random((cells + 1, cells + 1)).astype(np.float32)
    t = np.linspace(0, cells, size, endpoint=False)
    i = t.astype(int)
    f = t - i
    f = f * f * (3 - 2 * f)
    A = r[i][:, i] * (1 - f)[None] + r[i][:, i + 1] * f[None]
    B = r[i + 1][:, i] * (1 - f)[None] + r[i + 1][:, i + 1] * f[None]
    return A * (1 - f)[:, None] + B * f[:, None]

# Raise the measured ground with small detail on steep places.
gy, gx = np.gradient(H, CELL)
slope = np.hypot(gx, gy)
f1 = noise(n, 90, 1) * 0.5 + noise(n, 260, 2) * 0.3 + noise(n, 700, 3) * 0.2
ground = H + (noise(n, 896, 4) - 0.5) * 14 * np.clip(slope, 0, 1.2) + (noise(n, 448, 9) - 0.5) * 18 * np.clip(slope, 0, 1)

# Ribs and gullies: ridged noise on open slopes above the trees, finer ribs on the flanks of larger ones.
ridged = lambda cells, seed: 1 - np.abs(noise(n, cells, seed) * 2 - 1)
high = np.clip((H - 1300) / 160, 0, 1) * np.clip((slope - 0.14) / 0.3, 0, 1)
ribs = (ridged(150, 21) - 0.55) * 62 + (ridged(330, 22) - 0.55) * 30 * ridged(150, 21) + (ridged(760, 23) - 0.5) * 11
ground = ground + ribs * high
gy, gx = np.gradient(ground, CELL)
steep = smooth(np.hypot(gx, gy), 1)

# Hollows hold snow, ribs shed it.
curve = smooth(smooth(ground, 5), 3) - ground
line = 1385 + (f1 - 0.5) * 520 + (noise(n, 420, 24) - 0.5) * 110
snow = np.clip((ground - line - 420 * np.clip(steep - 0.62, 0, 2) + curve * 19) / 70, 0, 1) * np.clip((1.3 - steep) / 0.35, 0, 1)
forest = np.clip((1330 + (f1 - 0.5) * 620 - H) / 90, 0, 1) * np.clip((1.25 - slope) / 0.3, 0, 1) * np.clip((f1 - 0.33) / 0.06, 0, 1)
grass = np.clip((1.05 - slope) / 0.35, 0, 1) * np.clip((1620 - H + curve * 8) / 160, 0, 1)

# x is east, y north and z up. The view point is the origin.
j, i = np.mgrid[0:n, 0:n]
px, py = ((i - vx) * CELL, (vy - j) * CELL)
base = H[int(vy), int(vx)]
eye = base + up
co = np.stack([px, py, ground - eye], -1).astype(np.float32).reshape(-1, 3)
me = bpy.data.meshes.new('Land')
idx = np.arange(n * n).reshape(n, n)
q = np.stack([idx[1:, :-1], idx[1:, 1:], idx[:-1, 1:], idx[:-1, :-1]], -1).reshape(-1, 4)
me.vertices.add(len(co))
me.vertices.foreach_set('co', co.ravel())
me.loops.add(q.size)
me.loops.foreach_set('vertex_index', q.ravel().astype(np.int32))
me.polygons.add(len(q))
me.polygons.foreach_set('loop_start', np.arange(0, q.size, 4, dtype=np.int32))
me.polygons.foreach_set('loop_total', np.full(len(q), 4, np.int32))
me.update()
me.polygons.foreach_set('use_smooth', np.ones(len(q), bool))
at = me.attributes.new('mask', 'FLOAT_VECTOR', 'POINT')
at.data.foreach_set('vector', np.stack([snow, forest, grass], -1).astype(np.float32).ravel())
land = bpy.data.objects.new('Land', me)
S.collection.objects.link(land)

# Air turns everything blue with distance.
HAZE = (0.46, 0.62, 0.88)

def hazed(m, bsdf, reach=11500):
    t = m.node_tree
    N = t.nodes
    L = t.links
    cam = N.new('ShaderNodeCameraData')
    e = N.new('ShaderNodeEmission')
    e.inputs[0].default_value = (*HAZE, 1)
    e.inputs[1].default_value = 0.92
    x = N.new('ShaderNodeMath')
    x.operation = 'MULTIPLY'
    x.inputs[1].default_value = -1 / reach
    L.new(cam.outputs['View Distance'], x.inputs[0])
    ex = N.new('ShaderNodeMath')
    ex.operation = 'EXPONENT'
    L.new(x.outputs[0], ex.inputs[0])
    mx = N.new('ShaderNodeMixShader')
    L.new(ex.outputs[0], mx.inputs[0])
    L.new(e.outputs[0], mx.inputs[1])
    L.new(bsdf.outputs[0], mx.inputs[2])
    L.new(mx.outputs[0], N['Material Output'].inputs[0])

# Rock, turf, forest floor and snow, mixed by the masks above.
m = bpy.data.materials.new('Ground')
m.use_nodes = True
N, L = (m.node_tree.nodes, m.node_tree.links)
b = N['Principled BSDF']
b.inputs['Roughness'].default_value = 0.9
b.inputs['Specular IOR Level'].default_value = 0.2
geo = N.new('ShaderNodeNewGeometry')

def tex(scale, detail=6, rough=0.62, stretch=None):
    t = N.new('ShaderNodeTexNoise')
    t.inputs['Scale'].default_value = scale
    t.inputs['Detail'].default_value = detail
    t.inputs['Roughness'].default_value = rough
    if stretch:
        mp = N.new('ShaderNodeMapping')
        mp.inputs['Scale'].default_value = stretch
        mp.inputs['Rotation'].default_value = (0.25, 0.12, 0)
        L.new(geo.outputs['Position'], mp.inputs[0])
        L.new(mp.outputs[0], t.inputs['Vector'])
    else:
        L.new(geo.outputs['Position'], t.inputs['Vector'])
    return t

def ramp(src, stops):
    r = N.new('ShaderNodeValToRGB')
    L.new(src, r.inputs[0])
    r.color_ramp.elements.remove(r.color_ramp.elements[1])
    for k, (p, c) in enumerate(stops):
        e = r.color_ramp.elements[0] if k == 0 else r.color_ramp.elements.new(p)
        e.position = p
        e.color = (*c, 1)
    return r.outputs[0]

def mix(fac, x, y):
    k = N.new('ShaderNodeMix')
    k.data_type = 'RGBA'
    L.new(fac, k.inputs['Factor'])
    L.new(x, k.inputs[6])
    L.new(y, k.inputs[7])
    return k.outputs[2]
rock = ramp(tex(0.012, 9, 0.68, (1, 1, 5)).outputs[0], [(0.32, (0.06, 0.058, 0.06)), (0.5, (0.145, 0.138, 0.132)), (0.68, (0.29, 0.275, 0.255))])
turf = ramp(tex(0.02, 8).outputs[0], [(0.35, (0.045, 0.068, 0.022)), (0.55, (0.1, 0.125, 0.04)), (0.7, (0.17, 0.16, 0.075))])
wood = ramp(tex(0.06, 4, 0.7).outputs[0], [(0.35, (0.01, 0.02, 0.01)), (0.6, (0.03, 0.052, 0.022))])
white = ramp(tex(0.01, 6).outputs[0], [(0.3, (0.74, 0.79, 0.86)), (0.6, (0.9, 0.92, 0.94))])
mask = N.new('ShaderNodeAttribute')
mask.attribute_name = 'mask'
sep = N.new('ShaderNodeSeparateXYZ')
L.new(mask.outputs['Vector'], sep.inputs[0])
edge = tex(0.03, 7, 0.7).outputs[0]

def soft(v):
    ad = N.new('ShaderNodeMath')
    ad.operation = 'ADD'
    L.new(v, ad.inputs[0])
    L.new(edge, ad.inputs[1])
    r = N.new('ShaderNodeMapRange')
    r.inputs[1].default_value = 0.92
    r.inputs[2].default_value = 1.04
    L.new(ad.outputs[0], r.inputs[0])
    return r.outputs[0]
c = mix(soft(sep.outputs[2]), rock, turf)
c = mix(soft(sep.outputs[1]), c, wood)
c = mix(soft(sep.outputs[0]), c, white)
L.new(c, b.inputs['Base Color'])
bump = N.new('ShaderNodeBump')
bump.inputs['Strength'].default_value = 0.75
bump.inputs['Distance'].default_value = 9
L.new(tex(0.022, 10, 0.7, (1, 1, 3)).outputs[0], bump.inputs['Height'])
L.new(bump.outputs[0], b.inputs['Normal'])
hazed(m, b)
me.materials.append(m)

# Conifers near the view point: six sizes, one instance for each point.
tm = bpy.data.materials.new('Tree')
tm.use_nodes = True
tb = tm.node_tree.nodes['Principled BSDF']
tb.inputs['Roughness'].default_value = 0.95
oi = tm.node_tree.nodes.new('ShaderNodeObjectInfo')
r = tm.node_tree.nodes.new('ShaderNodeValToRGB')
tm.node_tree.links.new(oi.outputs['Random'], r.inputs[0])
r.color_ramp.elements[0].color = (0.012, 0.026, 0.012, 1)
r.color_ramp.elements[1].color = (0.045, 0.07, 0.026, 1)
tm.node_tree.links.new(r.outputs[0], tb.inputs['Base Color'])
hazed(tm, tb)
dist = np.hypot(px, py)
p = forest * np.clip(260 / np.maximum(dist, 260), 0, 1) ** 0.55 * (dist < 7000) * (dist > 700) * 0.9
cand = np.argwhere(rng.random(p.shape) < p)
for s in range(6):
    pts = np.concatenate([cand[s::6]] * 2).astype(np.float32)
    pts += rng.random(pts.shape) - 0.5
    jj = np.clip(pts[:, 0], 0, n - 1.01)
    ii = np.clip(pts[:, 1], 0, n - 1.01)
    j0, i0 = (jj.astype(int), ii.astype(int))
    fj, fi = (jj - j0, ii - i0)
    z = (ground[j0, i0] * (1 - fj) + ground[j0 + 1, i0] * fj) * (1 - fi) + (ground[j0, i0 + 1] * (1 - fj) + ground[j0 + 1, i0 + 1] * fj) * fi
    pm = bpy.data.meshes.new('P%d' % s)
    pc = np.stack([(pts[:, 1] - vx) * CELL, (vy - pts[:, 0]) * CELL, z - eye - 1], -1).astype(np.float32)
    pm.vertices.add(len(pc))
    pm.vertices.foreach_set('co', pc.ravel())
    pm.update()
    po = bpy.data.objects.new('P%d' % s, pm)
    S.collection.objects.link(po)
    po.instance_type = 'VERTS'
    vs, fs = ([], [])
    h = 12 + 3.6 * s
    for k in range(7):
        z0, rad = (h * (0.08 + 0.125 * k), h * 0.17 * (1 - k / 7.6))
        c0 = len(vs)
        vs.append((0, 0, z0 + h * 0.21))
        m0 = 9
        for w in range(m0):
            t = 6.283 * (w + 0.5 * k) / m0
            e = rad * (0.78 + 0.45 * rng.random())
            vs.append((e * cos(t), e * sin(t), z0 - 0.05 * h * rng.random()))
        fs += [(c0, c0 + 1 + w, c0 + 1 + (w + 1) % m0) for w in range(m0)]
    cm = bpy.data.meshes.new('T%d' % s)
    cm.from_pydata(vs, [], fs)
    cm.materials.append(tm)
    t = bpy.data.objects.new('T%d' % s, cm)
    S.collection.objects.link(t)
    t.parent = po

# Fog that lies in the valleys.
fog = bpy.data.materials.new('Fog')
fog.use_nodes = True
T = fog.node_tree
T.nodes.remove(T.nodes['Principled BSDF'])
vol = T.nodes.new('ShaderNodeVolumePrincipled')
vol.inputs['Color'].default_value = (0.8, 0.9, 1, 1)
vol.inputs['Anisotropy'].default_value = 0.25
g = T.nodes.new('ShaderNodeNewGeometry')
ns = T.nodes.new('ShaderNodeTexNoise')
ns.inputs['Scale'].default_value = 0.00125
ns.inputs['Detail'].default_value = 5
ns.inputs['Roughness'].default_value = 0.58
mp = T.nodes.new('ShaderNodeMapping')
mp.inputs['Scale'].default_value = (1, 1, 2.6)
T.links.new(g.outputs['Position'], mp.inputs[0])
T.links.new(mp.outputs[0], ns.inputs['Vector'])
sz = T.nodes.new('ShaderNodeSeparateXYZ')
T.links.new(g.outputs['Position'], sz.inputs[0])
top, low = (base - 150 - eye, base - 560 - eye)
hr = T.nodes.new('ShaderNodeMapRange')
hr.inputs[1].default_value = low
hr.inputs[2].default_value = top
hr.inputs[3].default_value = 0.5
hr.inputs[4].default_value = -0.05
T.links.new(sz.outputs[2], hr.inputs[0])
ad = T.nodes.new('ShaderNodeMath')
ad.operation = 'ADD'
T.links.new(ns.outputs[0], ad.inputs[0])
T.links.new(hr.outputs[0], ad.inputs[1])
de = T.nodes.new('ShaderNodeMapRange')
de.inputs[1].default_value = 0.6
de.inputs[2].default_value = 0.82
de.inputs[4].default_value = 0.0062
T.links.new(ad.outputs[0], de.inputs[0])
T.links.new(de.outputs[0], vol.inputs['Density'])
T.links.new(vol.outputs[0], T.nodes['Material Output'].inputs['Volume'])
bpy.ops.mesh.primitive_cube_add(size=1)
cube = bpy.context.object
cube.scale = (17000, 17000, top - low + 500)
cube.location = (0, 0, (top + low) / 2 - 200)
cube.data.materials.append(fog)

# The sun of the game stands left of and behind the arrival view. Forward is -Z in the game.

def turned(x, y, z):
    h = radians(heading)
    f = (sin(h), cos(h))
    r = (cos(h), -sin(h))
    return (r[0] * x - f[0] * z, r[1] * x - f[1] * z, y)
from mathutils import Vector
sun = bpy.data.lights.new('Sun', 'SUN')
sun.energy = 10.5
sun.color = (1, 0.76, 0.5)
sun.angle = 0.009
so = bpy.data.objects.new('Sun', sun)
S.collection.objects.link(so)
so.rotation_euler = Vector(turned(-0.84, 0.39, 0.37)).to_track_quat('Z', 'Y').to_euler()
S.world = bpy.data.worlds.new('W')
S.world.use_nodes = True
S.world.node_tree.nodes['Background'].inputs[0].default_value = (0.3, 0.47, 0.86, 1)
S.world.node_tree.nodes['Background'].inputs[1].default_value = 0.58
cam = bpy.data.cameras.new('C')
cam.type = 'PANO'
cam.panorama_type = 'EQUIRECTANGULAR'
cam.clip_end = 60000
cam.clip_start = 1
cam.latitude_min, cam.latitude_max = (radians(-40), radians(20))
co_ = bpy.data.objects.new('C', cam)
S.collection.objects.link(co_)
co_.rotation_euler = (radians(90), 0, -radians(heading))
S.camera = co_
S.render.engine = 'CYCLES'
C = S.cycles
C.samples = samples
C.use_denoising = True
C.volume_step_rate = 4
C.max_bounces = 4
C.volume_bounces = 1
C.transparent_max_bounces = 16
pr = bpy.context.preferences.addons['cycles'].preferences
try:
    pr.compute_device_type = 'OPTIX'
    pr.get_devices()
    for d in pr.devices:
        d.use = d.type == 'OPTIX'
    C.device = 'GPU' if any((d.use for d in pr.devices)) else 'CPU'
except TypeError:
    C.device = 'CPU'
S.render.resolution_x, S.render.resolution_y, S.render.resolution_percentage = (width, width // 6, 100)
S.render.film_transparent = True
S.view_settings.view_transform = 'Standard'
S.render.image_settings.file_format = 'OPEN_EXR'
S.render.image_settings.color_mode = 'RGBA'
S.render.filepath = out[:-4] + '.exr'
bpy.ops.render.render(write_still=True)
im = bpy.data.images.load(S.render.filepath)
w, h = im.size
p = np.empty(w * h * 4, np.float32)
im.pixels.foreach_get(p)
np.save(out, p.reshape(h, w, 4)[::-1].astype(np.float16))
