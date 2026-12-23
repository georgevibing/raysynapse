# SPDX-License-Identifier: MIT
# The gate of Heliopause as a kit of parts, and the plan that places them.
#   blender -b --factory-startup --python gate.py -- OUT.glb [clay.png]
# The ring stands in the plane z = 0 of its own space with its middle at 0. +Z faces the route.
# Parts of the ring are built at the angle 0, around +X, and turned into place.
import math
import os
import random
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy
from mathutils import Matrix, Vector

from shapes import Part, along, at, polar, turn

FRONT = 3.3          # Half the depth of the body.
SECTOR = 360 / 16    # Of the standing body.
STEP = 360 / 24      # Of the drive.
GROUND = -9.0        # Height of the sand in the space of the ring.


def panel_field(p, r0, r1, a0, a1, z, rows, cols, seed, finish="Steel", holes=.12, thick=(.10, .26)):
    """Armour in uneven plates, some doubled, some missing, with bolts along the seams."""
    r = random.Random(seed)
    edges = [r0]
    weights = [r.uniform(.7, 1.4) for _ in range(rows)]
    for w in weights:
        edges.append(edges[-1] + (r1 - r0) * w / sum(weights))
    for i in range(rows):
        a = a0
        parts = [r.uniform(.6, 1.5) for _ in range(cols + (i % 2))]
        for w in parts:
            b = a + (a1 - a0) * w / sum(parts)
            if r.random() > holes:
                t = r.uniform(*thick)
                p.plate(edges[i], edges[i + 1], a, b, z, t, finish, .03, .022, 2, lift=r.choice((0, 0, .05)))
                mid = (edges[i] + edges[i + 1]) / 2
                span = math.radians(b - a) * mid
                if r.random() < .42 and span > .9 and edges[i + 1] - edges[i] > .6:
                    # A second plate, a hatch or a vent on top.
                    kind = r.random()
                    q = .2 * (b - a)
                    d = .18 * (edges[i + 1] - edges[i])
                    if kind < .5:
                        p.plate(edges[i] + d, edges[i + 1] - d, a + q, b - q, z + t, .07, finish, .02, 0, 2)
                    elif kind < .8:
                        f = turn((a + b) / 2) @ at(mid, 0, z + t)
                        for k in range(4):
                            p.box((-.27 + .18 * k, 0, .03), (.07, min(.9, span * .5), .10), "Iron", .012, f)
                        p.box((0, 0, .01), (.82, min(1.05, span * .6), .05), "Iron", .012, f)
                    else:
                        f = turn((a + b) / 2) @ at(mid, 0, z + t)
                        p.lathe([(0, 0), (.30, 0), (.30, .06), (.24, .10), (0, .10)], "Iron", 14, f)
                        p.rod(f @ Vector((-.14, 0, .14)), f @ Vector((.14, 0, .14)), .02, "Yellow", 5)
                slack = math.degrees(.12 / mid)
                corners = [(edges[i] + .13, a + slack), (edges[i + 1] - .13, a + slack), (edges[i] + .13, b - slack), (edges[i + 1] - .13, b - slack),
                           (mid, a + slack), (mid, b - slack)]
                p.bolts([polar(cr, ca, z + t) for cr, ca in corners], radius=.04, height=.035)
            a = b


