# SPDX-License-Identifier: MIT
"""What the models of the fjord share: noise, pictures and GLB files."""
import os
import numpy as np

tau = 2 * np.pi


def smooth(a, b, x):
    t = np.clip((np.asarray(x, float) - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    return a + (b - a) * t


def _hash(ix, iy, iz, seed):
    h = (ix.astype(np.uint32) * np.uint32(374761393) + iy.astype(np.uint32) * np.uint32(668265263)
         + iz.astype(np.uint32) * np.uint32(2147483647) + np.uint32(seed * 1274126177 & 0xffffffff))
    h = (h ^ (h >> np.uint32(13))) * np.uint32(1274126177)
    h = (h ^ (h >> np.uint32(16))) * np.uint32(2246822519)
    return h ^ (h >> np.uint32(13))


def noise(x, y, z=None, seed=0):
    """Gradient noise, about -1 to 1. Arrays of any shape."""
    x, y = np.asarray(x, np.float32), np.asarray(y, np.float32)
    z = np.zeros((), np.float32) if z is None else np.asarray(z, np.float32)
    x, y, z = np.broadcast_arrays(x, y, z)
    fx, fy, fz = np.floor(x), np.floor(y), np.floor(z)
    ix, iy, iz = fx.astype(np.int64), fy.astype(np.int64), fz.astype(np.int64)
    dx, dy, dz = x - fx, y - fy, z - fz
    u, v, w = (d * d * d * (d * (d * 6 - 15) + 10) for d in (dx, dy, dz))
    out = np.zeros(x.shape, np.float32)
    with np.errstate(over='ignore'):
        for i in (0, 1):
            for j in (0, 1):
                for k in (0, 1):
                    h = _hash(ix + i, iy + j, iz + k, seed)
                    a, b, c = dx - i, dy - j, dz - k
                    g = h & np.uint32(15)
                    p = np.where(g < 8, a, b)
                    q = np.where(g < 4, b, np.where((g == 12) | (g == 14), a, c))
                    d = np.where(h & np.uint32(16), -p, p) + np.where(h & np.uint32(32), -q, q)
                    out += d * (u if i else 1 - u) * (v if j else 1 - v) * (w if k else 1 - w)
    return out


def fbm(x, y, z=None, octaves=5, seed=0, gain=.5, lacunarity=2.03, ridged=False):
    out, a, total = 0, 1., 0.
    for o in range(octaves):
        n = noise(x, y, z, seed + o * 17)
        out = out + a * ((1 - 2 * np.abs(n)) if ridged else n)
        total += a
        a *= gain
        x, y = np.asarray(x) * lacunarity + 11.3, np.asarray(y) * lacunarity + 4.7
        z = None if z is None else np.asarray(z) * lacunarity + 7.9
    return out / total


def cells(x, y, seed=0):
    """Distances to the nearest and second nearest of scattered points, and the number of the nearest one."""
    x, y = np.asarray(x, np.float32), np.asarray(y, np.float32)
    ix, iy = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
    d1 = np.full(x.shape, 9., np.float32)
    d2, near = d1.copy(), np.zeros(x.shape, np.float32)
    with np.errstate(over='ignore'):
        for i in (-1, 0, 1):
            for j in (-1, 0, 1):
                h = _hash(ix + i, iy + j, np.zeros_like(ix), seed)
                px = ix + i + (h & np.uint32(1023)) / 1023.
                py = iy + j + ((h >> np.uint32(10)) & np.uint32(1023)) / 1023.
                d = np.hypot(px - x, py - y).astype(np.float32)
                first = d < d1
                d2 = np.where(first, d1, np.minimum(d2, d))
                near = np.where(first, ((h >> np.uint32(20)) & np.uint32(1023)) / 1023., near)
                d1 = np.where(first, d, d1)
    return d1, d2, near


def srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= .0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - .055)


# ---- GLB files --------------------------------------------------------------------------------------------
class Glb:
    def __init__(self):
        self.doc = dict(asset=dict(version='2.0', generator='fjord/author/kit.py'), scene=0, scenes=[dict(nodes=[])], nodes=[], meshes=[],
                        materials=[], accessors=[], bufferViews=[], buffers=[], extensionsUsed=[])
        self.data = bytearray()

    def _view(self, raw, target=None):
        self.data += b'\0' * (-len(self.data) % 4)
        v = dict(buffer=0, byteOffset=len(self.data), byteLength=len(raw))
        if target:
            v['target'] = target
        self.data += raw
        self.doc['bufferViews'].append(v)
        return len(self.doc['bufferViews']) - 1

    def _accessor(self, a, kind, target=34962, normalized=False):
        a = np.ascontiguousarray(a)
        types = {'f': 5126, 'I': 5125, 'H': 5123, 'B': 5121}
        o = dict(bufferView=self._view(a.tobytes(), target), componentType=types[a.dtype.char if a.dtype.char != 'L' else 'I'], count=len(a), type=kind)
        if normalized:
            o['normalized'] = True
        if kind == 'VEC3' and a.dtype.char == 'f':
            o['min'], o['max'] = a.min(0).tolist(), a.max(0).tolist()
        self.doc['accessors'].append(o)
        return len(self.doc['accessors']) - 1

    def image(self, pixels, colour=False, quality=90, lossless=False):
        """An array of rows, top first, 0 to 1. colour: the values are linear light."""
        import io
        from PIL import Image
        values = srgb(pixels) if colour else np.clip(pixels, 0, 1)
        out = io.BytesIO()
        Image.fromarray((values * 255 + .5).astype(np.uint8)).save(out, 'WEBP', quality=quality, lossless=lossless, method=6, exact=True)
        return self._picture(out.getvalue())

    def file(self, path):
        with open(path, 'rb') as f:
            return self._picture(f.read())

    def _picture(self, raw):
        d = self.doc
        d.setdefault('images', []).append(dict(bufferView=self._view(raw), mimeType='image/webp'))
        d.setdefault('samplers', [dict(magFilter=9729, minFilter=9987, wrapS=10497, wrapT=10497)])
        d.setdefault('textures', []).append(dict(sampler=0, extensions=dict(EXT_texture_webp=dict(source=len(d['images']) - 1))))
        for name in ('extensionsUsed', 'extensionsRequired'):
            if 'EXT_texture_webp' not in d.setdefault(name, []):
                d[name].append('EXT_texture_webp')
        return len(d['textures']) - 1

    def material(self, name, colour=(1, 1, 1), rough=1., metal=0., glow=None, base=None, normal=None, orm=None, double=False, blend=False):
        p = dict(baseColorFactor=[*map(float, colour), 1.][:4], roughnessFactor=rough, metallicFactor=metal)
        m = dict(name=name, pbrMetallicRoughness=p)
        if base is not None:
            p['baseColorTexture'] = dict(index=base)
        if orm is not None:
            p['metallicRoughnessTexture'] = dict(index=orm)
            m['occlusionTexture'] = dict(index=orm)
            p['metallicFactor'] = 1.
        if normal is not None:
            m['normalTexture'] = dict(index=normal)
        if glow:
            m['emissiveFactor'] = [float(min(1, g / max(glow))) for g in glow]
            m['extensions'] = dict(KHR_materials_emissive_strength=dict(emissiveStrength=float(max(glow))))
            if 'KHR_materials_emissive_strength' not in self.doc['extensionsUsed']:
                self.doc['extensionsUsed'].append('KHR_materials_emissive_strength')
        if double:
            m['doubleSided'] = True
        if blend:
            m['alphaMode'] = 'BLEND'
        self.doc['materials'].append(m)
        return len(self.doc['materials']) - 1

    def skeleton(self, joints):
        """joints: name, parent name or None, place in the model. Joints turn along the axes of the model."""
        d, first = self.doc, len(self.doc['nodes'])
        number = {name: k for k, (name, _, _) in enumerate(joints)}
        at = {name: np.asarray(p, float) for name, _, p in joints}
        for name, parent, p in joints:
            d['nodes'].append(dict(name=name, translation=(at[name] - (at[parent] if parent else 0)).tolist()))
        for name, parent, _ in joints:
            if parent:
                d['nodes'][first + number[parent]].setdefault('children', []).append(first + number[name])
            else:
                d['scenes'][0]['nodes'].append(first + number[name])
        inverse = np.tile(np.eye(4, dtype=np.float32), (len(joints), 1, 1))
        for k, (name, _, _) in enumerate(joints):
            inverse[k, 3, :3] = -at[name]  # Column-major, so the place is the last row here.
        d['skins'] = [dict(joints=[first + k for k in range(len(joints))], inverseBindMatrices=self._accessor(inverse.reshape(-1, 16), 'MAT4', None))]
        # One clip that holds the rest pose. The world drives the joints itself.
        time = self._accessor(np.float32([0, 1]), 'SCALAR', None)
        d['accessors'][time].update(min=[0.], max=[1.])
        still = self._accessor(np.float32([[0, 0, 0, 1]] * 2), 'VEC4', None)
        d['animations'] = [dict(name='Rest', samplers=[dict(input=time, output=still, interpolation='LINEAR')],
                                channels=[dict(sampler=0, target=dict(node=first, path='rotation'))])]

    def mesh(self, name, material, position, index, normal=None, uv=None, colour=None, weights=None):
        """weights: one column for each joint. normal: one direction for all where the shader finds it in a picture. Such a part gets
        one tangent too, so neither costs anything in the download."""
        at = dict(POSITION=self._accessor(np.asarray(position, np.float32), 'VEC3'))
        if normal is not None:
            one = np.ndim(normal) == 1
            at['NORMAL'] = self._accessor(np.float32(np.broadcast_to(normal, np.shape(position))), 'VEC3')
            if one:
                at['TANGENT'] = self._accessor(np.float32([[1, 0, 0, 1]] * len(position)), 'VEC4')
        if uv is not None:
            at['TEXCOORD_0'] = self._accessor(np.asarray(uv, np.float32), 'VEC2')
        if colour is not None:
            c = np.ones((len(position), 4), np.float32)
            c[:, :np.shape(colour)[1]] = colour
            at['COLOR_0'] = self._accessor((np.clip(c, 0, 1) * 255 + .5).astype(np.uint8), 'VEC4', normalized=True)
        node = dict(name=name, mesh=len(self.doc['meshes']))
        if weights is not None:
            order = np.argsort(-weights, 1)[:, :4]
            w = np.take_along_axis(weights, order, 1)
            w = w / w.sum(1, keepdims=True)
            at['JOINTS_0'] = self._accessor(np.where(w > 0, order, 0).astype(np.uint8), 'VEC4')
            at['WEIGHTS_0'] = self._accessor(w.astype(np.float32), 'VEC4')
            node['skin'] = 0
        part = dict(attributes=at, indices=self._accessor(np.asarray(index, np.uint32).ravel(), 'SCALAR', 34963), material=material)
        self.doc['meshes'].append(dict(name=name, primitives=[part]))
        self.doc['nodes'].append(node)
        self.doc['scenes'][0]['nodes'].append(len(self.doc['nodes']) - 1)

    def save(self, path):
        import json
        import struct
        self.data += b'\0' * (-len(self.data) % 4)
        self.doc['buffers'] = [dict(byteLength=len(self.data))]
        if not self.doc['extensionsUsed']:
            del self.doc['extensionsUsed']
        text = json.dumps(self.doc, separators=(',', ':')).encode()
        text += b' ' * (-len(text) % 4)
        with open(path, 'wb') as f:
            f.write(struct.pack('<III', 0x46546c67, 2, 28 + len(text) + len(self.data)) + struct.pack('<II', len(text), 0x4e4f534a) + text
                    + struct.pack('<II', len(self.data), 0x4e4942) + self.data)
        print('wrote', path, os.path.getsize(path), 'bytes', sum(self.doc['accessors'][m['primitives'][0]['indices']]['count'] // 3 for m in self.doc['meshes']), 'triangles')


def triangulate(height, limit):
    """A mesh of right triangles over a grid of 2^n + 1 points a side that keeps within limit of every height. limit is a
    number or a grid. Returns the used points as rows and columns, and the triangles."""
    n = height.shape[0] - 1
    assert height.shape == (n + 1, n + 1) and n & (n - 1) == 0
    e = np.zeros_like(height, np.float32)
    h, w = height, 1 / np.broadcast_to(np.asarray(limit, np.float32), height.shape)
    s = 1
    while s < n:
        k = 2 * s
        # Middles of level and upright long sides.
        e[::k, s::k] = np.abs(h[::k, s::k] - .5 * (h[::k, :-1:k] + h[::k, k::k])) * w[::k, s::k]
        e[s::k, ::k] = np.abs(h[s::k, ::k] - .5 * (h[:-1:k, ::k] + h[k::k, ::k])) * w[s::k, ::k]
        if s > 1:
            q = s // 2
            c = e[q::s, q::s]  # Middles of the squares one step finer, s apart.
            pad = np.pad(c, 1)
            for part, (r0, c0) in ((e[::k, s::k], (0, 1)), (e[s::k, ::k], (1, 0))):
                for i in (0, 1):
                    for j in (0, 1):
                        a = pad[r0 + i::2, c0 + j::2][:part.shape[0], :part.shape[1]]
                        np.maximum(part, a, out=part)
        # Middles of the squares. Their long side runs through the middle of the next larger square.
        c = h[s::k, s::k]
        a, b = h[:-1:k, :-1:k] + h[k::k, k::k], h[:-1:k, k::k] + h[k::k, :-1:k]
        i, j = np.indices(c.shape)
        down = (i + j) % 2 == 0
        m = np.abs(c - .5 * np.where(down, a, b)) * w[s::k, s::k]
        for d in (e[:-1:k, s::k], e[k::k, s::k], e[s::k, :-1:k], e[s::k, k::k]):
            np.maximum(m, d, out=m)
        e[s::k, s::k] = m
        s = k
    # Both triangles of the whole square, long side first, then split what is too coarse.
    tri = np.array([[[0, 0], [n, n], [n, 0]], [[n, n], [0, 0], [0, n]]], np.int32)
    done = []
    while len(tri):
        a, b, c = tri[:, 0], tri[:, 1], tri[:, 2]
        m = (a + b) // 2
        fine = np.abs(a - c).sum(1) <= 1
        split = ~fine & (e[m[:, 0], m[:, 1]] > 1)
        done.append(tri[~split])
        a, b, c, m = a[split], b[split], c[split], m[split]
        tri = np.concatenate([np.stack([c, a, m], 1), np.stack([b, c, m], 1)])
    tri = np.concatenate(done)
    key = tri[..., 0].astype(np.int64) * (n + 1) + tri[..., 1]
    used, index = np.unique(key, return_inverse=True)
    return used // (n + 1), used % (n + 1), index.reshape(-1, 3)
