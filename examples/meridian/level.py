# SPDX-License-Identifier: MIT
"""Meridian's building, for Blender 5.1. blender -b --factory-startup -P level.py -- GAME_FOLDER

Writes levels/meridian.glb (lamps, survey cameras and the arrival point) and models/site.glb (the building).
Metres, Y up. The arrival gate is at +Z, the solar chamber at -Z and the terrace beyond it."""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import *
from mathutils import Vector

game = sys.argv[sys.argv.index('--') + 1]
clear()

FLOOR = .42             # The chamber floor. main.cpp holds the same ramp.
RAMP = (2.3, .5)        # The ramp rises from the first z to the second.
STONE, PAVE, DARK, COPPER, BRASS = 'Travertine', 'Paving', 'Basalt', 'Verdigris', 'Brass'
IRON, RED, LAMP, SUN, LINE = 'Iron', 'Plaster', 'Lantern', 'Sundisc', 'Filament'
CLOTH, BRAID, LEAF, WINE, SHADE = 'Pennant', 'Braid', 'Foliage', 'Velvet', 'Shade'
M = {
    STONE: material(STONE, (.86, .94, 1.0), 1.0, 0, maps='travertine'),
    PAVE: material(PAVE, (.375, .405, .42), .52, 0, maps='travertine', bump=.7),
    DARK: material(DARK, (.060, .064, .072), .42, 0, maps='travertine', bump=.25),
    COPPER: material(COPPER, (1, 1, 1), 1.0, 1, maps='verdigris'),
    BRASS: material(BRASS, (.80, .50, .185), .95, 1, maps='brass'),
    IRON: material(IRON, (.030, .028, .027), 1.25, .55, maps='brass'),
    RED: material(RED, (.62, .20, .30), .82, 0, maps='plaster'),
    LAMP: material(LAMP, (.9, .72, .45), .35, 0, glow=(9.0, 4.6, 1.55), lamp='lantern-glow.png'),
    SUN: material(SUN, (.95, .80, .58), .4, 0, glow=(1.5, .98, .52)),
    LINE: material(LINE, (.85, .55, .2), .4, 0, glow=(.12, .06, .015)),
    CLOTH: material(CLOTH, (.50, .060, .010), .90, 0, maps='velvet', double=True),
    SHADE: material(SHADE, (0, 0, 0), 1, double=True),
    BRAID: material(BRAID, (.78, .43, .12), .55, .75, maps='velvet', double=True),
    WINE: material(WINE, (.23, .018, .022), .95, 0, maps='velvet', double=True),
    LEAF: material(LEAF, (1, 1, 1), .8, 0, maps='leaf', cutout=True, double=True),
}
TILE = {STONE: 2.0, PAVE: 2.0, DARK: 2.0, COPPER: 2.0, BRASS: .9, IRON: .9, RED: 2.5, CLOTH: .55, BRAID: .3, WINE: .55}
made = []


def done(part, **more):
    made.append(part.finish(M, TILE, **more))
    return made[-1]


def copies(ob, places):
    """The first copy moves the object itself. The rest share its mesh, so they cost no vertices."""
    for k, (x, y, z, turn) in enumerate(places):
        c = ob if k == 0 else bpy.data.objects.new(f'{ob.name}{k}', ob.data)
        if k:
            bpy.context.scene.collection.objects.link(c)
        c.location, c.rotation_euler[2] = pos((x, y, z)), turn


# ---- Reusable pieces -------------------------------------------------------------------------------

def slab(p, m, x0, x1, z0, z1, y=0., gap=.0055, drop=.018, tint=None, grain='x', rise=.0016):
    """One paving stone: a worn, very slightly tilted top with a chamfer into the joint."""
    x0, x1, z0, z1 = x0 + gap, x1 - gap, z0 + gap, z1 - gap
    q = min(.016, (x1 - x0) * .2, (z1 - z0) * .2)
    nx, nz = max(1, round((x1 - x0) / .62)), max(1, round((z1 - z0) / .62))
    lift = [p.rng.uniform(-rise, rise) for _ in range(4)]
    ou, ov = p.shift()

    def at(a, b, down):
        h = (lift[0] * (1 - a) + lift[1] * a) * (1 - b) + (lift[2] * (1 - a) + lift[3] * a) * b
        inset = 0 if down else q
        return (x0 + inset + (x1 - x0 - 2 * inset) * a, y + (h - drop if down else h), z0 + inset + (z1 - z0 - 2 * inset) * b)
    vs = [at(i / nx, j / nz, False) for j in range(nz + 1) for i in range(nx + 1)]
    fs = [[j * (nx + 1) + i, (j + 1) * (nx + 1) + i, (j + 1) * (nx + 1) + i + 1, j * (nx + 1) + i + 1]
          for j in range(nz) for i in range(nx)]
    edge = [(i, 0) for i in range(nx)] + [(nx, j) for j in range(nz)] + [(i, nz) for i in range(nx, 0, -1)] + [(0, j) for j in range(nz, 0, -1)]
    first = len(vs)
    vs += [at(i / nx, j / nz, True) for i, j in edge]
    for k, (i, j) in enumerate(edge):
        i2, j2 = edge[(k + 1) % len(edge)]
        fs.append([j * (nx + 1) + i, j2 * (nx + 1) + i2, first + (k + 1) % len(edge), first + k])
    chart = (lambda v: (v[0] + ou, v[2] + ov)) if grain == 'x' else (lambda v: (v[2] + ou, v[0] + ov))
    p.add(m, vs, fs, [[chart(vs[i]) for i in f] for f in fs], tint or p.shade(.50, .09))


def paving(p, x0, x1, z0, z1, y=0., row=.92, wide=(1.1, 1.75), m=PAVE):
    """Rows of slabs with broken joints between two lines."""
    rows = max(1, round((z1 - z0) / row))
    step = (z1 - z0) / rows
    for j in range(rows):
        x = x0
        while x1 - x > .01:
            w = p.rng.uniform(*wide)
            if x == x0 and j % 2:
                w *= .55
            if x1 - (x + w) < wide[0] * .5:
                w = x1 - x
            slab(p, m, x, x + w, z0 + j * step, z0 + (j + 1) * step, y)
            x += w


def bed(p, x0, x1, z0, z1, y):
    p.add(DARK, [(x0, y, z0), (x0, y, z1), (x1, y, z1), (x1, y, z0)], [[0, 1, 2, 3]], [[(x0, z0), (x0, z1), (x1, z1), (x1, z0)]], (.22, .20, .18))


def ashlar(p, m, x0, x1, y0, y1, z, depth=.12, course=.62, wide=1.35, skip='-z', openings=None, face=None):
    """Courses of dressed stone on a wall that looks along +Z. face(p) can bend it onto another wall."""
    rows = max(1, round((y1 - y0) / course))
    h = (y1 - y0) / rows
    for j in range(rows):
        x, first = x0, True
        while x1 - x > .01:
            w = p.rng.uniform(.8, 1.2) * wide * (.5 if first and j % 2 else 1)
            first = False
            if x1 - (x + w) < wide * .35:
                w = x1 - x
            y = y0 + j * h
            if not openings or not openings(x, x + w, y, y + h):
                p.box(m, (x + w / 2, y + h / 2, z - depth / 2 + p.rng.uniform(-.004, .003)), (w - .007, h - .007, depth), .011,
                      p.shade(.15, .05), warp=face, skip=skip)
            x += w


