# SPDX-License-Identifier: MIT
"""Meridian's surroundings, for Blender 5.1. blender -b --factory-startup -P land.py -- GAME_FOLDER

Writes models/sky.glb, a sphere of mountains and clouds that stays around the camera, and models/land.glb,
the conifers, bushes, rocks and ground textures that scenery.hpp spreads over the near slopes."""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import *
from mathutils import Vector, noise

game = os.path.join(sys.argv[sys.argv.index('--') + 1], 'models')
os.makedirs(game, exist_ok=True)

# ---- Sky ---------------------------------------------------------------------------------------------------
# Three pictures go round the horizon, one covers the clouds above and one the valley below. The same picture,
# coarse and linear, sits in the vertex colours of a small sphere called Probe. scenery.hpp lights the game with it.
clear()
M = {n: material(n, maps=n[8:].lower()) for n in
     ('BackdropHorizon-A', 'BackdropHorizon-B', 'BackdropHorizon-C', 'BackdropZenith', 'BackdropValley')}
M['BackdropFloor'] = material('BackdropFloor')
M['Sun'] = material('Sun', (0, 0, 0), 1, 0, glow=(420, 310, 190))
M['Probe'] = material('Probe')
dome = Part('Sky')


def sky(name, az0, az1, el0, el1, nu, nv, px, tint=None):
    """Azimuth runs clockwise from the arrival view. The half texel at each edge keeps the sampler from wrapping."""
    e, f = .5 / px[0], .5 / px[1]

    def f_(u, v):
        a, b = (az0 + (az1 - az0) * u) * pi / 180, (el0 + (el1 - el0) * v) * pi / 180
        return (cos(b) * sin(a), sin(b), -cos(b) * cos(a))
    dome.sheet(name, f_, nu, nv, uv=lambda u, v: (e + (1 - 2 * e) * u, f + (1 - 2 * f) * v), tint=tint)


for k in range(3):
    sky('BackdropHorizon-' + 'ABC'[k], -180 + 120 * k, -60 + 120 * k, -12, 18, 24, 6, (1792, 448))
sky('BackdropZenith', -180, 180, 18, 89.95, 72, 16, (1024, 512))
sky('BackdropValley', -180, 180, -40, -12, 72, 6, (512, 128))
sky('BackdropFloor', -180, 180, -89.95, -40, 72, 4, (8, 8), (.055, .062, .040))
sun = Vector((-.84, .39, .37)).normalized()
right = sun.cross(Vector((0, 1, 0))).normalized()
top = right.cross(sun)
disc = [sun * .985 + (right * cos(tau * i / 24) + top * sin(tau * i / 24)) * .0095 for i in range(24)]
dome.add('Sun', [tuple(v) for v in disc], [list(range(24))], [[(0, 0)] * 24])
import numpy as np
light = np.load(os.path.join(HERE, 'textures', 'sky-light.npy')).astype(float)  # Clockwise from behind, zenith first.
rows, cols, _ = light.shape
first = len(dome.v)
dome.sheet('Probe', lambda u, v: tuple(.02 * x for x in (
    cos((.5 - v * (1 - 1 / rows) - .5 / rows) * pi) * sin((u * (1 - 1 / cols) + .5 / cols - .5) * tau),
    sin((.5 - v * (1 - 1 / rows) - .5 / rows) * pi),
    -cos((.5 - v * (1 - 1 / rows) - .5 / rows) * pi) * cos((u * (1 - 1 / cols) + .5 / cols - .5) * tau))), cols - 1, rows - 1)
dome.c[first:] = [tuple(min(1, x) for x in light[j, i]) for j in range(rows) for i in range(cols)]
ob = dome.finish(M, {}, weighted=False, crease=180, grid=16)
ob.data.normals_split_custom_set_from_vertices([(0, 0, 1)] * len(ob.data.vertices))  # Never lit, and smaller this way.
export(os.path.join(game, 'sky.glb'))

# ---- Plants and rocks ------------------------------------------------------------------------------------
clear()
M = {'Needles': material('Needles', (1, 1, 1), .9, 0, maps='conifer', cutout=True, double=True),
     'Leaves': material('Leaves', (.75, .74, .55), .85, 0, maps='leaf', cutout=True, double=True),
     'Rock': material('Rock', (.80, .80, .80), 1.0, 0, maps='rock'),
     'Grass': material('Grass', (.46, .80, 1), 1.0, 0, maps='grass')}
