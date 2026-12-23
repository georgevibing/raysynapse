# SPDX-License-Identifier: MIT
"""Counter props, parcels, the security camera and Tally for Night Shift."""
from math import cos, pi, sin, sqrt, tau

import numpy as np

import finishes  # noqa: F401  Registers the materials.
from kit import (Mesh, Model, at, ball, bolt, box, circle, dome, fillet, frame, grid, join, lathe, occlude, plate,
                 rope, rounded, screw, size, smooth, spline, tube, turn)

BRASS, KEY, AGED = 'Night Shift brass', 'Night Shift key brass', 'Night Shift aged brass'
IRON, EDGE, STEEL = 'Night Shift cast iron', 'Night Shift worn edge', 'Night Shift blued steel'
LACQUER, RED, GREEN = 'Night Shift black lacquer', 'Night Shift red enamel', 'Night Shift green enamel'
IVORY, DARK, RUBBER = 'Night Shift ivory enamel', 'Night Shift shadow', 'Night Shift rubber'
OXBLOOD, THREAD, WALNUT = 'Night Shift oxblood leather', 'Night Shift thread', 'Night Shift walnut'
FACE = turn('X', 90)  # A lathe's +Y becomes +Z, towards the viewer.
FLAT = turn('X', -90)  # A plate's front becomes its top.


def rect(w, h, r=0, n=4, x=0, y=0):
    p = [(x - w / 2, y - h / 2), (x + w / 2, y - h / 2), (x + w / 2, y + h / 2), (x - w / 2, y + h / 2)]
    return fillet(p, r, n, True) if r else np.array(p)


def worn(piece, low=.25, high=.93):
    """Split off the rounded rims of a flat casting, where handling has polished the paint away."""
    rim, body = [], []
    for i, f in enumerate(piece.faces):
        p = piece.v[list(f)]
        n = np.cross(p[1] - p[0], p[2] - p[0]) if len(f) == 3 else np.cross(p[2] - p[0], p[3] - p[1])
        n = n / max(np.linalg.norm(n), 1e-12)
        (rim if low < abs(n[2]) < high else body).append(i)

    def take(which):
        used = sorted({v for i in which for v in piece.faces[i]})
        at_index = {v: k for k, v in enumerate(used)}
        return Mesh(piece.v[used], [[at_index[v] for v in piece.faces[i]] for i in which],
                    None if piece.uv is None else [piece.uv[i] for i in which], piece.sharp)
    return take(body), take(rim)


def fasten(model, finish, r, h, places, angle=17):
    """Slotted screws. Each place is a matrix whose +Y is the screw's axis."""
    for i, m in enumerate(places):
        head, slot = screw(r, h, angle + 53 * i)
        model.add(finish, m @ head)
        model.add(DARK, m @ slot)


# Key ---------------------------------------------------------------------------------------
KEY_SIZE = 1.7  # A big old key. props.hpp has the same number.


def scaled(m):
    """Bake a uniform scale into a finished model."""
    m.pieces = [(finish, size(KEY_SIZE) @ piece, joint, shade) for finish, piece, joint, shade in m.pieces]
    return m


def key():
    m = Model('Key')
    out = turn('Z', -90)  # A lathe's axis becomes +X.
    shaft = fillet([(0, .0275), (.0052, .0275), (.0072, .030, .001), (.0072, .0325, .001), (.0055, .0335), (.0055, .035),
                    (.0094, .0365, .0015), (.0094, .040, .0015), (.0058, .0415), (.0058, .043), (.0080, .0442, .001),
                    (.0080, .0465, .001), (.0052, .049, .003), (.0050, .119), (.0061, .1205, .0008), (.0061, .1235, .0014),
                    (.0036, .1262, .001), (0, .1268)], .0006, 3)
    m.add(KEY, out @ lathe(shaft, 28))
    # The bit has two wards and a step. It points to local -Z.
    bit = fillet([(.0955, 0), (.0955, .026), (.1015, .026), (.1015, .0165), (.1052, .0165), (.1052, .0245), (.1105, .0245),
                  (.1105, .0125), (.1135, .0125), (.1135, .0225), (.1185, .0225), (.1185, 0)], .0006, 2, True)
    m.add(KEY, FLAT @ plate(bit[::-1], .0052, .0007))
    # Four lobes of paired scrolls. Each scroll thins towards its curl.
    for k in range(4):
        for side in (-1, 1):
            a = np.linspace(pi / 2, -2.05, 26)
            c = np.stack((.0108 * np.cos(a), .0190 + .0108 * np.sin(a)), -1)
            b = np.linspace(-2.05, -7.0, 22)
            r = np.linspace(.0108, .0022, 22)
            centre = np.array([.0108 * cos(-2.05) - 0, .0190 + .0108 * sin(-2.05)])
            curl = np.stack((r * np.cos(b), r * np.sin(b)), -1)
            curl = curl - curl[0] + centre
            p = np.concatenate((c, curl[1:]))
            p[:, 0] *= side
            path = np.stack((p[:, 0], np.zeros(len(p)), -p[:, 1]), -1)
            radius = np.interp(np.arange(len(p)), [0, 8, 26, len(p) - 1], [.0030, .0034, .0030, .0016])
            m.add(KEY, turn('Y', 90 * k + 45) @ tube(path, radius, 10, squash=1.15))
        m.add(KEY, turn('Y', 90 * k + 45) @ at(0, 0, -.0305) @ ball(.0036, 14, 8))
    m.add(KEY, lathe(fillet([(0, -.0055), (.0062, -.0055), (.0088, -.0035), (.0088, .0035), (.0062, .0055), (0, .0068)], .0015), 24))
    for k in range(4):
        m.add(KEY, turn('Y', 90 * k + 45) @ tube([(0, 0, -.006), (0, 0, -.0098)], .0030, 10))
    return scaled(m)