def leaf(p, m, base, turn, high, wide, curl, thick=.012):
    """An acanthus leaf that leans on the bell of a capital and curls over at the tip."""
    c, s = cos(turn), sin(turn)

    def f(u, v):
        a = (u - .5) * 2
        lobes = 1 - .16 * abs(sin(v * pi * 3.5))
        w = wide * sin(pi * min(1, .16 + v * .86)) ** .7 * lobes
        lean = curl * v ** 3.2
        y = high * (v - .30 * max(0, v - .72) ** 1.2 * 3.2)
        out = base[0] + lean + .02 * (1 - a * a) + .010 * abs(sin(a * pi * 2.5))
        side = a * w
        return (base[1] + out * s + side * c, base[2] + y, base[3] + out * c - side * s)
    p.sheet(m, f, 4, 6, uv=lambda a, b: (a * wide * 2, b * high), both=True)


def volute(p, m, base, turn, r=.085):
    c, s = cos(turn), sin(turn)
    pts, rad = [], []
    for i in range(16):
        t = i / 15
        a = -pi * .55 + t * tau * 1.45
        q = r * (1 - t * .80)
        out, y = base[0] + q * cos(a), base[2] + q * sin(a) * 1.05
        pts.append((base[1] + out * s, y, base[3] + out * c))
        rad.append(.028 - .015 * t)
    p.tube(m, pts, rad, 6)


def column(name, high, r=.36, places=()):
    """Drums with entasis on an Attic base, a leaf capital and brass bands."""
    p = Part(name, 5)
    n = 28
    p.box(STONE, (0, .07, 0), (r * 2.62, .14, r * 2.62), .016, skip='-y')
    p.ring(BRASS, (0, .215, 0), r * 1.24, rect(.05, .145, .014), n)
    p.lathe(STONE, (0, 0, 0), rounded([(r * 1.10, .13), (r * 1.29, .14, .05), (r * 1.29, .28, .05), (r * 1.13, .31, .01), (r * 1.08, .36, .04),
                                       (r * 1.18, .41, .03), (r * 1.18, .47, .03), (r * 1.05, .50)], .02, 3), n)
    for y, w, t in ((.535, .035, .075), (.70, .022, .045)):
        p.ring(BRASS, (0, y, 0), r * 1.035, rect(w, t, .010), n)
    top = high - .74
    drums = max(3, round((top - .48) / .74))
    for k in range(drums):
        a, b = .48 + (top - .48) * k / drums, .48 + (top - .48) * (k + 1) / drums

        def wide(y):
            t = (y - .48) / (top - .48)
            return r * (1.0 + .035 * sin(pi * min(1, t * 1.15)) - .15 * t ** 1.5)
        prof = [(wide(a) - .011, a), (wide(a), a + .010)] + [(wide(a + (b - a) * q), a + (b - a) * q) for q in (.33, .66)] + [(wide(b), b - .010), (wide(b) - .011, b)]
        p.lathe(STONE, (0, 0, 0), prof, n, p.shade(.20, .07), spin=k * 1.7)
    soil = [p.rng.uniform(0, tau) for _ in range(6)]
    for i, (x, y, z) in enumerate(p.v):  # Dirt climbs from the floor in tongues, and rain leaves streaks under the capital.
        if p.slots[0] != STONE:
            break
        a = atan2(z, x)
        tongue = .5 + .25 * sin(3 * a + soil[0]) + .25 * sin(7 * a + soil[1])
        foot = max(0, 1 - y / (.55 + .75 * tongue)) ** .8
        streak = max(0, sin(5 * a + soil[2]) * sin(11 * a + soil[3])) * max(0, 1 - (top - y) / 1.6) if y < top else 0
        k = 1 - .50 * foot - .30 * streak - .10 * p.rng.random()
        c = p.c[i]
        p.c[i] = (c[0] * k, c[1] * k * (1 - .04 * foot), c[2] * k * (1 - .12 * foot))
    q = r * .85
    p.ring(BRASS, (0, top + .03, 0), q + .008, round_section(.036, 8), n)
    p.lathe(STONE, (0, top, 0), rounded([(q - .02, .05), (q - .02, .30, .1), (q + .02, .44, .1), (q + .14, .60, .05)], .1, 4), n, (.90, .88, .86))
    for k in range(8):
        leaf(p, STONE, (q - .02, 0, top + .06, 0), k * pi / 4, .30, .135, .12)
        leaf(p, STONE, (q - .02, 0, top + .08, 0), (k + .5) * pi / 4, .47, .125, .15)
    for k in range(4):
        for s in (-1, 1):
            volute(p, STONE, (q + .20, 0, high - .235, 0), pi / 4 + k * pi / 2 + s * .10)
        volute(p, BRASS, (q + .07, 0, high - .19, 0), k * pi / 2, .055)
    a = q + .27
    p.box(STONE, (0, high - .10, 0), (a * 1.72, .055, a * 1.72), .012)
    p.box(STONE, (0, high - .035, 0), (a * 1.92, .085, a * 1.92), .018)
    ob = done(p)
    copies(ob, [(x, y, z, 0) for x, y, z in places])
    return ob


def lantern(name, places, stem=.78):
    """An octagonal iron lantern on a cast pedestal. The glass burns brightest around its wick."""
    p = Part(name, 9)
    e = pi / 8
    foot = [(.30, 0), (.30, .07), (.265, .10), (.265, .16), (.20, .20), (.155, .27), (.125, .36), (.112, stem - .14), (.13, stem - .10),
            (.175, stem - .06), (.175, stem - .02), (.235, stem + .02), (.235, stem + .07), (.20, stem + .09), (0, stem + .09)]
    p.lathe(IRON, (0, 0, 0), foot, 8, start=e)
    p.ring(BRASS, (0, .185, 0), .222, rect(.03, .028, .006), 16)
    p.ring(BRASS, (0, stem - .08, 0), .150, rect(.03, .030, .006), 16)
    a, b = stem + .09, stem + .52
    p.lathe(LAMP, (0, 0, 0), [(.150, a), (.185, b)], 8, start=e)
    first = len(p.uv) - 8
    for k in range(8):  # One picture of the flame on each pane.
        p.uv[first + k] = [(0, 0), (1, 0), (1, 1), (0, 1)]
    for k in range(8):
        t = e + k * pi / 4
        p.tube(IRON, [(.158 * sin(t), a - .01, .158 * cos(t)), (.195 * sin(t), b + .01, .195 * cos(t))], .0135, 6)
    p.lathe(IRON, (0, 0, 0), [(.172, a + .0), (.172, a + .035), (.15, a + .035)], 8, start=e)
    p.lathe(IRON, (0, 0, 0), [(.19, b - .03), (.215, b - .02), (.27, b + .005), (.27, b + .035), (.225, b + .06), (.13, b + .15), (.105, b + .16), (.105, b + .195),
                              (.125, b + .205), (.06, b + .25), (.022, b + .275)], 8, start=e)
    p.lathe(BRASS, (0, b + .27, 0), [(.018, 0), (.034, .02), (.034, .045), (.012, .065), (.006, .11), (0, .125)], 10)
    ob = done(p, crease=40)
    copies(ob, places)
    return ob


