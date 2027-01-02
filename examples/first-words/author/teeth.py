# SPDX-License-Identifier: MIT
"""Two rows of teeth with their gums, for a mouth that is seen from close by while it talks. body.py calls it.

Millimetres, +Y up, +Z out of the mouth. Every tooth has its own place in one picture, so shade can be baked for it.
"""
import numpy as np

# From the middle to the back: width along the row, height of the crown, depth, kind.
UPPER = ((8.4, 9.8, 6.4, "front"), (6.7, 8.6, 5.6, "front"), (7.6, 9.6, 7.4, "corner"), (7.0, 8.0, 8.4, "side"), (6.8, 7.4, 8.4, "side"), (9.8, 6.8, 9.6, "side"))
LOWER = ((5.3, 8.4, 5.4, "front"), (5.9, 8.6, 5.6, "front"), (6.8, 9.6, 6.8, "corner"), (7.0, 8.0, 7.4, "side"), (7.1, 7.4, 7.8, "side"), (10.6, 6.6, 9.4, "side"))
# How a crown changes from its edge (0) to the gum (1) and a little under it: height, width, depth, how far its front lies out.
RINGS = {
    "front": ((0, .90, .20, -.55), (.07, .955, .27, -.32), (.28, 1, .46, 0), (.62, .94, .78, .08), (1.12, .74, 1, -.75)),
    "corner": ((0, .34, .26, -.70), (.12, .72, .40, -.36), (.32, 1, .66, .06), (.64, .93, .92, .16), (1.12, .72, 1, -.70)),
    "side": ((0, .72, .62, -1.1), (.16, .93, .88, -.35), (.55, 1, 1, 0), (1.12, .80, .92, -.80))}
CELLS = 12  # Teeth in a row of the picture. Each row of teeth takes .3 of its height, each gum .2.


