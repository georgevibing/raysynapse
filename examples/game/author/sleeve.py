# SPDX-License-Identifier: MIT
"""The sleeve round the elbow, and a check that no sleeve cuts through itself.

Simulated wool that is squeezed into the bend of an elbow ends up in sharp creases. Between the
upper arm and the cuff the sleeve is therefore a tube swept along a rounded path. Its cross
sections never meet inside the bend, so it cannot cut itself. Three broad folds run out from the
bend. The tube takes its place from the simulated cloth above it and blends into it.
"""
import numpy as np
from mathutils.bvhtree import BVHTree

from kit import smooth, unit

ELBOW, CUFF, TOP = .96, .870, 1.045  # Heights in the bind pose.
ROUND = .068  # The path leaves the bones this far before and after the elbow.


def rotation(a, b):
    """The smallest turn from unit vectors a to unit vectors b."""
    v, c = np.cross(a, b), np.einsum('ij,ij->i', a, b)
    k = np.zeros((len(a), 3, 3))
    k[:, 0, 1], k[:, 0, 2], k[:, 1, 0], k[:, 1, 2], k[:, 2, 0], k[:, 2, 1] = -v[:, 2], v[:, 1], v[:, 2], -v[:, 0], -v[:, 1], v[:, 0]
    return np.eye(3) + k + np.einsum('nij,njk->nik', k, k) / np.maximum(1 + c, 1e-6)[:, None, None]


def halfway(a, b, share):
    """Turn from matrix a to matrix b by a share for each point."""
    r = a.T @ b
    angle = np.arccos(np.clip((np.trace(r) - 1) / 2, -1, 1))
    if angle < 1e-6:
        return np.broadcast_to(a, (len(share), 3, 3))
    axis = np.array((r[2, 1] - r[1, 2], r[0, 2] - r[2, 0], r[1, 0] - r[0, 1])) / (2 * np.sin(angle))
    k = np.array(((0, -axis[2], axis[1]), (axis[2], 0, -axis[0]), (-axis[1], axis[0], 0)))
    t = share * angle
    return a @ (np.eye(3) + np.sin(t)[:, None, None] * k + (1 - np.cos(t))[:, None, None] * (k @ k))