def medallion(p, z, y=0., r=1.46, m=PAVE):
    """An inlaid compass between the brass rails."""
    n = 64
    for k in range(12):
        a0, a1 = tau * k / 12, tau * (k + 1) / 12
        def wedge(u, v, a0=a0, a1=a1):
            q, t = .36 + (r - .14 - .36) * (1 - v), a0 + .004 / (.36 + v) + (a1 - a0 - .008) * u
            return (q * sin(t), y + .004, z + q * cos(t))
        p.sheet(m, wedge, 4, 3, uv=lambda u, v, k=k: (u * .6 + k * .7, v * .9 + k * .31), tint=p.shade(.4, .07))
    p.lathe(DARK, (0, y, z), [(r, .0045), (r - .14, .0045)], n)
    for q in (r + .012, r - .14):
        p.ring(BRASS, (0, y + .003, z), q, [(.016, -.004), (.013, .004), (-.013, .004), (-.016, -.004)], n)
    for k in range(12):
        t = tau * k / 12
        p.rivet(BRASS, (( r - .065) * sin(t), y + .004, z + (r - .065) * cos(t)), (0, 1, 0), .030, 10, .22)
    p.ring(BRASS, (0, y + .003, z), .36, [(.016, -.004), (.013, .004), (-.013, .004), (-.016, -.004)], 40)
    p.lathe(DARK, (0, y, z), [(.35, .0045), (0, .0045)], 32)
    for k in range(8):
        t, long = tau * k / 8, .33 if k % 2 == 0 else .21
        side = .045 if k % 2 == 0 else .032
        d, s = (sin(t), cos(t)), (cos(t), -sin(t))
        for q in (-1, 1):
            a = (0, y + .013, z)
            b = (d[0] * long, y + .006, z + d[1] * long)
            c = ((d[0] + s[0] * q * .9) * side, y + .006, z + (d[1] + s[1] * q * .9) * side)
            tri = [a, b, c] if q > 0 else [a, c, b]
            p.add(BRASS, tri, [[0, 1, 2]], [[(0, 0), (.1, 0), (.1, .2)]])


def rail(p, x, z0, z1, y=0., lift=None):
    """A dark strip with raised brass edges and a plate at every joint. It leads from the gate to the lens."""
    lift = lift or (lambda z: y)
    steps = max(1, round((z1 - z0) / .9))
    for a in range(steps):
        za, zb = z0 + (z1 - z0) * a / steps, z0 + (z1 - z0) * (a + 1) / steps
        ya, yb = lift(za) + .003, lift(zb) + .003
        p.add(DARK, [(x - .16, ya, za), (x - .16, yb, zb), (x + .16, yb, zb), (x + .16, ya, za)], [[0, 1, 2, 3]], [[(x, za), (x, zb), (x + .32, zb), (x + .32, za)]], p.shade(.3))
        for s in (-1, 1):
            c = x + s * .165
            p.add(BRASS, [(c - .021, ya - .004, za), (c - .015, ya + .007, za), (c + .015, ya + .007, za), (c + .021, ya - .004, za),
                          (c - .021, yb - .004, zb), (c - .015, yb + .007, zb), (c + .015, yb + .007, zb), (c + .021, yb - .004, zb)],
                  [[0, 4, 5, 1], [1, 5, 6, 2], [2, 6, 7, 3]],
                  [[(0, za), (0, zb), (.02, zb), (.02, za)], [(.02, za), (.02, zb), (.05, zb), (.05, za)], [(.05, za), (.05, zb), (.07, zb), (.07, za)]])
    k = z0 + .67
    while k < z1 - .2:
        p.box(BRASS, (x, lift(k) + .006, k), (.17, .020, .20), .006, skip='-y')
        for s in (-1, 1):
            p.rivet(BRASS, (x + s * .055, lift(k) + .016, k), (0, 1, 0), .011, 6, .5)
        k += 1.35


def parapet(p, a, b, posts=(), y=0.):
    """A low wall from a to b (x, z) with a plinth, sunk panels and a capping stone. The terrace is on its right."""
    ax, az, bx, bz = *a, *b
    length = hypot(bx - ax, bz - az)
    dx, dz = (bx - ax) / length, (bz - az) / length

    def lay(q):  # (along, up, across) to world. Across is positive towards the terrace.
        return (ax + dx * q[0] - dz * q[2], y + q[1], az + dz * q[0] + dx * q[2])

    def run(t0, t1):
        parts = max(1, round((t1 - t0) / 1.25))
        w = (t1 - t0) / parts
        for k in range(parts):
            c = t0 + (k + .5) * w
            p.box(STONE, (c, .08, 0), (w - .006, .16, .56), .014, p.shade(.18, .05), warp=lay, skip='-y')
            p.box(STONE, (c, .40, 0), (w - .006, .48, .42), .012, p.shade(.18, .05), warp=lay, skip='-y+y')
            p.box(STONE, (c, .40, .216), (w - .20, .30, .018), .008, p.shade(.12, .05), warp=lay, skip='-z')
            p.box(STONE, (c, .69, 0), (w - .006, .10, .62), .030, p.shade(.14, .05), warp=lay)
    marks = sorted(posts)
    t = 0
    for m in marks + [None]:
        end = length if m is None else m - .36
        if end - t > .1:
            run(t, end)
        if m is not None:
            p.box(STONE, (m, .10, 0), (.80, .20, .80), .016, p.shade(.12, .05), warp=lay, skip='-y')
            p.box(STONE, (m, .44, 0), (.70, .50, .70), .014, p.shade(.12, .05), warp=lay, skip='-y+y')
            p.box(STONE, (m, .72, 0), (.86, .12, .86), .034, p.shade(.10, .05), warp=lay)
            t = m + .36


def dome(p, x, y, z, r, gores=24, squash=1.0, bands=(0, .24, .50, .74), rows=4, rivets=True):
    """Copper sheets between brass ribs. Each sheet has its own streaks."""
    def at(t, a, q=0.):
        return (x + (r + q) * cos(a) * sin(t), y + (r + q) * sin(a) * squash, z + (r + q) * cos(a) * cos(t))
    top = pi / 2 * .955
    for g in range(gores):
        t0, t1 = tau * g / gores, tau * (g + 1) / gores
        for b in range(rows):
            a0, a1 = top * b / rows, top * (b + 1) / rows
            ou, ov = p.shift()
            w = r * cos(a0) * (t1 - t0)
            p.sheet(COPPER, lambda u, v: at(t0 + (t1 - t0) * u, a0 + (a1 - a0) * v, .012 * sin(pi * u) * sin(pi * v)), 2, 3,
                    uv=lambda u, v: (ou + (u - .5) * w * cos(a0 + (a1 - a0) * v) / max(.05, cos(a0)), ov + r * (a1 - a0) * v), tint=p.shade(.3, .06))
            for i, (a, b, c) in enumerate(p.c[-12:]):  # Bare metal and dirt beside the ribs.
                if i % 3 != 1:
                    p.c[i - 12] = (a * .92, b * .74, c * .66)
        pts = [at(t0, top * k / 11, .012) for k in range(12)]
        p.tube(BRASS if g % 2 == 0 else COPPER, pts, .052 * r / 5 + .018, 5, cap=False)
    for k in bands:
        a = top * k
        rr, hh = (r + .02) * cos(a), (r + .02) * sin(a) * squash
        size = .10 * (r / 5) ** .5
        p.ring(BRASS, (x, y + hh, z), rr, rect(size * .8, size, .015), gores * 2)
        if rivets:
            for g in range(gores * 2):
                t = tau * (g + .5) / (gores * 2)
                p.rivet(BRASS, (x + (rr + size * .4) * sin(t), y + hh, z + (rr + size * .4) * cos(t)), (sin(t), .0, cos(t)), .020 * (r / 5) ** .5 + .006, 6)
    h = y + r * squash * sin(top)
    s = (r / 5) ** .6
    p.lathe(BRASS, (x, h - .08, z), rounded([(.62 * s, -.05), (.62 * s, .08), (.44 * s, .16), (.30 * s, .20), (.24 * s, .42), (.32 * s, .50), (.32 * s, .60), (.14 * s, .70),
                                     (.12 * s, .84), (.19 * s, .92), (.19 * s, 1.02), (.06 * s, 1.14), (.035 * s, 1.5), (0, 1.86)], .04, 3), 24)