def body(seed, kind):
    """One of the 16 sectors of the outer body, radius 16.8 to 21."""
    p = Part(f"Body{seed}", seed)
    h = SECTOR / 2
    r = random.Random(seed * 7)
    # The core that everything hangs on, darker and set back.
    p.arc([(17.2, -2.7), (20.6, -2.7), (20.9, -2.2), (20.9, 2.2), (20.6, 2.6), (17.2, 2.6)], -h, h, "Iron", .05, 6)
    # Rims.
    for r0, r1, z0, z1 in ((16.85, 17.25, -3.0, 3.05), (20.75, 21.15, -2.6, 2.75)):
        p.arc([(r0, z0), (r1, z0), (r1, z1), (r0, z1)], -h + .06, h - .06, "Steel", .05, 6)
    for a in range(-10, 11, 4):
        p.bolt(polar(17.05, a, 3.05), .06, .05)
        p.bolt(polar(20.95, a, 2.75), .06, .05)
    # A frame at each end of the sector.
    for a in (-h + .55, h - .55):
        p.beam(polar(17.2, a, 2.85), polar(20.8, a, 2.85), .30, .34, "Steel", .03, (0, 0, 1))
        p.bolts([polar(x, a, 3.02) for x in (17.5, 18.2, 18.9, 19.6, 20.3)], radius=.06, height=.05)
    if kind == "armour":
        panel_field(p, 17.3, 20.7, -h + 1.1, h - 1.1, 2.62, 4, 3, seed, holes=.10)
        a = r.uniform(-5, 5)
        p.slit(polar(18.0, a, 2.95), polar(19.2, a, 2.95), .13)
        p.slit(polar(18.6, a + 5, 2.95), polar(19.4, a + 5, 2.95), .10)
    elif kind == "works":
        # Open: pipes, a turbine and girders in front of the core.
        panel_field(p, 17.3, 18.3, -h + 1.1, h - 1.1, 2.62, 1, 4, seed, holes=.2)
        panel_field(p, 20.0, 20.7, -h + 1.1, h - 1.1, 2.62, 1, 5, seed + 1, holes=.25)
        hub(p, turn(-4) @ at(19.15, 0, 2.6), .62, seed)
        for i, x in enumerate((18.5, 18.72, 18.94)):
            p.tube([polar(x, a, 2.75 + .05 * i) for a in range(-1, 11, 2)], .075, "Bronze", 8)
        for a in range(0, 11, 3):
            p.box((0, 0, 0), (.85, .10, .16), "Iron", .015, turn(a) @ at(18.75, 0, 2.86))
        p.channel(polar(18.4, 9.5, 2.95), polar(19.95, 3, 2.95), .22, "Iron", (0, 0, 1))
        p.channel(polar(19.95, 9.5, 2.95), polar(18.4, 3, 2.95), .22, "Iron", (0, 0, 1))
        p.slit(polar(19.2, 5.8, 3.05), polar(19.9, 5.8, 3.05), .12)
    elif kind == "blocks":
        # Heavy boxes that stand out, like the counterweights at the crown.
        panel_field(p, 17.3, 18.9, -h + 1.1, h - 1.1, 2.62, 2, 3, seed, holes=.05)
        for a, w, d in ((-6.8, 1.35, 1.25), (-1.9, 1.15, 1.55), (6.0, 1.9, 1.05)):
            f = turn(a) @ at(20.2, 0, 2.55 + d / 2)
            p.box((0, 0, 0), (2.7, w, d), "Steel", .06, f, (.94, .92))
            p.box((-.2, 0, d / 2 + .03), (1.7, w * .7, .08), "Steel", .02, f)
            for k in range(4):
                p.box((.95 - .16 * k, 0, d / 2 + .05), (.07, w * .74, .10), "Iron", .01, f)
            for s in (-1, 1):
                p.beam(f @ Vector((-1.1, s * (w / 2 + .04), d * .3)), f @ Vector((1.25, s * (w / 2 + .04), d * .3)), .09, None, "Iron", .01)
                p.bolts([f @ Vector((x, s * w * .38, d / 2)) for x in (-1.1, 1.15)], radius=.06, height=.05, axis=f.to_3x3() @ Vector((0, 0, 1)))
            if w > 1.2:
                p.slit(f @ Vector((-.75, 0, d / 2 + .06)), f @ Vector((.25, 0, d / 2 + .06)), .10)
    elif kind == "broken":
        # Plates have been torn away. The girders and cables behind them show.
        panel_field(p, 17.3, 18.4, -h + 1.1, h - 1.1, 2.62, 1, 4, seed, holes=.25)
        panel_field(p, 18.4, 20.7, -h + 1.1, -4, 2.62, 3, 1, seed + 3, holes=.12)
        for a in (-3, .5, 4, 7.5):
            p.channel(polar(18.4, a, 2.8), polar(20.6, a + r.uniform(-1, 1), 2.8), .2, "Iron", (0, 0, 1))
        for x in (18.8, 19.5, 20.2):
            p.tube([polar(x + r.uniform(-.04, .04), a, 2.75) for a in range(-4, 10, 2)], .06, "Iron", 6)
        for k in range(9):
            a, x = r.uniform(-3, 8), r.uniform(18.5, 20.4)
            start = polar(x, a, 2.75)
            p.hose(start, start + Vector((r.uniform(-.5, .5), -r.uniform(.6, 1.7), r.uniform(.15, .5))), -.25, .035, "Cable", 7, 5, (0, 0, -1))
        # Plates that still hang on, bent outwards.
        for a, x, lean in ((-1.5, 20.0, 24), (6.2, 18.9, -31), (3.0, 20.35, 40)):
            f = turn(a) @ at(x, 0, 3.0) @ turn(lean, "Y") @ turn(r.uniform(-20, 20))
            outline = [(-.55, -.6), (.1, -.72), (.6, -.4), (.42, .05), (.62, .5), (-.05, .66), (-.3, .3), (-.62, .45)]
            p.prism(outline, 0, .09, "Steel", .015, f)
    # Slabs on brackets stand in front of the plates, and some reach over the rim.
    for _ in range({"armour": 3, "blocks": 1, "works": 1, "broken": 1}[kind]):
        a, x = r.uniform(-h + 2.5, h - 6), r.uniform(17.5, 19.0)
        span, tall, z = r.uniform(3, 5.5), r.uniform(1.0, 1.9), 2.95 + r.uniform(.25, .75)
        p.plate(x, x + tall, a, a + span, z, r.uniform(.10, .22), "Steel", .04, 0, 2, lift=r.uniform(-.05, .22))
        for b in (a + .6, a + span - .6):
            p.box((0, 0, 0), (tall * .7, .12, z - 2.6), "Iron", .015, turn(b) @ at(x + tall / 2, 0, (z + 2.6) / 2))
        p.bolts([polar(x + q, b, z + .12) for q in (.18, tall - .18) for b in (a + .5, a + span - .5)], radius=.05, height=.14)
    a = -h + r.uniform(0, 3)
    while a < h - 1:
        span = r.uniform(1.6, 4.6)
        if r.random() < (.45 if kind == "broken" else .72):
            reach, z = r.uniform(.12, .75), r.uniform(-2.4, .6)
            p.arc([(20.9, z), (21.15 + reach, z + .1), (21.15 + reach, z + r.uniform(1.4, 2.4)), (20.9, z + 2.5)], a + .15, min(a + span, h) - .15, "Steel", .04, 2)
        a += span
    # Hoses and small boxes on every sector.
    for _ in range(3):
        a = r.uniform(-h + 2, h - 4)
        p.hose(polar(17.4, a, 3.0), polar(17.5, a + r.uniform(2.5, 4), 3.0), .28, .045, "Cable", 9, 6, tuple(-polar(1, a)))
    for _ in range(4):
        f = turn(r.uniform(-h + 2, h - 2)) @ at(r.uniform(17.5, 20.5), 0, 2.95)
        p.box((0, 0, 0), (r.uniform(.25, .5), r.uniform(.2, .45), r.uniform(.12, .3)), "Iron", .02, f)
    # Ribs on the rim and the inner side, which the route sees from below.
    for a in range(-9, 10, 6):
        p.box((0, 0, 0), (.40, .24, 5.1), "Steel", .04, turn(a) @ at(21.2, 0, 0))
        p.box((0, 0, 0), (.22, .34, 5.4), "Iron", .03, turn(a) @ at(16.78, 0, 0))
    return p.finish()


