# SPDX-License-Identifier: MIT
"""The clockwork clerk of Night Shift, over the joints of rig.py.

The head, eyes and buttoned tunic are rigid and go to clerk-parts.glb. Cloth and leather that
cross a joint form a skin in clerk.glb. Every vertex is in the bind pose: boots on y = 0, arms
down, facing +Z. The left side is +X.
"""
from math import cos, pi, sin, sqrt, tau

import bmesh
import numpy as np

import coat
import finishes  # noqa: F401  Registers the materials.
import kit
from coat import ARM, torso
from kit import (Model, at, ball, box, circle, dome, fillet, frame, grid, join, lathe, loft, occlude, plate, ridge,
                 rope, rounded, size, smooth, spline, tube, turn, wrap)
from props import (AGED, BRASS, DARK, FACE, FLAT, IVORY, LACQUER, OXBLOOD, RED, RUBBER, THREAD, fasten, rect,
                   superellipse)

NAVY, FELT, GOLD, SILK = ('Night Shift navy wool', 'Night Shift red felt', 'Night Shift gold braid', 'Night Shift silk')
PORCELAIN, IRIS, HAIR = 'Night Shift porcelain', 'Night Shift iris', 'Night Shift horsehair'
SADDLE, BOOT, GLOVE = 'Night Shift saddle leather', 'Night Shift boot leather', 'Night Shift glove leather'

# Name, parent and pivot. The first fifteen match clerk::pivots. The game computes the rest.
PIVOTS = {'Pelvis': (None, (0, .808, 0)), 'Chest': ('Pelvis', (0, .843, 0)), 'Head': ('Chest', (0, 1.32, 0))}
FINGERS = {'Index': (.0265, .058, .0076), 'Middle': (.0088, .065, .0079), 'Ring': (-.0088, .060, .0076), 'Little': (-.0256, .047, .0067)}
KNUCKLE = .080
for tag, sign in (('L', 1), ('R', -1)):
    arm, leg = ARM * sign, .088 * sign
    PIVOTS.update({
        f'Arm.{tag}': ('Chest', (arm, 1.18, 0)), f'Forearm.{tag}': (f'Arm.{tag}', (arm, .96, 0)),
        f'Glove.{tag}': (f'Forearm.{tag}', (arm, .80, 0)), f'Thigh.{tag}': ('Pelvis', (leg, .808, 0)),
        f'Shin.{tag}': (f'Thigh.{tag}', (leg, .472, 0)), f'Boot.{tag}': (f'Shin.{tag}', (leg, .08, 0))})
# Half-way joints keep the volume of a bent sleeve or trouser leg. Shoulder raises the arm
# without its twist, so the cloth at the armhole does not wring.
for tag, sign in (('L', 1), ('R', -1)):
    arm, leg = ARM * sign, .088 * sign
    PIVOTS.update({f'Deltoid.{tag}': ('Chest', (arm, 1.18, 0)), f'Shoulder.{tag}': ('Chest', (arm, 1.18, 0)), f'Elbow.{tag}': (f'Arm.{tag}', (arm, .96, 0)),
                   f'Knee.{tag}': (f'Thigh.{tag}', (leg, .472, 0))})
    for name, (z, length, _) in FINGERS.items():
        PIVOTS[f'{name}1.{tag}'] = (f'Glove.{tag}', (arm, .80 - KNUCKLE, z))
        PIVOTS[f'{name}2.{tag}'] = (f'{name}1.{tag}', (arm, .80 - KNUCKLE - .47 * length, z))
    PIVOTS[f'Thumb1.{tag}'] = (f'Glove.{tag}', (arm - .004 * sign, .772, .024))
    PIVOTS[f'Thumb2.{tag}'] = (f'Thumb1.{tag}', (arm - .008 * sign, .748, .0415))


def joints():
    names = list(PIVOTS)
    return [(n, names.index(p) if p else -1, where) for n, (p, where) in PIVOTS.items()]


def halves(a):
    """Weights of the parent, the half-way joint and the child for a blend from 0 to 1."""
    return np.clip(1 - 2 * a, 0, 1), 1 - np.abs(2 * a - 1), np.clip(2 * a - 1, 0, 1)


# Head --------------------------------------------------------------------------------------
SKULL, RADII = np.array((0, 1.4525, 0)), np.array((.1145, .1110, .1130))
EYE = (.0425, 1.4640)


def cheeks(az, el):
    """Full cheeks beside the moustache, a jaw line that turns in below them and a small chin."""
    az = (np.asarray(az) + 180) % 360 - 180
    puff = .040 * np.exp(-((np.abs(az) - 47) / 25) ** 2 - ((el + 21) / 17) ** 2)
    tuck = -.030 * np.exp(-((np.abs(az) - 62) / 46) ** 2 - ((el + 55) / 13) ** 2)
    return puff + tuck + .034 * np.exp(-(az / 25) ** 2 - ((el + 50) / 14) ** 2)


def face(az, el, grow=0.):
    """Porcelain surface for an azimuth and an elevation in degrees."""
    a, e = np.radians(az), np.radians(el)
    jaw = (1 - .065 * np.clip(-np.sin(e), 0, 1) ** 1.6) * (1 + cheeks(az, el))
    r = RADII + grow
    return np.stack(np.broadcast_arrays(r[0] * jaw * np.cos(e) * np.sin(a), SKULL[1] + r[1] * np.sin(e),
                                        r[2] * jaw * np.cos(e) * np.cos(a)), -1)


def skull_z(x, y, grow=0.):
    e = np.arcsin(np.clip((y - SKULL[1]) / (RADII[1] + grow), -1, 1))
    jaw = 1 - .065 * np.clip(-np.sin(e), 0, 1) ** 1.6
    jaw = jaw * (1 + cheeks(np.degrees(np.arcsin(np.clip(np.asarray(x) / (RADII[0] * np.cos(e)), -1, 1))), np.degrees(e)))
    k = np.cos(e) ** 2 - (np.asarray(x) / ((RADII[0] + grow) * jaw)) ** 2
    return (RADII[2] + grow) * jaw * np.sqrt(np.maximum(k, 0))


def eye_frame(s):
    """The +Y axis of the eye points out of the socket."""
    x, y = EYE[0] * s, EYE[1]
    return frame((x, y, skull_z(x, y)), (.21 * s, .045, 1), (0, -1, 0))


EYE_DEPTH, EYE_RADIUS = -.0300, .0360