# ---- Court: paving, medallions, rails, parapets, pergola --------------------------------------------
court = Part('Court', 21)
bed(court, -7.6, 7.6, -.1, 25, -.013)
for s in (-1, 1):
    lo, hi = sorted((s * 2.03, s * 7.15))
    paving(court, lo, hi, 2.3, 24.9)
for s in (-1, 1):
    lo, hi = sorted((s * 2.17, s * 7.15))
    paving(court, lo, hi, .3, 2.3, wide=(1.2, 1.9))
z = 24.9
rows = [z - 1.13 * k for k in range(21)]
for a, b in zip(rows[1:], rows):  # The walk between the rails has one joint on the axis.
    off = court.rng.uniform(-.12, .12) if (rows.index(b) % 2) else 0
    if rows.index(b) % 2:
        slab(court, PAVE, -1.67, -.56 + off, max(a, 2.3), b)
        slab(court, PAVE, -.56 + off, .60 + off, max(a, 2.3), b)
        slab(court, PAVE, .60 + off, 1.67, max(a, 2.3), b)
    else:
        slab(court, PAVE, -1.67, 0, max(a, 2.3), b)
        slab(court, PAVE, 0, 1.67, max(a, 2.3), b)
climb = lambda z: FLOOR * min(1, max(0, (RAMP[0] - z) / (RAMP[0] - RAMP[1])))
for s in (-1, 1):
    rail(court, s * 1.85, 2.32, 24.9)
for z in (4.6, 13.4):
    medallion(court, z)
WALL_Z = [1.7 + 3.1 * j for j in range(8)]
parapet(court, (7.42, .15), (7.42, 24.6), [z - .15 for z in WALL_Z])
parapet(court, (-7.42, 24.6), (-7.42, .15), [24.6 - z for z in WALL_Z])
parapet(court, (7.05, 24.95), (-7.05, 24.95), [2.6, 11.5])
for s in (-1, 1):  # Verdigris beams that carry the pennants.
    x = s * 5.56
    y = 5.12
    for a in range(5):
        z0, z1 = -.02 + a * 4.6, -.02 + (a + 1) * 4.6
        c, w = (z0 + z1) / 2, z1 - z0 - .012
        court.box(COPPER, (x, y + .20, c), (.30, .34, w), .012, court.shade(.25, .06), grain='z')
        court.box(COPPER, (x, y + .035, c), (.56, .07, w), .014, court.shade(.2, .06), grain='z')
        court.box(COPPER, (x, y + .385, c), (.56, .07, w), .014, court.shade(.2, .06), grain='z')
        for e in (-1, 1):
            court.box(BRASS, (x + e * .283, y + .035, c), (.022, .040, w), .006)
            court.box(BRASS, (x + e * .283, y + .385, c), (.022, .040, w), .006)
            k = z0 + .3
            while k < z1:
                court.rivet(BRASS, (x + e * .152, y + .10, k), (e, 0, 0), .017, 6)
                court.rivet(BRASS, (x + e * .152, y + .31, k), (e, 0, 0), .017, 6)
                k += .46
done(court)
COURT_Z = [4 + 5.45 * j for j in range(4)]
column('ColumnCourt', 5.12, .37, [(s * 5.56, 0, z) for s in (-1, 1) for z in COURT_Z])

# ---- Pennants ----------------------------------------------------------------------------------------
cloth, shades = Part('Pennants', 33), Part('Shades', 35)
TOP, HALF = 4.70, .53


def drape(cx, z, seed, u, v, lift=0., folds=1):
    """u across, v down. The rings gather the head into pleats that open and drift towards the hem."""
    hem = 2.16 + .24 * (1 - (2 * u - 1) ** 2) ** .8 if v > 0 else 0
    y = TOP - v * hem
    a = 2 * u - 1
    phase = seed * 1.7
    gather = .038 * max(0, 1 - 1.15 * v) ** 1.3 * cos(a * 5.0 * pi + phase * .2)
    heavy = .070 * sin(a * (2.5 + .5 * sin(phase)) + .5 * v + phase) + .042 * sin(a * 5.3 + 1.2 * v + 2.1 * phase)
    fine = .020 * sin(a * 9.6 - 1.8 * v + 3.3 * phase) * (.25 + .75 * sin(a * 1.9 + phase) ** 2)
    pleat = gather + min(1, v * 1.5) ** .8 * (heavy + fine)
    x = cx + a * HALF * (1 - .045 * sin(pi * min(1, v * 1.1)) + .010 * sin(9 * v + phase))
    sag = -.018 * (1 - v) ** 6 * (1 - cos(a * 5 * pi)) / 2
    return (x, y + sag, z + pleat * folds + lift)


for s in (-1, 1):
    for j, z in enumerate(COURT_Z[:3]):
        cx, seed = s * 4.50, j + (0 if s < 0 else 3.4)
        cloth.sheet(CLOTH, lambda u, v: drape(cx, z, seed, u, 1 - v), 26, 24, uv=lambda u, v: (u * 1.15, v * 2.35))
        for inset, w in ((.060, .034), (.125, .014)):  # Two rows of gold braid, on both faces.
            for face in (-1, 1):
                def border(t, q, inset=inset, w=w, face=face):
                    d = inset + (q - .5) * w
                    half, base = 1.06, 2.2
                    path = 2 * 2.05 + 1.06
                    k = t * path
                    if k < 2.05:
                        u, v = d / half, .02 + k / 2.05 * (1 - d / base - .02)
                    elif k < 2.05 + 1.06:
                        u, v = d / half + (k - 2.05) / 1.06 * (1 - 2 * d / half), 1 - d / base
                    else:
                        u, v = 1 - d / half, (1 - d / base) - (k - 3.11) / 2.05 * (1 - d / base - .02)
                    return drape(cx, z, seed, u, v, face * .0055)
                cloth.sheet(BRAID, border, 54, 1, uv=lambda t, q: (t * 5.2, q * .05))
        shades.sheet(SHADE, lambda u, v: drape(cx, z, seed, u, 1 - v, -.20, 0), 10, 8)  # Casts for the cloth. See Sight in scenery.hpp.
done(cloth, weighted=False, crease=80)
done(shades, weighted=False)
rods = Part('Rods', 34)
for s in (-1, 1):
    for z in COURT_Z[:3]:
        a, b = s * 3.80, s * 5.14
        rods.tube(BRASS, [(a, 4.79, z), (b, 4.79, z)], .026, 12)
        for e, d in ((a, -s), (b, s)):
            rods.lathe(BRASS, (e, 4.79, z), [(r, h * d) for r, h in ([(0, .13), (.02, .115), (.045, .07), (.045, .045), (.022, .02), (.036, .0), (.036, -.02), (.026, -.02)][::1 if d < 0 else -1])], 12, axis='x')
        for k in range(6):
            x = s * 4.50 + (k - 2.5) / 2.5 * .49
            rods.ring(BRASS, (x, 4.765, z), .043, round_section(.0075, 5), 10, axis='x')
        for x in (s * 4.02, s * 5.0):
            rods.box(BRASS, (x, 4.975, z), (.035, .36, .012), .004)
            rods.ring(BRASS, (x, 4.79, z), .036, rect(.012, .05, .003), 14, axis='x')
        rods.box(BRASS, (s * 4.72, 5.15, z), (1.42, .035, .06), .008)
done(rods)