def fob():
    """Pivot at the link on the bow. The tag extends along local -X and lies flat."""
    m = Model('Fob')
    link = at(-.0125, .0012, 0) @ turn('Z', 9) @ FLAT
    p = circle(.0140, 40)
    m.add(KEY, link @ tube(np.stack((p[:, 0], p[:, 1], 0 * p[:, 0]), -1), .00125, 10, closed=True))
    long, wide = .068, .037
    tag = fillet([(-.0225, -.0085, .008), (-.0225, .0085, .008), (-.034, wide / 2, .012), (-.0225 - long, wide / 2, .012),
                  (-.0225 - long, -wide / 2, .012), (-.034, -wide / 2, .012)], .01, 6, True)
    hole = circle(.0036, 20, -.0290)
    drop = at(0, -.0040, 0)
    bend = lambda v: np.stack((v[:, 0], v[:, 1] + .0035 * np.clip(-(v[:, 0] + .034) / .0565, 0, 1)
                               + .0010 * np.cos(v[:, 2] * 85), v[:, 2]), -1)
    # Two layers with a dark burnished edge between them.
    for height, thick in ((.0011, .0020), (-.0011, .0020)):
        m.add(OXBLOOD, drop @ (at(0, height, 0) @ FLAT @ plate(tag[::-1], thick, .0008, [hole], 3)).warp(bend))
    inner = fillet([(-.0265, -.0060, .006), (-.0265, .0060, .006), (-.036, wide / 2 - .0036, .010),
                    (-.0225 - long + .0036, wide / 2 - .0036, .010), (-.0225 - long + .0036, -wide / 2 + .0036, .010),
                    (-.036, -wide / 2 + .0036, .010)], .01, 6, True)
    ends = np.concatenate((inner, inner[:1]))
    s = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(ends, axis=0), axis=1))))
    count = 32
    for i in range(count):
        q = [np.interp((i + f) / count * s[-1], s, ends[:, k]) for f in (.14, .5, .86) for k in (0, 1)]
        path = np.array([(q[0], .0021, -q[1]), (q[2], .0027, -q[3]), (q[4], .0021, -q[5])])
        m.add(THREAD, drop @ rounded(path, .00062, 6, 1).warp(bend))
    ring = lathe(fillet([(.0033, -.0026), (.0033, .0024), (.0040, .0033), (.0058, .0030), (.0062, .0021)], .0006), 24)
    m.add(BRASS, drop @ at(-.0290, 0, 0) @ ring)
    label = at(-.0625, .0026, 0) @ FLAT
    m.add(BRASS, drop @ (label @ plate(rect(.036, .0165, .0022), .0012, .0004)).warp(bend))
    m.add(AGED, drop @ (label @ at(0, 0, .0006) @ plate(rect(.0285, .0100, .0012), .0003, .0001)).warp(bend))
    fasten(m, BRASS, .0013, .0007, [drop @ at(x, .0040 if x > -.07 else .0043, 0) for x in (-.0465, -.0785)])
    return scaled(m)


# Route lever -------------------------------------------------------------------------------
PIVOT = .096  # Height of the hub. The arm swings in the plane that faces the player.
REST, THROWN = 34, -34  # Degrees about +Z. The arm leans left, then right.


def lever():
    m = Model('Lever frame')
    base = plate(rect(.318, .138, .012, 4), .016, .0026, n=3)
    body, rim = worn(base)
    for part, finish in ((body, IRON), (rim, EDGE)):
        m.add(finish, at(0, .008, 0) @ FLAT @ part)
    body, rim = worn(plate(rect(.250, .092, .008, 4), .012, .0020, n=2))
    for part, finish in ((body, IRON), (rim, EDGE)):
        m.add(finish, at(0, .021, -.004) @ FLAT @ part)
    for x in (-.138, .138):
        for z in (-.050, .050):
            m.add(BRASS, at(x, .016, z) @ bolt(.0082, .0085))
    # The quadrant is one casting: a half disc on two feet, lightened by radial slots.
    top, wide = .128, .121
    a = np.linspace(-.05, pi + .05, 57)
    line = [(top * cos(t), PIVOT + top * sin(t)) for t in a]
    line += [(-wide, .060), (-wide - .004, .026), (wide + .004, .026), (wide, .060)]
    slots = []
    for k in range(9):
        t = radians = (k - 4) * .335
        inner, outer, half = .056, .099, .060
        edge = [(inner, -half * 1.05), (outer, -half * .85), (outer, half * .85), (inner, half * 1.05)]
        slots.append(fillet([(r * sin(t + d), PIVOT + r * cos(t + d)) for r, d in edge], .004, 3, True))
    body, rim = worn(plate(line, .022, .0022, slots, 3))
    for part, finish in ((body, IRON), (rim, EDGE)):
        m.add(finish, at(0, 0, -.012) @ part)
    # A deeper rim carries the brass detent blocks.
    a = np.linspace(-.02, pi + .02, 65)
    band = [(.1285 * cos(t), PIVOT + .1285 * sin(t)) for t in a] + [(.1125 * cos(t), PIVOT + .1125 * sin(t)) for t in a[::-1]]
    body, rim = worn(plate(band, .034, .0018, n=2))
    for part, finish in ((body, IRON), (rim, EDGE)):
        m.add(finish, at(0, 0, -.012) @ part)
    for k in range(11):
        angle = (k - 5) * 12.4
        stop = abs(angle) > 45
        block = box(.0150, .0135 if stop else .0095, .0365, .0016, 2)
        m.add(BRASS, at(0, PIVOT, -.012) @ turn('Z', angle) @ at(0, .1325 + (.002 if stop else 0), 0) @ block)
        if not stop:
            m.add(DARK, at(0, PIVOT, .0066) @ turn('Z', angle) @ at(0, .1325, 0) @ FACE @ dome(.0019, .0004, 10, 2))
    # Leather buffers on the end stops meet the arm.
    for s in (-1, 1):
        m.add(OXBLOOD, at(0, PIVOT, .020) @ turn('Z', s * 43.6) @ at(0, .1130, 0) @ box(.0085, .026, .012, .0028, 3))
        m.add(BRASS, at(0, PIVOT, .012) @ turn('Z', s * 48.5) @ at(0, .1130, 0) @ box(.0130, .030, .030, .0018, 2))
    # Enamel route marks: red for closed, green for clear.
    for s, colour in ((1, RED), (-1, GREEN)):
        place = at(0, PIVOT, -.0008) @ turn('Z', s * 71) @ at(0, .0800, 0) @ FACE
        m.add(BRASS, place @ lathe(fillet([(.0125, 0), (.0125, .0022), (.0100, .0026), (.0098, .0012)], .0006), 28))
        m.add(colour, place @ dome(.0099, .0028, 28, 4, .0008))
    # Bearing plate, lock barrel and its keyhole on the axis of the arm.
    m.add(BRASS, at(0, PIVOT - .016, .002) @ plate(fillet([(-.036, -.054, .004), (.036, -.054, .004), (.036, .012, .010),
                                                         (.017, .044, .014), (-.017, .044, .014), (-.036, .012, .010)], .006, 5, True), .009, .0014, n=3))
    fasten(m, AGED, .0036, .0018, [at(x, PIVOT + y, .0064) @ FACE for x, y in ((-.028, -.061), (.028, -.061), (-.028, -.012), (.028, -.012))])
    barrel = fillet([(.0305, .006), (.0305, .010, .001), (.0245, .0125, .002), (.0245, .0360, 0), (.0290, .0375, .0012), (.0290, .0420, .0016),
                     (.0235, .0452, .002), (.0205, .0440, .001), (.0195, .0420, 0), (.0040, .0420, 0), (0, .0420)], .0008, 3)
    m.add(BRASS, at(0, PIVOT, 0) @ FACE @ lathe(barrel, 48))
    hole = np.concatenate((circle(.0060, 20, start=-1.15)[:-2], [(.0026, -.0150), (-.0026, -.0150)]))
    m.add(DARK, at(0, PIVOT, .0423) @ plate(circle(.0074, 24), .0006, .0001))
    m.add(DARK, at(0, PIVOT - .0098, .0423) @ plate(rect(.0068, .0165, .0010), .0006, .0001))
    guard = tube(np.stack((*(1.0 * circle(.0088, 24)).T, np.zeros(24)), -1), .0009, 8, closed=True)
    m.add(AGED, at(0, PIVOT, .0424) @ guard)
    # Socket for the pilot jewel on the shoulder of the plate.
    m.add(BRASS, at(.052, .038, .0445) @ FACE @ lathe(fillet([(.0145, -.010), (.0145, -.002), (.0105, .0030), (.0088, .0030), (.0080, 0)], .0009), 28))
    m.add(IRON, at(.052, .034, .036) @ box(.034, .022, .012, .003, 2))
    m.add(BRASS, at(-.052, .0345, .0385) @ plate(rect(.052, .0150, .0022), .0016, .0005))
    fasten(m, AGED, .0017, .0009, [at(x, .0345, .0393) @ FACE for x in (-.0735, -.0305)])
    return m


