# SPDX-License-Identifier: MIT
# What stands in the desert of Heliopause: rock towers with a metal core, ledges, boulders, the
# rover and wreckage.
#   blender -b --factory-startup --python props.py -- OUT.glb SCANS inner.npy [clay.png]
# The variable OUTER names outer.npy, the wide ground.
# SCANS holds rock models from Poly Haven, as sources.json lists them. inner.npy is the ground from
# land.py. Only the shape of a scan is kept. All rocks share one material.
import math
import os
import random
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector, noise

from gate import clay, export
from shapes import FINISHES, NAMES, Part, at, turn

SPAN, FINE, MIDDLE = 128, .25, (0, 28)  # As in land.py.
heights = None


def ground(x, z):
    c, r = (x - MIDDLE[0] + SPAN) / FINE, (z - MIDDLE[1] + SPAN) / FINE
    i, j = int(r), int(c)
    a, b = r - i, c - j
    h = heights
    return float(h[i, j] * (1 - a) * (1 - b) + h[i + 1, j] * a * (1 - b) + h[i, j + 1] * (1 - a) * b + h[i + 1, j + 1] * a * b)


def scan(folder, name, triangles, pick=None):
    """The shape of a scanned rock: Y up, one metre wide, standing around 0."""
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=f"{folder}/{name}/{name}.gltf")
    new = [o for o in bpy.data.objects if o not in before and o.type == "MESH"]
    new.sort(key=lambda o: o.name)
    if pick is not None:
        new = [new[pick]]
    verts, faces = [], []
    for o in new:
        base = len(verts)
        # Blender turned the file to Z up. Turn it back.
        verts += [Vector((v.x, v.z, -v.y)) for v in (o.matrix_world @ w.co for w in o.data.vertices)]
        faces += [tuple(base + i for i in p.vertices) for p in o.data.polygons]
    for o in set(bpy.data.objects) - before:
        bpy.data.objects.remove(o)
    low = Vector([min(v[i] for v in verts) for i in range(3)])
    high = Vector([max(v[i] for v in verts) for i in range(3)])
    size = max(high.x - low.x, high.z - low.z)
    middle = (low + high) / 2
    me = bpy.data.meshes.new(name)
    me.from_pydata([(v - middle) / size for v in verts], [], faces)
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    with bpy.context.temp_override(object=ob, active_object=ob, selected_objects=[ob], selected_editable_objects=[ob]):
        weld = ob.modifiers.new("w", "WELD")
        weld.merge_threshold = 1e-4
        bpy.ops.object.modifier_apply(modifier=weld.name)
        m = ob.modifiers.new("d", "DECIMATE")
        count = sum(len(p.vertices) - 2 for p in me.polygons)
        m.ratio = min(1, triangles / count)
        bpy.ops.object.modifier_apply(modifier=m.name)
    shape = [v.co.copy() for v in ob.data.vertices], [tuple(p.vertices) for p in ob.data.polygons]
    bpy.data.objects.remove(ob)
    return shape