TILE = {'Rock': 3.2, 'Grass': 5}


def dress(part, normals):
    ob = part.finish(M, TILE, weighted=False, crease=180)
    ob.data.normals_split_custom_set_from_vertices([pos(n) for n in normals])
    return ob


def conifer(name, cell, high, seed):
    """Four cards through the trunk. The picture holds three trees, drawn once from thousands of branches."""
    p, g, normals = Part(name, seed), random.Random(seed), []
    half = high * .167
    for k in range(4):
        a = pi * k / 4 + g.uniform(-.1, .1)
        s, n = Vector((cos(a), 0, sin(a))), Vector((-sin(a), 0, cos(a)))
        for side in (-1, 1):  # Two halves lean apart, so that no card is ever a line.
            q = s * side * half + n * half * .16
            vs = [Vector((0, 0, 0)), q, q + Vector((0, high, 0)), Vector((0, high, 0))]
            uv = [((cell + .5 + side * x * .5) / 3, y) for x, y in ((0, .03), (.98, .03), (.98, .97), (0, .97))]
            order = [0, 1, 2, 3] if side > 0 else [1, 0, 3, 2]
            p.add('Needles', [tuple(v) for v in vs], [order], [[uv[i] for i in order]])
            normals += [(n * .55 + s * side * w + Vector((0, .45, 0))).normalized() for w in (0, .75, .6, 0)]
    p.c = [(.55, .55, .55) if v[1] < .1 else (1, 1, 1) for v in p.v]
    return dress(p, normals)


conifer('ConiferTall', 0, 9.5, 3)
conifer('ConiferWide', 1, 8.2, 8)
conifer('ConiferSlim', 2, 9.0, 5)
bush, g, normals = Part('Bush', 5), random.Random(12), []
for k in range(20):
    a, e = g.uniform(0, tau), g.uniform(.15, 1.4)
    d = Vector((cos(e) * sin(a), sin(e), cos(e) * cos(a)))
    c = d * .42 + Vector((0, .05, 0))
    s = d.cross(Vector((0, 1, .1))).normalized() * .30
    t = (d + Vector((0, .6, 0))).normalized() * .30
    tone = .55 + .4 * d.y + g.uniform(-.1, .1)
    bush.add('Leaves', [tuple(c + s * i + t * j) for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1))], [[0, 1, 2, 3]],
             [[(0, 0), (1, 0), (1, 1), (0, 1)]], (tone, tone, tone))
    normals += [d] * 4
dress(bush, normals)


def rock(name, seed, detail, size, rough):
    import bmesh
    b = bmesh.new()
    bmesh.ops.create_icosphere(b, subdivisions=detail, radius=1)
    g = random.Random(seed)
    cuts = [(Vector((g.gauss(0, 1), g.gauss(0, 1), g.gauss(0, 1))).normalized(), g.uniform(.55, .86)) for _ in range(11)]
    p = Part(name, seed)
    vs = []
    for v in b.verts:
        q = v.co.copy()
        for n, d in cuts:  # Broken faces.
            over = q.dot(n) - d
            if over > 0:
                q -= n * over * .92
        q *= 1 + rough * noise.fractal(q * 1.7 + Vector((seed, 0, 0)), 1, 2, 4)
        vs.append((q.x * size[0], q.y * size[1], q.z * size[2]))
    fs = [[v.index for v in f.verts] for f in b.faces]
    uvs = []
    for f in fs:
        a, c, d = (Vector(vs[i]) for i in f)
        n = (c - a).cross(d - a)
        k = max(range(3), key=lambda i: abs(n[i]))
        uvs.append([(vs[i][(k + 1) % 3], vs[i][(k + 2) % 3]) for i in f])
    p.add('Rock', vs, fs, uvs)
    p.c = [(t, t, t) for t in (.62 + .38 * min(1, max(0, (v[1] / size[1] + .7) / 1.1)) for v in vs)]
    return p.finish(M, TILE, crease=34)


rock('RockLarge', 4, 4, (2.6, 1.9, 2.2), .16)
rock('RockSmall', 9, 3, (.9, .55, .75), .2)
patch = Part('Turf')  # Carries the grass maps that the terrain layers use.
patch.sheet('Grass', lambda u, v: (u * .01, -40, -v * .01), 1, 1)
patch.finish(M, TILE)
export(os.path.join(game, 'land.glb'))