def lever_arm():
    """Pivot at the origin. The arm points along +Y and passes in front of the casting."""
    m = Model('Lever arm')
    z = .0200
    m.add(BRASS, at(0, 0, z) @ FACE @ lathe(fillet([(.0255, -.0060), (.0360, -.0060), (.0370, -.0040, .001), (.0370, .0040, .001), (.0345, .0066, .0015),
                                                   (.0255, .0066)], .0008, 3), 44))
    half = [(-.0145, .031), (-.0098, .060), (-.0082, .180), (-.0092, .2050), (.0092, .2050), (.0082, .180), (.0098, .060), (.0145, .031)]
    m.add(BRASS, at(0, 0, z) @ plate(fillet(half[::-1], .012, 4, True), .0105, .0022, n=3))
    groove = [(-.0040, .066), (-.0032, .174), (.0032, .174), (.0040, .066)]
    m.add(AGED, at(0, 0, z + .0050) @ plate(fillet(groove[::-1], .003, 4, True), .0009, .0004))
    grip = fillet([(0, .200), (.0125, .200), (.0140, .202, .001), (.0140, .207, .001), (.0112, .2092), (.0112, .2115), (.0136, .2130, .001), (.0136, .2190, .001),
                   (.0108, .2215)], .0008, 3)
    m.add(BRASS, at(0, 0, z) @ lathe(grip, 32))
    y = np.linspace(0, 1, 16)
    swell = .0112 + .0046 * np.sin(y * pi * .62) ** 1.4
    m.add(RED, at(0, 0, z) @ lathe(np.stack((swell, .2208 + .0900 * y), -1), 36, sharp=80))
    m.add(BRASS, at(0, 0, z) @ lathe(fillet([(.0150, .3100), (.0166, .3112, .001), (.0166, .3150, .001), (.0150, .3165), (.0148, .3195, .002), (.0110, .3270, .004),
                                            (.0045, .3302, .003), (0, .3306)], .001, 3), 32))
    return m


def lever_latch():
    """The spring catch beside the grip. The game lifts it along +Y before the arm may move."""
    m = Model('Lever latch')
    z, x = .0200, .0135
    m.add(STEEL, tube([(x, .108, z), (x, .214, z)], .0022, 12))
    for y in (.112, .160, .204):
        m.add(BRASS, at(x, y, z) @ box(.0085, .0062, .0090, .0012, 2))
    m.add(BRASS, at(.0068, .1285, .0040) @ box(.0100, .0115, .0230, .0016, 2))
    m.add(BRASS, at(x - .002, .1210, .0140) @ box(.0100, .0170, .0120, .0016, 2))
    path = spline([(x, .212, z), (x + .0055, .222, z), (x + .0105, .238, z), (x + .0080, .262, z), (x + .0075, .280, z), (x + .0115, .291, z)], 6)
    m.add(BRASS, tube(path, np.linspace(.0030, .0036, len(path)), 12, squash=1.5))
    m.add(BRASS, at(*path[-1]) @ ball(.0052, 16, 10))
    return m


def jewel():
    m = Model('Pilot')
    m.add('Night Shift lamp glass', lamp_uv(ball(.0088, 24, 12)))
    return m


# Signal lamp -------------------------------------------------------------------------------
def signal():
    """A ship's lantern bolted to the counter. The coloured sleeve inside its cage is separate."""
    m = Model('Signal')
    m.add(AGED, lathe(fillet([(0, .0), (.0560, .0), (.0585, .0015, .001), (.0585, .0085, .0015), (.0500, .0105, .002), (.0480, .0125), (.0480, .0330, .002),
                              (.0530, .0350, .0015), (.0530, .0420, .0015), (.0490, .0445, .001), (.0400, .0460), (0, .0460)], .001, 3), 56))
    for k in range(4):
        a = tau * (k + .5) / 4
        ear = plate(fillet([(-.0165, -.012, .004), (.0165, -.012, .004), (.0115, .0145, .011), (-.0115, .0145, .011)], .005, 5, True), .0085, .0014, n=2)
        m.add(AGED, turn('Y', a * 360 / tau) @ at(0, .00425, .0620) @ turn('X', 90) @ ear)
        m.add(BRASS, turn('Y', a * 360 / tau) @ at(0, .0085, .0655) @ bolt(.0056, .0062))
    m.add(BRASS, lathe(fillet([(.0480, .0445), (.0480, .0500, .001), (.0415, .0520)], .001), 48))
    for y in (.0610, .1290):
        p = circle(.0530, 60)
        m.add(BRASS, at(0, y, 0) @ tube(np.stack((p[:, 0], 0 * p[:, 0], p[:, 1]), -1), .0036, 10, closed=True))
    p = circle(.0525, 60)
    m.add(BRASS, at(0, .0950, 0) @ tube(np.stack((p[:, 0], 0 * p[:, 0], p[:, 1]), -1), .0020, 8, closed=True))
    for k in range(6):
        spin = turn('Y', 60 * k + 30)
        m.add(BRASS, spin @ tube([(0, .0420, .0530), (0, .1490, .0530)], .0034, 12))
        for y in (.0610, .1290):
            m.add(AGED, spin @ at(0, y, .0545) @ box(.0135, .0110, .0105, .0020, 2))
            m.add(BRASS, spin @ at(0, y, .0598) @ FACE @ dome(.0030, .0018, 12, 3))
    m.add(AGED, lathe(fillet([(.0420, .1400), (.0560, .1420), (.0590, .1440, .001), (.0590, .1500, .0015), (.0545, .1530, .002), (.0500, .1560, .004), (.0455, .1720, .010),
                              (.0300, .1840, .008), (.0240, .1865, .001), (.0240, .1900, .001), (.0150, .1920, .003), (0, .1935)], .001, 4), 56))
    m.add(BRASS, lathe(fillet([(.0595, .1455), (.0606, .1462), (.0606, .1486), (.0595, .1492)], .0005), 56))
    m.add(BRASS, lathe(fillet([(.0105, .1905), (.0085, .1950, .002), (.0120, .1985, .003), (.0095, .2035, .003), (0, .2050)], .001, 3), 24))
    for k in range(8):  # Vent holes below the cap.
        m.add(DARK, turn('Y', 45 * k) @ at(0, .1625, .0487) @ turn('X', 74) @ dome(.0036, .0004, 12, 2))
    return m


