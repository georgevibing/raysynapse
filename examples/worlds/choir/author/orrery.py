# SPDX-License-Identifier: MIT
"""The gilded planetarium. Y = 0 is the water when it stands at its highest. The planet turns round (0, 4.3, 0).

Rings lie in the XZ plane round their own centre and turn about their X axis."""
from kit import *
from things import BRASS

ENGRAVED, BRONZE, GEM, OCEAN = 'Engraved', 'Bronze', 'Gem', 'Ocean'
CENTRE = 4.3


def make_materials():
    material(BRASS, maps='gilt', size=1.)
    material(ENGRAVED, maps='engraved')
    material(BRONZE, (.20, .125, .06), .48, 1.)
    material(GEM, (.01, .05, .42), .08, glow=(.004, .03, .22))
    material(OCEAN, maps='ocean', rough=.35)


def ring(name, inner, outer, thick, gems, n=96, plain=False):
    """A flat ring with raised rims, engraved on both faces. gems sit in bezels on both faces."""
    p = Part()
    rim = thick * .16
    wide = outer - inner
    half = thick / 2
    lip = wide * .10
    top = [(outer, -half * .55), (outer, half * .55), (outer - rim * .4, half + rim * .6), (outer - lip * .8, half + rim * .6), (outer - lip, half)]
    low = [(inner + lip, half), (inner + lip * .8, half + rim * .6), (inner + rim * .4, half + rim * .6), (inner, half * .55)]
    loops = lambda prof: [[(r * cos(-tau * j / n), y, r * sin(-tau * j / n)) for j in range(n)] for r, y in prof]
    section = top + low + [(r, -y) for r, y in reversed(top + low)]
    # Rims and edges in plain gilt, the faces in between engraved.
    k = len(top)
    p.loft(loops(section[:k]), BRASS, flip=True)
    p.loft(loops(section[k:k + len(low)] + [(inner, -half * .55)]), BRASS, flip=True)
    p.loft(loops([(inner, -half * .55)] + section[k + len(low):][:len(low)]), BRASS, flip=True)
    p.loft(loops([(r, -y) for r, y in reversed(top)]), BRASS, flip=True)
    middle = (inner + outer) / 2
    repeats = max(1, round(tau * middle / (wide * 4 * .8)))
    for s in (1, -1):
        rows = [[(r * cos(-tau * j / n), s * half, r * sin(-tau * j / n)) for j in range(n)] for r in (inner + lip, outer - lip)]
        table = [[(j * repeats / n * s, .03 + .94 * v) for j in range(n + 1)] for v in (0, 1)]
        p.grid(rows, table, BRASS if plain else ENGRAVED, closed=True, flip=s < 0)
        for g in range(gems):
            a = tau * (g + .5) / gems
            x, z = middle * cos(a), middle * sin(a)
            jewel(p, (x, s * half, z), (0, s, 0), wide * .27)
    return p


def jewel(p, at, way, r):
    """A blue stone in a round setting with four claws."""
    way = Vector(way)
    side = way.orthogonal().normalized()
    up = way.cross(side)
    place = lambda v: tuple(Vector(at) + side * v[0] + way * v[1] + up * -v[2])
    q = Part()
    q.lathe([(r * 1.35, 0), (r * 1.30, r * .16), (r * 1.12, r * .28), (r * 1.0, r * .40), (r * .92, r * .38), (r * .90, r * .2)], BRASS, 20)
    q.lathe([(r * .92, r * .22), (r * .84, r * .42), (r * .62, r * .60), (r * .34, r * .69), (.0005, r * .72)], GEM, 16)
    for k in range(4):
        a = tau * (k + .5) / 4
        q.lathe([(r * .13, r * .2), (r * .14, r * .42), (r * .08, r * .52), (.0005, r * .55)], BRASS, 6, (r * .98 * cos(a), 0, r * .98 * sin(a)))
    p.merge(q, place)