# ---- Portico -----------------------------------------------------------------------------------------
front = Part('Portico', 41)
SPRING, INNER = 3.83, 1.95
for s in (-1, 1):
    side = (lambda q: q) if s > 0 else (lambda q: (-q[0], q[1], q[2]))

    def mirrored(m, at, size, edge=.012, tint=None, s=s, **more):
        front.box(m, (s * at[0], at[1], at[2]), size, edge, tint, **more)
    x = 2.36
    lo, hi = sorted((s * 2.36, s * 8.5))
    ashlar(front, STONE, lo, hi, .96, SPRING, 0)
    lo, hi = sorted((s * 3.16, s * 8.5))
    ashlar(front, STONE, lo, hi, SPRING, 6.62, 0)
    lo, hi = sorted((s * 2.36, s * 8.5))
    ashlar(front, DARK, lo, hi, 0, .84, .17, .30, .42, 1.6)
    front.sweep(DARK, [(lo, 0, 0), (hi, 0, 0)], rounded([(.17, .82), (.24, .86), (.24, .90), (.12, .97), (0, .97)], .02), caps=False)
    for k in range(3):  # Red panels in verdigris frames.
        x, w, y0, y1 = 3.72 + k * 1.66, 1.12, 1.34, 5.62
        cy, h = (y0 + y1) / 2, y1 - y0
        mirrored(RED, (x, cy, .030), (w - .16, h - .16, .05), .004, skip='-z')
        for e in (-1, 1):
            mirrored(COPPER, (x + e * (w / 2 - .04), cy, .065), (.13, h, .13), .016, front.shade(.2), skip='-z', grain='y')
            mirrored(COPPER, (x, cy + e * (h / 2 - .04), .067), (w, .13, .134), .016, front.shade(.2), skip='-z')
            mirrored(BRASS, (x + e * (w / 2 - .15), cy, .066), (.020, h - .30, .030), .006, skip='-z')
            mirrored(BRASS, (x, cy + e * (h / 2 - .15), .066), (w - .30, .020, .030), .006, skip='-z')
            for q in (-1, 1):
                front.rivet(BRASS, (s * (x + e * (w / 2 - .04)), cy + q * (h / 2 - .04), .13), (0, 0, 1), .026, 8)
        front.ring(BRASS, (s * x, y1 - .62, .085), .235, rect(.055, .06, .012), 36, axis='z')
        front.ring(BRASS, (s * x, y1 - .62, .075), .150, rect(.020, .03, .006), 28, axis='z')
        mirrored(BRASS, (x, y0 + (h - 1.4) / 2 + .1, .062), (.030, h - 1.75, .024), .008, skip='-z')
    # Jamb and pier beside the arch.
    rows = 6
    for k in range(rows):
        h = SPRING / rows
        mirrored(STONE, (2.155, (k + .5) * h, -.36), (.41, h - .006, .98), .014, front.shade(.14, .05), skip='')
    mirrored(BRASS, (1.944, SPRING / 2 + .25, .02), (.020, SPRING - .8, .05), .005)
    mirrored(STONE, (2.30, SPRING - .06, -.30), (.78, .12, 1.12), .020, front.shade(.1))
    mirrored(BRASS, (2.30, SPRING - .135, -.30), (.74, .030, 1.07), .008)
# Wall above the arch, from the ring out to the ashlar.
def spandrel(u, v):
    a = pi * (1 - u)
    x, y = cos(a), sin(a)
    far = min(3.17 / max(1e-4, abs(x)), (6.62 - SPRING) / max(1e-4, y))
    q = 2.4 + (far - 2.4) * v
    return (q * x, SPRING + q * y, .0)
front.sheet(STONE, spandrel, 48, 3, uv=lambda u, v: (spandrel(u, v)[0], spandrel(u, v)[1]), tint=(.93, .92, .91))
bend = lambda q: ((q[1]) * cos(q[0]), SPRING + q[1] * sin(q[0]), q[2])
n = 17
for k in range(n):
    a, w = pi * (k + .5) / n, pi / n
    key = k == n // 2
    r0, r1 = INNER, 2.50 + (.10 if key else 0)
    # A wedge: a box whose first axis is the angle. Its chamfers stay metric at the middle radius.
    vs = Part('t', 1)
    vs.box(STONE, (0, (r0 + r1) / 2, -.34), ((w - .003) * 2.2, r1 - r0, .98 + (.10 if key else 0)), .014, offset=front.shift())
    tint = front.shade(.16, .05)
    front.add(STONE, [bend((a - v[0] / 2.2, v[1], v[2] + (.05 if key else 0))) for v in vs.v], vs.f, vs.uv, tint)
front.ring(COPPER, (0, SPRING, .10), 2.80, rect(.60, .16, .020), 96, axis='z', arc=pi)
front.ring(BRASS, (0, SPRING, .19), 3.09, rect(.050, .060, .014), 96, axis='z', arc=pi)
front.ring(BRASS, (0, SPRING, .19), 2.525, rect(.045, .060, .014), 96, axis='z', arc=pi)
front.ring(BRASS, (0, SPRING, .185), 2.80, rect(.012, .030, .004), 96, axis='z', arc=pi)
for k in range(21):
    a = pi * (k + .5) / 21
    vs = Part('t', 1)
    vs.box(BRASS if k % 2 == 0 else COPPER, (0, 2.80, .195), (.085 if k % 2 == 0 else .20, .47, .05), .012)
    front.add(BRASS if k % 2 == 0 else COPPER, [bend((a - v[0] / 2.8, v[1], v[2])) for v in vs.v], vs.f, vs.uv, front.shade(.2))
    for q in (2.64, 2.96):
        front.rivet(BRASS, (q * cos(a), SPRING + q * sin(a), .225), (0, 0, 1), .022, 8)
for k in range(33):
    a = pi * (k + .5) / 33
    front.rivet(BRASS, (3.09 * cos(a), SPRING + 3.09 * sin(a), .22), (0, 0, 1), .014, 6)
# Entablature: architrave, verdigris frieze, dentils and cornice. It returns along both sides.
path = [(-8.5, 0, -17.2), (-8.5, 0, 0), (8.5, 0, 0), (8.5, 0, -17.2)]
front.sweep(STONE, path, rounded([(0, 6.56), (.09, 6.58), (.09, 6.72), (.14, 6.75), (.14, 6.86), (.20, 6.90), (.20, 6.95), (0, 6.95)], .02), tint=(.95, .93, .91))
front.sweep(COPPER, path, rounded([(.06, 6.94), (.08, 6.95), (.08, 7.27), (.04, 7.28)], .01), tint=(.9, .9, .9))
front.sweep(BRASS, path, rounded([(.07, 6.955), (.105, 6.96), (.105, 6.99), (.07, 7.0)], .008))
front.sweep(STONE, path, rounded([(.05, 7.26), (.13, 7.28), (.13, 7.33), (.11, 7.34), (.11, 7.50), (.30, 7.50), (.34, 7.53), (.34, 7.60), (.44, 7.68), (.50, 7.72),
                                 (.50, 7.80), (.40, 7.86), (.10, 7.88), (.10, 8.02), (.06, 8.05), (-.6, 8.05)], .02), tint=(.96, .94, .92))
front.sweep(BRASS, path, rounded([(.46, 7.795), (.525, 7.80), (.525, 7.835), (.44, 7.855)], .008))
k = -8.36
while k < 8.4:
    front.box(STONE, (k, 7.42, .185), (.17, .15, .15), .010, front.shade(.12), skip='+y-z')
    k += .322
k = -8.2
while k < 8.3:
    if abs(k) > 1.75:
        front.box(BRASS, (k, 7.115, .09), (.028, .24, .02), .006, skip='-z')
        front.rivet(BRASS, (k + .41, 7.115, .08), (0, 0, 1), .032, 8)
    k += .82
# The sun wheel over the arch.
WHEEL = (0, 8.30, .62)
front.box(COPPER, (0, 7.55, .28), (2.5, 1.35, .42), .03, front.shade(.2))
for r, w, d in ((1.60, .15, .20), (1.30, .035, .09), (.98, .05, .11), (.66, .09, .20)):
    front.ring(BRASS, WHEEL, r, rect(w, d, .018), 72, axis='z')
