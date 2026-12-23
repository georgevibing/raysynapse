# SPDX-License-Identifier: MIT
"""Modelling kit for The Drowned Choir, Blender 5.1. Metres, Y up, the altar towards -Z.

A Part gathers faces with metric texture coordinates. finish() makes a Blender mesh with smooth
normals and crisp edges, and stores what the stone shader reads in the vertex colour:
red is open sky in small hollows, green how well moss holds, blue the strength of the block joints."""
import bpy
import math
import os
import random
import numpy as np
from math import cos, sin, pi, tau, hypot, atan2, sqrt
from mathutils import Vector
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
TEXTURES = os.path.normpath(os.path.join(HERE, '..', '..', '..', '..', 'out', 'choir-textures'))  # Made by textures.py.
materials, sizes = {}, {}


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    materials.clear()


def material(name, colour=(1, 1, 1), rough=.8, metal=0., glow=None, double=False, maps=None, normal=1., size=1.):
    """A glTF material. size is the width of its maps in metres. maps names a set in textures/: NAME.webp or NAME.jpg with -normal and -orm."""
    if name in materials:
        return materials[name]
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    tree = m.node_tree
    b = tree.nodes['Principled BSDF']
    b.inputs['Base Color'].default_value = (*colour, 1)
    b.inputs['Roughness'].default_value = rough
    b.inputs['Metallic'].default_value = metal
    if glow:
        peak = max(glow)
        b.inputs['Emission Color'].default_value = (*[g / peak for g in glow], 1)
        b.inputs['Emission Strength'].default_value = peak
    m.use_backface_culling = not double

    def image(kind, data):
        for ext in ('.png', '.jpg', '.webp'):
            path = os.path.join(TEXTURES, maps + kind + ext)
            if os.path.exists(path):
                node = tree.nodes.new('ShaderNodeTexImage')
                node.image = bpy.data.images.load(path, check_existing=True)
                if data:
                    node.image.colorspace_settings.name = 'Non-Color'
                return node
        return None

    if maps:
        base = image('', False)
        if base:
            tree.links.new(base.outputs['Color'], b.inputs['Base Color'])
        orm = image('-orm', True)
        if orm:
            split = tree.nodes.new('ShaderNodeSeparateColor')
            tree.links.new(orm.outputs['Color'], split.inputs[0])
            tree.links.new(split.outputs['Green'], b.inputs['Roughness'])
            tree.links.new(split.outputs['Blue'], b.inputs['Metallic'])
        bump = image('-normal', True)
        if bump:
            node = tree.nodes.new('ShaderNodeNormalMap')
            node.inputs['Strength'].default_value = normal
            tree.links.new(bump.outputs['Color'], node.inputs['Color'])
            tree.links.new(node.outputs['Normal'], b.inputs['Normal'])
    materials[name] = m
    sizes[name] = size
    return m


# ---- Small mathematics --------------------------------------------------------------------------

