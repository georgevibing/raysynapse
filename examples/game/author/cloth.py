# SPDX-License-Identifier: MIT
"""A small cloth solver for the clerk's coat. Plain NumPy, so every computer gets the same folds.

Extended position-based dynamics with one pass per small step (Macklin and others, 2019, "Small
Steps in Physics Simulation"). Lengths are metres, times are seconds and gravity is along -Y.
"""
import numpy as np


def edges_of(faces):
    """The edges of a triangle mesh, and the two corners across every shared edge."""
    seen, pairs = {}, []
    for a, b, c in faces:
        for i, j, k in ((a, b, c), (b, c, a), (c, a, b)):
            key = (i, j) if i < j else (j, i)
            if key in seen:
                pairs.append((seen[key], k))
            else:
                seen[key] = k
    return np.array(sorted(seen)), np.array(pairs)


def colour(pairs, count):
    """Split constraints into groups that share no vertex. Each group is solved at once."""
    used = [0] * count
    groups = {}
    for n, (i, j) in enumerate(pairs):
        free = ~(used[i] | used[j])
        bit = free & -free
        used[i] |= bit
        used[j] |= bit
        groups.setdefault(bit, []).append(n)
    return [np.array(g) for g in groups.values()]


def spans(points, pairs):
    """Pairs two links apart that run straight on. They set how tightly the cloth folds."""
    near = [[] for _ in points]
    for i, j in pairs:
        near[i].append(j)
        near[j].append(i)
    out = set()
    for j, ring in enumerate(near):
        ring = np.array(ring)
        d = points[ring] - points[j]
        d /= np.linalg.norm(d, axis=1, keepdims=True)
        c = d @ d.T
        for i in range(len(ring)):
            k = int(np.argmin(c[i]))
            if c[i, k] < -.86:
                a, b = int(ring[i]), int(ring[k])
                out.add((a, b) if a < b else (b, a))
    return np.array(sorted(out))


class Cloth:
    def __init__(self, points, faces, held=()):
        self.x = np.array(points, float)
        self.v = np.zeros_like(self.x)
        self.faces = np.asarray(faces)
        self.w = np.ones(len(self.x))
        self.w[np.asarray(held, int)] = 0
        self.links, self.rules = [], []
        self.first = self.x.copy()
        self.apart, self.touching = None, np.zeros((0, 2), int)

    def keep_apart(self, among, thickness):
        """These points may not come nearer to each other than thickness, except neighbours."""
        self.apart = (np.asarray(among), thickness)

    def hold(self, held):
        """Fix more points, and drop the constraints that no longer move anything."""
        self.w[held] = 0
        self.v[held] = 0
        rules, self.links, self.rules = self.rules, [], []
        for pairs, rest, softness, push in rules:
            k = self.w[pairs[:, 0]] + self.w[pairs[:, 1]] > 0
            self.link(pairs[k], rest[k], softness[k], push)

    def link(self, pairs, rest, softness, push=False):
        """Keep pairs at their rest lengths. softness is metres per newton for a unit mass.
        push only holds them apart."""
        rest, softness = np.broadcast_to(rest, len(pairs)), np.broadcast_to(softness, len(pairs))
        self.rules.append((pairs, rest, softness, push))
        for g in colour(pairs, len(self.x)):
            i, j = pairs[g, 0], pairs[g, 1]
            s = self.w[i] + self.w[j]
            k = s > 0
            self.links.append((i[k], j[k], rest[g][k], softness[g][k], self.w[i][k], self.w[j][k], s[k], push))

    def step(self, dt, small, body, drag=1.2, gravity=9.8):
        """Advance by dt in small steps. body(x, before, part) moves points out of the body."""
        h = dt / small
        if self.apart:
            among, thick = self.apart
            pairs = close_pairs(self.x, among, 2.2 * thick)
            rest = self.first[pairs[:, 0]] - self.first[pairs[:, 1]]
            w = self.w[pairs].sum(1)
            self.touching = pairs[(np.einsum('ij,ij->i', rest, rest) > (3 * thick) ** 2) & (w > 0)]
        for n in range(small):
            before = self.x.copy()
            self.v[:, 1] -= gravity * h
            self.v *= max(0., 1 - drag * h)
            x = self.x + self.v * h * (self.w > 0)[:, None]
            for i, j, rest, soft, wi, wj, s, only in self.links:
                d = x[i] - x[j]
                length = np.sqrt(np.einsum('ij,ij->i', d, d)) + 1e-12
                gap = np.maximum(rest - length, 0) if only else rest - length
                push = (gap / ((s + soft / (h * h)) * length))[:, None] * d
                x[i] += wi[:, None] * push
                x[j] -= wj[:, None] * push
            if len(self.touching):
                i, j = self.touching.T
                d = x[i] - x[j]
                length = np.sqrt(np.einsum('ij,ij->i', d, d)) + 1e-9
                k = length < thick
                i, j, push = i[k], j[k], (.35 * (thick / length[k] - 1))[:, None] * d[k]
                for c in range(3):
                    x[:, c] += self.w * (np.bincount(i, push[:, c], len(x)) - np.bincount(j, push[:, c], len(x)))
            x = body(x, before, (n + 1) / small)
            self.v = (x - before) / h
            self.x = x


