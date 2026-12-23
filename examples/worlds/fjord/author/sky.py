# SPDX-License-Identifier: MIT
"""Pictures of the sky of the fjord: the cloud bands of the planet and the rays of the aurora. Plain Python.

    python sky.py OUT_FOLDER"""
import os
import sys
import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import fbm, mix, noise, smooth, srgb, tau


def round_noise(u, v, scale, octaves, seed, stretch=1.):
    """Noise on a sphere, so that the picture has no seam. u and v from 0 to 1."""
    a, b = u * tau, (v - .5) * np.pi
    c = np.cos(b)
    return fbm(np.cos(a) * c * scale, np.sin(a) * c * scale, np.sin(b) * scale * stretch, octaves=octaves, seed=seed)


def planet(w=2048, h=1024):
    """Cloud bands of a pale blue giant. Stripes along the parallels are carried through a flow of jets and curls, which
    draws them out into wisps."""
    v, u = np.mgrid[0:h, 0:w].astype(np.float32)
    u, v = (u + .5) / w, (v + .5) / h
    lat = (.5 - v) * np.pi

    def around(scale, thin, octaves, seed, **more):
        return fbm(np.cos(u * tau) * scale, np.sin(u * tau) * scale, lat * thin, octaves=octaves, seed=seed, **more)
    jets = np.sin(lat * 11 + .4) + .55 * np.sin(lat * 21 + 1.7) + .3 * np.sin(lat * 37 + .3)
    # Curls sit where two jets rub, in patches.
    rub = np.abs(np.gradient(jets, axis=0)) * h / np.pi / 17
    patchy = smooth(-.12, .22, around(1.7, 4, 3, 21))
    curl = (.12 + .88 * smooth(.25, .9, rub)) * (.25 + .75 * patchy)
    psi = sum(amount * around(scale, scale * 1.6, 1, seed) for scale, amount, seed in ((4, 1., 11), (8, .5, 12), (14, .22, 13)))
    psi = psi * curl
    dv, du = np.gradient(psi)
    c = np.maximum(np.cos(lat), .2)
    vx, vy = dv / c, -du
    size = 1.5 / np.sqrt((vx * vx + vy * vy).mean())  # Pixels a step.
    vx, vy = np.clip(vx * size, -6, 6) + jets * .5, np.clip(vy * size, -5, 5)
    calm = around(1.2, 3, 2, 5)
    line = lat + .030 * calm
    def stripes(seed, *waves):
        rng = np.random.default_rng(seed)
        return sum(rng.uniform(.5, 1) / k ** .55 * np.sin(line * k + rng.uniform(0, 7)) for k in waves)
    broad = stripes(1, 9, 14, 23) + .35 * calm
    thin = stripes(2, 41, 67, 97, 141, 211) * (.55 + 1.2 * smooth(-.2, .3, around(2.1, 6, 2, 7))) + .9 * around(2.4, 11, 3, 8)
    haze = around(1.5, 7, 3, 9) + .25 * stripes(3, 17, 31)
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    vx, vy = (ndimage.gaussian_filter(f, 3, mode=('nearest', 'wrap')) for f in (vx, vy))
    # Where each point came from, traced back through the flow.
    px, py = xx.copy(), yy.copy()
    for _ in range(44):
        at = [np.clip(py, 0, h - 1), px % w]
        px -= .55 * ndimage.map_coordinates(vx, at, order=1, mode='grid-wrap')
        py -= .55 * ndimage.map_coordinates(vy, at, order=1, mode='grid-wrap')
    at = [np.clip(py, 0, h - 1), px % w]
    broad, thin, haze = (ndimage.map_coordinates(f.astype(np.float32), at, order=1, mode='grid-wrap') for f in (broad, thin, haze))
    deep, blue, pale, white = (np.array(x) for x in ((.030, .085, .215), (.070, .180, .400), (.26, .44, .69), (.86, .93, 1.)))
    k = np.clip(.50 + .55 * broad + .28 * thin, 0, 1)[..., None]
    colour = mix(mix(deep, blue, smooth(.0, .5, k)), pale, smooth(.45, 1., k) * .85)
    veil = smooth(-.10, .45, haze + .6 * broad)
    wisps = smooth(.02, .62, .75 * thin + .55 * haze + .55 * broad)
    colour = mix(colour, white, (np.clip(.24 * veil + .70 * wisps, 0, 1))[..., None])
    calm = smooth(1.15, 1.45, np.abs(lat))[..., None]  # No star shape at the poles.
    return mix(colour, colour.mean(1, keepdims=True), calm)


def rays(w=1024, h=256):
    """Red: fine rays, green: broad ones, blue: patches. Runs round from left to right and from bottom to top."""
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    a = x / w * tau
    def ring(scale, seed, tall, octaves=3):
        return fbm(np.cos(a) * scale, np.sin(a) * scale, np.sin(y / h * tau) * tall, octaves=octaves, seed=seed)
    out = []
    for scale, seed, tall in ((26, 1, .10), (8, 2, .12), (2.2, 3, .5)):
        n = ring(scale, seed, tall)
        rank = np.argsort(np.argsort(n.ravel())).reshape(n.shape) / n.size  # Evenly spread from 0 to 1.
        out.append(rank)
    return np.stack(out, -1)


if __name__ == '__main__':
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    Image.fromarray((srgb(planet(1536, 768)) * 255 + .5).astype(np.uint8)).save(os.path.join(out, 'planet.webp'), quality=90, method=6)
    Image.fromarray((rays() * 255 + .5).astype(np.uint8)).save(os.path.join(out, 'rays.webp'), quality=88, method=6)
