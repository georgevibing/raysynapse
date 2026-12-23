# SPDX-License-Identifier: MIT
"""Shared modelling kit for Meridian's Blender 5.1 scripts. Metres, Y up, +Z towards the arrival gate.

A Part gathers faces with metric texture coordinates and a tint for each vertex. finish() turns it into
a Blender mesh with smooth normals, crisp edges and, for scenery, occlusion baked into the vertex colours."""
import bpy
import os
import random
from math import cos, sin, pi, tau, hypot, atan2, sqrt, ceil

LIGHT = 1 / 3.2  # The sky picture keeps headroom above white, so every light in this game is as much darker.
HERE = os.path.dirname(os.path.abspath(__file__))


def pos(p):
    return (p[0], -p[2], p[1])


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.system = 'METRIC'


# ---- Materials -------------------------------------------------------------------------------------

def material(name, colour=(1, 1, 1), rough=.6, metal=0., glow=None, maps=None, bump=1., cutout=False, double=False,
             lamp=None):
    """maps names a set in textures/: NAME-colour, NAME-normal and NAME-orm. Missing maps are skipped.
    lamp is a grey picture in textures/ that shapes the glow."""
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    tree = m.node_tree
    b = tree.nodes['Principled BSDF']
    b.inputs['Roughness'].default_value = rough
    b.inputs['Metallic'].default_value = metal
    b.inputs['Base Color'].default_value = (*colour, 1)
    m.use_backface_culling = not double

    def image(kind, data):
        for ext in ('.jpg', '.png'):
            path = os.path.join(HERE, 'textures', f'{maps}-{kind}{ext}')
            if os.path.exists(path):
                node = tree.nodes.new('ShaderNodeTexImage')
                node.image = bpy.data.images.load(path, check_existing=True)
                if data:
                    node.image.colorspace_settings.name = 'Non-Color'
                return node
        return None

    def times(socket, factor):
        node = tree.nodes.new('ShaderNodeMath')
        node.operation = 'MULTIPLY'
        node.inputs[1].default_value = factor
        tree.links.new(socket, node.inputs[0])
        return node.outputs[0]

    if maps:
        base = image('colour', False)
        if base:
            mix = tree.nodes.new('ShaderNodeMix')
            mix.data_type = 'RGBA'
            mix.blend_type = 'MULTIPLY'
            mix.inputs['Factor'].default_value = 1
            mix.inputs[7].default_value = (*colour, 1)
            tree.links.new(base.outputs['Color'], mix.inputs[6])
            tree.links.new(mix.outputs[2], b.inputs['Base Color'])
            if cutout:
                cut = tree.nodes.new('ShaderNodeMath')
                cut.operation = 'GREATER_THAN'
                cut.inputs[1].default_value = .45
                tree.links.new(base.outputs['Alpha'], cut.inputs[0])
                tree.links.new(cut.outputs[0], b.inputs['Alpha'])
        orm = image('orm', True)
        if orm:
            split = tree.nodes.new('ShaderNodeSeparateColor')
            tree.links.new(orm.outputs['Color'], split.inputs[0])
            tree.links.new(times(split.outputs['Green'], rough), b.inputs['Roughness'])
            tree.links.new(times(split.outputs['Blue'], metal), b.inputs['Metallic'])
        normal = image('normal', True)
        if normal:
            node = tree.nodes.new('ShaderNodeNormalMap')
            node.inputs['Strength'].default_value = bump
            tree.links.new(normal.outputs['Color'], node.inputs['Color'])
            tree.links.new(node.outputs['Normal'], b.inputs['Normal'])
    if glow:
        peak = max(glow)
        b.inputs['Emission Strength'].default_value = peak * LIGHT
        b.inputs['Emission Color'].default_value = (*[g / peak for g in glow], 1)
        if lamp:
            node = tree.nodes.new('ShaderNodeTexImage')
            node.image = lamp if isinstance(lamp, bpy.types.Image) else bpy.data.images.load(os.path.join(HERE, 'textures', lamp), check_existing=True)
            tint = tree.nodes.new('ShaderNodeMix')
            tint.data_type = 'RGBA'
            tint.blend_type = 'MULTIPLY'
            tint.inputs['Factor'].default_value = 1
            tint.inputs[7].default_value = (*[g / peak for g in glow], 1)
            tree.links.new(node.outputs['Color'], tint.inputs[6])
            tree.links.new(tint.outputs[2], b.inputs['Emission Color'])
    return m


