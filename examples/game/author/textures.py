# SPDX-License-Identifier: MIT
"""Turn the source pictures into the small tiling maps in ../art.

    python examples/game/author/textures.py SOURCES
    python examples/game/author/textures.py SOURCES swatches   # Only SOURCES/swatches.png for surfaces.mjs

SOURCES holds the files named in ../art/sources.json. Needs numpy, scipy and Pillow. Run it
only to change a map: the finished maps are in git, so a normal build never needs it.
Colour maps are close to white. The material's base colour in finishes.py tints them, so one
cloth or one leather serves every garment. Sizes in metres are in finishes.py beside each map.
"""
from pathlib import Path
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

src = Path(sys.argv[1])
art = Path(__file__).resolve().parent.parent / 'art'
rng = np.random.default_rng(1933)


def load(name, size, mode='RGB'):
    im = Image.open(src / name).convert(mode)
    side = min(im.size)
    x, y = (im.width - side) // 2, (im.height - side) // 2
    im = im.crop((x, y, x + side, y + side)).resize((size, size), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255


def save(name, a, quality=90):
    a = np.clip(a, 0, 1)
    if a.ndim == 2:
        a = np.repeat(a[..., None], 3, -1)
    Image.fromarray(np.uint8(np.rint(a * 255))).save(art / name, quality=quality, subsampling=0)


def blur(a, sigma):
    return ndimage.gaussian_filter(a, (sigma, sigma) + (0,) * (a.ndim - 2), mode='wrap')


def noise(size, sigma):
    n = blur(rng.standard_normal((size, size)), sigma)
    return n / n.std()


def tile(a, margin=.18):
    """Cross-fade the borders with the picture shifted by half its size."""
    n = a.shape[0]
    t = np.minimum(np.arange(n), n - 1 - np.arange(n)) / (margin * n)
    t = np.clip(t, 0, 1)
    t = t * t * (3 - 2 * t)
    edge = np.minimum(t[:, None], t[None])
    half = np.roll(a, (n // 2, n // 2), (0, 1))
    if a.ndim == 3:
        edge = edge[..., None]
    # The shifted copy has its own seam in the middle, where the original is opaque.
    return a * edge + half * (1 - edge)


def flatten(a, sigma):
    """Remove slow brightness changes so the repeat does not show."""
    return a / np.maximum(blur(a, sigma), 1e-3) * a.mean((0, 1))


def normal(height, strength):
    """Tangent space, green up, for a height field whose rows run downwards."""
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * strength
    n = np.stack((-dx, dy, np.ones_like(dx)), -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True) * .5 + .5


def orm(rough, metal, glow=None):
    return np.stack((np.ones_like(rough), rough, np.broadcast_to(metal, rough.shape)), -1)


def neutral(a, mean):
    """Keep the pattern of a scan and drop its overall colour."""
    return a / a.mean((0, 1)) * mean


def wool():
    """Fine herringbone. Eight columns of diagonal yarn that change direction, dyed before spinning."""
    n = 512
    y, x = np.mgrid[0:n, 0:n].astype(np.float32)
    column = np.floor(x / 64).astype(int)
    across = x - 64 * column
    phase = (np.where(column % 2 == 0, across, 64 - across) + y) / 8
    yarn = np.sin(np.pi * (phase % 1)) ** .7
    # A twist along each yarn and one shade per yarn keep the weave from looking printed.
    twist = .5 + .5 * np.sin(2 * np.pi * (y / 8 - phase * .5))
    shade = rng.standard_normal((64, 8))[np.floor(phase).astype(int) % 64, column % 8]
    fuzz = blur(rng.standard_normal((n, n)), .8)
    fuzz /= fuzz.std()
    height = yarn * (.82 + .18 * twist) + .07 * fuzz
    height = np.where(np.minimum(across, 64 - across) < 1.5, height * .7, height)
    # Both directions of the yarn have the same tone, or the coat would look ribbed from afar.
    # What remains there is the uneven dye of wool.
    dye = .040 * noise(n, 5) + .030 * noise(n, 11) + .020 * noise(n, 24)
    colour = .60 + .24 * yarn + .05 * twist + .055 * shade + .045 * fuzz + dye
    save('wool.jpg', colour, 88)
    save('wool-normal.jpg', normal(blur(height, .7), 1.5), 90)


def leather():
    lum = flatten(load('Leather033A_Color.jpg', 512, 'L'), 40)
    grain = load('Leather037_NormalGL.jpg', 512)
    worn = load('Leather033A_Roughness.jpg', 512, 'L')
    colour = .8 * (1 + .55 * np.clip(lum / lum.mean() - 1, -.5, .6))
    save('leather.jpg', colour, 88)
    # The scan is shallow. Push its slopes to keep pores visible at arm's length.
    v = grain * 2 - 1
    v[..., :2] *= 2.4
    v /= np.linalg.norm(v, axis=-1, keepdims=True)
    save('leather-normal.jpg', v * .5 + .5, 90)
    rough = .47 + 1.3 * (worn - worn.mean())
    save('leather-orm.jpg', orm(np.clip(rough, .28, .8), 0), 88)


def brass():
    a = load('Metal048C_Color.jpg', 512)
    prints = load('Fingerprints002_Roughness.jpg', 512, 'L')
    scratch = load('Scratches003_Color.jpg', 512, 'L')
    stain = load('Metal048C_Roughness.jpg', 512, 'L')
    lum = flatten(a.mean(-1), 70)
    tone = lum / lum.mean()
    cloud = np.clip(.5 + .22 * noise(512, 26) + .1 * noise(512, 7), 0, 1)
    colour = np.stack([tone * (.97 - .10 * cloud), tone * (.95 - .15 * cloud), tone * (.92 - .24 * cloud)], -1)
    colour *= 1 - .35 * np.clip(stain - .55, 0, 1)[..., None]
    save('brass.jpg', colour, 88)
    rough = .205 + .20 * prints + .16 * np.clip(stain - .25, 0, 1) + .10 * cloud + .35 * np.clip(scratch, 0, .5)
    save('brass-orm.jpg', orm(np.clip(rough, .16, .62), 1), 90)
    save('brass-normal.jpg', normal(.35 * noise(512, 10) + .05 * noise(512, 2) - 1.4 * scratch, .16), 92)


def iron():
    a = load('Metal052C_Color.jpg', 512)
    stain = load('Metal060C_Roughness.jpg', 512, 'L')
    pebble = .6 * noise(512, 2.2) + .4 * noise(512, 4.5) + .18 * noise(512, 1)
    lum = flatten(a.mean(-1), 60)
    colour = (lum / lum.mean() * (.8 + .035 * pebble + .05 * noise(512, 30)))
    save('iron.jpg', colour, 88)
    save('iron-normal.jpg', normal(blur(pebble, .5), .30), 90)
    save('iron-orm.jpg', orm(np.clip(.42 + .28 * (stain - stain.mean()) + .02 * pebble, .25, .8), 1), 88)


def walnut():
    a = tile(load('walnut.png', 1024))
    a = a / np.maximum(blur(a.mean(-1), 170)[..., None], 1e-3) * a.mean()
    save('walnut.jpg', a, 88)
    lum = a.mean(-1)
    pores = lum - blur(lum, 3)
    small = lambda v: ndimage.zoom(v, .5, order=1, mode='grid-wrap', grid_mode=True)
    prints = load('Fingerprints002_Roughness.jpg', 512, 'L')
    rough = .30 - .9 * small(pores) + .10 * prints + .03 * noise(512, 20)
    save('walnut-orm.jpg', orm(np.clip(rough, .2, .6), 0), 88)
    save('walnut-normal.jpg', normal(blur(small(pores), .5), 1.6), 90)


def paper():
    a = load('Paper005_Color.jpg', 512)
    n = load('Paper005_NormalGL.jpg', 512)
    fibre = noise(512, .9) * .022 + noise(512, 3) * .016 + noise(512, 24) * .012
    streak = ndimage.gaussian_filter1d(rng.standard_normal((512, 512)), 24, axis=1, mode='wrap')
    fibre += .02 * streak / streak.std()
    save('paper.jpg', neutral(a, .82) * (1 + fibre[..., None]), 88)
    v = n * 2 - 1
    v[..., :2] *= 1.8
    v /= np.linalg.norm(v, axis=-1, keepdims=True)
    save('paper-normal.jpg', v * .5 + .5, 90)


def porcelain():
    a = tile(load('porcelain.png', 1024))
    lum = a.mean(-1)
    crack = np.clip(blur(lum, 12) - lum, 0, 1)
    crack = np.clip((crack - .008) / .045, 0, 1)
    # Darken the crazing a little. It must read from across the room without a pattern.
    colour = a / a.mean((0, 1)) * np.array([.86, .80, .69])
    colour *= 1 - crack[..., None] * np.array([.58, .70, .82])
    save('porcelain.jpg', colour, 90)
    save('porcelain-normal.jpg', normal(-blur(crack, .8) + .05 * noise(1024, 34), .7), 92)


def iris():
    a = load('iris.png', 512)
    y, x = np.mgrid[0:512, 0:512]
    r = np.hypot(x - 255.5, y - 255.5) / 256
    # Deepen the rim and the fibres so the glow keeps some detail.
    shade = np.clip(1.12 - .95 * r ** 3.2, .04, 1)
    # A wider pupil than the picture has, with a soft edge over the drawn fibres.
    shade *= np.clip((r - .27) / .06, 0, 1)
    colour = np.clip(a, 0, 1) ** 1.9 * shade[..., None]
    save('iris.jpg', colour, 92)
    lum = blur(colour.mean(-1), .6)
    Image.fromarray(np.uint8(np.stack([np.full((512, 512), 255.), np.full((512, 512), 40.), np.zeros((512, 512)),
                    np.clip(lum / lum.max() * 1.05, 0, 1) * 255], -1))).resize((256, 256)).save(art / 'iris-orm.png')


def glass(ribs=13):
    """The glow of ribbed lamp glass: strongest at the flame, dark where the ribs meet."""
    v = (np.arange(256) + .5) / 256
    rib = np.abs(np.sin(v * ribs * np.pi)) ** .7
    glow = (.22 + .78 * rib) * (.30 + .70 * np.exp(-((v - .46) / .24) ** 2))
    alpha = np.repeat(np.clip(glow, 0, 1)[:, None], 16, 1) * 255
    Image.fromarray(np.uint8(np.stack([np.full_like(alpha, 255), np.full_like(alpha, 40), 0 * alpha, alpha], -1))).save(art / 'glass-orm.png')


def print_picture(name, out, size, crop=None):
    im = Image.open(src / name).convert('RGB')
    if crop:
        im = im.crop(crop(im))
    im.resize(size, Image.LANCZOS).save(art / out, quality=90, subsampling=0)


def ink_box(im, margin=0, bright=.93):
    a = np.asarray(im.convert('L'), np.float32) / 255
    rows, cols = np.where((a < bright).mean(1) > .3)[0], np.where((a < bright).mean(0) > .3)[0]
    return (cols[0] + margin, rows[0] + margin, cols[-1] + 1 - margin, rows[-1] + 1 - margin)


def linear(a):
    return np.where(a <= .04045, a / 12.92, ((a + .055) / 1.055) ** 2.4)


def srgb(a):
    a = np.clip(a, 0, 1)
    return np.where(a <= .0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - .055)


def swatches():
    """The two by two sheet for surfaces.mjs. Verde and grey marble above, walnut and brass below.
    Each quarter gets the mean linear colour the station's light was set for."""
    n = 1024
    def quarter(a, mean, contrast=1.):
        a = linear(a)
        tone = a / a.mean((0, 1))
        return srgb(np.clip(tone, 0, None) ** contrast * np.array(mean))
    verde = quarter(tile(load('verde.png', n)), (.0105, .0315, .0260), .95)
    scan = load('Marble012_Color.jpg', n)
    lum = scan.mean(-1)
    lum = lum / np.maximum(blur(lum, 200), 1e-3)
    veins = np.clip(blur(lum, 5) - lum, 0, 1)
    grey = np.clip(lum / lum.mean(), 0, 1.25) ** 1.7 - 1.3 * veins + .05 * noise(n, 40)
    stone = srgb(np.clip(grey, .05, 1.6)[..., None] * np.array([.74, .70, .60]) * .62)
    wood = quarter(tile(load('walnut.png', n)), (.088, .030, .0125), 1.05)
    metal = load('Metal048C_Color.jpg', n).mean(-1)
    metal = flatten(metal, 90)
    brass_ = srgb(np.clip(metal / metal.mean(), .6, 1.3)[..., None] ** .8 * np.array([.64, .405, .130]))
    sheet = np.concatenate((np.concatenate((verde, stone), 1), np.concatenate((wood, brass_), 1)), 0)
    Image.fromarray(np.uint8(np.rint(np.clip(sheet, 0, 1) * 255))).save(src / 'swatches.png')


if __name__ == '__main__':
    if sys.argv[2:] == ['swatches']:
        swatches()
        sys.exit()
    for make in (wool, leather, brass, iron, walnut, paper, porcelain, iris, glass):
        make()
    print_picture('ticket.png', 'ticket.jpg', (512, 256))
    print_picture('stamp.png', 'stamp.jpg', (256, 256), ink_box)