def head():
    m = Model('Clerk Head')
    def shell(u, v):
        p = face((u - .5) * 360, -84 + 134 * v)
        return p[..., 0], p[..., 1], p[..., 2]
    skull = grid(shell, 96, 52, wrap=True, sharp=80)
    # Cut the sockets. The rim of each hole is drawn to a circle that the bezel covers.
    for s in (-1, 1):
        eye = np.linalg.inv(eye_frame(s).m)
        local = np.c_[skull.v, np.ones(len(skull.v))] @ eye.T
        rho = np.hypot(local[:, 0], local[:, 2])
        near = local[:, 1] > -.05
        ring = near & (rho > .0215) & (rho < .0330)
        local[ring, 0] *= .0285 / rho[ring]
        local[ring, 2] *= .0285 / rho[ring]
        skull.v[ring] = (local[ring] @ eye_frame(s).m.T)[:, :3]
        hole = near & (rho < .0330)
        keep = [i for i, f in enumerate(skull.faces) if not all(hole[k] for k in f)]
        skull.faces, skull.uv = [skull.faces[i] for i in keep], [skull.uv[i] for i in keep]
    # Flatten the front and the back around their centres, so that the crazing keeps its size
    # everywhere. The two halves meet under the brass seam behind the ears.
    def flat(i, back):
        d = (skull.v[i] - SKULL) / RADII
        d = d / np.linalg.norm(d) * (1, 1, -1 if back else 1)
        out = .113 * np.arccos(np.clip(d[2], -1, 1)) / max(1e-6, np.hypot(d[0], d[1]))
        return out * d[0] + .37 * back, out * d[1]
    skull.uv = [[flat(i, np.mean([skull.v[k][2] for k in f]) < 0) for i in f] for f in skull.faces]
    m.add(PORCELAIN, skull)

    # A few hairline brass seams between the plates, with a pin wherever two of them meet.
    def seam(points, pins=(), r=.00062):
        q = spline(points, 8)
        m.add(BRASS, tube(face(q[:, 0], q[:, 1], .00005), r, 6))
        for a, e in pins:
            p = face(a, e)
            m.add(BRASS, frame(p, (p - SKULL) / RADII ** 2) @ dome(.0019, .0010, 12, 3))
    seam([(0, -26), (0, -45), (0, -65), (0, -83)], [(0, -29)])
    for s in (-1, 1):
        seam([(43 * s, 1), (60 * s, -2), (75 * s, -2)], [(52 * s, 0)])
        seam([(48 * s, 18), (57 * s, 4), (57 * s, -14), (48 * s, -40), (30 * s, -66), (0, -79)], [(56 * s, -18)])
        seam([(90 * s, 32), (90 * s, 0), (90 * s, -40), (90 * s, -80)])
    seam([(104, -2), (180, -4), (256, -2)])

    # Eye bezels: a turned flange, a rolled rim, four screws and a dark well behind the iris.
    for s in (-1, 1):
        place = eye_frame(s)
        rim = fillet([(.0322, -.0110), (.0322, .0004), (.0314, .0020, .0012), (.0288, .0026, .001), (.0284, .0048, .001),
                      (.0276, .0078, .0016), (.0256, .0080, .0012), (.0246, .0062, .001), (.0243, -.0060)], .0008, 3)
        m.add(BRASS, place @ lathe(rim, 52))
        m.add(DARK, place @ lathe([(.0250, -.0045), (0, -.0045)], 32))
        for k in range(4):
            screw_at = place @ turn('Y', 45 + 90 * k) @ at(.0304, .0018, 0)
            fasten(m, AGED, .0014, .0009, [screw_at], 31 * k)
        # Ear bosses: a brass dish with a milled winding stud.
        ear = frame((s * .1075, 1.4520, 0), (s, 0, 0))
        m.add(BRASS, ear @ lathe(fillet([(.0290, -.004), (.0290, .0045, .0015), (.0258, .0072, .0015), (.0215, .0072, .001), (.0200, .0050, .001), (.0110, .0050, .001),
                                         (.0108, .0100, 0)], .0009, 3), 44))
        m.add(BRASS, ear @ lathe([(.0110, .0072), (.0110, .0132)], 60, tooth=lambda a, h: .05 * (cos(20 * a) > 0), sharp=20))
        m.add(BRASS, ear @ lathe(fillet([(.0114, .0130), (.0114, .0145, .0006), (.0090, .0165, .001), (0, .0172)], .0008), 32))
    nose = frame((0, 1.4415, skull_z(0, 1.4415)), (0, .05, 1), (0, -1, 0))
    m.add(BRASS, nose @ lathe(fillet([(.0142, -.004), (.0142, .0012, .001), (.0118, .0024)], .0006), 32), nose @ at(0, .0055, 0) @ ball(.0114, 28, 16))

    moustache(m)
    cap(m)
    return m


def moustache(m):
    """Combed horsehair: a dark core below single strands that part under the nose and curl up."""
    rng = np.random.default_rng(23)
    spine = np.array([(.0020, 1.4245), (.0150, 1.4255), (.0310, 1.4185), (.0465, 1.4110), (.0610, 1.4115), (.0705, 1.4185), (.0735, 1.4275)])
    line = spline(spine, 3)
    t = np.linspace(0, 1, len(line))
    wide = np.interp(t, [0, .12, .32, .55, .78, .93, 1], [.0066, .0100, .0118, .0094, .0056, .0030, .0014])
    across = np.gradient(line, axis=0)
    across = np.stack((-across[:, 1], across[:, 0]), -1) / np.linalg.norm(across, axis=1, keepdims=True)
    for s in (-1, 1):
        def strand(a, b, r, n, wobble=0., tip=1.):
            q = line + across * (a * wide)[:, None]
            q = q + wobble * np.sin(t * 9 + 40 * a)[:, None] * across * .0009
            z = skull_z(q[:, 0], q[:, 1]) + .0010 + .0062 * np.sin(np.clip(t, .08, 1) * pi * .8) * (1 - .4 * t) + b * wide * .72
            k = max(3, int(round(tip * len(q))))
            return tube(np.stack((s * q[:, 0], q[:, 1], z), -1)[:k], np.interp(np.arange(k) / (k - 1), [0, .5, 1], [r, r, .25 * r]), n, sharp=80)
        for a, b, r in ((0, 0, .0040), (.45, 0, .0030), (-.45, 0, .0030)):
            m.add(HAIR, strand(a, b, r, 6, tip=.86), shade=.45)
        for k in range(46):
            angle = tau * (k + .5) / 46 * .5
            ring = .62 + .42 * (k % 3) / 2
            a, b = ring * cos(angle) + rng.normal(0, .05), ring * sin(angle) * .95
            m.add(HAIR, strand(a, b, rng.uniform(.0009, .0014), 4, rng.uniform(-1, 1), rng.uniform(.80, 1)), shade=rng.uniform(.65, 1))


