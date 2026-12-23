# SPDX-License-Identifier: MIT
# Building blocks for the machines of Heliopause: bevelled boxes, turned profiles, curved ring
# segments, tubes, bolts, floors and railings. A Part collects them into one mesh.
# Y is up and lengths are in metres, as in the renderer. All metal shares one material. The colour
# of a vertex says what it is:
#   red = open sky (baked later), green = worn edge, blue = tone of this piece, alpha = finish.
import math
import random

import bmesh
import bpy
from mathutils import Matrix, Vector

TAU = math.tau
# finish: (material, number in the alpha channel, metres that one repeat of the maps covers)
FINISHES = {
    "Steel": ("Metal", 0, 3.4), "Bronze": ("Metal", 1, 3.0), "Iron": ("Metal", 2, 2.3), "Chrome": ("Metal", 3, 2.0),
    "Yellow": ("Metal", 4, 1.7), "Cable": ("Metal", 5, .8), "Hull": ("Metal", 6, 1.5), "Tyre": ("Metal", 7, .7),
    "Lamp": ("Lamp", 0, 1), "Rail": ("Rail", 0, 1), "Hub": ("Lamp", 1, 1),
    "Concrete": ("Stone", 0, 4.6), "Rock": ("Rock", 1, 5.2), "Sandstone": ("Rock", 2, 5.2), "Cliff": ("Rock", 3, 11),
}
NAMES = list(FINISHES)


def turn(degrees, axis="Z"):
    return Matrix.Rotation(math.radians(degrees), 4, axis)


def at(x, y, z):
    return Matrix.Translation((x, y, z))


def along(a, b, up=(0, 1, 0)):
    """A frame at a whose Z axis points to b and whose Y axis leans to up."""
    a, b, up = Vector(a), Vector(b), Vector(up)
    z = (b - a).normalized()
    if abs(z.dot(up)) > .97:
        up = Vector((1, 0, 0)) if abs(z.x) < .9 else Vector((0, 0, 1))
    x = up.cross(z).normalized()
    y = z.cross(x)
    return Matrix(((x.x, y.x, z.x, a.x), (x.y, y.y, z.y, a.y), (x.z, y.z, z.z, a.z), (0, 0, 0, 1)))


def polar(r, degrees, z=0.):
    a = math.radians(degrees)
    return Vector((r * math.cos(a), r * math.sin(a), z))


