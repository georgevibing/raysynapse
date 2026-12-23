# SPDX-License-Identifier: MIT
"""The building of The Drowned Choir as pieces. scene.hpp puts them together.

Side pieces stand on the +X side of the nave with the middle of their bay at Z = 0 and are mirrored for
the other side. A pier stands at its own origin. Water is at Y = 0 and the floor at Y = -1.3."""
from kit import *

FLOOR = -1.3
BAY = 8.
NAVE, WALL_IN, WALL_OUT, AISLE = 5.55, 5.2, 5.9, 12.1  # Pier axis, both faces of the arcade wall, face of the outer wall.
STONE, ASHLAR, GLASS = 'Stone', 'Ashlar', 'Glass'


def make_materials():
    material(STONE, maps='limestone', rough=.9, size=1.5)
    material(ASHLAR, maps='ashlar', rough=.9, size=4.)
    material(GLASS, (1, 1, 1), .25, maps='glass')
    material('Water', (.01, .05, .05), .06, maps='ripple')
    material('Dark', (.012, .013, .014), .9)


def roll(x, y, r, a, b, n=5):
    """An arc of a moulding, angles in degrees."""
    return [(x + r * cos(math.radians(mix(a, b, i / n))), y + r * sin(math.radians(mix(a, b, i / n)))) for i in range(n + 1)]


# ---- Piers --------------------------------------------------------------------------------------

SHAFTS = [(.42, .165, k * pi / 2) for k in range(4)] + [(.415, .105, pi / 4 + k * pi / 2 + d) for k in range(4) for d in (-.21, .21)]


def cluster(a):
    """Outline of a pier: a core with four thick and eight thin shafts."""
    best = .43
    for d, r, at in SHAFTS:
        s = d * sin(a - at)
        if abs(s) < r and cos(a - at) > 0:
            best = max(best, d * cos(a - at) + sqrt(r * r - s * s))
    return best


def octagon(a, r):
    step = pi / 4
    return r / cos((a + step / 2) % step - step / 2)


def pier_loop(y, blend, offset, octo, n=104):
    out = []
    for j in range(n):
        a = -tau * j / n
        r = mix(octagon(a, octo), cluster(a) + offset, blend)
        out.append((r * cos(a), y, r * sin(a)))
    return out


def pier():
    p = Part()
    p.moss = 1.
    p.loft([pier_loop(y, 0, 0, r, 48) for y, r in ((FLOOR, 1.04), (-.55, 1.04), (.0, 1.04), (.22, 1.04), (.27, .99), (.29, .93))], STONE)
    rings = [(.29, 0, 0, .93), (.31, 0, 0, .91), (.52, 0, 0, .91), (.565, 0, 0, .87), (.575, .55, .2, .84)]
    # The bases of the shafts: a wide roll, a hollow and a small roll.
    for a in range(-80, 91, 20):
        rings.append((.635 + .06 * sin(math.radians(a)), .8, .115 + .06 * cos(math.radians(a)), .8))
    rings += [(.70, .9, .10, .8), (.725, .95, .062, .8), (.765, 1, .055, .8)]
    for a in range(-90, 91, 30):
        rings.append((.805 + .034 * sin(math.radians(a)), 1, .040 + .034 * cos(math.radians(a)), .8))
    rings += [(.86, 1, .02, .8), (.90, 1, .004, .8), (.93, 1, 0, .8)]
    p.loft([pier_loop(*r) for r in rings], STONE)
    p.joint = 1.
    levels = [.93, 1.45, 2.0, 2.52]
    p.loft([pier_loop(y, 1, 0, 1) for y in levels], STONE)
    band = [(2.52, 1, 0, 1)] + [(2.60 + .045 * sin(math.radians(a)), 1, .012 + .045 * cos(math.radians(a)), 1) for a in range(-90, 91, 30)] + [(2.68, 1, 0, 1)]
    p.joint = 0.
    p.loft([pier_loop(*r) for r in band], STONE)
    p.joint = 1.
    p.loft([pier_loop(y, 1, 0, 1) for y in (2.68, 3.2, 3.75, 4.3, 4.72)], STONE)
    p.joint = 0.
    neck = [(4.72, 1, 0, 1)] + [(4.79 + .036 * sin(math.radians(a)), 1, .012 + .036 * cos(math.radians(a)), 1) for a in range(-90, 91, 30)] + [(4.84, 1, -.01, 1)]
    p.loft([pier_loop(*r) for r in neck], STONE)
    # The bell behind the leaves and the slab on top.
    p.loft([pier_loop(y, b, 0, r, 48) for y, b, r in ((4.84, .8, .56), (4.95, .3, .55), (5.1, 0, .57), (5.25, 0, .63), (5.36, 0, .72))], STONE)
    slab = [(5.36, .74), (5.365, .80)] + [(5.40 + .04 * sin(math.radians(a)), .80 + .04 * cos(math.radians(a))) for a in range(-90, 91, 30)] + \
           [(5.445, .80), (5.46, .82), (5.50, .885), (5.52, .90), (5.60, .90), (5.625, .885), (5.63, .7), (5.63, .001)]
    p.loft([pier_loop(y, 0, 0, r, 48) for y, r in slab], STONE)
    for tier, (count, y0, high, wide, r0, lean) in enumerate(((12, 4.85, .27, .125, .555, .11), (12, 5.0, .36, .15, .575, .20))):
        for k in range(count):
            leaf(p, tau * (k + .5 * tier) / count, y0, high, wide, r0, lean, k + tier * 31)
    # Broad leaves carry the four corners towards the arches.
    return p.finish('pier', 40, occlusion=.45)


def leaf(p, a, y0, high, wide, r0, lean, seed):
    """A carved leaf that grows up the bell and rolls over at the tip."""
    rnd = random.Random(seed)
    high *= rnd.uniform(.94, 1.05)
    a += rnd.uniform(-.02, .02)
    across = (-1, -.62, -.28, 0, .28, .62, 1)
    rows, table = [], []
    n = 10
    for i in range(n + 1):
        s = i / n
        # The spine: straight, then a curl of about 200 degrees.
        if s < .62:
            u = s / .62
            r, y = r0 + lean * u ** 2.2 * .72, y0 + high * .86 * u
        else:
            c = (s - .62) / .38 * math.radians(205)
            r = r0 + lean * .72 + .062 * (1 - cos(c)) + .004
            y = y0 + high * .86 + .062 * sin(c)
        w = wide * (sin(pi * min(1, .16 + s * .84)) ** .55) * (1 + .20 * abs(sin(3.5 * pi * s)))
        row, line = [], []
        for q in across:
            flat = abs(q)
            lift = .030 * (1 - flat ** 2) - .016 * max(0, 1 - flat / .16) + .010 * sin(6 * pi * s + 2.4 * flat) * flat
            if s < .7:
                lift -= .03 * flat ** 3
            b = a + q * w / max(.3, r)
            rr = r + lift
            row.append((rr * cos(b), y - .035 * flat ** 2 * s, rr * sin(b)))
            line.append((b * r0, y))
        rows.append(row)
        table.append(line)
    p.grid(rows, table, STONE, flip=True)


# ---- Vault shafts, arcade and upper wall ---------------------------------------------------------