def dentition(middle, front, seed=5):
    """middle: height of the line between the lips. front: how far out the upper front teeth stand."""
    random = np.random.default_rng(seed)
    P, UV, T, low = [], [], [], []

    def grid(points, uv, lower, close=False):  # Rows of points, joined. close: a last point that shuts the first row.
        rows, columns = points.shape[:2]
        first = sum(map(len, P))
        P.append(points.reshape(-1, 3)), UV.append(uv.reshape(-1, 2)), low.append(np.full(rows * columns, lower))
        for r in range(rows - 1):
            for c in range(columns - 1):
                a = first + r * columns + c
                T.extend([(a, a + 1, a + columns), (a + 1, a + columns + 1, a + columns)])
        if close:
            P.append(points[0, :-1].mean(0)[None]), UV.append(uv[0].mean(0)[None]), low.append(np.full(1, lower))
            T.extend([(first + c + 1, first + c, first + rows * columns) for c in range(columns - 1)])

    for lower, sizes in ((False, UPPER), (True, LOWER)):
        up = -1 if lower else 1  # Towards the gum.
        wide, long_ = (27.0, 39.0) if not lower else (24.8, 37.0)
        out = front - (2.9 if lower else 0)
        edge = middle + (.55 if lower else -1.7)
        angles = np.linspace(0, np.pi / 2, 400)
        arc = np.column_stack([wide * np.sin(angles), out - long_ * (1 - np.cos(angles))])
        gone = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(arc, axis=0), axis=1))])
        necks = []
        for side in (1, -1):
            s = 0
            for k, (w, h, d, kind) in enumerate(sizes):
                here = np.array([np.interp(s + w / 2, gone, arc[:, i]) for i in (0, 1)])
                ahead = np.array([np.interp(s + w / 2 + 1, gone, arc[:, i]) for i in (0, 1)]) - here
                along = ahead / np.linalg.norm(ahead)
                turn = np.radians(random.normal(0, 1.6))
                along = np.array([along[0] * np.cos(turn) - along[1] * np.sin(turn), along[0] * np.sin(turn) + along[1] * np.cos(turn)])
                away = np.array([-along[1], along[0]])  # Out of the mouth.
                here = here + away * random.normal(0, .10)
                shift = random.normal(0, .10) + (.35 if k == 1 and not lower else 0) + (.12 * k if k > 2 else 0)
                rings, around = RINGS[kind], 10 if k < 3 else 8
                points, uv = np.zeros((len(rings), around + 1, 3)), np.zeros((len(rings), around + 1, 2))
                for r, (y, rw, rd, bulge) in enumerate(rings):
                    for c in range(around + 1):
                        a = 2 * np.pi * c / around - np.pi  # The seam lies behind.
                        flat = lambda v: np.sign(v) * abs(v) ** (.62 if r else .8)
                        x, z = flat(np.sin(a)) * w * .5 * rw * 1.012, (flat(np.cos(a)) - 1) * d * .5 * rd + bulge
                        z -= .9 * (x / w * 2) ** 2 * (.55 if kind == "front" else 1.1)  # Rounded across.
                        lean = y * h * (.10 if not lower else .02)  # The edges stand further out than the necks.
                        round_ = .55 * abs(x / (w * .5)) ** 3 if r == 0 and kind == "front" else 0
                        flatpoint = here + along * x + away * (z - lean)
                        points[r, c] = (flatpoint[0] * side, edge + up * (y * h + shift + round_), flatpoint[1])
                        uv[r, c] = ((side * (k + .5) / CELLS + .5) + (c / around - .5) * .9 / CELLS, (.3 * lower) + .01 + .28 * min(y / 1.12, 1))
                if side * up < 0:
                    points, uv = points[:, ::-1], uv[:, ::-1]
                grid(points, uv, lower, True)
                necks.append((side * (s + w / 2), w, h + shift, d))
                s += w * .985
        # The gum: a strip that goes round the necks, lowest between two teeth.
        necks.sort()
        at_, reach = np.array([n[0] for n in necks]), max(n[0] for n in necks) + 4
        places = np.sort(np.concatenate([at_, (at_[1:] + at_[:-1]) / 2, [-reach, reach]]))
        # Out from the front of the teeth, and up from where the neck ends.
        shape = ((-.2, .2, 0), (.75, 1.3, 0), (1.25, 4.5, 0), (.3, 9.5, 0), (-.6, .9, 1), (.4, 6.0, 1))
        if lower:  # Limited depth, so that it does not intersect the chin when the jaw opens wide.
            shape = ((-.2, .2, 0), (.5, 1.2, 0), (.3, 3.0, 0), (-2.6, 5.0, 0), (-.6, .9, 1), (.4, 6.0, 1))
        order = (3, 2, 1, 0, 4, 5)
        points, uv = np.zeros((len(order), len(places), 3)), np.zeros((len(order), len(places), 2))
        for c, p in enumerate(places):
            near = np.abs(at_ - p).argmin()
            neck, deep = np.interp(p, at_, [n[2] for n in necks]), np.interp(p, at_, [n[3] for n in necks])
            between = np.clip(abs(at_[near] - p) / (necks[near][1] * .5), 0, 1)
            here = np.array([np.interp(abs(p), gone, arc[:, i]) for i in (0, 1)])
            ahead = np.array([np.interp(abs(p) + 1, gone, arc[:, i]) for i in (0, 1)]) - np.array([np.interp(abs(p) - 1, gone, arc[:, i]) for i in (0, 1)])
            away = np.array([-ahead[1], ahead[0]]) / np.linalg.norm(ahead)
            for r, o in enumerate(order):
                out_, rise, back = shape[o]
                lean = neck * (.10 if not lower else .02)
                off = (-deep * .92 - out_ if back else out_) - lean - .5
                height = neck - (.42 * neck * between ** 2 if o in (0, 1, 4) else 0) * (1 if o != 1 else .55) + rise
                q = here + away * off
                points[r, c] = (q[0] * np.sign(p), edge + up * height, q[1])
                uv[r, c] = (.02 + .96 * c / (len(places) - 1), .62 + .2 * lower + .16 * r / (len(order) - 1))
        if up > 0:
            points, uv = points[:, ::-1], uv[:, ::-1]
        grid(points, uv, lower)
    P, UV, T, low = np.concatenate(P), np.concatenate(UV), np.array(T), np.concatenate(low).astype(bool)
    area = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
    _, same = np.unique(np.round(P * 1e4).astype(int), axis=0, return_inverse=True)
    N = np.zeros((same.max() + 1, 3))
    for k in range(3):
        np.add.at(N, same.ravel()[T[:, k]], area)
    N = N[same.ravel()]
    return P, N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-9), UV, T, low


def enamel(size, noise):
    """Colour and roughness for the picture that dentition() lays out. noise(h, w, sigma): soft grain around 0."""
    y = (np.arange(size) + .5) / size  # Rows from the bottom, like the coordinates.
    x = (np.arange(size) + .5) / size
    colour, rough = np.zeros((size, size, 3)), np.zeros((size, size))
    up = np.where(y < .3, y / .29, (y - .3) / .29)[:, None, None]  # Along a crown, from the edge to the gum.
    cell = np.minimum((x * CELLS).astype(int), CELLS - 1)
    middle = np.abs(cell + .5 - CELLS / 2)
    teeth = np.array([.80, .755, .665]) + (np.array([.70, .735, .75]) - np.array([.80, .755, .665])) * np.clip(1 - up / .16, 0, 1) * .75
    teeth = teeth * (1 - np.array([.04, .11, .22]) * np.clip((up - .5) / .5, 0, 1) ** 1.3)  # Warmer towards the gum.
    teeth = teeth * (1 - np.array([.02, .045, .08]) * np.clip(middle - 1.4, 0, 1)[None, :, None])  # The corner teeth are darker.
    streak = noise(size, size, 1.6) * .35 + noise(8, size, 2.5).repeat(size // 8, 0) * .65
    teeth = teeth * (1 + .018 * streak[..., None] * [.6, 1, 1.4])
    gum = np.array([.72, .37, .355]) * (1 + .05 * noise(size, size, 7)[..., None] * [.5, 1.2, 1.1] + .03 * noise(size, size, 1.5)[..., None])
    is_gum = (y > .6)[:, None, None]
    colour = np.where(is_gum, gum, teeth)
    rough = np.where(is_gum[..., 0], .30, .17 + .02 * noise(size, size, 4))
    return colour, rough
