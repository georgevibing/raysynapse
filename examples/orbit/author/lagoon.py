# SPDX-License-Identifier: MIT
"""Models of Tidal Relay. Blender 5.1 builds them and node packs them into lagoon.glb:

    blender -b -t 6 --factory-startup -P examples/orbit/author/lagoon.py -- out/lagoon.glb
    python examples/orbit/author/textures.py out/lagoon-maps
    node examples/orbit/author/compact.mjs out/lagoon.glb out/lagoon-maps examples/orbit/lagoon.glb

The game finds each model by its node name. One unit is one unit of the rules.
+X is forward and +Z is up here. The export turns that into +Y up."""
import math
import random
import sys
from pathlib import Path

import bpy
from mathutils import Matrix, Vector, noise
from mathutils.bvhtree import BVHTree

sys.path.insert(0, str(Path(__file__).parent))
from shapes import (Shape, TAU, arc, around, at, ball, box, dome, fbm, finish, grid, lathe, mix, rgb, rivets, rod,  # noqa: E402
                    rounded, slab, smooth, sweep, torus, towards, tube)

ORANGE, CREAM, RED = rgb(0xF2560C), rgb(0xFBF1DC), rgb(0xCB1F14)
BLACK, BRASS, TEAK = rgb(0x26282C), rgb(0xF0B440), (1, 1, 1)
PURPLE, ROPE, GLASS = rgb(0x5B3A86), rgb(0xE8D8B4), rgb(0x1B2A33)
WHITE = (1, 1, 1)

TOWER = 1.14  # Scale of the lighthouse, also in ../reef.hpp

# Mirrors rules.hpp. Island 0 carries the lighthouse.
REEFS = [(0, 0, 2.1), (-9.8, -4.4, 1.6), (10.2, 4.2, 1.7), (-8.2, 5.4, 1.3), (8.4, -5.2, 1.35)]


# --- Tug ------------------------------------------------------------------
HULL = 1.18  # Half length
BEAM = .50


def beam(x):
    """Half beam at the rail for x in [-HULL, HULL]. Full stern, sharper bow."""
    s = x / HULL
    if s > 0:
        return BEAM * (1 - s ** 2.3) ** .72
    return BEAM * (1 - abs(s) ** 4.5) ** .5 * (1 - .05 * s * s)


def rail(x):
    s = x / HULL
    return .34 + (.17 * s ** 2.2 if s > 0 else .06 * s * s)


def stations(n):
    return [HULL * math.sin(math.pi / 2 * (2 * i / n - 1)) for i in range(n + 1)]


def outline(inset=0., n=30, z=None):
    """Counter-clockwise path along the rail."""
    xs = stations(n)
    port = [(x, beam(x)) for x in xs]
    path = [(x, -y) for x, y in port] + [(x, y) for x, y in port[-2:0:-1]]
    pts = [Vector((x, y, 0)) for x, y in path]
    out = []
    for i, p in enumerate(pts):
        d = (pts[(i + 1) % len(pts)] - pts[i - 1]).normalized()
        q = p + Vector((-d.y, d.x, 0)) * inset
        out.append(Vector((q.x, q.y, rail(p.x) if z is None else z)))
    return out


