# Draw the eye comparison with Blender Cycles, the ground truth.
#   blender -b --factory-startup -P eye-cycles.py -- <folder of eye-scene.mjs> [samples] [check]
# Writes linear RGB, top row first: cycles-<shot>.f32. The cornea is glass above a flat iris. Even light
# finds its way through it by chance. The sun on the iris comes from light-<shot>.f32.
# With `check`, solved-<shot>.f32 has the sun from the solver in Cycles instead (manifold next event
# estimation), which is right where it finds a path and black where it does not.
import array, json, math, os, sys
import bpy
from mathutils import Vector

args = sys.argv[sys.argv.index('--') + 1:]
folder, samples, check = os.path.abspath(args[0]), int(args[1]) if len(args) > 1 else 1024, 'check' in args
data = json.load(open(os.path.join(folder, 'scene.json')))
turn = lambda v: Vector((v[0], -v[2], v[1]))  # +Y up to +Z up.
large = 100  # Drawn larger than life: the solver takes nothing under a millimetre.
ior, rim = data['eye']['ior'], data['eye']['iris'] / 1000 * large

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
scene.cycles.max_bounces = 12
scene.cycles.transmission_bounces = 12
scene.cycles.glossy_bounces = 4
scene.cycles.diffuse_bounces = 1  # To the light and no further. No renderer here bounces light between surfaces.
scene.cycles.sample_clamp_indirect = 0
scene.cycles.blur_glossy = 0
scene.cycles.caustics_refractive = True
scene.cycles.caustics_reflective = False
scene.render.resolution_x, scene.render.resolution_y = data['width'], data['height']
scene.render.resolution_percentage = 100
scene.render.filter_size = 0.01  # One sample position per pixel centre, as a raster frame.
scene.render.image_settings.file_format = 'OPEN_EXR'
scene.render.image_settings.color_depth = '32'
scene.view_settings.view_transform = 'Standard'
world = bpy.data.worlds.new('world')
scene.world = world
world.use_nodes = True
background = world.node_tree.nodes['Background']
background.inputs['Color'].default_value = (1, 1, 1, 1)
world.cycles_visibility.camera = False

camera = bpy.data.cameras.new('camera')
camera.sensor_fit, camera.clip_start = 'VERTICAL', 0.01
eye = bpy.data.objects.new('camera', camera)
scene.collection.objects.link(eye)
scene.camera = eye
sun = bpy.data.lights.new('sun', 'SUN')
sun.angle = 0
lamp = bpy.data.objects.new('sun', sun)
scene.collection.objects.link(lamp)
picture = bpy.data.images.load(os.path.join(folder, 'eye.png'))


def nodes_of(name):
    material = bpy.data.materials.new(name)
    material.use_nodes = True
    material.node_tree.nodes.clear()
    return material, material.node_tree.nodes, material.node_tree.links


def painted(name, scale, kind):
    material, nodes, links = nodes_of(name)
    out, texture, gain = nodes.new('ShaderNodeOutputMaterial'), nodes.new('ShaderNodeTexImage'), nodes.new('ShaderNodeVectorMath')
    texture.image = picture
    gain.operation = 'SCALE'
    gain.inputs['Scale'].default_value = scale
    links.new(texture.outputs['Color'], gain.inputs[0])
    shader = nodes.new(kind)
    if kind == 'ShaderNodeBsdfPrincipled':
        shader.inputs['Roughness'].default_value = data['roughness']
        shader.inputs['IOR'].default_value = ior
        links.new(gain.outputs[0], shader.inputs['Base Color'])
    else:
        links.new(gain.outputs[0], shader.inputs['Color'])
    links.new(shader.outputs[0], out.inputs['Surface'])
    return material


def clear():
    material, nodes, links = nodes_of('cornea')
    out, shader = nodes.new('ShaderNodeOutputMaterial'), nodes.new('ShaderNodeBsdfGlass')
    shader.inputs['Roughness'].default_value = 0
    shader.inputs['IOR'].default_value = ior
    links.new(shader.outputs[0], out.inputs['Surface'])
    return material


