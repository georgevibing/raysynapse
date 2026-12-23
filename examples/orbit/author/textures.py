# SPDX-License-Identifier: MIT
"""Makes the tiling maps of Tidal Relay. Needs numpy, scipy and Pillow.

    python examples/orbit/author/textures.py out/lagoon-maps

Water ripples, caustics, foam, sand, paint and rope are computed here. Limestone, deck and coral
start from author/scans, named in sources.json. compact.mjs packs the results into lagoon.glb, so
only a change of the art needs this script.
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.spatial import cKDTree

SCANS = Path(__file__).parent / "scans"
OUT = Path(sys.argv[1])
rng = np.random.default_rng(20261222)


def save(name, rgb, quality=90):
    data = (np.clip(rgb, 0, 1) * 255 + .5).astype(np.uint8)
    Image.fromarray(data).save(OUT / f"{name}.webp", quality=quality, method=6)
    print(name, data.shape, (OUT / f"{name}.webp").stat().st_size)


def blur(a, s):
    if a.ndim == 3:
        return np.stack([blur(a[..., k], s) for k in range(a.shape[2])], -1)
    return ndimage.gaussian_filter(a, s, mode="wrap")


def waves(n, power, low, high, angle=None, spread=1.):
    """A periodic random field. Energy falls with frequency ** power between low and high."""
    f = np.fft.fftfreq(n, 1 / n)
    x, y = np.meshgrid(f, f)
    r = np.hypot(x, y)
    a = np.where((r >= low) & (r <= high), np.maximum(r, 1) ** power, 0)
    if angle is not None:
        a *= np.abs(np.cos(np.arctan2(y, x) - angle)) ** spread
    field = np.fft.ifft2(a * np.exp(2j * np.pi * rng.random((n, n)))).real
    return field / field.std()


def rank(a):
    """Spreads values evenly over [0, 1], so a threshold is a coverage."""
    order = np.empty(a.size)
    order[np.argsort(a, axis=None)] = np.arange(a.size)
    return (order / (a.size - 1)).reshape(a.shape)


def normal(height, strength):
    """Tangent space normal of a periodic height field. +Y points up in the image."""
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * .5 * strength
    dy = (np.roll(height, 1, 0) - np.roll(height, -1, 0)) * .5 * strength
    v = np.stack([-dx, -dy, np.ones_like(dx)], -1)
    return v / np.linalg.norm(v, axis=-1, keepdims=True) * .5 + .5


def cells(n, count):
    """Distance to the nearest and second nearest of scattered points, periodic."""
    p = rng.random((count, 2)) * n
    y, x = np.mgrid[0:n, 0:n]
    d, _ = cKDTree(p, boxsize=n).query(np.stack([x, y], -1).reshape(-1, 2) % n, k=2)
    return d[:, 0].reshape(n, n), d[:, 1].reshape(n, n)


def tile(img, band=.18):
    """Hides the seam: a copy shifted by half fades in near the borders."""
    n = img.shape[0]
    ramp = np.clip(np.minimum(np.arange(n), np.arange(n)[::-1]) / (band * n), 0, 1)
    ramp = ramp * ramp * (3 - 2 * ramp)
    soft = blur(waves(n, -1., 2, 40), 1) * .12
    m = np.clip(np.minimum.outer(ramp, ramp) + soft * (np.minimum.outer(ramp, ramp) < .999), 0, 1)[..., None]
    m[0], m[-1], m[:, 0], m[:, -1] = 0, 0, 0, 0
    other = np.roll(img, (n // 2, n // 2), (0, 1))
    return img * m + other * (1 - m)


def scan(name, n):
    im = Image.open(SCANS / f"{name}.webp").convert("RGB")
    side = min(im.size)
    im = im.crop((0, 0, side, side)).resize((n, n), Image.LANCZOS)
    return np.asarray(im, float) / 255


def flat(img, s, keep=.35):
    """Removes most of the slow light and dark, which would show the repeat."""
    slow = blur(img, s)
    return np.clip(img - (slow - slow.mean((0, 1))) * (1 - keep), 0, 1)


def caustic(n=512, s=4, k=2600.):
    """Sunlight bent by a periodic water surface, counted on the ground below it."""
    m = n * s
    h = ndimage.zoom(waves(n, -3., 3, 12), s, order=3, mode="grid-wrap", grid_mode=True)
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * .5
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * .5
    y, x = np.mgrid[0:m, 0:m]
    px = np.floor((x + k * gx) / s).astype(int) % n
    py = np.floor((y + k * gy) / s).astype(int) % n
    light = blur(np.bincount((py * n + px).ravel(), minlength=n * n).reshape(n, n) / s ** 2, 1.1)
    return np.clip((light - .55) / (np.percentile(light, 99.3) - .55), 0, 1) ** .8


def foam(n=512):
    w = waves(n, -1.6, 2, 24)
    y, x = np.mgrid[0:n, 0:n]
    a = np.zeros((n, n))
    for count, weight in ((70, 1.), (260, .75), (1100, .45)):
        d0, d1 = cells(n, count)
        lace = np.exp(-(d1 - d0) / (.11 * n / np.sqrt(count)))
        sy = (y + w * 7) % n
        sx = (x + np.roll(w, 77, 0) * 7) % n
        a += weight * ndimage.map_coordinates(lace, [sy, sx], order=1, mode="grid-wrap")
    a += .28 * waves(n, -1.2, 3, 60) + .12 * waves(n, -.2, 40, 200)
    return rank(blur(a, .6))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    glow = caustic()
    lace = foam()
    n = 512
    # Water: ripples with a wind direction. The sheet reads foam and two noises from one map.
    ripple = waves(n, -2.7, 3, 40, .5, .6) + .4 * waves(n, -2.4, 5, 48, 1.9, .5)
    save("water_normal", normal(ripple, 7.), 92)
    save("water_data", np.stack([lace, rank(waves(n, -1.8, 1, 12)), glow], -1), 92)

    # Sand: bent ripples, grains and a few shell crumbs.
    y, x = np.mgrid[0:n, 0:n] / n
    bend = waves(n, -2.4, 1, 6)
    phase = 2 * np.pi * (13 * y + 3 * x) + 1.5 * bend
    crest = (.5 + .5 * np.sin(phase + .35 * np.sin(phase))) * np.clip(.72 + .3 * waves(n, -2.2, 1, 5), .15, 1.2)
    grain = waves(n, -.25, 30, 256)
    height = crest * 2.6 + .16 * grain + .35 * waves(n, -1.5, 4, 40)
    tone = .79 + .07 * (crest - .5) + .028 * grain + .03 * waves(n, -1.9, 1, 9)
    crumbs = np.clip((waves(n, 0, 90, 230) - 3.1) * 1.2, 0, 1)
    dark = np.clip((waves(n, 0, 90, 230) - 3.1) * 1.4, 0, 1)
    sand = tone[..., None] * np.array([1.06, .985, .84])
    sand = sand * (1 - .5 * dark[..., None]) + crumbs[..., None] * .16
    save("sand", sand, 88)
    save("sand_normal", normal(height, 1.5), 90)
    save("sand_data", np.stack([np.clip(.8 + .2 * crest, 0, 1), .84 + .05 * grain * .3, glow], -1), 90)

    # Limestone from the scan. Height follows the tone, because the pits are dark.
    n = 1024
    rock = flat(tile(scan("limestone", n)), 70)
    grey = rock.mean(-1)
    rock = rock * .45 + grey[..., None] * .55 * np.array([1.02, 1., .95])
    rock = np.clip((rock - rock.mean()) * 1.2 + .70, 0, 1)
    h = blur(grey, 1.) * .6 + blur(grey, 3.) * 1.6 + blur(grey, 9.) * 2.2
    save("rock", rock, 86)
    save("rock_normal", normal(h, 7.5), 86)
    cavity = np.clip(1 + (blur(grey, 1.5) - blur(grey, 14)) * 2.6, .25, 1)
    big = np.asarray(Image.fromarray((glow * 255).astype(np.uint8)).resize((n, n), Image.BICUBIC), float) / 255
    save("rock_data", np.stack([cavity, np.clip(.9 - (grey - grey.mean()) * .5, .55, 1), big], -1), 84)

    # Paint: near white, so the vertex colour gives the hue. Chips show rust, runs show age.
    n = 512
    wear = rank(waves(n, -1.05, 6, 170))
    chip = np.clip((wear - .982) * 90, 0, 1)
    rim = np.clip(blur(chip, 1.6) * 2.2, 0, 1) * (1 - chip)
    streak = rank(ndimage.gaussian_filter1d(waves(n, -.9, 4, 120), 26, 0, mode="wrap"))
    dirt = np.clip((streak - .74) * 2.4, 0, 1) * .22 + (1 - rank(waves(n, -1.8, 1, 16))) * .1
    paint = np.ones((n, n, 3)) * .93
    paint *= 1 - dirt[..., None] * np.array([.8, 1., 1.15])
    paint = paint * (1 - .35 * rim[..., None])
    paint = paint * (1 - chip[..., None]) + chip[..., None] * np.array([.36, .22, .15])
    save("paint", paint, 88)
    save("paint_normal", normal(-chip * 1.2 + .10 * waves(n, -1.4, 3, 60), 2.0), 90)
    save("paint_data", np.stack([1 - .3 * rim, np.clip(.36 + .45 * chip + .5 * dirt + .03 * waves(n, -1, 4, 80), 0, 1),
                                 np.zeros((n, n))], -1), 88)

    # Deck planks from the scan. One copy covers the whole deck, so it does not repeat.
    deck = flat(scan("planks", n), 60, .5)
    grey = deck.mean(-1)
    save("deck", np.clip(deck * 1.42, 0, 1), 88)
    save("deck_normal", normal(blur(grey, .8) * 1. + blur(grey, 2.4) * 2.2, 4.5), 88)

    # Coral: pale cups, tinted by the vertex colour.
    reef = flat(tile(scan("coral", n)), 40, .3).mean(-1)
    reef = np.clip((reef - reef.mean()) * .8 + .88, 0, 1)
    save("coral", np.repeat(reef[..., None], 3, -1), 86)
    save("coral_normal", normal(blur(reef, 1) * 2 + blur(reef, 3) * 3, 4.5), 88)

    # Rope: three strands laid round the core. U runs round, V along.
    n = 256
    y, x = np.mgrid[0:n, 0:n] / n
    t = (3 * x + 6 * y) % 1
    strand = np.sin(np.pi * t) ** .6
    fibre = waves(n, -.6, 20, 128)
    save("rope", ((.52 + .42 * strand + .035 * fibre)[..., None] * np.array([1.0, .93, .78])), 88)
    save("rope_normal", normal(strand * 7 + .25 * fibre, 1.), 90)


main()