def smooth(a, b, x):
    t = max(0., min(1., (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    return a + (b - a) * t


def noise(seed, *p):
    """Smooth noise from -1 to 1 for any number of coordinates."""
    total = 0.
    base = [math.floor(v) for v in p]
    part = [v - b for v, b in zip(p, base)]
    part = [f * f * (3 - 2 * f) for f in part]
    for corner in range(1 << len(p)):
        weight, h = 1., seed * 374761393
        for i, f in enumerate(part):
            bit = corner >> i & 1
            weight *= f if bit else 1 - f
            h = (h ^ (base[i] + bit) * (668265263 + 2 * i * 1274126177)) & 0xffffffff
            h = (h ^ h >> 13) * 1274126177 & 0xffffffff
        total += weight * ((h ^ h >> 16) & 0xffff) / 32767.5
    return total - 1


def arch(half, offset, rise=None, n=16):
    """Points of a pointed arch from (-half, 0) over the top to (half, 0). offset moves the two centres apart."""
    radius = half + offset
    top = math.acos(offset / radius)
    side = [(-(radius * cos(a) - offset), radius * sin(a)) for a in (top * i / n for i in range(n + 1))]
    out = side + [(-x, y) for x, y in reversed(side[:-1])]
    if rise:
        scale = rise / side[-1][1]
        out = [(x, y * scale) for x, y in out]
    return out


def circle(r, n=24, cx=0., cy=0., start=0., turn=tau):
    closed = abs(turn - tau) < 1e-6
    count = n if closed else n + 1
    return [(cx + r * cos(start + turn * i / n), cy + r * sin(start + turn * i / n)) for i in range(count)]


def foil(r, lobes, depth=.32, n=8, turn=0., cx=0., cy=0.):
    """A cusped circle: lobes round foils that meet in points."""
    out = []
    lobe = r * depth * 1.55
    centre = r - lobe
    half = pi / lobes
    # Neighbours meet on the line half way between them.
    far = centre * cos(half) + sqrt(max(0, lobe * lobe - (centre * sin(half)) ** 2))
    span = atan2(far * sin(half), far * cos(half) - centre)
    for k in range(lobes):
        a = turn + 2 * half * k
        x, y = cx + centre * cos(a), cy + centre * sin(a)
        for i in range(n):
            b = a - span + 2 * span * i / n
            out.append((x + lobe * cos(b), y + lobe * sin(b)))
    return out


# ---- Parts --------------------------------------------------------------------------------------

class Part:
    def __init__(self):
        self.v, self.f, self.uv, self.m, self.c = [], [], [], [], []
        self.slots = []
        self.moss, self.joint, self.finish_name = 1., 0., None

    def slot(self, name):
        if name not in self.slots:
            self.slots.append(name)
        return self.slots.index(name)

    def add(self, points, faces, uvs, mat):
        """faces index points. uvs has one pair for each point."""
        start = len(self.v)
        self.v += [tuple(map(float, p)) for p in points]
        self.c += [(self.moss, self.joint)] * len(points)
        slot = self.slot(mat)
        for face in faces:
            self.f.append([start + i for i in face])
            self.uv.append([uvs[i] for i in face])
            self.m.append(slot)
        return start

    def grid(self, rows, uv, mat, closed=False, flip=False):
        """rows of points with the same count. uv(i, j) or a table. closed joins the ends of each row."""
        n = len(rows[0])
        table = uv if not callable(uv) else [[uv(i, j) for j in range(n)] for i in range(len(rows))]
        points = [p for row in rows for p in row]
        start = len(self.v)
        self.v += [tuple(map(float, p)) for p in points]
        self.c += [(self.moss, self.joint)] * len(points)
        slot = self.slot(mat)
        width = len(table[0])
        for i in range(len(rows) - 1):
            for j in range(n if closed else n - 1):
                k = (j + 1) % n
                face = [i * n + j, i * n + k, (i + 1) * n + k, (i + 1) * n + j]
                w = j + 1 if width > n else k
                map_ = [table[i][j], table[i][w], table[i + 1][w], table[i + 1][j]]
                if flip:
                    face.reverse()
                    map_.reverse()
                # Skip a side that has no length.
                keep = [q for q in range(4) if dist(points[face[q]], points[face[q - 1]]) > 1e-6]
                if len(keep) < 3:
                    continue
                self.f.append([start + face[q] for q in keep])
                self.uv.append([map_[q] for q in keep])
                self.m.append(slot)

    def loft(self, loops, mat, scale=1., flip=False, caps=(False, False), around=None):
        """Closed loops from bottom to top. Texture runs along the loops and up the surface."""
        n = len(loops[0])
        lengths = [0.]
        ref = max(loops, key=lambda l: sum(dist(l[j], l[j - 1]) for j in range(n)))
        for j in range(n):
            lengths.append(lengths[-1] + dist(ref[(j + 1) % n], ref[j]))
        total = lengths[-1]
        if around:
            lengths = [l * around / total for l in lengths]
        up = [0.]
        for a, b in zip(loops, loops[1:]):
            up.append(up[-1] + sum(dist(p, q) for p, q in zip(a, b)) / n)
        table = [[(lengths[j] * scale, up[i] * scale) for j in range(n + 1)] for i in range(len(loops))]
        self.grid(loops, table, mat, closed=True, flip=flip)
        for end, wanted in zip((0, -1), caps):
            if wanted:
                loop = loops[end]
                order = list(range(n)) if (end == -1) != flip else list(range(n))[::-1]
                self.add(loop, [order], [(p[0] * scale, p[2] * scale) for p in loop], mat)

    def lathe(self, profile, mat, n=24, at=(0, 0, 0), scale=1., start=0., turn=tau):
        """profile is (radius, height) from bottom to top."""
        ax, ay, az = at
        loops = [[(ax + r * cos(-tau * j / n + start), ay + y, az + r * sin(-tau * j / n + start)) for j in range(n)]
                 for r, y in profile]
        self.loft(loops, mat, scale)

    def sweep(self, profile, path, mat, up=None, closed=False, scale=1., open_profile=True, flip=False, caps=False, size=None):
        """Drags a profile (sideways, outwards) along a path. up(i) gives the outwards direction of a point."""
        path = [Vector(p) for p in path]
        count = len(path)
        rows, along = [], [0.]
        for i, p in enumerate(path):
            before = path[(i - 1) % count] if closed or i else None
            after = path[(i + 1) % count] if closed or i < count - 1 else None
            if before is None:
                t = (after - p).normalized()
                stretch = 1.
            elif after is None:
                t = (p - before).normalized()
                stretch = 1.
            else:
                a, b = (p - before).normalized(), (after - p).normalized()
                t = (a + b).normalized() if (a + b).length > 1e-6 else a
                stretch = 1 / max(.5, sqrt(max(0, (1 + a.dot(b)) / 2)))
            out = Vector(up(i) if callable(up) else up)
            out = (out - t * out.dot(t)).normalized()
            side = t.cross(out)
            # A mitre keeps the width of the profile in a corner of the path.
            bend = 1.
            s = size(i) if size else 1.
            rows.append([tuple(p + side * (x * s) + out * (y * s * stretch if abs(y) > 0 else 0)) for x, y in profile])
            if i:
                along.append(along[-1] + (p - path[i - 1]).length)
        if closed:
            rows.append(rows[0])
            along.append(along[-1] + (path[0] - path[-1]).length)
        across = [0.]
        ring = list(profile) if open_profile else list(profile) + [profile[0]]
        for a, b in zip(ring, ring[1:]):
            across.append(across[-1] + dist(a, b))
        table = [[(along[i] * scale, c * scale) for c in across] for i in range(len(rows))]
        self.grid(rows, table, mat, closed=not open_profile, flip=flip)
        if caps:
            for row, back in ((rows[0], not flip), (rows[-1], flip)):
                order = list(range(len(row)))
                self.add(row, [order[::-1] if back else order], [(p[0] * scale, p[1] * scale) for p in row], mat)

    def tube(self, path, radius, mat, n=6, closed=False, scale=1.):
        """A round bar along a path. radius may change: a number or a function of the share 0 to 1."""
        path = [Vector(p) for p in path]
        t = (path[1] - path[0]).normalized()
        out = t.orthogonal().normalized()
        ups = []
        for i, p in enumerate(path):
            a, b = path[i - 1] if i or closed else p, path[(i + 1) % len(path)] if i < len(path) - 1 or closed else p
            t = (b - a).normalized()
            out = (out - t * out.dot(t)).normalized()
            ups.append(out.copy())
        r = radius if callable(radius) else lambda s: radius
        self.sweep([(cos(-tau * j / n), sin(-tau * j / n)) for j in range(n)], path, mat, up=lambda i: ups[i], closed=closed,
                   scale=scale, open_profile=False, size=lambda i: r(i / max(1, len(path) - 1)))

    def box(self, centre, size, mat, bevel=.01, segments=1, turn=0., scale=1., wear=0., seed=1, tilt=(0, 0)):
        """A block with rounded edges. wear pushes the corners in, as on old stone."""
        import bmesh
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1)
        rnd = random.Random(seed)
        for v in bm.verts:
            v.co = Vector((v.co.x * size[0], v.co.y * size[1], v.co.z * size[2]))
            if wear:
                v.co *= 1 - rnd.random() * wear
        if bevel:
            bmesh.ops.bevel(bm, geom=list(bm.edges), offset=min(bevel, min(size) * .45), segments=segments, profile=.6, affect='EDGES')
        a, b = cos(turn), sin(turn)
        points = []
        for v in bm.verts:
            x, y, z = v.co
            y, z = y * cos(tilt[0]) - z * sin(tilt[0]), y * sin(tilt[0]) + z * cos(tilt[0])
            x, y = x * cos(tilt[1]) - y * sin(tilt[1]), x * sin(tilt[1]) + y * cos(tilt[1])
            points.append((centre[0] + a * x + b * z, centre[1] + y, centre[2] - b * x + a * z))
        bm.normal_update()
        for f in bm.faces:
            n = f.normal
            k = max(range(3), key=lambda i: abs(n[i]))
            pair = [(2, 1), (0, 2), (0, 1)][k]
            offset = rnd.random() * 0
            ids = [v.index for v in f.verts]
            self.add([points[i] for i in ids], [list(range(len(ids)))],
                     [((v.co[pair[0]] + offset + seed * .37) * scale, (v.co[pair[1]] + seed * .73) * scale) for v in f.verts], mat)
        bm.free()

    def plate(self, outline, holes, depth, mat, place, bevel=.02, segments=1, scale=1., back=True):
        """A flat shape with holes, thick by depth and with bevelled edges. place(x, y, z) puts it into the world."""
        curve = bpy.data.curves.new('plate', 'CURVE')
        curve.dimensions = '2D'
        curve.fill_mode = 'BOTH' if back else 'FRONT'
        curve.extrude = max(0, depth / 2 - bevel)
        curve.bevel_depth = bevel
        curve.bevel_resolution = segments - 1
        curve.offset = -bevel
        for ring in [outline] + list(holes):
            spline = curve.splines.new('POLY')
            spline.points.add(len(ring) - 1)
            for p, (x, y) in zip(spline.points, ring):
                p.co = (x, y, 0, 1)
            spline.use_cyclic_u = True
        thing = bpy.data.objects.new('plate', curve)
        bpy.context.scene.collection.objects.link(thing)
        mesh = bpy.data.meshes.new_from_object(thing.evaluated_get(bpy.context.evaluated_depsgraph_get()))
        import bmesh
        bm = bmesh.new()
        bm.from_mesh(mesh)
        bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-4)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bm.verts.ensure_lookup_table()
        points = [place(*v.co) for v in bm.verts]
        test = Vector(place(1, 0, 0)) - Vector(place(0, 0, 0))
        turned = test.cross(Vector(place(0, 1, 0)) - Vector(place(0, 0, 0))).dot(Vector(place(0, 0, 1)) - Vector(place(0, 0, 0))) < 0
        for f in bm.faces:
            ids = [v.index for v in f.verts]
            flat = abs(f.normal.z) > .5
            uv = []
            for v in f.verts:
                x, y, z = v.co
                uv.append((x * scale, y * scale) if flat else ((x if abs(f.normal.y) > abs(f.normal.x) else y) * scale, z * scale))
            if turned:
                ids.reverse()
                uv.reverse()
            self.add([points[i] for i in ids], [list(range(len(ids)))], uv, mat)
        bm.free()
        bpy.data.objects.remove(thing)
        bpy.data.curves.remove(curve)
        bpy.data.meshes.remove(mesh)

    def merge(self, other, place=lambda p: p):
        start = len(self.v)
        self.v += [tuple(place(p)) for p in other.v]
        self.c += other.c
        names = [self.slot(s) for s in other.slots]
        self.f += [[start + i for i in f] for f in other.f]
        self.uv += [list(u) for u in other.uv]
        self.m += [names[m] for m in other.m]

    def move(self, place, first=0):
        self.v[first:] = [tuple(place(p)) for p in self.v[first:]]

    def finish(self, name, angle=38, weld=1e-4, occlusion=.5, rays=24, ground=None, colour=None, cut=0.):
        """Makes the Blender object. occlusion is the reach in metres of the hollows kept in red.
        cut divides large faces every so many metres, because light is stored at the corners."""
        import bmesh
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata([(x, -z, y) for x, y, z in self.v], [], self.f)
        layer = mesh.uv_layers.new(name='UVMap')
        flat = [(u / sizes[self.slots[m]], v / sizes[self.slots[m]]) for face, m in zip(self.uv, self.m) for u, v in face]
        layer.data.foreach_set('uv', [w for uv in flat for w in uv])
        mesh.polygons.foreach_set('material_index', self.m)
        for s in self.slots:
            mesh.materials.append(materials[s])
        tint = mesh.color_attributes.new('Color', 'FLOAT_COLOR', 'POINT')
        keep = colour or [(1, a, b, 1) for a, b in self.c]
        tint.data.foreach_set('color', [w for c in keep for w in c])
        bm = bmesh.new()
        bm.from_mesh(mesh)
        if weld:
            bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=weld)
        bmesh.ops.dissolve_degenerate(bm, dist=1e-5, edges=bm.edges)
        if cut:
            for axis in range(3):
                values = [v.co[axis] for v in bm.verts]
                for k in range(math.ceil(min(values) / cut), math.ceil(max(values) / cut)):
                    faces = [f for f in bm.faces if f.calc_area() > .25 * cut * cut and self.slots[f.material_index] != 'Glass']
                    edges = {e for f in faces for e in f.edges}
                    points = {v for f in faces for v in f.verts}
                    at, way = Vector((0, 0, 0)), Vector((0, 0, 0))
                    at[axis], way[axis] = k * cut + .0137, 1
                    bmesh.ops.bisect_plane(bm, geom=faces + list(edges) + list(points), dist=1e-4, plane_co=at, plane_no=way)
        bmesh.ops.triangulate(bm, faces=[f for f in bm.faces if len(f.verts) > 4])
        bm.to_mesh(mesh)
        bm.free()
        mesh.polygons.foreach_set('use_smooth', [True] * len(mesh.polygons))
        mesh.set_sharp_from_angle(angle=math.radians(angle))
        if occlusion:
            hollows(mesh, occlusion, rays, ground)
        thing = bpy.data.objects.new(name, mesh)
        bpy.context.scene.collection.objects.link(thing)
        return thing