def cap(m):
    n = 84
    oval = size(1, 1, 1.03)
    def crown(u, v):
        a = u * tau
        r = np.interp(v, [0, .06, .30, .52, .60, .66, .74, 1], [.1128, .1150, .1222, .1284, .1292, .1272, .1180, 0])
        y = np.interp(v, [0, .06, .30, .52, .60, .66, .74, 1], [1.5520, 1.5545, 1.5790, 1.5990, 1.6035, 1.6075, 1.6102, 1.6150])
        cloth = .0007 * np.sin(11 * a + 1.3) * np.exp(-((v - .22) / .16) ** 2) + .0010 * np.sin(5 * a + .4) * np.exp(-((v - .3) / .2) ** 2)
        dish = -.0022 * np.exp(-((v - .86) / .1) ** 2)
        return (r + cloth) * np.sin(a), y + .0035 * np.cos(a) * np.clip((y - 1.552) / .05, 0, 1) + dish, (r + cloth) * np.cos(a)
    m.add(NAVY, oval @ grid(crown, n, 30, wrap=True, sharp=80))
    m.add(FELT, oval @ lathe(fillet([(.1115, 1.5040), (.1136, 1.5060), (.1140, 1.5480), (.1122, 1.5525)], .001), n))
    a = np.arange(n) / n
    for v, r in ((.035, .0022), (.590, .0027)):
        m.add(BRASS, oval @ tube(np.stack(crown(a, np.full(n, v)), -1) * (1.004, 1, 1.004), r, 10, closed=True))
    # A laid cord dips across the front between two side buttons.
    w = np.linspace(-1.52, 1.52, 60)
    lay = np.stack((.1178 * np.sin(w), 1.5145 - .0040 * np.cos(w), .1178 * np.cos(w)), -1)
    m.add(GOLD, oval @ rope(lay, .0046, 3, .024, 6))
    for s in (-1, 1):
        m.add(BRASS, oval @ frame((s * .1165, 1.5145, .0060), (s, 0, .05)) @ lathe(fillet([(.0082, -.002), (.0086, .0010, .0006), (.0070, .0034, .001), (0, .0050)], .0008), 28))

    def peak(u, v, drop=0.):
        b = (u - .5) * 2.36
        out = .0320 * np.clip(np.cos(b * 1.27), 0, 1) ** .60 * v
        r = .1120 + out * .93
        return r * np.sin(b), 1.5085 - drop - .0030 * np.cos(b) - (.62 * out + 2.2 * out ** 2) * np.cos(b * .55), r * np.cos(b)
    m.add(LACQUER, oval @ grid(peak, 44, 10, flip=True, sharp=80), oval @ grid(lambda u, v: peak(u, v, .0022), 44, 10, sharp=80))
    m.add(LACQUER, oval @ tube(np.stack(peak(np.arange(45) / 44, np.ones(45), .0010), -1), .0019, 10))
    badge = frame((0, 1.5325, .1172), (0, .05, 1), (0, -1, 0))
    m.add(BRASS, badge @ lathe(fillet([(.0180, -.003), (.0188, .0012, .001), (.0172, .0038, .001), (.0152, .0034, .0006), (.0148, .0016)], .0008, 3), 48))
    m.add(IVORY, badge @ dome(.0151, .0036, 36, 6, .0012))


def iris(s):
    """The painted front of an eyeball. The game turns it and the lids about the eye's centre."""
    m = Model('Clerk Eye.' + 'LR'[s < 0])
    limit = np.arcsin(.0240 / EYE_RADIUS)
    def bulb(u, v):
        a, b = u * tau, v * limit
        r = EYE_RADIUS * np.sin(b)
        return r * np.sin(a), EYE_DEPTH + EYE_RADIUS * np.cos(b), r * np.cos(a)
    cup = grid(bulb, 36, 8, wrap=True, flip=True, sharp=80)
    cup.uv = [[(.5 + .497 * cup.v[i][0] / .0240, .5 + .497 * cup.v[i][2] / .0240) for i in f] for f in cup.faces]
    return m.add(IRIS, eye_frame(s) @ cup)


def lid(s, upper):
    m = Model('Clerk Lid' + ('Top' if upper else 'Low') + '.' + 'LR'[s < 0])
    r, side = EYE_RADIUS + .0009, 1 if upper else -1
    # In the eye's frame -Z is up. The shell stops just past the middle when closed.
    def shell(u, v, inner=0.):
        a = (u - .5) * 1.50
        b = side * (-.06 + 1.02 * v)
        p = r - inner
        return p * np.sin(a) * np.cos(b), EYE_DEPTH + p * np.cos(a) * np.cos(b), -p * np.sin(b)
    m.add(AGED, eye_frame(s) @ grid(shell, 24, 12, flip=not upper, sharp=80))
    edge = np.stack(shell(np.arange(25) / 24, np.zeros(25)), -1)
    return m.add(BRASS, eye_frame(s) @ tube(edge, .0011, 8))


# Tunic -------------------------------------------------------------------------------------
def pinned(x, y, grow=0.):
    """A frame on the front of the tunic whose +Y points away from the cloth."""
    a = np.linspace(-1.5, 1.5, 400)
    px, _, pz = torso(a, np.full(400, y), grow)
    z = np.interp(x, px, pz)
    dz = (np.interp(x + .004, px, pz) - np.interp(x - .004, px, pz)) / .008
    qx, _, qz = torso(a, np.full(400, y + .006), grow)
    rise = (np.interp(x, qx, qz) - z) / .006
    return frame((x, y, z), (-dz, -rise, 1), (0, -1, 0))


def on_front(points, grow=0.):
    return np.array([pinned(x, y, grow).m[:3, 3] for x, y in points])


def chest():
    m = Model('Clerk Chest')
    # Belt, keepers and a cast buckle.
    n = 96
    low, high, out = .8270, .8650, .0062
    def around(a, across, level):
        x, _, z = torso(a, np.full(np.shape(a), .8460), out)
        k = np.hypot(x, z)
        return x * (1 + across / k), level, z * (1 + across / k)
    ends = [0, .125, .5, .875, 1]
    m.add(SADDLE, grid(lambda u, v: around(u * tau, np.interp(v, ends, [-.0020, 0, .0006, 0, -.0020]),
                                           np.interp(v, ends, [low, low + .0022, .5 * (low + high), high - .0022, high])), n, 8, wrap=True, sharp=60))
    # In the shade between the belt and the coat.
    for level, flip in ((high - .0008, False), (low + .0008, True)):
        m.add(DARK, grid(lambda u, v: around(u * tau, -.0012 - .0140 * v, np.full(np.shape(u), level)), n, 1, wrap=True, flip=flip))
    for level in (.8318, .8602):
        a = np.linspace(-1.45, 1.45, 57)
        for w in a:
            if abs(w) < .24:
                continue
            x, _, z = torso(np.array([w - .011, w, w + .011]), np.full(3, .8460), .0062)
            m.add(THREAD, rounded(np.stack((x, np.full(3, level), z), -1), .00055, 5, 1))
    face_z = torso(np.zeros(1), np.full(1, .846), .0068)[2][0]
    ring = plate(rect(.0600, .0500, .0060), .0062, .0020, [rect(.0420, .0330, .0030)], 3)
    m.add(BRASS, at(0, .8460, face_z + .0024) @ ring)
    m.add(BRASS, at(-.0190, .8460, face_z + .0060) @ turn('Z', -90) @ rounded([(0, 0, 0), (0, .0200, .0008), (0, .0410, .0002)], .0022, 10))
    m.add(BRASS, at(-.0205, .8460, face_z + .0045) @ rounded([(0, -.0160, 0), (0, .0160, 0)], .0026, 10))
    for x in (.0420, -.0560):
        w = np.arcsin(np.clip(x / .139, -1, 1))
        px, _, pz = torso(np.array([w]), np.full(1, .846), .0058)
        m.add(SADDLE, at(px[0], .8460, pz[0]) @ turn('Y', np.degrees(w) * .8) @ box(.0130, .0410, .0040, .0014, 2))

    # Neck: a ringed brass column in a silk neckerchief.
    m.add(BRASS, lathe(fillet([(.0400, 1.2600), (.0400, 1.3040, .001), (.0430, 1.3060, .001), (.0430, 1.3120, .001), (.0385, 1.3140, .001), (.0385, 1.3260, .001), (.0418, 1.3280, .001),
                               (.0418, 1.3330, .001), (.0385, 1.3350, .001), (.0385, 1.3560)], .0008, 3), 52))
    collar(m)
    scarf(m)
    # Bearing of the winding key.
    back = torso(np.array([pi]), np.array([1.06]))[2][0]
    m.add(BRASS, at(0, 1.06, back) @ turn('X', -90) @ lathe(fillet([(.0400, -.003), (.0400, .0050, .002), (.0290, .0080, .002), (.0150, .0085, .002), (.0140, .0200)], .001, 3), 44))
    return m


