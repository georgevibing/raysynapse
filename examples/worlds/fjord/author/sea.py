# SPDX-License-Identifier: MIT
"""Fine waves, foam and spray for the water of the fjord. Plain Python.

    python sea.py OUT_FOLDER"""
import os
import sys
import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import cells, fbm, noise, smooth, tau


def waves(n=1024, side=9., seed=4):
    """Slopes of a wind sea on a square of side metres that repeats. Red and green: slope along x and z, 0.5 is flat, one
    step is 1. Blue: the square of the slope, so that far waves turn into roughness."""
    rng = np.random.default_rng(seed)
    k = np.fft.fftfreq(n, 1 / n) * tau / side
    kx, kz = np.meshgrid(k, k)
    kk = np.hypot(kx, kz)
    kk[0, 0] = 1
    way = np.cos(np.arctan2(kz, kx) - 1.15)  # The wind comes from the ice.
    power = kk ** -3.3 * (.22 + .78 * way ** 2) * np.exp(-(kk / 95) ** 2) * (1 - np.exp(-(kk / 2.6) ** 4))
    power[0, 0] = 0
    h = np.fft.fft2(rng.normal(size=(n, n))) * np.sqrt(power)
    sx, sz = np.fft.ifft2(1j * kx * h).real, np.fft.ifft2(1j * kz * h).real
    size = .085 / np.sqrt((sx * sx + sz * sz).mean() / 2)
    sx, sz = sx * size, sz * size
    print('slope', np.sqrt((sx * sx).mean()), np.sqrt((sz * sz).mean()), np.abs(sx).max())
    return np.dstack([.5 + sx, .5 + sz, np.minimum((sx * sx + sz * sz) * 8, 1)])


def ring_noise(x, y, scale, **more):
    """Noise that repeats on the unit square."""
    a, b = x * tau, y * tau
    r = scale / tau
    return fbm(np.cos(a) * r + 3.1, np.sin(a) * r + np.cos(b) * r * 1.7, np.sin(b) * r, **more)


def foam(n=1024):
    """Red: lace of foam on the water, green: its bubbles, blue: soft patches."""
    y, x = np.mgrid[0:n, 0:n] / n
    def web(m, seed):
        rng = np.random.default_rng(seed)
        p = rng.random((m * m, 2)) * .92 + .04
        i, j = np.meshgrid(np.arange(m), np.arange(m))
        p = (p + np.stack([i.ravel(), j.ravel()], 1)) / m
        from scipy.spatial import cKDTree
        warp = .010 * 7 / m
        q = np.stack([(x + warp * ring_noise(x, y, 22, octaves=3, seed=seed)).ravel() % 1, (y + warp * ring_noise(x, y, 22, octaves=3, seed=seed + 1)).ravel() % 1], 1)
        d, _ = cKDTree(p % 1, boxsize=1).query(q, k=2, workers=4)
        return ((d[:, 1] - d[:, 0]) * m).reshape(n, n)
    lace = np.maximum(1 - web(9, 1) * 2.6, 0) * .8 + np.maximum(1 - web(23, 2) * 2.2, 0) * .55
    bubbles = np.maximum(1 - web(70, 3) * 1.5, 0)
    # Clouds without a direction that repeat at the edges: white noise with less and less of the fine waves.
    f = np.hypot(np.fft.fftfreq(n)[:, None], np.fft.rfftfreq(n)[None]) * n
    soft = np.fft.irfft2(np.fft.rfft2(np.random.default_rng(7).normal(size=(n, n))) * np.where(f > 0, 1 / np.maximum(f, 2.5) ** 1.75, 0), s=(n, n))
    soft = np.argsort(np.argsort(soft.ravel())).reshape(n, n) / soft.size
    return np.dstack([np.clip(lace, 0, 1), bubbles, soft])