def dist(a, b):
    return sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def hollows(mesh, reach, rays, ground):
    """Open share of the half sphere above each vertex, into the red of its colour."""
    tree = BVHTree.FromPolygons([v.co for v in mesh.vertices], [p.vertices for p in mesh.polygons])
    golden = pi * (3 - sqrt(5))
    ways = []
    for i in range(rays):
        z = sqrt((i + .5) / rays)
        r = sqrt(1 - z * z)
        ways.append(Vector((r * cos(golden * i), r * sin(golden * i), z)))
    tint = mesh.color_attributes['Color']
    for v in mesh.vertices:
        n = v.normal
        side = n.orthogonal().normalized()
        up = n.cross(side)
        start = v.co + n * .004
        open_ = 0.
        for w in ways:
            way = side * w.x + up * w.y + n * w.z
            hit = tree.ray_cast(start, way, reach)
            open_ += 1. if hit[0] is None else min(1., hit[3] / reach) ** .5
        c = tint.data[v.index].color
        tint.data[v.index].color = (open_ / rays, c[1], c[2], 1)


def export(path):
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', export_yup=True, export_apply=True, export_animations=False,
                              export_vertex_color='ACTIVE', export_all_vertex_colors=False, export_tangents=False,
                              export_image_format='AUTO')
    faces = {}
    for o in bpy.data.objects:
        if o.type == 'MESH':
            faces[o.name] = sum(len(p.vertices) - 2 for p in o.data.polygons)
    print('EXPORT', os.path.basename(path), os.path.getsize(path), 'bytes', sum(faces.values()), 'triangles')
    for name, count in sorted(faces.items(), key=lambda x: -x[1]):
        print('  ', name, count)
