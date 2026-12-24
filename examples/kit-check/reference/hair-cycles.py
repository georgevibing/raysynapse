# Draw the hair comparison with Blender Cycles, the ground truth.
#   blender -b --factory-startup -P hair-cycles.py -- <folder of hair-scene.mjs> [samples] [part of a name]
# Writes linear RGB, top row first: cycles-<shot>.f32, and cover-<shot>.f32, the share of a pixel that has
# hair in front. Every strand is a curve with the Chiang model of the Principled Hair BSDF, and light bounces
# between the strands until it is gone. The strands stand at random, so each picture is the mean of several
# tresses.
import array, json, math, os, random, sys
import bpy
from mathutils import Vector

args = sys.argv[sys.argv.index('--') + 1:]
folder, samples, only = os.path.abspath(args[0]), int(args[1]) if len(args) > 1 else 128, args[2] if len(args) > 2 else ''
data = json.load(open(os.path.join(folder, 'scene.json')))
TRESSES = data['tresses']
turn = lambda v: Vector((v[0], -v[2], v[1]))  # +Y up to +Z up.
large = 100  # Drawn larger than life, so that no ray starts within a strand's rounding error.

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
for name in ('max', 'transmission', 'glossy', 'diffuse'):
    setattr(scene.cycles, f'{name}_bounces', 256)
scene.cycles.min_light_bounces = 0
scene.cycles.sample_clamp_indirect = 0
scene.cycles.blur_glossy = 0
scene.cycles.caustics_refractive = scene.cycles.caustics_reflective = True
scene.cycles_curves.shape = 'RIBBONS'
scene.cycles_curves.subdivisions = 3
scene.render.resolution_x, scene.render.resolution_y = data['width'], data['height']
scene.render.resolution_percentage = 100
scene.render.film_transparent = True
scene.render.filter_size = 1
scene.cycles.pixel_filter_type = 'BOX'
scene.render.image_settings.file_format = 'OPEN_EXR'
scene.render.image_settings.color_depth = '32'
scene.render.image_settings.color_mode = 'RGBA'
scene.view_settings.view_transform = 'Standard'
world = bpy.data.worlds.new('world')
scene.world = world
world.use_nodes = True
background = world.node_tree.nodes['Background']
background.inputs['Color'].default_value = (1, 1, 1, 1)
world.cycles_visibility.camera = False

camera = bpy.data.cameras.new('camera')
camera.sensor_fit, camera.clip_start, camera.angle_y = 'VERTICAL', 0.01, data['fov']
eye = bpy.data.objects.new('camera', camera)
scene.collection.objects.link(eye)
scene.camera = eye
eye.location = turn(data['eye']) * large
eye.rotation_euler = (turn(data['target']) * large - eye.location).to_track_quat('-Z', 'Y').to_euler()
sun = bpy.data.lights.new('sun', 'SUN')
sun.angle = 0
lamp = bpy.data.objects.new('sun', sun)
scene.collection.objects.link(lamp)

material = bpy.data.materials.new('hair')
material.use_nodes = True
nodes = material.node_tree.nodes
nodes.clear()
shader, out = nodes.new('ShaderNodeBsdfHairPrincipled'), nodes.new('ShaderNodeOutputMaterial')
shader.model, shader.parametrization = 'CHIANG', 'COLOR'
for name, value in (('Radial Roughness', data['across']), ('Offset', data['tilt']), ('IOR', data['ior']), ('Coat', 0),
                    ('Random Roughness', 0), ('Random Color', 0)):
    if name in shader.inputs:
        shader.inputs[name].default_value = value
material.node_tree.links.new(shader.outputs[0], out.inputs['Surface'])


def grow(around, seed):
    shape, draw = data['tress'], random.Random(seed)
    radius, length = shape['radius'], shape['length']
    each = 1 / (2 * shape['strand'] * shape['reach'])
    paths = []
    if around:
        points = 97
        for _ in range(round(each * radius * length)):
            r, y, start = radius * draw.random(), (draw.random() - .5) * length, draw.random() * 2 * math.pi
            paths.append([(r * math.sin(start + a), y, r * math.cos(start + a)) for a in (i / (points - 1) * 2 * math.pi for i in range(points))])
    else:
        points = 4
        for _ in range(round(each * math.pi * radius * radius)):
            r, a = radius * math.sqrt(draw.random()), draw.random() * 2 * math.pi
            # The scales of a strand point to its tip, which hangs down.
            paths.append([(r * math.sin(a), (.5 - i / (points - 1)) * length, r * math.cos(a)) for i in range(points)])
    curves = bpy.data.hair_curves.new('around' if around else 'along')
    curves.add_curves([points] * len(paths))
    curves.points.foreach_set('position', [v for path in paths for p in path for v in turn(p) * large])
    curves.points.foreach_set('radius', [shape['strand'] * large] * (points * len(paths)))
    curves.materials.append(material)
    thing = bpy.data.objects.new(curves.name, curves)
    scene.collection.objects.link(thing)
    if not seed:
        print(curves.name, len(paths), 'strands')
    return thing


tresses = {'along': [grow(False, i) for i in range(TRESSES)], 'around': [grow(True, i) for i in range(TRESSES)]}


def render(name):
    path = os.path.join(folder, f'{name}.exr')
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    image = bpy.data.images.load(path)
    image.colorspace_settings.name = 'Non-Color'
    w, h = image.size
    pixels = array.array('f', [0]) * (w * h * 4)
    image.pixels.foreach_get(pixels)
    bpy.data.images.remove(image)
    os.remove(path)
    return pixels, w, h


def write(name, pixels, w, h, channels):
    out = array.array('f')
    for y in range(h - 1, -1, -1):
        for x in range(w):
            i = (y * w + x) * 4
            out.extend(pixels[i + c] / TRESSES for c in channels)
    with open(os.path.join(folder, f'{name}.f32'), 'wb') as file:
        out.tofile(file)


for shot in data['shots']:
    if only not in shot['name']:
        continue
    shader.inputs['Color'].default_value = (*shot['colour'], 1)
    shader.inputs['Roughness'].default_value = shot['roughness']
    sun.energy = shot['irradiance']
    lamp.hide_render = not shot['irradiance']
    lamp.rotation_euler = turn(shot['sun']).to_track_quat('Z', 'Y').to_euler()
    background.inputs['Strength'].default_value = shot['even']
    total = None
    for tress in tresses[shot['strands']]:
        for thing in tresses['along'] + tresses['around']:
            thing.hide_render = thing != tress
        seen, w, h = render(shot['name'])
        total = [a + b for a, b in zip(total, seen)] if total else seen
    write(f"cycles-{shot['name']}", total, w, h, (0, 1, 2))
    write(f"cover-{shot['name']}", total, w, h, (3, 3, 3))
