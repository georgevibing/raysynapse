# SPDX-License-Identifier: MIT
"""Meridian's caretaker robot, for Blender 5.1. blender -b --factory-startup -P keeper.py -- GAME_FOLDER

Writes models/keeper.glb: one skinned robot, 1.6 m tall, that looks along +Z. Its wheels, arms, head and antenna
have joints of their own. The broom and the cloth are separate materials, so each copy can show its own tool.
The paint maps are drawn here from distance fields, so seams, vents and wear follow the shape exactly."""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import *
import numpy as np
from mathutils import Quaternion, Vector, Matrix

game = os.path.join(sys.argv[sys.argv.index('--') + 1], 'models')
os.makedirs(game, exist_ok=True)
clear()
V = Vector
WHEEL, AXLE = .213, .295
JOINTS = {'Keeper': (None, (0, 0, 0)), 'Torso': ('Keeper', (0, WHEEL, 0)), 'HeadJoint': ('Torso', (0, .945, 0)),
          'Antenna': ('HeadJoint', (0, 1.375, 0)), 'Tool': ('Keeper', (0, .80, .36))}
SHOULDER, ELBOW, HAND = (.262, .815, 0), (.392, .632, .012), (.430, .438, .030)
for side, s in (('L', 1), ('R', -1)):
    JOINTS[f'Wheel{side}'] = ('Keeper', (s * AXLE, WHEEL, 0))
    JOINTS[f'Arm{side}'] = ('Torso', (s * SHOULDER[0], *SHOULDER[1:]))
    JOINTS[f'Elbow{side}'] = (f'Arm{side}', (s * ELBOW[0], *ELBOW[1:]))
    JOINTS[f'Hand{side}'] = (f'Elbow{side}', (s * HAND[0], *HAND[1:]))
    JOINTS[f'Fingers{side}'] = (f'Hand{side}', (s * (HAND[0] + .004), HAND[1] - .048, HAND[2] + .004))


# ---- Shapes: an egg for the body and a soft box for the head --------------------------------------------
def egg(y):
    low, high = (.51 - y) / .336, (y - .51) / .432
    q = max(low, high, 0)
    return .300 * max(0, 1 - q ** 2.25) ** .5


def even(curve, n, fine=4000):
    """n + 1 points at equal steps along a curve, and its length."""
    p = np.array([curve(i / fine) for i in range(fine + 1)])
    d = np.concatenate([[0], np.cumsum(np.hypot(*np.diff(p, axis=0).T))])
    at = np.linspace(0, d[-1], n + 1)
    return [tuple(np.interp(a, d, p[:, k]) for k in (0, 1)) for a in at], d[-1]


BODY, BODY_LONG = even(lambda t: (egg(.174 + .768 * (1 - cos(t * pi)) / 2), .174 + .768 * (1 - cos(t * pi)) / 2), 26)
A, B, C, P, CY = .3215, .210, .279, 2.7, 1.165
se = lambda t, e: (abs(t) ** (2 / e)) * (1 if t >= 0 else -1)
HEAD, HEAD_LONG = even(lambda t: (se(cos((t - .5) * pi), P), B * se(sin((t - .5) * pi), P)), 24)
ROUND, HEAD_WIDE = even(lambda t: (A * se(sin(t * tau - pi / 2), P), C * se(cos(t * tau - pi / 2), P)), 52)
BODY_WIDE = tau * .30


def head_z(x, y):
    """The front of the head at this place in the front view."""
    q = 1 - abs((y - CY) / B) ** P
    return C * max(0, max(0, q) ** 1.0 - abs(x / A) ** P) ** (1 / P)


# ---- Paint maps ------------------------------------------------------------------------------------------
N = 1024
SPLIT = {'body': (0, .5, BODY_WIDE, BODY_LONG), 'head': (.5, 1, HEAD_WIDE, HEAD_LONG)}


def noise(rng, cells, octaves=4, gain=.55):
    """Tiling value noise from 0 to 1."""
    out, amp, total = np.zeros((N, N)), 1., 0
    for o in range(octaves):
        c = min(N, cells * 2 ** o)
        g = rng.random((c, c))
        t = np.arange(N) * c / N
        i, f = t.astype(int), t % 1
        f = f * f * (3 - 2 * f)
        j = (i + 1) % c
        rows = g[:, i] * (1 - f) + g[:, j] * f
        out += amp * (rows[i] * (1 - f)[:, None] + rows[j] * f[:, None])
        total += amp
        amp *= gain
    return out / total


rng = np.random.default_rng(7)
U, W = np.meshgrid((np.arange(N) + .5) / N, (np.arange(N) + .5) / N)  # Row 0 is the bottom.
high, paint, rough = np.zeros((N, N)), np.full((N, N), .86), np.full((N, N), .30)
seam, slots = np.zeros((N, N)), np.zeros((N, N))


def panel(area, u, y, w, h, r, groove=.0022, slot=False):
    """A rounded rectangle, in metres, round a place given by turn and height along the profile."""
    v0, v1, wide, tall = SPLIT[area]
    x = ((U - u + .5) % 1 - .5) * wide
    z = (W - v0) / (v1 - v0) * tall - y
    d = np.hypot(np.maximum(np.abs(x) - w / 2 + r, 0), np.maximum(np.abs(z) - h / 2 + r, 0)) + \
        np.minimum(np.maximum(np.abs(x) - w / 2 + r, np.abs(z) - h / 2 + r), 0) - r
    inside = (W >= v0) & (W < v1)
    if slot:
        k = np.clip(.5 - d / .0016, 0, 1) * inside
        np.maximum(slots, k, out=slots)
    else:
        k = np.exp(-(d / groove) ** 2) * inside
        np.maximum(seam, k, out=seam)
    return d