class Part:
    def __init__(self, name, seed=0):
        self.name = name
        self.bm = bmesh.new()
        self.bevel = self.bm.faces.layers.int.new("bevel")
        self.tone = self.bm.faces.layers.float.new("tone")
        self.random = random.Random(f"{name}{seed}")
        self.frame = Matrix()

    def pick(self, a, b):
        return self.random.uniform(a, b)

    # Every shape is built on its own, bevelled, then joined to the part.
    def join(self, bm, finish, frame=None, bevel=0., angle=30, tone=None):
        bm.normal_update()
        if bm.calc_volume(signed=True) < 0:
            bmesh.ops.reverse_faces(bm, faces=bm.faces)
        flat = len(bm.faces)
        for f in bm.faces:
            f.material_index = 0
        if bevel > 0:
            edges = [e for e in bm.edges if len(e.link_faces) == 2 and e.calc_face_angle(0) > math.radians(angle)]
            if edges:
                bmesh.ops.bevel(bm, geom=edges, offset=bevel, offset_type="OFFSET", segments=1, profile=.6,
                                affect="EDGES", clamp_overlap=True, material=1)
        m = self.frame @ (frame or Matrix())
        flip = m.determinant() < 0
        tone = self.random.random() if tone is None else tone
        index = NAMES.index(finish)
        verts = {}
        for v in bm.verts:
            verts[v] = self.bm.verts.new(m @ v.co)
        for f in bm.faces:
            corners = [verts[v] for v in f.verts]
            try:
                g = self.bm.faces.new(reversed(corners) if flip else corners)
            except ValueError:
                continue
            g.smooth = True
            g.material_index = index
            g[self.bevel] = int(f.material_index == 1)
            g[self.tone] = tone
        bm.free()
        return flat

    def box(self, centre, size, finish="Steel", bevel=.03, frame=None, taper=None, shear=0., tone=None):
        """taper = (x, y) scale of the +Z face. shear moves that face along Y."""
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1)
        for v in bm.verts:
            top = v.co.z > 0
            v.co = Vector((v.co.x * size[0], v.co.y * size[1], v.co.z * size[2]))
            if top and taper:
                v.co.x *= taper[0]
                v.co.y *= taper[1]
            if top:
                v.co.y += shear
        # A bevel on a part thinner than seven centimetres cannot be seen from any place of the route.
        self.join(bm, finish, (frame or Matrix()) @ at(*centre), 0. if min(size) < .07 else min(bevel, min(size) * .3), tone=tone)

    def prism(self, outline, z0, z1, finish="Steel", bevel=.03, frame=None, inset=0., tone=None):
        """A plate from an outline in X and Y between z0 and z1. inset shrinks the z1 side."""
        bm = bmesh.new()
        n = len(outline)
        cx, cy = sum(p[0] for p in outline) / n, sum(p[1] for p in outline) / n
        low = [bm.verts.new((x, y, z0)) for x, y in outline]
        high = []
        for x, y in outline:
            k = max(0, 1 - inset / (math.hypot(x - cx, y - cy) or 1))
            high.append(bm.verts.new((cx + (x - cx) * k, cy + (y - cy) * k, z1)))
        bm.faces.new(list(reversed(low)))
        bm.faces.new(high)
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new((low[i], low[j], high[j], high[i]))
        self.join(bm, finish, frame, bevel, tone=tone)

    def arc(self, profile, a0, a1, finish="Steel", bevel=.03, steps=3, frame=None, tone=None):
        """Sweeps a closed outline in (radius, z) round the Z axis from a0 to a1 degrees."""
        bm = bmesh.new()
        n = len(profile)
        rings = []
        for s in range(steps + 1):
            a = math.radians(a0 + (a1 - a0) * s / steps)
            rings.append([bm.verts.new((r * math.cos(a), r * math.sin(a), z)) for r, z in profile])
        for s in range(steps):
            for i in range(n):
                j = (i + 1) % n
                bm.faces.new((rings[s][i], rings[s][j], rings[s + 1][j], rings[s + 1][i]))
        bm.faces.new(list(reversed(rings[0])))
        bm.faces.new(rings[-1])
        self.join(bm, finish, frame, bevel, tone=tone)

    def plate(self, r0, r1, a0, a1, z, thick, finish="Steel", bevel=.035, gap=.03, steps=2, tone=None, lift=0.):
        """A curved armour plate on the front, with a gap to its neighbours. lift tilts the inner edge out."""
        slack = math.degrees(gap / ((r0 + r1) / 2))
        self.arc([(r0 + gap, z), (r1 - gap, z), (r1 - gap, z + thick), (r0 + gap, z + thick + lift)],
                 a0 + slack, a1 - slack, finish, bevel, steps, tone=tone)

    def lathe(self, profile, finish="Steel", sides=24, frame=None, tone=None, bevel=0.):
        """Turns an outline of (radius, z) round the Z axis. Start and end at radius 0 to close it."""
        bm = bmesh.new()
        rows = []
        for r, z in profile:
            rows.append([bm.verts.new((0, 0, z))] if r < 1e-6 else
                        [bm.verts.new((r * math.cos(TAU * i / sides), r * math.sin(TAU * i / sides), z)) for i in range(sides)])
        for a, b in zip(rows, rows[1:]):
            for i in range(sides):
                j = (i + 1) % sides
                corners = [a[i % len(a)], a[j % len(a)], b[j % len(b)], b[i % len(b)]]
                unique = [v for k, v in enumerate(corners) if v not in corners[:k]]
                if len(unique) > 2:
                    bm.faces.new(unique)
        self.join(bm, finish, frame, bevel, 40, tone)

    def rod(self, a, b, radius, finish="Iron", sides=8, end=None, tone=None):
        length = (Vector(b) - Vector(a)).length
        r1 = radius if end is None else end
        self.lathe([(0, 0), (radius, 0), (r1, length), (0, length)], finish, sides, along(a, b), tone)

    def beam(self, a, b, width=.12, deep=None, finish="Iron", bevel=.012, up=(0, 1, 0)):
        """A square bar from a to b."""
        length = (Vector(b) - Vector(a)).length
        self.box((0, 0, length / 2), (width, deep or width, length), finish, bevel, along(a, b, up))

    def channel(self, a, b, width=.2, finish="Iron", up=(0, 1, 0)):
        """An I-beam from a to b."""
        length = (Vector(b) - Vector(a)).length
        f, w, t = along(a, b, up), width, width * .16
        outline = [(-w / 2, -w / 2), (w / 2, -w / 2), (w / 2, -w / 2 + t), (t / 2, -w / 2 + t), (t / 2, w / 2 - t), (w / 2, w / 2 - t),
                   (w / 2, w / 2), (-w / 2, w / 2), (-w / 2, w / 2 - t), (-t / 2, w / 2 - t), (-t / 2, -w / 2 + t), (-w / 2, -w / 2 + t)]
        self.prism(outline, 0, length, finish, 0, f)

    def tube(self, points, radius, finish="Cable", sides=6, tone=None):
        """A hose through the points."""
        points = [Vector(p) for p in points]
        bm = bmesh.new()
        rows, up = [], None
        for i, p in enumerate(points):
            d = (points[min(i + 1, len(points) - 1)] - points[max(i - 1, 0)]).normalized()
            up = d.orthogonal().normalized() if up is None else (up - d * up.dot(d)).normalized()
            side = d.cross(up)
            rows.append([bm.verts.new(p + radius * (math.cos(TAU * k / sides) * up + math.sin(TAU * k / sides) * side)) for k in range(sides)])
        for a, b in zip(rows, rows[1:]):
            for k in range(sides):
                j = (k + 1) % sides
                bm.faces.new((a[k], a[j], b[j], b[k]))
        bm.faces.new(list(reversed(rows[0])))
        bm.faces.new(rows[-1])
        self.join(bm, finish, tone=tone)

    def hose(self, a, b, sag=.3, radius=.05, finish="Cable", steps=9, sides=6, way=(0, -1, 0)):
        a, b, way = Vector(a), Vector(b), Vector(way)
        self.tube([a.lerp(b, t) + way * sag * 4 * t * (1 - t) for t in (i / steps for i in range(steps + 1))], radius, finish, sides)

    def pipe(self, points, radius, finish="Iron", sides=8, bend=.25):
        """A stiff pipe with rounded corners and flanges at its ends."""
        points = [Vector(p) for p in points]
        way = [points[0]]
        for a, p, b in zip(points, points[1:], points[2:]):
            u, v = (a - p), (b - p)
            k = min(bend, u.length * .45, v.length * .45)
            u, v = p + u.normalized() * k, p + v.normalized() * k
            way += [u.lerp(p, t).lerp(p.lerp(v, t), t) for t in (0, .33, .67, 1)]
        way.append(points[-1])
        self.tube(way, radius, finish, sides)
        for a, b in ((way[0], way[1]), (way[-1], way[-2])):
            d = (b - a).normalized()
            self.rod(a, a + d * radius * .7, radius * 1.6, finish, sides)

    def bolt(self, p, radius=.045, height=.035, axis=(0, 0, 1), finish="Iron", sides=6):
        p = Vector(p)
        self.lathe([(radius, 0), (radius, height * .7), (radius * .7, height), (0, height)], finish, sides, along(p, p + Vector(axis)))

    def bolts(self, points, **how):
        for p in points:
            self.bolt(p, **how)

    def grating(self, x0, x1, z0, z1, y, bars=.17):
        """An open floor: a frame with flat bars."""
        mid = (x0 + x1) / 2
        for z in (z0, z1):
            self.box((mid, y, z), (x1 - x0, .11, .06), "Iron", .012)
        for x in (x0, x1):
            self.box((x, y, (z0 + z1) / 2), (.06, .11, z1 - z0), "Iron", .012)
        n = max(2, int((x1 - x0) / bars))
        for i in range(1, n):
            self.box((x0 + (x1 - x0) * i / n, y + .02, (z0 + z1) / 2), (.07, .03, z1 - z0 - .05), "Iron", 0)

    def railing(self, a, b, height=.40, gap=.5, finish="Yellow", ends=True):
        a, b, up = Vector(a), Vector(b), Vector((0, 1, 0))
        n = max(1, round((b - a).length / gap))
        for i in range(0 if ends else 1, n + (1 if ends else 0)):
            p = a.lerp(b, i / n)
            self.rod(p, p + up * height, .017, finish, 5)
        for h, r in ((.55, .012), (1, .018)):
            self.rod(a + up * height * h, b + up * height * h, r, finish, 5)
        self.beam(a + up * .04, b + up * .04, .02, .07, finish, 0)

    def stairs(self, a, b, width=.5, side=(0, 0, 1)):
        """Steps from a up to b, with a railing on both sides. side points along a step."""
        a, b, side = Vector(a), Vector(b), Vector(side).normalized()
        run = b - a
        n = max(2, round(abs(run.y) / .15))
        for s in (-1, 1):
            off = side * width / 2 * s
            self.beam(a + off, b + off, .05, .13, "Yellow", .008)
            self.rod(a + off + Vector((0, .42, 0)), b + off + Vector((0, .42, 0)), .017, "Yellow", 5)
            for i in range(0, n + 1, 3):
                p = a.lerp(b, i / n) + off
                self.rod(p, p + Vector((0, .42, 0)), .015, "Yellow", 5)
        flat = Vector((run.x, 0, run.z)).normalized()
        for i in range(1, n):
            p = a.lerp(b, i / n)
            self.box((0, 0, 0), (width, .025, .15), "Iron", 0, along(p, p + flat))

    def lamp(self, p, facing=(0, 0, 1), size=.1):
        """A caged work light."""
        p = Vector(p)
        f = along(p, p + Vector(facing))
        self.box((0, 0, size * .3), (size * 2.1, size * 1.5, size * .6), "Iron", .01, f)
        self.box((0, 0, size * .72), (size * 2.3, size * 1.7, size * .4), "Lamp", .012, f)

    def slit(self, a, b, width=.11, depth=.06, facing=(0, 0, 1)):
        """A long light strip in a frame."""
        width *= 1.7  # Wide enough for a pixel at the distance of the first picture.
        a, b = Vector(a), Vector(b)
        z = Vector(facing).normalized()
        x = (b - a).normalized()
        y = z.cross(x)
        c, length = (a + b) / 2, (b - a).length
        f = Matrix(((x.x, y.x, z.x, c.x), (x.y, y.y, z.y, c.y), (x.z, y.z, z.z, c.z), (0, 0, 0, 1)))
        self.box((0, 0, depth * .4), (length + .12, width + .10, depth * .8), "Iron", .014, f)
        self.box((0, 0, depth * .85), (length, width, depth * .6), "Lamp", .012, f)

    def piston(self, a, b, radius=.22, share=.55, finish="Steel", sides=14):
        """A hydraulic cylinder from a to b with a polished rod and round ends."""
        a, b = Vector(a), Vector(b)
        m = a.lerp(b, share)
        r = radius
        length = (m - a).length
        self.lathe([(0, 0), (r * 1.15, 0), (r * 1.15, r * .5), (r, r * .6), (r, length * .5), (r * 1.08, length * .5), (r * 1.08, length * .54),
                    (r, length * .54), (r, length - r * .7), (r * 1.2, length - r * .6), (r * 1.2, length), (r * .6, length), (0, length)], finish, sides, along(a, b))
        self.rod(m - (b - a).normalized() * .05, b, r * .62, "Chrome", sides)
        for p, d in ((a, a - b), (b, b - a)):
            f = along(p, p + d)
            self.lathe([(0, -r * .9), (r * .95, -r * .9), (r * .95, r * .9), (0, r * .9)], "Iron", sides, f @ turn(90, "Y"))

    def finish(self):
        """The mesh, with maps laid on by the direction of each face and the bevels marked as worn."""
        long = [f for f in self.bm.faces if len(f.verts) > 4]
        if long:
            bmesh.ops.triangulate(self.bm, faces=long)
        me = bpy.data.meshes.new(self.name)
        self.bm.faces.index_update()
        info = [(f[self.bevel], f[self.tone], f.material_index) for f in self.bm.faces]
        limit = math.radians(38)
        for e in self.bm.edges:
            hard = len(e.link_faces) != 2 or e.calc_face_angle(0) > limit
            e.smooth = not hard or any(f[self.bevel] for f in e.link_faces)
        self.bm.to_mesh(me)
        self.bm.free()
        used = sorted({FINISHES[NAMES[i[2]]][0] for i in info})
        for name in used:
            me.materials.append(bpy.data.materials.get(name) or bpy.data.materials.new(name))
        uv = me.uv_layers.new(name="UVMap").data
        color = me.color_attributes.new("Look", "BYTE_COLOR", "CORNER")
        look = color.data
        verts, loops = me.vertices, me.loops
        for p, (worn, tone, index) in zip(me.polygons, info):
            name, number, repeat = FINISHES[NAMES[index]]
            k, n = 1 / repeat, p.normal
            axis = max(range(3), key=lambda i: abs(n[i]))
            su, sv = tone * 7.31, tone * 3.17  # Pieces do not share the same spot of the maps.
            for corner in p.loop_indices:
                c = verts[loops[corner].vertex_index].co
                u, v = (c.y, c.z) if axis == 0 else (c.z, c.x) if axis == 1 else (c.y, c.x)
                uv[corner].uv = (u * k + su, v * k + sv)
                look[corner].color = (1, float(worn), tone, (number + .5) / 8)
            p.material_index = used.index(name)
        ob = bpy.data.objects.new(self.name, me)
        bpy.context.collection.objects.link(ob)
        # Large faces decide the normals at a bevel, so the bevel turns smoothly between them.
        m = ob.modifiers.new("n", "WEIGHTED_NORMAL")
        m.keep_sharp, m.weight = True, 90
        with bpy.context.temp_override(object=ob, active_object=ob, selected_objects=[ob], selected_editable_objects=[ob]):
            bpy.ops.object.modifier_apply(modifier=m.name)
        return ob
