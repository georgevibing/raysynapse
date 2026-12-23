# SPDX-License-Identifier: MIT
"""Makes the maps in out/choir-textures from the pictures in source/. Needs numpy, scipy and Pillow.
  python textures.py            all maps
  python textures.py ashlar     only one"""
import os
import sys
import numpy as np
from PIL import Image
from scipy import ndimage as nd

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(os.path.dirname(HERE), 'source')
OUT = os.path.normpath(os.path.join(HERE, '..', '..', '..', '..', 'out', 'choir-textures'))
rng = np.random.default_rng(7)


def load(name, size=None, mode='RGB'):
    im = Image.open(os.path.join(SOURCE, name)).convert(mode)
    if size:
        im = im.resize(size, Image.LANCZOS)
    return np.asarray(im, np.float32) / 255


def save(name, a, quality=88):
    im = Image.fromarray(np.uint8(np.clip(a, 0, 1) * 255 + .5))
    im.save(os.path.join(OUT, name), quality=quality, method=6, alpha_quality=55)
    print(name, im.size, os.path.getsize(os.path.join(OUT, name)))


def blur(a, s):
    return nd.gaussian_filter(a, [s, s] + [0] * (a.ndim - 2), mode='wrap')


def tile(a, band=.12):
    """Removes slow drift of the light, then hides the borders behind a shifted copy."""
    slow = blur(a, a.shape[0] / 5)
    a = a - slow + slow.mean((0, 1), keepdims=True)
    n = a.shape[0]
    moved = np.roll(a, (n // 2, n // 2), (0, 1))
    x = np.minimum(np.arange(n), np.arange(n)[::-1]) / (n * band)
    rough = nd.gaussian_filter(rng.standard_normal((n, n)), n / 60, mode='wrap')
    rough /= rough.std()
    edge = np.minimum(x[:, None], x[None, :]) + .22 * rough
    w = np.clip((edge - .25) / .5, 0, 1)[..., None]
    w = w * w * (3 - 2 * w)
    # The seams of the moved copy lie in the middle, where the first copy is used.
    return a * w + moved * (1 - w)


def grey(a):
    return a @ np.float32([.3, .59, .11])


def normals(height, metres, strength=1.):
    """Normal map, green up, from heights in metres on a square of the given width."""
    step = metres / height.shape[1]
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / (2 * step) * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) / (2 * step) * strength
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * .5 + .5


def noise(n, scale, seed):
    r = np.random.default_rng(seed)
    a = nd.gaussian_filter(r.standard_normal((n, n)).astype(np.float32), scale, mode='wrap')
    return a / a.std()


def stone_scan(n):
    a = tile(load('limestone.webp', (n, n)))
    # Even out the strongest spots, so the pattern does not repeat visibly.
    g = grey(a)[..., None]
    mean = a.mean((0, 1), keepdims=True)
    return np.clip(mean + (a - mean) * .92, 0, 1), grey(a)


def relief(g, fine=1.1, mid=5.):
    """Heights in metres, guessed from brightness: dark pits lie deeper."""
    d = g - blur(g, 24)
    return .0011 * (blur(d, fine)) / d.std() * .55 + .0012 * blur(d, mid) / d.std()


def with_alpha(colour, extra):
    """One more value for the shader travels in the alpha of the colour map. It never reaches zero."""
    return np.concatenate([colour, np.clip(extra, .08, 1)[..., None]], -1)


def limestone():
    n = 1024
    a, g = stone_scan(n)
    h = relief(g)
    save('limestone-normal.webp', normals(h, 1.5, 1.), 88)
    pits = np.clip((blur(g, 6) - g) * 5, 0, 1)
    moss = np.clip(.5 + .16 * noise(n, 26, 3) + .13 * noise(n, 8, 4) + .10 * noise(n, 2.5, 5) + .9 * pits, 0, 1)
    save('limestone.webp', with_alpha(a, moss), 86)


def ashlar():
    n, metres = 2048, 4.
    scan, _ = stone_scan(1024)
    px = n / metres
    colour = np.zeros((n, n, 3), np.float32)
    height = np.zeros((n, n), np.float32)
    joint = np.zeros((n, n), np.float32)
    rows = np.array([.40, .34, .44, .38, .46, .36, .42, .38, .44, .38])
    rows = np.round(np.cumsum(rows / rows.sum()) * n).astype(int)
    top = 0
    wobble = np.stack([noise(n, 40, 1), noise(n, 40, 2)]) * 1.6 + np.stack([noise(n, 5, 3), noise(n, 5, 4)]) * .8
    yy, xx = np.mgrid[0:n, 0:n].astype(np.float32)
    for r, bottom in enumerate(rows):
        widths = rng.uniform(.52, 1.05, 5)
        widths = widths / widths.sum() * n
        edges = np.round(np.cumsum(widths) + (r % 2) * .28 * px + rng.uniform(0, .12) * px).astype(int)
        for k in range(5):
            left, right = edges[k - 1] - (n if k == 0 else 0), edges[k]
            ys, xs = np.mgrid[top - 14:bottom + 14, left - 14:right + 14]
            w = wobble[:, ys % n, xs % n]
            # Distance to the edge of this stone, with round corners.
            cy, cx = (top + bottom) / 2, (left + right) / 2
            qy = np.abs(ys + w[0] - cy) - (bottom - top) / 2 + 16
            qx = np.abs(xs + w[1] - cx) - (right - left) / 2 + 16
            d = 16 - (np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0))
            chip = np.clip(noise(256, 3, 100 + r * 7 + k)[ys % 256, xs % 256] - 1.1, 0, 2) * 5
            inside = np.clip((d - 2.4 - chip) / 5.5, 0, 1)
            dome = np.clip(d / 60, 0, 1) ** .6
            oy, ox = rng.integers(0, 1024, 2)
            sy, sx = rng.choice([-1, 1], 2)
            piece = scan[(sy * ys * 1 + oy) % 1024, (sx * xs * 1 + ox) % 1024]
            tone = np.float32([1, 1, 1]) * rng.uniform(.87, 1.07) + np.float32([.03, 0, -.04]) * rng.uniform(-1, 1)
            tilt = (xs - cx) / px * rng.uniform(-.006, .006) + (ys - cy) / px * rng.uniform(-.006, .006)
            h = inside * (.006 + rng.uniform(-.002, .002) + .0022 * dome + tilt)
            target = (ys % n, xs % n)
            keep = inside > joint[target]
            colour[target] = np.where(keep[..., None], piece * tone, colour[target])
            height[target] = np.where(keep, h, height[target])
            joint[target] = np.maximum(joint[target], inside)
        top = bottom
    mortar = np.float32([.40, .37, .32]) * (1 + .10 * noise(n, 2, 11)[..., None])
    solid = joint[..., None]
    colour = colour * solid + mortar * .86 * (1 - solid)
    g = grey(np.tile(scan, (2, 2, 1)))
    detail = g - blur(g, 20)
    height += .0010 * blur(detail, 1) / detail.std() * joint + .0009 * noise(n, 1.6, 12) * (1 - joint)
    save('ashlar-normal.webp', normals(height.reshape(n // 2, 2, n // 2, 2).mean((1, 3)), metres, 1.05), 88)
    colour *= (1 - .15 * np.clip(1 - blur(joint, 3), 0, 1))[..., None]
    moss = np.clip(.42 + .15 * noise(n, 40, 13) + .13 * noise(n, 11, 14) + .10 * noise(n, 3, 15) + .5 * (1 - blur(joint, 2)), 0, 1)
    save('ashlar.webp', with_alpha(colour, moss).reshape(n // 2, 2, n // 2, 2, 4).mean((1, 3)), 90)


def glass():
    """Atlas of coloured glass: four tall lights above, sixteen medallions and plain blue panes below."""
    n = 2048
    out = np.zeros((n, n, 3), np.float32)
    for k, name in enumerate(('blue', 'ruby', 'green', 'amber')):
        out[:1024, 512 * k:512 * (k + 1)] = load(f'window-{name}.webp', (512, 1024))
    out[1024:, :1024] = load('roundels.webp', (1024, 1024))
    # Plain panes: small lozenges in blue and teal with lead between them.
    y, x = np.mgrid[0:1024, 0:1024].astype(np.float32)
    u, v = (x + y * .62) / 64, (x - y * .62) / 64
    iu, iv = np.floor(u).astype(int), np.floor(v).astype(int)
    lead = np.minimum(np.minimum(u - iu, 1 - (u - iu)), np.minimum(v - iv, 1 - (v - iv)))
    table = np.float32([[.05, .13, .42], [.04, .20, .46], [.03, .27, .38], [.09, .10, .40], [.30, .05, .07], [.05, .16, .36], [.42, .27, .06], [.04, .24, .44]])
    pick = ((iu * 73856093) ^ (iv * 19349663)) >> 3 & 7
    tone = 1 + .25 * np.sin(iu * 12.9898 + iv * 78.233)
    streak = 1 + .10 * noise(1024, 6, 21) + .06 * noise(1024, 1.5, 22)
    out[1024:, 1024:] = table[pick] * (tone * streak)[..., None] * np.clip((lead - .045) * 22, .02, 1)[..., None]
    save('glass.webp', out, 88)


def wood():
    a = tile(load('wood.webp', (1024, 1024)))
    save('wood.webp', a.reshape(512, 2, 512, 2, 3).mean((1, 3)), 88)


def gilt():
    """Old gilded brass: tarnish and scratches. The engraved band lies beside it in a second set."""
    n = 512
    a = np.ones((n, n, 3), np.float32) * np.float32([.90, .66, .33])
    dark = np.clip(.5 + .22 * noise(n, 40, 31) + .10 * noise(n, 12, 32) + .06 * noise(n, 2, 33), 0, 1)[..., None]
    a = a * (.74 + .32 * dark) + np.float32([.03, .05, .03]) * (1 - dark)
    rough = .24 + .30 * (1 - dark[..., 0]) + .03 * noise(n, 1, 34)
    save('gilt.webp', with_alpha(a, rough), 88)
    save('gilt-normal.webp', normals(.0005 * noise(n, 14, 35) + .00008 * noise(n, 1.2, 36), 1.), 86)
    # The band: 2048 x 512 pixels stand for 2.6 m x 0.65 m.
    b = load('ornament.webp', None, 'L')
    rows = np.where((b < .5).mean(1) > .7)[0]
    b = b[rows.min() - 6:rows.max() + 7]
    b = np.asarray(Image.fromarray(np.uint8(b * 255)).resize((2048, 512), Image.LANCZOS), np.float32) / 255
    line = np.clip((.75 - b) * 2.2, 0, 1)
    b_colour = np.tile(a, (1, 4, 1)) * (1 - .72 * nd.gaussian_filter(line, .8)[..., None])
    save('engraved.webp', with_alpha(b_colour, 1 - line), 87)
    h = -.0022 * nd.gaussian_filter(line, 1.1).reshape(256, 2, 1024, 2).mean((1, 3))
    step = 2.6 / 1024
    dx, dy = np.gradient(h, step)[1], np.gradient(h, step)[0]
    v = np.stack([-dx, dy, np.ones_like(dx)], -1)
    save('engraved-normal.webp', v / np.linalg.norm(v, axis=-1, keepdims=True) * .5 + .5, 88)


def ocean():
    a = load('ocean.webp', (1536, 768))
    # Close the seam between the left and the right edge.
    band = 68
    w = np.linspace(.5, 1, band)[None, :, None]
    left, right = a[:, :band].copy(), a[:, -band:].copy()
    a[:, :band] = left * w + right[:, ::-1] * (1 - w)
    a[:, -band:] = right * w[:, ::-1] + left[:, ::-1] * (1 - w[:, ::-1])
    save('ocean.webp', a, 86)


def leaves():
    a = load('leaves.webp', (512, 512))
    # Bleed the green outwards, so no black shows at the edge of a leaf.
    solid = grey(a) > .07
    solid = nd.binary_erosion(solid, iterations=2)
    index = nd.distance_transform_edt(~solid, return_distances=False, return_indices=True)
    save('leaves.webp', a[index[0], index[1]], 86)


def ripple():
    """Slopes of small waves on a square that repeats: a bed of low waves with a few longer ones."""
    n = 512
    r = np.random.default_rng(41)
    fy, fx = np.meshgrid(np.fft.fftfreq(n) * n, np.fft.fftfreq(n) * n, indexing='ij')
    f = np.hypot(fx, fy)
    power = np.where(f > 0, f, 1) ** -1.9 * np.exp(-(f / 46) ** 2) * (1 - np.exp(-(f / 3.2) ** 4))
    h = np.fft.ifft2(np.fft.fft2(r.standard_normal((n, n))) * power).real
    dx, dy = (np.roll(h, -1, a) - np.roll(h, 1, a) for a in (1, 0))
    scale = .30 / max(dx.std(), dy.std())
    v = np.stack([-dx * scale, dy * scale, np.ones_like(dx)], -1)
    save('ripple.webp', v / np.linalg.norm(v, axis=-1, keepdims=True) * .5 + .5, 90)


def tint():
    """The colour that light takes in each part of the glass atlas, for the light bake."""
    im = Image.open(os.path.join(OUT, 'glass.webp')).resize((32, 32), Image.BOX)
    with open(os.path.join(OUT, 'tint.bin'), 'wb') as f:
        f.write(np.asarray(im, np.uint8).tobytes())


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    for name in sys.argv[1:] or ['limestone', 'ashlar', 'glass', 'wood', 'gilt', 'ocean', 'leaves', 'ripple', 'tint']:
        globals()[name]()