def lamp_uv(mesh):
    """The glow map runs once from the foot of a lamp glass to its top."""
    low, high = mesh.v[:, 1].min(), mesh.v[:, 1].max()
    mesh.uv = [[(.5, (mesh.v[i][1] - low) / (high - low)) for i in f] for f in mesh.faces]
    return mesh


def signal_lens():
    """Half ruby, half green Fresnel glass. The game turns it half way round."""
    m = Model('Signal lens')
    rows = []
    for k in range(13):
        y = .0520 + k * .0068
        rows += [(.0392, y), (.0418, y + .0018), (.0422, y + .0034), (.0418, y + .0050)]
    rows.append((.0392, .0520 + 13 * .0068))
    for k, finish in enumerate(('Night Shift red glass', 'Night Shift green glass')):
        m.add(finish, lamp_uv(lathe(rows, 28, start=-pi / 2 + pi * k, arc=pi, sharp=20)))
        m.add(BRASS, turn('Y', 90 + 180 * k) @ at(0, .0962, .0412) @ box(.0052, .0900, .0056, .0010, 2))
    return m


# Monitor -----------------------------------------------------------------------------------
def monitor():
    m = Model('Monitor')
    w, h, d = .435, .335, .300
    y = .018 + h / 2
    m.add(WALNUT, at(0, y, -.004) @ box(w, h, d, .016, 5))
    # A raised walnut face frames the bezel.
    front = d / 2 - .004
    opening = rect(.292, .236, .030, 7, -.052, 0)
    m.add(WALNUT, at(0, y, front + .003) @ plate(rect(w - .020, h - .020, .012, 5), .010, .0026, [rect(.318, .262, .036, 7, -.052, 0)], 3))
    m.add(LACQUER, at(0, y, front + .001) @ plate(rect(.330, .274, .040, 8, -.052, 0), .016, .0055, [opening], 4))
    edge = rect(.316, .260, .035, 8, -.052, 0)
    m.add(BRASS, at(0, y, front + .0084) @ tube(np.stack((edge[:, 0], edge[:, 1], 0 * edge[:, 0]), -1), .0019, 8, closed=True))
    def glass(u, v):
        x, t = (u - .5) * .304, (v - .5) * .248
        return x - .052, y + t, front - .0035 + .0085 * (1 - (x / .152) ** 2) * (1 - (t / .124) ** 2)
    screen = grid(glass, 20, 16, sharp=80)
    screen.uv = [[(i / 20, j / 16), ((i + 1) / 20, j / 16), ((i + 1) / 20, (j + 1) / 16), (i / 20, (j + 1) / 16)]
                 for j in range(16) for i in range(20)]
    m.add('Night Shift security feed', screen)
    knurl = lambda a, t: .035 * (cos(24 * a) > 0)
    for ky in (.085, .020):
        k = at(.158, y + ky, front + .008) @ FACE
        m.add(AGED, k @ lathe(fillet([(.0245, 0), (.0245, .0020, .0008), (.0205, .0032), (0, .0032)], .0006), 36))
        m.add(BRASS, k @ lathe([(.0172, .003), (.0172, .0165)], 96, tooth=knurl, sharp=20))
        m.add(BRASS, k @ lathe(fillet([(.0180, .0162), (.0180, .0178, .0006), (.0165, .0195, .001), (.0130, .0200), (.0118, .0190), (0, .0190)], .0006), 40))
        m.add(DARK, k @ turn('Y', -35 if ky > .05 else 40) @ at(0, .0193, .0088) @ box(.0014, .0008, .0070, .0002))
    m.add(AGED, at(.158, y - .040, front + .008) @ FACE @ lathe(fillet([(.0125, 0), (.0125, .0022), (.0095, .0032), (.0090, .0010)], .0006), 28))
    m.add('Night Shift amber glow', at(.158, y - .040, front + .0085) @ FACE @ dome(.0088, .0050, 24, 5))
    for k in range(6):  # Loudspeaker louvres below the knobs.
        m.add(DARK, at(.158, y - .072 - .0085 * k, front + .0077) @ plate(rect(.050, .0036, .0016), .0010, .0002))
    for side in (-1, 1):  # Ventilation on the lid and the sides.
        for k in range(9):
            m.add(DARK, at(side * .105 + (k - 4) * .0135, .018 + h + .0001, -.060) @ FLAT @ plate(rect(.0050, .110, .0024), .0010, .0002))
    m.add(BRASS, at(-.052, y - .1490, front + .0082) @ plate(rect(.058, .0115, .002), .0014, .0005))
    for x in (-1, 1):
        for z in (-1, 1):
            m.add(BRASS, at(x * (w / 2 - .040), .009, z * (d / 2 - .045)) @ lathe(fillet([(.0135, -.0055), (.0165, .0090)], .001), 24))
            m.add(RUBBER, at(x * (w / 2 - .040), 0, z * (d / 2 - .045)) @ lathe(fillet([(0, 0), (.0120, 0), (.0135, .0036), (0, .0036)], .0006), 20))
    cord = spline([(.12, .045, -.155), (.135, .022, -.175), (.17, .0045, -.20), (.24, .0040, -.215), (.33, .0040, -.24)], 8)
    m.add(RUBBER, tube(cord, .0036, 10))
    return m


# Paper -------------------------------------------------------------------------------------
def ticket():
    w, h = .168, .078
    line = []
    for s in (-1, 1):
        n = 13
        for k in range(n * 6 + 1):  # Perforated short edges.
            t = k / (n * 6)
            bite = .0011 * max(0, cos((t * n) * tau)) ** 2
            line.append((s * (w / 2 - bite), s * (-h / 2 + t * h)))
    holes = [circle(.0030, 16, s * (w / 2 - .0100), (k - 1) * .021) for s in (-1, 1) for k in range(3)]
    p = plate(np.array(line), .00075, .00015, holes, 1)
    p.uv = [[(p.v[i][0] / w + .5, p.v[i][1] / h + .5) for i in f] for f in p.faces]
    p = at(0, .0006, 0) @ FLAT @ p
    p.warp(lambda v: np.stack((v[:, 0], v[:, 1] + .0060 * np.clip((v[:, 0] - .02) / .064, 0, 1) ** 2 + .0016 * np.clip((-v[:, 0] - .05) / .034, 0, 1) ** 2, v[:, 2]), -1))
    return Model('Ticket').add('Night Shift ticket print', p)


