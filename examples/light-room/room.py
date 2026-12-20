# SPDX-License-Identifier: MIT
"""Author the level and optionally render its fixed Cycles comparisons in Blender 5.1."""
import argparse
import json
import math
from pathlib import Path
import sys

import bpy
from mathutils import Vector
import numpy as np


parser = argparse.ArgumentParser()
parser.add_argument("directory", type=Path)
parser.add_argument("--render", action="store_true")
parser.add_argument("--samples", type=int, default=1024)
parser.add_argument("--width", type=int, default=1920)
parser.add_argument("--seed", type=int, default=41)
parser.add_argument("--shots", nargs="+", default=["front", "strip", "doorway", "behind", "block", "light", "removed"])
args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
out = args.directory.resolve()
out.mkdir(parents=True, exist_ok=True)
room = json.loads(Path(__file__).with_name("room.json").read_text())
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.unit_settings.system = 'METRIC'
scene.render.engine = 'CYCLES'
scene.render.resolution_percentage = 100
scene.render.resolution_x = args.width
scene.render.resolution_y = args.width * 9 // 16
scene.view_settings.view_transform = 'Standard'
scene.view_settings.exposure = 0
scene.cycles.max_bounces = scene.cycles.diffuse_bounces = 12
scene.cycles.sample_clamp_indirect = 0
scene.cycles.samples = args.samples
scene.cycles.seed = args.seed
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = 'BOX'
scene.render.image_settings.file_format = 'PNG'
scene.render.image_settings.color_mode = 'RGB'
scene.render.dither_intensity = 0


def xyz(v):
    # glTF (+Y up) to Blender (+Z up)
    x, y, z = v
    return Vector((x, -z, y))


def material(name, color, radiance=0):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    mat.use_backface_culling = True
    shader = mat.node_tree.nodes["Principled BSDF"]
    shader.inputs["Base Color"].default_value = (*color, 1)
    shader.inputs["Roughness"].default_value = 1
    shader.inputs["IOR"].default_value = 1
    if radiance:
        shader.inputs["Emission Color"].default_value = (1, 1, 1, 1)
        shader.inputs["Emission Strength"].default_value = radiance
        mat.cycles.emission_sampling = 'FRONT'
    return mat


def place(name, mat):
    obj = bpy.context.active_object
    obj.name = obj.data.name = name
    obj.data.materials.append(mat)
    return obj


palette = {name: material(name, rgb) for name, rgb in room["materials"].items()}
for name, shade, at, size, *yaw in room["boxes"]:
    bpy.ops.mesh.primitive_cube_add(size=1, location=xyz(at))
    obj = place(name, palette[shade])
    obj.scale = size[0], size[2], size[1]
    obj.rotation_euler.z = math.radians(yaw[0] if yaw else 0)

ball = room["sphere"]
bpy.ops.mesh.primitive_uv_sphere_add(segments=ball["segments"], ring_count=ball["rings"],
                                     radius=ball["radius"], location=xyz(ball["center"]))
place("Sphere", palette["white"])
bpy.ops.object.shade_smooth()
panel = room["panel"]
bpy.ops.mesh.primitive_plane_add(size=1, location=xyz(panel["center"]), rotation=(math.pi, 0, 0))
lamp = place("Panel", material("Emitter", (0, 0, 0), panel["radiance"]))
lamp.scale = *panel["size"], 1
block = scene.objects["Short"]
changes = room["controls"]
block["delta"] = changes["blockDelta"]
lamp["delta"] = changes["lightDelta"]

for name, eye, target, fov in room["cameras"]:
    data = bpy.data.cameras.new(name)
    data.lens = 0.5 * data.sensor_width * 9 / 16 / math.tan(math.radians(fov) * 0.5)
    data.clip_start, data.clip_end = 0.03, 60
    camera = bpy.data.objects.new(name, data)
    scene.collection.objects.link(camera)
    camera.location = xyz(eye)
    camera.rotation_euler = (xyz(target) - xyz(eye)).to_track_quat('-Z', 'Y').to_euler()
