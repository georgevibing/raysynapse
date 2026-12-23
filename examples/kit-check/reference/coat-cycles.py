# Draw the clear coat comparison with Blender Cycles, the ground truth.
#   blender -b --factory-startup -P coat-cycles.py -- <folder of coat-scene.mjs> [samples]
# Writes cycles-sun.f32, cycles-studio.f32, cycles-panelsun.f32 and cycles-panelstudio.f32:
# 960 x 540 linear RGB, top row first.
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
scene.cycles.max_bounces = 12
scene.cycles.sample_clamp_indirect = 0
scene.cycles.blur_glossy = 0
scene.render.resolution_x, scene.render.resolution_y = data['width'], data['height']
scene.render.resolution_percentage = 100
scene.render.filter_size = 0.01  # One sample position per pixel centre, as a raster frame.
scene.render.image_settings.file_format = 'OPEN_EXR'
scene.render.image_settings.color_depth = '32'
scene.view_settings.view_transform = 'Standard'

camera = bpy.data.cameras.new('camera')
camera.sensor_fit = 'VERTICAL'
camera.angle_y = data['camera']['fov']
eye = bpy.data.objects.new('camera', camera)
scene.collection.objects.link(eye)
eye.location = turn(data['camera']['eye'])
eye.rotation_euler = (turn(data['camera']['target']) - eye.location).to_track_quat('-Z', 'Y').to_euler()
scene.camera = eye


def coated(s):
    material = bpy.data.materials.new('coat')
    material.use_nodes = True
    shader = material.node_tree.nodes['Principled BSDF']
    shader.distribution = 'MULTI_GGX'
    values = {'Base Color': (*s['base'], 1), 'Metallic': s['metallic'], 'Roughness': s['roughness'], 'IOR': 1.5,
              'Coat Weight': s['coat'], 'Coat Roughness': s['coatRoughness'], 'Coat IOR': 1.5}
    for name, value in values.items():
        shader.inputs[name].default_value = value
    return material


spheres, panels = [], []
for s in data['spheres']:
    bpy.ops.mesh.primitive_uv_sphere_add(segments=192, ring_count=96, radius=data['radius'], location=turn(s['centre']))
    ball = bpy.context.object
    bpy.ops.object.shade_smooth()
    ball.data.materials.append(coated(s))
    spheres.append(ball)

flakes = bpy.data.images.load(os.path.join(folder, 'flakes.png'))
flakes.colorspace_settings.name = 'Non-Color'
half = [size / 2 for size in data['panelSize']]
lean = data['lean']
for s in data['panels']:
    corners = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    at = [Vector(s['centre']) + Vector((x * half[0], y * half[1] * math.cos(lean), -y * half[1] * math.sin(lean))) for x, y in corners]
    mesh = bpy.data.meshes.new('panel')
    mesh.from_pydata([turn(p) for p in at], [], [(0, 1, 2, 3)])
    uv = mesh.uv_layers.new(name='uv')
    for loop, (x, y) in zip(uv.data, corners):
        loop.uv = (x / 2 + .5, y / 2 + .5)
    panel = bpy.data.objects.new('panel', mesh)
    scene.collection.objects.link(panel)
    material = coated(s)
    nodes, links = material.node_tree.nodes, material.node_tree.links
    image, normal = nodes.new('ShaderNodeTexImage'), nodes.new('ShaderNodeNormalMap')
    image.image = flakes
    links.new(image.outputs['Color'], normal.inputs['Color'])
    links.new(normal.outputs['Normal'], nodes['Principled BSDF'].inputs['Normal'])
    mesh.materials.append(material)
    panels.append(panel)
# A sphere sees no other sphere in the raster renderers. Keep them out of each other's reflections.
for thing in spheres + panels:
    thing.visible_diffuse = thing.visible_glossy = thing.visible_shadow = False

world = bpy.data.worlds.new('world')
scene.world = world
world.use_nodes = True
background = world.node_tree.nodes['Background']


def draw(light):
    for name, shown in ((light, spheres), ('panel' + light, panels)):
        for thing in spheres + panels:
            thing.hide_render = thing not in shown
        render(name)


def render(name):
    path = os.path.join(folder, f'cycles-{name}.exr')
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
    out.tofile(open(os.path.join(folder, f'cycles-{name}.f32'), 'wb'))


sun = bpy.data.lights.new('sun', 'SUN')
sun.energy, sun.angle = data['sun']['irradiance'], 0
lamp = bpy.data.objects.new('sun', sun)
scene.collection.objects.link(lamp)
lamp.rotation_euler = turn(data['sun']['direction']).to_track_quat('Z', 'Y').to_euler()
background.inputs['Strength'].default_value = 0
draw('sun')

lamp.hide_render = True
w, h = 512, 256
source = array.array('f')
source.fromfile(open(os.path.join(folder, 'studio.f32'), 'rb'), w * h * 3)
panorama = bpy.data.images.new('studio', w, h, float_buffer=True, is_data=True)
flat = array.array('f', [1]) * (w * h * 4)
for y in range(h):
    for x in range(w):
        # Blender looks along -Y at the centre of a panorama, and x runs the other way round Z.
        phi = -((x + .5) / w - .5) * 2 * math.pi  # atan2(y, x) of the direction in Blender's axes.
        d = (math.cos(phi), math.sin(phi))
        # Back to +Y up: x = d.x, z = -d.y. +X sits at the centre and +Z at three quarters.
        u = math.atan2(-d[1], d[0]) / (2 * math.pi) + .5
        k = (y * w + min(w - 1, int(u * w))) * 3
        o = ((h - 1 - y) * w + x) * 4
        flat[o:o + 3] = source[k:k + 3]
panorama.pixels.foreach_set(flat)
panorama.update()
texture = world.node_tree.nodes.new('ShaderNodeTexEnvironment')
texture.image = panorama
world.node_tree.links.new(texture.outputs['Color'], background.inputs['Color'])
background.inputs['Strength'].default_value = 1
draw('studio')