def parcel():
    """0.32 x 0.22 x 0.24 m, centred. The top stays flat under the game's printed label."""
    m = Model('Parcel')
    hx, hy, hz = .16, .11, .12
    rng = np.random.default_rng(7)
    waves = rng.normal(0, 1, (18, 3)) * 26
    phase, scale = rng.uniform(0, tau, 18), rng.uniform(.2, 1, 18)

    def crease(v):
        n = sum(s * np.sin(v @ k + p) for k, p, s in zip(waves, phase, scale)) / 6
        top = v[:, 1] > hy - .008
        edge = np.maximum.reduce([np.abs(v[:, 0]) / hx, np.abs(v[:, 1]) / hy, np.abs(v[:, 2]) / hz])
        amount = np.where(top, 0, .0016) * (edge > .9)
        out = v * (1 - (amount * (1 + n))[:, None] / hy)
        # The twine bites a little into the edges.
        for axis, other in ((0, 2), (2, 0)):
            near = np.exp(-(v[:, axis] / .007) ** 2)
            corner = (np.abs(v[:, 1]) > hy - .012) & (np.abs(v[:, other]) > (hz if other == 2 else hx) - .012)
            out = np.where(corner[:, None], out * (1 - .010 * near[:, None]), out)
        return out
    wrap = box(2 * hx, 2 * hy, 2 * hz, .0055, 3, cuts=11).warp(crease)
    wrap.sharp = 80
    m.add('Night Shift parcel paper', wrap)
    # Folded ends: two side flaps under a pointed upper and lower flap.
    for s in (-1, 1):
        side = turn('Y', 90 * s)
        for order, line in enumerate(([(-hz + .004, -hy + .006), (-hz + .004, hy - .006), (-.022, .030), (-.022, -.030)],
                                      [(hz - .004, hy - .006), (hz - .004, -hy + .006), (.022, -.030), (.022, .030)],
                                      [(-hz + .005, hy - .004), (hz - .005, hy - .004), (.012, -.012), (-.012, -.012)],
                                      [(-hz + .005, -hy + .004), (-.014, .020), (.014, .020), (hz - .005, -hy + .004)][::-1])):
            flap = plate(fillet(line[::-1], .004, 2, True), .0009, .0003, n=1)
            m.add('Night Shift parcel paper', side @ at(0, 0, hx - .0008 + .0007 * order) @ flap, shade=.96)
    seam = plate(rect(2 * hx - .012, .036, .001), .0008, .0003, n=1)
    m.add('Night Shift parcel paper', at(0, -hy + .0002, .01) @ turn('X', 90) @ seam)
    r = .0021
    for s, (x, z) in enumerate(((hx, 0), (0, hz))):
        reach = (x or z) + r * .7
        up = hy + r * .7
        ring = fillet([(-reach, -up), (reach, -up), (reach, up), (-reach, up)], .0045, 3, True)
        path = np.stack((ring[:, 0], ring[:, 1], 0 * ring[:, 0]), -1)
        loop = tube(path, r, 7, closed=True)
        m.add('Night Shift twine', loop if x else turn('Y', 90) @ loop)
    # Knot and bow on the crossing.
    top = hy + .0040
    for spin in (20, 110):
        p = circle(.0055, 14, squash=.75)
        m.add('Night Shift twine', at(0, top, 0) @ turn('Y', spin) @ turn('Z', 14) @ tube(np.stack((p[:, 0], .8 * p[:, 1], .0018 * np.sin(np.arange(14) / 14 * 2 * tau)), -1), .0021, 7, closed=True))
    m.add('Night Shift twine', at(0, top, 0) @ size(1, .8, 1) @ ball(.0046, 12, 8))
    for s in (-1, 1):
        loop = spline([(0, .003, 0), (s * .016, .012, -.013), (s * .036, .013, -.017), (s * .043, .006, -.006), (s * .030, .003, .003), (s * .012, .004, .001), (0, .003, 0)], 5)
        m.add('Night Shift twine', at(0, hy, 0) @ turn('Y', -34) @ tube(loop, .0018, 7))
        tail = spline([(0, .003, 0), (s * .012, .0045, .010), (s * .024, .0024, .024), (s * .028, .0022, .034 + .006 * s)], 5)
        m.add('Night Shift twine', at(0, hy, 0) @ turn('Y', -34) @ tube(tail, np.linspace(.0018, .0022, len(tail)), 7))
    # One stamp, franked with a wax seal on the far corner.
    stamp = plate(rect(.034, .034), .0006, .0001, n=1)
    stamp.uv = [[(stamp.v[i][0] / .034 + .5, stamp.v[i][1] / .034 + .5) for i in f] for f in stamp.faces]
    m.add('Night Shift stamp print', at(-.118, hy + .0002, .080) @ turn('Y', 184) @ FLAT @ stamp)
    wax = lambda a, y: .07 * sin(3 * a + 1) + .05 * sin(5 * a) + .03 * sin(8 * a + 2)
    m.add(RED, turn('Y', 90) @ at(0, .004, hx + .0016) @ FACE @ lathe(
        fillet([(.0125, 0), (.0140, .0016, .001), (.0120, .0036, .001), (.0098, .0036, .0005), (.0094, .0024, .0005), (0, .0022)], .0008), 40, tooth=wax, sharp=60))
    return m


def spark():
    return Model('Spark').add(BRASS, ball(.0045, 6, 4))


# Security camera ---------------------------------------------------------------------------
def camera():
    """The lens looks along +Z. The bracket reaches up and back to the column."""
    m = Model('Camera')
    m.add(IVORY, FACE @ lathe(fillet([(0, -.128), (.036, -.128, .010), (.048, -.112, .010), (.050, -.090), (.050, .070, .002), (.046, .076), (0, .076)], .002, 4), 44))
    for z in (-.088, -.080, .052, .062):
        m.add(BRASS, at(0, 0, z) @ FACE @ lathe(fillet([(.0495, -.0022), (.0520, -.0022), (.0520, .0022), (.0495, .0022)], .0009), 44))
    m.add(BRASS, FACE @ lathe(fillet([(.046, .072), (.046, .082, .002), (.0405, .086, .001), (.0405, .104, .001), (.0425, .106, .001), (.0425, .112, .001), (.0370, .114), (.0350, .106)], .001, 3), 44))
    m.add(LACQUER, FACE @ lathe([(.0350, .110), (.0330, .100), (.0290, .098), (.0280, .092)], 40, sharp=20))
    m.add('Night Shift lens', at(0, 0, .088) @ FACE @ dome(.0290, .0105, 36, 7))
    hood = grid(lambda u, v: (.053 * np.sin((u - .5) * 2.7), .053 * np.cos((u - .5) * 2.7) + .004 * v, .056 + v * .078), 20, 4)
    m.add(BRASS, hood, grid(lambda u, v: (.0515 * np.sin((u - .5) * 2.7), .0515 * np.cos((u - .5) * 2.7) + .004 * v, .056 + v * .078), 20, 4, flip=True))
    m.add('Night Shift tally light', at(.026, .052, .044) @ dome(.0055, .0050, 16, 5))
    m.add(BRASS, at(.026, .0485, .044) @ lathe(fillet([(.0085, 0), (.0085, .0030), (.0058, .0042)], .0008), 20))
    m.add(IRON, at(0, .060, -.020) @ box(.030, .024, .046, .004, 3))
    for s in (-1, 1):
        m.add(BRASS, at(s * .015, .066, -.020) @ turn('Z', -90 * s) @ bolt(.0065, .006))
    arm = spline([(0, .066, -.020), (0, .115, -.026), (0, .150, -.058), (0, .162, -.110), (0, .163, -.170)], 6)
    m.add(BRASS, tube(arm, .0095, 16))
    m.add(IRON, at(0, .163, -.172) @ FACE @ lathe(fillet([(0, -.010), (.042, -.010, .002), (.042, 0, .003), (.018, .005, .003), (.0145, .018)], .002, 3), 32))
    for k in range(4):
        m.add(BRASS, at(0, .163, -.173) @ turn('Z', 45 + 90 * k) @ at(.0315, 0, 0) @ FACE @ bolt(.0042, .0040))
    cable = spline([(0, .012, -.126), (0, .010, -.160), (.012, .060, -.182), (.020, .110, -.170), (.024, .150, -.172)], 6)
    m.add(RUBBER, tube(cable, .0042, 10))
    return m


