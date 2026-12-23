# SPDX-License-Identifier: MIT
"""Meridian's instrument, for Blender 5.1. blender -b --factory-startup -P orrery.py -- GAME_FOLDER

Writes models/orrery.glb in world metres. Each moving part is a node of its own, and orrery.hpp turns it round
the lens centre or its own pivot. All parts share one set of maps."""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import *
import numpy as np
from math import radians

game = os.path.join(sys.argv[sys.argv.index('--') + 1], 'models')
os.makedirs(game, exist_ok=True)
clear()
FLOOR = .42
C = (0, FLOOR + 3.0, -10)
BRASS, DARK, TEAL, GLASS, CORE, LIGHT, MARK, IRON, HAZE, CAUSTIC = 'Brass', 'Basalt', 'Enamel', 'Crystal', 'Helios', 'Phosphor', 'Marker', 'Iron', 'Haze', 'Caustic'


# ---- Pictures of light ----------------------------------------------------------------------------------
def disc(n):
    y, x = np.mgrid[0:n, 0:n]
    x, y = (x + .5) / n * 2 - 1, (y + .5) / n * 2 - 1
    return np.hypot(x, y), np.arctan2(y, x)


def step(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def lens_glow(n=256):
    """The face of a stepped lens: a bright eye, then prism rings that each fade outwards."""
    r, a = disc(n)
    eye = np.exp(-(r / .24) ** 2)
    k = (r - .30) / .088
    zone = np.where(r < .30, 1, .30 + .70 * (1 - np.mod(k, 1)) ** 1.6)
    seam = 1 - .80 * np.exp(-((np.mod(k + .5, 1) - .5) / .075) ** 2) * (r > .26)
    fall = .24 * np.exp(-(r / .52) ** 2) + .026 * (1 - step(.75, 1.0, r))
    spokes = 1 + .10 * np.cos(a * 24) * step(.3, .6, r)
    return np.repeat(np.clip(eye + fall * zone * seam * spokes, .004, 1)[..., None], 3, 2)


def haze(n=128):
    """Left half: one beam, from its source at the bottom. Right half: a round glare. Only the alpha differs."""
    y, x = np.mgrid[0:n, 0:n]
    x, y = (x + .5) / n * 2 - 1, (y + .5) / n
    beam = np.clip(np.exp(-(x / (.24 + .26 * y)) ** 2) - np.exp(-(1 / (.24 + .26 * y)) ** 2), 0, 1) * step(0, .10, y) * (1 - y) ** 1.7
    streak = 1 + .22 * np.sin(x * 23 + 1.3) * np.sin(x * 9.1)
    r, _ = disc(n)
    glare = (.62 * np.exp(-(r / .17) ** 2) + .30 * np.exp(-(r / .40) ** 1.4)) * (1 - step(.55, 1, r))
    out = np.ones((n, 2 * n, 4))
    out[:, :n, 3], out[:, n:, 3] = beam * streak, glare
    return out


def caustic(n=256):
    """What a stepped lens throws on a floor: thin bright rings that wander, cut by the crossed bands."""
    r, a = disc(n)
    light = .16 * np.exp(-(r / .55) ** 2)
    for k, at in enumerate((.12, .27, .39, .50, .60, .70, .79, .87)):
        wave = .010 * np.sin(a * (5 + 2 * k) + 1.7 * k) + .006 * np.sin(a * (13 + 3 * k) - k)
        width = .007 + .0045 * (1 + np.sin(a * (7 + k) + 2.1 * k)) + .004 * k / 8
        power = (.75 - .07 * k) * (.55 + .45 * np.sin(a * (3 + k % 4) + 1.1 * k) ** 2)
        light += power * (np.exp(-((r - at - wave) / width) ** 2) + .28 * np.exp(-np.abs(r - at - wave) / .035))
    for b in (.56, -.56):
        light *= 1 - .75 * np.exp(-(r * np.sin(a - b) / .032) ** 4)
    out = np.ones((n, n, 4))
    out[..., 3] = light * (1 - step(.72, .98, r))
    return out


def soft(name, colour, picture):
    """A see-through material that only adds a warm veil. The game sets its strength."""
    m = material(name, colour, 1)
    b = m.node_tree.nodes['Principled BSDF']
    node = m.node_tree.nodes.new('ShaderNodeTexImage')
    node.image = painted(name.lower(), picture, False)
    m.node_tree.links.new(node.outputs['Alpha'], b.inputs['Alpha'])
    m.use_backface_culling = False
    return m


M = {BRASS: material(BRASS, (.92, .62, .25), .95, 1, maps='brass'),
     DARK: material(DARK, (.030, .032, .037), .30),
     TEAL: material(TEAL, (.035, .165, .155), .36, .15),
     IRON: material(IRON, (.055, .052, .050), .45, .8),
     GLASS: material(GLASS, (.86, .97, 1.0), .04, 0, glow=(.10, .17, .19), lamp=painted('lens-glow', lens_glow())),
     HAZE: soft(HAZE, (1, .74, .42), haze()), CAUSTIC: soft(CAUSTIC, (1, .70, .36), caustic()),
     CORE: material(CORE, (1, .75, .4), .4, 0, glow=(3.2, 1.5, .50)),
     LIGHT: material(LIGHT, (.05, .5, .6), .3, 0, glow=(.10, .75, .95)),
     MARK: material(MARK, (.5, .35, .15), .4, 0, glow=(.10, .05, .012))}
TILE = {BRASS: .7}
made = []


def done(p, **more):
    made.append(p.finish(M, TILE, **more))
    return made[-1]


def around(p, r, count, size, m=DARK, front=.0, at=C, every=None):
    """Graduations cut into the face of a ring that looks along +Z."""
    for k in range(count):
        t = tau * k / count
        w, h, d = size if not every or k % every else (size[0] * 1.6, size[1] * 1.7, size[2])
        q = Part('t', 1)
        q.box(m, (0, 0, 0), (w, h, d), .001, skip='-z')
        p.add(m, [(at[0] + (r + v[1]) * cos(t) - v[0] * sin(t), at[1] + (r + v[1]) * sin(t) + v[0] * cos(t), at[2] + front + v[2]) for v in
                  [(-v[0], v[1], v[2]) for v in q.v]], q.f, q.uv)


# Base: a stepped dais, a drum with panels, and a fork that carries the outer ring in two bearings.
base = Part('Base', 2)
y = FLOOR
base.lathe(DARK, (0, y, -10), rounded([(1.78, 0), (1.78, .13), (1.62, .13), (1.62, .26), (1.46, .26), (1.46, .38), (1.02, .38)], .02, 3), 72)
for r, h in ((1.785, .115), (1.625, .245), (1.465, .365)):
    base.ring(BRASS, (0, y + h, -10), r, rect(.022, .030, .006), 72)
base.lathe(TEAL, (0, y, -10), rounded([(1.02, .36), (1.02, .42), (.88, .46), (.84, .52), (.84, .62), (.92, .66), (.92, .72), (.30, .72)], .025, 4), 64)
for r, h, w, t in ((1.03, .405, .05, .04), (.865, .495, .05, .025), (.865, .635, .05, .025), (.930, .69, .05, .05)):
    base.ring(BRASS, (0, y + h, -10), r, rect(w, t, .010), 64)
for k in range(16):
    t = tau * k / 16
    base.box(BRASS, (.852 * sin(t), y + .565, -10 + .852 * cos(t)), (.030, .115, .030), .008, turn=t, skip='-z')
for k in range(24):
    t = tau * k / 24
    base.rivet(BRASS, (.955 * sin(t), y + .69, -10 + .955 * cos(t)), (sin(t), 0, cos(t)), .013, 8)
base.lathe(TEAL, (0, y, -10), rounded([(.20, .72), (.20, .735), (.150, .75), (.150, .84), (.26, .90), (.26, .95), (0, .95)], .012), 32)
base.ring(BRASS, (0, y + .925, -10), .262, rect(.03, .03, .008), 32)
fork = 2.13
base.ring(BRASS, C, fork, rect(.13, .20, .03), 72, axis='z', arc=pi, start=pi)
base.ring(TEAL, (C[0], C[1], C[2] + .085), fork, rect(.07, .05, .012), 72, axis='z', arc=pi, start=pi)
base.ring(TEAL, (C[0], C[1], C[2] - .085), fork, rect(.07, .05, .012), 72, axis='z', arc=pi, start=pi)
for k in range(15):
    t = pi + pi * (k + .5) / 15
    base.rivet(BRASS, (fork * cos(t), C[1] + fork * sin(t), C[2] + .108), (0, 0, 1), .018, 8)
for s in (-1, 1):  # Bearing blocks with caps and bolts.
    x = s * fork
    base.lathe(BRASS, (x, C[1], C[2]), [(0, -.17), (.05, -.165), (.13, -.15), (.15, -.13), (.15, .13), (.13, .15), (.05, .165), (0, .17)], 28, axis='x')
    base.ring(TEAL, (x + s * .10, C[1], C[2]), .125, rect(.05, .05, .012), 28, axis='x')
    for k in range(6):
        t = tau * k / 6
        base.rivet(BRASS, (x + s * .148, C[1] + .095 * sin(t), C[2] + .095 * cos(t)), (s, 0, 0), .016, 8)
    base.tube(BRASS, [(s * .78, y + .70, -10), (s * 1.18, y + .98, -10), (s * 1.44, y + 1.40, -10)], [.055, .045, .040], 12)
# Console at the front of the dais, at a caretaker's height.
z = -8.46
base.box(DARK, (0, y + .10, z), (.62, .20, .34), .02, skip='-y')
base.box(TEAL, (0, y + .40, z), (.46, .46, .24), .025, skip='-y')
for s in (-1, 1):
    base.box(BRASS, (s * .225, y + .40, z + .115), (.022, .44, .022), .006)
    base.box(BRASS, (s * .13, y + .40, z + .121), (.012, .34, .010), .003)
base.rivet(BRASS, (0, y + .44, z + .120), (0, 0, 1), .055, 16, .35)
tip = lambda q: (q[0], y + .66 + (q[1] - y - .66) * cos(.42) - (q[2] - z) * sin(.42), z + (q[2] - z) * cos(.42) + (q[1] - y - .66) * sin(.42))
base.box(TEAL, (0, y + .66, z), (.60, .06, .34), .018, warp=tip)
base.box(BRASS, (0, y + .694, z), (.54, .012, .28), .005, warp=tip)
for s in (-1, 1):
    q = tip((s * .18, y + .705, z - .02))
    base.lathe(DARK, q, [(.055, 0), (.055, .010), (0, .012)], 20)
    base.ring(BRASS, (q[0], q[1] + .010, q[2]), .058, rect(.012, .016, .004), 20)
    base.rivet(LIGHT, tip((s * .18, y + .705, z + .095)), (0, 1, .4), .014, 8)
done(base)

lever = Part('Lever', 3)  # Pivots on the console. Its knob is where a caretaker's hand lands.
q = (0, FLOOR + .69, -8.46)
lever.tube(BRASS, [(-.045, q[1], q[2]), (.045, q[1], q[2])], .030, 14)
lever.tube(BRASS, [q, (0, q[1] + .10, q[2] + .035), (0, q[1] + .19, q[2] + .085)], [.017, .013, .012], 10)
lever.lathe(IRON, (0, q[1] + .205, q[2] + .095), [(.036 * cos(k * pi / 8), .036 * sin(k * pi / 8)) for k in range(-4, 5)], 16)
done(lever)


def graduated(name, r, w, d, marks, axis, bearing):
    p = Part(name, len(name))
    p.ring(BRASS, C, r, rect(w, d, .010), 96, axis='z')
    p.ring(DARK, (C[0], C[1], C[2] + d / 2 - .001), r, rect(w * .52, .006, .001), 96, axis='z')
    p.ring(DARK, (C[0], C[1], C[2] - d / 2 + .001), r, rect(w * .52, .006, .001), 96, axis='z')
    around(p, r, marks, (.005, w * .36, .004), BRASS, d / 2 + .003, every=6)
    for s in (-1, 1):  # Trunnions.
        a = (C[0] + (s * (r + w * .3) if axis == 'x' else 0), C[1] + (s * (r + w * .3) if axis == 'y' else 0), C[2])
        b = (C[0] + (s * bearing if axis == 'x' else 0), C[1] + (s * bearing if axis == 'y' else 0), C[2])
        p.tube(BRASS, [a, b], .026, 12)
        p.ring(BRASS, a, .040, rect(.026, .040, .006), 16, axis=axis)
    return done(p)


graduated('RingOuter', 1.93, .115, .085, 144, 'x', 2.08)
graduated('RingMiddle', 1.725, .095, .070, 120, 'y', 1.88)
inner = Part('RingInner', 7)
inner.ring(BRASS, C, 1.535, rect(.075, .060, .009), 88, axis='z')
band = len(inner.v)
inner.ring(BRASS, C, 1.50, rect(.022, .30, .006), 88)  # The ecliptic: a broad band across the ring.
inner.ring(DARK, C, 1.513, rect(.006, .20, .001), 88)
for k in range(48):
    t = tau * k / 48
    inner.box(BRASS, (C[0] + 1.517 * sin(t), C[1], C[2] + 1.517 * cos(t)), (.006, .15 if k % 4 else .20, .006), .001, turn=t, skip='-z')
lean = radians(23.4)  # As the ecliptic leans, so the lens stays in view through it.
inner.v[band:] = [(x, C[1] + (y - C[1]) * cos(lean) - (z - C[2]) * sin(lean), C[2] + (y - C[1]) * sin(lean) + (z - C[2]) * cos(lean)) for x, y, z in inner.v[band:]]
for s in (-1, 1):
    inner.tube(BRASS, [(s * 1.56, C[1], C[2]), (s * 1.68, C[1], C[2])], .022, 12)
done(inner)

cell = Part('Cell', 11)  # The lens in its brass cell, with the crossed bands of the target figure.
cell.ring(BRASS, C, 1.10, rounded([(-.05, -.12), (.055, -.12), (.055, .12), (-.02, .12), (-.02, .06), (-.05, .06), (-.05, -.12)], .012, 2)[:-1], 88, axis='z')
cell.ring(TEAL, C, 1.158, rect(.014, .12, .004), 88, axis='z')
for k in range(12):
    t = tau * (k + .5) / 12
    cell.box(BRASS, (C[0] + 1.055 * cos(t), C[1] + 1.055 * sin(t), C[2] + .105), (.05, .05, .034), .008)
    cell.rivet(BRASS, (C[0] + 1.062 * cos(t), C[1] + 1.062 * sin(t), C[2] + .122), (0, 0, 1), .013, 8)
for a in (.56, -.56, pi + .56, pi - .56):
    p0, p1 = .13, 1.42
    f = lambda q: (C[0] + q[0] * cos(a) - q[1] * sin(a), C[1] + q[0] * sin(a) + q[1] * cos(a), C[2] + q[2] - .20 * max(0, (q[0] - .72) / .7) ** 1.5)
    for k in range(5):
        x0, x1 = p0 + (p1 - p0) * k / 5, p0 + (p1 - p0) * (k + 1) / 5
        cell.box(BRASS, ((x0 + x1) / 2, 0, .335), (x1 - x0 + .002, .075 - .020 * k / 4, .032), .008, warp=f, skip='-x+x' if 0 < k < 4 else '-x' if k else '+x')
    cell.rivet(BRASS, f((1.36, 0, .351)), (0, 0, 1), .024, 10)
cell.lathe(BRASS, (C[0], C[1], C[2] + .31), rounded([(.0, -.03), (.16, -.03), (.17, .03), (.13, .055), (.08, .06), (.07, .10), (0, .115)], .012), 32, axis='z')
for s in (-1, 1):
    cell.tube(BRASS, [(C[0], C[1] + s * 1.14, C[2]), (C[0], C[1] + s * 1.52, C[2])], .024, 12)
# The lamp and its reflector ride behind the lens on four struts.
cell.lathe(BRASS, (0, C[1] - .20, C[2] - .70), rounded([(.03, -.04), (.10, -.02), (.12, .04), (.09, .06), (.0, .06)], .01), 20)
cell.lathe(CORE, (0, C[1], C[2] - .70), [(.13 * cos(k * pi / 14), .15 * sin(k * pi / 14)) for k in range(-7, 8)], 24)
dish = [(.62 * sin(k / 8 * 1.15), -.38 * cos(k / 8 * 1.15) + .20) for k in range(9)]
cell.lathe(BRASS, (0, C[1], C[2] - .74), dish, 40, axis='z')
cell.lathe(BRASS, (0, C[1], C[2] - .752), dish[::-1], 40, axis='z')
cell.ring(BRASS, (0, C[1], C[2] - .70), .575, rect(.03, .03, .008), 48, axis='z')
cell.tube(BRASS, [(0, C[1] - .24, C[2] - .70), (0, C[1] - .56, C[2] - .70)], .018, 10)
for k in range(4):
    t = tau * (k + .5) / 4
    cell.tube(BRASS, [(1.10 * cos(t), C[1] + 1.10 * sin(t), C[2] - .10), (.60 * cos(t), C[1] + .60 * sin(t), C[2] - .70)], [.022, .018], 8)
done(cell)
lens = Part('Lens', 12)
n = 12
face = [(1.055 * sin(k / n * pi / 2 * .999), .055 + .19 * cos(k / n * pi / 2)) for k in range(n + 1)]
lens.lathe(GLASS, C, [(r, -h) for r, h in face] + [(r, h) for r, h in face[::-1]], 64, axis='z')
lens.uv = [[((lens.v[i][0] - C[0]) / 2.12 + .5, (lens.v[i][1] - C[1]) / 2.12 + .5) for i in f] for f in lens.f]
done(lens, weighted=False, crease=60)
for k in range(9):  # Cards one unit long and wide, cut to where the beam shows. orrery.hpp turns them towards the eye.
    ray = Part(f'Ray{k}', k)
    cut = [(-.28, .02), (.28, .02), (.496, .90), (-.496, .90)]
    ray.add(HAZE, [(x, y, 0) for x, y in cut], [[0, 1, 2, 3]], [[(.25 + x / 2, y) for x, y in cut]])
    done(ray, weighted=False)
glare = Part('Glare', 1)
glare.add(HAZE, [(-.5, -.5, 0), (.5, -.5, 0), (.5, .5, 0), (-.5, .5, 0)], [[0, 1, 2, 3]], [[(.504, 0), (.996, 0), (.996, 1), (.504, 1)]])
done(glare, weighted=False)
pool = Part('Caustic', 1)  # The light on the floor before the instrument.
pool.add(CAUSTIC, [(-3.1, FLOOR + .008, -3.1), (3.1, FLOOR + .008, -3.1), (3.1, FLOOR + .008, -8.35), (-3.1, FLOOR + .008, -8.35)], [[0, 1, 2, 3]], [[(0, 0), (1, 0), (1, 1), (0, 1)]])
done(pool, weighted=False)

halo = Part('Halo', 13)  # A thin light line with five lamps, on the outer edge of the fork.
halo.ring(LIGHT, C, 2.335, round_section(.0105, 8), 128, axis='z')
for k, r in ((0, .062), (1, .036), (2, .036), (3, .036), (4, .036)):
    t = pi / 2 + tau * k / 5
    q = (C[0] + 2.335 * cos(t), C[1] + 2.335 * sin(t), C[2])
    halo.lathe(LIGHT, q, [(r * cos(j * pi / 10), r * sin(j * pi / 10)) for j in range(-5, 6)], 16)
    halo.ring(BRASS, q, r * .72, rect(.010, r * .5, .003), 18, axis='z')
done(halo)

for k, (r, size, tilt, m) in enumerate(((1.30, .085, .35, TEAL), (1.62, .062, -.2, BRASS), (1.83, .10, .1, DARK))):
    p = Part(f'Planet{k}', 20 + k)  # Turns round the vertical through the lens centre.
    a = (C[0] + r, C[1] + r * tilt * .4, C[2])
    p.lathe(m, a, [(size * cos(j * pi / 14), size * sin(j * pi / 14)) for j in range(-7, 8)], 24)
    p.ring(BRASS, a, size + .022, rect(.014, .010, .003), 28)
    p.tube(BRASS, [(a[0], a[1] - size, a[2]), (a[0], a[1] - size - .06, a[2]), (a[0] - .10, C[1] - 1.55 - .06 * k, a[2]), (C[0] + .10, C[1] - 1.62 - .06 * k, a[2])], .011, 8)
    p.ring(BRASS, (C[0], C[1] - 1.62 - .06 * k, C[2]), .085, rect(.05, .045, .008), 24)
    done(p)


def gear(name, at, r, teeth, high, m=BRASS, spokes=6):
    p = Part(name, teeth)
    p.ring(m, at, r * .88, rect(r * .16, high, .008), teeth * 2)
    for k in range(teeth):
        t = tau * k / teeth
        p.box(m, (at[0] + r * .99 * sin(t), at[1], at[2] + r * .99 * cos(t)), (tau * r / teeth * .50, high * .94, r * .11 + .02), .006, turn=t, skip='-z')
    for k in range(spokes):
        t = tau * k / spokes
        p.box(m, (at[0] + r * .48 * sin(t), at[1], at[2] + r * .48 * cos(t)), (r * .13, high * .6, r * .68), .008, turn=t, skip='-z+z')
    p.lathe(m, at, rounded([(r * .22, -high * .8), (r * .22, high * .8), (r * .10, high * 1.1), (0, high * 1.1)], .006), 24)
    return done(p)


gear('GearMain', (0, FLOOR + .765, -10), .84, 48, .05)
gear('GearLeft', (-1.03, FLOOR + .765, -9.86), .20, 12, .06, IRON, 5)
gear('GearRight', (1.03, FLOOR + .765, -10.14), .20, 12, .06, IRON, 5)
stand = Part('Stand', 40)
for s, z in ((-1, -9.86), (1, -10.14)):
    stand.tube(BRASS, [(s * 1.03, FLOOR + .36, z), (s * 1.03, FLOOR + .84, z)], .028, 12)
    stand.lathe(BRASS, (s * 1.03, FLOOR + .37, z), rounded([(.09, 0), (.09, .04), (.03, .07)], .01), 16)
# Where to stand: a ring set in the floor before the console, with a groove for each wheel.
stand.ring(BRASS, (0, FLOOR + .003, -7.84), .47, [(.020, -.004), (.017, .005), (-.017, .005), (-.020, -.004)], 56)
stand.ring(MARK, (0, FLOOR + .003, -7.84), .41, [(.013, -.004), (.011, .003), (-.011, .003), (-.013, -.004)], 56)
for s in (-1, 1):
    stand.box(BRASS, (s * .235, FLOOR + .002, -7.88), (.115, .012, .30), .004, skip='-y')
    stand.box(MARK, (s * .235, FLOOR + .006, -7.88), (.060, .012, .24), .003, skip='-y')
done(stand)
occlude([o for o in made if o.name not in ('Lens', 'Halo', 'Glare', 'Caustic') and not o.name.startswith('Ray')], .8, 32, .30)
for ob in made:
    print(f'{ob.name:12}{len(ob.data.vertices):7} points {sum(len(q.vertices) - 2 for q in ob.data.polygons):7} triangles')
export(os.path.join(game, 'orrery.glb'))