def gear(p, at, r, teeth, wide, spokes=6, axis='y', hub=.14, start=0.):
    """A toothed wheel with spokes. axis is y or z."""
    tooth = tau / teeth
    high = min(.085, r * .13)
    outline = []
    for k in range(teeth):
        a = k * tooth + start
        for q, h in ((-.27, 0), (-.13, high), (.13, high), (.27, 0)):
            outline.append(((r - high + h) * cos(a + q * tooth), (r - high + h) * sin(a + q * tooth)))
    holes = []
    inner, outer = r * hub * 1.9, r - high * 2.3
    if spokes:
        gap = r * .055
        for k in range(spokes):
            a0, a1 = tau * k / spokes, tau * (k + 1) / spokes
            hole = []
            for i in range(7):
                a = mix(a0 + gap / outer, a1 - gap / outer, i / 6)
                hole.append((outer * cos(a), outer * sin(a)))
            for i in range(4):
                a = mix(a1 - gap / inner, a0 + gap / inner, i / 3)
                hole.append((inner * cos(a), inner * sin(a)))
            holes.append(hole)
    x, y, z = at
    if axis == 'y':
        place = lambda u, v, w: (x + u, y + w, z - v)
        spin = lambda v: (x + v[0], y + v[1], z + v[2])
    else:
        place = lambda u, v, w: (x + u, y + v, z + w)
        spin = lambda v: (x + v[0], y - v[2], z + v[1])
    p.plate(outline, holes, wide, BRASS, place, bevel=.008)
    q = Part()
    q.lathe([(r * hub * .7, -wide * .9), (r * hub, -wide * .8), (r * hub * 1.5, -wide * .5), (r * hub * 1.5, wide * .5), (r * hub, wide * .8), (r * hub * .55, wide * 1.1), (r * hub * .5, wide * 1.25), (.001, wide * 1.35)], BRASS, 16)
    p.merge(q, spin)


def drum(p, rows, mat, n=64, at=(0, 0, 0)):
    p.lathe(rows, mat, n, at)


def arcade(p, r, y0, y1, count, thick, mat=BRASS):
    """A ring of small arches bent round the Y axis."""
    step = tau * r / count
    for k in range(count):
        middle = step * k
        w = step / 2
        opening = [(-w * .70, y0 + (y1 - y0) * .10)] + [(x, y0 + (y1 - y0) * .42 + y) for x, y in arch(w * .70, w * .12, n=6)] + [(w * .70, y0 + (y1 - y0) * .10)]
        outline = [(-w, y0), (-w / 3, y0), (w / 3, y0), (w, y0), (w, y1), (w / 3, y1), (-w / 3, y1), (-w, y1)]
        def place(x, y, z):
            a = (x + middle) / r
            return ((r + z) * sin(a), y, (r + z) * cos(a))
        p.plate(outline, [opening], thick, mat, place, bevel=.012, back=False)


def base():
    """Everything that rises but does not turn."""
    p = Part()
    # Lower table with feet and arches.
    arcade(p, 3.0, -.62, .30, 16, .10)
    drum(p, [(2.86, -1.0), (2.86, .30)], BRONZE, 48)
    drum(p, [(3.02, .28), (3.10, .29), (3.13, .33), (3.10, .37), (3.06, .39), (3.06, .43), (3.12, .46), (3.12, .50), (3.05, .53), (2.95, .54), (2.60, .545), (2.30, .55)], BRASS, 72)
    for k in range(8):
        a = tau * (k + .5) / 8
        foot(p, a)
    # Second table.
    arcade(p, 2.22, .54, .96, 20, .07)
    drum(p, [(2.12, .54), (2.12, .96)], BRONZE, 40)
    drum(p, [(2.24, .95), (2.30, .96), (2.32, .99), (2.29, 1.02), (2.26, 1.03), (2.26, 1.06), (2.31, 1.09), (2.29, 1.12), (2.18, 1.13), (1.2, 1.135), (.4, 1.14)], BRASS, 64)
    # Works: bearings, posts and small tables between the wheels.
    drum(p, [(.62, 1.13), (.66, 1.18), (.58, 1.24), (.50, 1.30), (.50, 1.66), (.56, 1.70), (.56, 1.76), (.44, 1.80), (.36, 1.88), (.34, 2.30), (.42, 2.34), (.42, 2.40), (.30, 2.44), (.22, 2.56), (.20, 2.90),
             (.26, 2.94), (.28, 3.0), (.22, 3.06), (.20, 3.10), (.30, 3.16), (.46, 3.24), (.56, 3.34), (.60, 3.42), (.60, 3.46), (.54, 3.47), (.40, 3.40), (.1, 3.36)], BRASS, 32)
    rnd = random.Random(3)
    for x, z, low, top, r in POSTS:
        post(p, (x, 0, z), low, top, r)
    # A plate held by posts carries the upper wheels.
    for x, z, y, r in ((-1.15, .55, 1.95, .46), (1.0, .95, 1.72, .42), (.55, -1.35, 1.9, .5), (-.75, -1.2, 1.66, .44)):
        drum(p, [(r * .3, y - .10), (r * .9, y - .05), (r, y - .03), (r, y), (r * .96, y + .02), (r * .2, y + .03)], BRASS, 28, (x, 0, z))
    # Two pillars that hold the outer ring.
    for s in (-1, 1):
        x = s * 3.02
        p.box((x * .985, .50, 0), (.62, .16, .62), BRASS, .03, 2)
        p.lathe([(.27, .56), (.28, .62), (.22, .66), (.24, .72), (.24, .76), (.17, .80), (.145, .86), (.145, 1.30), (.18, 1.33), (.19, 1.37), (.18, 1.41), (.14, 1.44), (.135, 2.4), (.17, 2.43), (.18, 2.47), (.17, 2.51),
                 (.13, 2.54), (.125, 3.66), (.16, 3.70), (.20, 3.74), (.21, 3.80), (.16, 3.86), (.12, 3.90), (.12, 3.98)], BRASS, 24, (x, 0, 0))
        q = Part()
        q.lathe([(.001, -.20), (.10, -.19), (.12, -.15), (.20, -.13), (.26, -.10), (.30, -.06), (.31, .0), (.30, .05), (.25, .08), (.19, .10), (.17, .14), (.10, .16), (.09, .26)], BRASS, 28)
        p.merge(q, lambda v: (x - s * v[1] * 1., CENTRE + v[0], s * v[2]))
        jewel(p, (x + s * .20, CENTRE, 0), (s, 0, 0), .075)
        for k in range(8):
            b = tau * k / 8
            ball = Part()
            ball.lathe([(.022 * cos(t) + 1e-4, .022 * sin(t)) for t in np.linspace(-pi / 2, pi / 2, 4)], BRASS, 6, (x + s * .10, CENTRE + .235 * cos(b), .235 * sin(b)))
            p.merge(ball)
        # A stay that leans against the pillar.
        p.tube([(x * .97, 1.36, 0), (x * .90, .95, 0), (x * .78, .62, 0)], .05, BRASS, 8)
    return p.finish('base', 40, occlusion=.35)