scene.camera = scene.objects["front"]

# One source for the level and the path-traced reference. Only the front emits.
bpy.ops.export_scene.gltf(
    filepath=str(out / "room.glb"), export_format='GLB', export_yup=True, export_apply=True,
    export_cameras=True, export_lights=True, export_extras=True, export_import_convert_lighting_mode='COMPAT',
    export_animations=False, export_gpu_instances=False)
tree = lamp.data.materials[0].node_tree
shader = tree.nodes["Principled BSDF"]
mix = tree.nodes.new("ShaderNodeMixShader")
mix.location = (380, 240)
geom = tree.nodes.new("ShaderNodeNewGeometry")
geom.location = (0, 500)
black = tree.nodes.new("ShaderNodeBsdfDiffuse")
black.inputs["Color"].default_value = (0, 0, 0, 1)
black.location = (40, -180)
target = tree.nodes.new("ShaderNodeOutputMaterial")
target.target = 'CYCLES'
target.location = (650, 200)
tree.links.new(geom.outputs["Backfacing"], mix.inputs[0])
tree.links.new(shader.outputs[0], mix.inputs[1])
tree.links.new(black.outputs[0], mix.inputs[2])
tree.links.new(mix.outputs[0], target.inputs[0])
bpy.ops.wm.save_as_mainfile(filepath=str(out / "room.blend"), compress=True)
if not args.render:
    sys.exit(0)

prefs = bpy.context.preferences.addons["cycles"].preferences
prefs.compute_device_type = 'OPTIX'
prefs.refresh_devices()
for device in prefs.devices:
    device.use = device.type == 'OPTIX' and 'RTX 4090' in device.name
active = [d.name for d in prefs.devices if d.use]
if not active:
    raise RuntimeError("The reference needs an RTX 4090 with OptiX")
print("Rendering on", active)
scene.cycles.device = 'GPU'
view = scene.view_layers[0]
view.use_pass_diffuse_color = view.use_pass_diffuse_indirect = True
group = scene.compositing_node_group = bpy.data.node_groups.new("Reference", "CompositorNodeTree")
layers = group.nodes.new("CompositorNodeRLayers")
writer = group.nodes.new("CompositorNodeOutputFile")
writer.directory = str(out)
writer.format.media_type = 'IMAGE'
writer.format.file_format = 'OPEN_EXR'
writer.format.color_depth = '32'
writer.format.color_mode = 'RGB'
for key in ("Image", "Diffuse Indirect", "Diffuse Color"):
    writer.file_output_items.new("RGBA", key)
    group.links.new(layers.outputs[key], writer.inputs[key])


def linear(key):
    image = bpy.data.images.load(str(out / f"{writer.file_name}{key}.exr"))
    width, height = image.size
    pixels = np.empty(width * height * 4, dtype='f')
    image.pixels.foreach_get(pixels)
    bpy.data.images.remove(image)
    return pixels.reshape(height, width, 4)[::-1, :, :3]


def downsample(name, pixels):
    h, w, _ = pixels.shape
    samples = pixels.reshape(180, h // 180, 320, w // 320, 3).mean(axis=(1, 3))
    samples.astype("<f4").tofile(out / f"{name}.rgb")


for shot in args.shots:
    scene.camera = scene.objects[{"block": "front", "light": "front", "removed": "doorway"}.get(shot, shot)]
    lamp.location = xyz(panel["center"]) + (shot == "light") * xyz(lamp["delta"])
    block.location = xyz(next(box[2] for box in room["boxes"] if box[0] == "Short")) + (shot == "block") * xyz(block["delta"])
    for name in changes["removed"]:
        scene.objects[name].hide_render = shot == "removed"
    writer.file_name = shot + "-"
    scene.render.filepath = str(out / f"{shot}.png")
    bpy.ops.render.render(write_still=True)
    downsample(shot, linear("Image"))
    downsample(shot + "-indirect", linear("Diffuse Indirect") * linear("Diffuse Color"))