def shaft():
    """Three slim shafts from the pier to the vault, on the wall face at Z = 0 of a pier."""
    p = Part()
    def loop(y, grow, n=30):
        out = []
        circles = ((.02, 0, .115), (-.02, .16, .075), (-.02, -.16, .075))
        for j in range(n + 1):
            a = mix(-pi / 2 - .12, pi / 2 + .12, j / n)
            best = .05
            for cx, cz, r in circles:
                dx, dz = cos(a), sin(a)
                b = dx * cx + dz * cz
                h = b * b - (cx * cx + cz * cz - (r + grow) ** 2)
                if h > 0:
                    best = max(best, b + sqrt(h))
            out.append((WALL_IN + .02 - best * cos(a), y, best * sin(a)))
        return out
    def run(levels):
        rows = [loop(*l) for l in levels]
        table = [[(j * .024, l[0]) for j in range(len(rows[0]))] for l in levels]
        p.grid(rows, table, STONE, flip=True)
    p.joint = 1.
    run([(5.6, .05), (5.68, .055), (5.72, .02), (5.78, 0), (6.4, 0), (7.1, 0), (7.8, 0), (8.08, 0)])
    p.joint = 0.
    run([(8.08, 0), (8.10, .03), (8.13, .035), (8.16, .02), (8.18, .0), (8.26, .02), (8.36, .07), (8.40, .11), (8.41, .13), (8.48, .135), (8.50, .1), (8.52, .0)])
    for k in range(5):
        a = mix(-1.15, 1.15, k / 4)
        q = Part()
        leaf(q, 0, 8.17, .20, .062, .11, .07, 60 + k)
        turn = pi - a
        p.merge(q, lambda v: (WALL_IN - .01 + v[0] * cos(turn) - v[2] * sin(turn), v[1], v[0] * sin(turn) + v[2] * cos(turn)))
    return p.finish('shaft', 40)


ARCADE = arch(3.35, 1.69, n=20)  # Springs at 5.6.
SPRING = 5.6


def arcade_profile():
    # Sideways through the wall, outwards towards the opening is negative here.
    half = [(-.47, .36), (-.47, .28), (-.40, .24)] + roll(-.40, .20, .04, 90, -90, 3) + [(-.36, .13), (-.35, .06)] + \
        roll(-.29, .03, .055, 150, -30, 4) + [(-.22, .02), (-.20, -.02)] + roll(-.13, -.07, .06, 140, -60, 4) + [(-.07, -.10)] + roll(0, -.13, .062, 200, 270, 3)
    return half + [(-x, y) for x, y in reversed(half[:-1])]


def bay():
    """Arcade arch, wall and clerestory of one bay."""
    p = Part()
    # Wall with the arch, the window above and two sunk roundels.
    top = arch(4., 0, rise=7.3 * .985, n=16)
    edge = [(-4., SPRING), (-4., 8.4)] + [(x, 8.4 + y) for x, y in vault_wall(16)] + [(4., 8.4), (4., SPRING)]
    hole = [(x, SPRING + y) for x, y in ARCADE]
    outline = edge + [(x * 1.02, y + .02 if 0 < i < len(hole) - 1 else y) for i, (x, y) in enumerate(hole)][::-1]
    clear_half = 1.7
    window = [(-clear_half, 11.75), (clear_half, 11.75)] + [(x, 13.0 + y) for x, y in arch(clear_half, .9, n=10)][::-1]
    discs = [circle(.50, 24, s * 3.02, 9.62) for s in (-1, 1)]
    p.plate(outline, [window] + discs, WALL_OUT - WALL_IN, ASHLAR, lambda x, y, z: (NAVE + z, y, x), bevel=.012)
    # Moulded arch.
    profile = arcade_profile()
    path = [(NAVE, SPRING + y, x) for x, y in ARCADE]
    middle = lambda i: (0, max(.02, ARCADE[i][1] + (0 if ARCADE[i][1] else 0)) * .9, ARCADE[i][0] + (1.69 if ARCADE[i][0] < 0 else -1.69) * (1 if abs(ARCADE[i][0]) > .01 else 0))
    p.sweep(profile, path, STONE, up=middle, flip=True)
    # A row of small balls in the outer hollow of the nave side.
    for i in range(3, len(ARCADE) - 3, 1):
        if i == len(ARCADE) // 2:
            continue
        x, y = ARCADE[i]
        dx, dy = (x - 1.69, y) if x < 0 else (x + 1.69, y)
        l = hypot(dx, dy)
        k = .16 / l
        ball(p, (WALL_IN - .015, SPRING + y + dy * k, x + dx * k), .035)
    # Roundels: a cusped ring in front of a disc of glass.
    for s in (-1, 1):
        ring = Part()
        ring.plate(circle(.53, 28), [foil(.41, 4, .36, 7, pi / 4)], .10, STONE, lambda x, y, z: (WALL_IN + .13 + z, 9.62 + y, s * 3.02 + x), bevel=.022)
        p.merge(ring)
        medallion(p, (WALL_IN + .22, 9.62, s * 3.02), .47, 3 if s < 0 else 9, lambda a, r: (0, r * sin(a), r * cos(a)))
        rim = [(WALL_IN - .0, 9.62 + y, s * 3.02 + x) for x, y in circle(.54, 28)]
        p.sweep([(-.05, .0), (-.045, .035), (-.0, .05), (.035, .03), (.045, -.03), (.0, -.05)], rim, STONE,
                up=lambda i: (-1, 0, 0), closed=True, open_profile=True)
    # String course below the window.
    course = [(-.12, 0), (-.115, .05), (-.07, .10), (-.02, .125), (.04, .13), (.05, .09), (.02, .07), (.0, .04), (.03, 0)]
    p.sweep([(-a, b) for a, b in course][::-1], [(WALL_IN, 11.12, z) for z in np.linspace(-4, 4, 9)], STONE, up=(-1, 0, 0), flip=True)
    window_stone(p, clear_half, 11.75, 13.0, .9, WALL_IN, 5.62, 2, face=-1)
    return p.finish('bay', 38, occlusion=.5, cut=1.)


def ball(p, at, r):
    x, y, z = at
    p.lathe([(r * cos(a) + 1e-5, r * sin(a)) for a in np.linspace(-pi / 2, pi / 2, 5)], STONE, 7, (x, y, z))


def crown(s, half, offset):
    """Height of the vault above its springing at share s of the way from the crown to the wall."""
    r = half + offset
    return sqrt(max(0, r * r - (s * half + offset) ** 2))


NAVE_VAULT, AISLE_VAULT = (WALL_IN, 2.525, 8.4), (3.1, 1.57, 6.9)


def vault_wall(n):
    half, offset, _ = NAVE_VAULT
    return [(4 * s, crown(abs(s), half, offset)) for s in np.linspace(-1, 1, 2 * n + 1)[1:-1]]


RIB = [(-.17, .16), (-.17, .02), (-.135, -.02)] + roll(-.10, -.05, .04, 160, 330, 4) + [(-.045, -.07)] + roll(0, -.13, .055, 160, 380, 7) + \
      [(.045, -.07)] + roll(.10, -.05, .04, 210, 380, 4) + [(.135, -.02), (.17, .02), (.17, .16)]


def rib(p, path, normals, scale=1., open_from=None):
    p.sweep([(x * scale, y * scale) for x, y in RIB], path, STONE, up=lambda i: normals[i], flip=True)