POSTS = [(-1.15, .55, 1.13, 2.62, .09), (1.0, .95, 1.13, 2.36, .08), (.55, -1.35, 1.13, 2.60, .09), (-.75, -1.2, 1.13, 2.30, .08), (1.55, -.15, 1.13, 2.15, .07), (-1.75, -.35, 1.13, 1.95, .06),
         (.15, 1.75, 1.13, 1.98, .07), (-1.45, 1.35, 1.13, 1.70, .05), (1.72, .85, 1.13, 1.62, .05), (1.4, -1.2, 1.13, 1.78, .05), (-.2, -1.95, 1.13, 1.75, .05), (-.55, 1.45, 1.13, 1.72, .05)]


def post(p, at, low, top, r):
    x, _, z = at
    h = top - low
    p.lathe([(r * 2.0, low), (r * 2.05, low + r * .5), (r * 1.4, low + r * .9), (r * 1.0, low + r * 1.3), (r * 1.0, low + h * .45), (r * 1.4, low + h * .47), (r * 1.45, low + h * .5), (r * 1.0, low + h * .53),
             (r * .95, top - r * 2.4), (r * 1.4, top - r * 2.1), (r * 1.5, top - r * 1.7), (r * .9, top - r * 1.4), (r * .8, top - r * .6), (r * .5, top - r * .15), (.001, top)], BRASS, 14, (x, 0, z))


def foot(p, a):
    """A sloping buttress with a jewel."""
    shape = [(2.98, -1.0), (3.42, -1.0), (3.42, -.72), (3.36, -.66), (3.34, -.50), (3.26, -.20), (3.18, .10), (3.20, .20), (3.18, .30), (2.98, .30)]
    wide = .30
    place = lambda x, y, z: (x * sin(a) + z * cos(a), y, x * cos(a) - z * sin(a))
    p.plate(shape, [], wide, BRASS, place, bevel=.03, segments=2)
    p.plate([(2.98, .44), (3.21, .44), (3.21, .60), (3.10, .74), (2.98, .74)], [], wide * .9, BRASS, place, bevel=.025)
    jewel(p, place(3.21, .54, 0), (sin(a), .0, cos(a)), .055)


WHEELS = [('wheel0', .92, 44, .09, 6), ('wheel1', .60, 30, .08, 5), ('wheel2', .36, 18, .07, 4), ('wheel3', .22, 12, .10, 0)]