def spire(r, high, seed, triangles=2000):
    """A pillar of sandstone. A few upright joints cut its faces, blocks have broken off in steps,
    hard beds stand out a little and rubble widens the foot. Its foot is at 0."""
    g = random.Random(seed)
    turns, rows = 84, 74
    joints = []
    for k in range(g.choice((5, 6, 6, 7))):
        steps, y = [], 0.
        out = r * g.uniform(.78, 1.12)
        while y < high * 1.1:
            steps.append((y, out))
            y += high * g.uniform(.10, .34)
            out *= g.uniform(.80, .97)
        joints.append((math.tau * (k + g.uniform(-.28, .28)) / 6, steps, g.uniform(-.05, .02)))
    lean, cut = g.uniform(-.05, .05), (g.uniform(-.9, .9), g.uniform(-.9, .9))
    verts, faces = [], []
    for j in range(rows + 1):
        y = high * (j / rows)
        for i in range(turns):
            a = math.tau * i / turns
            near = 9e9
            for at_, steps, slope in joints:
                # Faces lean back. Below a break the old face stands farther out, with a short ledge.
                c = math.cos(a - at_)
                if c > .12:
                    out = next(o for h, o in reversed(steps) if h <= y or h == 0)
                    near = min(near, (out + slope * y) / c)
            d = Vector((math.sin(a), 0, math.cos(a)))
            p = d * near
            bed = noise.noise(Vector((seed, y * 2.1, 0))) + .6 * noise.noise(Vector((seed, y * 5.3, 3)))
            small = noise.noise(Vector((p.x * 1.7, y * .8, p.z * 1.7 + seed))) + .5 * noise.noise(Vector((p.x * 4.5, y * 2.4, p.z * 4.5 + seed)))
            foot = max(0, 1 - y / (.17 * high))
            rubble = .5 + .5 * noise.noise(Vector((d.x * 2.2 + seed, y * 1.6, d.z * 2.2)))
            q = near * (1 + .045 * bed + .055 * small) + r * foot * foot * (.45 + .8 * rubble)
            top = 1 - max(0, y / high - .93) / .07 * .55
            verts.append(Vector((d.x * q * top + lean * y, y + (cut[0] * d.x + cut[1] * d.z) * q * max(0, y / high - .55) * 1.5, d.z * q * top)))
    verts.append(sum(verts[-turns:], Vector()) / turns)
    for j in range(rows):
        for i in range(turns):
            a, b = j * turns + i, j * turns + (i + 1) % turns
            faces.append((a, b, b + turns, a + turns))
    faces += [(rows * turns + i, rows * turns + (i + 1) % turns, len(verts) - 1) for i in range(turns)]
    me = bpy.data.meshes.new("spire")
    me.from_pydata(verts, [], faces)
    ob = bpy.data.objects.new("spire", me)
    bpy.context.collection.objects.link(ob)
    with bpy.context.temp_override(object=ob, active_object=ob, selected_objects=[ob], selected_editable_objects=[ob]):
        m = ob.modifiers.new("d", "DECIMATE")
        m.ratio = triangles / (2 * turns * rows)
        bpy.ops.object.modifier_apply(modifier=m.name)
    shape = [v.co.copy() for v in ob.data.vertices], [tuple(p.vertices) for p in ob.data.polygons]
    bpy.data.objects.remove(ob)
    return shape


def wall(width, high, seed, triangles=1100):
    """A piece of a mesa's rim, jointed like the towers: pillars of uneven height with cracks between
    them, ledges where softer beds have gone, scree at the foot. It faces +Z, its foot is at 0."""
    g = random.Random(seed)
    columns, rows, back = 110, 64, 10
    edges = [-.5 * width]
    while edges[-1] < .5 * width:
        edges.append(edges[-1] + g.choice((1.0, 1.7, 2.6, 4.4, 6.5)) * g.uniform(.75, 1.25))
    beds = sorted(high * g.uniform(.3, .97) for _ in range(5))
    pillars = [(g.uniform(-1.3, 1.3), [(y + g.uniform(-.3, .3), g.uniform(.25, 1.3)) for y in beds if g.random() < .6], high * g.choice((g.uniform(.94, 1.0), g.uniform(.94, 1.0), g.uniform(.78, .94)))) for _ in edges]
    verts, faces = [], []
    for j in range(rows + back + 1):
        for i in range(columns + 1):
            x = width * (i / columns - .5)
            k = max(q for q, e in enumerate(edges) if e <= x + 1e-6)
            out, steps, top = pillars[k]
            crack = min(x - edges[k], (edges[k + 1] if k + 1 < len(edges) else 1e3) - x)
            y = top * min(j / rows, 1)
            z = 2.2 + out - .07 * y - 6.5 * abs(2 * x / width) ** 5 - sum(s for h, s in steps if y > h)
            z -= .75 * math.exp(-(crack / .26) ** 2) * (.4 + .6 * noise.noise(Vector((k * 3.1, y * .2, seed))) ** 2 * 4)
            z += .30 * noise.noise(Vector((x * .5, y * .9, seed))) + .16 * noise.noise(Vector((x * 1.6, y * 2.4, seed + 5)))
            z += .22 * noise.noise(Vector((seed, y * 1.4, 0)))
            pile = high * (.30 + .16 * noise.noise(Vector((x * .22, seed, 0))))
            if y < pile:
                z = max(z, 2.0 + (pile - y) * 1.35 + .7 * noise.noise(Vector((x * .8, y * .9, seed + 9))) + .35 * noise.noise(Vector((x * 2.3, y * 2.3, seed))))
            if j > rows:
                t = (j - rows) / back
                z, y = z - 22 * t, y + 1.2 * noise.noise(Vector((x * .4, t * 4, seed))) * min(1, 3 * t) - 1.5 * t * t
            verts.append(Vector((x, y, z)))
    w = columns + 1
    for j in range(rows + back):
        for i in range(columns):
            a = j * w + i
            faces.append((a, a + 1, a + 1 + w, a + w))
    me = bpy.data.meshes.new("wall")
    me.from_pydata(verts, [], faces)
    ob = bpy.data.objects.new("wall", me)
    bpy.context.collection.objects.link(ob)
    with bpy.context.temp_override(object=ob, active_object=ob, selected_objects=[ob], selected_editable_objects=[ob]):
        m = ob.modifiers.new("d", "DECIMATE")
        m.ratio = triangles / (2 * columns * (rows + back))
        bpy.ops.object.modifier_apply(modifier=m.name)
    shape = [v.co.copy() for v in ob.data.vertices], [tuple(p.vertices) for p in ob.data.polygons]
    bpy.data.objects.remove(ob)
    return shape


