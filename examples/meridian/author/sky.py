"""Lay the rendered mountains over the photographed clouds. Cut the pictures of the sky dome in
../land.py and store the same view, small and linear, as the light of the game."""
import numpy as np
from PIL import Image

SUN = np.array([-.84, .39, .37]) / np.linalg.norm([-.84, .39, .37])  # As in create.mjs. Forward is -Z.
SUN_UP, SUN_ROUND = np.degrees(np.arcsin(SUN[1])), np.degrees(np.arctan2(SUN[0], -SUN[2]))
LOW, HIGH = -40, 20  # Degrees that the mountain panorama covers.
LAND = .62           # Brightness of the mountains beside the sky.
PEAK = 3.2           # Linear value of a white pixel. LIGHT in ../kit.py is its inverse.


def read_hdr(path):
    data = open(path, 'rb').read()
    start = data.index(b'\n\n') + 2
    end = data.index(b'\n', start)
    size = data[start:end].split()
    h, w = int(size[1]), int(size[3])
    d, i = np.frombuffer(data, np.uint8, offset=end + 1), 0
    out = np.empty((h, w, 4), np.uint8)
    for y in range(h):
        assert d[i] == 2 and d[i + 1] == 2, 'Only run-length encoded .hdr files'
        i += 4
        for c in range(4):
            x = 0
            while x < w:
                n = int(d[i])
                i += 1
                if n > 128:
                    out[y, x:x + n - 128, c] = d[i]
                    i, x = i + 1, x + n - 128
                else:
                    out[y, x:x + n, c] = d[i:i + n]
                    i, x = i + n, x + n
    return (out[..., :3] * np.ldexp(1.0, out[..., 3].astype(int) - 136)[..., None]).astype(np.float32)


def luminance(a):
    return (a @ np.array([.2126, .7152, .0722], np.float32))[..., None]


def scaled(a, width, height, how=Image.LANCZOS, box=None):
    return np.stack([np.asarray(Image.fromarray(a[..., c].astype(np.float32)).resize((width, height), how, box=box))
                     for c in range(a.shape[2])], -1)


class Sky:
    def __init__(self, mountains, clouds):
        self.land = mountains.astype(np.float32)
        photo = read_hdr(clouds)
        self.rows, columns, _ = photo.shape
        light = photo.mean(2)
        y, x = np.unravel_index(np.argmax(light), light.shape)
        self.photo_sun = 90 - 180 * (y + .5) / self.rows
        self.photo = np.roll(photo, int(round((.5 + SUN_ROUND / 360) * columns)) - x, axis=1)
        self.level = np.median(light[:self.rows // 2])

    def bend(self, up):
        """The elevation in the photograph for one in the game. Both suns meet, zenith and horizon stay."""
        return np.where(up < 0, up, np.interp(up, [0, 6, SUN_UP, 60, 90], [0, 9, self.photo_sun, 72, 90]))

    def air(self, low, high, height, width):
        e = high - (np.arange(height) + .5) / height * (high - low)
        r = np.clip((90 - self.bend(e)) / 180 * self.rows - .5, 0, self.rows - 1.01)
        i = r.astype(int)
        f = (r - i)[:, None, None]
        a = np.maximum(scaled(self.photo[i] * (1 - f) + self.photo[i + 1] * f, width, height), 0) / self.level
        el, az = np.radians(e)[:, None], np.radians(((np.arange(width) + .5) / width - .5) * 360)[None]
        d = np.stack([np.cos(el) * np.sin(az), np.repeat(np.sin(el), width, 1), -np.cos(el) * np.cos(az)], -1)
        near = np.degrees(np.arccos(np.clip(d @ SUN, -1, 1)))[..., None]
        g = luminance(a)
        cloud = np.clip(1 - np.clip((a[..., 2:] - a[..., :1]) / np.maximum(g, 1e-3), 0, 1.2) / 1.2 * 1.55, 0, 1)
        # Deep blue overhead, bright at the horizon.
        up = np.clip(e, 0, 90)[:, None, None]
        clear = np.array([.105, .235, .52]) * (1 - np.exp(-up / 24)) + np.array([.50, .66, .88]) * np.exp(-up / 17) * .80
        # Shape and light of the clouds from the photograph, warmer near the sun and paler far away.
        body = np.clip(g / 2.1, 0, 1.25)
        k = np.clip((body - .42) / .62, 0, 1) ** 1.1
        warm = np.exp(-near / 55)
        c = (np.array([.47, .54, .66]) * (1 - k) + np.array([1.0, .955, .88]) * k) * (.66 + .86 * body) * (1 + .16 * warm)
        c = c * (1 - (1 - np.array([1, .95, .86])) * warm)
        far = np.exp(-up / 5.5) * .55
        c = c * (1 - far) + (clear * 1.02 + np.array([.05, .035, .01])) * far
        glow = np.exp(-(near / 3.2) ** 1.2) * 2.6 + np.exp(-near / 11) * .52 + np.exp(-near / 34) * .17
        return clear * (1 - cloud) + c * cloud + glow * np.array([1.0, .80, .52])

    def view(self, low, high, height, width):
        """Air with the mountains in front of it."""
        rows, columns = self.land.shape[:2]
        top, bottom = ((HIGH - e) / (HIGH - LOW) * rows for e in (high, low))
        b = scaled(self.land, width, height, box=(0, max(0, top), columns, min(rows, bottom)))
        c, solid = np.maximum(b[..., :3], 0), np.clip(b[..., 3:], 0, 1)
        g = luminance(c)
        c = (g + (c - g) * 1.16) * LAND * np.array([1.03, 1.0, .97])
        return self.air(low, high, height, width) * (1 - solid) + c


def graded(a):
    """Roll off the brightest parts and bring them towards a warm white. 1 stands for PEAK."""
    a = np.maximum(a, 0)
    g = np.max(a, -1, keepdims=True)
    s = np.where(g > 1.5, 1.5 + 1.7 * (1 - np.exp(-(g - 1.5) / 1.7)), g)
    a = a * s / np.maximum(g, 1e-6)
    k = np.clip((s - .45) / .9, 0, 1) * .55
    return (a * (1 - k) + luminance(a) * np.array([1.045, 1.0, .93]) * k) / PEAK


def store(a, path, size, quality):
    a = graded(a)
    a = np.where(a <= .0031308, a * 12.92, 1.055 * np.maximum(a, 1e-9) ** (1 / 2.4) - .055)
    im = Image.fromarray((np.clip(a, 0, 1) * 255 + .5).astype(np.uint8))
    im.resize(size, Image.LANCZOS).save(path, quality=quality, subsampling=0)


def make(mountains, clouds, out):
    sky = Sky(mountains, clouds)
    band = sky.view(-12, 18, 512, 6144)
    for k, name in enumerate('abc'):
        store(band[:, 2048 * k:2048 * (k + 1)], out / f'horizon-{name}-colour.jpg', (1792, 448), 93)
    store(sky.air(18, 90, 512, 2048), out / 'zenith-colour.jpg', (1024, 512), 90)
    store(sky.view(-40, -12, 256, 1024), out / 'valley-colour.jpg', (512, 128), 92)
    # One value for each degree: air, mountains, and a dark ground below them.
    whole = np.zeros((180, 360, 3), np.float32)
    whole[:72] = graded(sky.air(18, 90, 72, 360))
    whole[70:130] = graded(sky.view(-40, 20, 60, 360))
    whole[130:] = np.array([.055, .062, .040])
    np.save(out / 'sky-light.npy', scaled(whole, 128, 64, Image.BOX).astype(np.float16))
