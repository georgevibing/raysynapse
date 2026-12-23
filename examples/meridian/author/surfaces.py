"""Ground, velvet and brass maps, the cut-out leaves and conifers, and the light on lantern glass."""
import math
import random

import numpy as np
from PIL import Image, ImageDraw, ImageFilter


def blur(a, r):
    """A Gaussian through the spectrum wraps round, so tiles stay seamless."""
    n = a.shape[0]
    g = np.exp(-2 * (np.pi * r) ** 2 * (np.fft.fftfreq(n)[:, None] ** 2 + np.fft.rfftfreq(n)[None] ** 2))
    return np.fft.irfft2(np.fft.rfft2(a) * g, s=a.shape).astype(np.float32)


def normal(h, strength):
    dx, dy = ((np.roll(h, -1, axis) - np.roll(h, 1, axis)) * strength for axis in (1, 0))
    v = np.stack([-dx, dy, np.ones_like(h)], -1)
    return v / np.linalg.norm(v, axis=-1, keepdims=True) * .5 + .5


def load(path, size):
    return np.asarray(Image.open(path).convert('RGB').resize((size, size), Image.LANCZOS)).astype(np.float32) / 255


def save(a, path, size, quality=90, subsampling=0):
    im = Image.fromarray((np.clip(a, 0, 1) * 255 + .5).astype(np.uint8))
    im.resize((size, size), Image.LANCZOS).save(path, quality=quality, subsampling=subsampling)


def scanned(files, out):
    for name, scan in (('rock', 'marble_cliff_05'), ('grass', 'aerial_grass_rock')):
        save(load(files[f'{scan}_diff_1k.jpg'], 1024), out / f'{name}-colour.jpg', 512)
        save(load(files[f'{scan}_nor_gl_1k.jpg'], 1024), out / f'{name}-normal.jpg', 256)
        orm = load(files[f'{scan}_arm_1k.jpg'], 512)
        orm[..., 2] = 0
        save(orm, out / f'{name}-orm.jpg', 128, 92)
    # Keep only the fine pattern of the velvet. The material holds its colour.
    light = load(files['velour_velvet_diff_1k.jpg'], 512) @ np.array([.2126, .7152, .0722], np.float32)
    fine = np.clip(.72 + (light - blur(light, 30)) * 2.6, 0, 1)
    save(np.repeat(fine[..., None], 3, -1), out / 'velvet-colour.jpg', 256, 86, 2)
    save(load(files['velour_velvet_nor_gl_1k.jpg'], 1024), out / 'velvet-normal.jpg', 256)


def brass(out):
    """Brushed and tarnished. The tints stay near white, because the material holds the colour of the metal."""
    n, rng = 512, np.random.default_rng(11)
    across, along = np.fft.rfftfreq(n)[None], np.fft.fftfreq(n)[:, None]
    streak = np.fft.irfft2(np.fft.rfft2(rng.standard_normal((n, n)))
                           * np.exp(-2 * (np.pi * 14 * across) ** 2 - 2 * (np.pi * .5 * along) ** 2), s=(n, n))
    streak /= streak.std()

    def cloud(r):
        x = blur(rng.standard_normal((n, n)).astype(np.float32), r)
        return (x - x.mean()) / x.std()

    dark = np.clip((cloud(26) * .6 + cloud(9) * .4) * .5 + .1, 0, 1)
    c = np.clip(1 - dark * .34 + streak * .02, 0, 1)
    save(np.stack([c, c * (1 - dark * .05), c * (1 - dark * .16)], -1), out / 'brass-colour.jpg', 256, subsampling=2)
    save(normal((cloud(18) * .05 + streak * .0035).astype(np.float32), 2.2), out / 'brass-normal.jpg', 256)
    save(np.stack([1 - dark * .1, np.clip(.30 + dark * .30 + streak * .022, 0, 1), np.ones_like(dark)], -1),
         out / 'brass-orm.jpg', 256, subsampling=2)


def cut_out(im, path, size, back):
    """Bleed the colour into the clear part, so that smaller copies have no dark rim."""
    a = np.asarray(im).astype(np.float32) / 255
    rgb, alpha = a[..., :3], a[..., 3:]
    total, weight = rgb * alpha, alpha.copy()
    ahead = Image.fromarray((np.concatenate([rgb * alpha, alpha], -1) * 255).astype(np.uint8), 'RGBa')
    for r in (4, 16, 64):
        q = np.asarray(ahead.filter(ImageFilter.GaussianBlur(r))).astype(np.float32) / 255
        total += q[..., :3] * .02 / r
        weight += q[..., 3:] * .02 / r
    a = np.concatenate([(total + np.array(back) * 1e-6) / (weight + 1e-6), alpha], -1)
    im = Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8), 'RGBA')
    im.resize((size, size), Image.LANCZOS).save(path, optimize=True)


