# SPDX-License-Identifier: MIT
"""Furniture, figures and plants of The Drowned Choir."""
from kit import *
from church import cluster, octagon, FLOOR, WALL_IN, STONE

BRASS, WOOD, IRON, WAX, LEAF, FERN, FLAME, PANE, FEATHER = 'Brass', 'Wood', 'Iron', 'Wax', 'Leaf', 'Fern', 'Flame', 'Pane', 'Feather'


def make_materials():
    material(BRASS, maps='gilt', size=1.)
    material(WOOD, maps='wood', size=1.2)
    material(IRON, (.055, .050, .045), .55, .85)
    material(WAX, (.78, .70, .54), .55)
    material(LEAF, maps='leaves', rough=.45, double=True)
    material(FERN, (.10, .22, .045), .55, double=True)
    material(FLAME, (1, .45, .12), 1., glow=(9., 3.6, .8))
    material(PANE, (1, .62, .25), .35, glow=(3.2, 1.25, .24))
    material('Stream', (.6, .7, .7), .15)
    material('Dust', (.8, .8, .8), 1.)
    material('Sky', (.5, .5, .5), 1., double=True)
    material(FEATHER, (.62, .60, .56), .8, double=True)


# ---- Lanterns ------------------------------------------------------------------------------------

def lantern():
    """Hangs from Y = 0 and is about 1.15 m high. The flame sits at Y = -.74."""
    p = Part()
    six = lambda r, y: [(octagon6(-tau * j / 12, r) * cos(-tau * j / 12), y, octagon6(-tau * j / 12, r) * sin(-tau * j / 12)) for j in range(12)]
    # Neck, roof in three steps, glass house, bowl and drop.
    p.lathe([(.012, -.06), (.03, -.065), (.034, -.09), (.018, -.12), (.022, -.16), (.05, -.18), (.055, -.20), (.03, -.225), (.028, -.27), (.05, -.29), (.07, -.31), (.052, -.33)][::-1], BRASS, 14)
    p.loft([six(r, y) for r, y in ((.05, -.32), (.10, -.36), (.135, -.40), (.145, -.42), (.145, -.44), (.17, -.45), (.215, -.52), (.235, -.555), (.25, -.56), (.25, -.585), (.22, -.59), (.19, -.592))][::-1], BRASS)
    p.loft([six(.170, y) for y in (-.86, -.59)], PANE)
    for k in range(6):
        a = tau * (k + .5) / 6
        x, z = .205 * cos(a), .205 * sin(a)
        p.lathe([(.02, -.885), (.022, -.86), (.012, -.84), (.011, -.74), (.016, -.72), (.011, -.70), (.012, -.62), (.022, -.60), (.02, -.585)], BRASS, 6, (x, 0, z))
        # Scrolls: outside, below the roof and beside the bowl.
        for y, s, r in ((-.56, 1, .05), (-.90, -1, .055)):
            path = []
            for i in range(11):
                q = i / 10
                b = q * 4.4 - .6
                rr = r * (1 - .62 * q)
                out = .235 + r * .8 + rr * cos(b)
                path.append((out * cos(a), y + s * (r * .6 + rr * sin(b)), out * sin(a)))
            p.tube(path, lambda t: .0105 * (1 - .4 * t), BRASS, 5)
        # A pointed arch of wire in front of each pane.
        b = tau * k / 6
        side = (-sin(b), cos(b))
        arc = [(.188 * cos(b) + side[0] * x, -.72 + y, .188 * sin(b) + side[1] * x) for x, y in arch(.088, .05, n=5)]
        p.tube([(.188 * cos(b) - side[0] * .088, -.86, .188 * sin(b) - side[1] * .088)] + arc + [(.188 * cos(b) + side[0] * .088, -.86, .188 * sin(b) + side[1] * .088)], .007, BRASS, 4)
    p.loft([six(r, y) for r, y in ((.10, -1.0), (.15, -.965), (.20, -.93), (.25, -.915), (.262, -.90), (.25, -.885), (.17, -.88))], BRASS)
    p.lathe([(.001, -1.17), (.018, -1.155), (.022, -1.135), (.010, -1.115), (.012, -1.10), (.045, -1.075), (.055, -1.05), (.035, -1.03), (.05, -1.02), (.105, -.998)], BRASS, 14)
    p.tube([(.03 * cos(a), -.035 + .03 * sin(a), 0) for a in np.linspace(0, tau, 13)[:-1]], .008, BRASS, 5, closed=True)
    return p.finish('lantern', 40, occlusion=.12)


def octagon6(a, r):
    step = pi / 3
    return r / cos((a + step / 2) % step - step / 2)