# Tally -------------------------------------------------------------------------------------
# Joint offsets from the parent. props.hpp repeats them.
TALLY = {'root': (0, 0, 0), 'body': (0, .050, 0), 'head': (0, .122, 0), 'cap': (0, .078, -.004),
         'arm': (.0500, .100, 0), 'fore': (0, -.040, 0), 'hand': (0, -.038, 0)}
WOOL, NAVY, GOLD = 'Night Shift ivory wool', 'Night Shift navy wool', 'Night Shift gold braid'


def superellipse(u, power):
    c, s = np.cos(u), np.sin(u)
    return np.sign(c) * np.abs(c) ** (2 / power), np.sign(s) * np.abs(s) ** (2 / power)


def tally_root():
    m = Model('Tally root')
    for s in (-1, 1):
        x = s * .0205
        sole = [(-.0125, -.021, .006), (.0125, -.021, .006), (.0155, .012, .010), (.0110, .034, .010), (-.0110, .034, .010), (-.0155, .012, .010)]
        m.add(RUBBER, at(x, .0028, .002) @ turn('Y', 5 * s) @ turn('X', 90) @ plate(fillet(sole, .008, 5, True)[::-1], .0056, .0010, n=2))
        # Leather upper: a loft from the welt to the ankle.
        def upper(u, v):
            a = u * tau
            c, d = superellipse(a, 2.3)
            wide = np.interp(v, [0, .15, .45, .7, 1], [.0150, .0152, .0128, .0108, .0112])
            back = np.interp(v, [0, .3, 1], [.0195, .0180, .0125])
            toe = np.interp(v, [0, .12, .3, .48, .62, 1], [.0350, .0345, .0290, .0200, .0140, .0120])
            return wide * d, .0052 + .0330 * v + .0022 * np.sin(pi * np.clip(v / .5, 0, 1)) * (c > 0) * c, np.where(c > 0, toe, back) * c
        m.add('Night Shift boot leather', at(x, 0, .002) @ turn('Y', 5 * s) @ grid(upper, 28, 16, wrap=True, sharp=70))
        m.add(BRASS, at(x, .0350, .002) @ lathe(fillet([(.0116, 0), (.0126, .001), (.0126, .0032), (.0112, .0042)], .0008), 24))
        m.add(NAVY, at(x, .0370, .001) @ lathe(fillet([(.0098, 0), (.0108, .0010), (.0112, .0260), (0, .0275)], .001), 24))
    return m


def coat_radius(v):
    """Half width and half depth of the coat from hem to collar."""
    wide = np.interp(v, [0, .12, .35, .62, .80, .90, .96, 1], [.0510, .0490, .0440, .0445, .0440, .0370, .0265, .0190])
    deep = np.interp(v, [0, .12, .35, .62, .80, .90, .96, 1], [.0450, .0425, .0380, .0390, .0360, .0300, .0225, .0170])
    return wide, deep


def tally_body():
    m = Model('Tally body')
    low, tall = .0035, .1150

    def coat(u, v, grow=0):
        a = u * tau + pi / 2
        wide, deep = coat_radius(v)
        # Skirt folds that die out at the waist.
        fold = .0016 * np.sin(7 * a + .6) * np.clip(1 - v / .42, 0, 1) ** 1.2
        lap = .0012 * smooth(.012, -.012, np.cos(a) * wide - .012) * (np.sin(a) > 0) * (v < .86)
        c, d = superellipse(a, 2.25)
        return (wide + fold + grow + lap) * c, low + tall * v, (deep + fold + grow + lap) * d
    m.add(WOOL, grid(coat, 60, 26, wrap=True, flip=True, sharp=80))
    m.add(NAVY, grid(lambda u, v: coat(u, 0 * v, -.0030 * v), 60, 2, wrap=True, flip=False, sharp=80))
    hem = [np.stack(coat(np.arange(72) / 72, np.full(72, t), g), -1) for t, g in ((.012, .0006), )]
    m.add(NAVY, tube(hem[0], .0016, 8, closed=True))
    # Closing edge, two rows of buttons, pocket flaps and a deep collar.
    v = np.linspace(.02, .84, 20)
    edge = []
    for t in v:
        w, d = coat_radius(t)
        x = .0135
        edge.append((x, low + tall * t, d * (1 - (x / w) ** 2.25) ** (1 / 2.25) + .0011))
    m.add(NAVY, tube(edge, .0008, 8))

    def front(x, t, lift=0):
        w, d = coat_radius(t)
        z = d * max(1 - (abs(x) / w) ** 2.25, 0) ** (1 / 2.25) + .0010 + lift
        e = 1e-3
        z2 = d * max(1 - (abs(x + e) / w) ** 2.25, 0) ** (1 / 2.25) + .0010 + lift
        return at(x, low + tall * t, z) @ turn('Y', np.degrees(np.arctan2(z - z2, e)))
    for t in (.27, .47, .67):
        for x in (-.0125, .0125):
            m.add(BRASS, front(x, t) @ FACE @ lathe(fillet([(.0044, 0), (.0048, .0010, .0004), (.0042, .0021, .0006), (.0032, .0018), (0, .0024)], .0004), 20))
    for x in (-.0285, .0285):
        m.add(NAVY, front(x, .29, .0002) @ plate(rect(.0165, .0092, .0022), .0018, .0006))
        m.add(BRASS, front(x, .265, .0012) @ FACE @ dome(.0016, .0009, 12, 3))
    m.add(BRASS, front(0, .87, .0006) @ FACE @ dome(.0032, .0018, 16, 4))
    neck = low + tall
    for s in (-1, 1):
        def lapel(u, v):
            a = .22 + u * 2.55
            r = .0190 + .0145 * v ** .9 * (1 + .5 * np.exp(-((u - .02) / .2) ** 2))
            y = neck + .0062 - .0150 * v ** 1.25 - .0060 * v * np.exp(-((u) / .22) ** 2)
            return s * r * np.sin(a) * 1.10, y, r * np.cos(a) * .98
        leaf = grid(lapel, 26, 8, flip=s > 0, sharp=80)
        m.add(NAVY, leaf)
        p = np.stack(lapel(np.arange(27) / 26, np.ones(27)), -1)
        m.add(BRASS, tube(p, .0007, 6))
    m.add(NAVY, at(0, neck - .004, 0) @ size(1.08, 1, .97) @ lathe(fillet([(.0195, 0), (.0200, .0110, .002), (.0165, .0116)], .001), 40))
    m.add(BRASS, at(0, neck + .002, 0) @ lathe(fillet([(.0150, 0), (.0150, .0100), (.0180, .0120), (0, .0125)], .001), 32))
    # Half belt with two buttons across the back.
    belt = [np.array(((coat_radius(.40)[0] + .0012) * superellipse(a, 2.25)[0], low + tall * .40, (coat_radius(.40)[1] + .0012) * superellipse(a, 2.25)[1]), float)
            for a in np.linspace(-2.55, -.59, 20)]
    m.add(WOOL, tube(np.array(belt), .0036, 8, squash=.32))
    return m


