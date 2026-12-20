# SPDX-License-Identifier: MIT
# Lay out a small level in Blender from the command line and export it with the settings that
# docs/levels.md gives, to prove those settings. Nothing here is shipped with a game.
#   blender --background --factory-startup --python examples/starter/review/blender-level.py -- out/level.glb
# Linked duplicates (Alt+D) share one mesh, so the level draws them as copies of one model.
import math
import sys

import bpy

output = sys.argv[sys.argv.index('--') + 1] if '--' in sys.argv else 'level.glb'
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.unit_settings.system = 'METRIC'
scene.unit_settings.scale_length = 1.0


def material(name, colour, emission=None):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    shader = m.node_tree.nodes['Principled BSDF']
    shader.inputs['Base Color'].default_value = (*colour, 1)
    shader.inputs['Roughness'].default_value = 0.7
    if emission:
        shader.inputs['Emission Color'].default_value = (*emission, 1)
        shader.inputs['Emission Strength'].default_value = 4.0
    return m


def link(obj):
    scene.collection.objects.link(obj)
    return obj


# One floor, one crate mesh shared by six objects, one pillar mesh under a parent.
bpy.ops.mesh.primitive_plane_add(size=24, location=(0, 0, 0))
floor = bpy.context.active_object
floor.name = 'Floor'
floor.data.materials.append(material('Stone', (0.35, 0.34, 0.32)))
floor['collider'] = 'box'

bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, 0.5))
crate = bpy.context.active_object
crate.name = 'Crate'
crate.data.name = 'CrateMesh'
crate.data.materials.append(material('Wood', (0.55, 0.36, 0.18)))
for i, (x, y) in enumerate([(3, 2), (3.2, 3.4), (-3, 2.5), (-4, -3), (2, -4)]):
    copy = link(crate.copy())  # Linked duplicate: the same mesh data.
    copy.name = f'Crate.{i + 1:03d}'
    copy.location = (x, y, 0.5)
    copy.rotation_euler = (0, 0, 0.3 * i)
copy.scale = (-1, 1, 1)          # The last one is mirrored.
scene.objects['Crate.002'].scale = (1.5, 0.6, 1)  # Non-uniform scale.

bpy.ops.object.empty_add(location=(-5, 5, 0))
colonnade = bpy.context.active_object
colonnade.name = 'Colonnade'
bpy.ops.mesh.primitive_cylinder_add(radius=0.3, depth=3, location=(0, 0, 1.5))
pillar = bpy.context.active_object
pillar.name = 'Pillar'
pillar.data.materials.append(material('Marble', (0.8, 0.8, 0.78)))
pillar.parent = colonnade
for i in range(1, 4):
    copy = link(pillar.copy())
    copy.name = f'Pillar.{i:03d}'
    copy.parent = colonnade
    copy.location = (2.0 * i, 0, 1.5)

# Lights in Blender's units: watts for point and spot, W/m² for the sun. A light with a node
# tree exports the colour and strength of its Emission node instead of these, so lights made
# here use none. docs/levels.md says the same for lights made in the interface.
def lamp_data(name, kind):
    data = bpy.data.lights.new(name, kind)
    data.use_nodes = False
    return data


sun = lamp_data('Sun', 'SUN')
sun.energy = 3.0
sun_object = link(bpy.data.objects.new('Sun', sun))
sun_object.rotation_euler = (math.radians(40), 0, math.radians(30))
lamp = lamp_data('Lamp', 'POINT')
lamp.energy = 100.0
lamp.color = (1.0, 0.8, 0.6)
link(bpy.data.objects.new('Lamp', lamp)).location = (0, 0, 2.5)
spot = lamp_data('Spot', 'SPOT')
spot.energy = 200.0
spot.spot_size = math.radians(60)
spot.spot_blend = 0.2
spot_object = link(bpy.data.objects.new('Spot', spot))
spot_object.location = (3, 3, 4)
spot_object.rotation_euler = (0, 0, 0)  # Pointing down.

# Two named cameras.
for name, at, turn, lens in [('Overview', (0, -14, 9), (math.radians(60), 0, 0), 28), ('Gate', (6, -6, 1.7), (math.radians(85), 0, math.radians(45)), 50)]:
    data = bpy.data.cameras.new(name)
    data.lens = lens
    data.clip_start = 0.1
    data.clip_end = 200
    obj = link(bpy.data.objects.new(name, data))
    obj.location = at
    obj.rotation_euler = turn

# Custom properties the game reads: where the player starts and a trigger.
spawn = link(bpy.data.objects.new('Spawn', None))
spawn.location = (0, -2, 0)
spawn['spawn'] = 'player'
gate = link(bpy.data.objects.new('GateTrigger', None))
gate.location = (6, -6, 0)
gate['trigger'] = 'gate'
gate['radius'] = 2.5
gate['count'] = 3
gate['enabled'] = True
gate['tint'] = (0.2, 0.4, 0.6)

# The export settings of docs/levels.md.
bpy.ops.export_scene.gltf(
    filepath=output,
    export_format='GLB',
    export_yup=True,
    export_apply=True,
    export_cameras=True,
    export_lights=True,
    export_extras=True,
    export_import_convert_lighting_mode='COMPAT',
    export_animations=False,
    export_gpu_instances=False,
)
print('Exported', output)