def winder():
    """Turns slowly about Z through (0, 1.06). The clerk runs down without it."""
    m = Model('Clerk Winder')
    m.add(BRASS, at(0, 1.06, -.125) @ turn('X', -90) @ lathe(fillet([(.0100, 0), (.0100, .0420, .001), (.0135, .0440, .001), (.0135, .0560, .001), (.0100, .0580), (0, .0600)], .001), 28))
    for s in (-1, 1):
        path = [(s * .0060, 0), (s * .0200, .0130), (s * .0430, .0240), (s * .0640, .0130), (s * .0660, -.0060), (s * .0500, -.0210), (s * .0260, -.0160), (s * .0060, -.0040)]
        p = spline(path, 5)
        m.add(BRASS, at(0, 1.06, -.1750) @ tube(np.stack((p[:, 0], p[:, 1], 0 * p[:, 0]), -1), .0066, 12, squash=.8))
    return m


# Skinned cloth and leather -----------------------------------------------------------------
BUTTONS = [(s * .0480, y) for s in (-1, 1) for y in (.905, .985, 1.065, 1.140)]


BOARD = (coat.BOARD_AT[1], .0205)  # Length and half width of a shoulder board.


def epaulette():
    """A felt board under three loops of braid, with a brass end, bullion and a button. It runs
    along +X from the collar, faces up and is flat below."""
    length, wide = BOARD
    t = np.linspace(-.5 * pi, .5 * pi, 13)
    def loop(inset):
        r = wide - inset
        straight = np.linspace(inset, length - wide, 9)[:-1]
        end = np.stack((length - wide + r * np.cos(t), r * np.sin(t)), -1)
        return np.concatenate((np.stack((straight, 0 * straight - r * .92), -1), end, np.stack((straight[::-1], 0 * straight + r * .92), -1)))
    flat = lambda p, h: np.stack((p[:, 0], np.full(len(p), h), p[:, 1]), -1)
    base = loop(0.)
    count = len(base)
    rows = [base, base, .97 * (base - (.05, 0)) + (.05, 0)]
    v = np.concatenate([flat(r, h) for r, h in zip(rows, (-.0022, .0034, .0044))])
    faces = [(r * count + i, (r + 1) * count + i, (r + 1) * count + (i + 1) % count, r * count + (i + 1) % count) for r in range(2) for i in range(count)]
    half = count // 2  # Close the top with strips from side to side, so that it can bend.
    faces += [(2 * count + i, 2 * count + count - 1 - i, 2 * count + count - 2 - i, 2 * count + i + 1) for i in range(half) if i + 1 < count - 2 - i]
    out = [(OXBLOOD, kit.Mesh(v, faces, None, 50))]
    for inset in (.0030, .0086, .0142):
        path = fillet(loop(inset), .0030, 3, True)
        out.append((GOLD, tube(flat(path, .0054), .0028, 9, closed=True, squash=.8)))
    out.append((GOLD, rounded(flat(np.stack((np.linspace(.0170, length - .022, 9), np.zeros(9)), -1), .0054), .0026, 9)))
    arc = np.linspace(-1.40, 1.40, 23)
    rim = np.stack((length - wide + (wide + .0005) * np.cos(arc), (wide + .0005) * np.sin(arc)), -1)
    out.append((BRASS, rounded(flat(rim, .0030), .0030, 10)))
    for k, a in enumerate(np.linspace(-1.25, 1.25, 19)):  # Bullion falls over the head of the sleeve.
        x, z = length - wide + (wide + .0014) * cos(a), (wide + .0014) * sin(a)
        reach = .0135 + .0008 * sin(k * 2.4)
        path = [(x, .0022, z), (x + .45 * reach, .0006, z * 1.02), (x + reach, -.0060 - .3 * (1 - cos(a)) * reach, z * 1.05)]
        out.append((GOLD, rounded(kit.spline(path, 2), .00150, 6, 1)))
    out.append((BRASS, at(.0100, .0050, 0) @ lathe(fillet([(.0070, -.001), (.0076, .0014, .0006), (.0050, .0036, .001), (0, .0044)], .0006), 24)))
    return out


def tunic(m):
    """The coat, dressed and moved by coat.py, and everything that is sewn to it."""
    parts = coat.stored()
    sew = coat.Tailor(coat.Coat.read(parts), coat.Salute(), parts['posed'], pressed=True)
    *cloth, piping = sew.cloth(BUTTONS)
    m.add(NAVY, *cloth)
    m.add(OXBLOOD, piping)
    lift = coat.LIFT
    for x, y in BUTTONS:
        at_ = pinned(x, y, lift - .0008)
        shank = lathe(fillet([(.0092, 0), (.0118, .0012, .0008), (.0118, .0026, .0008), (.0104, .0036, .0006), (.0096, .0036), (.0080, .0052, .002), (.0045, .0068, .002), (0, .0072)], .0007, 3), 28)
        m.add(BRASS, *sew.carry([at_ @ shank], *sew.patch(at_.m[:3, 3], .013)))
    # Winged station pin with a ruby cabochon.
    level = 1.1860
    pin = pinned(0, level, lift)
    moves = sew.patch(pin.m[:3, 3], .030)
    for s in (-1, 1):
        for k in range(3):
            wing = fillet([(0, -.0021), (.0440 - .0085 * k, -.0014, .0012), (.0440 - .0085 * k, .0014, .0012), (0, .0021)], .001, 3, True)
            m.add(BRASS, *sew.carry([pinned(s * .0100, level + .0065 - .0068 * k, lift - .0002) @ FLAT @ turn('Z', 0 if s > 0 else 180) @ turn('Z', (7 - 5 * k) * s * -1) @ at(0, 0, .0018) @ plate(wing, .0026, .0008)], *moves))
    m.add(BRASS, *sew.carry([pin @ lathe(fillet([(.0132, 0), (.0138, .0022, .001), (.0118, .0042, .001), (.0106, .0030)], .0008), 36)], *moves))
    m.add(RED, *sew.carry([pin @ dome(.0108, .0068, 32, 7, .0024)], *moves))
    # Watch chain of real links from the third button to the welt pocket.
    welt = pinned(.1130, 1.0440, .0004) @ FLAT @ turn('Z', -6)
    m.add(NAVY, sew.follow(welt @ plate(rect(.0430, .0125, .0016), .0040, .0012, n=3)))
    m.add(OXBLOOD, sew.follow(welt @ at(0, .0068, .0012) @ plate(rect(.0430, .0026, .0010), .0032, .0008, n=2)))
    u = np.linspace(0, 1, 220)
    path = on_front(np.stack((.0480 + .0620 * u, .9850 + .0590 * u - .0520 * 4 * u * (1 - u)), -1), .0076)
    s = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(path, axis=0), axis=1))))
    count, links = int(s[-1] / .0062), []
    for k in range(count):
        a, b = (np.array([np.interp((k + e) / count * s[-1], s, path[:, i]) for i in range(3)]) for e in (-.18, 1.18))
        link = frame(.5 * (a + b), b - a, (0, 0, 1)) @ turn('Y', 38 if k % 2 else -52)
        c = circle(1, 12)
        half = .5 * np.linalg.norm(b - a) - .0009
        links.append(link @ tube(np.stack((.0026 * c[:, 0], half * c[:, 1], 0 * c[:, 0]), -1), .00085, 6, closed=True))
    m.add(BRASS, sew.follow(join(links)))
    for s in (-1, 1):
        shoulder_board(m, sew, s)
        cuff(m, sew, s)
    scarf_ends(m, sew)
    return sew