def tug():
    s = Shape()
    xs = stations(36)
    heights = [0, .08, .18, .3, .42, .50, .505, .655, .66, .78, .9, 1]
    rows = []
    for x in xs:
        b, top = beam(x), rail(x)
        a = x / HULL
        keel = -.30 + .16 * smooth(.35, 1, a) + .12 * smooth(-.6, -1, a)
        half = []
        for v in heights:
            flare = (1 - (1 - v) ** 2.6) ** .62 if v > 0 else 0
            fine = 1 - .45 * (1 - v) ** 1.3 * smooth(0, 1, a)
            rake = (v - 1) * (.34 * max(0, a) ** 3 - .12 * max(0, -a) ** 3)
            half.append((x + rake, b * flare * fine, keel + (top - keel) * v))
        rows.append([(p[0], -p[1], p[2]) for p in half[::-1]] + half[1:])
    n = len(heights) - 1

    def skin(j, i):
        k = n - 1 - i if i < n else i - n
        lo = heights[k]
        if .5 <= lo < .655:
            return CREAM
        return mix(ORANGE, rgb(0x6E2413), .75) if lo < .3 else ORANGE
    s.add(grid(rows, "Paint", skin, flip=True))
    # Rail cap, inner bulwark and rubbing strake
    s.add(sweep(outline(.012), rounded(.10, .062, .026), "Paint", ORANGE))
    s.add(sweep(outline(.074), rounded(.052, .078, .014), "Paint", CREAM))
    inner, deck = outline(.096), [Vector((p.x, p.y, p.z - .10)) for p in outline(.098)]
    s.add(grid([deck + deck[:1], inner + inner[:1]], "Paint", mix(CREAM, BLACK, .10), flip=True))
    strake = [Vector((p.x, p.y, p.z - .135)) for p in outline(-.004)]
    s.add(sweep(strake, rounded(.045, .034, .014), "Paint", mix(ORANGE, BLACK, .45)))
    # Deck
    half = len(xs)
    lane = []
    for x in xs[1:-1]:
        y = max(.004, beam(x) - .090)
        lane.append([(x, y * k / 4, rail(x) - .10 + .014 * (1 - (k / 4) ** 2)) for k in range(-4, 5)])
    planks = grid(lane, "Deck", TEAK, flip=True)
    planks.uv = [[(planks.v[i].x / 2.5 + .5, planks.v[i].y / 1.15 + .5) for i in f] for f in planks.f]
    s.add(planks)
    # Wheelhouse: a D-shaped cabin with a red crowned roof
    def cabin(w, l, nose, k=20):
        pts = [(-l, -w), (nose * .35, -w)]
        pts += [(nose * .35 + (nose * .65) * math.sin(math.pi * i / k), -w * math.cos(math.pi * i / k)) for i in range(1, k)]
        return pts + [(nose * .35, w), (-l, w)]
    s.add(slab(cabin(.245, .21, .33), 0, .40, "Paint", CREAM, .022), at(.30, 0, .27))
    s.add(slab(cabin(.262, .226, .347), 0, .045, "Paint", mix(CREAM, BLACK, .25), .012), at(.30, 0, .27))
    s.add(slab(cabin(.295, .255, .39), 0, .13, "Paint", RED, .075, 4,
               top=lambda p: .05 * max(0, 1 - (p.x * p.x + p.y * p.y) / .13)), at(.30, 0, .655))
    s.add(sweep([Vector((x + .30, y, .675)) for x, y in cabin(.292, .252, .387)], rounded(.03, .03, .01), "Paint",
                mix(RED, BLACK, .35)))

    def window(p, d, w, h):
        m = Matrix.Translation(p) @ Matrix.Rotation(math.atan2(d[1], d[0]), 4, "Z")
        s.add(box(.022, w + .05, h + .05, "Brass", BRASS, .01, 1), m)
        s.add(box(.034, w, h, "Gloss", GLASS, .006, 1), m)
    for a in (-50, 0, 50):
        r = math.radians(a)
        window(Vector((.30 + .115 + .218 * math.cos(r), .245 * math.sin(r), .535)), (math.cos(r), math.sin(r)),
               .135, .15)
    for side in (-1, 1):
        window(Vector((.30 - .10, side * .247, .535)), (0, side), .15, .15)
    # Head lamp and bell
    lamp = Shape()
    lamp.add(lathe([(0, -.05), (.05, -.04), (.075, 0), (.085, .05), (.085, .075), (.068, .08), (.06, .06)], 18, "Brass", BRASS))
    s.add(lamp, at(.60, 0, .86, ry=math.pi / 2))
    s.add(dome(.058, 14, 4, "Lamp", WHITE, .028), at(.655, 0, .86, ry=math.pi / 2))
    s.add(rod(.02, .08, 8, "Brass", BRASS), at(.59, 0, .75))
    s.add(ball(.034, 12, 8, "Brass", BRASS), at(.30, 0, .86))
    # Engine casing and funnel
    s.add(box(.40, .38, .20, "Paint", CREAM, .03), at(-.12, 0, .36))
    s.add(rivets([(Vector((-.12 + x, y, .462)), Vector((0, 0, 1))) for x in (-.16, 0, .16) for y in (-.155, .155)], .013,
                 "Brass", BRASS))
    s.add(rod(.150, .035, 20, "Brass", BRASS), at(-.12, 0, .455))
    s.add(lathe([(.135, 0), (.130, .42)], 22, "Paint", RED), at(-.12, 0, .48, ry=-.06))
    s.add(torus(.137, .016, 22, 6, "Brass", BRASS), at(-.127, 0, .62, ry=-.06))
    s.add(lathe([(.130, .42), (.152, .425), (.156, .44), (.156, .53), (.148, .545), (.126, .545), (.118, .53),
                 (.112, .25), (0, .25)], 22, "Rubber", BLACK), at(-.12, 0, .48, ry=-.06))
    # Winch, tow post and base plate of the key
    s.add(rod(.17, .02, 24, "Brass", mix(BRASS, BLACK, .15), .006), at(-.68, 0, .285))
    s.add(rod(.075, .07, 18, "Brass", BRASS, .015), at(-.68, 0, .295))
    s.add(rivets([(p + Vector((-.68, 0, .306)), Vector((0, 0, 1))) for p, _ in around(6, .13, 0)], .014, "Brass", BRASS))
    s.add(rod(.034, .13, 10, "Rubber", BLACK), at(-1.02, .10, .28))
    s.add(rod(.034, .13, 10, "Rubber", BLACK), at(-1.02, -.10, .28))
    s.add(tube([(-1.02, -.15, .37), (-1.02, .15, .37)], .022, 8, "Rubber", BLACK))
    for x, y in ((.86, 0), (-.34, .37), (-.34, -.37), (.74, .19), (.74, -.19)):
        z = rail(x) - .09
        s.add(rod(.022, .07, 8, "Brass", BRASS), at(x, y, z))
        s.add(tube([(x - .055, y, z + .065), (x + .055, y, z + .065)], .017, 7, "Brass", BRASS))
    # Tyres on short ropes, and a plaited fender round the stem
    for x in (-.52, .26):
        for side in (-1, 1):
            y = side * (beam(x) + .045)
            z = rail(x) - .19
            tyre = Shape()
            tyre.add(torus(.102, .046, 22, 10, "Rubber", BLACK, 1.15))
            tyre.add(torus(.142, .012, 22, 5, "Rubber", mix(BLACK, WHITE, .06)), at(z=.03))
            s.add(tyre, at(x, y, z, rx=math.pi / 2))
            s.add(tube([(x, y - side * .1, z + .20), (x, y - side * .02, z + .215), (x, y + side * .05, z + .16),
                        (x, y + side * .05, z + .05)], .021, 7, "Rope", ROPE, uv=lambda u, v: (u * 7.6, v * 5)))
    bow = []
    for i in range(-12, 13):
        t = abs(i) / 12
        x = HULL * (1 - .30 * t ** 1.7) + .035 * (1 - t)
        y = (1 if i > 0 else -1) * (beam(min(HULL * .9999, x - .035 * (1 - t))) + .03) if i else 0
        bow.append((x, y, rail(min(x, HULL)) - .055 - .02 * (1 - t)))
    bow = [(a if i % 24 else a, b, c) for i, (a, b, c) in enumerate(bow)]
    s.add(tube(bow, lambda t: .062 - .02 * abs(2 * t - 1) ** 3 + .006 * math.sin(t * 90), 12, "Rope", ROPE,
               uv=lambda u, v: (u * 2.6, v * 1.7)))
    for i in (0, 24):
        s.add(ball(.05, 10, 6, "Brass", BRASS), at(*bow[i]))
    # Coiled line
    for k in range(3):
        s.add(torus(.085 - .006 * k, .02, 20, 6, "Rope", ROPE), at(-.40, .19, .27 + .026 * k))
    s.add(rivets([(p + Vector((0, 0, .034)), Vector((0, 0, 1))) for p in outline(.03)[::3]], .011, "Brass", BRASS, 5))
    return s