def drops(n=1024, m=4):
    """An atlas of 4 x 4 pictures of torn water in the air. White, the share it covers is all that counts. Points of a sheet
    of water are carried through a turbulent flow, which draws them out into strings and tears holes, and drops leave its
    edges. The first eight are sheets and rags, the others clouds of fine drops."""
    s = n // m
    out = np.zeros((n, n), np.float32)
    y, x = (np.mgrid[0:s, 0:s] + .5) / s * 2 - 1
    for k in range(m * m):
        rng = np.random.default_rng(k + 50)
        o = rng.uniform(0, 50, 4)
        flow = [np.gradient(fbm(x * f + o[i], y * f + o[i + 1], octaves=2, seed=k * 4 + i)) for i, f in enumerate((1.5, 3.4, 7.5))]
        flow = [(du / np.abs(du).std(), -dv / np.abs(dv).std()) for du, dv in flow]
        count = 60000 if k < 8 else 900
        # It starts as a bent strip or as a rag, thick in some places and thin in others.
        a, b = rng.uniform(-1, 1, count), rng.normal(size=count)
        bend, wide = rng.uniform(-.5, .5), (rng.uniform(.10, .20) if k < 8 else .30)
        px, py = a * rng.uniform(.38, .55), bend * a * a * .6 + b * wide * (.35 + .65 * np.abs(np.sin(a * 5 + o[0])))
        turn = o[1]
        px, py = px * np.cos(turn) - py * np.sin(turn), px * np.sin(turn) + py * np.cos(turn)
        reach = rng.uniform(.2, 1, count) ** .5  # The outer water has travelled farther.
        for step in range(26):
            at = [np.clip((py + 1) * s / 2, 0, s - 1), np.clip((px + 1) * s / 2, 0, s - 1)]
            for (fx, fy), pace in zip(flow, (.0085, .0062, .0036)):
                px = px + pace * reach * ndimage.map_coordinates(fx, at, order=1)
                py = py + pace * reach * ndimage.map_coordinates(fy, at, order=1)
        inside = np.hypot(px, py) < .93
        px, py = px[inside], py[inside]
        picture = np.zeros((s, s), np.float32)
        if k < 8:
            hit = np.zeros((s, s), np.float32)
            np.add.at(hit, (((py + 1) * s / 2).astype(int), ((px + 1) * s / 2).astype(int)), 1)
            film = ndimage.gaussian_filter(hit, .75) + .5 * ndimage.gaussian_filter(hit, 2)
            picture = 1 - np.exp(-film * .55)
            picture = smooth(.10, .85, picture) * (.72 + .28 * np.clip(fbm(x * 9, y * 9, octaves=3, seed=k + 40) * 2 + .5, 0, 1))
        # Single drops: very many small ones and few large ones, slightly drawn out.
        for u, v in zip(*(q[rng.integers(0, len(px), 200 if k < 8 else 190)] for q in (px, py))) if len(px) else ():
            u, v = (u, v) + rng.normal(size=2) * (.10 if k < 8 else .16)
            size = min(.0085 * rng.pareto(2.2) + .0085, .040)
            i0, i1, j0, j1 = (int(np.clip((c + 1) * s / 2, 0, s)) for c in (v - 3 * size - .01, v + 3 * size + .01, u - 3 * size - .01, u + 3 * size + .01))
            if i1 > i0 and j1 > j0:
                q = np.hypot(x[i0:i1, j0:j1] - u, (y[i0:i1, j0:j1] - v) * .75) / size
                picture[i0:i1, j0:j1] = np.maximum(picture[i0:i1, j0:j1], smooth(1.6, .7, q) * (.6 + .4 * rng.random()))
        picture *= smooth(.99, .84, np.maximum(np.hypot(x, y), 0))
        out[k // m * s:(k // m + 1) * s, k % m * s:(k % m + 1) * s] = picture
    return out


if __name__ == '__main__':
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    def save(name, a, **more):
        Image.fromarray((np.clip(a, 0, 1) * 255 + .5).astype(np.uint8)).save(os.path.join(out, name), method=6, **more)
    def less(a):  # Three quarters of the size. The picture repeats, so the filter reads across the border.
        wide = np.pad(np.float32(a), ((64, 64), (64, 64), (0, 0)), mode='wrap')
        small = [np.asarray(Image.fromarray(wide[..., k]).resize((864, 864), Image.LANCZOS)) for k in range(wide.shape[2])]
        return np.stack(small, -1)[48:-48, 48:-48]
    save('waves.webp', less(waves()), quality=96)
    save('foam.webp', foam().reshape(512, 2, 512, 2, 3).mean((1, 3)), quality=90)
    d = less(drops()[..., None])[..., 0]
    # In the colour, not in alpha: the renderer tests alpha at the raw coordinates before the shader picks its picture.
    d = np.clip(d, 0, 1)
    save('drops.webp', np.dstack([np.where(d < .0031308, 12.92 * d, 1.055 * np.maximum(d, 1e-6) ** (1 / 2.4) - .055)] * 3), quality=88)