def vault(name, half, offset, spring, centre, hole=None):
    """One bay of ribbed vault. hole is (x, z, radius) of the broken place in local coordinates."""
    p = Part()
    p.moss = .5
    rnd = random.Random(5)
    H = lambda s: spring + crown(min(1, abs(s)), half, offset)
    def height(x, z):
        return H(min(abs(x - centre) / half, abs(z) / 4))
    edge = lambda a: hole[2] * (1 + .16 * noise(3, a * 1.3) + .10 * noise(4, a * 3.7) + .05 * noise(9, a * 9))
    def inside(x, z, grow=0.):
        if not hole:
            return False
        dx, dz = x - hole[0], z - hole[1]
        return hypot(dx, dz) < edge(atan2(dz, dx) % tau) + grow
    # The shells between the ribs, their stones in courses along the ridge.
    n = 14 if half > 4 else 9
    cells(p, half, centre, H, n, inside if hole else None, offset)
    if centre:
        # The shell of an aisle runs on into the wall of the nave, above the arcade.
        x, zs = centre - half, [4 * i / 8 for i in range(-8, 9)]
        p.grid([[(x - .5 * j, H(abs(z) / 4), z) for j in (0, 1)] for z in zs], lambda i, j: (zs[i], .5 * j), ASHLAR, flip=False)
    # Ribs: over the nave at the end of the bay, both diagonals and the two ridges.
    def path_of(points):
        path = [(x, height(x, z), z) for x, z in points]
        normals = []
        for i in range(len(path)):
            a, b = Vector(path[max(0, i - 1)]), Vector(path[min(len(path) - 1, i + 1)])
            t = (b - a).normalized()
            up = Vector((0, 1, 0))
            up = up - t * up.dot(t)
            normals.append(up if up.length > .05 else Vector((centre - path[i][0], .0, -path[i][2])) * -1)
        return path, normals
    steps = 15 if half > 4 else 10
    share = [((i / steps) ** .8) for i in range(steps + 1)]
    line = [-s for s in reversed(share)] + share[1:]
    def broken(points):
        """Splits a rib where the vault has fallen."""
        runs, run = [], []
        for x, z in points:
            if inside(x, z, -.18):
                if len(run) > 1:
                    runs.append(run)
                run = []
            else:
                run.append((x, z))
        if len(run) > 1:
            runs.append(run)
        return runs
    for sign in (-1, 1):
        for run in broken([(centre + half * s, sign * 4 * s) for s in line]):
            path, normals = path_of(run)
            p.sweep(RIB, path, STONE, up=lambda i: normals[i], flip=True, caps=len(run) < len(line))
    for run in broken([(centre + half * s, 0) for s in np.linspace(-1, 1, 17)]) + broken([(centre, 4 * s) for s in np.linspace(-1, 1, 13)]):
        path, normals = path_of(run)
        p.sweep([(x * .8, y * .8) for x, y in RIB], path, STONE, up=lambda i: (0, 1, 0), flip=True, caps=True)
    trans = [(centre + half * s, H(s), 4.) for s in line]
    ups = []
    for i in range(len(trans)):
        a, b = Vector(trans[max(0, i - 1)]), Vector(trans[min(len(trans) - 1, i + 1)])
        t = (b - a).normalized()
        ups.append(Vector((0, 0, 1)).cross(t) * (1 if Vector((0, 0, 1)).cross(t).y > 0 or abs(t.y) > .99 else -1))
    for i, s in enumerate(line):
        ups[i] = Vector((line[i] * half + (offset if line[i] > 0 else -offset if line[i] < 0 else 0), crown(abs(s), half, offset), 0)).normalized() if s else Vector((0, 1, 0))
    p.sweep([(x * 1.35, y * 1.35) for x, y in RIB], trans, STONE, up=lambda i: ups[i], flip=True)
    if not hole or not inside(centre, 0, .2):
        boss(p, (centre, H(0) - .12, 0), .34 if half > 4 else .24)
    if hole:
        jagged(p, hole, edge, height, rnd)
    return p.finish(name, 40, occlusion=.45)


def arc_length(s, half, offset):
    r = half + offset
    return r * (math.asin(min(1, (s * half + offset) / r)) - math.asin(offset / r))