def on_head(x, y, grow=0):
    """Front surface of the helmet in head space."""
    cy = .036
    rx, ry, rz = .0530 + grow, .0465 + grow, .0490 + grow
    k = 1 - (np.abs(x) / rx) ** 2.3 - (np.abs(y - cy) / ry) ** 2.3
    return rz * np.maximum(k, 1e-4) ** (1 / 2.3)


def tally_head():
    m = Model('Tally head')
    cy = .036

    def helmet(u, v):
        a, b = u * tau, (v - .5) * pi
        c, s = superellipse(a, 2.3)
        cc, ss = superellipse(b, 2.3)
        return .0530 * cc * s, cy + .0465 * ss, .0490 * cc * c
    m.add(IVORY, grid(helmet, 56, 36, wrap=True, sharp=80))
    # A black glass face in a rolled bezel.
    def rim(t, w=.0385, h=.0245):
        c, s = superellipse(np.asarray(t), 2.9)
        return w * c, .0335 + h * s
    a = np.arange(56) / 56 * tau
    x, y = rim(a)
    m.add(IVORY, tube(np.stack((x, y, on_head(x, y) + .0004), -1), .0030, 10, closed=True))
    x, y = rim(a, .0362, .0222)
    m.add(BRASS, tube(np.stack((x, y, on_head(x, y) + .0020), -1), .0008, 8, closed=True))

    def face(u, v):
        x, y = rim(u * tau, .0368 * v, .0228 * v)
        return x, y, on_head(x, y, .0012) + .0016 * (1 - v ** 4)
    m.add('Night Shift visor glass', grid(face, 48, 10, wrap=True, flip=True, sharp=80))
    for s in (-1, 1):  # Ear cups.
        ear = at(s * .0505, .0345, 0) @ turn('Z', -90 * s)
        m.add(IVORY, ear @ lathe(fillet([(.0165, 0), (.0165, .0040, .0015), (.0130, .0060, .001), (.0126, .0050)], .001, 3), 32))
        m.add(BRASS, ear @ lathe(fillet([(.0127, .0045), (.0127, .0066), (.0100, .0078), (.0092, .0066), (.0040, .0066), (.0036, .0086), (0, .0092)], .0008, 3), 32))
        m.add(BRASS, tube([(s * .049, .012, -.004), (s * .040, .000, -.004), (s * .024, -.010, -.002)], .0018, 8))
    m.add(IVORY, at(0, -.0110, 0) @ lathe(fillet([(.0155, -.002), (.0165, .004), (.030, .0105, .006)], .001), 36))
    p = circle(.0300, 40)
    m.add(BRASS, at(0, -.0025, 0) @ tube(np.stack((p[:, 0], 0 * p[:, 0], .94 * p[:, 1]), -1), .0011, 8, closed=True))
    return m


def tally_eyes(happy=False):
    m = Model('Tally smile' if happy else 'Tally eyes')
    for s in (-1, 1):
        if happy:
            a = np.linspace(.35, pi - .35, 14)
            x, y = s * .0165 + .0082 * np.cos(a), .0305 + .0082 * np.sin(a)
            m.add('Night Shift eye light', rounded(np.stack((x, y, on_head(x, y, .0012) + .0016), -1), .0019, 8, 2))
        else:
            def disc(u, v):
                x, y = s * .0165 + .0074 * v * np.cos(u * tau), .0340 + .0088 * v * np.sin(u * tau)
                return x, y, on_head(x, y, .0012) + .0017 + .0011 * np.sqrt(np.maximum(1 - v * v, 0))
            m.add('Night Shift eye light', grid(disc, 24, 5, wrap=True, flip=True, sharp=80))
    return m


def peaked_cap(m, scale=1., band=NAVY, crown=NAVY):
    """Soft crown on a stiff band. The origin is the front of the band's lower edge height."""
    def shape(u, v):
        a = u * tau
        front = .5 + .5 * np.cos(a)
        r = np.interp(v, [0, .30, .36, .62, .78, .88, .95, 1], [.0425, .0435, .0440, .0540, .0560, .0535, .0400, .0])
        y = np.interp(v, [0, .30, .36, .62, .78, .88, .95, 1], [0, .0125, .0135, .0215, .0255, .0285, .0300, .0302])
        rise = y / .030
        pucker = .0005 * np.sin(18 * a) * np.exp(-((v - .42) / .09) ** 2)
        return (r + pucker) * np.sin(a) * 1.04, y + .0075 * front * rise ** 1.3 - .0012 * np.sin(2 * a) ** 2 * rise, (r + pucker) * np.cos(a) - .0010
    m.add(crown, size(scale) @ grid(shape, 64, 34, wrap=True, sharp=80))
    a = np.arange(64) / 64
    for v, r in ((.02, .0013), (.32, .0012), (.70, .0011)):
        p = np.stack(shape(a, np.full(64, v)), -1)
        p[:, [0, 2]] *= 1.012
        m.add(BRASS, size(scale) @ tube(p, r, 8, closed=True))

    def peak(u, v, drop=0):
        a = (u - .5) * 2.25
        r = .0425 + (.0205 * np.cos(a * .82) ** .8) * v
        return r * np.sin(a) * 1.04, .0012 - .0085 * v ** 1.2 * np.cos(a * .5) - drop, r * np.cos(a) - .0010
    m.add(LACQUER, size(scale) @ grid(peak, 28, 7, flip=True, sharp=80), size(scale) @ grid(lambda u, v: peak(u, v, .0012), 28, 7, sharp=80))
    lip = np.stack(peak(np.arange(29) / 28, np.ones(29)), -1) - (0, .0006, 0)
    m.add(BRASS, size(scale) @ tube(lip, .0010, 8))
    badge = at(0, .0118 * scale, .0445 * scale) @ turn('X', -14) @ FACE
    m.add(BRASS, badge @ size(scale) @ lathe(fillet([(.0082, -.002), (.0088, .0010, .0008), (.0072, .0024, .0006), (.0064, .0016), (.0030, .0016), (.0026, .0030), (0, .0034)], .0005), 28))


def tally_cap():
    m = Model('Tally cap')
    peaked_cap(m)
    return m


def tally_arm(s):
    m = Model('Tally arm.' + 'LR'[s < 0])
    def sleeve(u, v):
        a = u * tau
        r = np.interp(v, [0, .12, .35, 1], [.0060, .0118, .0140, .0118]) + .0006 * np.sin(5 * a + 9 * v)
        return r * np.cos(a), .0100 - .0520 * v, r * np.sin(a) * .96
    m.add(WOOL, grid(sleeve, 28, 12, wrap=True, flip=False, sharp=80), at(0, .0098, 0) @ dome(.0066, .0014, 28, 3))
    return m