front.ring(DARK, (0, 8.30, .60), 1.45, rect(.20, .05, .01), 72, axis='z')
front.lathe(SUN, WHEEL, rounded([(.62, .02), (.62, .05, .02), (.42, .12, .1), (0, .15)], .05, 3), 40, axis='z')
for k in range(16):
    t = tau * k / 16
    d = (cos(t), sin(t))
    a, b = .70, 1.54
    front.tube(BRASS, [(WHEEL[0] + d[0] * a, WHEEL[1] + d[1] * a, WHEEL[2]), (WHEEL[0] + d[0] * b, WHEEL[1] + d[1] * b, WHEEL[2])], [.030, .020], 8)
    front.lathe(BRASS, (WHEEL[0] + d[0] * 1.14, WHEEL[1] + d[1] * 1.14, WHEEL[2] - .04), [(0, 0), (.038, .008), (.052, .04), (.038, .072), (0, .08)], 10, axis='z')
for k in range(24):
    t = tau * (k + .5) / 24
    front.rivet(BRASS, (WHEEL[0] + 1.60 * cos(t), WHEEL[1] + 1.60 * sin(t), WHEEL[2] + .10), (0, 0, 1), .026, 8)
# Steps with a ramp between them for the caretakers' wheels.
def slope(q):
    return (q[0], q[1] + climb(q[2]), q[2])
for s in (-1, 1):
    for k in range(3):
        z1 = 1.72 - .42 * k
        front.box(DARK, (s * 1.735, FLOOR * (k + 1) / 3 - .08, (z1 - .5) / 2), (.86, .16, z1 + .5), .014, front.shade(.2), skip='-y')
        front.box(BRASS, (s * 1.735, FLOOR * (k + 1) / 3 - .004, z1 - .035), (.80, .012, .022), .003, skip='-y')
    vs = Part('t', 1)
    for j in range(6):
        z0, z1 = RAMP[1] + (RAMP[0] - RAMP[1]) * j / 6, RAMP[1] + (RAMP[0] - RAMP[1]) * (j + 1) / 6
        slab(front, PAVE, min(0, s * 1.05), max(0, s * 1.05), z0, z1)
        for i in range(len(front.v) - 1, -1, -1):  # Lift the stone just laid onto the ramp.
            v = front.v[i]
            if not (z0 - .001 <= v[2] <= z1 + .001 and abs(v[0]) <= 1.06 and abs(v[1]) < .02) or front.c[i] != front.c[-1]:
                break
            front.v[i] = (v[0], v[1] + climb(v[2]), v[2])
    front.sweep(STONE, [(s * 1.18, 0, 2.42), (s * 1.18, 0, .4)][::1 if s > 0 else -1], [(.115, -.02), (.115, .02), (-.115, .02), (-.115, -.02)], tint=(.9, .88, .86))
    n0 = len(front.v) - 8 - 0
    for i in range(len(front.v) - 8, len(front.v)):
        v = front.v[i]
        front.v[i] = (v[0], v[1] + climb(v[2]) + .055, v[2])
done(front)
column('ColumnDoor', 3.72, .36, [(-2.72, 0, .74), (2.72, 0, .74)])

# ---- Domes and roof ----------------------------------------------------------------------------------
roof = Part('Domes', 51)
for x0, x1, z0, z1 in ((-8.6, 8.6, -4.6, .1), (-8.6, 8.6, -17.2, -11.45), (-8.6, -3.8, -11.45, -4.6), (3.8, 8.6, -11.45, -4.6),
                       (-3.8, -2.1, -11.45, -10.95), (2.1, 3.8, -11.45, -10.95), (-3.8, -2.55, -10.95, -10.1), (2.55, 3.8, -10.95, -10.1)):  # No sun past the rim of the dome.
    bed(roof, x0, x1, z0, z1, 8.03)
for x, y, z, r, g in ((0, 8.35, -6.8, 5.1, 28), (-8.05, 8.42, -2.0, 2.12, 20), (8.05, 8.42, -2.0, 2.12, 20)):
    roof.lathe(STONE, (x, 8.0, z), rounded([(r + .30, 0), (r + .30, y - 8.12), (r + .22, y - 8.05), (r + .05, y - 8.02)], .03), g * 2)
    roof.ring(COPPER, (x, y - .02, z), r + .10, rect(.24, .20, .03), g * 3)
    roof.ring(BRASS, (x, y + .09, z), r + .09, rect(.18, .05, .015), g * 3)
    dome(roof, x, y + .08, z, r, g, 1.0 if r > 3 else 1.06, rivets=False)
for s in (-1, 1):  # Side and rear walls, plain ashlar.
    a, b = -17.2, -.05
    f = lambda u, v: (s * 8.5, v * 6.6, a + (b - a) * (1 - u if s > 0 else u))
    roof.sheet(STONE, f, 16, 8, uv=lambda u, v: (u * 17, v * 6.6))
done(roof)

# ---- Solar chamber ------------------------------------------------------------------------------------
hall = Part('Chamber', 61)
Y = FLOOR
bed(hall, -8.4, 8.4, -17, .55, Y - .013)
RING = 3.42
for j in range(13):  # Dark polished slabs. The rings are laid over them.
    for i in range(12):
        x0, z0 = -8.4 + 1.4 * i, -16.4 + 1.3 * j
        slab(hall, DARK, x0, x0 + 1.4, z0, z0 + 1.3, Y, gap=.003, drop=.015, tint=hall.shade(.35, .04), rise=.0006)
flat = [(.0, .0)]
def inlay(m, r, w, n=96, z=-10., y=Y):
    hall.ring(m, (0, y + .002, z), r, [(w / 2 + .003, -.004), (w / 2, .003), (-w / 2, .003), (-w / 2 - .003, -.004)], n)
for r, w in ((RING, .10), (3.05, .024), (2.42, .05), (3.80, .024)):
    inlay(BRASS, r, w)
for k in range(3):  # Three light lines. The game wakes them one after another.
    r = (2.62, 3.22, 3.60)[k]
    inlay(LINE, r, .040)
for k in range(72):
    t = tau * k / 72
    long = .22 if k % 6 == 0 else .10
    r = 3.05 - .02 - long / 2
    hall.box(BRASS, (r * sin(t), Y + .002, r * cos(t) - 10), (.022 if k % 6 == 0 else .012, .010, long), .003, turn=t, skip='-y')
for s in (-1, 1):
    rail(hall, s * 1.85, -6.6, .45, lift=climb)
    for z0, z1 in ((-16.4, -13.6),):
        rail(hall, s * 1.85, z0, z1, Y)
