# SPDX-License-Identifier: MIT
"""Build a railway plate for comparing glTF tangent frames in the model viewer.

Run with Blender 5.1 in background mode. Pass a new output directory after --.
Geometry is in metres. Only the two wave panels carry a normal map. The right
panel reverses U so a single light sweep checks both texture orientations.
"""

import sys
from pathlib import Path
import bpy
import numpy as np
from math import sin, cos, pi

if not bpy.app.background or "--" not in sys.argv or len(sys.argv) != sys.argv.index("--") + 2:
    raise SystemExit(
        "Run blender -b --factory-startup --python-exit-code 1 --python meridian.py -- out/meridian"
    )
output = Path(sys.argv[-1]).resolve()
output.mkdir(parents=True, exist_ok=False)
bpy.ops.wm.read_factory_settings(use_empty=True)


def material(name, rgb, m, r):
    a = bpy.data.materials.new(name)
    a.use_nodes = True
    p = a.node_tree.nodes.get("Principled BSDF")
    p.inputs["Base Color"].default_value = (*rgb, 1)
    p.inputs["Metallic"].default_value = m
    p.inputs["Roughness"].default_value = r
    return a


gold = material("Satin brass", (0.83, 0.45, 0.134), 1, 0.275)
light = material("Cut gold", (0.955, 0.649, 0.214), 1, 0.285)
dark = material("Burnished edge", (0.23, 0.075, 0.016), 1, 0.34)
teal = material("Petrol enamel", (0.009, 0.058, 0.068), 0, 0.29)
ivory = material("Bone inlay", (0.95, 0.771, 0.455), 0, 0.29)
rib = material("Chased wave | positive green", (0.61, 0.224, 0.056), 1, 0.36)


def waves(m):
    # Emboss fine lines within an ogee field. Gradient points up in Blender UV.
    height, width = 256, 1024
    v, u = np.meshgrid(
        np.linspace(0, 1, height, endpoint=False),
        np.linspace(0, 1, width, endpoint=False),
        indexing="ij",
    )
    freq = 2 * pi
    h = (
        0.77 * np.sin(freq * 7 * v + 1.23 * np.sin(freq * 9 * u))
        + 0.25 * np.sin(freq * 21 * v + 1.0 * np.sin(freq * 9 * u))
        + 0.2 * np.sin(freq * 32 * v)
    )
    dy, dx = np.gradient(h)
    n = np.stack((-dx * 1.6, -dy * 1.6, np.ones_like(h)), axis=-1)
    n = n / np.linalg.norm(n, axis=-1, keepdims=True)
    image = bpy.data.images.new("Meridian-wave", width=width, height=height, alpha=False)
    image.colorspace_settings.name = "Non-Color"
    image.pixels.foreach_set(
        np.concatenate((n * 0.5 + 0.5, np.ones((height, width, 1))), axis=-1)
        .astype("f")
        .reshape(-1)
    )
    image.filepath_raw = str(output / "wave.png")
    image.file_format = "PNG"
    image.save()
    image.pack()
    nodes = m.node_tree.nodes
    tex = nodes.new("ShaderNodeTexImage")
    tex.image = image
    normal = nodes.new("ShaderNodeNormalMap")
    m.node_tree.links.new(tex.outputs["Color"], normal.inputs["Color"])
    m.node_tree.links.new(normal.outputs["Normal"], nodes.get("Principled BSDF").inputs["Normal"])


waves(rib)


def assign(o, name, m):
    o.name = name
    o.data.materials.append(m)
    return o


def slab(name, w, h, depth, y, z, bevel, m, x=0):
    bpy.ops.mesh.primitive_cube_add(size=1, location=(x, y, z))
    o = assign(bpy.context.object, name, m)
    o.dimensions = (w, depth, h)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    b = o.modifiers.new("Milled fillet", "BEVEL")
    b.width = bevel
    b.segments = 3
    b.harden_normals = True
    bpy.ops.object.modifier_apply(modifier=b.name)
    return o


def face(name, x, z, w, h, y, m, flip=False):
    mesh = bpy.data.meshes.new(name)
    a = w / 2
    b = h / 2
    mesh.from_pydata([(-a, 0, -b), (a, 0, -b), (a, 0, b), (-a, 0, b)], [], [(0, 1, 2), (0, 2, 3)])
    uv = mesh.uv_layers.new(name="Map")
    for loop in mesh.loops:
        u, v = [(0, 0), (1, 0), (1, 1), (0, 1)][loop.vertex_index]
        uv.data[loop.index].uv = (1 - u if flip else u, v)
    o = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(o)
    o.location = (x, y, z)
    assign(o, name, m)


def text(name, s, x, z, y, size, depth, m):
    bpy.ops.object.text_add(location=(x, y, z), rotation=(pi / 2, 0, 0))
    o = assign(bpy.context.object, name, m)
    t = o.data
    t.body = s
    t.size = size
    t.align_x = "CENTER"
    t.align_y = "CENTER"
    t.extrude = depth
    t.bevel_depth = 0.00046
    t.bevel_resolution = 1
    t.resolution_u = 5
    t.space_character = 1.13