def hub(p, f, r, seed, lit=True):
    """A turbine: a drum with fins, a bolted face and a light in the middle."""
    k = r / .62
    p.lathe([(0, 0), (r * 1.12, 0), (r * 1.12, .16 * k), (r, .22 * k), (r, .52 * k), (r * 1.06, .56 * k), (r * 1.06, .66 * k), (r * .84, .74 * k),
             (r * .80, .66 * k), (r * .52, .66 * k), (r * .46, .80 * k), (r * .30, .84 * k), (r * .28, .76 * k), (0, .76 * k)], "Steel", 28, f)
    p.lathe([(0, .75 * k), (r * .22, .75 * k), (r * .19, .82 * k), (0, .84 * k)], "Hub" if lit else "Iron", 14, f)
    for i in range(16):
        p.box((r * 1.0, 0, .37 * k), (.12 * k, .05 * k, .30 * k), "Iron", .008, f @ turn(i * 22.5))
    for i in range(10):
        p.bolt(f @ turn(i * 36) @ Vector((r * .67, 0, .66 * k)), .045 * k, .05 * k, f.to_3x3() @ Vector((0, 0, 1)))
    for i in range(6):
        p.box((r * .40, 0, .78 * k), (.20 * k, .045 * k, .07 * k), "Bronze", .008, f @ turn(i * 60 + 12))


def drive(seed):
    """One of the 24 sectors of the ring that turns, radius 12.7 to 16.1."""
    p = Part(f"Drive{seed}", seed)
    h = STEP / 2
    r = random.Random(seed * 13 + 1)
    p.arc([(12.9, -1.9), (15.9, -1.9), (16.0, 1.2), (12.8, 1.2)], -h, h, "Iron", .04, 4)
    for r0, r1, z1 in ((12.65, 13.05, 2.15), (15.75, 16.15, 2.05)):
        p.arc([(r0, -2.0), (r1, -2.0), (r1, z1), (r0, z1)], -h + .05, h - .05, "Steel", .04, 4)
    # Plates behind the machines, with a gap between the sectors.
    panel_field(p, 13.05, 15.75, -h + .5, h - .5, 1.22, 3, 2, seed + 40, "Steel", .16, (.06, .16))
    for a in (-h + .28,):
        p.beam(polar(13.0, a, 1.6), polar(15.8, a, 1.6), .20, .5, "Steel", .025, (0, 0, 1))
        p.bolts([polar(x, a, 1.86) for x in (13.3, 14.0, 14.7, 15.4)], radius=.045, height=.04)
    # The hub and the arm with its light, which points at the middle of the ring.
    f = turn(1.0) @ at(14.85, 0, 1.35)
    hub(p, f, .66, seed)
    for s in (-1, 1):
        p.beam(polar(14.4, 1.0 + s * .9, 1.75), polar(13.0, 1.0 + s * .9, 1.75), .13, .30, "Steel", .02, (0, 0, 1))
        p.rod(polar(14.3, 1.0 + s * 2.3, 1.62), polar(13.05, 1.0 + s * 2.3, 1.62), .075, "Chrome", 10)
        p.rod(polar(14.9, 1.0 + s * 2.6, 1.62), polar(14.0, 1.0 + s * 2.3, 1.62), .12, "Steel", 12)
    p.box((0, 0, 0), (1.5, .36, .22), "Iron", .03, turn(1.0) @ at(13.75, 0, 1.72))
    p.slit(polar(13.2, 1.0, 1.86), polar(14.15, 1.0, 1.86), .17, .08)
    # Pipes from hub to hub, a junction box and cables. They differ from sector to sector.
    lane = 15.35 if seed % 2 else 13.4
    for i in range(2 + seed % 2):
        p.tube([polar(lane + .16 * i, a, 1.65 + .07 * (i % 2)) for a in (-h, -h / 2, 0, h / 2, h)], .06, "Bronze" if i % 2 else "Iron", 8)
    for a in (-5.2, 5.2):
        p.box((0, 0, 0), (.6, .10, .22), "Iron", .015, turn(a) @ at(lane + .15, 0, 1.68))
    a = r.choice((-5, -4.4, 5.2, 5.8))
    p.box((0, 0, 0), (r.uniform(.5, .9), .5, .42), "Steel", .04, turn(a) @ at(r.uniform(14.1, 14.7), 0, 1.6))
    p.lamp(polar(14.95, a, 1.82), size=.07)
    for _ in range(4):
        b = r.uniform(-h + 1, h - 1)
        p.hose(polar(r.uniform(13.2, 15.4), b, 1.6), polar(r.uniform(13.2, 15.4), b + r.uniform(-2.5, 2.5), 1.6), .30, .035, "Cable", 8, 5, (0, 0, 1))
    # Teeth on the outer rim run under the bronze band.
    for i in range(3):
        p.box((0, 0, 0), (.24, .42, 1.1), "Iron", .03, turn(-5 + 5 * i) @ at(16.2, 0, .9))
    return p.finish()