def shoulder_board(m, sew, s):
    """Lies on the shoulder from the collar to the head of the sleeve and bends with the cloth."""
    u, v = np.meshgrid(np.linspace(0, 1, 13), np.linspace(-1, 1, 6), indexing='ij')
    places = np.empty((*u.shape, 3))
    for k in np.ndindex(u.shape):
        x, z = coat.BOARD_AT[0] + BOARD[0] * u[k], .010 + .012 * u[k] + s * v[k] * coat.BOARD_AT[2]
        places[k] = sew.tree.ray_cast((s * x, 1.40, z), (0, -1, 0))[0]
    parts = epaulette()
    for (finish, _), mesh in zip(parts, sew.lay([p for _, p in parts], places, (BOARD[0], coat.BOARD_AT[2]))):
        m.add(finish, mesh)


def cuff(m, sew, s):
    """A turned-back cuff with two rows of braid. It slides up the arm a little in the salute."""
    fore, slide = f'Forearm.{"LR"[s < 0]}', coat.SLIP if s < 0 else 0
    place = at(ARM * s, 0, .0016) @ size(1, 1, 1.03)
    m.add(NAVY, sew.fixed(place @ lathe(fillet([(.0330, .8240), (.0370, .8130, .002), (.0480, .8105, .002), (.0512, .8130, .002), (.0514, .8640, .0024), (.0500, .8672, .0014), (.0462, .8660)], .001, 3), 44), fore, slide))
    # The sleeve ends in the dark inside the cuff.
    m.add(DARK, sew.fixed(place @ lathe([(.0498, .8640), (.0395, .8655)], 44), fore, slide))
    for level in (.8270, .8440):
        for k in (-.0032, 0, .0032):
            p = circle(.0515, 44)
            m.add(GOLD, sew.fixed(place @ at(0, level + k, 0) @ tube(np.stack((p[:, 0], 0 * p[:, 0], p[:, 1]), -1), .0020, 8, closed=True), fore, slide))


# Neckerchief -------------------------------------------------------------------------------
def pleat(x):
    """Round folds with sharp valleys. x counts folds."""
    return np.abs(np.sin(pi * np.asarray(x))) ** .7


