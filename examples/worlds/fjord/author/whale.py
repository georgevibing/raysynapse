# SPDX-License-Identifier: MIT
"""An adult humpback whale of 14 m, built from curves. Plain Python with numpy and scipy.

    python whale.py OUT_FOLDER [--quick]

Shape and marks follow what is known of Megaptera novaeangliae: a flat head with knobs, a wide lower jaw, throat grooves
from the chin to the navel, flippers a third as long as the body with a knobbed front edge, a small hooked fin on a hump
and notched flukes with a rough rear edge. It is no copy of a scan. In here x is forward, y left and z up, in metres."""
import os
import sys
import numpy as np
from scipy.interpolate import PchipInterpolator
from scipy.ndimage import gaussian_filter1d

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import Glb, fbm, mix, noise, smooth, tau

LENGTH, NOSE = 14., 6.2  # The jaw tip lies at x = NOSE.
PLEATS = 12              # On each side.
CROWN = .18              # Share of the half girth above the grooves, in the coordinate q.


def table(*rows):
    a = np.array(rows, float)
    return [PchipInterpolator(a[:, 0], a[:, k]) for k in range(1, a.shape[1])]


TOP, LOW, WIDE = table((0, -.010, -.045, .010), (.0012, .08, -.13, .12), (.004, .16, -.24, .24), (.012, .25, -.38, .42), (.03, .36, -.60, .66), (.06, .46, -.84, .88), (.10, .56, -1.04, 1.06),
                       (.15, .70, -1.20, 1.20), (.19, .84, -1.29, 1.25), (.25, 1.00, -1.40, 1.33), (.30, 1.12, -1.48, 1.42), (.36, 1.22, -1.52, 1.46),
                       (.42, 1.27, -1.47, 1.43), (.50, 1.25, -1.33, 1.30), (.58, 1.17, -1.12, 1.10), (.66, 1.02, -.89, .86), (.74, .81, -.67, .60),
                       (.82, .61, -.50, .37), (.90, .43, -.36, .21), (.95, .31, -.27, .15), (.975, .22, -.20, .12), (.99, .10, -.09, .05))
MIDDLE, = table((0, -.02), (.03, -.04), (.10, .02), (.19, .02), (.25, -.05), (.36, -.10), (.50, -.02), (.66, .06), (.82, .06), (1, .02))  # Height of the widest place.
LIP, = table((0, 90), (.012, 84), (.04, 76), (.09, 71), (.14, 73), (.175, 83), (.20, 100), (.225, 116), (1, 116))  # Mouth line, degrees from the top.
FOLD, = table((0, 100), (.012, 94), (.04, 86), (.09, 81), (.14, 83), (.175, 93), (.21, 104), (.26, 108), (.32, 112), (.40, 118), (.48, 128), (.56, 140), (.62, 142), (1, 142))


def eased(curve):
    """The same curve without corners."""
    x = np.linspace(0, 1, 2001)
    y = gaussian_filter1d(curve(x), 16, mode='nearest')
    return lambda s: np.interp(s, x, y)


LIP, FOLD = eased(LIP), eased(FOLD)


def round_(s, q):
    """Angle from the top, in radians, for the coordinate q: 0 top, 0.5 belly, 1 top again."""
    side = np.where(q <= .5, 1., -1.)
    k = np.where(q <= .5, q, 1 - q) * 2
    fold = np.radians(FOLD(s))
    # The crown spreads evenly, the grooves share the rest.
    below = np.clip((k - CROWN) / (1 - CROWN), 0, 1)
    wave = below + .012 * np.sin(below * np.pi) * noise(s * 9 + side * 3.3, below * 2.4, seed=5)
    a = np.where(k < CROWN, fold * k / CROWN, fold + (np.pi - fold) * wave)
    return a, side, k, below


def base(s, q):
    """The smooth body."""
    a, side, k, below = round_(s, q)
    top, low, wide, mid = TOP(s), LOW(s), WIDE(s), MIDDLE(s)
    c, d = np.cos(a), np.sin(a)
    head = smooth(.225, .15, s)
    lip = np.radians(LIP(s))
    # Flat on top of the head, round behind it, a slight keel along the tail.
    boxy = .78 + .22 * smooth(.02, .30, s)
    y = np.abs(d) ** boxy
    z = np.where(c > 0, (top - mid) * np.abs(c) ** mix(1.0, .82, head), -(mid - low) * np.abs(c) ** .92)
    # The upper jaw is narrower than the lower one and ends in a rim above the lip.
    upper = smooth(lip + .05, lip - .06, a) * head
    y = y * (1 - upper * (.13 + .10 * smooth(.10, .0, s)))
    tail = smooth(.62, .85, s)
    y = y * (1 - tail * .30 * np.abs(c) ** 2)
    x = NOSE - LENGTH * s - .11 * smooth(.055, .004, s) * upper  # The lower jaw sticks out in front.
    return np.stack([x, y * wide * side, mid + z], -1)


def frame(f, s, q, e=2e-4):
    ps = (f(np.clip(s + e, 0, .99), q) - f(np.clip(s - e, 0, .99), q)) / (np.clip(s + e, 0, .99) - np.clip(s - e, 0, .99))[..., None]
    pq = (f(s, (q + e) % 1) - f(s, (q - e) % 1)) / (2 * e)
    n = np.cross(pq, ps)
    n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    return ps, pq, n


def pleat(s, below, side):
    """Depth of the throat grooves from 0 to 1, for the shape and for the colours."""
    m = below * PLEATS
    i = np.floor(m + .5)                     # Number of the nearest groove.
    d = np.abs(m - i)
    first = .010 + .030 * noise(i * 3.7, side * 5.1, seed=2) + .055 * np.clip(1 - below * 3, 0, 1)
    last = .555 - .16 * np.clip(1 - below * 1.6, 0, 1) ** 1.5 + .05 * noise(i * 1.9, side * 7.7, seed=3)
    # Every fifth groove or so ends early.
    last = np.where((i.astype(int) * 7 + (side > 0) * 3) % 5 == 0, last * .72, last)
    on = smooth(first, first + .03, s) * smooth(last, last - .06, s) * (i > 0)
    return (np.exp(-(d / .115) ** 2) * .74 + np.exp(-(d / .30) ** 2) * .26) * on