def band(seed):
    """The bronze band between the drive and the body, radius 16.05 to 17."""
    p = Part(f"Band{seed}", seed)
    r = random.Random(seed + 90)
    for i in range(3):
        a = -7.5 + 5 * i
        t = r.uniform(.0, .06)
        p.arc([(16.22, 1.9), (16.95, 1.9), (17.02, 2.95), (16.80, 3.22 + t), (16.38, 3.22 + t), (16.18, 3.0)], a + .10, a + 4.90, "Bronze", .035, 2)
        p.bolts([polar(x, b, 3.22 + t) for x in (16.48, 16.72) for b in (a + .5, a + 4.5)], radius=.035, height=.03)
    p.box((0, 0, 0), (.9, .30, .30), "Iron", .03, turn(7.3) @ at(16.6, 0, 3.2))
    return p.finish()


def collar(seed):
    """The standing ring around the opening, radius 10.5 to 12.6. Its inside faces the route."""
    p = Part(f"Collar{seed}", seed)
    r = random.Random(seed + 60)
    h = STEP / 2
    p.arc([(10.95, -2.3), (12.3, -2.3), (12.45, 1.7), (11.0, 1.7)], -h, h, "Iron", .04, 4)
    p.arc([(12.2, 1.2), (12.55, 1.2), (12.55, 2.35), (12.2, 2.35)], -h + .04, h - .04, "Steel", .035, 4)
    # Front: small sloped plates between ribs.
    for i in range(3):
        a = -h + 5 * i
        if r.random() > .10:
            p.arc([(11.05, 1.7), (12.18, 1.7), (12.18, 2.12), (11.72, 2.12), (11.05, 1.92)], a + .5, a + 4.5, "Steel", .03, 2)
        p.box((0, 0, 0), (1.45, .15, .55), "Steel", .025, turn(a) @ at(11.6, 0, 1.95))
        p.bolts([polar(x, a, 2.22) for x in (11.05, 11.6, 12.1)], radius=.04, height=.04)
        if r.random() < .5:
            p.box((0, 0, 0), (.35, .4, .22), "Iron", .025, turn(a + 2.5) @ at(r.uniform(11.3, 11.9), 0, 2.12))
    for x in (11.35, 11.52):
        p.tube([polar(x, a, 2.32) for a in (-h, -h / 2, 0, h / 2, h)], .05, "Iron", 7)
    # The inside of the opening: a floor of plates with ribs, seen beyond the glowing rail.
    for i in range(3):
        a = -h + 5 * i
        for z0, z1 in ((-2.2, -1.0), (-.9, .2), (.75, 1.6)):
            if r.random() > .08:
                p.arc([(10.95, z0), (10.95, z1), (10.78, z1), (10.78, z0)], a + .35, a + 4.65, "Steel", .025, 2)
        p.box((0, 0, 0), (.36, .20, 3.9), "Iron", .03, turn(a) @ at(10.78, 0, -.3))
    # The cradle of the rail.
    p.arc([(10.42, .15), (10.80, .15), (10.80, .62), (10.42, .62)], -h, h, "Steel", .03, 5)
    for a in (-5, 0, 5):
        p.box((0, 0, 0), (.42, .26, .66), "Iron", .03, turn(a) @ at(10.52, 0, .38))
    return p.finish()


def rail():
    p = Part("Rail")
    for i in range(3):
        a = -7.5 + 5 * i
        p.arc([(10.08, .16), (10.42, .16), (10.42, .60), (10.08, .60)], a + .05, a + 4.95, "Rail", .02, 6)
    return p.finish()


def vane():
    """Two blades of the ring that turns against the drive."""
    p = Part("Vane")
    p.arc([(12.48, 1.25), (12.72, 1.25), (12.72, 1.62), (12.48, 1.62)], -2.8125, 2.8125, "Bronze", .02, 2)
    for a in (-1.4, 1.4):
        f = turn(a) @ at(12.6, 0, 1.85) @ turn(24, "X")
        p.prism([(-.20, -.05), (.20, -.05), (.24, .06), (-.24, .06)], -.10, .55, "Steel", .015, f)
        p.box((0, .02, .5), (.42, .16, .07), "Bronze", .015, f)
    return p.finish()


def crown(seed, broken=False):
    """The lattice on the back of the ring, radius 21 to 23.4."""
    p = Part(f"Crown{seed}", seed)
    r = random.Random(seed + 5)
    h, n = SECTOR / 2, 5
    lift = lambda i, k: 22.95 + .32 * math.sin((i + k * n) * 1.1 + seed)
    for z in (-1.35, 1.35):
        for i in range(n):
            a, b = -h + SECTOR * i / n, -h + SECTOR * (i + 1) / n
            if broken and i in (2, 3) and z > 0:
                continue
            p.rod(polar(22.9, a, z), polar(22.9, b, z), .075, "Iron", 7)
            p.rod(polar(21.1, a, z), polar(22.9, b, z), .05, "Iron", 6)
            p.rod(polar(21.1, b, z), polar(22.9, a, z), .05, "Iron", 6)
            p.rod(polar(21.1, a, z), polar(22.9, a, z), .065, "Iron", 6)
    for i in range(n):
        a, b = -h + SECTOR * i / n, -h + SECTOR * (i + 1) / n
        if broken and i in (2, 3):
            continue
        p.rod(polar(22.9, a, -1.35), polar(22.9, a, 1.35), .055, "Iron", 6)
        p.rod(polar(22.9, a, -1.35), polar(22.9, b, 1.35), .04, "Iron", 5)
        p.box((0, 0, 0), (.24, .24, .26), "Steel", .02, turn(a) @ at(22.9, 0, 1.35))
    if broken:
        for a, x in ((-1.2, 22.4), (4.0, 22.7), (6.0, 22.1)):
            p.rod(polar(21.1, a, 1.2), polar(x, a + r.uniform(-2.5, 2.5), 1.2 + r.uniform(0, .8)), .055, "Iron", 6)
    return p.finish()