def chain():
    """One metre of chain below Y = 0, long links with a knot between them."""
    p = Part()
    n = 5
    pitch = 1 / n
    for k in range(n):
        y = -pitch * (k + .5)
        turn = k % 2 * pi / 2
        loop = []
        for j in range(10):
            a = tau * j / 10
            x, h = .021 * cos(a), .072 * sin(a) + (.0 if abs(sin(a)) < .1 else .014 * (1 if sin(a) > 0 else -1))
            loop.append((x * cos(turn), y + h, x * sin(turn)))
        p.tube(loop, .0075, BRASS, 4, closed=True)
        p.lathe([(.006, -.026), (.017, -.014), (.017, .014), (.006, .026)], BRASS, 6, (0, -pitch * k, 0))
    return p.finish('chain', 60, occlusion=0)


def flame():
    p = Part()
    p.lathe([(.001, 0), (.010, .008), (.014, .022), (.011, .042), (.005, .062), (.001, .078)], FLAME, 6)
    return p.finish('flame', 80, occlusion=0)


def candles():
    """Eleven candles of different height that have burnt together, about .7 m wide."""
    p = Part()
    rnd = random.Random(4)
    for k in range(11):
        r = .019 + .010 * rnd.random()
        candle(p, ((k - 5) * .064 + rnd.uniform(-.01, .01), 0, rnd.uniform(-.05, .05)), r, CANDLES[k], rnd)
    return p.finish('candles', 50, occlusion=.1)


CANDLES = [.13, .20, .10, .26, .17, .31, .22, .12, .24, .15, .09]


def candle(p, at, r, h, rnd):
    x, y, z = at
    drips = [rnd.uniform(.9, 1.15) for _ in range(9)]
    loops = []
    for s, w in ((0, 1.55), (.02, 1.25), (.12, 1.08), (.6, 1.), (.93, 1.02), (1, .95), (.985, .55), (.965, .15)):
        loops.append([(x + r * w * (drips[j] if .1 < s < .95 else 1) * cos(-tau * j / 9), y + h * s, z + r * w * (drips[j] if .1 < s < .95 else 1) * sin(-tau * j / 9)) for j in range(9)])
    p.loft(loops, WAX)
    p.tube([(x, y + h * .96, z), (x + .002, y + h + .012, z)], .0022, IRON, 4)


def candelabrum():
    """Wrought iron stand, 1.9 m high, for five candles. Its foot is at Y = 0."""
    p = Part()
    rnd = random.Random(9)
    p.lathe([(.022, .06), (.03, .10), (.018, .14), (.016, .52), (.034, .55), (.036, .59), (.017, .63), (.015, 1.10), (.03, 1.13), (.032, 1.17), (.016, 1.21), (.014, 1.52), (.03, 1.56), (.012, 1.60)], IRON, 8)
    for k in range(3):
        a = tau * k / 3 + .3
        path = [(q * cos(a), y, q * sin(a)) for q, y in ((.01, .16), (.10, .15), (.20, .08), (.27, .02), (.31, .03), (.32, .07), (.29, .085))]
        p.tube(path, .014, IRON, 6)
    spots = [(0, 1.66, 0)]
    for k in range(4):
        a = tau * k / 4 + .2
        path = []
        for i in range(12):
            s = i / 11
            r = .015 + .33 * smooth(0, 1, s)
            path.append((r * cos(a), 1.30 - .13 * sin(pi * min(1, s * 1.3)) + .27 * s ** 3, r * sin(a)))
        p.tube(path, .010, IRON, 5)
        curl = [((.17 + .055 * (1 - .6 * q) * cos(q * 5)) * cos(a), 1.26 + .055 * (1 - .6 * q) * sin(q * 5), (.17 + .055 * (1 - .6 * q) * cos(q * 5)) * sin(a)) for q in np.linspace(0, 1, 10)]
        p.tube(curl, .007, IRON, 4)
        spots.append((.345 * cos(a), 1.44, .345 * sin(a)))
    for x, y, z in spots:
        p.lathe([(.008, -.03), (.02, -.02), (.055, .0), (.062, .012), (.058, .014), (.022, .006), (.022, .03), (.001, .03)], IRON, 12, (x, y, z))
        candle(p, (x, y + .02, z), .02, rnd.uniform(.12, .24), rnd)
    return p.finish('candelabrum', 45, occlusion=.15)


# ---- Benches --------------------------------------------------------------------------------------