def rims(folder):
    """Places along the mesas where a wall belongs: point, direction it faces, height of the mesa."""
    h = np.load(folder)
    n, cell = h.shape[0], 1.5
    gz, gx = np.gradient(h, cell)
    steep = np.hypot(gz, gx)
    r = np.random.default_rng(4)
    spots = np.argwhere((np.abs(h - 8.5) < 1.2) & (steep > .22))
    spots = spots[r.permutation(len(spots))]
    done = []
    for i, j in spots:
        x, z = (j - (n - 1) / 2) * cell + MIDDLE[0], (i - (n - 1) / 2) * cell + MIDDLE[1]
        far = math.hypot(x, z)
        # Farther away the ground alone is enough.
        if far > 430 or any((x - a) ** 2 + (z - b) ** 2 < 13.5 ** 2 for a, b, *_ in done):
            continue
        dx, dz = -gx[i, j] / steep[i, j], -gz[i, j] / steep[i, j]
        up = [h[min(max(int(i - dz * d / cell), 0), n - 1), min(max(int(j - dx * d / cell), 0), n - 1)] for d in range(8, 46, 4)]
        if max(up) > 13:
            done.append((x, z, math.degrees(math.atan2(dx, dz)), max(up)))
    return done


def rock(name, pieces, finish="Rock"):
    """One mesh from (shape, matrix, beds) pieces. beds pushes hard layers out and soft ones in."""
    verts, faces, tones = [], [], []
    for k, (shape, m, beds) in enumerate(pieces):
        base = len(verts)
        for v in shape[0]:
            p = m @ v
            if beds:
                c = m.translation
                layer = noise.noise(Vector((p.x * .06 + k, p.y * 1.35, p.z * .06))) + .5 * noise.noise(Vector((k, p.y * 3.4, 0)))
                crack = abs(noise.noise(Vector((p.x * .9, p.y * .16, p.z * .9 + k))))
                out = Vector((p.x - c.x, 0, p.z - c.z))
                p = p + out * (beds * layer - .16 * max(0, .12 - crack) / .12)
            verts.append(p)
        faces += [tuple(base + i for i in f) for f in shape[1]]
        tones += [(k * .37 + .2) % 1] * len(shape[1])
    me = bpy.data.meshes.new(name)
    me.from_pydata(verts, [], faces)
    kind, number, repeat = FINISHES[finish]
    me.materials.append(bpy.data.materials.get(kind) or bpy.data.materials.new(kind))
    me.shade_smooth()
    me.set_sharp_from_angle(angle=math.radians(62))
    # The side from which a map is laid on changes seldom. Every change splits corners, and split
    # corners make the file larger and stop the importer from making simpler versions.
    bm = bmesh.new()
    bm.from_mesh(me)
    ways = [f.normal.copy() for f in bm.faces]
    beside = [[g.index for e in f.edges for g in e.link_faces if g is not f] for f in bm.faces]
    for _ in range(10):
        ways = [(w + sum((ways[g] for g in b), Vector())).normalized() for w, b in zip(ways, beside)]
    bm.free()
    uv = me.uv_layers.new(name="UVMap").data
    look = me.color_attributes.new("Look", "BYTE_COLOR", "CORNER").data
    for p, tone in zip(me.polygons, tones):
        n = ways[p.index]
        axis = max(range(3), key=lambda i: abs(n[i]))
        for corner in p.loop_indices:
            c = verts[me.loops[corner].vertex_index]
            u, v = (c.z, c.y) if axis == 0 else (c.x, c.z) if axis == 1 else (c.x, c.y)
            uv[corner].uv = (u / repeat + tone, v / repeat)
            look[corner].color = (1, 0, tone, (number + .5) / 8)
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    return ob