def loose():
    """A length of the lattice that has broken off and hangs from two cables."""
    p = Part("Loose")
    n, w = 5, .55
    for z in (-w, w):
        for y in (0, .95):
            p.rod((0, y, z), (4.6, y - (.35 if y else 0), z), .06, "Iron", 6)
        for i in range(n):
            x0, x1 = 4.6 * i / n, 4.6 * (i + 1) / n
            p.rod((x0, 0, z), (x1, .95 - .35 * (i + 1) / n, z), .04, "Iron", 5)
            p.rod((x1, 0, z), (x1, .95 - .35 * (i + 1) / n, z), .04, "Iron", 5)
    for i in range(n + 1):
        x = 4.6 * i / n
        p.rod((x, 0, -w), (x, 0, w), .04, "Iron", 5)
        p.rod((x, .95 - .35 * i / n, -w), (x, .95 - .35 * i / n, w), .04, "Iron", 5)
    p.prism([(.6, -.1), (2.4, .1), (2.2, 1.2), (1.3, .95), (.5, 1.1)], .62, .72, "Steel", .02)
    p.hose((4.4, 0, 0), (4.9, -2.2, .2), .3, .035, "Cable", 9, 5, (1, 0, 0))
    return p.finish()


MIRROR = Matrix.Scale(-1, 4, (1, 0, 0))


def gantry(seed, length, left=False):
    """A walkway that reaches into the opening along -X, with its root at 0. Y is up. The left one is mirrored."""
    p = Part(f"Gantry{seed}{'Left' if left else ''}", seed)
    p.frame = MIRROR if left else Matrix()
    r = random.Random(seed + 200)
    w = .55
    p.grating(-length, .5, -w, w, 0, .15)
    for z in (-w, w):
        # A lattice girder that gets thinner towards the end.
        n = max(4, round(length / .7))
        deep = lambda i: .22 + .62 * i / n
        for i in range(n):
            x0, x1 = -length + (length + .5) * i / n, -length + (length + .5) * (i + 1) / n
            p.beam((x0, -deep(i), z), (x1, -deep(i + 1), z), .07, None, "Iron", .008)
            p.rod((x0, -.05, z), (x1, -deep(i + 1), z), .03, "Iron", 5)
            p.rod((x1, -.05, z), (x1, -deep(i + 1), z), .035, "Iron", 5)
        p.railing((-length, .05, z), (.4, .05, z), .42, .52)
    p.railing((-length, .05, -w), (-length, .05, w), .42, .55, ends=False)
    for x in (-length + .2, -length * .45):
        p.rod((x, .45, w), (x, .80, w), .025, "Iron", 5)
        p.lamp((x, .80, w), (0, -.35, 1), .085)
    p.box((-length + .45, .27, -.1), (.42, .42, .38), "Yellow", .03)
    p.box((-length * .55, .2, -.28), (.6, .30, .3), "Steel", .03)
    # Cables hang below in loops of uneven length.
    for i in range(5):
        x = -length + .4 + length * .72 * i / 4
        p.hose((x, -.25, r.choice((-w, w))), (x + r.uniform(.5, 1.1), -.35, r.choice((-w, w))), r.uniform(.45, 1.25), .035, "Cable", 11, 6)
    return p.finish()


def platform(seed, wide, flight, left=False):
    """A balcony on the front of the body, wide metres long, with stairs up to the right, or to the left."""
    p = Part(f"Platform{seed}{'Left' if left else ''}", seed)
    p.frame = MIRROR if left else Matrix()
    p.grating(-wide / 2, wide / 2, 0, 1.1, 0, .16)
    p.railing((-wide / 2, .05, 1.1), (wide / 2, .05, 1.1))
    p.railing((-wide / 2, .05, 0), (-wide / 2, .05, 1.1), ends=False)
    n = max(2, round(wide / 1.3))
    for i in range(n + 1):
        x = -wide / 2 + wide * i / n
        p.beam((x, -.06, 1.0), (x, -.95, .02), .07, None, "Iron", .008)
        p.beam((x, -.07, 0), (x, -.07, 1.08), .08, None, "Iron", .008)
    for x in (-wide / 2 + .15, wide * .18):
        p.rod((x, .45, 1.1), (x, .85, 1.1), .025, "Iron", 5)
        p.lamp((x, .85, 1.1), (0, -.3, 1), .10)
    p.box((-wide * .22, .45, .10), (.62, .86, .16), "Steel", .02)       # A door in its frame.
    p.box((-wide * .22, .42, .17), (.46, .74, .05), "Yellow", .015)
    p.box((wide * .22, .26, .25), (.7, .44, .36), "Steel", .03)
    if flight:
        p.stairs((wide / 2 - .1, 0, .55), (wide / 2 + flight, flight * .95, .55), .55)
        p.grating(wide / 2 + flight - .05, wide / 2 + flight + .8, .1, 1.05, flight * .95, .16)
        p.railing((wide / 2 + flight, flight * .95 + .05, 1.05), (wide / 2 + flight + .8, flight * .95 + .05, 1.05))
    return p.finish()