def cradle():
    """Holds the planet: a meridian bow, a cap and a finial. Turns with nothing."""
    p = Part()
    y = 0
    r = .95
    bow = [((r + .075) * sin(a), (r + .075) * cos(a), 0) for a in np.linspace(.12, pi - .12, 33)]
    p.sweep([(-.035, -.02), (-.035, .02), (.035, .02), (.035, -.02)], bow, BRASS, up=lambda i: bow[i], open_profile=False)
    p.sweep([(-.035, -.02), (-.035, .02), (.035, .02), (.035, -.02)], [(-x, h, z) for x, h, z in bow], BRASS, up=lambda i: (-bow[i][0], bow[i][1], 0), open_profile=False)
    p.lathe([(.26, .90), (.36, .925), (.40, .955), (.40, .985), (.32, 1.0), (.27, 1.03), (.28, 1.06), (.20, 1.09), (.12, 1.12), (.09, 1.17), (.13, 1.21), (.15, 1.26), (.12, 1.31), (.06, 1.34), (.05, 1.38), (.085, 1.42), (.09, 1.46), (.05, 1.51), (.025, 1.56), (.03, 1.60), (.001, 1.66)], BRASS, 24)
    p.lathe([(.20, -1.02), (.36, -.985), (.42, -.955), (.40, -.92), (.28, -.90)], BRASS, 24)
    return p.finish('cradle', 40, occlusion=.2)


def planet():
    p = Part()
    n, m = 64, 32
    r = .95
    rows = [[(r * sin(pi * i / m) * cos(-tau * j / n), -r * cos(pi * i / m), r * sin(pi * i / m) * sin(-tau * j / n)) for j in range(n)] for i in range(m + 1)]
    p.grid(rows, [[(j / n, i / m) for j in range(n + 1)] for i in range(m + 1)], OCEAN, closed=True)
    return p.finish('planet', 80, occlusion=0)


def shutter():
    """A shell with round openings inside the planet. The lamp shines through them into the mist. It faces inwards, towards the lamp."""
    p = Part()
    n, m, r = 96, 48, .80
    rnd = np.random.default_rng(7)
    holes = []
    # At the stroke of the loop, 9.7 seconds, no opening faces the camera. Its ray would lie over the works like a veil.
    turned = 9.7 / 18 * tau
    def seen(x, y, z):
        x, y = x * cos(.3) - y * sin(.3), y * cos(.3) + x * sin(.3)
        return np.array((x * cos(turned) - z * sin(turned), y, x * sin(turned) + z * cos(turned)))

    camera, pier = seen(-.144, -.06, .988), seen(-.79, .22, -.57)
    for k in range(54):
        h = 1 - 2 * (k + .5) / 54
        a = k * 2.39996 + rnd.uniform(-.25, .25)
        s = math.sqrt(1 - h * h)
        way, wide = np.array((s * cos(a), h, s * sin(a))), rnd.uniform(.07, .16)
        if way @ camera < .72 and way @ pier < .95 and h < .36: # Little goes up, so the vault stays dark.
            holes.append((way, cos(wide)))
    point = lambda i, j: (r * sin(pi * i / m) * cos(tau * j / n), r * cos(pi * i / m), r * sin(pi * i / m) * sin(tau * j / n))
    points = [point(i, j) for i in range(m + 1) for j in range(n)]
    faces = []
    for i in range(m):
        for j in range(n):
            middle = np.array(point(i + .5, j + .5)) / r
            if any(middle @ way > wide for way, wide in holes):
                continue
            q = [i * n + j, i * n + (j + 1) % n, (i + 1) * n + (j + 1) % n, (i + 1) * n + j]
            faces.append((q[1:] if i == 0 else [q[0], q[1], q[3]] if i == m - 1 else q)[::-1])
    p.add(points, faces, [(0, 0)] * len(points), 'Dark')
    return p.finish('shutter', 80, occlusion=0)


def all_pieces():
    make_materials()
    base()
    for i, (inner, outer, thick, gems) in enumerate(((2.44, 2.80, .17, 8), (1.96, 2.26, .13, 6), (1.28, 1.50, .085, 6))):
        p = ring(f'ring{i}', inner, outer, thick, gems, (112, 96, 72)[i])
        # Pivots on the X axis reach to the next ring outside.
        for s in (-1, 1):
            q = Part()
            q.lathe([(.09, -.04), (.12, 0), (.11, .05), (.06, .07), (.055, .17), (.08, .19), (.08, .23), (.05, .25)], BRASS, 14)
            p.merge(q, lambda v: (s * (outer - .03 + v[1]), v[0], -s * v[2]))
        p.finish(f'ring{i}', 40, occlusion=.15)
    for name, r, teeth, wide, spokes in WHEELS:
        p = Part()
        gear(p, (0, 0, 0), r, teeth, wide, spokes)
        p.finish(name, 35, occlusion=.15)
    cradle(), planet(), shutter()