def plants(out):
    size, rng = 1024, random.Random(3)
    im = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)

    def leaf(x, y, turn, length, width, colour):
        edge = [(length * i / 23, width * math.sin(math.pi * i / 23) ** .8) for i in range(23)] + [(length, 0)]
        back = [(p[0], -p[1]) for p in reversed(edge)]
        c, s = math.cos(turn), math.sin(turn)
        at = lambda p: (x + p[0] * c - p[1] * s, y + p[0] * s + p[1] * c)
        d.polygon([at(p) for p in edge + back], fill=colour + (255,))
        d.polygon([at((p[0], p[1] * .92)) for p in edge], fill=tuple(min(255, int(v * 1.28)) for v in colour) + (255,))
        d.line([at((0, 0)), at((length * .94, 0))], fill=tuple(int(v * .72) for v in colour) + (255,), width=5)

    for k in range(9):
        a, reach = k * .698 + .2, 470
        d.line([(512, 512), (512 + reach * .72 * math.cos(a), 512 + reach * .72 * math.sin(a))], fill=(74, 62, 38, 255), width=9)
        for j in range(7):
            q = .22 + j * .115
            for s in (-1, 1):
                g = rng.uniform(.75, 1.15)
                leaf(512 + reach * q * math.cos(a), 512 + reach * q * math.sin(a), a + s * rng.uniform(.6, 1.0),
                     rng.uniform(105, 150), rng.uniform(27, 36), (int(52 * g), int(92 * g), int(30 * g)))
    cut_out(im, out / 'leaf-colour.png', 256, (.16, .28, .09))

    im = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)

    def twig(x, y, a, length, depth):
        ex, ey = x + length * math.cos(a), y + length * math.sin(a)
        d.line([(x, y), (ex, ey)], fill=(66, 50, 34, 255), width=max(4, int(13 - 4 * depth)))
        n = int(length / 7)
        for i in range(n):
            t = i / n
            px, py = x + (ex - x) * t, y + (ey - y) * t
            for s in (-1, 1):
                g = rng.uniform(.6, 1.25)
                b, m = a + s * rng.uniform(.55, .95), rng.uniform(38, 62) * (1 - .35 * t)
                d.line([(px, py), (px + m * math.cos(b), py + m * math.sin(b))],
                       fill=(int(38 * g), int(66 * g), int(34 * g), 255), width=6)
        if depth < 1:
            for i in range(1, 8):
                t = i / 8.3
                for s in (-1, 1):
                    twig(x + (ex - x) * t, y + (ey - y) * t, a + s * .82, length * (.50 * (1 - t) + .12), depth + 1)

    twig(512, 1010, -math.pi / 2, 930, 0)
    cut_out(im, out / 'branch-colour.png', 256, (.10, .18, .09))

    # The flame on frosted glass: bright below the middle, fading to the frame.
    y, x = np.mgrid[0:128, 0:64]
    u, v = (x + .5) / 64 * 2 - 1, 1 - (y + .5) / 128
    g = .16 + .84 * np.exp(-((u / .62) ** 2 + ((v - .42) / .34) ** 2))
    g *= (1 - .55 * np.clip(np.abs(u) - .72, 0, 1) / .28) * (.9 + .1 * np.clip(v * 4, 0, 1))
    Image.fromarray((np.clip(g, 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)).convert('RGB').save(out / 'lantern-glow.png')


def half(a):
    return a.reshape(a.shape[0] // 2, 2, a.shape[1] // 2, 2, -1).mean((1, 3))


def spread(a, alpha):
    """Push values into the clear part, so that smaller copies keep the values of the edge."""
    n = size = a.shape[0]
    total, weight, have = a * alpha, alpha.copy(), alpha > 1e-3
    out = np.where(have, a, 0)
    while size > 1:
        total, weight, size = half(total), half(weight), size // 2
        big = lambda x: np.kron(x, np.ones((n // size, n // size)))
        value = np.stack([big(total[..., i] / np.maximum(weight[..., 0], 1e-5)) for i in range(a.shape[2])], -1)
        known = big(weight[..., 0])[..., None] > 1e-4
        out, have = np.where(~have & known, value, out), have | known
    return out


def conifers(colour, facing, out):
    """Pack the render of conifers.py."""
    unit = lambda v: v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-3)
    colour, facing = half(colour), half(facing)
    alpha = np.clip(colour[..., 3:], 0, 1)
    c = np.clip(spread(colour[..., :3] / np.maximum(alpha, 1e-3), alpha) * np.array([9.6, 7.2, 9.6]), 0, 1)
    c = np.where(c <= .0031308, c * 12.92, 1.055 * np.maximum(c, 1e-9) ** (1 / 2.4) - .055)
    c = np.concatenate([c, np.clip((alpha - .30) / .36, 0, 1)], -1)
    Image.fromarray((c * 255 + .5).astype(np.uint8), 'RGBA').save(out / 'conifer-colour.png', optimize=True)
    v = facing[..., :3] / np.maximum(facing[..., 3:], 1e-3) * 2 - 1
    v = unit(np.stack([v[..., 0], v[..., 2], np.abs(v[..., 1]) + .35], -1))
    save(unit(spread(v, alpha)) * .5 + .5, out / 'conifer-normal.jpg', 256)