def lit(shot):
    # The texture is the colour from the front, so it gives off that share of the light on it. Leaving the
    # water, light spreads by the square of the index, which Cycles does not count for a lamp.
    values = array.array('f')
    with open(os.path.join(folder, f'light-{shot}.f32'), 'rb') as file:
        values.frombytes(file.read())
    n = math.isqrt(len(values))
    image = bpy.data.images.new('light', n, n, float_buffer=True, is_data=True)
    image.pixels.foreach_set(array.array('f', (v for y in range(n - 1, -1, -1) for x in range(n)
                                               for v in (*[values[y * n + x] / math.pi] * 3, 1))))
    image.update()
    material, nodes, links = nodes_of('lit')
    out, shader, uv = nodes.new('ShaderNodeOutputMaterial'), nodes.new('ShaderNodeEmission'), nodes.new('ShaderNodeUVMap')
    place, light, colour, both = nodes.new('ShaderNodeMapping'), nodes.new('ShaderNodeTexImage'), nodes.new('ShaderNodeTexImage'), nodes.new('ShaderNodeVectorMath')
    size = 1 / (2 * data['eye']['uv'])
    place.inputs['Scale'].default_value = (size, size, 1)
    place.inputs['Location'].default_value = (.5 - .5 * size, .5 - .5 * size, 0)
    light.image, light.extension, colour.image, both.operation = image, 'CLIP', picture, 'MULTIPLY'
    links.new(uv.outputs[0], place.inputs['Vector'])
    links.new(place.outputs[0], light.inputs['Vector'])
    links.new(light.outputs['Color'], both.inputs[0])
    links.new(colour.outputs['Color'], both.inputs[1])
    links.new(both.outputs[0], shader.inputs['Color'])
    links.new(shader.outputs[0], out.inputs['Surface'])
    return material


def black(roughness):
    # Nothing but a reflection, or not even that.
    material, nodes, links = nodes_of('black')
    out = nodes.new('ShaderNodeOutputMaterial')
    if roughness:
        shader = nodes.new('ShaderNodeBsdfPrincipled')
        shader.inputs['Base Color'].default_value = (0, 0, 0, 1)
        shader.inputs['Roughness'].default_value = roughness
        shader.inputs['IOR'].default_value = ior
        links.new(shader.outputs[0], out.inputs['Surface'])
    return material


def load(name):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=os.path.join(folder, name + '.glb'))
    thing = next(o for o in bpy.data.objects if o not in before and o.type == 'MESH')
    thing.scale = [large] * 3
    bpy.context.view_layer.update()
    return thing


white, cornea, iris = load('white'), load('cornea'), load('iris')
for thing in (white, cornea, iris):
    thing.data.materials.clear()
    thing.data.materials.append(None)
# The texture says how the iris looks through the cornea from the front. Under water it is lighter by
# the square of the index, the share by which light spreads out on leaving.
under = painted('iris', ior * ior, 'ShaderNodeBsdfDiffuse')
paint, glass, dull, gloss = painted('white', 1, 'ShaderNodeBsdfPrincipled'), clear(), black(0), black(data['roughness'])
cornea.cycles.is_caustics_caster = True
iris.cycles.is_caustics_receiver = True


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


def draw(name, sunny, below):
    white.data.materials[0], cornea.data.materials[0], iris.hide_render = paint, glass, False
    iris.data.materials[0] = below
    seen, w, h = render(name)
    # Smooth glass mirrors even light, but it has no highlight of a sun. That comes from a black ball.
    if sunny:
        white.data.materials[0], cornea.data.materials[0], iris.hide_render = dull, gloss, True
        seen = [a + b for a, b in zip(seen, render(name)[0])]
    out = array.array('f')
    for y in range(h - 1, -1, -1):
        for x in range(w):
            i = (y * w + x) * 4
            out.extend(seen[i:i + 3])
    with open(os.path.join(folder, f'{name}.f32'), 'wb') as file:
        out.tofile(file)


for shot in data['shots']:
    camera.angle_y = shot['fov']
    eye.location = turn(shot['eye']) * large
    eye.rotation_euler = (turn(shot['target']) * large - eye.location).to_track_quat('-Z', 'Y').to_euler()
    sun.energy = shot['irradiance']
    lamp.hide_render = not shot['irradiance']
    lamp.rotation_euler = turn(shot['sun']).to_track_quat('Z', 'Y').to_euler()
    background.inputs['Strength'].default_value = shot['even']
    if not check:
        draw(f"cycles-{shot['name']}", shot['irradiance'] > 0, lit(shot['name']) if shot['irradiance'] else under)
    elif shot['irradiance']:
        sun.cycles.is_caustics_light = True
        draw(f"solved-{shot['name']}", True, under)