EYE = (.2130, .128)  # s and q of the left eye. The right one is its mirror.


def eye_place(s, q):
    q = np.where(q > .5, 1 - q, q)
    return (s - EYE[0]) * LENGTH, (q - EYE[1]) * 8.6  # Metres along and round.


def rise(s, q):
    """What stands out from the smooth body and shows in the outline. Metres."""
    a, side, k, below = round_(s, q)
    h = -.052 * pleat(s, below, side) * smooth(0, .05, s)
    lip = np.radians(LIP(s))
    on = smooth(.232, .19, s) * smooth(.0, .008, s)
    h = h - .050 * on * np.exp(-((a - lip) / .045) ** 2) + .022 * on * np.exp(-((a - lip - .12) / .08) ** 2)
    # Ridge along the middle of the upper jaw, two hollows beside it, and the raised blowholes.
    head = smooth(.0, .03, s) * smooth(.20, .13, s)
    h = h + .035 * head * np.exp(-(a / .11) ** 2) - .020 * head * np.exp(-((a - .42) / .20) ** 2)
    h = h + .075 * np.exp(-((s - .183) / .013) ** 2 - (a / .24) ** 2) - .05 * np.exp(-((s - .186) / .005) ** 2 - ((a - .10) / .035) ** 2)
    # A swelling round the eye, the shoulder above the flipper, the hump, and knuckles along the tail.
    u, v = eye_place(s, q)
    h = h + .055 * np.exp(-(u / .30) ** 2 - (v / .20) ** 2)
    ring = np.hypot(u / 1.5, v * 1.15)
    h = h + .034 * np.exp(-((ring - .098) / .030) ** 2) - .05 * np.exp(-(ring / .062) ** 2)
    h = h + .06 * np.exp(-((s - .305) / .035) ** 2 - ((a - 1.85) / .42) ** 2)
    h = h + .13 * np.exp(-((s - .625) / .050) ** 2 - (a / .30) ** 2)
    h = h + .034 * smooth(.68, .74, s) * smooth(.95, .90, s) * np.exp(-(a / .13) ** 2) * (.4 + .6 * np.cos((s - .70) / .021 * np.pi) ** 2)
    return h + .014 * fbm(s * 7, np.cos(a) * 1.2 + 4, np.sin(a) * side * 1.2, octaves=2, seed=11)


def skin(s, q):
    """Fine relief for the normal map, metres, and where old scars are."""
    a, side, k, below = round_(s, q)
    px, py, pz = s * LENGTH, np.sin(a) * side * 1.3, np.cos(a) * 1.3
    h = np.zeros_like(px)
    # Folds behind the eye, round the flipper and along the flank. They run with the body and break up.
    warp = fbm(px * .9, py * .9, pz * .9, octaves=3, seed=21)
    fold = fbm(px * .8 + warp * 1.2, a * 5.5 + warp * 2.2, side * 2., octaves=3, seed=22, ridged=True)
    where = np.exp(-((s - .27) / .06) ** 2 - ((a - 1.55) / .55) ** 2) + .22
    h -= .012 * where * smooth(.25, .75, fold)
    ring = fbm(px * 3.4 + warp * 1.5, a * 1.5, side * 5., octaves=2, seed=23, ridged=True)
    h -= .0050 * smooth(.35, .85, ring) * (.35 + smooth(.45, .75, s))
    h += .0035 * fbm(px * 7, py * 7, pz * 7, octaves=4, seed=24)
    # Eyelids: folds that close round the ball.
    u, v = eye_place(s, q)
    r = np.hypot(u / 1.45, v)
    h -= .020 * np.exp(-((r - .078) / .012) ** 2) + .010 * np.exp(-((r - .120) / .012) ** 2) + .006 * np.exp(-((r - .165) / .014) ** 2)
    # Scratches and round scars where barnacles sat.
    marks = np.zeros_like(px)
    rng = np.random.default_rng(12)
    def offset(s0, q0):
        """Metres along and round from a point of the skin."""
        _, pq, _ = frame(base, np.array([s0]), np.array([q0]))
        return (s - s0) * LENGTH, ((q - q0 + .5) % 1 - .5) * float(np.linalg.norm(pq))
    for _ in range(95):
        s0, q0, turn = rng.uniform(.05, .93), rng.random(), rng.normal(0, .8)
        gap = rng.uniform(.0016, .0036)
        for line in range(rng.integers(1, 7)):  # Teeth and claws leave lines side by side.
            long, wide = rng.uniform(.10, .75), rng.uniform(.0028, .005)
            du, dv = offset(s0 + rng.normal(0, .002), (q0 + line * gap) % 1)
            x1, y1 = du * np.cos(turn) + dv * np.sin(turn), dv * np.cos(turn) - du * np.sin(turn) + .16 * du * du
            marks = np.maximum(marks, np.exp(-(y1 / wide) ** 2) * smooth(long / 2, long / 2 - .12, np.abs(x1)) * rng.uniform(.12, .6))
    for _ in range(85):
        s0, q0 = rng.uniform(.01, .6) if rng.random() < .8 else rng.uniform(.6, .97), rng.random()
        size, open_ = rng.uniform(.010, .030), rng.uniform(0, tau)
        du, dv = offset(s0, q0)
        r1 = np.hypot(du, dv)
        part = .35 + .65 * smooth(-.6, .6, np.cos(np.arctan2(dv, du) - open_))
        marks = np.maximum(marks, np.exp(-((r1 - size) / (size * .40)) ** 2) * part * rng.uniform(.15, .7))
    h -= .0025 * marks
    return h, marks