def tally_fore(s):
    m = Model('Tally fore.' + 'LR'[s < 0])
    def sleeve(u, v):
        a = u * tau
        r = np.interp(v, [0, .2, .8, 1], [.0098, .0116, .0122, .0126]) + .0005 * np.sin(4 * a - 11 * v)
        return r * np.cos(a), .0060 - .0360 * v, r * np.sin(a) * .96
    m.add(WOOL, at(0, .0030, 0) @ ball(.0112, 24, 10), grid(sleeve, 28, 10, wrap=True, sharp=80))
    m.add(NAVY, at(0, -.0335, 0) @ lathe(fillet([(.0092, .0005), (.0132, 0), (.0136, .0015, .0006), (.0134, .0110, .0008), (.0124, .0118)], .0008), 32))
    for y in (-.0330, -.0218):
        m.add(BRASS, at(0, y, 0) @ lathe(fillet([(.0130, -.0008), (.0142, -.0008), (.0142, .0008), (.0130, .0008)], .0004), 32))
    m.add(BRASS, at(0, -.0395, 0) @ lathe(fillet([(.0078, 0), (.0088, .0012), (.0088, .0060), (.0070, .0070)], .0008), 24))
    return m


def finger(m, base, bend, length, r=.0026, n=3):
    """A jointed brass finger. base places its knuckle, bend is degrees at each joint."""
    pose = base
    for k in range(n):
        step = length[k]
        m.add(BRASS, pose @ ball(r * 1.22, 12, 8))
        m.add(BRASS, pose @ rounded([(0, -.0016, 0), (0, -step + .0010, 0)], r * (1 - .07 * k), 10, 2))
        pose = pose @ at(0, -step, 0) @ turn('X', bend[min(k, len(bend) - 1)])


def tally_hand(s):
    m = Model('Tally hand.' + 'LR'[s < 0])
    m.add(BRASS, at(0, .0020, 0) @ ball(.0066, 18, 10))
    palm = plate(fillet([(-.0072, -.0170, .003), (.0072, -.0170, .003), (.0080, -.0060, .004), (.0055, .0010, .003), (-.0055, .0010, .003), (-.0080, -.0060, .004)], .003, 4, True), .0082, .0024, n=3)
    m.add(BRASS, turn('Y', 90) @ palm)
    # The fingers close on the lantern's bail, or fold under the pointing finger.
    for k, z in enumerate((-.0056, 0) if s > 0 else (-.0056, 0, .0056)):
        finger(m, at(0, -.0165, z) @ turn('Y', -90 * s) @ turn('X', -62), (-78, -70), (.0082, .0068, .0056))
    finger(m, at(-s * .0030, -.0070, .0062) @ turn('Y', -90 * s) @ turn('Z', 62) @ turn('X', -46), (-34, -30), (.0074, .0066, .0050), .0028)
    return m


def tally_point():
    """Index finger of the left hand, straight along -Y from its knuckle."""
    m = Model('Tally point')
    finger(m, at(0, 0, 0), (0, 0), (.0092, .0080, .0070), .0027)
    return m


def lantern():
    """Origin at the grip of the bail."""
    m = Model('Lantern')
    a = np.linspace(-.12, pi + .12, 22)
    m.add(BRASS, tube(np.stack((.0142 * np.cos(a), -.0150 + .0150 * np.sin(a), 0 * a), -1), .0011, 8))
    m.add(RED, tube([(-.0060, .0005, 0), (0, .0010, 0), (.0060, .0005, 0)], .0020, 10))
    y = -.0150
    m.add(BRASS, at(0, y, 0) @ lathe(fillet([(.0155, -.0090), (.0165, -.0082, .0006), (.0165, -.0062, .0006), (.0130, -.0040, .002), (.0085, .0010, .002), (.0082, .0040, .0008), (.0060, .0052), (0, .0060)], .0006), 32))
    m.add(BRASS, at(0, y - .0372, 0) @ lathe(fillet([(0, -.0066), (.0150, -.0066), (.0162, -.0056, .0006), (.0162, -.0032, .0006), (.0135, -.0012, .001), (.0135, .0006)], .0006), 32))
    for k in range(6):
        m.add(BRASS, at(0, y, 0) @ turn('Y', 60 * k + 30) @ tube([(0, -.0075, .0150), (0, -.0200, .0163), (0, -.0400, .0150)], .0009, 6))
    for h in (-.0155, -.0290):
        p = circle(.0163, 32)
        m.add(BRASS, at(0, y + h, 0) @ tube(np.stack((p[:, 0], 0 * p[:, 0], p[:, 1]), -1), .0009, 6, closed=True))
    return m


def lantern_glass():
    """Its light is separate, so that the game can colour it and leave the brass alone."""
    m = Model('Lantern glass')
    y = -.0150
    m.add('Night Shift lamp glass', at(0, y - .0225, 0) @ lamp_uv(lathe(fillet([(.0112, -.0145), (.0134, -.0080, .004), (.0134, .0080, .004), (.0112, .0145)], .003, 5), 28, sharp=80)))
    return m


def build():
    still = at()
    arm, latch = at(0, PIVOT, 0) @ turn('Z', REST), None
    models = {}

    def group(*pairs, ground=0., **options):
        occlude([p for p in pairs], ground=ground, **options)
        for model, _ in pairs:
            models[model.name] = model
    group((key(), still), (fob(), at(-.0285, 0, 0)), ground=-.0075, reach=.035)
    group((lever(), still), (lever_arm(), arm), (lever_latch(), arm), (jewel(), at(.052, .038, .0475)), reach=.07)
    group((signal(), still), reach=.06)
    group((signal_lens(), still), reach=.02, ground=None, floor=.6)
    group((monitor(), still), reach=.12)
    group((ticket(), still), reach=.03, floor=.5)
    group((parcel(), still), reach=.05, ground=None, floor=.3)
    group((camera(), still), ground=None)
    # Tally is traced in his resting pose. Moving parts keep some light where they part.
    b = TALLY['body'][1]
    pose = [(tally_root(), still), (tally_body(), at(0, b, 0)), (tally_head(), at(0, b + TALLY['head'][1], 0)),
            (tally_cap(), at(0, b + TALLY['head'][1] + TALLY['cap'][1], TALLY['cap'][2]))]
    for s in (-1, 1):
        x, y = s * TALLY['arm'][0], b + TALLY['arm'][1]
        lean = at(x, y, 0) @ turn('Z', 14 * s)
        pose += [(tally_arm(s), lean), (tally_fore(s), lean @ at(0, -.040, 0)), (tally_hand(s), lean @ at(0, -.078, 0))]
    group(*pose, reach=.045, floor=.25)
    group((tally_point(), still), ground=None, reach=.01)
    group((lantern(), still), ground=None, reach=.02)
    for model in (lantern_glass(), tally_eyes(), tally_eyes(True), spark()):
        models[model.name] = model
    return list(models.values())