def pew(name, wide, broken=False):
    """A carved bench along X with its floor at Y = 0. Looks to -Z."""
    p = Part()
    rnd = random.Random(wide)
    half = wide / 2
    for s in (-1, 1):
        if broken and s > 0:
            continue
        # Side with a rounded top and a sunk quatrefoil.
        shape = [(-.30, 0), (.26, 0), (.26, .10), (.22, .14), (.22, .48), (.25, .56), (.24, .66), (.17, .72), (.10, .74), (.07, .80), (.07, 1.18), (.09, 1.22), (.07, 1.30), (0, 1.36), (-.08, 1.36), (-.15, 1.30), (-.17, 1.22), (-.15, 1.18), (-.15, .5), (-.22, .14), (-.30, .10)]
        p.plate(shape, [foil(.055, 4, .36, 4, pi / 4, -.04, 1.26), foil(.11, 4, .36, 5, pi / 4, .02, .36)], .075, WOOD, lambda x, y, z: (s * half + z, y, -x), bevel=.012)
        p.plate([(-.13, .28), (.17, .28), (.17, .44), (-.13, .44)][::1], [], .02, WOOD, lambda x, y, z: (s * half + z, y, -x), bevel=.004)
    end = half - (.45 if broken else 0)
    slope = .13
    p.box(((end - half) / 2, .46, -.05), (half + end, .045, .42), WOOD, .01, 2, seed=3)
    # Back with a row of cusped arches and a rail.
    from church import cusped
    count = int(wide / .42)
    step = (half + end - .06) / count
    holes = [[(c - step * .40, .58)] + [(c + x, .80 + y) for x, y in cusped(step * .40, .08)] + [(c + step * .40, .58)] for c in (-half + .03 + step * (k + .5) for k in range(count))]
    ragged = [(end, .52), (end, 1.04)] if not broken else [(end - .1, .52), (end + .02, .64), (end - .08, .8), (end + .05, .9), (end - .02, 1.04)]
    p.plate([(-half, .52)] + ragged + [(-half, 1.04)], holes, .03, WOOD, lambda x, y, z: (x, y, z + .165), bevel=.008)
    p.box(((end - half) / 2, .78, .140), (half + end, .5, .012), WOOD, .002, seed=8)
    p.box(((end - half) / 2, 1.075, .13), (half + end, .06, .085), WOOD, .02, 2, seed=5)
    p.box(((end - half) / 2, .22, .10), (half + end, .34, .03), WOOD, .006, seed=6)
    for v in range(len(p.v)):  # Wood that has lain in water for long is not straight any more.
        x, y, z = p.v[v]
        p.v[v] = (x, y + .015 * sin(x * 1.1 + wide) * y, z + .02 * sin(x * .9) * y)
    return p.finish(name, 40, occlusion=.3)


# ---- Figures --------------------------------------------------------------------------------------

def soft(a, b, k):
    h = np.clip(.5 + .5 * (b - a) / k, 0, 1)
    return b * (1 - h) + a * h - k * h * (1 - h)


def capsule(P, a, b, ra, rb):
    a, b = np.float32(a), np.float32(b)
    d = b - a
    t = np.clip(((P - a) @ d) / (d @ d), 0, 1)
    return np.linalg.norm(P - a - t[..., None] * d, axis=-1) - (ra + (rb - ra) * t)


def ball_(P, c, r):
    q = (P - np.float32(c)) / np.float32(r)
    k = np.linalg.norm(q, axis=-1)
    return (k - 1) * min(r)