def paint(s, q, relief, marks):
    a, side, k, below = round_(s, q)
    px, py, pz = s * LENGTH, np.sin(a) * side * 1.3, np.cos(a) * 1.3
    g = pleat(s, below, side)
    broad = fbm(px * .55 + 3, py * .9, pz * .9, octaves=5, seed=31)
    torn = fbm(px * 1.9, py * 2.6, pz * 2.6, octaves=6, seed=32)
    fine = fbm(px * 9, py * 9, pz * 9, octaves=4, seed=33)
    # Black above. The throat and the belly are white with ragged edges, and black runs down between.
    belly = np.degrees(a) - mix(112, 128, smooth(.10, .34, s)) - 26 * smooth(.40, .62, s) - 24 * smooth(.62, .74, s)
    white = smooth(-.10, .10, belly / 60 + broad * .85 + torn * .55) * smooth(.80, .70, s + .06 * torn)
    white *= smooth(.0, .02, s) * (1 - .75 * smooth(.10, .28, torn + .25 * broad) * (belly < 34))
    specks = smooth(.20, .30, fine + .35 * torn) * smooth(-34, 6, belly) * smooth(.75, .6, s)
    white = np.clip(np.maximum(white, .55 * specks), 0, 1)
    dark = np.stack([.0150 + .010 * fine, .0195 + .012 * fine, .0255 + .014 * fine], -1) * (1 + 1.1 * smooth(.05, .30, broad)[..., None])
    pale = np.stack([.56 + .10 * fine, .575 + .10 * fine, .565 + .10 * fine], -1) * (1 - .22 * smooth(.0, .35, torn))[..., None]
    c = mix(dark, pale, white[..., None])
    # Grooves are darker inside, a little pink where the skin is white.
    c = c * (1 - .72 * g ** 1.3)[..., None] + (g ** 2 * white * .035)[..., None] * np.array([1.2, .8, .75])
    c = mix(c, np.array([.42, .43, .42]) * mix(.5, 1, white)[..., None], (marks * .62)[..., None])
    crease = smooth(.23, .19, s) * np.exp(-((a - np.radians(LIP(s))) / .05) ** 2)
    c = c * (1 - .7 * crease)[..., None]
    rough = .30 + .10 * white + .16 * marks + .10 * fine - .05 * g
    shade = (1 - .60 * g) * (1 - .55 * crease) * np.clip(1 + relief * 14, .6, 1)
    return np.clip(c, .004, 1), np.clip(rough, .16, .7), np.clip(shade, .15, 1)