def collar(m):
    """A standing collar with braid along its edge. It opens at the front for the neckerchief."""
    gap, corner = .20, .15
    def height(a):
        near = np.clip((gap + corner - np.abs(wrap(a))) / corner, 0, 1)
        return 1.2900 - .0130 * (1 - np.sqrt(np.maximum(1 - near ** 2, 0)))
    def wall(a, t, out=0.):
        """t = 0 at the coat, 1 at the upper edge."""
        w, d = .0905 - .0095 * t + out, .0735 - .0055 * t + out
        c, q = superellipse(a, 2.1)
        return np.stack(np.broadcast_arrays(w * q, 1.2440 + (height(a) - 1.2440) * t, .0040 + d * c), -1)
    profile = [(0., 0.), (.35, .0004), (.70, .0002), (.93, 0.), (.985, -.0006), (1., -.0017), (.985, -.0028), (.93, -.0034), (.5, -.0034), (0., -.0034)]
    n = 88
    a = gap + (tau - 2 * gap) * np.arange(n + 1) / n
    v = np.stack([wall(a, t, o) for t, o in profile], 0)
    rows = len(profile)
    faces, uv = [], []
    for j in range(rows - 1):
        for i in range(n):
            faces.append((j * (n + 1) + i, j * (n + 1) + i + 1, (j + 1) * (n + 1) + i + 1, (j + 1) * (n + 1) + i))
            t = (.045 * profile[j][0], .045 * profile[j + 1][0])
            uv.append([(a[i] * .08, t[0]), (a[i + 1] * .08, t[0]), (a[i + 1] * .08, t[1]), (a[i] * .08, t[1])])
    m.add(NAVY, kit.Mesh(v.reshape(-1, 3), faces, uv, 70))
    for i, flip in ((0, True), (n, False)):  # The two ends.
        end = v[:, i]
        for j in range(rows // 2 - 1):
            f = [(j, j + 1, rows - 2 - j, rows - 1 - j)]
            m.add(NAVY, kit.Mesh(end, [q[::-1] if flip else q for q in f], None, 70))
    edge = [wall(np.array([a[0] + .035]), t, .0008)[0] for t in np.linspace(.10, .80, 6)]
    along = wall(np.linspace(gap + .05, tau - gap - .05, 90), .90, .0008)
    back = [wall(np.array([a[-1] - .035]), t, .0008)[0] for t in np.linspace(.80, .10, 6)]
    m.add(GOLD, rounded(kit.spline(np.concatenate((edge, along[::2], back)), 2), .0019, 8, 2))
    for s in (-1, 1):
        p = wall(np.array([.62 * s]), .48, .0002)[0]
        m.add(BRASS, frame(p, (sin(.62 * s) * .9, .12, cos(.62)), (0, -1, 0)) @ lathe(fillet([(.0058, 0), (.0062, .0010, .0005), (.0042, .0026, .0008), (0, .0034)], .0005), 20))


def scarf(m):
    """Silk folded into a band inside the collar, gathered into a knot below the chin."""
    outline = kit.spline([(.0470, 1.3040), (.0500, 1.3165), (.0565, 1.3205), (.0635, 1.3150), (.0680, 1.3030), (.0695, 1.2900), (.0680, 1.2760), (.0640, 1.2640)], 7)
    along = np.concatenate(([0], np.cumsum(np.linalg.norm(np.diff(outline, axis=0), axis=1))))
    along /= along[-1]
    def silk(u, v):
        a = .06 + (tau - .12) * u
        near = np.exp(-(wrap(a) / .60) ** 2)  # Gathered towards the knot.
        r, y = np.interp(v, along, outline[:, 0]), np.interp(v, along, outline[:, 1])
        r, y = r + (.0770 - r) * .80 * near, y + (1.2830 + (y - 1.294) * .45 - y) * near
        face = smooth(0, .16, v)
        folds = 4.2 * v + .60 * np.sin(a + .6) + .30 * np.sin(2.3 * a + 1.)
        fine = 9.0 * v - .9 * np.sin(1.4 * a) + .5 * np.sin(4 * a)
        out = face * ((.0048 - .0016 * near) * (pleat(folds) - .55) + .0020 * (pleat(fine) - .55) * (.5 + .5 * np.sin(3 * a + 5 * v)))
        sag = -.0024 * np.sin(a) * (1 - near) + .0020 * np.sin(2 * a + .5)
        return (r + out) * np.sin(a), y + sag * face + .5 * out, .004 + (r + out) * np.cos(a) * .985
    m.add(SILK, grid(silk, 120, 44, sharp=80, flip=True))
    def inside(u, v):  # The back of the band, seen from above.
        a = .06 + (tau - .12) * u
        near = np.exp(-(wrap(a) / .60) ** 2)
        r = .0470 + (.0690 - .0470) * .7 * near
        return r * np.sin(a), 1.3040 - .034 * v - .020 * near, .004 + r * np.cos(a)
    m.add(SILK, grid(inside, 60, 2, sharp=80))
    def knot(u, v):
        a, b = u * tau, (v - .5) * pi * .98
        c, q = superellipse(a, 2.6)
        # Two turns of silk cross over the front.
        fold = 1 + (.16 * (pleat(3.4 * v + .9 * np.sin(a) + .3) - .5) + .07 * (pleat(7 * v - 1.3 * np.sin(a)) - .5)) * np.cos(b) ** .5
        k = np.cos(b) ** .55 * fold
        return .0150 * k * q * (1 - .16 * np.cos(2 * b)) + .0030 * np.sin(b), 1.2800 + .0140 * np.sin(b) + .0010 * q, .0830 + .0110 * k * c
    m.add(SILK, grid(knot, 52, 34, wrap=True, sharp=80))


def scarf_ends(m, sew):
    """The two free corners lie on the collar and the coat below the knot."""
    for s, lean, length in ((-1, .40, .0620), (1, .54, .0540)):
        def corner(u, v, lift=0.):
            across = u - .5
            t = v * (1 - .36 * np.abs(across + .22 * s) * smooth(.4, 1, v))  # A pointed end.
            half = .0100 + .0350 * v ** .8
            x = s * (.0040 + sin(lean) * length * t) + across * half * cos(lean)
            y = 1.2740 - cos(lean) * length * t + s * across * half * sin(lean)
            fold = pleat(2.3 * u + .35 * np.sin(2.6 * v + s) + .1) * (.0060 - .0020 * v) + .0016 * pleat(5.2 * u - .5 * v) + .0014 * np.sin(8 * v + 4 * u)
            level = np.minimum(np.ravel(y), coat.NECK - .002)
            p = on_front(np.stack((np.ravel(x), level), -1), 0.).reshape(*np.shape(x), 3)
            z = np.maximum(p[..., 2], np.interp(y, [1.236, 1.250, 1.290], [0, .0800, .0745]))
            rise = .0068 + .0040 * smooth(.35, 0, v) + fold + lift
            return x, y + .28 * rise, z + .96 * rise
        top, under = grid(corner, 26, 22, flip=True, sharp=80), grid(lambda u, v: corner(u, v, -.0006), 26, 22, sharp=80)
        t = np.linspace(0, 1, 23)
        edge = np.concatenate([np.stack(corner(*q, -.0003), -1) for q in ((0 * t, t), (t[1:], 0 * t[1:] + 1), (0 * t[1:] + 1, t[::-1][1:]))])
        m.add(SILK, sew.follow(top), sew.follow(under), sew.follow(tube(edge, .0007, 6)))


def skirt(m):
    cloth = coat.Skirt(coat.stored()['skirt'])
    m.add(NAVY, *cloth.meshes())
    for s in (-1, 1):  # Pocket flaps lie on the cloth. The piping of the coat binds their edges.
        def flap(grow):
            return fillet([(-.0330 - grow, .0150), (-.0340 - grow, -.0120 - grow, .006), (.0340 + grow, -.0140 - grow, .006), (.0330 + grow, .0150)], .002, 4, True)
        m.add(OXBLOOD, cloth.place(at(0, 0, .0020) @ _cut(plate(flap(0), .0030, .0010, n=2)), .95 * s, .7830, -.04 * s))
        m.add(NAVY, cloth.place(at(0, .0006, .0028) @ _cut(plate(flap(-.0022), .0040, .0012, n=2)), .95 * s, .7830, -.04 * s))
        m.add(BRASS, cloth.place(at(0, -.0040, .0046) @ FACE @ dome(.0056, .0030, 20, 4, .0008), .95 * s, .7830, -.04 * s))


def _cut(mesh):
    """More points in a flat piece, so that it can bend."""
    bm = bmesh.new()
    verts = [bm.verts.new(v) for v in mesh.v]
    for f in mesh.faces:
        try:
            bm.faces.new([verts[i] for i in f])
        except ValueError:
            pass
    for x in np.arange(-.030, .031, .006):
        bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=(x, 0, 0), plane_no=(1, 0, 0), dist=1e-6)
    for y in (-.006, 0, .006):
        bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=(0, y, 0), plane_no=(0, 1, 0), dist=1e-6)
    return kit.from_bmesh(bm)


