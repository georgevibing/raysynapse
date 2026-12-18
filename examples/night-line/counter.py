# SPDX-License-Identifier: MIT
"""Blender 5.1. Make a folding counter sign and three named actions. Units are metres."""
from pathlib import Path
import math
import sys
import bpy

dest = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
dest.mkdir(parents=True, exist_ok=True)
if any((dest / ('counter.' + ext)).exists() for ext in ('blend', 'glb')):
    raise ValueError('Choose a new directory to preserve the previous model')
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.fps = 60
scene.frame_start, scene.frame_end = 0, 180

def finish(name, rgb, rough, metallic=0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes.get('Principled BSDF')
    b.inputs['Base Color'].default_value = (*rgb, 1)
    b.inputs['Roughness'].default_value = rough
    b.inputs['Metallic'].default_value = metallic
    m.diffuse_color = (*rgb, 1)
    return m

brass = finish('Warm milled brass', (.75, .39, .105), .29, .78)
rim = finish('Rolled bright edge', (.94, .61, .22), .18, .85)
ink = finish('Lacquered iron', (.013, .023, .034), .24, .38)
red = finish('Signal red', (.47, .015, .009), .23)
jade = finish('Railway green', (.009, .135, .089), .24)
ivory = finish('Ivory enamel', (.93, .78, .51), .28)
rubber = finish('Hard rubber', (.012, .008, .005), .76)
wood = finish('Mahogany', (.154, .032, .017), .36)
axis = .152

# Fine grain runs along the long axis of the plinth. Apply colour and
# micro-roughness from the same deterministic field, without painted shadows.
def stock(mat, timber):
    import numpy as np
    y, x = np.indices((256, 512))
    u, v = x / 512, y / 256
    noise = np.random.default_rng(907).standard_normal(x.shape)
    wave = v + .011 * np.sin(math.tau*u) + .0025 * np.sin(math.tau*(3*u + v))
    fleck = np.sin(math.tau*83*wave) * np.sin(math.tau*7*wave) + .25*noise
    vein = np.sin(math.tau*(23*wave + .1*fleck)) + .65*fleck
    field = vein if timber else .35*fleck + .4*noise
    nodes = mat.node_tree.nodes
    links = mat.node_tree.links
    bs = nodes.get('Principled BSDF').inputs
    def map_node(tag, rgb, linear):
        img = bpy.data.images.new(mat.name + tag, 512, 256, alpha=False)
        rgba = np.ones((256, 512, 4), dtype=np.float32)
        if linear:
            img.colorspace_settings.name = 'Non-Color'
        else:
            rgb = np.where(rgb <= .0031308, 12.92*rgb, 1.055*rgb**(1/2.4)-.055)
        rgba[:, :, :3] = np.clip(rgb, 0, 1)
        img.pixels.foreach_set(rgba.flatten())
        img.file_format = 'PNG'
        img.pack()
        node = nodes.new('ShaderNodeTexImage')
        node.image = img
        return node
    color = np.array(bs['Base Color'].default_value[:3])
    base = map_node(' colour', color*np.maximum(.3, 1+field[:, :, None]*(.24 if timber else .10)), False)
    links.new(base.outputs[0], bs['Base Color'])
    rough = bs['Roughness'].default_value + field*(.044 if timber else .07)
    packed = np.stack((np.ones_like(rough), rough, np.full_like(rough, bs['Metallic'].default_value)), axis=2)
    response = map_node(' surface', packed, True)
    channels = nodes.new('ShaderNodeSeparateColor')
    links.new(response.outputs[0], channels.inputs[0])
    links.new(channels.outputs[1], bs['Roughness'])
    links.new(channels.outputs[2], bs['Metallic'])

stock(wood, True)
stock(ink, False)


def group(name):
    obj = bpy.data.objects.new(name, None)
    scene.collection.objects.link(obj)
    return obj

mount = group('Counter base')
hinge = group('Counter pivot')
hinge.location.z = axis

def part(obj, mat, parent, edge):
    obj.data.materials.append(mat)
    obj.name = mat.name
    obj.parent = parent
    if edge:
        b = obj.modifiers.new('Broken edge', 'BEVEL')
        b.width, b.segments, b.harden_normals = edge, (4 if edge >= .002 else 2), True
        for poly in obj.data.polygons:
            poly.use_smooth = True
        obj.modifiers.new('Face normals', 'WEIGHTED_NORMAL')
    return obj

def block(mat, pos, size, edge=.001, parent=mount):
    bpy.ops.mesh.primitive_cube_add(size=1, location=pos)
    obj = bpy.context.object
    obj.dimensions = size
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    if mat == wood:
        # Project in object metres. End grain turns across the short returns.
        uv = obj.data.uv_layers.active.data
        for face in obj.data.polygons:
            for index in face.loop_indices:
                x, y, z = obj.data.vertices[obj.data.loops[index].vertex_index].co
                along = y if abs(face.normal.x) > .5 else x
                across = y if abs(face.normal.z) > .5 else z
                uv[index].uv = (.5 + along/.41, .5 + across/.154)
    return part(obj, mat, parent, edge)

def barrel(mat, pos, r, depth, direction='z', parent=mount, edge=.0004):
    rotation = {'z': (0,0,0), 'x': (0,math.pi/2,0), 'y': (math.pi/2,0,0)}[direction]
    bpy.ops.mesh.primitive_cylinder_add(vertices=(36 if r >= .01 else 28 if r >= .005 else 16), radius=r, depth=depth, location=pos, rotation=rotation)
    return part(bpy.context.object, mat, parent, edge)

def label(text, pos, width, material, parent):
    bpy.ops.object.text_add(location=pos, rotation=(math.pi / 2, 0, 0))
    obj = bpy.context.object
    c = obj.data
    c.body, c.align_x, c.align_y = text, 'CENTER', 'CENTER'
    c.space_character, c.extrude, c.bevel_depth, c.bevel_resolution = 1.16, .006, .002, 1
    c.resolution_u = 10
    bpy.context.view_layer.update()
    obj.scale = (width / obj.dimensions.x,) * 3
    part(obj, material, parent, 0)

# Four feet on the counter. Three stepped bands form the plinth.
for side in (-1, 1):
    for y in (-.039, .039):
        barrel(rubber, (side*.159, y, .002), .012, .004)
block(ink, (0,0,.008), (.394,.117,.008), .003)
block(brass, (0,0,.013), (.389,.111,.002), .0007)
block(wood, (0,0,.026), (.383,.106,.024), .004)
block(ink, (0,0,.039), (.369,.098,.005), .002)
block(brass, (0,-.0535,.026), (.151,.002,.018), .0007)
block(ink, (0,-.0548,.026), (.146,.0008,.014), .0003)
label('N I G H T   L I N E', (0,-.05524,.026), .102, ivory, mount)
for side in (-1, 1):
    x = .169 * side
    for z, r, h, metal in [(.044,.018,.005,brass),(.049,.016,.005,ink),(.054,.013,.005,rim),
                           (.092,.009,.071,brass),(.128,.011,.003,ink),(.131,.010,.003,rim)]:
        barrel(metal, (x,0,z), r, h)
    # Bore the cylindrical bearing seat through the neck before rounding its edges.
    neck = block(brass, (x,0,.136), (.018,.019,.009), .00045)
    cutter = barrel(ink, (x,0,axis), .019, .026, 'x', edge=0)
    seat = neck.modifiers.new('Saddle', 'BOOLEAN')
    seat.operation, seat.object, seat.solver = 'DIFFERENCE', cutter, 'EXACT'
    neck.modifiers.move(len(neck.modifiers)-1, 0)
    bpy.context.view_layer.objects.active = neck
    bpy.ops.object.modifier_apply(modifier=seat.name)
    bpy.data.objects.remove(cutter, do_unlink=True)
    barrel(ink, (x,0,axis), .019, .021, 'x')
    for offset, r, h, metal in [(.011,.016,.002,rim),(.013,.012,.003,brass),(.015,.006,.003,ink)]:
        barrel(metal, (x+side*offset,0,axis), r, h, 'x')
    block(brass, (x+side*.01655,0,axis), (.0004,.007,.001), .0001)
    barrel(rim, (side*.067,-.0554,.026), .002, .0008, 'y')
# A rigid brass axle passes through both bearings. Rear lettering becomes upright after the turn.
barrel(brass, (0,0,0), .006, .352, 'x', hinge)
block(rim, (0,0,0), (.308,.017,.127), .006, hinge)
for flip, word, colour in [(0,'OPEN',jade), (1,'CLOSED',red)]:
    face = group(word + ' insert')
    face.parent, face.rotation_euler.x = hinge, flip*math.pi
    block(ink, (0,-.0087,0), (.3,.002,.119), .0008, face)
    block(colour, (0,-.0099,0), (.295,.001,.114), .00045, face)
    label(word, (0,-.01058,0), .229, ivory, face)
    for side in (-1, 1):
        block(ivory, (0,-.01049,.045*side), (.241,.0002,.00115), .00008, face)
        for z in (-.044,.044):
            barrel(ink, (side*.136,-.01047,z), .0031, .00036, 'y', face, .00012)
            barrel(rim, (side*.136,-.01085,z), .00255, .00086, 'y', face, .00035)
            slot = block(ink, (side*.136,-.01128,z), (.0037,.00009,.00055), .00003, face)
            slot.rotation_euler.y = side*.37 + z*11

# A short turn, a delayed return and a partial mechanical test. The detent settles before the hold.
hinge.rotation_mode = 'QUATERNION'
data = hinge.animation_data_create()
for name, keys in [
    ('Close', [(0,0),(22,0),(30,14),(46,151),(54,183),(60,179),(65,180),(132,180),(145,92),(159,0),(180,0)]),
    ('Open', [(0,180),(44,180),(67,32),(74,-3),(80,1),(87,0),(144,0),(171,180),(180,180)]),
    ('Inspect', [(0,0),(24,0),(54,68),(70,53),(96,110),(116,110),(160,0),(180,0)])]:
    action = bpy.data.actions.new(name)
    data.action = action
    for frame, deg in keys:
        hinge.rotation_quaternion = (math.cos(math.radians(deg)/2), math.sin(math.radians(deg)/2), 0, 0)
        hinge.keyframe_insert(data_path='rotation_quaternion', frame=frame)
    track = data.nla_tracks.new()
    track.name = name
    track.strips.new(name, 0, action)
    data.action = None
    track.mute = name != 'Close'
scene.frame_set(0)
bpy.ops.wm.save_as_mainfile(filepath=str(dest/'counter.blend'))
# Text is editable in Blender. Export the same lettering as bevelled mesh geometry.
for obj in list(scene.objects):
    if obj.type == 'FONT':
        bpy.ops.object.select_all(action='DESELECT')
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.convert(target='MESH')
# Pack rigid parts with the same parent and finish into one primitive.
# Leave the editable assemblies above intact in the saved .blend.
groups = {}
for obj in list(scene.objects):
    if obj.type != 'MESH':
        continue
    bpy.ops.object.select_all(action='DESELECT')
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    triangulate = obj.modifiers.new('Triangulate for tangent export', 'TRIANGULATE')
    triangulate.keep_custom_normals = True
    bpy.ops.object.convert(target='MESH')
    key = obj.parent, obj.active_material
    groups.setdefault(key, []).append(obj)
for parts in groups.values():
    if len(parts) <= 1:
        continue
    bpy.ops.object.select_all(action='DESELECT')
    for obj in parts:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    bpy.ops.object.join()
bpy.ops.export_scene.gltf(filepath=str(dest/'counter.glb'), export_format='GLB', export_apply=True,
    export_tangents=True, export_yup=True, export_animations=True, export_animation_mode='NLA_TRACKS',
    export_force_sampling=True, export_frame_range=True, export_frame_step=1)