hall.box(LINE, (0, Y + .001, -3.0), (.05, .008, 6.6), .002, skip='-y')
# Walls: deep verdigris bays with brass pilasters and red fields.
for s in (-1, 1):
    turn = (lambda q: (-8.30 + q[2], q[1], -q[0])) if s < 0 else (lambda q: (8.30 - q[2], q[1], q[0]))
    for k in range(6):
        c = s * (-1.55 - 2.75 * k)
        hall.box(DARK, (c, Y + .42, .10), (2.72, .84, .26), .02, hall.shade(.3), warp=turn, skip='-z-y')
        hall.box(COPPER, (c, 4.05, .03), (2.75, 7.2, .10), .02, hall.shade(.25), warp=turn, skip='-z-y+y')
        hall.box(STONE, (c, 7.08, .16), (2.75, .24, .34), .04, hall.shade(.15), warp=turn, skip='-z')
        hall.box(BRASS, (c, 6.93, .13), (2.75, .05, .30), .012, warp=turn, skip='-z')
        hall.box(RED, (c, 3.85, .10), (1.75, 4.7, .06), .02, hall.shade(.2), warp=turn, skip='-z')
        for e in (-1, 1):
            hall.box(BRASS, (c + e * .93, 3.85, .12), (.05, 4.9, .07), .014, warp=turn, skip='-z')
            hall.box(BRASS, (c, 3.85 + e * 2.42, .12), (1.9, .05, .07), .014, warp=turn, skip='-z')
        hall.box(BRASS, (c + 1.37, 3.95, .12), (.16, 6.2, .16), .03, warp=turn, skip='-z')
    for x0, x1 in ((2.15, 8.4),):  # Rear wall either side of the way out.
        lo, hi = sorted((s * x0, s * x1))
        ashlar(hall, STONE, lo, hi, Y, 7.62, -16.42, .16, .72, 1.5)
        hall.box(RED, (s * 5.2, 4.1, -16.36), (3.6, 5.2, .08), .02, skip='-z')
        for e in (-1, 1):
            hall.box(BRASS, (s * 5.2 + e * 1.84, 4.1, -16.33), (.07, 5.3, .10), .02, skip='-z')
            hall.box(BRASS, (s * 5.2, 4.1 + e * 2.64, -16.33), (3.75, .07, .10), .02, skip='-z')
        hall.box(STONE, (s * 2.20, Y + 2.35, -16.85), (.50, 4.7, 1.0), .03, hall.shade(.1))
        hall.box(BRASS, (s * 1.96, Y + 2.35, -16.34), (.05, 4.7, .06), .012)
    lo, hi = sorted((s * 2.45, s * 8.5))
    ashlar(hall, STONE, lo, hi, 0, 8.0, 0, .16, .9, 1.7, face=lambda q: (-q[0], q[1], -17.2 - q[2]))
hall.box(STONE, (0, Y + 4.95, -16.85), (5.0, .52, 1.06), .03)
hall.box(BRASS, (0, Y + 4.68, -16.85), (4.1, .05, 1.08), .012)
hall.box(COPPER, (0, 6.45, -16.85), (4.95, 2.5, .8), .03)
# Over the way out hangs a dark screen with a brass sun. From the court the lens stands before it.
hall.box(DARK, (0, 4.11, -16.72), (3.92, 2.02, .08), .01, (.5, .46, .42))
hall.box(BRASS, (0, 3.10, -16.70), (3.92, .09, .16), .02)
hall.ring(BRASS, (0, 3.14, -16.66), .52, rect(.07, .05, .01), 48, axis='z', arc=pi)
for k in range(17):
    t = pi * (k + .5) / 17
    a, b = .58, min(1.88 / max(1e-3, abs(cos(t))), 1.92 / max(1e-3, sin(t)))
    c = (a + b) / 2
    hall.box(BRASS, (c, 0, 0), (b - a, .035 if k % 2 else .022, .04), .006, warp=lambda q, t=t: (q[0] * cos(t) - q[1] * sin(t), 3.14 + q[0] * sin(t) + q[1] * cos(t), -16.66 + q[2]))
hall.box(BRASS, (0, 6.4, -16.42), (3.2, .06, .10), .012)
# Ceiling with brass ribs and an eye below the great dome.
def ceiling(u, v):
    a = tau * u
    x, y = cos(a), sin(a)
    q = min(8.4 / max(1e-4, abs(x)), (8.4 if y > 0 else 8.6) / max(1e-4, abs(y)))
    q = 3.1 + (q - 3.1) * v
    return (q * x, 7.62, -8.4 - q * y)
hall.sheet(DARK, ceiling, 64, 4, uv=lambda u, v: (ceiling(u, v)[0], ceiling(u, v)[2]), tint=(1, .95, .9))
hall.lathe(COPPER, (0, 7.6, -8.4), [(5.0 * cos(a * pi / 2 / 9) * .62, 3.2 * sin(a * pi / 2 / 9)) for a in range(10)][::-1], 48, tint=(.55, .5, .48))
hall.ring(BRASS, (0, 7.58, -8.4), 3.12, rect(.22, .14, .03), 72)
for k in range(12):
    t = tau * k / 12
    hall.tube(BRASS, [(3.05 * cos(a) * sin(t), 7.6 + 3.1 * sin(a), -8.4 + 3.05 * cos(a) * cos(t)) for a in [i * pi / 2 / 8 for i in range(9)]], .045, 6, cap=False)
for z in (-.9, -3.75, -13.1, -15.95):
    hall.box(COPPER, (0, 7.45, z), (16.6, .30, .26), .03, hall.shade(.2), skip='+y')
    hall.box(BRASS, (0, 7.29, z), (16.6, .035, .30), .01)
for x in (-5.38, 5.38):
    hall.box(COPPER, (x, 7.45, -8.4), (.36, .30, 16), .03, hall.shade(.2), skip='+y', grain='z')
    hall.box(BRASS, (x, 7.29, -8.4), (.40, .035, 16), .01)
done(hall)
HALL_Z = [-1.13 - 2.85 * j for j in range(6)]
column('ColumnChamber', 7.28 - Y, .36, [(s * 5.38, Y, z) for s in (-1, 1) for z in HALL_Z])

# ---- Terrace beyond the chamber ------------------------------------------------------------------------
out = Part('Overlook', 71)
bed(out, -7.4, 7.4, -26.6, -17, Y - .013)
paving(out, -7.0, 7.0, -26.2, -17.2, Y)
for z in (-21.6,):
    medallion(out, z, Y)
parapet(out, (6.95, -26.35), (6.95, -17.4), [.95, 4.35, 7.75], Y)
parapet(out, (-6.95, -17.4), (-6.95, -26.35), [1.2, 4.6, 8.0], Y)
parapet(out, (-6.6, -26.6), (6.6, -26.6), [2.2, 6.6, 11.0], Y)
for s in (-1, 1):  # A pair of orreries' finials on the terrace columns.
    x, y, z = s * 4.68, Y + 3.62, -23.6
    out.lathe(BRASS, (x, y, z), rounded([(.30, 0), (.30, .06), (.16, .12), (.10, .22), (.16, .30), (0, .34)], .02), 20)
    for a in range(3):
        t = a * pi / 3 + .3
        out.ring(BRASS, (x, y + .72, z), .40, rect(.03, .05, .008), 40, axis='yzx'[a], tint=None)
    out.lathe(COPPER, (x, y + .72, z), [(.18 * cos(k * pi / 10), .18 * sin(k * pi / 10)) for k in range(-5, 6)], 20)
    out.tube(BRASS, [(x, y + .26, z), (x, y + 1.26, z)], .012, 6)
done(out)
column('ColumnTerrace', 3.62, .30, [(-4.68, Y, -23.6), (4.68, Y, -23.6)])

# ---- Lanterns, planters and the walls below the terraces -------------------------------------------------
lamps = [(s * 7.42, .78, z, 0) for s in (-1, 1) for z in WALL_Z]
lantern('LanternWall', lamps + [(-4.45, .78, 24.95, 0), (4.45, .78, 24.95, 0)] +
        [(s * 6.95, Y + .78, z, 0) for s in (-1, 1) for z in (-18.6, -22.0, -25.4)] + [(x, Y + .78, -26.6, 0) for x in (-4.4, 0, 4.4)])
lantern('LanternFloor', [(s * 3.62, 0, .98, 0) for s in (-1, 1)] + [(s * 4.62, Y, z, 0) for s in (-1, 1) for z in (-2.55, -5.40, -8.25, -11.10, -13.95)], stem=1.0)