def flat_normals(h, along, across):
    """A tangent space normal map from heights in metres on a grid. Rows run up in v, metres for each column and row."""
    n = np.stack([-np.gradient(h, axis=1) / along, -np.gradient(h, axis=0) / across, np.ones_like(h)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * .5 + .5


# ---- Fins ------------------------------------------------------------------------------------------------
CHORD, SWEEP, THICK = table((0, .84, 0, .30), (.08, .80, -.02, .245), (.2, .90, -.07, .215), (.33, .94, -.15, .180), (.45, .89, -.26, .150), (.58, .79, -.40, .125),
                            (.70, .67, -.57, .100), (.82, .52, -.78, .075), (.91, .37, -.98, .052), (.97, .20, -1.14, .030), (1, .03, -1.24, .006))
SPAN = 4.45
KNOBS = [(.20, .075), (.315, .085), (.41, .075), (.495, .070), (.57, .060), (.64, .058), (.705, .050), (.765, .046), (.82, .040), (.87, .034), (.915, .028), (.955, .022)]


def wing(front, back, thick, k):
    """A fin section. k from 0 to 1: rear edge, upper side, front edge, lower side."""
    a = k * tau
    c = (1 - np.cos(a)) / 2        # 0 at the rear edge, 1 at the front edge.
    x = 1 - c
    shape = 5 * (.2969 * np.sqrt(np.maximum(x, 0)) - .126 * x - .3516 * x ** 2 + .2843 * x ** 3 - .1015 * x ** 4)
    return back + (front - back) * c, shape * thick * np.sign(np.sin(a))


def flipper(t, k, side):
    """In its own frame: x forward, y outward, z up."""
    c, m, w = CHORD(t), SWEEP(t), THICK(t)
    bump = np.zeros_like(t)
    for at, size in KNOBS:
        bump = bump + size * np.exp(-((t - at - .004 * side) / (.011 + .06 * size)) ** 2)
    rear = m - .62 * c + .020 * noise(t * 34, side * 3., seed=7) * smooth(0, .3, t)
    x, z = wing(m + .38 * c + bump, rear, w * (1 + 1.5 * bump), k)
    blend = (1 - np.clip(t / .10, 0, 1)) ** 2  # The foot widens into the shoulder.
    return np.stack([m + (x - m) * (1 + .30 * blend), t * SPAN, z * (1 + 1.3 * blend) - .34 * t ** 2], -1)


LEAD, REAR, HEAVY = table((0, .80, -.40, .36), (.05, .72, -.60, .33), (.12, .58, -.77, .25), (.25, .30, -.90, .150), (.40, .00, -.985, .108), (.55, -.32, -1.06, .080),
                          (.70, -.66, -1.17, .058), (.82, -.97, -1.31, .040), (.91, -1.25, -1.46, .026), (.97, -1.47, -1.585, .014), (1, -1.63, -1.66, .004))
HALF, STOCK = 2.36, NOSE - LENGTH + .40


def fluke(t, k):
    """Both flukes at once, t from -1 (right) to 1 (left)."""
    r = np.abs(t)
    rough = (.052 * fbm(t * 17, 2., octaves=3, seed=8) + .034 * noise(t * 62, 4., seed=9) + .014 * noise(t * 150, 6., seed=10)) * smooth(.02, .12, r) * smooth(1, .9, r)
    x, z = wing(LEAD(r), REAR(r) + rough, HEAVY(r), k)
    return np.stack([x + STOCK, t * HALF, z + .02 - .20 * smooth(.1, 1, r) ** 1.5], -1)


def hook(h, k):
    """The small fin on the back. h from 0 at its foot to 1 at the tip."""
    front = .95 - 1.42 * h ** .62
    back = np.minimum(-.30 - .04 * h - .16 * h ** 3, front - .008)
    x, y = wing(front, back, .20 * (1 - h) ** 1.2 + .010 + .22 * (1 - h) ** 6, k)
    return np.stack([x + NOSE - LENGTH * .640, y, .98 + .44 * h ** .92 - .30 * smooth(.30, 0, h) ** 2 - .10 * (x + .2) * (1 - h)], -1)


# ---- Putting it together ---------------------------------------------------------------------------------
JOINTS = [('Root', None, (1.4, 0, 0)), ('Head', 'Root', (2.6, 0, .1)), ('Jaw', 'Head', (3.3, 0, -.2)), ('Loin', 'Root', (.1, 0, 0)), ('Tail1', 'Loin', (-1.4, 0, .05)),
          ('Tail2', 'Tail1', (-2.8, 0, .06)), ('Tail3', 'Tail2', (-4.1, 0, .06)), ('Tail4', 'Tail3', (-5.3, 0, .05)), ('Fluke', 'Tail4', (-6.6, 0, .03))]
for tag, one in (('L', 1), ('R', -1)):
    JOINTS += [('Fluke' + tag + '1', 'Fluke', (-7.2, .45 * one, .02)), ('Fluke' + tag + '2', 'Fluke' + tag + '1', (-7.7, 1.45 * one, -.05))]
SPINE = ['Head', 'Root', 'Loin', 'Tail1', 'Tail2', 'Tail3', 'Tail4', 'Fluke']
ROOT_AT, OUTWARD, FORWARD = np.array([1.95, 1.12, -.72]), np.array([-.30, .90, -.31]), np.array([.93, .33, -.05])
OUTWARD = OUTWARD / np.linalg.norm(OUTWARD)
FORWARD = FORWARD - OUTWARD * (FORWARD @ OUTWARD)
FORWARD = FORWARD / np.linalg.norm(FORWARD)
UPWARD = np.cross(FORWARD, OUTWARD)


def place_flipper(p, side):
    q = ROOT_AT + p[..., :1] * FORWARD + (p[..., 1:2] - .22) * OUTWARD + p[..., 2:] * UPWARD
    return q * np.array([1, side, 1])


for tag, one in (('L', 1), ('R', -1)):
    for number, t in ((1, .05), (2, .34), (3, .64)):
        at = place_flipper(np.array([float(SWEEP(t)), t * SPAN, -.34 * t * t]), one)
        JOINTS.append((f'Flipper{tag}{number}', f'Flipper{tag}{number - 1}' if number > 1 else 'Root', tuple(at)))
NAMES = [n for n, _, _ in JOINTS]
AT = {n: np.array(p) for n, _, p in JOINTS}


def spine_weights(x):
    w = np.zeros((len(x), len(NAMES)))
    left = np.ones(len(x))
    for a, b in zip(SPINE, SPINE[1:]):
        joint, d = (AT['Head'][0], .75) if a == 'Head' else (AT[b][0], .62)
        next_ = smooth(joint + d, joint - d, x)
        w[:, NAMES.index(a)] += left * (1 - next_)
        left = left * next_
    w[:, NAMES.index(SPINE[-1])] += left
    return w


def flipper_weights(t, tag):
    w = np.zeros((t.size, len(NAMES)))
    a, b, foot = smooth(.24, .44, t).ravel(), smooth(.52, .76, t).ravel(), smooth(.10, .0, t).ravel() * .8
    w[:, NAMES.index('Root')] = foot
    for number, share in enumerate(((1 - foot) * (1 - a), a * (1 - b), a * b), 1):
        w[:, NAMES.index(f'Flipper{tag}{number}')] = share
    return w


def sheet(rows, cols):
    """Triangles of a grid of rows by cols points."""
    i, j = np.meshgrid(np.arange(rows - 1), np.arange(cols - 1), indexing='ij')
    a, b, c, d = i * cols + j, i * cols + j + 1, (i + 1) * cols + j, (i + 1) * cols + j + 1
    return np.concatenate([np.stack([a, c, b], -1).reshape(-1, 3), np.stack([b, c, d], -1).reshape(-1, 3)])


class Part:
    def __init__(self):
        self.p, self.n, self.uv, self.w, self.t, self.c, self.count = [], [], [], [], [], [], 0

    def add(self, p, n, uv, w, tri, colour=(1, 1, 1)):
        g = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
        if (g * n[tri[:, 0]]).sum() < 0:
            tri = tri[:, ::-1]
        tri = tri[np.linalg.norm(g, axis=1) > 1e-10]
        self.p.append(p), self.n.append(n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)), self.uv.append(uv), self.w.append(w), self.t.append(tri + self.count)
        self.c.append(np.broadcast_to(colour, (len(p), 3)))
        self.count += len(p)

    def put(self, glb, name, material):
        p, n, uv = np.concatenate(self.p), np.concatenate(self.n), np.concatenate(self.uv)
        turn = lambda v: np.stack([v[:, 0], v[:, 2], -v[:, 1]], 1)
        glb.mesh(name, material, turn(p), np.concatenate(self.t), turn(n), np.stack([uv[:, 0], 1 - uv[:, 1]], 1), np.concatenate(self.c), np.concatenate(self.w))


def loft_normals(f, a, b, e=1e-3):
    n = np.cross(f(a + e, b) - f(a - e, b), f(a, b + e) - f(a, b - e))
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)