def trouser(m, s):
    tag = 'L' if s > 0 else 'R'
    level = np.concatenate((np.linspace(.800, .56, 18), np.linspace(.548, .39, 22), np.linspace(.380, .286, 13)))
    path = np.stack((np.full(len(level), .088 * s), level, np.interp(level, [.29, .47, .8], [-.006, 0, 0])), -1)

    def radii(w, d):
        y = .800 - d
        r = np.interp(y, [.286, .30, .325, .36, .42, .472, .55, .64, .70, .80], [.0500, .0600, .0650, .0625, .0570, .0575, .0620, .0680, .0660, .0440])
        out = 0
        for h, centre, slope in ((.0044, .515, .5), (.0054, .492, .15), (.0052, .470, -.15), (.0040, .447, -.5)):
            back = np.abs(wrap(w - pi))
            out = out + h * ridge(-(y - centre) + slope * .034 * back, .0085) * np.exp(-(back / 1.3) ** 2)
        for h, centre, phase in ((.0042, .335, .3), (.0036, .358, 2.2), (.0030, .382, 4.)):
            out = out + h * ridge(-(y - centre) - .008 * np.sin(w + phase), .008) * (.6 + .4 * np.sin(2 * w + phase))
        # A pressed crease runs down the front.
        out = out + .0045 * np.exp(-(wrap(w) / .16) ** 2) * smooth(.36, .42, y)
        return r + out, r + out * .8
    leg, angle, d = loft(path, radii, 40)
    t, k, c = halves(smooth(.512, .432, leg.v[:, 1]))
    leg.weights = {f'Thigh.{tag}': t, f'Knee.{tag}': k, f'Shin.{tag}': c}
    m.add(NAVY, leg)
    stripe, _, _ = loft(path, lambda w, d: tuple(r + .0011 for r in radii(w, d)), 80)
    keep = [i for i, f in enumerate(stripe.faces) if s * np.mean([stripe.v[v][0] for v in f]) > s * (.088 * s) + .0475
            and abs(np.mean([stripe.v[v][2] for v in f])) < .0115]
    used = sorted({v for i in keep for v in stripe.faces[i]})
    lookup = {v: i for i, v in enumerate(used)}
    band = kit.Mesh(stripe.v[used], [[lookup[v] for v in stripe.faces[i]] for i in keep], [stripe.uv[i] for i in keep], 80)
    t, k, c = halves(smooth(.512, .432, band.v[:, 1]))
    band.weights = {f'Thigh.{tag}': t, f'Knee.{tag}': k, f'Shin.{tag}': c}
    m.add(FELT, band)


def boot(m, s):
    tag = 'L' if s > 0 else 'R'
    rows = [.0140, .0200, .0290, .0400, .0520, .0640, .0760, .0880, .0980, .1080, .1200, .1360, .1600, .1900, .2200, .2500, .2780, .3000, .3080]
    wide = [.0470, .0484, .0486, .0470, .0445, .0420, .0405, .0402, .0408, .0416, .0428, .0446, .0480, .0520, .0552, .0572, .0580, .0584, .0580]
    toe = [.1260, .1290, .1285, .1225, .1100, .0940, .0790, .0665, .0590, .0545, .0520, .0510, .0525, .0545, .0560, .0575, .0582, .0586, .0580]
    heel = [-.0580, -.0600, -.0610, -.0605, -.0590, -.0565, -.0540, -.0525, -.0520, -.0525, -.0540, -.0565, -.0605, -.0635, -.0635, -.0620, -.0600, -.0590, -.0580]
    fine = np.linspace(0, len(rows) - 1, 46)
    index = np.arange(len(rows))
    R, W, T, H = (np.interp(fine, index, k) for k in (rows, wide, toe, heel))
    def leather(u, v):
        a, k = u * tau, np.rint(v * 45).astype(int)
        c, q = superellipse(a, 2.25)
        # Creases across the instep and behind the ankle.
        crease = .0022 * np.sin((R[k] + .012 * np.cos(a)) * 330) * np.exp(-((R[k] - .096) / .026) ** 2) + .0012 * np.sin(R[k] * 210 + 3 * a) * np.exp(-((R[k] - .15) / .03) ** 2)
        z = np.where(c > 0, T[k] * c, -H[k] * c)
        return .088 * s + (W[k] + crease) * q, R[k], z + crease * c
    upper = grid(leather, 48, 45, wrap=True, sharp=80)
    low = smooth(.128, .082, upper.v[:, 1])
    upper.weights = {f'Boot.{tag}': low, f'Shin.{tag}': 1 - low}
    m.add(BOOT, upper)
    shin, foot = f'Shin.{tag}', f'Boot.{tag}'
    m.add(BOOT, at(.088 * s, .3080, -.0005) @ lathe(fillet([(.0580, -.004), (.0602, -.002, .001), (.0602, .003, .001), (.0540, .004), (.0500, -.010)], .001), 40), joint=shin)
    outline = []
    for k in range(64):
        a = tau * k / 64
        c, q = superellipse(np.array(a), 2.25)
        outline.append((float(.0505 * q) * (.86 if c < -.2 else 1), float(np.where(c > 0, .1340 * c, .0640 * c))))
    sole = np.array(outline)
    m.add(RUBBER, at(.088 * s, .0145, 0) @ turn('X', 90) @ plate(sole, .0070, .0018, n=2), joint=foot)
    tread = np.array([(x, z) for x, z in outline if z > .012])
    back = np.array([(x, z) for x, z in outline if z < -.006])
    m.add(RUBBER, at(.088 * s, .0060, 0) @ turn('X', 90) @ plate(tread, .0120, .0014, n=2), at(.088 * s, .0060, 0) @ turn('X', 90) @ plate(back, .0120, .0014, n=2), joint=foot)
    # Welt stitching, an instep strap and its buckle.
    p = np.array([(x * 1.0, z * .995) for x, z in outline])
    m.add(SADDLE, at(.088 * s, .0186, 0) @ tube(np.stack((p[:, 0], 0 * p[:, 0], p[:, 1]), -1), .0016, 6, closed=True), joint=foot)
    a = np.arange(40) / 40
    ring = np.stack(leather(a, np.full(40, 38 / 45)), -1)
    ring[:, [0, 2]] = (ring[:, [0, 2]] - (.088 * s, 0)) * 1.028 + (.088 * s, 0)
    m.add(BOOT, tube(ring, .0060, 8, closed=True, squash=.42), joint=shin)
    m.add(BRASS, at(.088 * s + s * .0590, ring[0][1], .010) @ turn('Y', 80 * s) @ plate(rect(.0200, .0190, .0030), .0030, .0010, [rect(.0120, .0110, .0015)], 2), joint=shin)