def spike(high, seed):
    """The metal core of a tower: a slim shaft with fins, light slits and a balcony. Its foot is at 0."""
    p = Part(f"Needle{seed}", seed)
    p.frame = turn(-90, "X")  # Z becomes Y.
    p.lathe([(0, -1), (.34, -1), (.34, high * .30), (.27, high * .31), (.27, high * .62), (.17, high * .64), (.15, high * .84), (.05, high * .86), (.012, high), (0, high)], "Steel", 8)
    for k in range(9):
        y, w = high * (.06 + .066 * k), .375 if k < 4 else .305
        p.lathe([(0, y), (w, y), (w, y + .08), (0, y + .08)], "Iron", 8)
    p.frame = Matrix()
    for i in range(4):
        f = turn(90 * i + 45, "Y")
        p.prism([(.20, -1), (.54, -1), (.47, high * .42), (.30, high * .52), (.20, high * .56)], -.045, .045, "Steel", .015, f)
        p.prism([(.10, high * .60), (.27, high * .62), (.10, high * .82)], -.03, .03, "Steel", .01, f)
    for i in range(3):
        a = math.radians(40 + 95 * i)
        d = Vector((math.sin(a), 0, math.cos(a)))
        for y in (.20, .37, .52):
            q = d * (.345 if y < .3 else .28)
            p.slit(q + Vector((0, high * y, 0)), q + Vector((0, high * (y + .05), 0)), .07, .05, d)
    y = high * .34
    p.grating(-.75, .75, .25, .95, y, .16)
    p.railing((-.75, y + .05, .95), (.75, y + .05, .95), .38, .5)
    p.beam((-.6, y, .9), (-.3, y - .7, .3), .05, None, "Iron", 0)
    p.beam((.6, y, .9), (.3, y - .7, .3), .05, None, "Iron", 0)
    p.hose((.3, high * .5, .1), (.7, y + .1, .5), .3, .025, "Cable", 8, 5)
    return p.finish()


def wheel(p, f, r=.40, w=.32):
    """A tyre with lugs around a dished rim. The axle is Z of the frame f."""
    p.lathe([(r * .62, -w / 2), (r * .90, -w / 2), (r, -w * .34), (r, w * .34), (r * .90, w / 2), (r * .62, w / 2), (r * .56, w * .3), (r * .56, -w * .3), (r * .62, -w / 2)], "Tyre", 24, f)
    for i in range(20):
        for s in (-1, 1):
            p.box((r * 1.01, 0, s * w * .23), (.05, .055, w * .46), "Tyre", 0, f @ turn(i * 18 + (9 if s > 0 else 0)) @ Matrix.Rotation(s * .35, 4, "X"))
    p.lathe([(0, -.02), (.10, -.02), (.12, .04), (r * .46, -.02), (r * .60, w * .28), (r * .60, -w * .28), (0, -w * .28)], "Hull", 18, f)
    p.lathe([(0, .02), (.075, .02), (.075, .11), (0, .11)], "Iron", 10, f)
    for i in range(6):
        p.bolt(f @ turn(60 * i) @ Vector((.13, 0, .03)), .018, .02, f.to_3x3() @ Vector((0, 0, 1)))


def parcel(p, centre, size, finish):
    """A can or crate with a lid, iron corners, a handle and two straps that hold it down."""
    c, (w, h, d) = Vector(centre), size
    p.box(c, size, finish, .025)
    p.box(c + Vector((0, h / 2 - .035, 0)), (w + .016, .035, d + .016), finish, .008)     # Lid.
    for y in (-1, 1):
        for x in (-1, 1):
            for z in (-1, 1):
                p.box(c + Vector((x * w / 2, y * (h / 2 - .02), z * d / 2)), (.035, .05, .035), "Iron", .008)
    for z in (-.27, .27):
        p.box(c + Vector((0, 0, z * d)), (w + .024, h + .024, .028), "Cable", .006)       # Strap.
        p.box(c + Vector((w / 2 + .012, .06, z * d)), (.018, .045, .042), "Iron", .005)   # Its buckle.
    p.box(c + Vector((0, h / 2 + .03, 0)), (.022, .022, d * .34), "Iron", .006)
    for z in (-.15, .15):
        p.box(c + Vector((0, h / 2 + .01, z * d)), (.022, .05, .022), "Iron", .005)