def outward(p, n):
    """Normals of a fin that point away from the middle of its sections."""
    middle = p[:, :-1].mean(1, keepdims=True)
    return np.where(((p - middle) * n).sum(-1, keepdims=True) < 0, -n, n)


def rear_edge(n):
    """Both sides keep their own direction up to the thin rear edge. A rounded one of a centimetre is less than a pixel wide and
    glitters where the skin is wet."""
    n[:, :3], n[:, -3:] = n[:, 3:4], n[:, -4:-3]


def seat(surface, u0, v0, size, radii, lifts, m, rng, uneven=.12):
    """A small growth whose foot lies on the skin. surface takes two coordinates and gives points. radii and lifts, the
    latter in metres, run from the foot to the middle. Returns points, normals, triangles and the coordinates."""
    e = 1e-3
    du = (surface(u0 + e, v0) - surface(u0 - e, v0)) / (2 * e)
    dv = (surface(u0, v0 + e) - surface(u0, v0 - e)) / (2 * e)
    a = np.linspace(0, tau, m, endpoint=False) + rng.random()
    R, A = np.meshgrid(radii, a, indexing='ij')
    wide = size * R * (1 + uneven * np.sin(A * 2 + rng.random() * 6) + .5 * uneven * np.sin(A * 3 + rng.random() * 6))
    u, v = u0 + wide * np.cos(A) / np.linalg.norm(du), v0 + wide * np.sin(A) / np.linalg.norm(dv)
    p = surface(u, v)
    n = np.cross(surface(u + e, v) - surface(u - e, v), surface(u, v + e) - surface(u, v - e))
    n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    out = p.reshape(-1, 3) + (n * np.asarray(lifts)[:, None, None]).reshape(-1, 3)
    i, j = np.meshgrid(np.arange(len(radii) - 1), np.arange(m), indexing='ij')
    a, b, c, d = i * m + j, i * m + (j + 1) % m, (i + 1) * m + j, (i + 1) * m + (j + 1) % m
    tri = np.concatenate([np.stack([a, b, c], -1).reshape(-1, 3), np.stack([b, d, c], -1).reshape(-1, 3)])
    face = np.cross(out[tri[:, 1]] - out[tri[:, 0]], out[tri[:, 2]] - out[tri[:, 0]])
    sum_ = np.zeros_like(out)
    for k in range(3):
        np.add.at(sum_, tri[:, k], face)
    sum_ /= np.maximum(np.linalg.norm(sum_, axis=1, keepdims=True), 1e-12)
    sum_[-m:] = sum_[-m:].mean(0)
    return out, n.reshape(-1, 3), sum_, tri, u, v


def barnacle(part, surface, u0, v0, size, weights, rng, way):
    """A little volcano with an open mouth. way points out of the skin."""
    tall = size * rng.uniform(.6, 1.05)
    p, n, own, tri, *_ = seat(surface, u0, v0, size, [1.25, 1., .84, .62, .46, .30, 0], tall * np.array([-.12, .06, .52, .96, 1., .50, .34]), 9, rng, .10)
    if (n @ way).mean() < 0:  # The coordinates run the other way round here.
        lifted = tall * np.repeat(np.array([-.12, .06, .52, .96, 1., .50, .34]), 9)[:, None]
        p = p - 2 * n * lifted
        face = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
        own = np.zeros_like(p)
        for k in range(3):
            np.add.at(own, tri[:, k], face)
        own /= np.maximum(np.linalg.norm(own, axis=1, keepdims=True), 1e-12)
        n = -n
    own = np.where((own * n).sum(1, keepdims=True) < -.2, -own, own)
    shade = np.repeat(np.array([.55, .75, .95, 1, .9, .30, .12]), 9)[:, None] * rng.uniform(.75, 1)
    part.add(p, own, np.tile(CRUST, (len(p), 1)), np.tile(weights, (len(p), 1)), tri, shade)


# Rows of the picture of the fins, from the bottom: left flipper upper and lower, right one upper and lower, flukes upper and lower.
STRIPS, EDGE = 6, .06
CRUST = np.array([.985, 1.5 / STRIPS])  # A plain spot for barnacles.


def fin_uv(t, k, strip):
    c = (1 - np.cos(k * tau)) / 2
    return np.stack([.01 + .95 * t, (strip + EDGE + (1 - 2 * EDGE) * c) / STRIPS], -1)