# Bodies ------------------------------------------------------------------------------------
class Field:
    """Signed distance to a closed mesh on a regular grid."""

    def __init__(self, tree, low, high, cell=.008):
        self.low, self.cell = np.asarray(low, float), cell
        self.n = np.ceil((np.asarray(high) - low) / cell).astype(int) + 1
        axes = [self.low[k] + cell * np.arange(self.n[k]) for k in range(3)]
        points = np.stack(np.meshgrid(*axes, indexing='ij'), -1).reshape(-1, 3)
        out = np.empty(len(points))
        for i, p in enumerate(points):
            where, normal, _, distance = tree.find_nearest(p)
            out[i] = distance if (p[0] - where[0]) * normal[0] + (p[1] - where[1]) * normal[1] + (p[2] - where[2]) * normal[2] > 0 else -distance
        self.d = out.reshape(self.n)

    def __call__(self, p):
        """Distance and outward direction."""
        q = np.clip((p - self.low) / self.cell, 0, self.n - 1.001)
        i = q.astype(int)
        f = q - i
        c = np.empty((2, 2, 2, len(p)))
        for a in (0, 1):
            for b in (0, 1):
                for e in (0, 1):
                    c[a, b, e] = self.d[i[:, 0] + a, i[:, 1] + b, i[:, 2] + e]
        gx, gy, gz = f.T
        x = c[0] * (1 - gx) + c[1] * gx
        y = x[0] * (1 - gy) + x[1] * gy
        d = y[0] * (1 - gz) + y[1] * gz
        nx = c[1] - c[0]
        nx = nx[0] * (1 - gy) + nx[1] * gy
        ny = x[1] - x[0]
        n = np.stack((nx[0] * (1 - gz) + nx[1] * gz, ny[0] * (1 - gz) + ny[1] * gz, y[1] - y[0]), -1)
        return d, n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)


def close_pairs(x, among, reach):
    """Pairs of points nearer than reach, found on a grid."""
    p = x[among]
    cell = np.floor((p - p.min(0)) / reach).astype(np.int64)
    size = cell.max(0) + 3
    key = (cell[:, 0] * size[1] + cell[:, 1]) * size[2] + cell[:, 2]
    order = np.argsort(key, kind='stable')
    key = key[order]
    out = []
    for dx, dy, dz in ((0, 0, 0), (0, 0, 1), (0, 1, -1), (0, 1, 0), (0, 1, 1), (1, -1, -1), (1, -1, 0), (1, -1, 1),
                       (1, 0, -1), (1, 0, 0), (1, 0, 1), (1, 1, -1), (1, 1, 0), (1, 1, 1)):
        other = key + (dx * size[1] + dy) * size[2] + dz
        low, high = np.searchsorted(key, other, 'left'), np.searchsorted(key, other, 'right')
        if dx == dy == dz == 0:
            low = np.arange(len(key)) + 1
        many = np.maximum(high - low, 0)
        i = np.repeat(np.arange(len(key)), many)
        j = np.arange(many.sum()) - np.repeat(np.cumsum(many) - many, many) + np.repeat(low, many)
        out.append(np.stack((order[i], order[j]), -1))
    out = np.concatenate(out)
    d = p[out[:, 0]] - p[out[:, 1]]
    return among[out[np.einsum('ij,ij->i', d, d) < reach * reach]]


def capsules(p, a, b, ra, rb, blend=.011):
    """Smooth union of round cones given as rows of ends and radii."""
    way = b - a
    t = np.clip(np.einsum('nkj,kj->nk', p[:, None] - a, way) / np.maximum(np.einsum('kj,kj->k', way, way), 1e-12), 0, 1)
    d = p[:, None] - (a + t[..., None] * way)
    length = np.sqrt(np.einsum('nkj,nkj->nk', d, d)) + 1e-9
    gap = length - (ra + (rb - ra) * t)
    low = gap.min(1)
    w = np.exp(-(gap - low[:, None]) / blend)
    total = w.sum(1)
    n = np.einsum('nk,nkj->nj', w / length, d)
    return low - blend * np.log(total), n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9), t