def line(area, u=None, y=None, y0=0, y1=9, groove=.0020):
    v0, v1, wide, tall = SPLIT[area]
    z = (W - v0) / (v1 - v0) * tall
    d = np.abs(((U - u + .5) % 1 - .5) * wide) if u is not None else np.abs(z - y)
    k = np.exp(-(d / groove) ** 2) * ((W >= v0) & (W < v1) & (z > y0) & (z < y1))
    np.maximum(seam, k, out=seam)


along = lambda y: float(np.interp(y, [p[1] for p in BODY], np.linspace(0, BODY_LONG, len(BODY))))
up = lambda y: float(np.interp(y - CY, [p[1] for p in HEAD], np.linspace(0, HEAD_LONG, len(HEAD))))
panel('body', .25, along(.700), .285, .225, .035)
panel('body', .25, along(.300), .190, .115, .030)
panel('body', .75, along(.690), .235, .245, .032)
panel('body', .75, along(.300), .170, .110, .030)
for k in range(3):
    panel('body', .25, along(.765) - .017 * k, .058, .0075, .0037, slot=True)
    panel('body', .75, along(.645) - .019 * k, .064, .0080, .0040, slot=True)
for u in (0, .5):
    line('body', u=u)
line('body', u=.25, y0=along(.815))
line('body', u=.25, y0=along(.36), y1=along(.585))
line('body', y=along(.395))
for u in (0, .5):
    panel('head', u, up(1.165), .185, .130, .026, .0032)
    for k in range(3):
        panel('head', u, up(1.183) - .0185 * k, .078, .0085, .0042, slot=True)
hatch = panel('head', .75, up(1.165), .262, .235, .034, .0040)  # The back is what a player sees most.
for side in (-1, 1):
    for k in range(4):
        panel('head', .75 + side * .062 / HEAD_WIDE, up(1.128) - .0165 * k, .072, .0080, .0040, slot=True)
line('head', u=.25, y0=up(1.33))
line('head', u=.75, y0=up(1.285))
fine, cloud, big = noise(rng, 64, 4), noise(rng, 12, 5), noise(rng, 5, 4)
near = np.maximum(0, seam + 0)
for _ in range(3):  # Widen the seams into a band where hands and tools wear the paint.
    near = np.maximum(near, .82 * np.maximum.reduce([np.roll(near, k, a) for k in (-3, 3) for a in (0, 1)]))
head = W >= .5
chips = np.clip((noise(rng, 150, 3) * .72 + cloud * .28 + near * .20 - .845 - .06 * head) * 22, 0, 1)
marks = np.zeros((N, N))
for _ in range(110):  # Short scratches.
    x, y, a, l = rng.random() * N, rng.random() * N, rng.normal(0, .5) + (rng.random() < .35) * pi / 2, rng.uniform(8, 46)
    t = np.arange(0, l, .5)
    marks[(y + t * sin(a) + rng.normal(0, .1)).astype(int) % N, (x + t * cos(a)).astype(int) % N] = rng.uniform(.25, .9)
low = np.where(W < .5, np.clip(1 - (W * 2 * BODY_LONG) / .22, 0, 1), np.clip(1 - ((W - .5) * 2 * HEAD_LONG) / .10, 0, 1) * .5)
dirt = np.clip(low * (.35 + .8 * cloud) + near * .30 * (.4 + cloud), 0, 1) * np.where(head, .5, 1)
paint = .84 + .10 * (big - .5) + .05 * (fine - .5)
paint = paint * (1 - .42 * dirt) + marks * .10
plate = np.clip(.5 - hatch / .003, 0, 1) * head
paint = paint * (1 - .07 * plate)
paint = paint * (1 - .60 * chips) * (1 - .72 * seam) * (1 - .93 * slots)
rough = np.where(head, .22, .27) + .20 * (cloud - .35) + .34 * dirt + .30 * chips + .14 * marks + .25 * seam
high = -seam * .0011 - slots * .0030 - chips * .00016 - marks * .00004 + (fine - .5) * .00005 + (big - .5) * .0006 + plate * .0009


def image(name, rgb, data):
    n = len(rgb)
    im = bpy.data.images.new(name, n, n, alpha=False)
    if data:
        im.colorspace_settings.name = 'Non-Color'
    px = np.ones((n, n, 4), np.float32)
    px[..., :3] = np.clip(rgb, 0, 1)
    im.pixels.foreach_set(px.ravel())
    im.pack()
    return im