def statue(kind):
    """A robed figure of 1.8 m that looks to +Z, from a field of distances."""
    import openvdb
    cell = .0095
    low, high = np.float32([-.44, -.04, -.36]), np.float32([.44, 1.98, .48])
    n = np.ceil((high - low) / cell).astype(int)
    axes = [low[i] + cell * np.arange(n[i], dtype=np.float32) for i in range(3)]
    X, Y, Z = np.meshgrid(*axes, indexing='ij')
    P = np.stack([X, Y, Z], -1)
    side = -1 if kind == 1 else 1
    # The body leans on one leg.
    levels = np.float32([0, .10, .45, .80, .98, 1.14, 1.30, 1.42, 1.50, 1.56])
    rx = np.interp(Y, levels, [.27, .26, .225, .205, .195, .165, .185, .200, .150, .06])
    rz = np.interp(Y, levels, [.225, .215, .18, .165, .155, .13, .135, .125, .095, .055])
    cx = side * np.interp(Y, [0, .5, .95, 1.3, 1.6], [-.02, .0, .035, .005, -.01])
    cz = np.interp(Y, [0, .5, .95, 1.3, 1.6], [.02, .035, .015, 0, .015])
    x, z = X - cx, Z - cz
    a = np.arctan2(x / rx, z / rz)  # Zero in front.
    r = np.sqrt((x / rx) ** 2 + (z / rz) ** 2)
    size = np.minimum(rx, rz) * 1.08
    # Folds of the long robe: narrow valleys, round ridges, deeper towards the hem.
    def pleat(phase, count, sharp):
        w = np.abs(np.sin(count / 2 * a + phase))
        return w ** sharp
    depth = np.interp(Y, [0, .25, .8, 1.12, 1.3, 1.5], [.052, .046, .030, .016, .010, .004])
    wander = .5 * np.sin(Y * 3.1 + kind) + .25 * np.sin(Y * 6.3 + 2 * a)
    robe = (r - 1) * size + depth * (1 - pleat(wander, 13, .75))
    robe = np.maximum(robe, Y - 1.54)
    # A bent knee presses through the cloth.
    robe = soft(robe, capsule(P, (side * -.085, .95, .05), (side * -.10, .52, .155), .085, .072), .07)
    robe = soft(robe, capsule(P, (side * -.10, .52, .155), (side * -.11, .05, .085), .070, .07), .06)
    # Feet.
    for s in (-1, 1):
        robe = np.minimum(robe, ball_(P, (s * .09, .02, .20 if s == -side else .17), (.048, .045, .115)))
    # A cloak hangs from the shoulders and is thrown across the body.
    open_ = np.interp(Y, [.1, .7, 1.05, 1.25, 1.45], [1.15, .95, .70, .42, .12])
    across = side * a + np.interp(Y, [.2, .9, 1.4], [.25, 0., -.10])
    folds = np.sin(9 * a + 5.5 * Y * side + .8 * np.sin(2.3 * Y + kind)) ** 2
    slant = np.sin(17 * (Y * .9 + .19 * side * a) + 1.4 * np.sin(2 * a)) ** 2
    front = np.exp(-(a / 1.2) ** 2) * np.interp(Y, [.55, .75, 1.1, 1.25], [0, 1, 1, 0])
    hem = np.interp(np.cos(a), [-1, 1], [.10, .52]) + .035 * np.sin(5 * a)
    cloak = (r - 1) * size - .030 + np.interp(Y, [0, .6, 1.3, 1.5], [.036, .030, .014, .006]) * (1 - folds ** .8) * (1 - front) + .024 * front * (1 - slant ** .8)
    cloak = np.maximum(cloak, -(np.abs(across) - open_ * np.where(Y < .55, 1, .62)) * -.16 if False else (open_ * .62 - np.abs(across)) * .17 * np.where(front > .5, 0, 1) - .2 * (front > .5))
    cloak = np.maximum(cloak, hem - Y)
    cloak = np.maximum(cloak, Y - 1.50)
    body = np.minimum(robe, cloak)
    # Shoulders, neck and arms with wide sleeves.
    body = soft(body, capsule(P, (-.155, 1.445, -.005), (.155, 1.445, -.005), .062, .062), .05)
    body = soft(body, capsule(P, (0, 1.48, 0), (0, 1.60, .02), .052, .046), .03)
    hands = {0: ((-.075, 1.13, .245), (.085, 1.15, .25)), 1: ((.0, 1.22, .215), (-.02, 1.19, .235)), 2: ((-.235, 1.10, .265), (.07, 1.24, .22))}[kind]
    for s, hand in zip((-1, 1), hands):
        shoulder = (s * .185, 1.43, 0)
        elbow = (s * .262, 1.135, .035)
        near = tuple(np.float32(elbow) * .16 + np.float32(hand) * .84)
        arm = capsule(P, shoulder, elbow, .066, .062)
        arm += .006 * np.sin(Y * 62 + X * 30) * np.clip((Y - 1.12) * 8, 0, 1)
        fore = capsule(P, elbow, near, .060, .064) + .005 * np.sin((X * s + Z * .7) * 75)
        # The mouth of the sleeve falls in a long loop.
        drop = (near[0] + s * .035, near[1] - (.30 if kind != 1 else .22), near[2] - .05)
        cloth = capsule(P, near, drop, .058, .026) + .008 * np.sin(X * 85 + Y * 9)
        middle = tuple((np.float32(near) + np.float32(elbow)) / 2)
        cloth = soft(cloth, capsule(P, middle, (middle[0], middle[1] - .15, middle[2] - .02), .055, .035), .06)
        arm = soft(soft(arm, fore, .03), cloth, .035)
        # Hollow of the sleeve and the hand in it.
        tip = np.float32(hand) - np.float32(near)
        tip = tip / np.linalg.norm(tip)
        arm = np.maximum(arm, -capsule(P, tuple(np.float32(near) + tip * .035), tuple(np.float32(near) + tip * .09), .040, .046))
        body = soft(body, arm, .022)
        palm = ball_(P, hand, (.036, .030, .042))
        wrist = capsule(P, near, hand, .026, .022)
        body = np.minimum(body, soft(palm, wrist, .02))
        for f in range(4):
            root = np.float32(hand) + np.float32((-s * .004 + s * .0 + (f - 1.5) * .015, .004, .026))
            curl = np.float32((-s * .010, .030 if kind != 2 or s > 0 else .004, .032))
            body = np.minimum(body, capsule(P, root, root + curl, .0095, .008))
    # What they hold.
    if kind == 0:
        bowl = np.maximum(np.abs(np.linalg.norm(P - np.float32((.005, 1.245, .275)), axis=-1) - .092) - .009, Y - 1.255)
        body = np.minimum(body, bowl)
        body = np.minimum(body, ball_(P, (.005, 1.215, .275), (.082, .030, .082)))
    elif kind == 1:
        q = P - np.float32((-.005, 1.255, .245))
        c, s = cos(.45), sin(.45)
        y_, z_ = q[..., 1] * c - q[..., 2] * s, q[..., 1] * s + q[..., 2] * c
        book = np.maximum(np.maximum(np.abs(q[..., 0]) - .085, np.abs(y_) - .115), np.abs(z_) - .024)
        body = np.minimum(body, book)
    else:
        staff = capsule(P, (-.245, .02, .285), (-.225, 1.62, .235), .014, .013)
        ring = np.sqrt((np.sqrt((X + .223) ** 2 + (Y - 1.72) ** 2) - .072) ** 2 + (Z - .232) ** 2) - .013
        body = np.minimum(np.minimum(body, staff), ring)
        body = np.minimum(body, ball_(P, (-.223, 1.72, .232), (.028, .028, .028)))
    # Head: skull, jaw, nose, brows, eyes, mouth and hair or a hood.
    turn, nod = {0: (.12, .22), 1: (-.05, .34), 2: (.30, .08)}[kind]
    q = P - np.float32((0, 1.665, .03))
    c, s = cos(turn), sin(turn)
    hx, hz = q[..., 0] * c - q[..., 2] * s, q[..., 0] * s + q[..., 2] * c
    c, s = cos(nod), sin(nod)
    hy, hz = q[..., 1] * c + hz * s, -q[..., 1] * s + hz * c
    H = np.stack([hx, hy, hz], -1)
    head = ball_(H, (0, .03, -.012), (.074, .092, .092))
    head = soft(head, ball_(H, (0, -.045, .022), (.052, .066, .058)), .035)
    head = soft(head, ball_(H, (0, -.092, .050), (.020, .016, .018)), .02)
    head = soft(head, capsule(H, (0, .022, .080), (0, -.022, .100), .009, .0125), .012)
    for e in (-1, 1):
        head = -soft(-head, ball_(H, (e * .030, .014, .090), (.017, .012, .013)), .010)
        head = soft(head, ball_(H, (e * .029, .010, .073), (.0135, .0095, .0125)), .004)
        head = soft(head, capsule(H, (e * .012, .034, .083), (e * .046, .031, .064), .0065, .005), .010)
        head = soft(head, ball_(H, (e * .040, -.026, .055), (.018, .020, .018)), .02)
    head = soft(head, capsule(H, (-.017, -.050, .080), (.017, -.050, .080), .0062, .0062), .006)
    head = soft(head, capsule(H, (-.013, -.062, .079), (.013, -.062, .079), .0065, .0065), .006)
    if kind == 2:  # Long hair, parted in the middle.
        hair = ball_(H, (0, .042, -.022), (.088, .098, .098))
        for e in (-1, 1):
            hair = soft(hair, capsule(H, (e * .070, .03, .0), (e * .085, -.16, .0), .038, .040), .04)
            hair = soft(hair, capsule(H, (0, .0, -.06), (e * .05, -.22, -.06), .055, .045), .04)
        hair += .0045 * np.sin(H[..., 0] * 150 + 40 * hy) * np.clip(1 - hy * 6, 0, 1)
        hair = np.maximum(hair, -ball_(H, (0, -.02, .10), (.062, .105, .085)))
        head = np.minimum(head, hair)
    else:  # A veil or hood that falls on the shoulders.
        hood = ball_(H, (0, .035, -.018), (.100, .112, .112))
        hood = soft(hood, capsule(H, (0, -.02, -.045), (0, -.20, -.05), .095, .13), .06)
        for e in (-1, 1):
            hood = soft(hood, capsule(H, (e * .075, -.02, .0), (e * .10, -.20, .035), .036, .048), .03)
        hood += .0055 * np.sin(np.arctan2(hx, -hz) * 11 + hy * 14)
        hood = np.maximum(hood, -soft(ball_(H, (0, -.01, .10), (.068, .100, .10)), ball_(H, (0, -.16, .12), (.055, .10, .09)), .03))
        head = np.minimum(head, hood)
    body = soft(body, head, .012)
    body = np.minimum(body, np.maximum(np.maximum(np.abs(X) - .29, np.abs(Z) - .25), np.abs(Y + .005) - .03))
    # Wear.
    from mathutils import noise as mn
    grid = openvdb.FloatGrid(.1)
    grid.copyFromArray(np.float32(np.clip(body / cell, -4, 4)), tolerance=0)
    points, tri, quads = grid.convertToPolygons(isovalue=0., adaptivity=0.)
    points = points * cell + low
    mesh = bpy.data.meshes.new('raw')
    faces = [tuple(int(i) for i in q[::-1]) for q in quads] + [tuple(int(i) for i in t[::-1]) for t in tri]
    mesh.from_pydata([(p[0], -p[2], p[1]) for p in points.tolist()], [], faces)
    volume = sum(f.normal.dot(f.center) * f.area for f in mesh.polygons)
    if volume < 0:
        mesh.flip_normals()
    thing = bpy.data.objects.new('raw', mesh)
    bpy.context.scene.collection.objects.link(thing)
    m = thing.modifiers.new('less', 'DECIMATE')
    m.ratio = min(1, 9000 / (2 * len(quads) + len(tri)))
    less = bpy.data.meshes.new_from_object(thing.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    bpy.data.objects.remove(thing)
    p = Part()
    p.moss = .5
    points = [(v.co.x, v.co.z, -v.co.y) for v in less.vertices]
    for f in less.polygons:
        ids = list(f.vertices)
        nx, ny, nz = abs(f.normal.x), abs(f.normal.z), abs(f.normal.y)
        k = 0 if nx > max(ny, nz) else 1 if ny > nz else 2
        pair = [(2, 1), (0, 2), (0, 1)][k]
        p.add([points[i] for i in ids], [list(range(len(ids)))], [(points[i][pair[0]] + kind, points[i][pair[1]]) for i in ids], STONE)
    return p.finish(f'statue{kind}', 70, weld=1e-5, occlusion=.18)


# ---- Plants --------------------------------------------------------------------------------------

LOBES = [(0, -.42), (.16, -.40), (.40, -.20), (.24, -.04), (.42, .16), (.15, .20), (0, .47)]


def ivy_leaf(p, at, normal, down, size, cell, rnd):
    """A leaf of ten triangles with the outline of the picture, folded along its middle."""
    normal = Vector(normal).normalized()
    down = Vector(down)
    down = (down - normal * down.dot(normal)).normalized()
    side = normal.cross(down)
    cu, cv = (cell % 3 + .5) / 3, 1 - (cell // 3 + .5) / 3
    fold, curl = rnd.uniform(.1, .5), rnd.uniform(-.1, .35)
    points, uvs = [], []
    for x, y in LOBES + [(-x, y) for x, y in LOBES[-2:0:-1]]:
        points.append(tuple(Vector(at) + (side * x + down * (y + .42) + normal * (abs(x) * fold - curl * (y + .4) ** 2)) * size))
        uvs.append((cu + x * .30, cv - y * .30))
    points.append(tuple(Vector(at) + (down * .42 + normal * -.02) * size))
    uvs.append((cu, cv))
    n = len(points) - 1
    p.add(points, [(n, (i + 1) % n, i) for i in range(n)], uvs, LEAF)


def ivy(name, seed, surface, roots, steps, climb, leaves, size=(.07, .13)):
    """Strands that wander over a surface. surface(u, v) gives a point and its normal."""
    p = Part()
    rnd = random.Random(seed)
    for u, v, way in roots:
        trail = []
        for i in range(steps):
            point, normal = surface(u, v)
            trail.append((Vector(point) + Vector(normal) * .012, Vector(normal)))
            way += rnd.gauss(0, .28)
            way = pi + (way - pi) * .90
            u += sin(way) * climb
            v += cos(way) * climb * (1 if rnd.random() > .02 else .2)
            if i > 6 and rnd.random() < .012:
                break
        if len(trail) < 3:
            continue
        p.tube([t[0] for t in trail], lambda s: .010 * (1 - .7 * s), WOOD, 4)
        for i, (at, normal) in enumerate(trail):
            for _ in range(leaves):
                if rnd.random() < .25:
                    continue
                jitter = Vector((rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-1, 1)))
                spot = at + jitter * .07 + normal * rnd.uniform(.02, .10)
                face = (normal + jitter * .55 + Vector((0, .35, 0))).normalized()
                ivy_leaf(p, spot, face, Vector((0, -1, 0)) + jitter * .7, rnd.uniform(*size) * (1 - .35 * i / steps), rnd.randrange(9), rnd)
    return p.finish(name, 80, weld=0, occlusion=.25, rays=12)


def pier_surface(a, y):
    r = cluster(a) + .01
    if y < .9:
        r = mix(octagon(a, 1.05), r, smooth(.2, .9, y))
    if y > 4.75:
        r += .32 * smooth(4.75, 5.3, y)
    return (r * cos(a), y, r * sin(a)), (cos(a), .0, sin(a))


def plants():
    rnd = random.Random(2)
    # On a pier, seen from -X and +Z in the middle of the piece.
    for k, (turn, count, start) in enumerate(((2.6, 7, 5.35), (1.2, 6, 4.9), (3.4, 9, 5.5))):
        roots = [(turn + rnd.uniform(-.5, .5), start + rnd.uniform(-.7, .1), pi + rnd.uniform(-.3, .3)) for _ in range(count)]
        def surface(u, v):
            return pier_surface(u, v)
        ivy(f'ivy{k}', 20 + k, lambda u, v: surface(turn + (u - turn) * 1.6, v), roots, 40 if k != 1 else 30, .085, 2, (.10, .17))
    # Hangs free from an edge along X at Y = 0, 1.6 m wide.
    def curtain(u, v):
        return (u, v, .05 + .05 * sin(u * 7) + .04 * sin(v * 3 + u * 4)), (.2 * sin(u * 9), 0, 1)
    for k, wide in enumerate((1.7, .9)):
        roots = [(rnd.uniform(-wide / 2, wide / 2), rnd.uniform(-.05, .05), pi + rnd.uniform(-.3, .3)) for _ in range(9 - 4 * k)]
        ivy(f'curtain{k}', 40 + k, curtain, roots, 24, .085, 2, (.09, .16))
    # Flat on a wall in X and Y, 3 m high.
    wall = lambda u, v: ((u, v, .02), (0, 0, 1))
    roots = [(rnd.uniform(-1.2, 1.2), rnd.uniform(-.4, 0.), rnd.uniform(-1.4, 1.4) + pi) for _ in range(7)]
    ivy('creeper', 50, wall, roots, 34, .085, 2, (.10, .17))
    for k in range(2):
        fern(f'fern{k}', k, 11 + 5 * k, .42 + .14 * k)


def fern(name, seed, count, long):
    p = Part()
    rnd = random.Random(seed + 70)
    for k in range(count):
        a = tau * k / count + rnd.uniform(-.25, .25)
        reach = long * rnd.uniform(.7, 1.1)
        lift = rnd.uniform(.5, 1.15)
        spine = []
        for i in range(13):
            s = i / 12
            out = reach * (s * .95)
            y = reach * (lift * s - (lift + .28) * s * s * .85)
            spine.append(Vector((out * cos(a), y, out * sin(a))))
        side = Vector((-sin(a), 0, cos(a)))
        for i in range(1, 12):
            at = spine[i]
            along = (spine[i + 1] - spine[i - 1]).normalized()
            s = i / 12
            w = reach * .27 * sin(pi * min(1, .22 + s * .82)) + .006
            b = w * .20
            for e in (-1, 1):
                tip = at + side * (e * w) + along * (w * .35) + Vector((0, -.25 * w, 0))
                p.add([at - along * b, at + side * (e * w * .5) + along * (b * .1) + Vector((0, .05 * w, 0)), tip, at + side * (e * w * .45) + along * (b * 1.9) + Vector((0, .05 * w, 0)), at + along * b],
                      [[0, 1, 2], [0, 2, 3], [0, 3, 4]], [(s, 0)] * 5, FERN)
        for i in range(12):
            q = Vector((0, .004, 0))
            p.add([spine[i] - side * .003, spine[i] + side * .003, spine[i + 1] + side * .002, spine[i + 1] - side * .002], [[0, 1, 2, 3]], [(0, 1)] * 4, FERN)
    return p.finish(name, 80, weld=0, occlusion=.2, rays=12)


def dove():
    """Wing tips at |X| = .30, flies towards -Z. The shader beats the wings by |X|."""
    p = Part()
    p.loft([[(r * cos(-tau * j / 8), y + r * .9 * sin(-tau * j / 8) * -1, z) for j in range(8)] for r, y, z in
            ((.001, .012, -.145), (.022, .015, -.125), (.026, .012, -.105), (.030, .004, -.07), (.043, -.004, -.02), (.038, 0, .04), (.020, .006, .09), (.004, .010, .12))][::-1], FEATHER)
    for s in (-1, 1):
        rows = [[(s * .02, .018, -.055), (s * .02, .018, .055)], [(s * .10, .030, -.085), (s * .10, .026, .060)], [(s * .18, .030, -.075), (s * .18, .024, .050)],
                [(s * .25, .024, -.040), (s * .25, .018, .055)], [(s * .32, .012, .010), (s * .315, .010, .035)]]
        p.grid(rows, lambda i, j: (i * .2, j), FEATHER, flip=s < 0)
    p.grid([[(-.045, .012, .20), (.045, .012, .20)], [(-.012, .012, .09), (.012, .012, .09)]], lambda i, j: (i, j), FEATHER)
    return p.finish('dove', 60, occlusion=0)


def stream():
    """Falling water, one metre long below Y = 0."""
    p = Part()
    p.lathe([(.030, -1), (.024, -.8), (.018, -.4), (.012, -.1), (.007, 0)], 'Stream', 7)
    return p.finish('stream', 80, occlusion=0)


def sky():
    """The morning above the broken vault, a dome that only shows through the hole."""
    p = Part()
    rows = [[(62 * cos(b) * cos(tau * j / 24), 62 * sin(b), 20 + 62 * cos(b) * sin(tau * j / 24)) for j in range(24)] for b in (.05, .35, .7, 1.05, 1.35, 1.55)]
    p.grid(rows, lambda i, j: (j / 24, i / 5), 'Sky', closed=True)
    return p.finish('sky', 180, occlusion=0)


def dust():
    """Motes in the beam of the broken vault, in the place of the church. The map place tells each mote its number."""
    p = Part()
    rnd = random.Random(12)
    top, foot = Vector((1.37, 15.2, 10.4)), Vector((-3.2, .5, 8.24))
    for i in range(420):
        t, a, r = rnd.random(), rnd.uniform(0, tau), 2.2 * rnd.random() ** .5
        at = top.lerp(foot, t) + Vector((r * cos(a), 0, r * sin(a)))
        s = rnd.uniform(.004, .009)
        number = ((i % 20 + .5) / 20, (i // 20 + .5) / 21)
        corners = [at + Vector(v) * s for v in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1))]
        faces = [(0, 2, 4), (2, 1, 4), (1, 3, 4), (3, 0, 4), (2, 0, 5), (1, 2, 5), (3, 1, 5), (0, 3, 5)]
        p.add([tuple(c) for c in corners], faces, [number] * 6, 'Dust')
    return p.finish('dust', 180, weld=0, occlusion=0)


def litter(k):
    """What the flood left on the floor: leaves, broken tiles and candles on about 4 m by 4 m. The floor is Y = 0."""
    p = Part()
    rnd = random.Random(300 + k)
    piles = [(rnd.uniform(-1.6, 1.6), rnd.uniform(-1.6, 1.6)) for _ in range(5)]
    for i in range(64):
        x, z = piles[i % 5]
        x, z = x + rnd.gauss(0, .42), z + rnd.gauss(0, .42)
        way = rnd.uniform(0, tau)
        ivy_leaf(p, (x, .012 + .02 * rnd.random(), z), (rnd.gauss(0, .16), 1, rnd.gauss(0, .16)), (cos(way), 0, sin(way)), rnd.uniform(.09, .17), rnd.randrange(9), rnd)
    for i in range(10):
        # A tile broken into a few corners. Some lie over each other.
        x, z, way, size = rnd.uniform(-1.9, 1.9), rnd.uniform(-1.9, 1.9), rnd.uniform(0, tau), rnd.uniform(.10, .26)
        n = rnd.randrange(4, 7)
        ring = [(size * rnd.uniform(.65, 1.15) * cos(tau * j / n), size * rnd.uniform(.65, 1.15) * sin(tau * j / n)) for j in range(n)]
        lean, high = rnd.uniform(-.14, .14), rnd.uniform(.02, .05)
        def place(a, b, c, x=x, z=z, way=way, lean=lean, high=high):
            return (x + a * cos(way) - b * sin(way), high + c + a * lean, z + a * sin(way) + b * cos(way))
        p.plate(ring, [], .035, 'Ashlar', place, bevel=.006, back=False)
    for i in range(3):
        x, z, way = rnd.uniform(-1.5, 1.5), rnd.uniform(-1.5, 1.5), rnd.uniform(0, tau)
        q = Part()
        candle(q, (0, 0, 0), .024, rnd.uniform(.14, .30), rnd)
        p.merge(q, lambda v: (x + v[1] * cos(way) - v[2] * sin(way), .024 + v[0], z + v[1] * sin(way) + v[2] * cos(way)))
    return p.finish(f'litter{k}', 40, weld=0, occlusion=0)


def all_pieces():
    make_materials()
    lantern(), chain(), flame(), candles(), candelabrum()
    pew('pew0', 3.4), pew('pew1', 2.3), pew('pew2', 2.9, True)
    for k in range(3):
        statue(k)
    material('Ashlar', maps='ashlar', rough=.9, size=4.)
    litter(0), litter(1), litter(2)
    plants(), dove(), stream(), dust(), sky()