def cells(p, half, centre, H, n, inside, offset):
    """The shells. In each quarter two triangles meet at the diagonal."""
    m = 14 if inside else 7
    if inside:
        n = 22
    for sx in (-1, 1):
        for sz in (-1, 1):
            for wall in (0, 1):
                rows, table = [], []
                for i in range(n + 1):
                    s = i / n
                    rise = H(s)
                    row, line = [], []
                    for j in range(m + 1):
                        t = mix(s, 1, j / m)  # From the diagonal to the edge of the bay.
                        u, w = (t, s) if wall else (s, t)
                        row.append((centre + sx * half * u, rise, sz * 4 * w))
                        line.append(((t * (half if wall else 4)) + 1.7 * wall, arc_length(s, half, offset) * (1 if not wall else 1)))
                    rows.append(row)
                    table.append(line)
                a, b, c = (Vector(rows[i][j]) for i, j in ((n // 2, 1), (n // 2, 3), (n // 2 + 1, 3)))
                front = (b - a).cross(c - a).y < 0  # Seen from below.
                if not inside:
                    p.grid(rows, table, ASHLAR, flip=not front)
                    continue
                points = [q for r in rows for q in r]
                uvs = [q for r in table for q in r]
                faces = []
                w_ = m + 1
                for i in range(n):
                    for j in range(m):
                        ids = [i * w_ + j, i * w_ + j + 1, (i + 1) * w_ + j + 1, (i + 1) * w_ + j]
                        if all(inside(points[q][0], points[q][2]) for q in ids):
                            continue
                        faces.append(ids if front else ids[::-1])
                p.add(points, faces, uvs, ASHLAR)


def jagged(p, hole, edge, height, rnd):
    """The broken rim: stones of the shell in section, some of them loose."""
    n = 96
    lower, upper, outer = [], [], []
    for j in range(n):
        a = tau * j / n
        r = edge(a) + .10
        x, z = hole[0] + r * cos(a), hole[1] + r * sin(a)
        y = height(x, z) - .02
        lower.append((x, y, z))
        r2 = r + .10 + .09 * noise(7, a * 9)
        x2, z2 = hole[0] + r2 * cos(a), hole[1] + r2 * sin(a)
        upper.append((x2, y + .42 + .1 * noise(8, a * 6), z2))
    p.loft([lower, upper], STONE, flip=False)
    for j in range(46):
        a = tau * (j + rnd.random()) / 46
        r = edge(a) + rnd.uniform(-.02, .16)
        x, z = hole[0] + r * cos(a), hole[1] + r * sin(a)
        size = (rnd.uniform(.22, .5), rnd.uniform(.16, .30), rnd.uniform(.2, .42))
        p.box((x, height(x, z) + rnd.uniform(.02, .22), z), size, STONE, .02, turn=-a + rnd.uniform(-.4, .4), wear=.18, seed=j,
              tilt=(rnd.uniform(-.25, .25), rnd.uniform(-.25, .25)))


def boss(p, at, r):
    """A carved stone where the ribs meet: a ring of leaves round a flower."""
    x, y, z = at
    p.lathe([(.01, -.17 * r / .34), (.10 * r / .34, -.165 * r / .34), (.17 * r / .34, -.12 * r / .34), (.20 * r / .34, -.05), (r * .9, -.03), (r, .02), (r, .2)], STONE, 24, at)
    for k in range(10):
        a = tau * k / 10
        q = Part()
        rows, table = [], []
        for i in range(6):
            s = i / 5
            w = .085 * r / .34 * sin(pi * (.2 + .8 * s)) ** .6 * (1 + .2 * abs(sin(3 * pi * s)))
            rows.append([(mix(.13, 1.06, s) * r, -.05 - .07 * sin(pi * s) + .02 * abs(e) * s - (.02 if e == 0 else 0), e * w) for e in (-1, -.5, 0, .5, 1)])
            table.append([(s * r, e * w) for e in (-1, -.5, 0, .5, 1)])
        q.grid(rows, table, STONE, flip=True)
        p.merge(q, lambda v: (x + v[0] * cos(a) - v[2] * sin(a), y + v[1], z + v[0] * sin(a) + v[2] * cos(a)))


# ---- Windows ------------------------------------------------------------------------------------

def window_shape(half, sill, spring, offset, n=12, grow=0.):
    a = arch(half + grow, offset, n=n)
    return [(-half - grow, sill - grow)] + [(x, spring + y) for x, y in a] + [(half + grow, sill - grow)]


def window_stone(p, half, sill, spring, offset, face_x, glass_x, lights, face=-1):
    """Frame, mullions, tracery and glass of one window in a wall whose visible face is at face_x."""
    path2 = window_shape(half, sill, spring, offset)
    path = [(face_x, y, x) for x, y in path2]
    def out(i):
        x, y = path2[i]
        if y <= sill + 1e-6:
            return Vector((0, -.7, 1. if x > 0 else -1.))
        if y <= spring + 1e-6:
            return Vector((0, 0, x))
        return Vector((0, y - spring, x + (offset if x > 0 else -offset if x < 0 else 0)))
    deep = glass_x - face_x
    # Profile: sideways is depth into the wall, outwards is away from the opening.
    profile = [(.03, .16), (-.05, .15), (-.06, .10), (-.03, .07), (.0, .06)] + roll(.05, .03, .045, 90, -60, 4) + [(.10, -.01)] + \
        roll(.17, -.035, .05, 110, -70, 5) + [(.22, -.09), (deep, -.14)]
    p.sweep([(x, y) for x, y in profile], path, STONE, up=out, flip=False)
    # Sloping sill.
    p.grid([[(face_x - .10, sill - .13, z), (face_x - .10, sill - .09, z), (glass_x, sill + .22, z)] for z in np.linspace(-half, half, 5)],
           lambda i, j: (i * half / 2, j * .25), STONE, flip=True)
    inner = [(x * (half - .1) / half, y if y > spring else y) for x, y in window_shape(half, sill, spring, offset)]
    wide = 2 * half / lights
    holes, panes = [], []
    head = spring + (.25 if lights > 2 else .05)
    for k in range(lights):
        c = -half + wide * (k + .5)
        w = wide / 2 - .075
        light_arch = [(c + x, head - .55 * w + y) for x, y in cusped(w, .55 * w)]
        light = [(c - w, sill + .16)] + light_arch + [(c + w, sill + .16)]
        holes.append(light)
        top = max(y for _, y in light_arch)
        panes.append((c, w, sill + .16, top))
    rounds = []
    peak = spring + sqrt((half + offset) ** 2 - offset ** 2)
    if lights == 3:
        rounds = [(0, mix(spring, peak, .66), half * .30, 6, pi / 2), (-half * .43, mix(spring, peak, .40), half * .215, 4, pi / 4),
                  (half * .43, mix(spring, peak, .40), half * .215, 4, pi / 4)]
    else:
        rounds = [(0, mix(spring, peak, .56), half * .27, 5, pi / 2)]
    for x, y, r, lobes, turn in rounds:
        holes.append(foil(r, lobes, .36, 6, turn, x, y))
    if lights == 3:
        for s in (-1, 1):
            holes.append([(s * half * .20, mix(spring, peak, .33)), (s * half * .255, mix(spring, peak, .505)), (s * half * .05, mix(spring, peak, .34))][:: s])
    place = lambda x, y, z: (glass_x - .10 + z, y, x)
    p.plate([(x * 1.0, y) for x, y in window_shape(half - .02, sill, spring, offset)], holes, .16, STONE, place, bevel=.045, segments=2)
    # Slim round shafts stand in front of the mullions.
    for k in range(lights + 1):
        z = -half + wide * k
        z = min(max(z, -half + .05), half - .05)
        p.lathe([(.05, 0), (.052, .05), (.038, .09), (.034, .12), (.034, head - sill - .55 * wide / 2), (.05, head - sill - .55 * wide / 2 + .03),
                 (.036, head - sill - .55 * wide / 2 + .06), (.055, head - sill - .55 * wide / 2 + .16)], STONE, 8, (glass_x - .19, sill + .15, z))
    # Glass. The atlas has four tall lights above, sixteen medallions below them. pieces.hpp shifts the lights in each bay.
    for k, (c, w, low, high) in enumerate(panes):
        u0 = .25 * k
        steps = 7
        rows = [[(glass_x, mix(low, high, i / steps), c + w * q) for q in (-1.05, 0, 1.05)] for i in range(steps + 1)]
        p.grid(rows, lambda i, j: (u0 + .003 + .244 * j / 2, .502 + .496 * i / steps), GLASS, flip=face > 0)
    for k, (x, y, r, lobes, turn) in enumerate(rounds):
        medallion(p, (glass_x, y, x), r * 1.03, [5, 1, 2][k % 3] if lights == 3 else 6, lambda a, s: (0, s * sin(a), s * cos(a)))
    # Small gaps of the tracery show plain blue glass.
    ring = window_shape(half - .05, spring - .3, spring, offset)
    p.add([(glass_x + .012, y, x) for x, y in ring], [list(range(len(ring)))[::-1]], [(.51 + .48 * (x / half + 1) / 2, .01 + .48 * min(1, (y - spring + .3) / 4)) for x, y in ring], GLASS)


def cusped(w, rise):
    """A pointed arch with two inner points, as (x, y) from the left springing to the right one."""
    out = []
    base = arch(w, w * .55, n=8)
    top = max(y for _, y in base)
    for i, (x, y) in enumerate(base):
        s = i / (len(base) - 1)
        pull = max(0, 1 - abs(abs(2 * s - 1) - .52) / .14) ** 1.6 * w * .17
        l = hypot(x, y - top * .3) or 1
        out.append((x - x / l * pull, y - (y - top * .3) / l * pull))
    return out


def medallion(p, at, r, cell, place, turn=0.):
    """Glass disc from one of the sixteen medallions, counted from the upper left."""
    column, row = cell % 4, cell // 4
    cx, cy = .125 * (column + .5), .5 - .125 * (row + .5)
    n = 20
    points = [at] + [tuple(a + b for a, b in zip(at, place(tau * i / n, r))) for i in range(n)]
    uvs = [(cx, cy)] + [(cx + .0600 * cos(tau * i / n + turn), cy + .0600 * sin(tau * i / n + turn)) for i in range(n)]
    p.add(points, [(0, i + 1, (i + 1) % n + 1) for i in range(n)], uvs, GLASS)


def aisle():
    """Outer wall of one bay: a tall window and a row of blind arches at the water."""
    p = Part()
    half, sill, spring, offset = 2.2, 2.35, 6.0, 1.5
    outline = [(-4, FLOOR), (4, FLOOR), (4, 11.6), (-4, 11.6)]
    p.plate(outline, [window_shape(half, sill, spring, offset)], .5, ASHLAR, lambda x, y, z: (AISLE + .25 - z, y, x), bevel=.01, back=False)
    window_stone(p, half, sill, spring, offset, AISLE, AISLE + .42, 3)
    course = [(-.10, 0), (-.095, .05), (-.05, .09), (.03, .10), (.05, .06), (.02, .03), (.05, 0)]
    p.sweep([(-a, b) for a, b in course][::-1], [(AISLE, 2.05, z) for z in np.linspace(-4, 4, 9)], STONE, up=(-1, 0, 0), flip=True)
    # Blind arches between the vault shafts.
    count, wide = 6, 1.13
    holes = []
    for k in range(count):
        c = (k - (count - 1) / 2) * wide
        holes.append([(c - .44, .30)] + [(c + x, 1.22 + y) for x, y in cusped(.44, .3)] + [(c + .44, .30)])
    p.plate([(-3.42, FLOOR), (3.42, FLOOR), (3.42, 1.98), (-3.42, 1.98)], holes, .20, STONE, lambda x, y, z: (AISLE - .10 - z, y, x), bevel=.03, back=False)
    for k in range(count + 1):
        z = (k - count / 2) * wide
        p.lathe([(.085, .26), (.09, .33), (.06, .37), (.052, .42), (.052, .98), (.075, 1.01), (.055, 1.04), (.07, 1.12), (.10, 1.19), (.105, 1.24)], STONE, 10, (AISLE - .24, 0, z))
    # Vault shafts of the aisle at both ends.
    for z in (-4, 4):
        s = -1 if z > 0 else 1
        for dz, r in ((0, .13), (.17, .08)):
            p.lathe([(r + .07, FLOOR), (r + .07, .3), (r + .02, .36), (r + .05, .42), (r, .48), (r, 2.0), (r, 3.6), (r, 5.2), (r, 6.5), (r + .03, 6.53), (r + .0, 6.57),
                     (r + .02, 6.66), (r + .10, 6.80), (r + .11, 6.9), (r, 6.92)], STONE, 12, (AISLE - .02, 0, z + s * dz))
    return p.finish('aisle', 38, occlusion=.5, cut=1.)


# ---- The end of the choir -------------------------------------------------------------------------

ROSE_Y, ROSE = 9.45, 4.05


def rose():
    """End wall with the rose window. Its face stands at Z = 0 and looks to +Z."""
    p = Part()
    half, offset, spring = NAVE_VAULT
    top = [(half * s, spring + crown(abs(s), half, offset) + .25) for s in np.linspace(-1, 1, 25)]
    p.plate([(-6.2, FLOOR), (6.2, FLOOR), (6.2, spring)] + top[::-1] + [(-6.2, spring)], [circle(ROSE, 64, 0, ROSE_Y)], .6, ASHLAR, lambda x, y, z: (x, y, z - .3), bevel=.01, back=False)
    ring = lambda r, z: [(r * cos(a), ROSE_Y + r * sin(a), z) for a in np.linspace(0, tau, 73)[:-1]]
    away = lambda r: (lambda i: (cos(tau * i / 72), sin(tau * i / 72), 0))
    # Deep moulded ring. Sideways is towards the viewer.
    profile = [(.0, .72), (.07, .70), (.10, .64), (.06, .58), (.03, .55)] + [(-x, y) for x, y in roll(-.05, .46, .075, 80, -80, 5)] + [(.0, .36)] + \
        [(-x, y) for x, y in roll(.05, .27, .07, 110, -80, 5)] + [(-.12, .17)] + [(-x, y) for x, y in roll(.17, .10, .06, 110, -80, 5)] + [(-.24, .02), (-.34, -.04)]
    p.sweep(profile, ring(ROSE, 0), STONE, up=away(ROSE), closed=True, flip=True)
    for k in range(60):
        a = tau * (k + .5) / 60
        ball(p, ((ROSE + .36) * cos(a), ROSE_Y + (ROSE + .36) * sin(a), .03), .045)
    # Tracery: a flower in the middle, twelve small lights, twelve large ones.
    holes = [foil(.98, 8, .26, 6, 0, 0, ROSE_Y)]
    glass = []
    for k in range(12):
        a = tau * (k + .5) / 12
        holes.append(foil(.70, 6, .24, 6, a, 3.10 * cos(a), ROSE_Y + 3.10 * sin(a)))
        glass.append((3.10 * cos(a), 3.10 * sin(a), .73, [0, 5][k % 2] + k // 4 % 2 * 2, a))
        holes.append(circle(.36, 14, 1.66 * cos(a), ROSE_Y + 1.66 * sin(a)))
        glass.append((1.66 * cos(a), 1.66 * sin(a), .38, 8 + k % 4, a))
        b = tau * k / 12
        # Between them small triangles with round sides.
        for r, s, side in ((3.74, .155, 0), (2.26, .22, 1)):
            holes.append(circle(s, 10, r * cos(b), ROSE_Y + r * sin(b)))
            glass.append((r * cos(b), r * sin(b), s * 1.05, 12 + k % 4 if side else 1, b))
    p.plate(circle(ROSE - .02, 72, 0, ROSE_Y), holes, .24, STONE, lambda x, y, z: (x, y, z - .30), bevel=.05, segments=2)
    # Thin rolls round every light.
    for k in range(12):
        a = tau * (k + .5) / 12
        for r, s in ((3.10, .735), (1.66, .395)):
            path = [(r * cos(a) + s * cos(b), ROSE_Y + r * sin(a) + s * sin(b), -.17) for b in np.linspace(0, tau, 25)[:-1]]
            p.tube(path, .028, STONE, 5, closed=True)
    for r in (1.09, 2.22):
        p.tube([(r * cos(b), ROSE_Y + r * sin(b), -.175) for b in np.linspace(0, tau, 49)[:-1]], .035, STONE, 6, closed=True)
    disc = lambda a, s: (s * cos(a), s * sin(a), 0)
    for x, y, r, cell, turn in glass:
        medallion(p, (x, ROSE_Y + y, -.33), r, cell, disc, turn)
    medallion(p, (0, ROSE_Y, -.33), 1.02, 13, disc)
    # Rows of sunk arches under the rose.
    holes = []
    for k in range(10):
        c = (k - 4.5) * 1.02
        holes.append([(c - .38, 2.6)] + [(c + x, 4.1 + y) for x, y in cusped(.38, .3)] + [(c + .38, 2.6)])
    p.plate([(-5.2, 2.3), (5.2, 2.3), (5.2, 4.95), (-5.2, 4.95)], holes, .22, STONE, lambda x, y, z: (x, y, z + .10), bevel=.03, back=False)
    return p.finish('rose', 38, occlusion=.6, cut=1.)


def flank():
    """End wall of an aisle, with a slim window. For the +X side, its face at Z = 0."""
    p = Part()
    c = 9.
    half, sill, spring, offset = 1.25, 2.6, 6.6, .9
    turn = lambda x, y, z: (c + x, y, z - .25)
    p.plate([(-3.4, FLOOR), (3.3, FLOOR), (3.3, 11.6), (-3.4, 11.6)], [window_shape(half, sill, spring, offset)], .5, ASHLAR, turn, bevel=.01, back=False)
    q = Part()
    window_stone(q, half, sill, spring, offset, 0, .42, 2)
    p.merge(q, lambda v: (c + v[2], v[1], -v[0]))
    return p.finish('flank', 38, occlusion=.5, cut=1.)


def west():
    """Plain wall that closes the nave behind the first camera, with a barred door. Looks to -Z from Z = 0."""
    p = Part()
    half, offset, spring = NAVE_VAULT
    top = [(half * s, spring + crown(abs(s), half, offset) + .25) for s in np.linspace(-1, 1, 25)]
    door = window_shape(1.5, FLOOR + .02, 2.6, .8)
    face = lambda x, y, z: (-x, y, .3 - z)
    p.plate([(-6.2, FLOOR), (6.2, FLOOR), (6.2, spring)] + top[::-1] + [(-6.2, spring)], [door, window_shape(1.8, 6.6, 9.8, .9)], .6, ASHLAR, face, bevel=.01, back=False)
    q = Part()
    window_stone(q, 1.8, 6.6, 9.8, .9, 0, .42, 2)
    p.merge(q, lambda v: (-v[2], v[1], v[0]))
    path = [(-x, y, 0) for x, y in door]
    p.sweep([(.05, .30), (-.05, .28), (-.07, .2), (0, .14), (.06, .12), (.12, .05), (.3, 0)], path, STONE,
            up=lambda i: (path[i][0], max(0, path[i][1] - 2.6), 0) if abs(path[i][0]) > .05 or path[i][1] > 3 else (0, 1, 0), flip=True)
    p.add([(x, y, .34) for x, y in door], [list(range(len(door)))[::-1]], door, 'Dark')
    return p.finish('west', 38, occlusion=.5, cut=1.)


def steps():
    """The round steps before the altar, the edge of the pit and the floor."""
    p = Part()
    n = 48
    profile = []
    y = 1.42
    r = 3.18
    for k in range(13):
        profile += [(r, y - .21), (r, y - .035), (r - .012, y - .012), (r - .035, y)]
        r += .377
        y -= .21
    rows = [[(rr * cos(a), yy, rr * sin(a)) for a in np.linspace(-.35, pi + .35, n + 1)] for rr, yy in reversed(profile)]
    length = [0.]
    pairs = list(reversed(profile))
    for a, b in zip(pairs, pairs[1:]):
        length.append(length[-1] + dist(a, b))
    p.grid(rows, lambda i, j: (j * .22, length[i]), STONE, flip=True)
    p.add([(3.15 * cos(a), 1.42, 3.15 * sin(a)) for a in np.linspace(-.35, pi + .35, n + 1)] + [(-5.3, 1.42, -2.8), (5.3, 1.42, -2.8)][::1],
          [list(range(n + 3))[::-1]], [(3.15 * cos(a), 3.15 * sin(a)) for a in np.linspace(-.35, pi + .35, n + 1)] + [(-5.3, -2.8), (5.3, -2.8)], ASHLAR)
    return p.finish('steps', 30, occlusion=.4, cut=1.)


def floor():
    """The floor of the whole church, with the round pit of the orrery at the origin, 56 m long to -12 and +44."""
    p = Part()
    p.moss = .7
    pit = 4.62
    x0, x1, z0, z1 = -12.6, 12.6, -13.4, 44.
    # Rings round the pit, then a grid.
    ring = lambda r, y: [(r * cos(-tau * j / 48), y, r * sin(-tau * j / 48)) for j in range(48)]
    p.loft([ring(r, y) for r, y in ((pit, -4.8), (pit, -2.9), (pit, FLOOR - .75), (pit, FLOOR - .42), (pit + .42, FLOOR - .40), (pit + .44, FLOOR - .02), (pit + .44, FLOOR + .14),
                                    (pit + .47, FLOOR + .17), (pit + .80, FLOOR + .17), (pit + .83, FLOOR + .14), (pit + .83, FLOOR))][::-1], STONE)
    p.add([(x, -4.8, z) for x, _, z in ring(pit, 0)], [list(range(48))], [(x, z) for x, _, z in ring(pit, 0)], STONE)
    square = 6.
    count = 48
    outer = []
    for j in range(count):
        a = -tau * j / count
        k = square / max(abs(cos(a)), abs(sin(a)))
        outer.append((k * cos(a), FLOOR, k * sin(a)))
    rows = [ring(pit + .83, FLOOR), [tuple(mix(a, b, .4) for a, b in zip(p1, p2)) for p1, p2 in zip(ring(pit + .83, FLOOR), outer)], outer]
    points = [q for r in rows for q in r]
    faces = [[(i + 1) * count + j, (i + 1) * count + (j + 1) % count, i * count + (j + 1) % count, i * count + j] for i in range(2) for j in range(count)]
    p.add(points, faces, [(x, z) for x, _, z in points], ASHLAR)
    xs, zs = [x0, -9, -6, -3, 0, 3, 6, 9, x1], [z0, -9.5, -6, -3, 0, 3, 6] + list(np.linspace(8, z1, 19))
    for i in range(len(zs) - 1):
        for j in range(len(xs) - 1):
            if -6 <= xs[j] < 6 and -6 <= zs[i] < 6:
                continue
            q = [(xs[j], FLOOR, zs[i]), (xs[j], FLOOR, zs[i + 1]), (xs[j + 1], FLOOR, zs[i + 1]), (xs[j + 1], FLOOR, zs[i])]
            p.add(q, [[0, 1, 2, 3]], [(x, z) for x, _, z in q], ASHLAR)
    return p.finish('floor', 38, occlusion=0, cut=1.)


def water():
    p = Part()
    p.add([(-12.6, 0, -9.), (-12.6, 0, 56.5), (12.6, 0, 56.5), (12.6, 0, -9.)], [[0, 1, 2, 3]], [(-12.6, 9.), (-12.6, -56.5), (12.6, -56.5), (12.6, 9.)], 'Water')
    return p.finish('water', 30, occlusion=0)


def hull(hole=(1.87, 9.98, 2.95)):
    """A dark box around the whole church. It keeps the sun and the sky out of every seam. Light comes in through one round hole."""
    p = Part()
    side, end, west, top, eaves, wall = 12.95, -2.2, 57.4, 16.3, 12.9, 6.05
    def quad(*q, reach=.2):
        # Two faces with a little room between them, because shadows and views look from both sides.
        q = [Vector(v) for v in q]
        n = (q[1] - q[0]).cross(q[2] - q[0]).normalized() * .05
        if reach:
            # Neighbours cross each other, so nothing shines through where they meet.
            middle = sum(q, Vector()) / 4
            u, v = (q[1] - q[0]).normalized(), (q[2] - q[1]).normalized()
            q = [w + u * math.copysign(reach, (w - middle).dot(u)) + v * math.copysign(reach, (w - middle).dot(v)) for w in q]
        p.add([tuple(v + n) for v in q], [[0, 1, 2, 3]], [(0, 0)] * 4, 'Dark')
        p.add([tuple(v - n) for v in q], [[3, 2, 1, 0]], [(0, 0)] * 4, 'Dark')
    for s in (-side, side):
        quad((s, -6, end), (s, eaves, end), (s, eaves, west), (s, -6, west))
    for a, b in ((-side, -wall), (wall, side)):
        quad((a, eaves, end), (b, eaves, end), (b, eaves, west), (a, eaves, west))
    for s in (-wall, wall):
        quad((s, eaves, end), (s, top, end), (s, top, west), (s, eaves, west))
    for z in (end, west):
        quad((-side, -6, z), (side, -6, z), (side, eaves, z), (-side, eaves, z))
        quad((-wall, eaves, z), (wall, eaves, z), (wall, top, z), (-wall, top, z))
    quad((-side, -6, end), (side, -6, end), (side, -6, west), (-side, -6, west))
    # The top, with a ring of faces around the hole. The broken vault below gives the light its edge.
    x, z, r = hole
    low, high = z - 3.4, z + 3.4
    quad((-wall, top, end), (wall, top, end), (wall, top, low), (-wall, top, low))
    quad((-wall, top, high), (wall, top, high), (wall, top, west), (-wall, top, west))
    quad((-wall, top, low), (x - 3.4, top, low), (x - 3.4, top, high), (-wall, top, high))
    quad((x + 3.4, top, low), (wall, top, low), (wall, top, high), (x + 3.4, top, high))
    n = 32
    for k in range(n):
        q = []
        for a in (tau * k / n, tau * (k + 1) / n):
            c, s = cos(a), sin(a)
            far = 3.7 / max(abs(c), abs(s))
            q.append(((x + r * c, top, z + r * s), (x + far * c, top, z + far * s)))
        quad(q[0][0], q[0][1], q[1][1], q[1][0], reach=0)
    # Boards of the old roof still cross the hole. They cut the sun into one broad beam and narrow ones, and point down the nave so that they stay separate from there.
    for k, (dx, turn, start, end, wide) in enumerate(((-1.62, .12, -3.0, 3.0, .52), (.56, .06, -3.1, 3.1, .74), (1.52, .11, -3.1, 2.2, .46))):
        p.box((x + dx, top - .12, z + (start + end) / 2), (wide, .10, end - start), 'Dark', .02, turn=turn, wear=.05, seed=k)
    p.box((x, top + .10, z - 1.1), (6.2, .20, .24), 'Dark', .02, turn=.06)
    return p.finish('hull', 30, weld=0, occlusion=0)


def screen():
    """One bay of the choir screen, 1.16 m wide, its foot at Y = 0."""
    p = Part()
    w = .58
    p.box((0, .24, 0), (1.16, .48, .30), STONE, .02)
    p.box((0, .52, 0), (1.18, .10, .38), STONE, .03, 2)
    p.box((0, .28, .16), (.80, .26, .03), STONE, .012)
    light = [(-.44, .72)] + [(x, 1.72 + y) for x, y in cusped(.44, .3)] + [(.44, .72)]
    p.plate([(-w, .56), (w, .56), (w, 2.55), (-w, 2.55)], [light] + [foil(.10, 3, .4, 5, pi / 2, s * .44, 2.40) for s in (-1, 1)], .12, STONE, lambda x, y, z: (x, y, z), bevel=.028, segments=2)
    # Inner bars.
    for x in (0,):
        p.lathe([(.03, .70), (.024, .76), (.02, .8), (.02, 1.66), (.034, 1.70), (.024, 1.74), (.04, 1.82)], STONE, 8, (x, 0, 0))
    p.plate([(-.44, 1.74), (.44, 1.74), (.44, 1.86)] + [(x, 1.86 + y) for x, y in arch(.42, .2, n=6)][::-1] + [(-.44, 1.86)],
            [foil(.15, 4, .36, 5, pi / 4, 0, 2.06)] + [[(c - .17, 1.76)] + [(c + x, 1.78 + y) for x, y in cusped(.17, .1)] + [(c + .17, 1.76)] for c in (-.21, .21)], .06, STONE, lambda x, y, z: (x, y, z), bevel=.014)
    # Gable with crockets and a flower on top, pinnacles at the sides.
    for s in (-1, 1):
        path = [(s * .54, 2.20, .07), (s * .30, 2.72, .07), (s * .09, 3.18, .07), (0, 3.42, .07)]
        p.sweep([(-.05, -.02), (-.035, .035), (.035, .035), (.05, -.02)], path, STONE, up=(s, .45, 0), open_profile=False, flip=s > 0)
        for k in range(5):
            t = (k + .7) / 5.4
            q = Vector(path[0]).lerp(Vector(path[3]), t)
            crocket(p, q + Vector((s * .045, .03, 0)), (s * .8, .6, 0), .055)
        pinnacle(p, (s * .58, 1.2, .10), .055, 2.0)
    finial(p, (0, 3.40, .07), .085)
    p.box((0, 2.60, 0), (1.18, .08, .22), STONE, .025, 2)
    # A row of small leaves on the beam.
    for k in range(9):
        crocket(p, Vector(((k - 4) * .125, 2.65, .08)), (0, 1, .2), .045)
    return p.finish('screen', 38, occlusion=.3)


def crocket(p, at, way, r):
    way = Vector(way).normalized()
    side = way.cross(Vector((0, 0, 1)))
    if side.length < .1:
        side = Vector((1, 0, 0))
    side.normalize()
    front = side.cross(way)
    rows = []
    for i in range(4):
        s = i / 3
        rr = r * (.45 + .75 * sin(pi * min(1, .12 + s * .8)))
        c = at + way * (r * 1.7 * s) + side * (r * .55 * s * s)
        rows.append([tuple(c + side * (rr * .5 * cos(-tau * j / 5)) + front * (rr * .62 * sin(-tau * j / 5))) for j in range(5)])
    rows.append([tuple(at + way * (r * 1.75) + side * (r * .9))] * 5)
    p.loft(rows, STONE)


def finial(p, at, r):
    x, y, z = at
    p.lathe([(r * .35, 0), (r * .3, r * .6), (r * .6, r * .75), (r * .3, r * .95), (r * .26, r * 1.6), (r * .5, r * 2.6), (.001, r * 3.4)], STONE, 8, at)
    for k in range(4):
        a = tau * k / 4
        crocket(p, Vector((x + r * .25 * cos(a), y + r * 1.5, z + r * .25 * sin(a))), (cos(a), .7, sin(a)), r * .62)


def pinnacle(p, at, r, high):
    """A slim square tower with a pointed roof."""
    x, y, z = at
    square = lambda s, h: [(x + s * a, y + h, z + s * b) for a, b in ((1, 1), (1, -1), (-1, -1), (-1, 1))]
    body = high * .62
    p.loft([square(r * 1.25, 0), square(r * 1.25, r), square(r, r * 1.4), square(r, body), square(r * 1.4, body + r * .4), square(r * 1.4, body + r * .8), square(r * .95, body + r), square(r * .12, high)], STONE, flip=False)
    for k in range(3):
        t = (k + .8) / 4
        for a, b in ((1, 1), (1, -1), (-1, -1), (-1, 1)):
            s = mix(r * .95, r * .12, t)
            crocket(p, Vector((x + s * a, y + mix(body + r, high, t), z + s * b)), (a, .5, b), r * .42)
    finial(p, (x, y + high - r * .2, z), r * .62)


def altar():
    p = Part()
    p.box((0, .09, 0), (2.9, .18, 1.35), STONE, .03, 2)
    p.box((0, .52, 0), (2.3, .74, .86), STONE, .015)
    p.box((0, .95, 0), (2.62, .14, 1.10), STONE, .035, 3)
    holes = [[(c - .15, .26)] + [(c + x, .62 + y) for x, y in cusped(.15, .1)] + [(c + .15, .26)] for c in (np.arange(6) - 2.5) * .38]
    p.plate([(-1.16, .19), (1.16, .19), (1.16, .87), (-1.16, .87)], holes, .07, STONE, lambda x, y, z: (x, y, z + .46), bevel=.015, back=False)
    return p.finish('altar', 38, occlusion=.3)


def niche():
    """Corbel and canopy for a statue. The figure stands at the origin and looks to +Z, the pier is behind it."""
    p = Part()
    # Corbel: a half bowl of leaves.
    bowl = [(.05, -.52), (.09, -.50), (.10, -.44), (.08, -.40), (.12, -.34), (.20, -.22), (.27, -.12), (.30, -.10), (.31, -.03), (.29, 0)]
    p.lathe(bowl, STONE, 24, (0, 0, 0))
    p.lathe([(.29, 0), (.001, 0)], STONE, 24, (0, 0, 0))
    for k in range(9):
        a = mix(-.25, pi + .25, k / 8)
        q = Part()
        leaf(q, 0, -.36, .20, .075, .115, .16, 200 + k)
        p.merge(q, lambda v: (v[0] * cos(a) - v[2] * sin(a), v[1], v[0] * sin(a) + v[2] * cos(a)))
    # Two slim shafts and a back plate.
    for s in (-1, 1):
        p.lathe([(.05, 0), (.055, .06), (.036, .10), (.03, .13), (.03, 1.86), (.045, 1.89), (.034, 1.92), (.055, 2.02), (.06, 2.06)], STONE, 10, (s * .30, 0, .02))
    p.plate([(-.32, 0), (.32, 0), (.32, 2.1), (-.32, 2.1)], [], .05, STONE, lambda x, y, z: (x, y, z - .15), bevel=.01, back=False)
    # Canopy: three gabled arches round a small tower.
    for a in (-pi / 3, 0, pi / 3):
        q = Part()
        w = .185
        arch_ = [(-w + .03, 2.02)] + [(x, 2.10 + y) for x, y in cusped(w - .03, .1)] + [(w - .03, 2.02)]
        q.plate([(-w, 2.02), (-w + .03, 2.02)] + arch_[1:-1] + [(w - .03, 2.02), (w, 2.02), (w, 2.36), (0, 2.78), (-w, 2.36)], [foil(.05, 3, .4, 4, pi / 2, 0, 2.48)], .045, STONE, lambda x, y, z: (x, y, z), bevel=.011)
        for s in (-1, 1):
            for k in range(3):
                t = (k + .6) / 3.3
                crocket(q, Vector((s * mix(w, 0, t), mix(2.36, 2.78, t), 0)), (s * .7, .7, 0), .032)
            pinnacle(q, (s * w, 1.98, 0), .024, .78)
        finial(q, (0, 2.76, 0), .042)
        p.merge(q, lambda v: (v[0] * cos(a) + (v[2] + .30) * sin(a), v[1], -v[0] * sin(a) + (v[2] + .30) * cos(a)))
    p.lathe([(.27, 2.30), (.20, 2.42), (.17, 2.5), (.17, 2.62), (.19, 2.64), (.12, 2.72), (.02, 3.12)], STONE, 8, (0, 0, .02), start=pi / 8)
    p.lathe([(.001, 2.16), (.20, 2.20), (.30, 2.30)], STONE, 16, (0, 0, 0))
    finial(p, (0, 3.08, .02), .06)
    return p.finish('niche', 50, occlusion=.25)


def fragment():
    """Part of a fallen window: half an arch with its tracery, lying against the pier."""
    p = Part()
    half, offset = 1.9, 1.1
    whole = [(x, 1.6 + y) for x, y in arch(half, offset, n=14)]
    outer = [(-half, 0)] + whole[:19]
    path = [(x, y, 0) for x, y in outer]
    def out(i):
        x, y = outer[i]
        return (-1, 0, 0) if y <= 1.6 else (x + (offset if x > 0 else -offset), y - 1.6, 0)
    p.sweep([(-.16, .10), (-.16, .02), (-.11, -.03), (-.07, -.05), (-.04, -.12), (.04, -.12), (.07, -.05), (.11, -.03), (.16, .02), (.16, .10), (.10, .16), (-.10, .16)],
            path, STONE, up=out, open_profile=False, caps=True, flip=True)
    holes = [foil(.42, 4, .34, 7, pi / 4, -.15, 2.62)] + [[(c - .40, .2)] + [(c + x, 1.35 + y) for x, y in cusped(.40, .3)] + [(c + .40, .2)] for c in (-1.33, -.36)]
    broken = [(-1.84, .0), (-.2, .0), (.02, .35), (.10, .9), (.04, 1.4), (.22, 1.75), (.42, 2.1), (.66, 2.35), (.86, 2.72)]
    edge = [(x * .97, y) for x, y in whole[:19]]
    p.plate(broken + [q for q in reversed(edge) if q[1] > 1.62], holes, .15, STONE, lambda x, y, z: (x, y, z), bevel=.035, segments=2)
    return p.finish('fragment', 38, occlusion=.4)


def pedestal():
    """A broken pillar foot that stands in the water."""
    p = Part()
    p.loft([[(octagon(-tau * j / 32, r) * cos(-tau * j / 32), y, octagon(-tau * j / 32, r) * sin(-tau * j / 32)) for j in range(32)]
            for y, r in ((FLOOR, .62), (.10, .62), (.15, .57), (.18, .50), (.24, .52), (.28, .47), (.32, .40), (.82, .39), (.86, .43), (.90, .44), (.95, .52), (1.0, .56), (1.1, .56), (1.13, .53))], STONE)
    top = [(octagon(-tau * j / 32, .53) * cos(-tau * j / 32), 1.13 + .05 * noise(4, j * .6), octagon(-tau * j / 32, .53) * sin(-tau * j / 32)) for j in range(32)]
    p.loft([[(x, 1.13, z) for x, _, z in top], [(x * .8, 1.13 + .04 * noise(6, j * .9), z * .8) for j, (x, _, z) in enumerate(top)], [(x * .3, 1.12, z * .3) for x, _, z in top], [(0, 1.13, 0)] * 32], STONE)
    return p.finish('pedestal', 38, occlusion=.3)


def rocks():
    """Seven fallen stones, some cut, some broken."""
    from mathutils import noise as mn
    out = []
    for k, (size, cut) in enumerate((((.62, .40, .46), .75), ((.85, .34, .42), .85), ((.46, .38, .40), .5), ((.34, .22, .30), .4), ((.95, .55, .60), .7), ((.24, .16, .20), .3), ((.55, .20, .50), .8))):
        p = Part()
        n = 9
        rnd = random.Random(k)
        planes = [(Vector((rnd.gauss(0, 1), rnd.gauss(0, 1), rnd.gauss(0, 1))).normalized(), rnd.uniform(.72, .95)) for _ in range(7)]
        # A cube pushed towards a rounder shape, chipped by planes and roughened.
        for axis in range(3):
            for sign in (-1, 1):
                rows, table = [], []
                for i in range(n + 1):
                    row, line = [], []
                    for j in range(n + 1):
                        a, b = 2 * i / n - 1, 2 * j / n - 1
                        q = [0, 0, 0]
                        q[axis], q[(axis + 1) % 3], q[(axis + 2) % 3] = sign, a, b
                        v = Vector(q)
                        v = v.lerp(v.normalized() * 1.18, 1 - cut)
                        for way, far in planes:
                            d = v.dot(way) - far * (1.25 if cut > .6 else 1.02)
                            if d > 0:
                                v -= way * d
                        v += v.normalized() * (.05 * mn.noise(v * 2.3 + Vector((k * 7, 0, 0))) + .02 * mn.noise(v * 7))
                        w = (v.x * size[0] / 2, v.y * size[1] / 2, v.z * size[2] / 2)
                        row.append(w)
                        line.append((w[(axis + 1) % 3] + k, w[(axis + 2) % 3] + axis))
                    rows.append(row)
                    table.append(line)
                p.grid(rows, table, STONE, flip=sign > 0)
        out.append(p.finish(f'rock{k}', 32, weld=2e-3, occlusion=0))
    return out


def all_pieces():
    make_materials()
    pier(), shaft(), bay()
    vault('vault', *NAVE_VAULT, 0.)
    # The fallen place lies at x 1.37, z 10.38 of the church. The bay before it runs from z 8 to 16.
    vault('broken', *NAVE_VAULT, 0., hole=(1.37, -1.62, 2.35))
    vault('side', *AISLE_VAULT, 9.)
    aisle(), rose(), flank(), west(), steps(), floor(), screen(), altar(), niche(), fragment(), pedestal(), rocks(), water()
    hull()