# ---- Geometry --------------------------------------------------------------------------------------

class Part:
    """Faces by material. Texture coordinates are in metres until finish() divides by the material's tile."""

    def __init__(self, name, seed=1):
        self.name, self.rng = name, random.Random(seed)
        self.v, self.f, self.uv, self.m, self.c = [], [], [], [], []
        self.slots = []

    def slot(self, m):
        if m not in self.slots:
            self.slots.append(m)
        return self.slots.index(m)

    def add(self, m, vs, fs, uvs, tint=(1, 1, 1), warp=None):
        """uvs holds one list of metric pairs for each face."""
        n = len(self.v)
        self.v.extend(warp(v) if warp else v for v in vs)
        s = self.slot(m)
        for f, uv in zip(fs, uvs):
            self.f.append([i + n for i in f])
            self.uv.append(uv)
            self.m.append(s)
        self.c.extend([tint] * len(vs))

    def shade(self, spread=.1, warm=.04):
        """A tint for one stone. Neighbours differ a little in value and in warmth."""
        a, b = 1 - self.rng.random() * spread, (self.rng.random() - .5) * warm
        return (min(1, a + b), a, max(0, a - b))

    def shift(self):
        return (self.rng.uniform(0, 7), self.rng.uniform(0, 7))

    # A box with rounded edges. Main faces stay flat and the edges carry the highlight.
    def box(self, m, at, size, edge=.012, tint=None, warp=None, turn=0, skip='', grain='x', offset=None):
        """skip lists hidden faces, for example '-y' or '-y+z'. grain is the axis stone layers run along."""
        tint = tint or (1, 1, 1)
        h = [s / 2 for s in size]
        e = min(edge, *(x * .45 for x in h))
        ou, ov = offset or self.shift()
        cs, sn = cos(turn), sin(turn)

        def place(p):
            q = (at[0] + p[0] * cs + p[2] * sn, at[1] + p[1], at[2] - p[0] * sn + p[2] * cs)
            return warp(q) if warp else q

        vs, fs, uvs, index, faces = [], [], [], {}, []
        hidden = {skip[i:i + 2] for i in range(0, len(skip), 2)}

        def corner(axis, side, a, b):
            key = (axis, side, a, b)
            if key not in index:
                p = [0, 0, 0]
                p[axis] = side * h[axis]
                for k, t in (((axis + 1) % 3, a), ((axis + 2) % 3, b)):  # No chamfer towards a hidden face.
                    p[k] = t * (h[k] - (0 if ('+' if t > 0 else '-') + 'xyz'[k] in hidden else e))
                index[key] = len(vs)
                faces.append(axis)
                vs.append(p)
            return index[key]

        def chart(ids):
            # Every corner keeps the chart of its own main face. Chamfers then need no extra vertices.
            out = []
            for i in ids:
                p, axis = vs[i], faces[i]
                if axis == 1:
                    u, v = (p[0], p[2]) if grain != 'z' else (p[2], p[0])
                elif axis == 0:
                    u, v = (p[2], p[1])
                else:
                    u, v = (p[0], p[1])
                if grain == 'y':
                    u, v = v, u
                out.append((u + ou, v + ov))
            return out

        for axis in range(3):
            for side in (-1, 1):
                if ('+' if side > 0 else '-') + 'xyz'[axis] in hidden:
                    continue
                ids = [corner(axis, side, *s) for s in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
                if side < 0:
                    ids.reverse()
                fs.append(ids)
                uvs.append(chart(ids))
        for axis in range(3):  # Edges parallel to axis.
            b, c = (axis + 1) % 3, (axis + 2) % 3
            for sb in (-1, 1):
                for sc in (-1, 1):
                    if any(('+' if s > 0 else '-') + 'xyz'[k] in hidden for s, k in ((sb, b), (sc, c))):
                        continue
                    ids = [corner(b, sb, sc, -1), corner(c, sc, -1, sb), corner(c, sc, 1, sb), corner(b, sb, sc, 1)]
                    if sb * sc < 0:
                        ids.reverse()
                    fs.append(ids)
                    uvs.append(chart(ids))
        for sx in (-1, 1):
            for sy in (-1, 1):
                for sz in (-1, 1):
                    if any(('+' if s > 0 else '-') + 'xyz'[k] in hidden for k, s in enumerate((sx, sy, sz))):
                        continue
                    ids = [corner(0, sx, sy, sz), corner(1, sy, sz, sx), corner(2, sz, sx, sy)]
                    if sx * sy * sz < 0:
                        ids.reverse()
                    fs.append(ids)
                    uvs.append(chart(ids))
        self.add(m, [place(v) for v in vs], fs, uvs, tint)

    # A profile of (radius, height) pairs, turned round the vertical through `at`.
    def lathe(self, m, at, profile, n=32, tint=None, warp=None, arc=tau, start=0., axis='y', tile=1., flutes=None,
              shades=None, spin=0.):
        """axis 'z' lays the turning axis along +Z, 'x' along +X. shades gives a tint for each profile point."""
        closed = abs(arc - tau) < 1e-6
        reach = max(r for r, _ in profile)
        around = max(1, round(reach * arc / tile)) * tile if closed else reach * arc
        vs, tints, along, lengths = [], [], 0, []
        for k, (r, h) in enumerate(profile):
            if k:
                along += hypot(r - profile[k - 1][0], h - profile[k - 1][1])
            lengths.append(along)
        cols = n + 1
        ou, ov = self.shift()
        for k, (r, h) in enumerate(profile):
            for i in range(cols if not closed else n):
                t = start + arc * i / n + spin
                q = r * (flutes(t, k) if flutes else 1)
                p = (q * sin(t), h, q * cos(t))
                if axis == 'z':
                    p = (q * cos(t), q * sin(t), h)
                elif axis == 'x':
                    p = (h, q * cos(t), q * sin(t))
                p = (at[0] + p[0], at[1] + p[1], at[2] + p[2])
                vs.append(warp(p) if warp else p)
                tints.append(shades[k] if shades else tint or (1, 1, 1))
        w = cols if not closed else n
        fs, uvs = [], []
        for k in range(len(profile) - 1):
            for i in range(n):
                a, b = k * w + i, k * w + (i + 1) % w if closed else k * w + i + 1
                c, d = b + w, a + w
                u0, u1 = around * i / n + ou, around * (i + 1) / n + ou
                v0, v1 = lengths[k] + ov, lengths[k + 1] + ov
                quad, uv = [a, b, c, d], [(u0, v0), (u1, v0), (u1, v1), (u0, v1)]
                if profile[k][0] < 1e-6:
                    quad, uv = [a, c, d], [uv[0], uv[2], uv[3]]
                elif profile[k + 1][0] < 1e-6:
                    quad, uv = [a, b, d], [uv[0], uv[1], uv[3]]
                fs.append(quad)
                uvs.append(uv)
        first = len(self.v)
        self.add(m, vs, fs, uvs, (1, 1, 1))
        self.c[first:] = tints

    # A closed ring with a profile of (radius, depth) corners, for bands, tori and rims.
    def ring(self, m, at, r, section, n=64, axis='y', tint=None, warp=None, tile=1., arc=tau, start=0.):
        loop, n = [(r + a, b) for a, b in section], max(8, round(n * .75))
        self.lathe(m, at, loop + [loop[0]], n, tint, warp, arc, start, axis, tile)

    # Sweep a section of (out, up) corners along level points. Corners are mitred.
    def sweep(self, m, path, section, tint=None, closed=False, caps=True):
        ou, ov = self.shift()
        count = len(path)
        vs, fs, uvs = [], [], []
        span, along = [0], 0
        for a, b in zip(path, path[1:]):
            along += hypot(b[0] - a[0], b[2] - a[2])
            span.append(along)
        ring = [0]
        for a, b in zip(section, section[1:]):
            ring.append(ring[-1] + hypot(b[0] - a[0], b[1] - a[1]))
        for k, p in enumerate(path):
            before = path[k - 1] if k or closed else None
            after = path[(k + 1) % count] if k + 1 < count or closed else None

            def out(a, b):
                x, z = b[0] - a[0], b[2] - a[2]
                l = hypot(x, z)
                return (-z / l, x / l)
            sides = [out(before, p)] if before else []
            if after:
                sides.append(out(p, after))
            nx, nz = sum(s[0] for s in sides), sum(s[1] for s in sides)
            l = hypot(nx, nz)
            nx, nz = nx / l, nz / l
            grow = 1 / max(.3, nx * sides[0][0] + nz * sides[0][1])
            vs.extend((p[0] + nx * grow * o, p[1] + u, p[2] + nz * grow * o) for o, u in section)
        s = len(section)
        for k in range(count if closed else count - 1):
            for j in range(s - 1):
                a, b = k * s + j, (k + 1) % count * s + j
                x0, x1 = span[k] + ou, (span[k + 1] if k + 1 < count else along + 1) + ou
                fs.append([a, b, b + 1, a + 1])
                uvs.append([(x0, ring[j] + ov), (x1, ring[j] + ov), (x1, ring[j + 1] + ov), (x0, ring[j + 1] + ov)])
        if caps and not closed:
            for k, flip in ((0, False), (count - 1, True)):
                ids = [k * s + j for j in range(s)]
                uv = [(o + ou, u + ov) for o, u in section]
                fs.append(ids[::-1] if flip else ids)
                uvs.append(uv[::-1] if flip else uv)
        self.add(m, vs, fs, uvs, tint or (1, 1, 1))

    # A tube through points, with a radius for each.
    def tube(self, m, points, radii, n=12, tint=None, tile=1., cap=True):
        from mathutils import Vector
        pts = [Vector(p) for p in points]
        rad = radii if isinstance(radii, (list, tuple)) else [radii] * len(pts)
        vs, fs, uvs, along, last = [], [], [], 0, None
        side = None
        lengths = []
        for k, p in enumerate(pts):
            d = (pts[min(k + 1, len(pts) - 1)] - pts[max(k - 1, 0)]).normalized()
            if side is None:
                side = d.cross(Vector((0, 1, 0)) if abs(d.y) < .9 else Vector((1, 0, 0))).normalized()
            side = (side - d * side.dot(d)).normalized()
            up = d.cross(side)
            along += (p - pts[k - 1]).length if k else 0
            lengths.append(along)
            for i in range(n):
                t = tau * i / n
                q = p + (side * cos(t) + up * sin(t)) * rad[k]
                vs.append(tuple(q))
        for k in range(len(pts) - 1):
            for i in range(n):
                a, b = k * n + i, k * n + (i + 1) % n
                fs.append([a, b, b + n, a + n])
                c = tau * max(rad)
                uvs.append([(c * i / n, lengths[k]), (c * (i + 1) / n, lengths[k]),
                            (c * (i + 1) / n, lengths[k + 1]), (c * i / n, lengths[k + 1])])
        if cap:
            for k, flip in ((0, True), (len(pts) - 1, False)):
                ids = [k * n + i for i in range(n)]
                uv = [(rad[k] * cos(tau * i / n), rad[k] * sin(tau * i / n)) for i in range(n)]
                fs.append(ids[::-1] if flip else ids)
                uvs.append(uv[::-1] if flip else uv)
        self.add(m, vs, fs, uvs, tint or (1, 1, 1))

    # A rivet or bolt: a low dome on a flange, looking along `to`.
    def rivet(self, m, at, to, r=.02, n=8, high=.55):
        from mathutils import Vector
        d = Vector(to).normalized()
        a = d.cross(Vector((0, 1, 0)) if abs(d.y) < .9 else Vector((1, 0, 0))).normalized()
        b = d.cross(a)
        c = Vector(at)
        rings = ((1.0, 0), (.86, high * .55), (.45, high * .92)) if n > 6 else ((1.0, 0),)
        last = len(rings) - 1
        vs = [tuple(c + (a * cos(tau * i / n) + b * sin(tau * i / n)) * r * q + d * r * h) for q, h in rings for i in range(n)]
        vs.append(tuple(c + d * r * high))
        flat = [(cos(tau * i / n) * r * q, sin(tau * i / n) * r * q) for q, h in rings for i in range(n)] + [(0, 0)]
        fs = [[k * n + i, k * n + (i + 1) % n, (k + 1) * n + (i + 1) % n, (k + 1) * n + i] for k in range(last) for i in range(n)]
        fs += [[last * n + i, last * n + (i + 1) % n, (last + 1) * n] for i in range(n)]
        uvs = [[flat[i] for i in f] for f in fs]
        self.add(m, vs, fs, uvs)

    # A grid of points from f(u, v). Used for cloth, shells and panels.
    def sheet(self, m, f, nu, nv, uv=None, tint=None, both=False):
        vs = [f(i / nu, j / nv) for j in range(nv + 1) for i in range(nu + 1)]
        fs, uvs = [], []
        uv = uv or (lambda a, b: (a, b))
        for j in range(nv):
            for i in range(nu):
                a = j * (nu + 1) + i
                fs.append([a, a + 1, a + nu + 2, a + nu + 1])
                uvs.append([uv(i / nu, j / nv), uv((i + 1) / nu, j / nv), uv((i + 1) / nu, (j + 1) / nv), uv(i / nu, (j + 1) / nv)])
        self.add(m, vs, fs, uvs, tint or (1, 1, 1))
        if both:
            self.add(m, vs, [f[::-1] for f in fs], [u[::-1] for u in uvs], tint or (1, 1, 1))

    def finish(self, materials, tiles, crease=50, origin=(0, 0, 0), weighted=True, grid=1):
        """tiles gives the metres one texture repeat covers for each material name."""
        me = bpy.data.meshes.new(self.name)
        # Quarter-millimetre steps. Fewer distinct values make a much smaller download.
        near = lambda x, q: round(x * q) / q
        me.from_pydata([pos([near(a - b, 4096 * grid) for a, b in zip(v, origin)]) for v in self.v], [], self.f)
        for s in self.slots:
            me.materials.append(materials[s])
        layer = me.uv_layers.new(name='UVMap')
        colour = me.color_attributes.new('Tint', 'FLOAT_COLOR', 'POINT')
        me.polygons.foreach_set('material_index', self.m)
        plain = [not any(n.type == 'TEX_IMAGE' for n in materials[s].node_tree.nodes) for s in self.slots]
        flat = []
        for uv, s in zip(self.uv, self.m):
            t = tiles.get(self.slots[s], 1)
            if plain[s]:  # No maps: one shared coordinate lets the importer weld more points.
                flat.extend((0., 0.) * len(uv))
                continue
            for u, v in uv:
                flat.extend((near(u / t, 2048), near(v / t, 2048)))
        layer.data.foreach_set('uv', flat)
        colour.data.foreach_set('color', [x for c in self.c for x in (*c, 1)])
        me.color_attributes.active_color = colour
        me.polygons.foreach_set('use_smooth', [True] * len(me.polygons))
        me.set_sharp_from_angle(angle=crease * pi / 180)
        me.validate(clean_customdata=False)
        me.update()
        ob = bpy.data.objects.new(self.name, me)
        bpy.context.scene.collection.objects.link(ob)
        ob.location = pos(origin)
        if weighted:  # Large faces stay flat, their rounded edges carry the highlight.
            weigh = ob.modifiers.new('Weighted', 'WEIGHTED_NORMAL')
            weigh.keep_sharp = True
            bpy.context.view_layer.objects.active = ob  # Applied here, so that copies can share the mesh.
            bpy.ops.object.modifier_apply(modifier=weigh.name)
        return ob


def painted(name, picture, data=True):
    """An image from a numpy array of rows from the bottom up, with 1, 3 or 4 channels from 0 to 1."""
    import numpy as np
    high, wide = picture.shape[:2]
    image = bpy.data.images.new(name, wide, high, alpha=True)
    if data:
        image.colorspace_settings.name = 'Non-Color'
    full = np.ones((high, wide, 4), np.float32)
    full[..., :picture.shape[2]] = np.clip(picture, 0, 1)
    image.pixels.foreach_set(full.ravel())
    image.pack()
    return image


def rounded(points, radius=.02, steps=3):
    """Round the inner corners of an open profile. A point may carry its own radius as a third value."""
    out = [points[0][:2]]
    for a, p, b in zip(points, points[1:], points[2:]):
        r = p[2] if len(p) > 2 else radius
        la, lb = hypot(a[0] - p[0], a[1] - p[1]), hypot(b[0] - p[0], b[1] - p[1])
        if r <= 0 or la < 1e-6 or lb < 1e-6:
            out.append(p[:2])
            continue
        q = min(r, la * .45, lb * .45)
        s = (p[0] + (a[0] - p[0]) * q / la, p[1] + (a[1] - p[1]) * q / la)
        e = (p[0] + (b[0] - p[0]) * q / lb, p[1] + (b[1] - p[1]) * q / lb)
        for i in range(steps + 1):
            t = i / steps
            out.append(tuple((1 - t) ** 2 * s[k] + 2 * t * (1 - t) * p[k] + t * t * e[k] for k in (0, 1)))
    out.append(points[-1][:2])
    return out


def rect(w, h, e=.006):
    """A rounded rectangle for ring(): w across the radius, h along the axis, centred."""
    a, b = w / 2, h / 2
    return [(a, -b + e), (a, b - e), (a - e, b), (-a + e, b), (-a, b - e), (-a, -b + e), (-a + e, -b), (a - e, -b)]


def round_section(r, n=10):
    return [(r * cos(tau * i / n), r * sin(tau * i / n)) for i in range(n)]


def occlude(objects, distance=2.2, samples=48, floor=.22, strength=1.):
    """Bake ambient occlusion into the vertex colours with Cycles on the processor."""
    scene = bpy.context.scene
    scene.render.engine = 'CYCLES'
    scene.cycles.device = 'CPU'
    scene.cycles.samples = samples
    scene.cycles.use_denoising = False
    if not scene.world:
        scene.world = bpy.data.worlds.new('World')
    scene.world.light_settings.distance = distance
    for ob in objects:
        me = ob.data
        bake = me.color_attributes.new('Occlusion', 'FLOAT_COLOR', 'POINT')
        me.color_attributes.active_color = bake
        bpy.ops.object.select_all(action='DESELECT')
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.bake(type='AO', target='VERTEX_COLORS', margin=0)
        n = len(me.vertices)
        dark, tint = [0.] * (4 * n), [0.] * (4 * n)
        me.color_attributes['Occlusion'].data.foreach_get('color', dark)
        me.color_attributes['Tint'].data.foreach_get('color', tint)
        for i in range(n):
            a = floor + (1 - floor) * min(1., dark[4 * i]) ** strength
            for k in range(3):
                tint[4 * i + k] = round(tint[4 * i + k] * a * 48) / 48
        me.color_attributes['Tint'].data.foreach_set('color', tint)
        me.color_attributes.remove(me.color_attributes['Occlusion'])
        me.color_attributes.active_color = me.color_attributes['Tint']


def tidy(path):
    """Rewrite the normals of a .glb in even steps and add tangents to match. Flat faces then hold equal
    numbers instead of rounding noise, and the game downloads faster. Scanned maps need no exact frame."""
    import json
    import struct
    import numpy as np
    raw = open(path, 'rb').read()
    size = struct.unpack_from('<I', raw, 12)[0]
    doc, blob = json.loads(raw[20:20 + size]), bytearray(raw[28 + size:])
    view = lambda a: doc['bufferViews'][doc['accessors'][a]['bufferView']]

    def read(a):
        acc, v = doc['accessors'][a], view(a)
        kind = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}[acc['componentType']]
        wide = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[acc['type']]
        at = v.get('byteOffset', 0) + acc.get('byteOffset', 0)
        return np.frombuffer(blob, kind, acc['count'] * wide, at).reshape(-1, wide).copy(), at

    def add(a, data):
        while len(blob) % 4:
            blob.append(0)
        doc['bufferViews'].append({'buffer': 0, 'byteOffset': len(blob), 'byteLength': data.nbytes, 'target': 34962})
        doc['accessors'].append({'bufferView': len(doc['bufferViews']) - 1, 'componentType': 5126, 'count': len(data), 'type': 'VEC4'})
        blob.extend(data.tobytes())
        return len(doc['accessors']) - 1

    unit = lambda v: v / np.maximum(np.linalg.norm(v, axis=1, keepdims=True), 1e-12)
    for mesh in doc['meshes']:
        for prim in mesh['primitives']:
            names = prim['attributes']
            normal, at = read(names['NORMAL'])
            normal = (np.round(normal * 512) / 512).astype(np.float32) + 0
            blob[at:at + normal.nbytes] = normal.tobytes()
            if 'TEXCOORD_0' not in names:
                continue
            p, uv, tri = read(names['POSITION'])[0].astype(float), read(names['TEXCOORD_0'])[0].astype(float), read(prim['indices'])[0].reshape(-1, 3)
            a, b = p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]]
            c, d = uv[tri[:, 1]] - uv[tri[:, 0]], uv[tri[:, 2]] - uv[tri[:, 0]]
            area = c[:, :1] * d[:, 1:] - c[:, 1:] * d[:, :1]
            along = unit((a * d[:, 1:] - b * c[:, 1:]) * np.sign(area)) * np.linalg.norm(np.cross(a, b), axis=1, keepdims=True)
            total, hand = np.zeros_like(p), np.zeros((len(p), 1))
            for k in range(3):
                np.add.at(total, tri[:, k], along)
                np.add.at(hand, tri[:, k], area)
            n = unit(normal.astype(float))
            t = np.round(unit(total - n * (total * n).sum(1, keepdims=True)) * 64) / 64
            names['TANGENT'] = add(prim, np.concatenate([t + 0, np.where(hand < 0, -1., 1.)], 1).astype(np.float32))
    doc['buffers'][0]['byteLength'] = len(blob)
    text = json.dumps(doc, separators=(',', ':')).encode()
    text += b' ' * (-len(text) % 4)
    blob += b'\0' * (-len(blob) % 4)
    with open(path, 'wb') as out:
        out.write(struct.pack('<4sIIII', b'glTF', 2, 28 + len(text) + len(blob), len(text), 0x4E4F534A) + text +
                  struct.pack('<II', len(blob), 0x004E4942) + blob)


def export(path, objects=None, animations=False, **more):
    bpy.ops.object.select_all(action='DESELECT')
    for ob in objects or bpy.context.scene.objects:
        ob.select_set(True)
    bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', export_yup=True, use_selection=objects is not None,
                              export_animations=animations, export_vertex_color='ACTIVE', export_extras=True,
                              export_image_format='AUTO', **more)
    tidy(path)