def cast(p, x0, x1, back, front, low, top, lean, r, broken=False):
    """A battered block of concrete from x0 to x1, cast in lifts. Its front leans back by lean metres
    for each metre of height. A broken one ends in a torn edge with bars that stick out."""
    y = low
    side = turn(90, "Y")
    p.prism([(-front + .12, low), (-back, low), (-back, top - .1), (-front + .12 + lean * (top - low), top - .1)], x0 + .10, x1 - .10, "Concrete", 0, side, tone=.3)
    while y < top - .05:
        high = min(r.uniform(.95, 1.35), top - y)
        if top - y - high < .4:
            high = top - y
        a, b = lean * (y - low), lean * (y + high - low)
        last = y + high > top - .05
        if last and broken:
            n = max(4, int((x1 - x0) / .55))
            jag = [(x1 - (x1 - x0) * i / n, y + high * r.uniform(.15, 1.0)) for i in range(n + 1)]
            p.prism([(x0, y), (x1, y)] + jag, back, front - b, "Concrete", .05)
            for _ in range(int((x1 - x0) * 1.6)):
                x = r.uniform(x0 + .1, x1 - .1)
                q = Vector((x, y + high * .35, front - b - r.uniform(.1, .5)))
                p.rod(q, q + Vector((r.uniform(-.18, .18), high * r.uniform(.5, .95), r.uniform(-.1, .35))), .02, "Bronze", 4)
        else:
            f = -front + .03 * r.random()
            p.prism([(f + a, y + .035), (-back, y + .035), (-back, y + high), (f + b, y + high)], x0 + .3 * a, x1 - .3 * a, "Concrete", .055, side)
        # Holes of the shuttering, in rows.
        for i in range(int((x1 - x0) / 1.3)):
            x = x0 + .3 * a + .65 + 1.3 * i
            if x < x1 - .3 * a - .3 and not (last and broken):
                p.bolt((x, y + high / 2, front - (a + b) / 2 - .015), .05, .03, (0, 0, 1), "Iron", 6)
        y += high


def buttress(p, x, w, back, front, low, top, r):
    """A sloping pier in two steps in front of a wall."""
    side = turn(90, "Y")
    mid = low + (top - low) * .62
    p.prism([(-front, low), (-back, low), (-back, mid), (-back - (front - back) * .52, mid)], x - w / 2, x + w / 2, "Concrete", .07, side)
    p.prism([(-back - (front - back) * .46, mid), (-back, mid), (-back, top), (-back - (front - back) * .16, top)], x - w * .40, x + w * .40, "Concrete", .06, side)
    p.box((x, mid + .06, back + (front - back) * .25), (w * 1.12, .14, (front - back) * .56), "Concrete", .03)


def foot(side):
    """The foundation of one side in the space of the ring. side = -1 left, 1 right."""
    p = Part("FootLeft" if side < 0 else "FootRight", 3)
    r = random.Random(77 + side)
    low = GROUND - 2.0
    if side < 0:
        p.frame = MIRROR  # Built for the right, mirrored for the left.
    grow = 1 if side < 0 else 1.18
    # From the opening outwards the blocks climb in steps, then fall again.
    cast(p, 4.4, 7.4, .4, 4.6, low, -8.35, .10, r, True)
    cast(p, 6.8, 10.4, -3.6, 5.6, low, -7.45, .16, r, side > 0)
    cast(p, 9.9, 16.2, 2.0, 8.0, low, -6.35, .22, r)                       # Carries the pistons.
    cast(p, 13.4, 20.4 * grow, -4.2, 5.2, low, -4.75, .13, r)
    cast(p, 19.6 * grow, 25.2 * grow, -3.4, 4.3, low, -6.2, .18, r, True)
    cast(p, 9.0, 21.0, -5.4, -3.2, low, -5.6, .10, r)
    for x, w, back, front, top in ((8.4, .85, 4.6, 7.9, -7.3), (10.8, 1.0, 6.6, 10.4, -6.7), (15.4, 1.0, 6.6, 10.2, -6.6), (17.6, 1.15, 4.0, 8.0, -5.3),
                                   (19.9 * grow, 1.05, 3.9, 7.4, -5.2), (22.4 * grow, .95, 3.0, 6.4, -6.5)):
        buttress(p, x, w, back, front, low, top, r)
    # Fallen pieces, half in the sand.
    for _ in range(16):
        x, z, k = r.uniform(4.6, 24), r.uniform(6.6, 11.5), r.uniform(.25, 1.0)
        f = at(x, GROUND + r.uniform(-.15, .4 * k), z) @ turn(r.uniform(0, 360), "Y") @ turn(r.uniform(-38, 38), "X")
        n = r.randint(5, 7)
        outline = [(k * r.uniform(.6, 1.1) * math.cos(math.tau * i / n), k * r.uniform(.5, .9) * math.sin(math.tau * i / n)) for i in range(n)]
        p.prism(outline, -k * .4, k * .4, "Concrete", .05, f, k * .12)
        if r.random() < .5:
            p.rod(f @ Vector((0, 0, 0)), f @ Vector((k * 1.6, r.uniform(-.3, .3), .2)), .02, "Bronze", 4)
    # Steel saddles hold the ring.
    for z in (-2.7, 0, 2.7):
        p.arc([(21.0, z - .5), (22.2, z - .5), (22.2, z + .5), (21.0, z + .5)], -46, -13, "Steel", .05, 7)
        for a in (-40, -31, -22):
            p.box((0, 0, 0), (1.6, .35, 1.3), "Iron", .04, turn(a) @ at(22.4, 0, z))
    # Doors, vents, pipes and a ladder.
    for x, y, z in ((12.9, -7.75, 7.42), (18.7, -7.2, 4.92)):
        p.box((x, y, z - .25), (1.15, 1.6, .5), "Steel", .04)
        p.box((x, y - .05, z + .02), (.80, 1.25, .08), "Yellow", .02)
        p.box((x, y + .95, z + .20), (1.3, .08, .6), "Steel", .02)
        p.lamp((x, y + 1.15, z), (0, -.4, 1), .11)
    for x, y, z in ((14.4, -7.2, 7.35), (21.6 * grow, -7.7, 3.95)):
        p.box((x, y, z - .1), (1.3, .8, .3), "Iron", .03)
        for i in range(5):
            p.box((x, y - .30 + .15 * i, z + .07), (1.15, .05, .12), "Steel", .01, None)
    for i, x in enumerate((9.35, 9.6, 16.7, 17.0)):
        zf, top = (5.3, 5.3, 5.0, 5.0)[i], (-7.3, -7.3, -4.6, -4.6)[i]
        p.pipe([(x, top + .2, zf - 1.6), (x, top + .2, zf + .15), (x, GROUND - .4, zf + .55)], .085, "Bronze" if i % 2 else "Iron", 8, .3)
    for i in range(12):
        p.rod((11.75, -8.9 + .22 * i, 7.86 - .05 * i), (12.15, -8.9 + .22 * i, 7.86 - .05 * i), .018, "Yellow", 5)
    # Two pistons push the ring upright, each as thick as a house.
    for dx in (-.80, .80):
        top = polar(18.7, -25, 3.3)
        p.piston((13.6 + dx, -5.9, 6.35), (top.x - 2.2 + dx, top.y + 2.4, top.z), .46, .50, "Steel", 20)
        p.box((13.6 + dx, -6.15, 6.35), (1.15, .5, 1.25), "Steel", .05)
        p.box((0, 0, 0), (1.0, 1.1, 1.0), "Steel", .06, at(top.x - 2.2 + dx, top.y + 2.4, top.z - .35))
    # Floors with railings on the plinth and on the high block, and stairs between them.
    p.grating(10.0, 16.2, 7.0, 7.9, -6.25, .18)
    p.railing((10.0, -6.2, 7.9), (16.2, -6.2, 7.9))
    p.railing((10.0, -6.2, 7.0), (10.0, -6.2, 7.9), ends=False)
    p.railing((16.6, -4.7, 4.1), (20.2 * grow, -4.7, 4.1))
    p.railing((7.0, -7.4, 5.0), (9.8, -7.4, 5.0))
    p.stairs((9.9, -6.25, 7.3), (7.9, -7.45, 5.6), .5, (.5, 0, .85))
    for x, y, z in ((10.4, -6.2, 7.9), (13.4, -6.2, 7.9), (16.0, -6.2, 7.9), (18.4, -4.7, 4.1), (7.6, -7.4, 5.0)):
        p.rod((x, y + .4, z), (x, y + .85, z), .025, "Iron", 5)
        p.lamp((x, y + .85, z), (0, -.35, 1), .11)
    p.frame = Matrix()
    return p.finish()


