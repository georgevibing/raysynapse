# Draw the skin comparison with Blender Cycles, the ground truth.
#   blender -b --factory-startup -P skin-cycles.py -- <folder of skin-scene.mjs> [samples]
# Writes 960 x 540 linear RGB, top row first: cycles-<shot>.f32, where light walks at random through a
# volume, and lambert-<shot>.f32 without any scattering.
import array, json, math, os, sys
import bpy
from mathutils import Vector

args = sys.argv[sys.argv.index('--') + 1:]
folder, samples = os.path.abspath(args[0]), int(args[1]) if len(args) > 1 else 1024
data = json.load(open(os.path.join(folder, 'scene.json')))
turn = lambda v: Vector((v[0], -v[2], v[1]))  # +Y up to +Z up.

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.engine = 'CYCLES'
preferences = bpy.context.preferences.addons['cycles'].preferences
preferences.compute_device_type = 'OPTIX'
preferences.get_devices()
for device in preferences.devices:
    device.use = device.type == 'OPTIX'
scene.cycles.device = 'GPU'
scene.cycles.samples = samples
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.max_bounces = 4
scene.cycles.diffuse_bounces = 0  # No renderer in the comparison bounces light from surface to surface.
scene.cycles.sample_clamp_indirect = 0
scene.render.resolution_x, scene.render.resolution_y = data['width'], data['height']
scene.render.resolution_percentage = 100
scene.render.filter_size = 0.01  # One sample position per pixel centre, as a raster frame.
scene.render.image_settings.file_format = 'OPEN_EXR'
scene.render.image_settings.color_depth = '32'
scene.view_settings.view_transform = 'Standard'
world = bpy.data.worlds.new('world')
scene.world = world
world.use_nodes = True
world.node_tree.nodes['Background'].inputs['Strength'].default_value = 0

camera = bpy.data.cameras.new('camera')
camera.sensor_fit, camera.clip_start = 'VERTICAL', 0.01
eye = bpy.data.objects.new('camera', camera)
scene.collection.objects.link(eye)
scene.camera = eye
sun = bpy.data.lights.new('sun', 'SUN')
sun.angle = 0
lamp = bpy.data.objects.new('sun', sun)
scene.collection.objects.link(lamp)


def surface(t, scatters):
    material = bpy.data.materials.new('surface')
    material.use_nodes = True
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()
    out = nodes.new('ShaderNodeOutputMaterial')
    if not scatters or 'distance' not in t:
        shader = nodes.new('ShaderNodeBsdfDiffuse')
        shader.inputs['Color'].default_value = (*t['base'], 1)
        links.new(shader.outputs[0], out.inputs['Surface'])
        return material
    shader = nodes.new('ShaderNodeSubsurfaceScattering')
    shader.falloff = 'RANDOM_WALK'
    shader.inputs['Color'].default_value = (*t['base'], 1)
    shader.inputs['Scale'].default_value = 1
    # The free path whose glow has this distance (Christensen and Burley 2015, equation 6). Cycles
    # divides a radius by 4 pi.
    path = [d * (1.9 - a + 3.5 * (a - .8) ** 2) for a, d in zip(t['base'], t['distance'])]
    shader.inputs['Radius'].default_value = [4 * math.pi * p for p in path]
    # The index only bends light on its way in. Rough and high, light enters evenly in all directions,
    # as a diffuse surface takes it. A low index would send it straight on, too deep.
    shader.inputs['IOR'].default_value = 3.8
    shader.inputs['Roughness'].default_value = 1
    shader.inputs['Subsurface Anisotropy' if 'Subsurface Anisotropy' in shader.inputs else 'Anisotropy'].default_value = 0
    links.new(shader.outputs[0], out.inputs['Surface'])
    return material


def render(name):
    path = os.path.join(folder, f'{name}.exr')
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    image = bpy.data.images.load(path)
    image.colorspace_settings.name = 'Non-Color'
    w, h = image.size
    pixels = array.array('f', [0]) * (w * h * 4)
    image.pixels.foreach_get(pixels)
    out = array.array('f')
    for y in range(h - 1, -1, -1):
        row = pixels[y * w * 4:(y + 1) * w * 4]
        for x in range(w):
            out.extend(row[x * 4:x * 4 + 3])
    out.tofile(open(os.path.join(folder, f'{name}.f32'), 'wb'))
    bpy.data.images.remove(image)


for shot in data['shots']:
    camera.angle_y = shot['fov']
    eye.location = turn(shot['eye'])
    eye.rotation_euler = (turn(shot['target']) - eye.location).to_track_quat('-Z', 'Y').to_euler()
    sun.energy = shot['irradiance']
    lamp.rotation_euler = turn(shot['sun']).to_track_quat('Z', 'Y').to_euler()
    things = []
    for t in shot['things']:
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=os.path.join(folder, t['mesh'] + '.glb'))
        thing = next(o for o in bpy.data.objects if o not in before and o.type == 'MESH')
        thing.location = turn(t['at'])
        if not shot['shadows']:
            thing.visible_shadow = False
        things.append((thing, t))
    for name, scatters in (('cycles', True), ('lambert', False)):
        for thing, t in things:
            thing.data.materials.clear()
            thing.data.materials.append(surface(t, scatters))
        render(f"{name}-{shot['name']}")
    for thing, _ in things:
        bpy.data.objects.remove(thing)