def body_part(g, size):
    s, q = (np.arange(size) + .5) / size * .99, (np.arange(size // 2) + .5) / (size // 2)
    S, Q = np.meshgrid(s, q)
    ps, pq, _ = frame(base, S, Q)
    fine, marks = skin(S, Q)
    colour, rough, shade = paint(S, Q, fine, marks)
    normal = flat_normals(rise(S, Q) + fine, np.maximum(np.linalg.norm(ps, axis=-1), 1.) * .99 / size, np.maximum(np.linalg.norm(pq, axis=-1), .6) / (size // 2))
    look = g.material('Body', base=g.image(colour[::-1], colour=True, quality=90), normal=g.image(normal[::-1], quality=94),
                      orm=g.image(np.dstack([shade, rough, np.zeros_like(rough)])[::-1][::2, ::2], quality=88))
    # Rings close together at the head, where the outline turns fast. Columns follow the grooves.
    rings = np.concatenate([[0, .0008, .0025, .005, .0085, .013], np.linspace(.018, .235, 58), np.linspace(.242, .60, 58), np.linspace(.607, .99, 46)])
    half = np.concatenate([np.linspace(0, CROWN, 41)[:-1], CROWN + (1 - CROWN) * np.linspace(0, 1, PLEATS * 6 + 1)]) / 2
    S, Q = np.meshgrid(rings, np.concatenate([half, 1 - half[::-1][1:]]), indexing='ij')
    p = base(S, Q)
    _, _, n = frame(base, S, Q)
    n[0] = [1, 0, 0]
    p = p + n * rise(S, Q)[..., None]
    p[:, -1] = p[:, 0]
    n[:, -1] = n[:, 0] = [0, 0, 0]
    n[:, 0] = n[:, -1] = n[:, 1] + n[:, -2]
    w = spine_weights(p[..., 0].ravel())
    a, *_ = round_(S, Q)
    jaw = (smooth(.235, .16, S) * smooth(np.radians(LIP(S)) - .02, np.radians(LIP(S)) + .06, a)).ravel()
    w[:, NAMES.index('Jaw')] = w[:, NAMES.index('Head')] * jaw
    w[:, NAMES.index('Head')] *= 1 - jaw
    part = Part()
    part.add(p.reshape(-1, 3), n.reshape(-1, 3), np.stack([S / .99, Q], -1).reshape(-1, 2), w, sheet(*S.shape))
    return look, part


def fin_picture(g, size):
    wide, tall = size, size // 2
    colour, relief, rough, shade = np.zeros((tall, wide, 3)), np.zeros((tall, wide)), np.full((tall, wide), .34), np.ones((tall, wide))
    for strip in range(STRIPS):
        r0, r1 = round(strip * tall / STRIPS), round((strip + 1) * tall / STRIPS)
        c, t = np.meshgrid(np.clip(((np.arange(r1 - r0) + .5) / (r1 - r0) - EDGE) / (1 - 2 * EDGE), 0, 1), np.clip(((np.arange(wide) + .5) / wide - .01) / .95, 0, 1), indexing='ij')
        lower, t2 = strip % 2 == 1, t * 2 - 1
        x, y, z = (t * SPAN, c * CHORD(t), (strip // 2) * 7. + lower * .4) if strip < 4 else (t2 * HALF, c * 1.1, 40. + lower * 5)
        torn, broad = fbm(x * 1.9, y * 2.6, z, octaves=6, seed=41), fbm(x * .7, y * 1.1, z + 3, octaves=4, seed=42)
        fine = fbm(x * 10, y * 10, z, octaves=4, seed=43)
        lines = fbm(x * 1.2 + torn, y * 9 + broad * 2, z, octaves=3, seed=44, ridged=True)
        if strip < 4:  # Mostly white, black at the shoulder and in torn patches along the rear edge.
            black = np.maximum(smooth(.30, .10, t + torn * .55), smooth(.02, .22, torn + .35 * broad - .10 - .55 * (c - .30) - (.12 if lower else 0)))
            black = np.maximum(black, .85 * smooth(.26, .36, fine + torn * .8))
        elif lower:    # Flukes: dark below, with a few torn white marks near the tips and the rear edge. Black above.
            r = np.abs(t2)
            rim = smooth(.02, .20, c + torn * .22 + fine * .10) * smooth(1, .90, r + torn * .08)
            tips, rear = smooth(.42, .72, r) * smooth(.80, .35, c), smooth(.42, .12, c) * smooth(.10, .30, r)
            black = 1 - rim * smooth(.33, .50, torn * .95 + .25 * broad + .22 * fine + .26 * tips + .22 * rear)
        else:
            black = 1 - .5 * smooth(.24, .36, torn + broad * .5)
        dark = np.stack([.016 + .011 * fine, .0205 + .012 * fine, .027 + .014 * fine], -1)
        pale = np.stack([.57 + .13 * fine, .58 + .13 * fine, .57 + .13 * fine], -1) * (1 - .25 * smooth(.05, .4, broad))[..., None]
        colour[r0:r1] = mix(pale, dark, black[..., None])
        rough[r0:r1] = .30 + .12 * (1 - black) + .10 * fine
        if strip < 4:  # Thick and round in front, thin behind, and in the shade of the body at its root.
            shade[r0:r1] = (1 - .66 * smooth(.62, .02, c + .12 * torn)) * (1 - .70 * smooth(.24, .02, t)) * (1 - .30 * smooth(.90, 1, c)) * (.85 if lower else 1)
        nicks = np.zeros_like(fine)
        rng = np.random.default_rng(60 + strip)
        for _ in range(26):  # Sets of fine lines side by side, from teeth and from other whales.
            t0, c0, turn, long, gap = rng.random(), rng.uniform(.1, .9), rng.normal(.9, .5), rng.uniform(.15, .8), rng.uniform(.010, .022)
            du, dv = (t - t0) * (SPAN if strip < 4 else 2 * HALF), (c - c0) * .9
            x1, y1 = du * np.cos(turn) + dv * np.sin(turn), dv * np.cos(turn) - du * np.sin(turn) + .2 * du * du
            for line in range(rng.integers(1, 6)):
                nicks = np.maximum(nicks, np.exp(-((y1 - line * gap) / .0032) ** 2) * smooth(long / 2, long / 2 - .1, np.abs(x1)) * rng.uniform(.15, .8))
        colour[r0:r1] = mix(colour[r0:r1], np.array([.34, .35, .35]), (nicks * .55 * black)[..., None]) * (1 - .35 * nicks * (1 - black))[..., None]
        relief[r0:r1] = .0022 * fine - .0010 * smooth(.45, .9, lines) - .0012 * nicks
        spot = slice(int(wide * .97), wide)
        colour[r0:r1, spot] = [.020, .025, .032] if strip % 2 == 0 else [.46, .43, .35]
        rough[r0:r1, spot], relief[r0:r1, spot] = (.32 if strip % 2 == 0 else .62), 0
    normal = flat_normals(relief, SPAN / .95 / wide, .95 / (1 - 2 * EDGE) / (tall / STRIPS))
    return g.material('Fins', base=g.image(np.clip(colour, .004, 1)[::-1], colour=True, quality=90), normal=g.image(normal[::-1], quality=92),
                      orm=g.image(np.dstack([shade, rough, np.zeros_like(rough)])[::-1][::2, ::2], quality=86))


def fin_shapes(part):
    for number, (tag, one) in enumerate((('L', 1), ('R', -1))):
        T, K = np.meshgrid(np.concatenate([np.linspace(0, .12, 8)[:-1], np.linspace(.12, .97, 104), [.982, .992, 1]]), np.linspace(0, 1, 37), indexing='ij')
        f = lambda a, b: place_flipper(flipper(np.clip(a, 0, 1), b % 1, one), one)
        p, n = f(T, K), loft_normals(f, T, K)
        n = outward(p, n)
        rear_edge(n)
        n[-1] = OUTWARD * np.array([1, one, 1])
        w = flipper_weights(T, tag).reshape(*T.shape, -1)
        for lower in (0, 1):  # The seam between two rows of the picture runs along both edges.
            cut = slice(18 * lower, 19 + 18 * lower)
            part.add(p[:, cut].reshape(-1, 3), n[:, cut].reshape(-1, 3), fin_uv(T[:, cut], K[:, cut], number * 2 + lower).reshape(-1, 2), w[:, cut].reshape(-1, len(NAMES)), sheet(len(T), 19))
    T, K = np.meshgrid(np.concatenate([-np.linspace(0, 1, 61)[::-1] ** .9, np.linspace(0, 1, 61)[1:] ** .9]), np.linspace(0, 1, 33), indexing='ij')
    f = lambda a, b: fluke(np.clip(a, -1, 1), b % 1)
    p, n = f(T, K), loft_normals(f, T, K)
    n = outward(p, n)
    rear_edge(n)
    y = p[..., 1]
    w = np.zeros((*T.shape, len(NAMES)))
    a, b = smooth(.15, .75, np.abs(y)), smooth(1.05, 1.85, np.abs(y))
    w[..., NAMES.index('Fluke')] = 1 - a
    for tag, one in (('L', 1), ('R', -1)):
        w[..., NAMES.index(f'Fluke{tag}1')], w[..., NAMES.index(f'Fluke{tag}2')] = (y * one > 0) * a * (1 - b), (y * one > 0) * a * b
    for lower in (0, 1):
        cut = slice(16 * lower, 17 + 16 * lower)
        part.add(p[:, cut].reshape(-1, 3), n[:, cut].reshape(-1, 3), fin_uv((T[:, cut] + 1) / 2, K[:, cut], 4 + lower).reshape(-1, 2), w[:, cut].reshape(-1, len(NAMES)), sheet(len(T), 17))
    T, K = np.meshgrid(np.linspace(0, 1, 15), np.linspace(0, 1, 25), indexing='ij')
    p, n = hook(T, K % 1), loft_normals(lambda a, b: hook(np.clip(a, 0, 1), b % 1), T, K)
    n = outward(p, n)
    rear_edge(n)
    n[-1] = [0, 0, 1]
    part.add(p.reshape(-1, 3), n.reshape(-1, 3), np.stack([.3 + .1 * T, (4.3 + .2 * (1 - np.cos(K * tau))) / STRIPS], -1).reshape(-1, 2), spine_weights(p[..., 0].ravel()), sheet(*T.shape))


def on_body(s, q):
    s, q = np.array([s]), np.array([q % 1])
    _, _, n = frame(base, s, q)
    p = base(s, q) + n * rise(s, q)[..., None]
    w = spine_weights(p[:, 0])[0]
    a, *_ = round_(s, q)
    lip = np.radians(LIP(s))
    j = float((smooth(.235, .16, s) * smooth(lip - .02, lip + .06, a))[0])
    w[NAMES.index('Jaw')], w[NAMES.index('Head')] = w[NAMES.index('Head')] * j, w[NAMES.index('Head')] * (1 - j)
    return p[0], n[0], w


def q_of(s, degrees, side):
    """The coordinate for an angle from the top."""
    fold = float(FOLD(s))
    k = CROWN * degrees / fold if degrees < fold else CROWN + (1 - CROWN) * (degrees - fold) / (180 - fold)
    return k / 2 if side > 0 else 1 - k / 2


def on_skin(s, q):
    s, q = np.clip(np.asarray(s, float), .0005, .98), np.asarray(q, float) % 1
    _, _, n = frame(base, s, q)
    return base(s, q) + n * rise(s, q)[..., None]


def knob(part, s0, q0, size, tall, rng):
    """A bump whose foot follows the skin and that carries the colours of the skin. Its top is a little rough."""
    r, m = np.array([1.75, 1.45, 1.2, .98, .76, .54, .30, 0]), 18
    _, way, weights = on_body(s0, q0)
    p, n, _, tri, s, q = seat(on_skin, s0, q0, size, r, np.zeros(len(r)), m, rng)
    n = n * np.sign((n @ way).mean())
    push = n * .4 + way
    push /= np.linalg.norm(push, axis=1, keepdims=True)
    lift = tall * np.exp(-(r / .86) ** 2.2)
    lift[0] = -.006
    grain = noise(p[:, 0] * 60, p[:, 1] * 60, p[:, 2] * 60, seed=6) * np.repeat(smooth(1.1, .5, r), m)
    grain[-m:] = grain[-m:].mean()
    p = p + push * (np.repeat(lift, m) + grain * .007)[:, None]
    face = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
    own = np.zeros_like(p)
    for k in range(3):
        np.add.at(own, tri[:, k], face)
    own[-m:] = own[-m:].sum(0)
    own /= np.maximum(np.linalg.norm(own, axis=1, keepdims=True), 1e-12)
    own = own * np.sign((own * push).sum(1, keepdims=True))
    blend = np.repeat(np.array([0, .25, .7, 1, 1, 1, 1, 1]), m)[:, None]
    normal = n * (1 - blend) + own * blend
    part.add(p, normal / np.linalg.norm(normal, axis=1, keepdims=True), np.stack([np.clip(s, 0, .98) / .99, q], -1).reshape(-1, 2), np.tile(weights, (len(p), 1)), tri)


def growth(part, skin_part):
    """Knobs on the head, in rows, and barnacles where they settle on real whales: chin, flipper edges and flukes."""
    rng = np.random.default_rng(3)
    knobs = [(s, 0, 1) for s in (.016, .036, .058, .081, .104, .127, .149)]
    for side in (1, -1):
        knobs += [(s, d, side) for s, d in ((.022, 34), (.045, 30), (.070, 27), (.096, 25), (.121, 24), (.146, 24))]
        knobs += [(s, float(LIP(s)) - 18, side) for s in (.014, .034, .056, .079, .102, .125, .148, .168)]
        knobs += [(s, float(LIP(s)) + 17, side) for s in (.010, .026, .046, .068, .091, .114, .138)]
        knobs += [(s, d, side) for s, d in ((.010, 128), (.021, 144), (.016, 163), (.034, 122))]
    for s, d, side in knobs:
        s, q = max(s + rng.normal(0, .003), .008), q_of(s, d + rng.normal(0, 2.2), side)
        size = rng.uniform(.046, .070)
        knob(skin_part, s, q, size, size * rng.uniform(.52, .68), rng)
        if rng.random() < .40:  # Some carry guests.
            at, n, w = on_body(s, q)
            top = lambda a, b, c=at + n * size * .50: on_skin(a, b) - at + c
            for _ in range(rng.integers(1, 4)):
                barnacle(part, top, s + rng.normal(0, .0012), q + rng.normal(0, .0016), rng.uniform(.010, .018), w, rng, n)

    def cluster(surface, u, v, su, sv, count, big, weights, way):
        """Barnacles sit shoulder to shoulder, large ones in the middle."""
        done = []
        for _ in range(count * 6):
            a, b = rng.normal(0, 1), rng.normal(0, 1)
            r = big * rng.uniform(.45, 1) * (1 - .22 * min(np.hypot(a, b), 2))
            p = surface(np.array(u + a * su), np.array(v + b * sv))
            if all(np.linalg.norm(p - o) > (r + k) * .92 for o, k in done):
                done.append((p, r))
                barnacle(part, surface, u + a * su, v + b * sv, r, weights(u + a * su, v + b * sv), rng, way(u + a * su, v + b * sv))
            if len(done) >= count:
                break
    skin_weight, skin_way = lambda s, q: on_body(float(np.clip(s, .001, .98)), float(q))[2], lambda s, q: on_body(float(np.clip(s, .001, .98)), float(q))[1]
    for s, d, side, count, big in ((.016, 150, 1, 26, .034), (.018, 146, -1, 22, .034), (.030, 174, 1, 20, .036), (.012, 118, 1, 12, .028), (.034, 124, -1, 12, .030), (.055, 150, 1, 8, .026),
                                   (.052, 158, -1, 9, .028), (.196, 124, 1, 6, .024), (.12, 104, -1, 6, .022), (.33, 152, -1, 6, .024)):
        cluster(on_skin, s, q_of(s, d, side), .0052, .0095, count, big, skin_weight, skin_way)
    for tag, one in (('L', 1), ('R', -1)):
        f = lambda a, b: place_flipper(flipper(np.clip(np.asarray(a, float), 0, 1), np.asarray(b, float), one), one)
        middle = lambda t: place_flipper(np.array([float(SWEEP(t)) - .1 * float(CHORD(t)), t * SPAN, -.34 * t * t]), one)
        for t, big in KNOBS:
            cluster(f, t, .5, .0052, .022, int(4 + 60 * big), .014 + .24 * big, lambda a, b: flipper_weights(np.array([np.clip(a, 0, 1)]), tag)[0], lambda a, b: f(a, b) - middle(float(np.clip(a, 0, 1))))
        w = np.zeros(len(NAMES))
        w[NAMES.index(f'Fluke{tag}2')] = 1
        g = lambda a, b: fluke(np.clip(np.asarray(a, float), -1, 1), np.asarray(b, float))
        for t, count in ((.97, 9), (.90, 6), (.82, 4)):
            cluster(g, one * t, .5, .010, .020, count, .024, lambda a, b: w, lambda a, b: np.array([.8, .3 * one, (.5 - b) * 6]))


def build(out, size):
    g = Glb()
    coat, skin_part = body_part(g, size)
    look, part = fin_picture(g, size * 2 // 3), Part()
    fin_shapes(part)
    growth(part, skin_part)
    skin_part.put(g, 'Body', coat)
    part.put(g, 'Fins', look)
    part = Part()
    for side in (1, -1):  # The eyes: a dark wet ball that sits under the lids.
        at, n, w = on_body(EYE[0], EYE[1] if side > 0 else 1 - EYE[1])
        a, b = np.meshgrid(np.linspace(0, np.pi, 13), np.linspace(0, tau, 25), indexing='ij')
        ball = np.stack([np.sin(a) * np.cos(b), np.sin(a) * np.sin(b), np.cos(a)], -1).reshape(-1, 3)
        part.add(at - n * .040 + ball * .076 * np.array([1.15, 1, 1]), ball, np.zeros((len(ball), 2)), np.tile(w, (len(ball), 1)), sheet(13, 25))
    part.put(g, 'Eyes', g.material('Eyes', (.012, .009, .007), .08))
    g.skeleton([(n, p, (x, z, -y)) for n, p, (x, y, z) in JOINTS])
    g.save(os.path.join(out, 'whale.glb'))


if __name__ == '__main__':
    os.makedirs(sys.argv[1], exist_ok=True)
    build(sys.argv[1], 384 if '--quick' in sys.argv else 1536)