def mast(bent=False):
    p = Part("MastBent" if bent else "Mast")
    for x, z in ((-.35, -.35), (.35, -.35), (.35, .35), (-.35, .35)):
        p.rod((x, -1, z), (x * .35, 3.6, z * .35), .035, "Iron", 5)
    for i in range(7):
        k, m = 1 - .65 * (i + .6) / 7.2, i * .62 - .7
        for x, z, u, v in ((-1, -1, 1, -1), (1, -1, 1, 1), (1, 1, -1, 1), (-1, 1, -1, -1)):
            p.rod((x * .35 * k, m, z * .35 * k), (u * .35 * k * .94, m + .6, v * .35 * k * .94), .02, "Iron", 4)
    if bent:
        p.tube([(0, 3.3, 0), (.05, 4.1, 0), (.35, 4.7, .05), (1.0, 4.95, .1), (1.75, 4.6, .15), (2.2, 3.9, .15)], .028, "Iron", 5)
        p.hose((.35, 4.7, 0), (.36, .2, .3), .25, .012, "Cable", 9, 4, (1, 0, .3))
    else:
        p.rod((0, 3.4, 0), (0, 6.2, 0), .03, "Iron", 5, .012)
    p.rod((.25, 3.4, 0), (.25, 5.0, 0), .02, "Iron", 5, .01)
    p.box((0, 2.1, .3), (.5, .6, .25), "Steel", .03)
    p.lamp((0, 3.65, .1), (0, .3, 1), .10)
    return p.finish()