def disc(name, x, z, r, y, depth, m, num=40):
    bpy.ops.mesh.primitive_cylinder_add(
        vertices=num, radius=r, depth=depth, rotation=(pi / 2, 0, 0), location=(x, y, z)
    )
    o = assign(bpy.context.object, name, m)
    b = o.modifiers.new("Rolled edge", "BEVEL")
    b.width = min(0.001, depth * 0.24)
    b.segments = 2
    bpy.ops.object.modifier_apply(modifier=b.name)
    return o


# Original railway destination plate, bench-sized prop. Dimensions in metres.
slab("Cast backing", 0.426, 0.176, 0.024, 0, 0.088, 0.009, dark)
slab("Outer lip", 0.421, 0.171, 0.011, -0.011, 0.088, 0.0048, gold)
slab("Enamel bed", 0.412, 0.162, 0.007, -0.017, 0.088, 0.003, teal)
slab("Bead", 0.393, 0.143, 0.005, -0.020, 0.088, 0.0023, light)
slab("Chased field", 0.39, 0.14, 0.004, -0.021, 0.088, 0.0018, dark)
for k in [-1, 1]:
    face("Chased panel", k * 0.097, 0.088, 0.194, 0.138, -0.02305, rib, k == 1)
slab("Number rim", 0.348, 0.092, 0.008, -0.024, 0.088, 0.0039, gold)
slab("Number enamel", 0.342, 0.086, 0.006, -0.028, 0.088, 0.0029, teal)
text("Route name", "N I G H T   M E R I D I A N", 0.023, 0.110, -0.0316, 0.0178, 0.001, ivory)
text("Relief", "23 : 07", 0.023, 0.076, -0.032, 0.053, 0.0014, gold)
text("Infill", "23 : 07", 0.023, 0.076, -0.0336, 0.053, 0.00025, ivory)
for side in [-1, 1]:
    for z in [0.031, 0.145]:
        disc("Recess", side * 0.181, z, 0.0072, -0.024, 0.002, dark, 20)
        disc("Bolt", side * 0.181, z, 0.006, -0.026, 0.004, light, 16)
        slab(
            "Slot", 0.0078, 0.0014, 0.0005, -0.02815, z, 0.00019, dark, side * 0.181
        ).rotation_euler.y = side * 0.57
    for j in [-1, 0, 1]:
        slab(
            "Wing",
            0.039 - 0.007 * abs(j),
            0.0014,
            0.001,
            -0.0317,
            0.077 + j * 0.004,
            0.00039,
            ivory,
            side * 0.104 + 0.023,
        )
disc("Recess", -0.133, 0.088, 0.031, -0.032, 0.004, dark)
disc("Coin", -0.133, 0.088, 0.029, -0.035, 0.004, light)
disc("Inset", -0.133, 0.088, 0.026, -0.037, 0.003, teal)
for j in range(12):
    a = j * pi / 6
    slab(
        "Index",
        0.0012,
        0.0038,
        0.0011,
        -0.039,
        0.088 + 0.021 * cos(a),
        0.00036,
        gold,
        -0.133 + 0.021 * sin(a),
    ).rotation_euler.y = a
for j in range(8):
    a = j * pi / 4
    slab(
        "Compass",
        0.002,
        0.014 if j % 2 == 0 else 0.009,
        0.0015,
        -0.040,
        0.088 + 0.008 * cos(a),
        0.0005,
        ivory,
        -0.133 + 0.008 * sin(a),
    ).rotation_euler.y = a
disc("Hub", -0.133, 0.088, 0.004, -0.042, 0.002, gold, 16)
# Leave raised text editable. Apply its mesh conversion only on export.
bpy.ops.wm.save_as_mainfile(filepath=str(output / "Meridian.blend"))
for name, flag in [("authored", True), ("generated", False)]:
    bpy.ops.export_scene.gltf(
        filepath=str(output / (name + ".glb")),
        export_format="GLB",
        export_apply=True,
        export_yup=True,
        export_normals=True,
        export_tangents=flag,
        export_texcoords=True,
        export_animations=False,
        export_cameras=False,
        export_lights=False,
    )

# Keep both tangent controls unchanged. Add one optional, rolled shot for the
# camera import tutorial. Blender exports the parent and the camera's local pose.
from mathutils import Vector, Quaternion

scene = bpy.context.scene
scene.render.resolution_x, scene.render.resolution_y = 1600, 900
scene.render.resolution_percentage = 100
mount = bpy.data.objects.new("Camera mount", None)
scene.collection.objects.link(mount)
mount.location = (0.0, 0.0, 0.088)
mount.rotation_euler.z = 0.17
bpy.ops.object.camera_add()
camera = scene.camera = bpy.context.object
camera.name = "Meridian close-up"
camera.parent = mount
camera.location = (-0.215, -0.65, 0.116)
camera.rotation_mode = 'QUATERNION'
aim = (Vector((0, -0.022, 0)) - camera.location).to_track_quat('-Z', 'Y')
camera.rotation_quaternion = aim @ Quaternion((0, 0, 1), -0.068)
camera.data.lens = 45
camera.data.clip_start = 0.01
camera.data.clip_end = 10
bpy.context.view_layer.update()
bpy.ops.export_scene.gltf(
    filepath=str(output / "framed.glb"),
    export_format="GLB",
    export_apply=True,
    export_yup=True,
    export_normals=True,
    export_tangents=True,
    export_texcoords=True,
    export_animations=False,
    export_cameras=True,
    export_lights=False,
)
