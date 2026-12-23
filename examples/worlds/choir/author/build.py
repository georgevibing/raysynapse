# SPDX-License-Identifier: MIT
"""Makes the models of The Drowned Choir with Blender 5.1.
  blender -b --factory-startup --python-exit-code 1 -P build.py -- OUT.glb [church things orrery] [--look PICTURE.png]"""
import sys
import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy
import kit


def look(path, only=None):
    """Every piece side by side, drawn with the workbench. For checking shapes."""
    from mathutils import Vector
    import math
    scene = bpy.context.scene
    things = [o for o in bpy.data.objects if o.type == 'MESH' and (not only or o.name in only)]
    for o in bpy.data.objects:
        o.hide_render = o not in things
    x = y = 0.
    row = 0.
    columns = math.ceil(math.sqrt(len(things)) * 1.4)
    for i, o in enumerate(things):
        box = [Vector(c) for c in o.bound_box]
        low = Vector([min(c[k] for c in box) for k in range(3)])
        high = Vector([max(c[k] for c in box) for k in range(3)])
        size = max(high - low)
        s = 1 / size
        o.scale = (s, s, s)
        c = (low + high) / 2 * s
        o.location = Vector((1.15 * (i % columns), 0, -1.15 * (i // columns))) - c
    rows = (len(things) - 1) // columns + 1
    camera = bpy.data.objects.new('camera', bpy.data.cameras.new('camera'))
    scene.collection.objects.link(camera)
    camera.data.type = 'ORTHO'
    camera.data.ortho_scale = max(columns * 1.2, (rows * 1.2 + .1) * 16 / 9)
    way = Vector(VIEW).normalized()
    middle = Vector((1.15 * (columns - 1) / 2, 0, -1.15 * (rows - 1) / 2))
    camera.location = middle + way * 30
    camera.rotation_euler = (-way).to_track_quat('-Z', 'Y').to_euler()
    scene.camera = camera
    scene.render.engine = 'BLENDER_WORKBENCH'
    shade = scene.display.shading
    shade.light = 'STUDIO'
    shade.color_type = 'TEXTURE'
    shade.show_cavity = True
    shade.cavity_type = 'BOTH'
    shade.show_shadows = True
    shade.show_backface_culling = True
    scene.render.resolution_x, scene.render.resolution_y = 1920, 1080
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)


VIEW = (-.45, -1, .30)
args = sys.argv[sys.argv.index('--') + 1:]
picture = None
only = None
if '--only' in args:
    i = args.index('--only')
    only = args[i + 1].split(',')
    del args[i:i + 2]
if '--look' in args:
    i = args.index('--look')
    picture = args[i + 1]
    del args[i:i + 2]
if '--view' in args:
    i = args.index('--view')
    VIEW = tuple(float(v) for v in args[i + 1].strip("'").split(','))
    del args[i:i + 2]
out, parts = args[0], args[1:] or ['church', 'things', 'orrery']
kit.clear()
import church
church.make_materials()
for part in parts:
    __import__(part).all_pieces()
kit.export(out)
if picture:
    look(picture, only)