class Sleeve:
    """One sleeve of a coat. sign is 1 for the left arm. offset holds the points of the tube
    around the bone in the bind pose."""

    def __init__(self, coat, sign, arm, offset):
        self.ids = np.flatnonzero((coat.sleeve == sign) & (coat.x[:, 1] < 1.075))
        self.sign, self.arm, self.tag = sign, arm, 'L' if sign > 0 else 'R'
        self.y = coat.x[self.ids, 1]
        self.offset = offset[self.ids]
        self.share = smooth(1.074, 1.000, self.y)

    def bend(self, x, joints, slip):
        """Replace the cloth round the elbow in the pose given by joints."""
        upper, lower = joints[f'Arm.{self.tag}'], joints[f'Forearm.{self.tag}']
        bone = lambda m, y: m[:3, :3] @ (self.sign * self.arm, y, 0) + m[:3, 3]
        corner = bone(lower, ELBOW)
        up, down = unit(bone(upper, 1.18) - corner), unit(bone(lower, .80) - corner)
        inner = np.arccos(np.clip(up @ down, -1, 1))
        theta = max(np.pi - inner, 1e-3)
        middle, along = unit(up + down), unit(down - up)
        radius = ROUND * np.tan(.5 * inner)
        centre, half = corner + middle * ROUND / np.cos(.5 * inner), .5 * radius * theta
        tight = float(smooth(.45, 1.70, theta))

        def path(s):
            a = np.clip(s, -half, half) / radius
            over = np.maximum(np.abs(s) - half, 0) * np.sign(s)
            sin, cos = np.sin(a)[:, None], np.cos(a)[:, None]
            way = along * cos + middle * sin
            side = middle * cos - along * sin  # Towards the inside of the bend.
            return centre - radius * side + way * over[:, None], way, side

        # Where the simulated cloth above lies on the arm.
        cloth, y = x[self.ids], self.y
        ring = np.abs(y - TOP) < .012
        height = (cloth[ring] - corner) @ up
        lift = float(np.mean(height - (y[ring] - ELBOW)))
        aside = np.mean(cloth[ring] - corner - height[:, None] * up, 0)
        local = (cloth[ring] - corner - aside) @ upper[:3, :3]
        a = np.arctan2(local[:, 0], local[:, 2]) - np.arctan2(self.offset[ring, 0], self.offset[ring, 2])
        turned = float(np.angle(np.mean(np.exp(1j * a))))

        # Material heights to distances on the path. The bend is shorter than the bones.
        first, last = -(TOP - ELBOW + lift - ROUND + half), ELBOW - CUFF - slip - ROUND + half
        t, span = (TOP - y) / (TOP - CUFF), TOP - CUFF
        q = np.clip(t, 0, 1)
        s = ((2 * q ** 3 - 3 * q ** 2 + 1) * first + (3 * q ** 2 - 2 * q ** 3) * last + (q ** 3 - 2 * q ** 2 + q + q ** 3 - q ** 2) * span
             + (t - q) * span)
        c, way, inside = path(s)
        c = c + aside * smooth(.910, TOP, y)[:, None]
        frame = halfway(upper[:3, :3], lower[:3, :3], smooth(-half - .02, half + .02, s))
        frame = np.einsum('nij,njk->nik', rotation(-frame[:, :, 1], way), frame)
        angle = np.arctan2(self.offset[:, 0], self.offset[:, 2]) + turned * smooth(.90, TOP, y)
        out = np.einsum('nij,nj->ni', frame, np.stack((np.sin(angle), 0 * angle, np.cos(angle)), -1))
        r = np.hypot(self.offset[:, 0], self.offset[:, 2])
        facing = np.einsum('ij,ij->i', out, inside)

        # Outside, the cloth lies on the point of the elbow.
        ends = np.array((corner + up * .25, corner + down * .25))
        def distance(p):
            best = np.full(len(p), 9.)
            for e in ends:
                d = e - corner
                k = np.clip((p - corner) @ d / (d @ d), 0, 1)
                best = np.minimum(best, np.linalg.norm(p - corner - k[:, None] * d, axis=1))
            return best
        want = r + (.0415 - r) * tight
        low, high = np.zeros(len(r)), np.full(len(r), .16)
        for _ in range(26):
            mid = .5 * (low + high)
            short = distance(c + out * mid[:, None]) < want
            low, high = np.where(short, mid, low), np.where(short, high, mid)
        r = r + (low - r) * smooth(.05, .75, -facing) * smooth(half + .055, half + .005, np.abs(s))

        # Broad folds: across the front of a relaxed arm, and out of the crook of a bent one.
        side = np.arccos(np.clip(facing, -1, 1))
        turn = np.sign(np.einsum('ij,ij->i', np.cross(inside, out), way)) * side
        relaxed = np.exp(-(side / 1.25) ** 2)
        bent = smooth(.25, 1.05, side) * smooth(2.75, 1.75, side)
        for place, size in ((-.034, .85), (-.002, 1.), (.030, .80)):
            soft = np.exp(-((s - place * 1.1 + .013 * np.sin(turn + .4)) / .0125) ** 2)
            hard = np.exp(-((s - place * (.75 + .15 * side) * half / .045) / .0098) ** 2)
            r = r + size * (.0034 * (1 - tight) * relaxed * soft + .0056 * tight * bent * hard)
        # Nothing reaches past the middle of the bend.
        limit = (radius + np.maximum(np.abs(s) - half, 0) * np.tan(.5 * inner) - .0035) / np.maximum(facing, 1e-3)
        k = .0022
        r = np.where(facing > 1e-3, -k * np.logaddexp(-r / k, -np.minimum(limit, 1.) / k), r)
        x = x.copy()
        x[self.ids] += self.share[:, None] * (c + out * r[:, None] - x[self.ids])
        return x


def faults(x, faces, sleeve):
    """Triangles of a sleeve that cut another one or that are turned inside out."""
    tree = BVHTree.FromPolygons(x.tolist(), faces.tolist(), all_triangles=True, epsilon=1e-8)
    pairs = np.array(tree.overlap(tree), int).reshape(-1, 2)
    pairs = pairs[(pairs[:, 0] < pairs[:, 1]) & (sleeve[pairs[:, 0]] | sleeve[pairs[:, 1]])]
    p = x[faces]
    normal = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    around = np.zeros_like(x)
    for k in range(3):
        around[:, k] = np.bincount(faces.ravel(), np.repeat(normal[:, k], 3), len(x))
    flipped = sleeve & (np.einsum('ij,ij->i', normal, around[faces].sum(1)) <= 0)
    return pairs, np.flatnonzero(flipped)