def key():
    """Turns round Z. The origin sits on the deck plate."""
    s = Shape()
    s.add(rod(.046, .36, 14, "Brass", BRASS), at(z=.02))
    s.add(rod(.072, .06, 14, "Brass", BRASS), at(z=.20))
    section = rounded(.105, .10, .034)
    for side in (-1, 1):
        ring = [Vector((.150 * math.cos(TAU * i / 26), .150 * math.sin(TAU * i / 26), 0)) for i in range(26)]
        s.add(sweep(ring, section, "Brass", BRASS), at(side * .195, 0, .52, rx=math.pi / 2))
    s.add(box(.17, .098, .16, "Brass", BRASS, .03), at(z=.47))
    return s


# --- Buoy, mine and lighthouse --------------------------------------------
def buoy():
    s = Shape()
    red, dark = RED, mix(RED, BLACK, .3)
    s.add(lathe([(0, -.36), (.16, -.35), (.29, -.29), (.375, -.19)], 26, "Paint", mix(red, BLACK, .45)))
    s.add(lathe([(.375, -.19), (.405, -.13), (.41, -.12)], 26, "Paint", red))
    s.add(torus(.41, .017, 26, 6, "Paint", dark), at(z=-.115))
    s.add(lathe([(.41, -.11), (.413, 0), (.41, .06)], 26, "Paint", CREAM))
    s.add(torus(.41, .017, 26, 6, "Paint", dark), at(z=.065))
    s.add(lathe([(.41, .07), (.395, .12), (.34, .185), (.25, .225), (.17, .24), (.17, .26), (0, .26)], 24, "Paint",
                  lambda j, i: red if j == 0 or (i // 3) % 2 else CREAM))
    s.add(rivets(around(13, .418, .095), .014, "Brass", BRASS, 5))
    s.add(torus(.225, .014, 22, 6, "Paint", dark), at(z=.236))
    for a in (0, math.pi):
        s.add(torus(.052, .017, 12, 6, "Paint", red), at(.40 * math.cos(a), .40 * math.sin(a), .165, rx=math.pi / 2))
    s.add(lathe([(.17, .24), (.17, .30), (.205, .315), (.205, .345), (.19, .355), (0, .355)], 22, "Brass", BRASS))
    # A globe in a brass cage. It stands free, so the light shows from above.
    for i in range(3):
        a = TAU * (i + .5) / 6
        c, d = math.cos(a), math.sin(a)
        s.add(tube([(c * .192 * math.cos(q), d * .192 * math.cos(q), .50 + .200 * math.sin(q))
                    for q in [math.radians(-50 + 280 * k / 16) for k in range(17)]], .014, 6, "Brass", BRASS))
    s.add(torus(.192, .014, 24, 6, "Brass", BRASS), at(z=.50))
    s.add(rod(.05, .035, 12, "Brass", BRASS), at(z=.69))
    s.add(torus(.045, .013, 12, 6, "Brass", BRASS), at(z=.765, rx=math.pi / 2))
    return s


def buoy_lamp():
    prof = [(0, -.155), (.08, -.145)] + [(.168 * math.cos(q), .175 * math.sin(q)) for q in
                                         [math.radians(-50 + 140 * k / 9) for k in range(9)]] + [(0, .175)]
    return Shape().add(lathe(prof, 20, "Lamp", WHITE), at(z=.50))


HORNS = [(0, -.30, 6, 0), (0, .30, 6, .5)]


def mine():
    s = Shape()
    r = .60
    s.add(ball(r, 28, 14, "Paint", PURPLE))
    belt = mix(PURPLE, WHITE, .12)
    s.add(sweep([Vector(p) for p, _ in around(28, r + .004, 0)], rounded(.05, .085, .014), "Paint", belt))
    s.add(rivets(around(12, r + .028, 0), .02, "Brass", BRASS, 5))
    for z, count, phase in ((-.36, 5, 0), (.14, 6, .5)):
        for p, n in around(count, 1, 0, phase):
            d = Vector((n.x * math.cos(z), n.y * math.cos(z), math.sin(z))).normalized()
            m = towards(d * (r - .02), d)
            s.add(rod(.10, .05, 10, "Brass", mix(BRASS, BLACK, .25), .015), m)
            s.add(rod(.068, .27, 9, "Rubber", BLACK, .03, .056), m)
    s.add(lathe([(.29, .50), (.305, .53), (.30, .575), (.27, .59), (.235, .585), (.225, .56)], 26, "Brass", BRASS))
    s.add(rivets([(Vector((.268 * math.cos(TAU * i / 8), .268 * math.sin(TAU * i / 8), .588)), Vector((0, 0, 1)))
                  for i in range(8)], .02, "Brass", mix(BRASS, BLACK, .4), 6))
    return s


def mine_eye():
    return dome(.23, 22, 7, "Lamp", WHITE, .15).add(torus(.12, .012, 20, 5, "Lamp", (.5, .5, .5)), at(z=.12))


def lighthouse():
    s = Shape()
    base = rgb(0xB9B4A8)
    s.add(lathe([(1.0, -.5), (1.0, .10), (.985, .125), (.90, .13)], 40, "Rock", base))
    s.add(lathe([(.90, .13), (.90, .24), (.885, .26), (.78, .265)], 40, "Rock", mix(base, WHITE, .1)))
    # Courses of blocks: a shallow groove between bands
    wall, band = [], []
    top, courses = 2.18, 11
    for i in range(courses):
        z0, z1 = .26 + (top - .26) * i / courses, .26 + (top - .26) * (i + 1) / courses
        r = [.76 - .235 * ((z - .26) / (top - .26)) ** .85 for z in (z0, z1)]
        wall += [(r[0] - .012, z0), (r[0], z0 + .012), (r[1], z1 - .012), (r[1] - .012, z1)]
        band += [i] * 4
    s.add(lathe(wall, 40, "Paint", lambda j, i: RED if band[j] in (5, 6, 7) else CREAM))
    # Gallery
    s.add(lathe([(.52, 2.14), (.62, 2.2), (.80, 2.24), (.82, 2.25), (.82, 2.31), (.80, 2.325), (.5, 2.33)], 40, "Paint", RED))
    for p, n in around(10, .60, 2.13):
        s.add(box(.24, .05, .13, "Paint", RED, .015), Matrix.Translation(p) @ Matrix.Rotation(math.atan2(n.y, n.x), 4, "Z"))
    for p, n in around(14, .775, 2.32):
        s.add(rod(.02, .26, 7, "Paint", RED), Matrix.Translation(p))
        s.add(ball(.034, 8, 6, "Paint", RED), at(p.x, p.y, 2.585))
    s.add(torus(.775, .021, 44, 7, "Paint", RED), at(z=2.585))
    s.add(torus(.775, .013, 44, 6, "Paint", RED), at(z=2.45))
    # Lantern room
    s.add(lathe([(.50, 2.32), (.50, 2.48), (.485, 2.50), (.40, 2.50)], 32, "Paint", CREAM))
    s.add(torus(.475, .024, 32, 6, "Brass", BRASS), at(z=2.51))
    for p, _ in around(10, .465, 2.5):
        s.add(rod(.017, .80, 6, "Brass", BRASS), Matrix.Translation(p))
    for z in (2.77, 3.04):
        s.add(torus(.465, .013, 32, 5, "Brass", BRASS), at(z=z))
    s.add(torus(.475, .024, 32, 6, "Brass", BRASS), at(z=3.30))
    # Dome with ribs and finial
    prof = [(.38, 3.31), (.51, 3.31), (.525, 3.33), (.505, 3.36)] + arc(0, 3.36, .47, 0, 90, 9)[1:]
    s.add(lathe(prof, 32, "Paint", RED))
    for i in range(8):
        a = TAU * i / 8
        s.add(tube([(.482 * math.cos(q) * math.cos(a), .482 * math.cos(q) * math.sin(a), 3.36 + .477 * math.sin(q))
                    for q in [math.pi / 2 * k / 9 for k in range(9)]], .016, 5, "Paint", mix(RED, BLACK, .2)))
    s.add(rod(.09, .05, 14, "Brass", BRASS), at(z=3.81))
    s.add(ball(.08, 14, 10, "Brass", BRASS), at(z=3.92))
    # Door and windows. -Y faces the camera
    def opening(z, w, h, door=False):
        r = .76 - .235 * (max(0., z - .26) / (top - .26)) ** .85
        pts = [(-w, 0), (w, 0)] + [(w * math.cos(math.pi * i / 10), h + w * math.sin(math.pi * i / 10)) for i in range(11)]
        frame = slab([(x * 1.32, y * 1.13 - (0 if door else .03)) for x, y in pts], 0, .08, "Paint", mix(CREAM, BLACK, .18), .02)
        pane = slab(pts, 0, .095, "Paint" if door else "Gloss", RED if door else GLASS, .012)
        if door:
            for x in (-.5, 0, .5):
                pane.add(box(.012, h * 1.6, .012, "Paint", mix(RED, BLACK, .5), .004, 1), at(x * w, h * .62, .096))
            pane.add(ball(.022, 8, 6, "Brass", BRASS), at(w * .7, h * .6, .10))
        else:
            pane.add(box(.018, h * 1.9, .02, "Brass", BRASS, .004, 1), at(0, h * .72, .096))
            pane.add(box(w * 2, .018, .02, "Brass", BRASS, .004, 1), at(0, h * .62, .096))
        return frame.add(pane), r
    for z, w, h, a, door in ((.27, .15, .34, -90, True), (.98, .085, .17, -62, False), (1.62, .08, .16, -104, False),
                             (1.62, .08, .16, 20, False), (.98, .085, .17, 170, False)):
        part, r = opening(z, w, h, door)
        r = math.radians(a)
        rr = (.76 - .235 * (max(0., z + h * .5 - .26) / (top - .26)) ** .85) - .035
        m = Matrix.Translation((rr * math.cos(r), rr * math.sin(r), z)) @ Matrix.Rotation(r + math.pi / 2, 4, "Z") @ \
            Matrix.Rotation(math.pi / 2, 4, "X")
        s.add(part, m)
    return s


def lens():
    """The lit glass drum of the relay, ribbed like a Fresnel lens. Turns round Z."""
    prof = [(0, -.35), (.16, -.345)]
    for i in range(13):
        z = -.33 + .66 * i / 13
        r = .27 + .085 * math.cos((z / .33) * 1.35)
        prof += [(r, z + .004), (r + .024, z + .025), (r, z + .047)]
    return lathe(prof + [(.16, .345), (0, .35)], 26, "Lamp", WHITE)


# --- Animals --------------------------------------------------------------
INK, BELLY = rgb(0x2B3F63), rgb(0xE9EEF0)


def manta_top(x, z):
    """Dorsal height. z is the distance from the middle line."""
    return .085 * max(0., 1 - (abs(z) / 1.05) ** 1.3) * max(0., 1 - ((x + .02) / .62) ** 2) ** .8 + .012


def manta_body():
    """Middle disc with head horns, gills and tail. The wings hinge at |y| = .04."""
    s = Shape()
    n = 20
    for top in (True, False):
        rows = []
        for i in range(n + 1):
            x = -.52 + 1.0 * i / n
            w = .19 * max(0., 1 - abs((x - .05) / .58) ** 2.4) ** .6 + .004
            row = []
            for k in range(-4, 5):
                y = w * k / 4
                h = manta_top(x, y) + .045 * (1 - (k / 4) ** 2) * max(0., 1 - ((x - .08) / .56) ** 2)
                row.append((x, y, h if top else -.025 - .03 * (1 - (k / 4) ** 2) * max(0., 1 - ((x - .05) / .58) ** 2)))
            rows.append(row)
        s.add(grid(rows, "Skin", INK if top else BELLY, flip=top))
    s.shade(lambda c, k: mix(k, rgb(0x16233C), .6 * smooth(.02, .0, abs(c.y))) if c.z > 0 else k)
    for side in (-1, 1):
        s.add(tube([(.40, side * .13, .02), (.50, side * .145, .02), (.60, side * .125, .0), (.655, side * .095, -.02)],
                   lambda t: .042 * (1 - .6 * t), 8, "Skin", mix(INK, BELLY, .25)))
    s.add(tube([(-.46, 0, .02), (-.75, 0, .035), (-1.05, 0, .02), (-1.42, 0, .0)], lambda t: .024 * (1 - .85 * t) + .003, 6,
               "Skin", INK))
    s.add(grid([[(-.42, 0, .03), (-.50, 0, .03)], [(-.50, 0, .10), (-.56, 0, .10)]], "Skin", INK))
    return s


def manta_wing(side):
    """One fin. The root stays on the hinge, the tip bends in the game."""
    s = Shape()
    span, cuts = .98, 16

    def edge(u):
        lead = .40 - .20 * u - .42 * u ** 2.6
        trail = -.40 + .23 * u + .02 * u * u - .30 * u ** 5
        return lead, max(-.62, min(trail, lead - .012))
    for top in (True, False):
        rows = []
        for i in range(cuts + 1):
            u = i / cuts
            z = .04 + span * u
            lead, trail = edge(u)
            row = []
            for k in range(9):
                t = k / 8
                x = trail + (lead - trail) * t
                body = math.sin(math.pi * min(1, max(0, t))) ** .55
                h = (.062 * (1 - u) ** .55 + .008) * body
                row.append((x, side * z, .010 + h if top else .006 - h * .45))
            rows.append(row)
        s.add(grid(rows, "Skin", INK if top else BELLY, flip=(side > 0) != top))
    def tone(c, k):
        u = (abs(c.y) - .04) / span
        if c.z < .008:
            return mix(BELLY, INK, smooth(.75, 1, u))
        patch = smooth(.10, .02, abs(c.x - .22 + .35 * u) - .05 * (1 - u)) * smooth(.02, .2, u) * smooth(.62, .4, u)
        return mix(mix(INK, rgb(0x4B6E96), smooth(.4, 1, u) * .5), BELLY, .85 * patch)
    return s.shade(tone)


def manta_eyes():
    s = Shape()
    for side in (-1, 1):
        s.add(ball(.034, 10, 8, "Lamp", WHITE), at(.36, side * .165, .045))
    return s


def fish():
    s = Shape()
    prof = [(-.17, .012, .03), (-.12, .022, .045), (-.04, .042, .085), (.05, .045, .095), (.12, .034, .07), (.17, .016, .03),
            (.185, .002, .004)]
    rows = [[(x, w * math.cos(TAU * i / 10), h * math.sin(TAU * i / 10)) for i in range(10)] for x, w, h in prof]
    s.add(grid(rows, "Skin", WHITE, True))
    s.shade(lambda c, k: mix((1, 1, 1), (.25, .3, .4), smooth(.02, .07, c.z)))
    s.add(grid([[(-.16, 0, .015), (-.16, 0, -.015)], [(-.25, 0, .075), (-.25, 0, -.075)]], "Skin", (.9, .9, .9)))
    s.add(grid([[(.07, 0, .09), (-.05, 0, .08)], [(.0, 0, .14), (-.08, 0, .115)]], "Skin", (.8, .8, .8)))
    for side in (-1, 1):
        s.add(grid([[(.05, side * .04, 0), (.0, side * .04, 0)], [(.0, side * .11, -.02), (-.05, side * .10, -.02)]], "Skin",
                   (.9, .9, .9)))
    return s


# --- Reef life ------------------------------------------------------------
COARSE = False  # Set for the shore, where a twig is a few pixels wide and many rocks repeat


def branch_coral(rng, color, tips, size=1., thick=1.):
    """Staghorn: forks that keep reaching up and out. Pale growing tips."""
    s = Shape()

    def grow(p, d, r, length, depth):
        mid = p + d * length * .5 + Vector((rng.uniform(-1, 1), rng.uniform(-1, 1), 0)) * length * .08
        end = p + d * length
        last = depth == 0
        s.add(tube(([p, end] if COARSE else [p, mid, end]) + ([end + d * r * .9] if last else []),
                   (lambda t: r * (1 - .25 * t) * (1 if t < .9 else .45)) if last else (lambda t: r * (1 - .18 * t)), 5 if COARSE else 6,
                   "Coral", mix(color, tips, .6 if last else .15 * (3 - depth) / 3), cap=last))
        if last:
            return
        for k in range(3 if depth > 1 and rng.random() < .55 else 2):
            q = Vector((rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(-.1, .75))).normalized()
            e = (d * .75 + q * .8 + Vector((0, 0, .22))).normalized()
            grow(end - d * r * .4, e, r * .82, length * rng.uniform(.68, .9), depth - 1)
    roots = 4 if COARSE else 5
    for k in range(roots):
        a = TAU * (k + rng.random() * .6) / roots
        d = Vector((math.cos(a) * .75, math.sin(a) * .75, 1)).normalized()
        grow(Vector((math.cos(a) * .05, math.sin(a) * .05, -.05)) * size, d, .052 * size * thick, .23 * size, 2)
    return s


def tube_sponge(rng, color, size=1.):
    s = Shape()
    for k in range(7):
        a, q = TAU * k / 6 + rng.random() * .5, 0 if k == 6 else rng.uniform(.10, .19)
        r, h = rng.uniform(.062, .085), rng.uniform(.24, .46) * (1.15 if k == 6 else 1)
        dark = mix(color, (.30, .12, 0), .75)
        prof = [(r * .75, -.05), (r * .85, h * .3), (r, h * .8), (r * 1.08, h * .97), (r * .98, h), (r * .72, h * .985),
                (r * .6, h * .8), (0, h * .55)]
        t = lathe(prof, 8 if COARSE else 10, "Coral", lambda j, i: dark if j > 5 else mix(mix(color, dark, .25), color, j / 2))
        lean = Vector((math.cos(a) * q * 1.6, math.sin(a) * q * 1.6, 1))
        s.add(t, towards((math.cos(a) * q * size, math.sin(a) * q * size, 0), lean) @ Matrix.Scale(size, 4))
    return s


def anemone(rng, color, tips, size=1.):
    s = Shape()
    s.add(dome(.12 * size, 10, 3, "Coral", mix(color, (0, 0, 0), .4), .09 * size))
    arms = 34 if COARSE else 46
    for k in range(arms):
        z = 1 - (k + .5) / arms * .92
        a = k * 2.39996
        r = math.sqrt(1 - z * z)
        d = Vector((r * math.cos(a), r * math.sin(a), z * .8 + .12)).normalized()
        n = rng.uniform(.17, .26) * size
        b = d * .08 * size
        droop = Vector((rng.uniform(-.02, .02), rng.uniform(-.02, .02), -.035)) * size
        s.add(tube([b, b + d * n * .55, b + d * n + droop], lambda t: .017 * size * (1.15 - .45 * t), 4 if COARSE else 5, "Coral",
                   lambda j, i: mix(color, tips, j / 3), cap=True))
    return s


def starfish(rng, color, size=1.):
    s = Shape()
    rings = 5
    m = 30
    rows = []
    for j in range(rings + 1):
        k = j / rings
        row = []
        for i in range(m):
            a = TAU * i / m
            arm = .5 + .5 * math.cos(5 * a)
            edge = .07 + .20 * arm ** 1.7
            h = .062 * (1 - k ** 2) * (.55 + .45 * arm) + .004
            bump = .009 * (1 if (i % 6 == 0 and j in (1, 2, 3)) else 0)
            row.append((edge * k * math.cos(a), edge * k * math.sin(a), h + bump))
        rows.append(row)
    s.add(grid(rows, "Coral", lambda j, i: mix(mix(color, WHITE, .3), color, j / 3), True, flip=True))
    return s if size == 1 else Shape().add(s, Matrix.Scale(size, 4))


def weed(rng, color, tips, size=1., blades=22):
    s = Shape()
    for k in range(blades):
        a = rng.random() * TAU
        d = Vector((math.cos(a), math.sin(a), 0))
        side = Vector((-d.y, d.x, 0))
        h, out, w = rng.uniform(.34, .70) * size, rng.uniform(.10, .42) * size, rng.uniform(.028, .046) * size
        base = d * rng.uniform(0, .08) * size
        rows = []
        for j in range(6):
            t = j / 5
            p = base + d * out * t * t + Vector((0, 0, h * (t - .28 * t * t)))
            width = w * (1 - t ** 3) * (.6 + t) + .002
            fold = d * .3 * width
            rows.append([p - side * width + fold, p, p + side * width + fold])
        s.add(grid(rows, "Leaf", lambda j, i: mix(mix(color, (0, 0, 0), .45), tips, j / 4)))
    return s


def brain_coral(rng, color, size=1.):
    def bump(p):
        q = p.normalized() if p.length > 0 else p
        n = noise.noise(p * 13 + Vector((size * 7, 0, 0)))
        return p + q * .022 * math.cos(n * 9)
    s = lathe([(.24 * math.cos(math.pi / 2 * i / 9), .17 * math.sin(math.pi / 2 * i / 9)) for i in range(-2, 10)], 24, "Coral", color,
              wobble=bump)
    s.shade(lambda c, k: mix(mix(k, (0, 0, 0), .5), mix(k, WHITE, .25), .5 + .5 * math.cos(noise.noise(c * 13 + Vector((size * 7, 0, 0))) * 9)))
    return Shape().add(s, Matrix.Scale(size, 4))


ORANGE_CORAL = (rgb(0xFF5A08), rgb(0xFFB868))
PURPLE_CORAL = (rgb(0xB04ADC), rgb(0xF0B8FF))
PINK_CORAL = (rgb(0xFF4A86), rgb(0xFFC0D0))
SAND_CORAL = (rgb(0xFFD070), rgb(0xFFFADC))
RED_CORAL = (rgb(0xFF3A3A), rgb(0xFFB49A))
YELLOW = rgb(0xFFD21A)
GREEN = (rgb(0x3F7A1E), rgb(0xA6C440))


def kit(kind, rng):
    if kind == "orange":
        return branch_coral(rng, *ORANGE_CORAL, 1.12, 1.1)
    if kind == "purple":
        return branch_coral(rng, *PURPLE_CORAL, 1., 1.15)
    if kind == "pink":
        return branch_coral(rng, *PINK_CORAL, .85, 1.2)
    if kind == "bone":
        return branch_coral(rng, *SAND_CORAL, 1.1, .9)
    if kind == "sponge":
        return tube_sponge(rng, YELLOW, 1.25)
    if kind == "anemone":
        return anemone(rng, *RED_CORAL, 1.25)
    if kind == "star":
        return starfish(rng, rgb(0xFF6A08), 1.3)
    if kind == "weed":
        return weed(rng, *GREEN, 1.25)
    if kind == "brain":
        return brain_coral(rng, rgb(0xFF8E98), 1.2)
    raise KeyError(kind)


# --- Rock -----------------------------------------------------------------
STONE = rgb(0xFDFBF4)
SEABED = -2.5


def rock(radius, height, seed, seg=88, up=30, down=20, skirt=1.55, lump=1.):
    """A limestone islet: pitted plateau, a notch cut by the tide and a skirt down to the sand."""
    off = Vector((seed * 3.17, seed * 1.31, seed * .77))

    def side(a):
        d = Vector((math.cos(a), math.sin(a), 0))
        return 1 + .10 * lump * noise.noise(d * 1.3 + off) + .07 * lump * noise.noise(d * 3.1 + off)

    def surface(a, v):
        """v from 0 at the summit to 1 at the shore, then to 2 at the seabed."""
        c, d = math.cos(a), math.sin(a)
        R = radius * side(a)
        if v <= 1:
            t = v
            r = R * (t ** .8 * .93 if t < .72 else .715 + .285 * smooth(.6, 1., t) * 1.)
            r = R * min(1., 1.02 * math.sin(min(1., t * 1.12) * math.pi / 2) ** .9)
            z = height * (1 - smooth(.52, 1., t) * 1.02) * (1 - .12 * t)
        else:
            t = v - 1
            r = R * (1 - .06 * math.sin(math.pi * min(1, t * 4)) + (skirt - 1) * t ** 1.25)
            z = -.02 * height + (SEABED - .15) * (t ** .85)
        p = Vector((r * c, r * d, z))
        edge = smooth(.1, .75, v)
        q = p + off * 2
        big = noise.noise(q * 1.05) * .30 + noise.noise(q * 2.3) * .16
        ridge = (1 - abs(noise.noise(q * 2.9 + off))) ** 3 * .13
        fine = noise.noise(q * 6.1) * .055 + noise.noise(q * 13) * .022
        cell = noise.voronoi(q * 2.7)[0]
        pit = -.16 * smooth(.32, .05, cell[0]) * (.4 + .6 * edge)
        ledge = .05 * math.sin((p.z + .25 * noise.noise(q * .9)) * 15)
        out = Vector((c, d, 0)) * edge + Vector((0, 0, 1)) * (1 - edge * .75)
        m = lump * (.55 + .45 * min(1, radius / 1.6))
        return p + out * (big * m + ridge + fine + pit) + Vector((c, d, 0)) * ledge * edge
    rows = []
    for j in range(up + down + 1):
        v = j / up if j <= up else 1 + (j - up) / down
        rows.append([surface(TAU * i / seg, max(.0, v)) for i in range(seg)])
    rows[0] = [sum(rows[1], Vector()) / seg] * seg
    s = grid(rows, "Rock", STONE, True, flip=True)

    def tone(c, k):
        n = fbm(c * 1.4 + off, 3)
        m = fbm(c * 3.4 + off * 2, 3)
        top = smooth(.15, .6, c.z)
        k = mix(k, rgb(0xD8C8AA), .45 * smooth(-.1, .5, n))
        k = mix(k, rgb(0x7E8B4A), .75 * smooth(.12, .45, m) * top)
        k = mix(k, rgb(0x5E5442), .75 * smooth(.26, .02, c.z) * smooth(-.5, -.1, c.z))
        return mix(k, rgb(0x4A5E4C), .8 * smooth(-.15, -.7, c.z))
    return s.shade(tone)


def settle(island, spots, rng, scale=1., keep=None):
    """Plants kits on a rock. Each spot is (kind, angle in degrees, distance, size)."""
    tree = BVHTree.FromPolygons(island.v, island.f)
    s = Shape()
    for kind, angle, distance, size in spots:
        a = math.radians(angle)
        x, y = distance * math.cos(a), distance * math.sin(a)
        hit, n, _, _ = tree.ray_cast(Vector((x, y, 6)), Vector((0, 0, -1)))
        if hit is None:
            continue
        up = (n * (.95 if kind in ("star", "brain") else .45) + Vector((0, 0, .55))).normalized()
        out = Vector((math.cos(a), math.sin(a), 0)) * (.35 if kind not in ("star", "brain") else 0)
        m = towards(hit - up * .03, up + out, rng.random() * TAU) @ Matrix.Scale(size * scale, 4)
        s.add(kit(kind, rng), m)
    return s


def island(i, seed, height, spots):
    rng = random.Random(seed)
    x, y, radius = REEFS[i]
    stone = rock(radius * .97, height, seed, 96 if i else 112)
    return stone, settle(stone, spots, rng, 1.62)


ISLANDS = {
    # Angles: 270 faces the camera, 90 is the far side. Every island has two or three clear groups.
    1: (11, .95, [("purple", 178, 1.0, 1.2), ("purple", 205, 1.15, .85), ("orange", 118, .95, 1.25), ("weed", 88, 1.1, 1.3),
                  ("weed", 62, 1.15, 1.1), ("sponge", 322, .9, 1.1), ("sponge", 345, 1.15, .75), ("pink", 25, 1.1, .95),
                  ("star", 268, .72, 1.), ("weed", 235, 1.3, .7)]),
    2: (23, .92, [("purple", 135, 1.05, 1.1), ("purple", 28, 1.15, 1.2), ("sponge", 198, 1.05, 1.2), ("anemone", 332, 1.0, 1.1),
                  ("star", 256, .95, 1.1), ("weed", 85, 1.15, 1.35), ("bone", 105, .95, .95), ("weed", 60, 1.1, 1.1),
                  ("weed", 172, 1.35, .7), ("pink", 300, 1.25, .6)]),
    3: (37, .82, [("orange", 145, .72, 1.5), ("orange", 178, .9, .9), ("weed", 78, .85, 1.3), ("pink", 25, .85, 1.25),
                  ("purple", 292, .72, 1.15), ("weed", 215, 1.0, .8), ("star", 245, .7, .85)]),
    4: (53, .86, [("orange", 165, .9, 1.3), ("bone", 62, .85, 1.1), ("weed", 95, .95, 1.2), ("sponge", 338, .82, 1.1),
                  ("pink", 268, .85, .95), ("weed", 218, .8, 1.), ("star", 115, .35, 1.), ("weed", 25, 1.05, .9)]),
    0: (71, .50, [("orange", 140, 1.5, 1.2), ("weed", 118, 1.65, 1.2), ("sponge", 170, 1.5, 1.2), ("sponge", 188, 1.72, .7),
                  ("pink", 214, 1.55, 1.25), ("star", 256, 1.5, 1.3), ("weed", 330, 1.55, 1.35), ("weed", 312, 1.7, .9),
                  ("anemone", 8, 1.55, 1.2), ("purple", 40, 1.5, 1.25), ("weed", 62, 1.65, 1.2), ("brain", 288, 1.62, .8),
                  ("weed", 236, 1.75, .7)]),
}


def shore(k, seed, radius, height):
    """One of the rocks that frame the lagoon. Coarser, because many stand along the edge."""
    global COARSE
    COARSE = True
    rng = random.Random(seed)
    stone = rock(radius, height, seed, 48, 15, 6, 1.45, 1.25)
    order = [["purple", "purple", "weed", "star", "weed", "sponge", "weed"], ["orange", "weed", "orange", "star", "weed", "pink", "weed"],
             ["weed", "anemone", "weed", "pink", "purple", "star", "weed"], ["pink", "weed", "sponge", "weed", "star", "orange", "weed"]][k]
    spots = [(kind, 360 * (i + rng.uniform(-.2, .2)) / len(order) + 20 * k, radius * rng.uniform(.35, .78), rng.uniform(1.5, 2.0))
             for i, kind in enumerate(order)]
    life = settle(stone, spots, rng)
    COARSE = False
    return stone, life


def boulder(seed):
    off = Vector((seed * 5.1, seed * 2.3, 0))

    def lump(p):
        n = p.normalized() if p.length else p
        q = n * 1.2 + off
        return Vector((p.x, p.y, p.z * .62)) * (1 + .34 * noise.noise(q * 1.3) + .14 * noise.noise(q * 3.3) + .05 * noise.noise(q * 8))
    s = ball(.5, 24, 14, "Rock", rgb(0x8E9670)).warp(lump)
    return s


def floor(x, y):
    """Height of the sand. Banks rise round the rocks and between them lie deeper basins."""
    basin = fbm((x * .085 + 4, y * .11, 3.), 3)
    z = -2.15 + 1.5 * basin + .10 * fbm((x * .5, y * .5, 9.), 2)
    for rx, ry, r in REEFS:
        d = math.hypot(x - rx, y + ry) - r
        z = max(z, z + (-.95 - z) * smooth(2.6, .7, d + .5 * fbm((x * .5, y * .5, 5.), 2)))
    frame = max(abs(y) - 6.9, (abs(x) - 14.6) * .9) + .9 * fbm((x * .3, y * .3, 14.), 2)
    z += (-1.15 - z) * smooth(0, 2., frame) * .8
    return min(-.62, max(-2.9, z))


def seabed():
    """Sand over the whole view with dark beds of weed."""
    nx, ny, w, h = 140, 104, 62., 46.
    rows = [[(x := -w / 2 + w * i / nx, y := -h / 2 + h * j / ny, floor(x, y)) for i in range(nx + 1)] for j in range(ny + 1)]
    s = grid(rows, "Sand", WHITE, uv=None)
    s.uv = [[(s.v[i].x, s.v[i].y) for i in f] for f in s.f]

    def tone(c, k):
        n = fbm((c.x * .22, c.y * .22, 21.), 3)
        near = max(smooth(r * 1.75, r * 1.1, math.hypot(c.x - x, c.y + y)) for x, y, r in REEFS)
        bed = max(.85 * smooth(.16, .36, n), .85 * near * smooth(-.4, .1, fbm((c.x * .8, c.y * .8, 2.), 3)))
        return mix(WHITE, rgb(0x3E5440), bed)
    return s.shade(tone)


def main():
    out = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    only = set(sys.argv[sys.argv.index("--") + 2:])
    bpy.ops.wm.read_factory_settings(use_empty=True)

    def make(name, build, **options):
        if not only or name in only:
            finish(name, build(), **options)
    make("Tug", tug, reach=.55, rays=48)
    make("Tug key", key, reach=.3)
    make("Buoy", buoy, reach=.4)
    make("Buoy lamp", buoy_lamp, ao=0)
    make("Mine", mine, reach=.4)
    make("Mine eye", mine_eye, ao=0)
    make("Lighthouse", lighthouse, reach=.7, rays=48)
    make("Lens", lens, ao=0)
    make("Manta body", manta_body, reach=.3, ao=.5, crease=70)
    make("Manta wing left", lambda: manta_wing(1), ao=0, crease=100)
    make("Manta wing right", lambda: manta_wing(-1), ao=0, crease=100)
    make("Manta eyes", manta_eyes, ao=0)
    make("Fish", fish, ao=0, crease=70)
    for i, (seed, height, spots) in ISLANDS.items():
        if only and f"Island {i}" not in only:
            continue
        stone, life = island(i, seed, height, spots)
        extra = [Shape().add(lighthouse(), at(z=.42) @ Matrix.Scale(TOWER, 4))] if i == 0 else []
        both = Shape().add(stone).add(life)
        finish(f"Island {i}", both, extra, crease=64, reach=.8, rays=36)
    for k, (radius, height) in enumerate(((1.55, .62), (2.05, 1.25), (2.35, .85), (1.75, 1.6))):
        if only and f"Shore {k}" not in only:
            continue
        stone, life = shore(k, 201 + 31 * k, radius, height)
        finish(f"Shore {k}", Shape().add(stone).add(life), crease=64, reach=.8, rays=28)
    for k in range(2):
        make(f"Boulder {k}", lambda: boulder(5 + k * 9), crease=64, reach=.5)
    make("Seabed", seabed, ao=0, crease=80)
    # Carries the maps of the surface. The game builds the moving sheet itself.
    make("Water patch", lambda: grid([[(0, 0, 0), (1, 0, 0)], [(0, 1, 0), (1, 1, 0)]], "Water", WHITE), ao=0)
    total = sum(sum(len(p.vertices) - 2 for p in o.data.polygons) for o in bpy.data.objects)
    print("All models", total, "triangles")
    out.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=str(out), export_format="GLB", export_yup=True, export_normals=True, export_texcoords=True,
                              export_materials="EXPORT", export_vertex_color="ACTIVE", export_all_vertex_colors=False,
                              export_animations=False, export_skins=False, export_morph=False, export_apply=False,
                              export_cameras=False, export_lights=False)
    if not only:
        bpy.ops.wm.save_as_mainfile(filepath=str(out.with_suffix(".blend")))


main()