def rover():
    """Six wheels, 3.3 long. +X is ahead. The ground is at y = 0."""
    p = Part("Rover", 1)
    r = p.random
    half = .66
    for x in (-1.12, -.05, 1.12):
        for s in (-1, 1):
            f = at(x, .40, s * (half + .12)) @ (Matrix() if s > 0 else turn(180, "Y"))
            wheel(p, f)
            p.beam((x, .40, s * .20), (x, .40, s * (half - .02)), .11, None, "Iron", .012)
            p.rod((x - .16, .92, s * .52), (x, .46, s * .58), .045, "Chrome", 8)
            p.box((x, .90, s * (half + .13)), (.98, .05, .40), "Hull", .02)       # Mudguard.
            p.box((x + .49, .80, s * (half + .13)), (.04, .24, .38), "Hull", .01)
            p.box((x - .49, .80, s * (half + .13)), (.04, .24, .38), "Hull", .01)
    p.box((0, .62, 0), (3.0, .26, .72), "Iron", .04)
    # The hull: a wedge nose, a cabin with windows and a box behind it.
    side = lambda pts, w, finish="Hull", b=.035: p.prism(pts, -w / 2, w / 2, finish, b)
    side([(-1.55, .72), (1.45, .72), (1.62, .88), (1.50, 1.06), (.78, 1.18), (-1.55, 1.18)], 1.22)
    side([(-.35, 1.16), (.92, 1.16), (.50, 1.62), (-.35, 1.66)], 1.08)
    side([(-1.58, 1.17), (-.42, 1.17), (-.42, 1.56), (-1.50, 1.56)], 1.16)
    for s in (-1, 1):
        p.prism([(-.18, 1.24), (.18, 1.24), (.18, 1.55), (-.18, 1.55)], 0, .03, "Cable", .008, at(0, 0, .54) if s > 0 else at(0, 0, -.57))
        p.prism([(.28, 1.24), (.70, 1.24), (.46, 1.54), (.28, 1.55)], 0, .03, "Cable", .008, at(0, 0, .54) if s > 0 else at(0, 0, -.57))
        p.box((-1.0, 1.36, s * .60), (.72, .26, .06), "Hull", .015)
        p.bolts([(x, y, s * .632) for x in (-1.3, -.7) for y in (1.27, 1.45)], radius=.016, height=.014, axis=(0, 0, s))
        p.rod((-.40, 1.72, s * .42), (.42, 1.72, s * .42), .018, "Iron", 5)
        for i in range(4):
            p.box((-.2 + .30 * i, .95, s * .63), (.20, .10, .04), "Iron", .01)
    m = at(.71, 1.39, 0) @ Matrix.Rotation(math.radians(42), 4, "Z")
    p.box((0, 0, 0), (.03, .50, .90), "Cable", .008, m)                          # Windscreen.
    p.box((1.62, .80, 0), (.10, .20, 1.24), "Iron", .025)
    for s in (-.42, -.28, .28, .42):
        p.box((1.55, 1.00, s), (.09, .10, .11), "Iron", .015)
        p.box((1.60, 1.00, s), (.03, .075, .085), "Hub", .008)
    # What a crew would tie on: cans, crates, a spare wheel, hoses, a winch.
    for i in range(4):
        parcel(p, (-1.36 + .22 * i, 1.74, r.uniform(-.3, .3)), (.17, .32, .30), ("Yellow", "Hull", "Iron", "Yellow")[i])
    parcel(p, (-.52, 1.70, .28), (.34, .26, .4), "Steel")
    p.rod((-1.45, 1.66, .56), (-.62, 1.66, .56), .075, "Tyre", 10)              # A rolled sheet, tied twice.
    for x in (-1.25, -.82):
        p.rod((x - .02, 1.66, .56), (x + .02, 1.66, .56), .083, "Hull", 10)
    wheel(p, at(-1.66, 1.18, 0) @ turn(-90, "Y"), .33, .22)
    p.box((.12, 1.73, 0), (.62, .08, .80), "Iron", .02)
    p.box((.12, 1.80, .30), (.34, .10, .10), "Lamp", .012)
    p.hose((-1.5, 1.5, .55), (-.45, 1.5, .60), .14, .02, "Cable", 8, 5)
    # Camera mast and a whip antenna.
    p.rod((.28, 1.74, -.28), (.28, 2.34, -.28), .028, "Hull", 7)
    p.box((.28, 2.42, -.28), (.18, .15, .34), "Hull", .025)
    for s in (-.10, .10):
        p.rod((.37, 2.42, -.28 + s), (.44, 2.42, -.28 + s), .042, "Cable", 10)
    p.tube([(-.95, 1.56, -.45), (-.97, 2.1, -.46), (-1.02, 2.65, -.48), (-1.12, 3.15, -.50)], .010, "Iron", 5)
    return p.finish()