def glove(m, s):
    """White leather, palm towards the body and thumb to the front."""
    tag = 'L' if s > 0 else 'R'
    hand, hx, top = f'Glove.{tag}', ARM * s, .80
    # The right cuff slides back in the salute. The glove goes on below it.
    rows = np.array([.0380 if s > 0 else .0600, .0200, .0040, -.0080, -.0200, -.0320, -.0460, -.0600, -.0720, -.0810, -.0870, -.0905])
    front = np.array([.0290, .0320, .0290, .0275, .0300, .0345, .0375, .0385, .0385, .0370, .0320, .0200])
    thick = np.array([.0290, .0300, .0245, .0220, .0218, .0220, .0212, .0196, .0180, .0162, .0128, .0060])
    fine = np.linspace(0, len(rows) - 1, 40)
    index = np.arange(len(rows))
    R, F, K = (np.interp(fine, index, k) for k in (rows, front, thick))
    path = np.stack((np.full(40, hx), top + R, np.zeros(40)), -1)

    def radii(w, d):
        k = np.clip(np.searchsorted(rows[0] - R, d - 1e-6), 0, 39)
        wrinkle = .0016 * np.sin(d * 420 + 1.4 * np.cos(w)) * np.exp(-((d - .043) / .014) ** 2)
        # Knuckle pads on the back and the base of the thumb in the palm.
        back = -np.sin(w) * s
        ball_ = .0055 * np.exp(-((d - .066) / .018) ** 2) * np.clip(-back, 0, 1) * np.clip(np.cos(w), 0, 1)
        knuckles = .0022 * np.exp(-((d - .117) / .007) ** 2) * np.clip(back, 0, 1) * (.4 + .6 * np.cos(np.cos(w) * 9.2) ** 2)
        c, q = superellipse(w, 2.6)
        stretch = np.sqrt(np.maximum((c * c) + (q * q), 1e-9))
        return F[k] * stretch + wrinkle + ball_, K[k] * stretch + wrinkle + ball_ + knuckles
    palm, w, d = loft(path, radii, 40)
    into = smooth(.0230, .0020, d)
    palm.weights = {f'Forearm.{tag}': .8 * into, hand: 1 - .8 * into}
    m.add(GLOVE, palm)
    for name, (z, length, r) in FINGERS.items():
        first, second = f'{name}1.{tag}', f'{name}2.{tag}'
        t = np.concatenate((np.linspace(-.014, length - r, 34), length - r + r * np.sin(np.linspace(.2, 1, 7) * pi / 2)))
        y = top - KNUCKLE - t
        line = np.stack((np.full(len(t), hx), y, np.full(len(t), z)), -1)
        mid = .47 * length

        def radius(w, d, tip=t[-1], k=r, joint=mid):
            """Slim between the joints, with a knuckle over each one on the back of the hand and
            a crease below it in the palm."""
            e, back = d - .014, -np.sin(w) * s
            last = joint + .29 * tip
            base = k * np.interp(e / tip, [-.3, 0, .12, .28, .47, .62, .76, .90, 1], [1.02, 1.08, 1.0, .90, .97, .84, .88, .80, .74])
            base = base * np.sqrt(np.clip(1 - np.clip((e - (tip - .9 * k)) / (.9 * k), 0, 1) ** 2.1, 1e-6, 1))
            bone = sum(h * np.exp(-((e - q) / size) ** 2) for q, h, size in ((0, .0017, .0062), (joint, .0016, .0044), (last, .0009, .0034)))
            fold = sum(h * np.exp(-((e - q) / .0013) ** 2) for q, h in ((joint, .0011), (last, .0008), (.012, .0009)))
            width = base + .30 * bone
            return width, base * .96 + bone * np.clip(back, 0, 1) - fold * np.clip(-back, 0, 1)
        f, _, d = loft(line, radius, 18)
        a = smooth(-.010, .008, top - KNUCKLE - f.v[:, 1])
        b = smooth(mid - .006, mid + .006, top - KNUCKLE - f.v[:, 1])
        f.weights = {hand: 1 - a, first: a * (1 - b), second: a * b}
        m.add(GLOVE, f)
    a, b = np.array(PIVOTS[f'Thumb1.{tag}'][1]), np.array(PIVOTS[f'Thumb2.{tag}'][1])
    way = (b - a) / np.linalg.norm(b - a)
    knuckle = np.linalg.norm(b - a)
    t = np.concatenate((np.linspace(-.016, knuckle + .020, 20), knuckle + .020 + .0085 * np.sin(np.linspace(.25, 1, 6) * pi / 2)))
    bend = way + np.array((0, -.25, -.12)) * 0
    line = a + t[:, None] * bend

    def thumb(w, d):
        e = d - .016
        base = .0100 * np.interp(e, [-.016, 0, .015, knuckle, knuckle + .012, knuckle + .03], [.86, 1.12, .98, 1.02, .90, .78])
        base = base * np.sqrt(np.clip(1 - np.clip((e - (t[-1] - .0085)) / .0085, 0, 1) ** 2.2, 1e-6, 1))
        crease = -.0012 * np.exp(-((e - knuckle) / .0018) ** 2)
        return base + crease, base * 1.06 + crease
    f, _, d = loft(line, thumb, 18)
    e = d - .016
    one, two = smooth(-.012, .010, e), smooth(knuckle - .007, knuckle + .007, e)
    f.weights = {hand: 1 - one, f'Thumb1.{tag}': one * (1 - two), f'Thumb2.{tag}': one * two}
    m.add(GLOVE, f)
    # Three points stitched on the back, and a pearl button at the wrist.
    turn_ = np.linspace(-pi / 2 - 1.35, -pi / 2 + 1.35, 200)
    for lane in (.62, .02, -.58):
        p = []
        for q in np.linspace(-.032, -.074, 45):
            f, k = radii(turn_ * s, np.full(200, rows[0] - q))
            z = f * np.cos(turn_)
            order = np.argsort(z)
            at_z = lane * np.abs(z).max() * (.86 + .14 * (-q - .030) / .044)
            p.append((hx + s * np.interp(at_z, z[order], (k * -np.sin(turn_))[order]), top + q, at_z))
        # A low seam: eleven stitches, half sunk into the leather.
        stitch = .00105 + .00022 * np.cos(np.linspace(0, 11 * tau, len(p)))
        seam = tube(np.array(p) - (s * .00055, 0, 0), stitch, 8)
        seam.raised = True
        m.add(GLOVE, seam, joint=hand)
    m.add(IVORY, at(hx - s * .0236, top + .0010, 0) @ turn('Z', 90 * s) @ dome(.0048, .0026, 18, 4, .0006), joint=hand)


def build(out):
    still = at()
    crown, body = head(), chest()
    eyes = [iris(s) for s in (-1, 1)]
    occlude([(crown, still), *[(e, still) for e in eyes]], reach=.035, floor=.25, blockers=[(body, still)])
    occlude([(body, still)], reach=.045, floor=.25, blockers=[(crown, still)])
    key = winder()
    occlude([(key, still)], reach=.03, floor=.4)
    lids = [lid(s, upper) for s in (-1, 1) for upper in (True, False)]
    uniform = Model('Uniform')
    sew = tunic(uniform)
    skirt(uniform)
    for s in (1, -1):
        trouser(uniform, s)
        boot(uniform, s)
        glove(uniform, s)
    occlude([(uniform, still)], reach=.030, floor=.35)
    # Creases that open while the arm is up must not stay dark.
    moved = [m for _, m, _, _ in uniform.pieces if getattr(m, 'posed', None)]
    raised = Model('Raised')
    copies = [kit.Mesh(m.posed[sew.names.index('1.30') + 1], m.faces) for m in moved]
    raised.add(NAVY, *copies)
    occlude([(raised, still)], reach=.030, floor=.35, blockers=[(body, still)])
    for m, c in zip(moved, copies):
        m.shade = np.maximum(m.shade, c.shade)
    # Wool scatters light into its folds. Both sides of a seam have the same shade.
    cloth = [m for m in moved if hasattr(m, 'points')]
    points = np.concatenate([m.points for m in cloth])
    light = np.concatenate([.30 + .70 * m.shade for m in cloth])
    mean = np.bincount(points, light) / np.maximum(np.bincount(points), 1)
    for m in cloth:
        m.shade = mean[m.points]
    kit.write(out / 'clerk.glb', [uniform], joints(), sew.names)
    return [crown, body, key, *eyes, *lids]
