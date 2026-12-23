# SPDX-License-Identifier: MIT
"""The land round the inlet, from real elevation data. Plain Python with numpy, scipy and Pillow:

    python land.py ELEVATION_FOLDER OUT_FOLDER [--look]

ELEVATION_FOLDER holds wall.tif and range.tif, cut from the USGS 3DEP image service as ../sources.json says. The fjord is
a tenth of the size of the Teton Range it comes from. The ground is one grid of heights in polar order round the first
camera, so that a triangle covers about the same angle near and far. --look only draws a quick picture."""
import os
import sys
import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.interpolate import CubicSpline

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import Glb, fbm, mix, noise, smooth, tau, triangulate

Image.MAX_IMAGE_PIXELS = None
EYE = np.array([0, 2.2, 0])
NEAR, FAR = 2.6, 765.
AROUND, OUT = 2049, 2049  # Azimuth starts and ends behind the camera.
KEY = np.array([.66, .50, .56])  # Toward the light of the planet. The same as in ../scene.hpp.
KEY = KEY / np.linalg.norm(KEY)


def dem(folder, name):
    z = np.array(Image.open(os.path.join(folder, name))).astype(np.float32)
    return np.where(z < -1000, np.nan_to_num(z[z > -1000].min()), z)


def take(z, col, row, order=3):
    return ndimage.map_coordinates(z, [np.clip(row, 0, z.shape[0] - 1), np.clip(col, 0, z.shape[1] - 1)], order=order, mode='nearest', prefilter=False)


def slabs(x, z, size, seed, lean):
    """Heights of broken rock: every piece is a plane that leans its own way, with gaps between the pieces."""
    a = .5 + seed * .37
    u, v = (x * np.cos(a) + z * np.sin(a)) / size, (z * np.cos(a) - x * np.sin(a)) / (size * .62)
    iu, iv = np.floor(u), np.floor(v)
    d1, d2, h = np.full(np.shape(u), 9.), np.full(np.shape(u), 9.), np.zeros(np.shape(u))
    roll = lambda i, j, k: np.modf(np.abs(np.sin(i * 127.1 + j * 311.7 + k * 74.7 + seed) * 43758.5453))[0]
    for i in (-1, 0, 1):
        for j in (-1, 0, 1):
            ci, cj = iu + i, iv + j
            du, dv = u - ci - roll(ci, cj, 1), v - cj - roll(ci, cj, 2)
            d = np.hypot(du, dv)
            plane = .55 * (roll(ci, cj, 3) - .5) + lean * ((roll(ci, cj, 4) - .5) * 2 * du + (roll(ci, cj, 5) - .35) * 2 * dv)
            h = np.where(d < d1, plane, h)
            d2 = np.where(d < d1, d1, np.minimum(d2, d))
            d1 = np.minimum(d1, d)
    return size * (h - .16 * np.exp(-((d2 - d1) / .07) ** 2))