px = (BODY_WIDE / N, BODY_LONG / (N / 2))
gx = (np.roll(high, -1, 1) - np.roll(high, 1, 1)) / (2 * px[0])
gy = (np.roll(high, -1, 0) - np.roll(high, 1, 0)) / (2 * px[1])
nz = 1 / np.sqrt(1 + gx ** 2 + gy ** 2)
srgb = np.where(paint <= .0031308, paint * 12.92, 1.055 * np.maximum(paint, 1e-6) ** (1 / 2.4) - .055)
MAPS = {'colour': image('keeper-colour', np.repeat(srgb[..., None], 3, 2), False),
        'orm': image('keeper-orm', np.stack([(1 - .55 * seam) * (1 - .7 * slots), rough, np.zeros((N, N))], 2).reshape(N // 2, 2, N // 2, 2, 3).mean((1, 3)), True),
        'normal': image('keeper-normal', np.stack([.5 - gx * nz / 2, .5 - gy * nz / 2, .5 + nz / 2], 2), True)}


def painted(name, colour):
    m = material(name, colour, 1, 0)
    t, b = m.node_tree, m.node_tree.nodes['Principled BSDF']
    tex = {k: t.nodes.new('ShaderNodeTexImage') for k in MAPS}
    for k, node in tex.items():
        node.image = MAPS[k]
    mix = t.nodes.new('ShaderNodeMix')
    mix.data_type, mix.blend_type = 'RGBA', 'MULTIPLY'
    mix.inputs['Factor'].default_value = 1
    mix.inputs[7].default_value = (*colour, 1)
    t.links.new(tex['colour'].outputs['Color'], mix.inputs[6])
    t.links.new(mix.outputs[2], b.inputs['Base Color'])
    split = t.nodes.new('ShaderNodeSeparateColor')
    t.links.new(tex['orm'].outputs['Color'], split.inputs[0])
    t.links.new(split.outputs['Green'], b.inputs['Roughness'])
    normal = t.nodes.new('ShaderNodeNormalMap')
    t.links.new(tex['normal'].outputs['Color'], normal.inputs['Color'])
    t.links.new(normal.outputs['Normal'], b.inputs['Normal'])
    return m


PAINT, CREAM, BRASS, BLACK, VISOR, GLOW = 'Enamel', 'Shell', 'Brass', 'Rubber', 'Visor', 'Glow'
WOOD, STRAW, CLOTH, CAP = 'Handle', 'Bristle', 'Cloth', 'Ferrule'
M = {PAINT: painted(PAINT, (.93, .235, .022)), CREAM: painted(CREAM, (.88, .79, .65)),
     BRASS: material(BRASS, (.80, .50, .185), .85, 1, maps='brass'),
     BLACK: material(BLACK, (.026, .025, .025), .72), VISOR: material(VISOR, (.004, .005, .007), .07),
     GLOW: material(GLOW, (.05, .55, .65), .3, 0, glow=(.30, 2.6, 3.4)),
     CAP: material(CAP, (.62, .37, .13), .36, 1),
     WOOD: material(WOOD, (.23, .105, .038), .55), STRAW: material(STRAW, (.42, .25, .085), .9),
     CLOTH: material(CLOTH, (.62, .10, .035), .95, double=True)}
TILE = {BRASS: .35}

# ---- Body ------------------------------------------------------------------------------------------------
p = Part('Robot', 5)
spans = []


def joint(name):
    spans.append((len(p.v), name))


def shell(m, points, uv, nu, nv, tint=(1, 1, 1)):
    """A closed surface. The last column shares the points of the first, so its normals have no seam."""
    vs = [points(i, j) for j in range(nv + 1) for i in range(nu)]
    fs, uvs = [], []
    for j in range(nv):
        for i in range(nu):
            k = (i + 1) % nu
            f = [j * nu + i, j * nu + k, (j + 1) * nu + k, (j + 1) * nu + i]
            t = [uv(i, j), uv(i + 1, j), uv(i + 1, j + 1), uv(i, j + 1)]
            if j == 0:
                f, t = [f[0], f[2], f[3]], [t[0], t[2], t[3]]
            elif j == nv - 1:
                f, t = [f[0], f[1], f[3]], [t[0], t[1], t[3]]
            fs.append(f)
            uvs.append(t)
    p.add(m, vs, fs, uvs, tint)


joint('Torso')
nu, nv = 44, 26
turn = lambda i: tau * i / nu - pi / 2
shell(PAINT, lambda i, j: (max(BODY[j][0], .0004) * sin(turn(i)), BODY[j][1], max(BODY[j][0], .0004) * cos(turn(i))),
      lambda i, j: (i / nu, .5 * min(.995, max(.005, j / nv))), nu, nv)


def on_body(x, y, out=0.):
    """A place on the front of the body, and its normal."""
    f = lambda x, y: V((x, y, sqrt(max(0, egg(y) ** 2 - x * x))))
    e = .002
    n = (f(x + e, y) - f(x - e, y)).cross(f(x, y + e) - f(x, y - e)).normalized()
    return f(x, y) + n * out, n


def bolt(q, n, r=.0075, flip=False):
    if flip:
        q, n = (-q[0], q[1], -q[2]), (-n[0], n[1], -n[2])
    p.rivet(BRASS, tuple(q), tuple(n), r, 8, .5)


for x, y, back in [(s * .118, y, False) for s in (-1, 1) for y in (.610, .790)] + [(s * .072, y, False) for s in (-1, 1) for y in (.262, .338)] + \
        [(s * .096, y, True) for s in (-1, 1) for y in (.590, .790)] + [(s * .062, y, True) for s in (-1, 1) for y in (.265, .335)]:
    bolt(*on_body(x, y), flip=back)
belt = [(.004, -.040), (.015, -.034), (.019, -.012), (.019, .012), (.015, .034), (.004, .040)]
for j, (o, h) in enumerate(belt):
    belt[j] = (o, h + .505)
vs = [((egg(h) + o) * sin(tau * i / 56), h, (egg(h) + o) * cos(tau * i / 56)) for o, h in belt for i in range(56)]
fs, uvs = [], []
for j in range(len(belt) - 1):
    for i in range(56):
        a, b = j * 56 + i, j * 56 + (i + 1) % 56
        fs.append([a, b, b + 56, a + 56])
        uvs.append([(i / 56, .515 + .009 * j), ((i + 1) / 56, .515 + .009 * j), ((i + 1) / 56, .524 + .009 * j), (i / 56, .524 + .009 * j)])
p.add(CREAM, vs, fs, uvs)
for k in range(8):
    t = tau * (k + .5) / 8
    p.rivet(BRASS, (.3185 * sin(t), .505, .3185 * cos(t)), (sin(t), 0, cos(t)), .0135, 10, .5)
p.lathe(BRASS, (0, 0, 0), rounded([(.118, .885), (.156, .888), (.156, .942), (.140, .950), (.09, .952)], .007), 40)
for k in range(8):
    t = tau * k / 8
    p.rivet(BRASS, (.155 * sin(t), .915, .155 * cos(t)), (sin(t), 0, cos(t)), .008, 8)
# Latch and status light on the back.
q, n = on_body(0, .815)
p.box(BRASS, (0, .802, -q.z - .006), (.036, .040, .016), .005)
p.box(BRASS, (0, .786, -q.z - .015), (.026, .016, .012), .004)
q, n = on_body(0, .862)
tilt = atan2(n.y, n.z)
flat = lambda c, d: (c[0], q.y + (c[1] - q.y) * cos(d) - (c[2] + q.z) * sin(d), -q.z + (c[2] + q.z) * cos(d) + (c[1] - q.y) * sin(d))
p.box(BRASS, (0, q.y, -q.z), (.078, .026, .010), .004, warp=lambda c: flat(c, tilt))
p.box(GLOW, (0, q.y, -q.z - .004), (.062, .013, .010), .004, warp=lambda c: flat(c, tilt))
p.lathe(BLACK, (0, WHEEL, 0), [(.030, -.235), (.030, .235)], 14, axis='x')
for s in (-1, 1):
    p.ring(BRASS, (s * .165, WHEEL, 0), .038, rect(.026, .030, .006), 20, axis='x')

# ---- Wheels ----------------------------------------------------------------------------------------------
for side, s in (('L', 1), ('R', -1)):
    joint(f'Wheel{side}')
    at = (s * AXLE, WHEEL, 0)
    tyre = [(.150, -.052), (.163, -.063), (.185, -.066), (.198, -.058), (.2025, -.034), (.2035, 0),
            (.2025, .034), (.198, .058), (.185, .066), (.163, .063), (.150, .052), (.150, -.052)]
    p.lathe(BLACK, at, tyre, 40, axis='x')
    for k in range(20):  # Staggered blocks that wrap over the shoulder.
        for row in (-1, 1):
            t = tau * (k + (.5 if row > 0 else 0)) / 20

            def bend(q, t=t, row=row):
                r = .196 + q[1] + .0095 - max(0, abs(q[0]) - .030) * .42
                a = t + q[2] / .205
                return (at[0] + q[0], at[1] + r * cos(a), at[2] + r * sin(a))
            p.box(BLACK, (row * .032, 0, 0), (.055, .015, .044), .0035, warp=bend, skip='-y')
    p.ring(BRASS, at, .143, [(.008, -.050), (.008, .050), (-.004, .054), (-.010, .046), (-.006, .030), (-.006, -.030), (-.010, -.046), (-.004, -.054)], 36, axis='x', tile=.35)
    for k in range(12):
        t = tau * k / 12
        rot = lambda q, t=t: (at[0] + q[0], at[1] + q[1] * cos(t) - q[2] * sin(t), at[2] + q[1] * sin(t) + q[2] * cos(t))
        p.box(BRASS, (s * .012, .088, 0), (.018, .104, .014), .005, warp=rot, skip='+y-y')
    p.lathe(BRASS, at, [(r, s * h) if s > 0 else (r, -h) for r, h in ([(0, -.040), (.036, -.040), (.046, -.030), (.046, .030), (.038, .040), (.034, .052), (.020, .060), (0, .062)])][::1 if s > 0 else -1], 20, axis='x', tile=.2)
    for k in range(6):
        t = tau * k / 6
        p.rivet(BRASS, (at[0] + s * .031, at[1] + .040 * cos(t), at[2] + .040 * sin(t)), (s, 0, 0), .0055, 6)

# ---- Head ------------------------------------------------------------------------------------------------
joint('HeadJoint')
p.lathe(BLACK, (0, 0, 0), [(.085, .935), (.092, .945), (.085, .955), (.092, .965), (.085, .985)], 24)
nu, nv = 52, 24
shell(CREAM, lambda i, j: (max(HEAD[j][0], .001) * ROUND[i % nu][0], CY + HEAD[j][1], max(HEAD[j][0], .001) * ROUND[i % nu][1]),
      lambda i, j: (i / nu, .5 + .5 * min(.995, max(.005, j / nv))), nu, nv)
VW, VH, VY = .232, .124, 1.170


def visor(rho, t, lift):
    x, y = rho * VW * se(cos(t), 2.9), VY + rho * VH * se(sin(t), 2.9)
    return (x, y, head_z(x, y) + lift)


vs, fs, uvs = [visor(0, 0, .009)], [], []
for j in range(1, 6):
    for i in range(40):
        vs.append(visor(j / 5, tau * i / 40, (.009, .009, .009, .008, .006, .001)[j]))
for i in range(40):
    k = (i + 1) % 40
    fs.append([0, 1 + i, 1 + k])
    for j in range(4):
        a = 1 + j * 40
        fs.append([a + i, a + 40 + i, a + 40 + k, a + k])
p.add(VISOR, vs, fs, [[(0, 0)] * len(f) for f in fs])
rim = [V(visor(1.012, tau * i / 48, .002)) for i in range(48)]
vs, fs = [], []
for i, c in enumerate(rim):
    d = (rim[(i + 1) % 48] - rim[i - 1]).normalized()
    out = V((c.x / A ** 2, (c.y - CY) / B ** 2 * .5, c.z / C ** 2)).normalized()
    out = (out - d * out.dot(d)).normalized()
    side = d.cross(out)
    vs += [tuple(c + out * (.0085 * cos(tau * k / 8)) + side * (.0085 * sin(tau * k / 8))) for k in range(8)]
fs = [[i * 8 + k, i * 8 + (k + 1) % 8, (i + 1) % 48 * 8 + (k + 1) % 8, (i + 1) % 48 * 8 + k] for i in range(48) for k in range(8)]
p.add(BRASS, vs, fs, [[(.03 * (f // 8), .006 * (f % 8)) for f in face] for face in fs])
for s in (-1, 1):  # Eyes.
    vs, fs = [(s * .098, 1.166, head_z(.098, 1.166) + .0125)], []
    for j, r in enumerate((.6, 1)):
        for i in range(20):
            x, y = s * .098 + r * .0245 * cos(tau * i / 20), 1.166 + r * .043 * sin(tau * i / 20)
            vs.append((x, y, head_z(x, y) + (.0122, .0095)[j]))
    for i in range(20):
        k = (i + 1) % 20
        fs += [[0, 1 + i, 1 + k], [1 + i, 21 + i, 21 + k, 1 + k]]
    p.add(GLOW, vs, fs, [[(0, 0)] * len(f) for f in fs])
    side = lambda y, z: s * A * max(0, 1 - abs((y - CY) / B) ** P - abs(z / C) ** P) ** (1 / P)
    for y in (1.118, 1.212):
        for z in (-.076, .076):
            p.rivet(BRASS, (side(y, z), y, z), (s, 0, 0), .0075, 8, .5)
for x in (-.110, .110):
    for y in (1.068, 1.262):
        p.rivet(BRASS, (x, y, -head_z(x, y)), (0, (y - CY) * 1.5, -1), .0120, 10, .5)
joint('Antenna')
p.lathe(BRASS, (0, 0, 0), rounded([(.040, 1.366), (.040, 1.384), (.026, 1.392), (.012, 1.398), (0, 1.398)], .004), 20)
p.tube(BLACK, [(0, 1.39, 0), (0, 1.475, 0), (0, 1.54, 0)], [.0085, .0075, .0065], 8, cap=False)
p.lathe(GLOW, (0, 1.562, 0), [(.036 * cos(k * pi / 14), .036 * sin(k * pi / 14)) for k in range(-7, 8)], 20)

# ---- Arms ------------------------------------------------------------------------------------------------
blend = []


def limb(a, b):
    """Local (x, down the limb, z) to world, from a towards b."""
    d = (V(b) - V(a)).normalized()
    z = V((0, 0, 1))
    x = (z * -1).cross(d).normalized() * -1
    z = x.cross(d * -1).normalized()
    return lambda q: tuple(V(a) + x * q[0] - d * q[1] + z * q[2])


for side, s in (('L', 1), ('R', -1)):
    at = {k: V(JOINTS[k + side][1]) for k in ('Arm', 'Elbow', 'Hand')}
    upper, fore = limb(at['Arm'], at['Elbow']), limb(at['Elbow'], at['Hand'])

    def orange(profile, frame, n=22):
        first = len(p.uv)
        p.lathe(PAINT, (0, 0, 0), profile, n, warp=frame)
        long = [0]
        for (r0, h0), (r1, h1) in zip(profile, profile[1:]):
            long.append(long[-1] + hypot(r1 - r0, h1 - h0))
        for f in range(first, len(p.uv)):
            j, i = divmod(f - first, n)
            uv = lambda i, j: (.385 + .20 * i / n, .27 + long[j] * .62)
            quad = [uv(i, j), uv(i + 1, j), uv(i + 1, j + 1), uv(i, j + 1)]
            if len(p.uv[f]) == 3:
                quad = [quad[0], quad[2], quad[3]] if profile[j][0] < 1e-6 else [quad[0], quad[1], quad[3]]
            p.uv[f] = quad
    joint('Torso')
    c = at['Arm']
    ball = [(.040 * cos(k * pi / 10), .040 * sin(k * pi / 10)) for k in range(-5, 6)]
    p.lathe(BLACK, (c.x - s * .030, c.y, c.z), ball, 14)
    joint(f'Arm{side}')
    orange(rounded([(0, -.126), (.047, -.126), (.0535, -.119), (.060, -.05), (.0605, .015), (.050, .043), (.030, .058), (0, .062)], .012), upper)
    p.lathe(BRASS, (0, 0, 0), [(.0535, -.124), (.057, -.120), (.057, -.112), (.0545, -.108)], 22, warp=upper, tile=.2)
    q = c + V((s * .046, .012, 0))
    p.lathe(BRASS, (q.x, q.y, q.z), [(r, s * h) for r, h in ([(.032, -.010), (.034, .012), (.028, .020), (.012, .025), (0, .026)] if s > 0 else [(0, .026), (.012, .025), (.028, .020), (.034, .012), (.032, -.010)])], 18, axis='x')
    # Bellows that bend with the elbow.
    first, reach = len(p.v), (at['Elbow'] - at['Arm']).length
    p.lathe(BLACK, (0, 0, 0), [((.034 if k % 2 else .0425), -.258 + .0128 * k) for k in range(12)], 16, warp=upper)
    blend.append((first, len(p.v), f'Arm{side}', f'Elbow{side}', V(at['Arm']), (at['Elbow'] - at['Arm']).normalized(), reach))
    joint(f'Elbow{side}')
    orange(rounded([(0, -.166), (.036, -.166), (.0425, -.160), (.0495, -.09), (.0495, -.048), (.042, -.036), (0, -.034)], .008), fore)
    p.lathe(BRASS, (0, 0, 0), [(.0425, -.164), (.046, -.160), (.0465, -.152), (.044, -.148)], 22, warp=fore, tile=.2)
    for k in range(3):
        t = tau * k / 3 + .6
        p.rivet(BRASS, fore((.049 * sin(t), -.060, .049 * cos(t))), tuple(V(fore((sin(t), -.06, cos(t)))) - V(fore((0, -.06, 0)))), .0055, 6)
    joint(f'Hand{side}')
    hand = limb(at['Hand'], at['Hand'] + (at['Hand'] - at['Elbow']))
    p.lathe(BLACK, (0, 0, 0), [(.027, .040), (.030, .020), (.027, .008)][::-1], 14, warp=hand)
    p.box(BRASS, (0, -.022, 0), (.040, .056, .066), .013, warp=hand)
    p.tube(BRASS, [hand((-s * .010, -.010, .030)), hand((-s * .022, -.030, .050)), hand((-s * .030, -.058, .052))], [.0125, .0115, .0095], 8)
    joint(f'Fingers{side}')
    for z in (-.022, 0, .022):
        p.tube(BRASS, [hand((0, -.046, z)), hand((s * .004, -.074, z * 1.08)), hand((-s * .006, -.096, z * 1.1)), hand((-s * .020, -.108, z * 1.1))],
               [.0118, .0110, .0100, .0085], 8)
        p.ring(BLACK, hand((s * .003, -.070, z * 1.07)), .0105, rect(.004, .005, .001), 8)

# ---- Tools -----------------------------------------------------------------------------------------------
joint('Tool')
grip = V(JOINTS['Tool'][1])
at = lambda x, y, z: (grip.x + x, grip.y + y, grip.z + z)
p.tube(WOOD, [at(0, -.70, 0), at(0, -.1, 0), at(0, .26, 0)], [.0135, .0145, .0125], 10)
p.lathe(CAP, at(0, .26, 0), rounded([(.0135, -.03), (.0165, -.03), (.0165, .006), (0, .012)], .003), 12)
p.lathe(CAP, at(0, -.70, 0), rounded([(.026, -.02), (.026, .01), (.016, .05), (.0135, .08)], .005), 14)
p.box(WOOD, at(0, -.725, 0), (.34, .034, .060), .010)
p.box(CAP, at(0, -.722, .0305), (.30, .010, .004), .0015)
for i in range(19):
    x = -.153 + .017 * i
    lean = p.rng.uniform(-.008, .008)
    p.box(STRAW, at(x, -.770, 0), (.0145, .066, .050), .003, tint=p.shade(.35, .05),
          warp=lambda q, x=x, lean=lean: (q[0] + ((q[0] - grip.x) * .10 + lean) * (grip.y - .737 - q[1]) / .066, q[1], grip.z + (q[2] - grip.z) * (1 + .35 * (grip.y - .737 - q[1]) / .066)), skip='+y')
joint('HandR')
a = V(JOINTS['HandR'][1])
fold = lambda u, v: (a.x + (u - .5) * .15 * (1 - .25 * v) + .012 * sin(9 * v + 5 * u), a.y - .074 - v * .13 + .010 * sin(8 * u), a.z + .026 + .020 * sin(u * 15 + v * 3) * (.3 + v) + .02 * v)
p.sheet(CLOTH, fold, 10, 6)

# ---- Mesh, skin ------------------------------------------------------------------------------------------
ob = p.finish(M, TILE, crease=50, weighted=True)
occlude([ob], .20, 48, .42)
arm = bpy.data.armatures.new('Rig')
rig = bpy.data.objects.new('Rig', arm)
bpy.context.scene.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode='EDIT')
for name, (parent, at_) in JOINTS.items():
    b = arm.edit_bones.new(name)
    b.head = pos(at_)
    b.tail = V(b.head) + V((0, .06, 0))  # Every joint rests with the axes of the game.
    b.roll = 0
    if parent:
        b.parent = arm.edit_bones[parent]
bpy.ops.object.mode_set(mode='OBJECT')
groups = {n: ob.vertex_groups.new(name=n) for n in JOINTS}
spans.append((len(p.v), None))
soft = [range(b[0], b[1]) for b in blend]
for (a, name), (b, _) in zip(spans, spans[1:]):
    ids = [i for i in range(a, b) if not any(i in r for r in soft)]
    if ids:
        groups[name].add(ids, 1, 'REPLACE')
for a, b, one, two, root, d, reach in blend:
    for i in range(a, b):
        w = min(1, max(0, ((V(p.v[i]) - root).dot(d) - reach + .045) / .09))
        w = w * w * (3 - 2 * w)
        groups[one].add([i], 1 - w, 'REPLACE')
        groups[two].add([i], w, 'REPLACE')
ob.parent = rig
ob.modifiers.new('Skin', 'ARMATURE').object = rig
print(f'{len(ob.data.vertices)} points, {sum(len(q.vertices) - 2 for q in ob.data.polygons)} triangles')

# ---- Motion ----------------------------------------------------------------------------------------------
FPS = 30
bpy.context.scene.render.fps = FPS
rig.animation_data_create()
turn_ = lambda x=0, y=0, z=0: Quaternion((0, 1, 0), y) @ Quaternion((1, 0, 0), x) @ Quaternion((0, 0, 1), z)
rest = {n: V(j[1]) - (V(JOINTS[j[0]][1]) if j[0] else V()) for n, j in JOINTS.items()}


def reach(pose, side, target, pole, wrist=None):
    """Bend one arm so that its hand arrives at a place given in the robot's own space."""
    torso = pose.get('Torso', (Quaternion(), V()))
    local = torso[0].inverted() @ (V(target) - V(JOINTS['Torso'][1]) - torso[1])
    a, b, root = rest['Elbow' + side], rest['Hand' + side], rest['Arm' + side]
    d = local - root
    l = min(d.length, (a.length + b.length) * .998)
    d.normalize()
    k = (a.length ** 2 + l * l - b.length ** 2) / (2 * l)
    side_ = V(pole) - d * V(pole).dot(d)
    elbow = d * k + side_.normalized() * sqrt(max(0, a.length ** 2 - k * k))
    q = a.rotation_difference(elbow)
    r = b.rotation_difference(q.inverted() @ (d * l - elbow))
    pose['Arm' + side], pose['Elbow' + side] = (q, V()), (r, V())
    if wrist is not None:
        pose['Hand' + side] = ((torso[0] @ q @ r).inverted() @ wrist, V())
    return pose


def clip(name, seconds, f):
    act = bpy.data.actions.new(name)
    rig.animation_data.action = act
    count = round(seconds * FPS)
    for k in range(count + 1):
        pose = f(k / count)
        for joint_ in JOINTS:
            q, move = pose.get(joint_, (Quaternion(), V()))
            b = rig.pose.bones[joint_]
            b.rotation_mode = 'QUATERNION'
            b.rotation_quaternion = (q.w, q.x, -q.z, q.y)
            b.location = pos(move)
            b.keyframe_insert('rotation_quaternion', frame=k)
            if joint_ in ('Keeper', 'Torso', 'Tool'):
                b.keyframe_insert('location', frame=k)
    rig.animation_data.action = None
    track = rig.animation_data.nla_tracks.new()
    track.name = name
    track.strips.new(name, 0, act)


wave = lambda t, n=1, p_=0.: sin(tau * (n * t + p_))


def idle(t):  # 6 s: it balances, breathes and looks about.
    look = .30 * (wave(t, 1) * .6 + wave(t, 2, .2) * .4)
    glance = max(0, wave(t, 1, .62)) ** 4
    pose = {'Torso': (turn_(.012 + .013 * wave(t, 3), .02 * wave(t, 1, .3), .010 * wave(t, 2, .1)), V((0, .0025 * wave(t, 2), 0))),
            'HeadJoint': (turn_(-.02 + .045 * wave(t, 2, .4) - .06 * glance, look, .05 * wave(t, 1, .15) + .09 * glance), V()),
            'Antenna': (turn_(.05 * wave(t, 6, .1), 0, .04 * wave(t, 5)), V()),
            'WheelL': (turn_(.050 * wave(t, 3, .22) + .02 * wave(t, 1)), V()),
            'WheelR': (turn_(.050 * wave(t, 3, .22) - .02 * wave(t, 1)), V())}
    for side, s in (('L', 1), ('R', -1)):
        pose['Arm' + side] = (turn_(-.06 + .045 * wave(t, 2, .1 * s), 0, s * (.05 + .018 * wave(t, 2, .3))), V())
        pose['Elbow' + side] = (turn_(-.16 + .04 * wave(t, 2, .3 + .08 * s)), V())
        pose['Fingers' + side] = (turn_(0, 0, -s * (.20 + .16 * max(0, wave(t, 1, .3 * s)))), V())
    return pose


def walk(t):  # One turn of the wheels. The body leans into the way and the arms trail.
    pose = {'Torso': (turn_(.105 + .010 * wave(t, 2), 0, .016 * wave(t)), V((0, .004 * wave(t, 2, .2), 0))),
            'HeadJoint': (turn_(-.080 - .012 * wave(t, 2, .15), .02 * wave(t, 1, .2), -.014 * wave(t, 1, .1)), V()),
            'Antenna': (turn_(-.16 + .06 * wave(t, 2, .4), 0, .03 * wave(t)), V())}
    for side, s in (('L', 1), ('R', -1)):
        pose['Wheel' + side] = (turn_(tau * t), V())
        pose['Arm' + side] = (turn_(.16 + .10 * wave(t, 1, 0 if s > 0 else .5), 0, s * .09), V())
        pose['Elbow' + side] = (turn_(-.42 + .07 * wave(t, 1, .1 if s > 0 else .6)), V())
        pose['Fingers' + side] = (turn_(0, 0, -s * .30), V())
    return pose


def spin(t):  # The wheels turn against each other. The head goes first.
    pose = {'Torso': (turn_(.03 + .008 * wave(t, 2), .05, 0), V((0, .002 * wave(t, 2), 0))),
            'HeadJoint': (turn_(-.02, .20, .03), V()), 'Antenna': (turn_(0, 0, .10 + .05 * wave(t, 2)), V()),
            'WheelL': (turn_(-tau * t), V()), 'WheelR': (turn_(tau * t), V())}
    for side, s in (('L', 1), ('R', -1)):
        pose['Arm' + side] = (turn_(-.05 - .12 * s, 0, s * .17), V())
        pose['Elbow' + side] = (turn_(-.30), V())
        pose['Fingers' + side] = (turn_(0, 0, -s * .25), V())
    return pose


def sweep(t):  # A slow stroke with the broom on the floor and a quick lifted return.
    k = t / .62 if t < .62 else 1 - (t - .62) / .38
    e = k * k * (3 - 2 * k)
    lift = sin(pi * (t - .62) / .38) ** 1.0 * .075 if t > .62 else 0
    x, z = .30 - .62 * e, .50 + .10 * sin(pi * e)
    foot, top = V((x, .035 + lift, z)), V((.09 - .15 * e, 1.02 + .3 * lift, .315))
    d = (top - foot).normalized()
    q = V((0, 1, 0)).rotation_difference(d) @ Quaternion((0, 1, 0), .35 - .7 * e)
    centre = foot + d * .768
    pose = {'Torso': (turn_(.15 + .03 * sin(pi * e), .20 - .42 * e, .05 - .10 * e), V()),
            'HeadJoint': (turn_(.16, .10 - .20 * e, -.03 + .06 * e), V()), 'Antenna': (turn_(.05 * wave(t, 2), 0, .10 * wave(t, 1, .25)), V()),
            'Tool': (q, centre - V(JOINTS['Tool'][1])),
            'WheelL': (turn_(.10 * wave(t, 1, .1)), V()), 'WheelR': (turn_(-.10 * wave(t, 1, .1)), V())}
    for side, s, h, pole in (('L', 1, .800, (1, -.5, -.6)), ('R', -1, .540, (-1, -.4, -.8))):
        g = foot + d * h
        hold = Quaternion((0, 1, 0), s * .5) @ Quaternion((1, 0, 0), -1.25)
        wrist = q @ hold
        reach(pose, side, g - wrist @ V((0, -.058, .010)), pole, wrist)
        pose['Fingers' + side] = (turn_(0, 0, -s * .55), V())
    return pose


def polish(t):  # Small circles with the cloth on a pane, a lean in and now and then a look at the work.
    c = V((-.035 + .075 * cos(tau * 3 * t), 1.055 + .060 * sin(tau * 3 * t), .395 + .010 * cos(tau * 3 * t)))
    peer = max(0, wave(t, 1, .1)) ** 2
    pose = {'Torso': (turn_(.20 + .02 * wave(t, 3), .30 + .03 * wave(t, 3, .2), .03), V()),
            'HeadJoint': (turn_(-.12 + .04 * wave(t, 3, .1), -.24 + .04 * wave(t, 3, .25), .10 * peer + .02), V((0, 0, 0))),
            'Antenna': (turn_(.05 * wave(t, 3, .5), 0, .06 * wave(t, 3, .3)), V()),
            'WheelL': (turn_(-.06 + .03 * wave(t, 3)), V()), 'WheelR': (turn_(.06 + .03 * wave(t, 3)), V())}
    reach(pose, 'R', c, (-1, -.7, -.3), Quaternion((1, 0, 0), -1.9))
    pose['FingersR'] = (turn_(0, 0, .15), V())
    pose['ArmL'] = (turn_(.30, 0, .30 + .02 * wave(t, 3)), V())
    pose['ElbowL'] = (turn_(-.55), V())
    pose['FingersL'] = (turn_(0, 0, -.35), V())
    return pose


for f, name, seconds in ((idle, 'Idle', 6), (walk, 'Walk', 1.1), (spin, 'Turn', 1.4), (sweep, 'Sweep', 2.4), (polish, 'Polish', 3.6)):
    clip(name, seconds, f)
bpy.context.scene.frame_set(0)
for b in rig.pose.bones:
    b.rotation_quaternion, b.location = (1, 0, 0, 0), (0, 0, 0)
export(os.path.join(game, 'keeper.glb'), [rig, ob], True, export_animation_mode='NLA_TRACKS', export_force_sampling=True,
       export_frame_step=1, export_optimize_animation_size=True, export_skins=True, export_def_bones=False)