def plan():
    """(part, matrix, group). group 0 stands, 1 is the drive, 2 the vanes."""
    kinds = ["armour", "works", "armour", "blocks", "works", "armour"]
    bodies = [body(i, kind) for i, kind in enumerate(kinds)]
    torn = body(9, "broken")
    out = []
    # Sector 0 lies to the right, then counterclockwise. The torn one is at the upper right.
    order = [2, 0, None, 5, 3, 0, 4, 3, 1, 2, 4, 5, 1, 0, 1, 5]
    for i, which in enumerate(order):
        ob = torn if which is None else bodies[which]
        out.append((ob, turn(SECTOR * (i + .5)), 0))
    drives = [drive(i) for i in range(6)]
    out += [(drives[i % 6], turn(STEP * i), 1) for i in range(24)]
    bands, collars = [band(i) for i in range(3)], [collar(i) for i in range(4)]
    glow, blade = rail(), vane()
    for i in range(24):
        out.append((bands[(i * 5 + i // 3) % 3], turn(STEP * i), 0))
        out.append((collars[(i * 3 + i // 4) % 4], turn(STEP * i + 7.5), 0))
        out.append((glow, turn(STEP * i), 0))
    out += [(blade, turn(5.625 * i), 2) for i in range(64)]
    crowns, gone = [crown(i) for i in range(3)], crown(8, True)
    for i in range(16):
        if i in (4, 6, 11, 12):
            continue  # The counterweights stand free. Under the ground there is none.
        out.append((gone if i in (3, 7) else crowns[i % 3], turn(SECTOR * (i + .5)), 0))
    # Walkways into the opening, from the left and from the right.
    out += [(gantry(0, 4.6, True), at(-9.4, 4.0, 1.5), 0), (gantry(1, 3.4, True), at(-10.1, -1.9, 1.7), 0),
            (gantry(2, 4.4), at(10.3, .3, 1.6), 0), (gantry(3, 3.5), at(6.6, 8.3, 1.7), 0)]
    small, tall = platform(1, 2.6, 0), platform(2, 3.4, 1.9)
    for ob, x, y in ((platform(0, 4.6, 2.6), 17.6, 1.9), (tall, 16.4, -2.4), (small, 19.0, 6.6), (platform(3, 4.2, 2.2, True), -17.4, -2.6), (tall, -18.2, 2.6),
                     (small, -16.7, 7.4), (small, -13.4, 12.0), (small, 12.4, 13.4)):
        out.append((ob, at(x, y, FRONT - .15), 0))
    out += [(foot(-1), Matrix(), 0), (foot(1), Matrix(), 0)]
    tower, leaning, lost = mast(), mast(True), loose()
    out += [(tower, at(16.4, 15.8, .5), 0), (tower, at(-19.2, 11.6, -.6) @ Matrix.Scale(.7, 4), 0),
            (leaning, at(-7.2, 21.9, -.6) @ turn(9) @ Matrix.Scale(.85, 4), 0),
            (lost, at(10.4, 19.6, .9) @ turn(-52) @ turn(16, "X"), 0)]
    return out


def shade(objects, rays=40, reach=5.0):
    """Bakes how much open sky each corner sees into the red channel."""
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.samples = rays
    scene.world = scene.world or bpy.data.worlds.new("w")
    scene.world.light_settings.distance = reach
    for ob in objects:
        me = ob.data
        ao = me.color_attributes.new("AO", "BYTE_COLOR", "CORNER")
        me.color_attributes.active_color = ao
        bpy.ops.object.select_all(action="DESELECT")
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.bake(type="AO", target="VERTEX_COLORS")
        look, open_sky = me.color_attributes["Look"].data, me.color_attributes["AO"].data
        # Corners that share a place and a normal share one value. The noise of the bake would split
        # them, which doubles the file and stops the importer from making simpler versions.
        groups = {}
        for i, loop in enumerate(me.loops):
            n = me.corner_normals[i].vector
            groups.setdefault((loop.vertex_index, round(n.x, 2), round(n.y, 2), round(n.z, 2)), []).append(i)
        for corners in groups.values():
            value = round(sum(open_sky[i].color[0] for i in corners) / len(corners) * 32) / 32
            for i in corners:
                c = look[i].color
                look[i].color = (value, c[1], c[2], c[3])
        me.color_attributes.remove(me.color_attributes["AO"])
        me.color_attributes.active_color = me.color_attributes["Look"]


def clay(path, eye, target, lens_v, size=(1280, 720)):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.samples = 24
    scene.cycles.use_denoising = True
    scene.render.resolution_x, scene.render.resolution_y = size
    cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
    scene.collection.objects.link(cam)
    cam.data.sensor_fit = "VERTICAL"
    cam.data.angle = math.radians(lens_v)
    cam.data.clip_end = 900
    cam.matrix_world = along(eye, tuple(2 * Vector(eye) - Vector(target)))
    scene.camera = cam
    sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
    sun.data.energy = 3
    sun.data.angle = .02
    sun.matrix_world = along((0, 0, 0), (.5, .75, .75))
    scene.collection.objects.link(sun)
    world = scene.world or bpy.data.worlds.new("w")
    scene.world = world
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (.55, .6, .7, 1)
    world.node_tree.nodes["Background"].inputs[1].default_value = .55
    scene.view_settings.view_transform = "AgX"
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)


def export(placed, names, target, bake=True):
    """Places (part, matrix, group) below one empty node for each group and writes a GLB."""
    parts = list(dict.fromkeys(ob for ob, _, _ in placed))
    total = {ob: sum(len(p.vertices) - 2 for p in ob.data.polygons) for ob in parts}
    for ob in parts:
        print(f"{ob.name:14} {total[ob]:7} triangles x {sum(1 for o, _, _ in placed if o is ob)}")
    print("all placed", sum(total[o] for o, _, _ in placed), "unique", sum(total.values()))
    groups = [bpy.data.objects.new(n, None) for n in names]
    for g in groups:
        bpy.context.collection.objects.link(g)
    used = set()
    for i, (ob, m, group) in enumerate(placed):
        copy = ob
        if ob in used:
            copy = bpy.data.objects.new(f"{ob.name}.{i:03}", ob.data)
            bpy.context.collection.objects.link(copy)
        used.add(ob)
        copy.matrix_world = m
        copy.parent = groups[group]
    bpy.context.view_layer.update()
    # Each part is shaded in the place where its first copy stands, between its neighbours.
    if bake:
        shade(parts)
    if target != "-":
        bpy.ops.export_scene.gltf(filepath=target, export_format="GLB", export_yup=False, export_animations=False, export_materials="EXPORT",
                                  export_vertex_color="ACTIVE", export_active_vertex_color_when_no_material=True, export_normals=True, export_tangents=False)


def main():
    words = [w for w in sys.argv[sys.argv.index("--") + 1:] if not w.startswith("--")]
    target, picture = words[0], words[1] if len(words) > 1 else None
    bpy.ops.wm.read_factory_settings(use_empty=True)
    export(plan(), ["Stand", "Drive", "Vanes"], target, "--fast" not in sys.argv)
    if picture:
        lift = Vector((0, 9, 0))
        eye = Vector((29.5, 6, 75.5))
        clay(picture, eye - lift, eye - lift + 81 * Vector((-math.sin(.572), (8.15 - 6) / 81, -math.cos(.572))), 35.2)


if __name__ == "__main__":
    main()