planter = Part('Planter', 81)
planter.box(STONE, (0, .06, 0), (.98, .12, .98), .02, skip='-y')
planter.box(STONE, (0, .36, 0), (.84, .50, .84), .018, skip='-y+y')
for k in range(4):
    c, s = cos(k * pi / 2), sin(k * pi / 2)
    planter.box(STONE, (s * .425, .36, c * .425), (.60, .32, .02), .008, turn=k * pi / 2, skip='-z')
    planter.rivet(BRASS, (s * .438, .36, c * .438), (s, 0, c), .045, 12)
    planter.box(STONE, (s * .42, .65, c * .42), (.98, .09, .14), .025, turn=k * pi / 2)
planter.box(BRASS, (0, .59, 0), (.865, .022, .865), .005, skip='-y+y')
bed(planter, -.40, .40, -.40, .40, .64)
ob = done(planter)
shrub = Part('Shrub', 82)
g = random.Random(4)
normals = []
for k in range(230):
    y = 1 - 2 * (k + .5) / 230
    t = k * 2.39996
    q = sqrt(max(0, 1 - y * y))
    d = Vector((q * cos(t), y, q * sin(t)))
    if d.y < -.55:
        continue
    r = .43 * g.uniform(.82, 1.04)
    c = Vector((0, 1.03, 0)) + d * r
    a = (d.cross(Vector((g.uniform(-1, 1), g.uniform(-1, 1), g.uniform(-1, 1))))).normalized()
    b = (d * .75 + d.cross(a) * g.uniform(.5, 1.0)).normalized()
    w = g.uniform(.085, .125)
    tone = .62 + .38 * max(0, (d.y + .5) / 1.5) + g.uniform(-.1, .1)
    shrub.add(LEAF, [tuple(c + a * w * i + b * w * j) for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1))], [[0, 1, 2, 3]],
              [[(0, 0), (1, 0), (1, 1), (0, 1)]], (tone, tone, tone * .92))
    normals += [d] * 4
bush = shrub.finish(M, TILE, weighted=False, crease=180)
bush.data.normals_split_custom_set_from_vertices([pos(n) for n in normals])
spots = [(s * 6.35, 0, 22.9, 0) for s in (-1, 1)] + [(s * 6.35, 0, 1.15, .02) for s in (-1, 1)] + [(s * 5.9, Y, -18.25, 0) for s in (-1, 1)] + [(s * 2.35, Y, -25.7, 0) for s in (-1, 1)]
copies(ob, spots)
for k, (x, y, z, t) in enumerate(spots):
    c = bush if k == 0 else bpy.data.objects.new(f'Shrub{k}', bush.data)
    if k:
        bpy.context.scene.collection.objects.link(c)
    c.location, c.rotation_euler[2] = pos((x, y, z)), k * 1.3

below = Part('Footing', 91)
outline = [(-8.0, 25.6), (-8.0, -.2), (-9.0, -.2), (-9.0, -17.4), (-7.6, -17.4), (-7.6, -27.2), (7.6, -27.2), (7.6, -17.4), (9.0, -17.4), (9.0, -.2), (8.0, -.2), (8.0, 25.6)]
for (ax, az), (bx, bz) in zip(outline, outline[1:] + outline[:1]):
    l = hypot(bx - ax, bz - az)
    nx, nz = (bz - az) / l, -(bx - ax) / l
    nx, nz = -nx, -nz
    f = lambda u, v: (ax + (bx - ax) * u + nx * (1 - v) * 1.2, -18 + 18 * v - .02, az + (bz - az) * u + nz * (1 - v) * 1.2)
    top_y = 0 if az > -.5 and bz > -.5 else Y
    below.sheet(STONE, f, max(1, round(l / 2)), 9, uv=lambda u, v: (u * l, v * 18), tint=(.70, .67, .64))
    below.sheet(STONE, lambda u, v: (ax + (bx - ax) * u + nx * (.10 - .55 * v), top_y - .05 + .0 * v, az + (bz - az) * u + nz * (.10 - .55 * v)), max(1, round(l / 2)), 1, uv=lambda u, v: (u * l, v * .6))
done(below, weighted=False)

solid = [o for o in made if o.name not in ('Pennants', 'Shades')]
occlude([o for o in solid if 'Chamber' not in o.name], 1.9, 40, .20)
occlude([o for o in solid if 'Chamber' in o.name], 14, 64, .10)  # The hall sees little of the sky.
occlude([o for o in made if o.name == 'Pennants'], .35, 40, .45)
count = sum(len(o.data.loops) - 2 * len(o.data.polygons) for o in bpy.context.scene.objects if o.type == 'MESH')
for ob in sorted(made, key=lambda o: -len(o.data.vertices)):
    print(f'{ob.name:16}{len(ob.data.vertices):8} points {sum(len(q.vertices) - 2 for q in ob.data.polygons):8} triangles')
print('Site triangles', count, 'unique points', sum(len(m.vertices) for m in bpy.data.meshes))
os.makedirs(os.path.join(game, 'models'), exist_ok=True)
os.makedirs(os.path.join(game, 'levels'), exist_ok=True)
export(os.path.join(game, 'models', 'site.glb'), [o for o in bpy.context.scene.objects if o.type == 'MESH'])

# ---- Level: lamps, survey cameras and the arrival point ----------------------------------------------------
clear()
scene = bpy.context.scene
marker = Part('Mark')  # A level needs one mesh. This small brass stud marks the arrival point.
marker.rivet('Brass', (0, .0, 17), (0, 1, 0), .035, 12, .3)
M = {'Brass': material('Brass', (.80, .50, .185), .4, 1)}
marker.finish(M, {})


def light(name, at, color, watts, reach):
    data = bpy.data.lights.new(name, 'POINT')
    data.energy, data.color = watts * LIGHT, color
    data.use_custom_distance, data.cutoff_distance = True, reach
    emission = next(node for node in data.node_tree.nodes if node.type == 'EMISSION')
    emission.inputs['Color'].default_value = (*color, 1)
    ob = bpy.data.objects.new(name, data)
    scene.collection.objects.link(ob)
    ob.location = pos(at)


for s in (-1, 1):
    for j in range(3):
        light('Aisle', (s * 4.1, 2.25, (-2.55, -8.25, -13.95)[j]), (1, .56, .27), 62, 6.2)
    light('Entrance', (s * 3.45, 1.9, 1.45), (1, .48, .17), 70, 4)
    light('Rear', (s * 1.6, 2.2, -15.2), (1, .56, .25), 40, 4.8)
spawn = bpy.data.objects.new('South', None)
scene.collection.objects.link(spawn)
spawn.location, spawn.rotation_euler[2] = pos((0, 0, 17)), pi
spawn['spawn'] = 'player'
for name, eye, target in [
    ('01_Ridge', (2.6, 2.35, -18.6), (-1.6, 2.7, -35)), ('02_Portico', (1.75, 2.12, 15), (0, 4.02, 0)),
    ('03_Armillary', (-1.22, 1.96, -1.6), (.1, 2.75, -10)), ('04_Basalt', (3.4, 1.0, -5.7), (-1, 1.35, -10)),
    ('05_Keeper', (-1.0, 1.12, 14.75), (.02, .86, 17))]:
    data = bpy.data.cameras.new(name)
    data.lens, data.clip_end = 25, 900
    camera = bpy.data.objects.new(name, data)
    scene.collection.objects.link(camera)
    camera.location = pos(eye)
    camera.rotation_euler = (Vector(pos(target)) - camera.location).to_track_quat('-Z', 'Y').to_euler()
bpy.context.view_layer.update()
bpy.ops.export_scene.gltf(filepath=os.path.join(game, 'levels', 'meridian.glb'), export_format='GLB', export_yup=True, export_cameras=True,
                          export_lights=True, export_extras=True, export_animations=False, export_import_convert_lighting_mode='COMPAT')