class Land:
    def __init__(self, folder):
        self.wall = ndimage.spline_filter(dem(folder, 'wall.tif'), 3, output=np.float32)
        self.range = ndimage.spline_filter(dem(folder, 'range.tif'), 3, output=np.float32)
        raw = dem(folder, 'wall.tif')
        # The creek at the bottom of the canyon becomes the shore. Its height is taken away along the way.
        cols = np.arange(raw.shape[1])
        rows = np.empty(len(cols))
        guess = 1592
        for c in cols:
            a = max(0, guess - 26)
            guess = a + int(np.argmin(raw[a:guess + 26, c]))
            rows[c] = guess
        self.creek = ndimage.gaussian_filter1d(rows, 60)
        self.floor = ndimage.gaussian_filter1d(raw[rows.astype(int), cols], 40)
        # The crest of the range, so that it can stand at one distance and one height behind the ice.
        raw = dem(folder, 'range.tif')[:, :760]
        crest = np.argmax(ndimage.gaussian_filter(raw, 6), 1)
        self.crest = ndimage.gaussian_filter1d(ndimage.median_filter(crest.astype(float), 151), 90)
        self.tall = ndimage.gaussian_filter1d(ndimage.maximum_filter1d(raw.max(1), 61), 70)

    def bank(self, x, z, start, bearing, first, scale, lift, sea, side):
        """One shore. start is a point of the shoreline, bearing the way it runs, first the column of the data there."""
        a = np.radians(bearing)
        along, inland = np.array([np.sin(a), -np.cos(a)]), np.array([-np.cos(a), -np.sin(a)]) * side
        dx, dz = x - start[0], z - start[1]
        s, d = dx * along[0] + dz * along[1], dx * inland[0] + dz * inland[1]
        col = np.abs(first + s * scale / 2)
        c = np.clip(col, 0, len(self.creek) - 1)
        row = np.interp(c, np.arange(len(self.creek)), self.creek) - d * scale / 2
        h = (take(self.wall, col, row) - np.interp(c, np.arange(len(self.floor)), self.floor)) / scale * lift - sea
        # Toward the water it falls away, whatever the far side of the canyon did.
        return np.where(d < 0, np.minimum(h, -sea + d * .35), h)

    def height(self, x, z):
        r, az = np.hypot(x, z), np.arctan2(x, -z)
        left = self.bank(x, z, (-40, -64), -11, -230, 8.6, 1.42, 3.6, 1)
        right = self.bank(x, z, (76, -98), 20.5, 700, 9.5, 1.05, 1.2, -1)
        # The range behind the ice. North runs along the horizon, and its depth is squeezed.
        row = np.clip(640 - np.degrees(az) * 8.6, 0, 1199)
        rows = np.arange(1200)
        col = np.interp(row, rows, self.crest) - (r - 705) * 1.9
        far = (take(self.range, col, row) - 2200) / (np.interp(row, rows, self.tall) - 2200) * 112 + 30
        far = (far - 60 * smooth(640, 545, r) - 300 * smooth(545, 470, r)) * smooth(1.35, .95, np.abs(az))
        # The ice field behind the front. The front itself is a model of its own, see ice.py.
        edge = self.front(az)
        ice = 36 + (r - edge) * .055 + 5 * fbm(x * .012, z * .012, octaves=4, seed=5) + 1.5 * fbm(x * .07, z * .03, octaves=3, seed=9)
        ice = np.where(r > edge + 48, ice, -12)
        h = np.maximum(np.maximum(left, right), np.maximum(far, ice))
        # Granite breaks along joints: ledges that hold snow, and steep faces between them. The layers dip a little.
        dip = h + .10 * x - .06 * z + 5 * fbm(x * .013, z * .013, octaves=4, seed=61)
        for step, share, seed in ((13., .62, 62), (4.6, .55, 63), (1.7, .4, 64)):
            step = step * (1 + .25 * noise(x * .006, z * .006, seed=seed))
            f = dip / step - np.floor(dip / step)
            on = share * smooth(3, 14, h) * smooth(-.25, .25, noise(x * .03, z * .03, seed=seed + 9) + .12)
            h = h + step * (smooth(.0, 1., smooth(.12, .88, f)) - f) * on * np.where(ice >= h - .2, 0, 1)
        near, bare = self.shore(x, z)
        self.bare = bare * (near > h)
        k = 6.
        near = mix(near, -40, smooth(95, 170, r))
        return np.maximum(h, near) + k * .25 * np.maximum(1 - np.abs(h - near) / k, 0) ** 2, np.where((ice >= h - .2) & (r > edge + 48), 1., 0.)

    @staticmethod
    def front(az):
        d = np.degrees(az)
        return 322 + 16 * np.sin(d * .105 + .6) + 7 * np.sin(d * .31 + 2) + .010 * (d - 8) ** 2

    # Where the near shore meets the water: distance inland, from a line through these points.
    LINE = np.array([(6, 60), (2.5, 18), (-1.5, 2), (-2.4, -5.5), (-2.9, -8.6), (-5.2, -12.6), (-8.6, -17.6), (-14.5, -25.5), (-21, -38), (-29, -52),
                     (-37, -66), (-46, -92), (-80, -190), (-130, -330)], float)

    def shore(self, x, z):
        best, sign = np.full(np.shape(x), 1e9), np.ones(np.shape(x))
        wx, wz = x + 1.6 * noise(x * .16, z * .16, seed=3) + .5 * noise(x * .6, z * .6, seed=4), z + 1.6 * noise(x * .16, z * .16, seed=13)
        for (ax, az), (bx, bz) in zip(self.LINE, self.LINE[1:]):
            ex, ez = bx - ax, bz - az
            t = np.clip(((wx - ax) * ex + (wz - az) * ez) / (ex * ex + ez * ez), 0, 1)
            px, pz = wx - ax - t * ex, wz - az - t * ez
            d = np.hypot(px, pz)
            s = np.where(ex * pz - ez * px > 0, 1., -1.)
            sign, best = np.where(d < best, s, sign), np.minimum(d, best)
        d = best * -sign
        self.inland = d
        rise = np.where(d > 0, 1.25 * (1 - np.exp(-d / 1.7)) + .075 * d, .5 * d)
        rough = .55 * fbm(x * .11, z * .11, octaves=3, seed=21) + .8 * fbm(x * .05, z * .05, octaves=3, seed=22)
        snow = rise + rough * smooth(-3, 5, d) * (.6 + .02 * np.clip(d, 0, 40)) - .25 + .035 * fbm(x * 1.1, z * .5, octaves=3, seed=24) - self.track(x, z)
        # Bedrock in tilted slabs. It breaks through the snow along the water and in some knolls farther up.
        where = 1.05 * np.exp(-((d - 1.0) / 2.6) ** 2) + 1.2 * smooth(.02, .42, fbm(x * .085 + 3, z * .085, octaves=2, seed=31)) - .60 + .35 * fbm(x * .3, z * .3, octaves=2, seed=32)
        rock = rise - .30 + .85 * where + .30 * slabs(x, z, 4.6, 41, .36) + .40 * slabs(x, z, 1.7, 42, .40) + .55 * slabs(x, z, .62, 43, .36) + .03 * fbm(x * 5, z * 5, octaves=3, seed=44)
        rock = np.where(d < 0, np.minimum(rock, .55 + .55 * d + .25 * slabs(x, z, 1.7, 42, .4)), rock)
        rock = np.where((d < -3) | (np.hypot(x, z) > 100), -40, rock)
        return np.maximum(snow, rock), smooth(-.02, .06, rock - snow)

    # From the foreground to the foot of the stairs of the station: two runners of a sledge and the steps between them.
    WAY = np.array([(-5.6, 5), (-6.2, -1.5), (-8.2, -7.5), (-12.6, -14), (-18.5, -23), (-26, -32), (-33.5, -41), (-39, -50), (-43, -60), (-49.2, -71.8)], float)

    def track(self, x, z):
        k = np.linspace(0, len(self.WAY) - 1, 160)
        px, pz = CubicSpline(np.arange(len(self.WAY)), self.WAY)(k).T
        run = np.concatenate([[0], np.cumsum(np.hypot(np.diff(px), np.diff(pz)))])
        best, off, along = np.full(np.shape(x), 1e9), np.zeros(np.shape(x)), np.zeros(np.shape(x))
        near = np.hypot(x, z) < 100
        X, Z = x[near], z[near]
        b, o, l = np.full(X.shape, 1e9), np.zeros(X.shape), np.zeros(X.shape)
        for i in range(len(px) - 1):
            ex, ez = px[i + 1] - px[i], pz[i + 1] - pz[i]
            long = np.hypot(ex, ez)
            t = np.clip(((X - px[i]) * ex + (Z - pz[i]) * ez) / long ** 2, 0, 1)
            dx, dz = X - px[i] - t * ex, Z - pz[i] - t * ez
            d = np.hypot(dx, dz)
            o = np.where(d < b, (ex * dz - ez * dx) / long, o)
            l = np.where(d < b, run[i] + t * long, l)
            b = np.minimum(b, d)
        o = o + .07 * noise(l * .5, 3, seed=5)
        dent = 0
        for side in (-.42, .42):
            u = np.abs(o - side)
            dent = dent + .085 * smooth(.13, .07, u) - .03 * np.exp(-((u - .18) / .05) ** 2)
        for side, phase in ((-.13, 0), (.13, .5)):  # A step every 1.3 m with each foot.
            n = (l / 1.3 + phase) % 1 - .5
            u = np.hypot(n * 1.3 / .17, (o - side) / .075)
            dent = dent + .10 * smooth(1.1, .7, u) - .02 * np.exp(-((u - 1.35) / .3) ** 2)
        best[near] = dent * (b < 1.2)
        return np.where(near, best, 0)