def lattice(length, deep, seed):
    """A girder that lies in the sand, twisted at one end."""
    p = Part(f"Wreck{seed}", seed)
    r = p.random
    n = round(length / (deep * .9))
    bend = lambda x, y, z: Vector((x, y * (1 - .55 * max(0, x / length - .55)) - 1.1 * max(0, x / length - .6) ** 1.6 * deep, z + .8 * max(0, x / length - .5) ** 2 * deep))
    points = [(y, z) for y in (0, deep) for z in (-deep / 2, deep / 2)]
    for i in range(n):
        x0, x1 = length * i / n, length * (i + 1) / n
        for y, z in points:
            if r.random() > .06:
                p.beam(bend(x0, y, z), bend(x1, y, z), .11, None, "Iron", .012)
        for (a, b) in ((0, 1), (2, 3), (0, 2), (1, 3)):
            if r.random() > .15:
                p.rod(bend(x0, *points[a]), bend(x1, *points[b]), .038, "Iron", 5)
            p.rod(bend(x0, *points[a]), bend(x0, *points[b]), .045, "Iron", 5)
    for _ in range(3):
        x = r.uniform(0, length * .6)
        p.prism([(-.7, -.4), (.5, -.5), (.75, .2), (.2, .55), (-.6, .4)], 0, .05, "Steel", .012, Matrix.Translation(bend(x, deep * r.uniform(.2, .9), deep / 2)) @ turn(r.uniform(-40, 40)))
    return p.finish()


def torn_ring():
    """A half buried piece of an older ring."""
    p = Part("Piece", 2)
    p.arc([(2.0, -.35), (2.6, -.35), (2.6, .35), (2.0, .35)], 8, 172, "Bronze", .05, 14)
    p.arc([(1.86, -.22), (2.02, -.22), (2.02, .22), (1.86, .22)], 14, 150, "Iron", .03, 12)
    for a in range(16, 170, 11):
        p.box((0, 0, 0), (.72, .10, .82), "Steel", .02, turn(a) @ at(2.3, 0, 0))
        p.bolt(tuple(2.3 * c for c in (math.cos(math.radians(a + 5)), math.sin(math.radians(a + 5)))) + (.35,), .05, .05)
    return p.finish()


def tank():
    """A cylinder with ribs, torn open at one end. It lies along X."""
    p = Part("Tank", 4)
    f = turn(90, "Y")
    p.lathe([(0, -2.0), (.55, -2.0), (.88, -1.75), (.92, -1.6), (.92, 1.5), (.84, 1.5), (.84, -1.5), (0, -1.5)], "Steel", 26, f)
    for x in (-1.45, -.75, -.05, .65, 1.35):
        p.lathe([(.90, x), (1.0, x + .02), (1.0, x + .13), (.90, x + .15)], "Iron", 26, f)
    for i in range(9):
        a = math.tau * i / 9
        p.prism([(-.24, 0), (.24, 0), (.16, .5 + .3 * math.sin(i * 2.4)), (-.05, .7 + .3 * math.cos(i * 1.7)), (-.2, .35)], 0, .05, "Steel", .01,
                at(1.5, .88 * math.cos(a), .88 * math.sin(a)) @ Matrix.Rotation(a, 4, "X") @ turn(90, "Y") @ turn(-90) @ turn(25 * math.sin(i * 1.9), "X"))
    p.pipe([(-1.2, .9, .2), (-1.2, 1.25, .2), (.8, 1.25, .2), (.8, .85, .2)], .06, "Bronze", 7, .2)
    return p.finish()


def plan(folder):
    shapes = {n: scan(folder, f, t, k) for n, f, t, k in (
        ("blunt", "namaqualand_boulder_04", 1300, None), ("long", "namaqualand_boulder_06", 1700, None), ("slab", "rock_07", 1200, None),
        ("hook", "rock_09", 1200, None), ("rough", "boulder_01", 1300, None), ("cliff", "namaqualand_cliff_02", 3200, None))}
    S = lambda x, y, z: Matrix.Diagonal((x, y, z, 1))
    r = random.Random(5)
    out = []

    def put(ob, x, z, spin=0., size=1., sink=0., lean=Matrix()):
        out.append((ob, at(x, ground(x, z) - sink, z) @ turn(spin, "Y") @ lean @ Matrix.Scale(size, 4), 0))

    # Two kinds of tower: pillars of rock lean around the core.
    first = rock("TowerA", [(spire(1.45, 6.9, 3, 3600), at(-1.45, -.5, .25) @ turn(-3), 0), (spire(.95, 5.7, 8), at(1.25, -.5, -.1) @ turn(4), 0),
                            (spire(1.5, 3.1, 11), at(-.75, -.5, 1.25) @ turn(5, "X"), 0), (spire(.62, 3.3, 21, 1500), at(2.35, -.5, .7) @ turn(6), 0),
                            (spire(1.1, 2.0, 5, 1500), at(-3.0, -.5, .7), 0)], "Sandstone")
    second = rock("TowerB", [(spire(1.05, 5.4, 14), at(-1.0, -.5, .1) @ turn(-4), 0), (spire(.85, 4.1, 17), at(.95, -.5, .2) @ turn(5), 0),
                             (spire(.95, 2.1, 9, 1500), at(-.1, -.5, 1.05), 0)], "Sandstone")
    tall, thin = spike(9.6, 0), spike(7.4, 1)
    # Across the wind, then along it. The first stands at the left edge of the first picture.
    for x, z, size, spin in ((-4.6, 47.5, 1.0, 20), (-31, 24, 1.0, 80), (-45, -12, 1.15, 200), (26.5, 24, .82, 150), (33, 5, 1.05, 300), (-12, -62, 1.1, 40), (-24, -54, .9, 260),
                             (8, -70, 1.0, 10), (52, -28, 1.3, 120), (-60, 36, 1.2, 330)):
        big = size >= 1
        put(first if big else second, x, z, spin, size, .1)
        put(tall if big else thin, x, z, spin + 15, size, .4)
        if size > .85:
            put(second, x + 3.4 * math.cos(spin), z + 2.6 * math.sin(spin) + .6, spin + 110, size * .55, .1)
            put(thin, x + 3.4 * math.cos(spin), z + 2.6 * math.sin(spin) + .6, spin + 40, size * .55, .3)
    # Ledges: flat beds of dark rock that the wind has bared, at the lower left and elsewhere.
    # Beds that all lean the same way and break off in steps.
    bed = lambda n, x, y, z, spin, w, h, d: (shapes[n], at(x, y, z) @ turn(-13) @ turn(9, "X") @ turn(spin, "Y") @ S(w, h, d), .05)
    ledge = rock("Ledge", [bed("long", 0, .30, 0, 8, 5.6, 4.6, 3.8), bed("cliff", -1.4, 1.05, -.4, 20, 4.4, 3.6, 3.0), bed("slab", 1.9, .10, .9, 80, 2.4, 3.2, 3.6),
                           bed("long", .9, .0, 1.8, 190, 4.6, 2.8, 2.4), bed("rough", -2.7, .35, .9, 140, 3.0, 2.6, 2.6), bed("hook", 3.1, -.1, .1, 35, 2.4, 1.8, 2.1),
                           bed("blunt", -.2, .15, -1.9, 60, 3.6, 2.4, 2.0)], "Rock")
    for x, z, spin, size in ((6.6, 61.2, 30, .95), (-3.6, 57.6, 200, 1.2), (-14, 44, 120, 1.2), (30, 47, 60, .8), (1.6, 29.4, 70, .85), (19.5, 21.0, 250, .6), (38, 34, 150, 1.1), (-36, 52, 10, 1.4), (17, -34, 80, 1.2), (-52, 2, 300, 1.5), (50, 62, 240, 1.3)):
        put(ledge, x, z, spin, size, .25)
    # Most stones are as small as a fist, so they get far fewer triangles than the ledges.
    small = [scan(folder, f, 460, None) for f in ("namaqualand_boulder_04", "rock_09", "boulder_01")]
    stones = [rock(f"Stone{i}", [(shape, S(1, k, 1), 0)]) for i, (shape, k) in enumerate(zip(small, (.8, .9, .75)))]
    fields = ((5.4, 60.6, 4, 26), (-1.4, 58.6, 5, 16), (16, 54.5, 4.5, 18), (24.5, 57.5, 4, 18), (1.6, 29.4, 4.5, 26), (19, 22, 5, 26), (10, 27, 6, 14), (-4.6, 47.5, 5, 18), (26.5, 24, 5, 12), (0, 12, 12, 26), (33, 5, 6, 10), (-31, 24, 6, 10))
    for cx, cz, wide, count in fields:
        for _ in range(count):
            a, d = r.uniform(0, math.tau), wide * math.sqrt(r.random())
            size = .10 + .62 * r.random() ** 3.2
            put(stones[r.randrange(3)], cx + d * math.cos(a), cz + d * math.sin(a) * .7, r.uniform(0, 360), size, size * .12, turn(r.uniform(-20, 20)))
    # Walls of sandstone along the mesas.
    walls = [rock(f"Wall{i}", [(wall(21, 24, 40 + i), Matrix(), 0)], "Cliff") for i in range(4)]
    for i, (x, z, spin, high) in enumerate(rims(os.environ["OUTER"])):
        size = (high + .8) / 24
        out.append((walls[(i * 7 + i // 4) % 4], at(x, -1, z) @ turn(spin + r.uniform(-9, 9), "Y") @ Matrix.Diagonal((r.uniform(.95, 1.25) * r.choice((1, 1)), size, r.uniform(.8, 1.1), 1)), 0))
    print("walls", i + 1)
    # The rover rests where its tracks end. See BACK in shaders/sand.slang.
    car = rover()
    x, z, a = 11.7, 54.4, math.radians(58)
    dx, dz = 1.1 * math.cos(a), -1.1 * math.sin(a)
    slope = math.degrees(math.atan2(ground(x + dx, z + dz) - ground(x - dx, z - dz), 2.2))
    put(car, x, z, 58, 1, .13, turn(slope))
    girder, short = lattice(6.5, 1.15, 0), lattice(4.2, .85, 1)
    put(girder, 14.6, 50.6, -14, .72, .30, turn(5) @ turn(24, "X"))
    put(girder, 24.0, 30.5, 170, 1.0, .35, turn(8) @ turn(-18, "X"))
    put(short, 31.5, 17.5, 30, 1.3, .3, turn(10) @ turn(40, "X"))
    put(short, -20.5, 17.0, 200, 1.4, .4, turn(-7) @ turn(15, "X"))
    put(short, 3.5, 13.0, 95, .9, .3, turn(12) @ turn(30, "X"))
    piece, can = torn_ring(), tank()
    put(piece, 20.2, 54.6, -34, .62, .62, turn(-34, "X"))
    put(piece, -34, 38, 40, 1.3, 1.3, turn(-24, "X"))
    put(can, 28.2, 43.4, -28, 1.0, .10, turn(-7))
    put(can, -19, 28, 100, 1.2, .3, turn(6))
    return out


def main():
    global heights
    words = sys.argv[sys.argv.index("--") + 1:]
    target, folder, field = words[:3]
    heights = np.load(field)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    placed = plan(folder)
    eye = Vector((29.5, 6, 75.5))
    export(placed, ["Props"], target, "--fast" not in words)
    if len(words) > 3 and words[3].endswith("png"):
        # A coarse copy of the ground, only for the preview.
        n = 257
        verts = [(MIDDLE[0] - SPAN + 4 * FINE * c, float(heights[4 * k, 4 * c]), MIDDLE[1] - SPAN + 4 * FINE * k) for k in range(n) for c in range(n)]
        me = bpy.data.meshes.new("ground")
        me.from_pydata(verts, [], [(k * n + c, (k + 1) * n + c, (k + 1) * n + c + 1, k * n + c + 1) for k in range(n - 1) for c in range(n - 1)])
        me.shade_smooth()
        bpy.context.collection.objects.link(bpy.data.objects.new("ground", me))
        clay(words[3], eye, eye + 81 * Vector((-math.sin(.572), (8.15 - 6) / 81, -math.cos(.572))), 35.2)


if __name__ == "__main__":
    main()