def bearing(u):
    """The grid is finer in front of the camera. u from 0 to 1 is the azimuth from -180 to 180 degrees."""
    q = 2 * np.asarray(u) - 1
    return np.pi * (.45 * q + .55 * q ** 3)


COLUMNS = bearing(np.linspace(0, 1, AROUND))


def polar():
    r = NEAR * (FAR / NEAR) ** np.linspace(0, 1, OUT)
    A, R = np.meshgrid(COLUMNS, r)
    return COLUMNS, r, R * np.sin(A), -R * np.cos(A), R


def bake(az, r, x, z, R, h):
    """Normals, light from the sky and shadow of the key light for every point of the grid."""
    lr, la = np.log(r[1] / r[0]), np.gradient(az)[None]
    dr = np.gradient(h, axis=0) / (R * lr)
    da = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / (2 * la * R)
    s, c = np.sin(az)[None], np.cos(az)[None]
    # out = (s, 0, -c), round = (c, 0, s)
    n = np.stack([-(dr * s + da * c), np.ones_like(h), -(-dr * c + da * s)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n


def shade(az, r, x, z, R, h):
    """The share of the key light and of the sky that reaches every point."""
    lo, step = np.log(NEAR), np.log(FAR / NEAR) / (OUT - 1)
    f = h.astype(np.float32)
    def at(px, pz):
        q = np.maximum(np.hypot(px, pz), NEAR)
        a = np.interp(np.arctan2(px, -pz), COLUMNS, np.arange(AROUND))
        return np.where(q > FAR, -50, ndimage.map_coordinates(f, [np.clip((np.log(q) - lo) / step, 0, OUT - 1), a], order=1, mode='nearest'))
    sun = np.ones_like(f)
    t = 1.2
    while t < 420:
        gap = (h + KEY[1] * t - at(x + KEY[0] * t, z + KEY[2] * t)) / t
        sun = np.minimum(sun, smooth(-.035, .035, gap + .02))
        t *= 1.22
    sky = np.zeros_like(f)
    for k in range(10):
        a = tau * (k + .5) / 10
        rise, t = np.zeros_like(f), 2.5
        while t < 200:
            rise = np.maximum(rise, (at(x + np.sin(a) * t, z - np.cos(a) * t) - h) / t)
            t *= 1.8
        sky += (1 - rise / np.sqrt(1 + rise * rise)) ** 1.5 / 10
    return sun, sky


def look(land, out, n=None, h=None, size=(1672, 941), pitch=5.2):
    az, r, x, z, R = land
    w, hh = size
    f = hh / 2 / np.tan(np.radians(25))
    top = (h - EYE[1]) / R
    px = np.arange(w)
    a = np.arctan((px - w / 2 + .5) / f)
    cols = np.interp(a, COLUMNS, np.arange(AROUND)).astype(int)
    im = np.zeros((hh, w), np.float32) + .06
    shade = np.clip(n @ KEY, 0, 1) * .75 + .12 + .25 * np.clip(n[..., 1], 0, 1)
    snow = smooth(.60, .74, n[..., 1] + .10 * np.sin(h * 1.7))
    lum = shade * mix(.22, .9, snow)
    horizon = hh / 2 + f * np.tan(np.radians(pitch))
    for i in range(w):
        t = top[:, cols[i]] / np.cos(a[i])
        y = horizon - t * f
        best = hh
        for k in np.flatnonzero(y < np.minimum.accumulate(np.concatenate([[hh + 1], y[:-1]]))):
            yy = max(0, int(y[k]))
            if yy < best and h[k, cols[i]] > 0:
                im[yy:best, i] = lum[k, cols[i]]
                best = yy
            elif h[k, cols[i]] <= 0:
                best = min(best, max(0, yy))
    Image.fromarray((255 * np.clip(im, 0, 1) ** .6).astype(np.uint8)).save(out)


def scan(folder, name, kind, size):
    im = Image.open(os.path.join(folder, 'acg', name, f'{name}_2K-JPG_{kind}.jpg')).convert('L' if kind == 'Displacement' else 'RGB')
    return np.asarray(im.resize((size, size), Image.LANCZOS)).astype(np.float32) / 255


def scans(folder, g):
    """Scanned rock and snow by ambientCG, packed for shaders/land.slang."""
    height = scan(folder, 'Rock030', 'Displacement', 1024)
    height = np.clip((height - np.percentile(height, 1)) / np.ptp(np.percentile(height, (1, 99))), 0, 1)
    rock = np.dstack([scan(folder, 'Rock030', 'Color', 1024), height])
    bump = np.dstack([scan(folder, 'Rock030', 'NormalDX', 1024)[..., :2], scan(folder, 'Snow006', 'NormalDX', 1024)[..., :2]])
    return g.image(rock, quality=82), g.image(bump, quality=92)


def ground(land, target, folder):
    az, r, x, z, R = polar()
    h, ice = land.height(x, z)
    n = bake(az, r, x, z, R, h)
    look((az, r, x, z, R), os.path.join(target, 'look.png'), n, h)
    if '--look' in sys.argv:
        return
    sun, sky = shade(az, r, x, z, R, h)
    # Where the mountains shade each other the normal turns away from the key light. So the stock light needs no shadow map
    # out there. Close by the sun cascades do it.
    away = np.clip(n @ KEY, 0, 1) * (1 - sun) * smooth(70, 100, R)
    m = n - KEY * away[..., None]
    m /= np.linalg.norm(m, axis=-1, keepdims=True)
    g = Glb()
    maps = np.stack([m[..., 0] * .5 + .5, m[..., 2] * .5 + .5, sky], -1)[:-1, :-1]
    # Three quarters of the size. The mean of two slopes is flatter than both, so the steepness is carried over on its own, and
    # narrow steep bands count more. Otherwise snow would creep over the rock.
    less = lambda a: np.asarray(Image.fromarray(np.float32(a[::-1])).resize((1536, 1536), Image.LANCZOS))
    ux, uz = maps[..., 0] * 2 - 1, maps[..., 1] * 2 - 1
    vx, vz, steep = less(ux), less(uz), np.maximum(less(np.hypot(ux, uz) ** 3), 0) ** (1 / 3)
    gain = np.clip(steep / np.maximum(np.hypot(vx, vz), 1e-4), 1, 1.8) * .5
    maps = np.dstack([vx * gain + .5, vz * gain + .5, less(maps[..., 2])])
    macro = g.image(maps, quality=92)  # v runs outward, so the far end is the top row.
    rock, bump = scans(folder, g)
    # What hides behind a ridge from both ends of the crane shot, lies behind the camera or under water needs less.
    seen = np.zeros_like(h, bool)
    for eye in (2.2, 14):
        up = (h - eye) / R
        seen |= up > np.maximum.accumulate(np.concatenate([np.full((1, up.shape[1]), -9.), up[:-1]]), 0) - .004
    limit = np.where(seen, np.where(R < 46, 2.8, 3.1), 7.) * np.where(np.abs(az)[None] > np.radians(62), 3., 1) * np.where(h < -.9, 40, 1.) * R / 1009
    limit = np.where(h < -.9, np.maximum(limit, .4), limit)
    i, j, t = triangulate(h.astype(np.float32), limit)
    p = np.stack([x[i, j], h[i, j], z[i, j]], 1)
    # Nothing far below the water is ever seen.
    keep = (p[t][:, :, 1].max(1) > -1.6)
    t = t[keep]
    used, t = np.unique(t, return_inverse=True)
    t = t.reshape(-1, 3)
    i, j, p = i[used], j[used], p[used]
    a = np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]])
    t[a[:, 1] < 0] = t[a[:, 1] < 0][:, ::-1]
    uv = np.stack([j / (AROUND - 1), 1 - i / (OUT - 1)], 1)  # glTF counts v from the top.
    c = np.stack([ice[i, j], land.bare[i, j], np.zeros(len(i))], 1)
    stone = g.material('Ground', base=rock, normal=bump, orm=macro)
    # Two parts, so that rounding the numbers for a small file stays below 2 mm close by. They overlap by a strip.
    r = np.hypot(p[:, 0], p[:, 2])
    for name, part in (('Near', r[t].min(1) < 46), ('Far', r[t].max(1) > 44)):
        used, tri = np.unique(t[part], return_inverse=True)
        g.mesh(name, stone, p[used], tri.reshape(-1, 3), (0, 1, 0), uv[used], c[used])
        print(name, part.sum())
    g.save(os.path.join(target, 'land.glb'))
    np.savez_compressed(os.path.join(target, 'land.npz'), h=h.astype(np.float32), ice=ice.astype(np.uint8), sun=sun.astype(np.float16), sky=sky.astype(np.float16))


if __name__ == '__main__':
    data, target = sys.argv[1:3]
    os.makedirs(target, exist_ok=True)
    ground(Land(data), target, data)
