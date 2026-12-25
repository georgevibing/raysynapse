# SPDX-License-Identifier: MIT
# Animate cameras in Blender, export them as docs/film-shots.md says and write down where Blender has
# them in every frame. blender-shots.mjs compares that with the film shots of the imported level.
#   blender --background --factory-startup --python examples/starter/review/blender-shots.py -- out/shots.glb [--actions] [--tall]
# --actions exports with Blender's default animation mode and no markers. The keys of each camera are its
# shot then, and a lens that moves stays behind.
# --tall renders in portrait, 1080 x 1920.
import json
import math
import re
import sys
from pathlib import Path

import bpy

args = sys.argv[sys.argv.index("--") + 1:]
output, actions, tall = Path(args[0]).resolve(), "--actions" in args, "--tall" in args
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.fps = 24
scene.frame_start, scene.frame_end = 1, 240
scene.render.resolution_x, scene.render.resolution_y = (1080, 1920) if tall else (1920, 1080)


def thing(name, data=None, at=(0, 0, 0), turn=(0, 0, 0)):
    item = bpy.data.objects.new(name, data)
    item.location, item.rotation_euler = at, turn
    scene.collection.objects.link(item)
    return item


def camera(name, lens, at=(0, -6, 1.5), turn=(math.pi / 2, 0, 0), fit="AUTO"):
    data = bpy.data.cameras.new(name)
    data.lens, data.sensor_fit = lens, fit
    return thing(name, data, at, turn)


def key(item, path, frame, value):
    setattr(item, path, value)
    item.keyframe_insert(path, frame=frame)


face = thing("Face", at=(0, 0, 1.6))
key(face, "location", 1, (0, 0, 1.6))
key(face, "location", 240, (1.5, 0.5, 1.6))

# Moves and turns on Blender's own curves. The property focus holds the object itself.
arrive = camera("Arrive", 35)
key(arrive, "location", 1, (6, -8, 1.2)), key(arrive, "location", 40, (3, -7, 1.6)), key(arrive, "location", 72, (1, -5, 1.4))
key(arrive, "rotation_euler", 1, (1.5, 0, 0.6)), key(arrive, "rotation_euler", 72, (1.55, 0.1, 0.1))
arrive.data.dof.use_dof, arrive.data.dof.aperture_fstop, arrive.data.dof.focus_object = True, 2.8, face
arrive["handheld"] = 0.5

# Has no keys. What carries it turns.
cart = thing("Cart", at=(1, 0, 0))
key(cart, "rotation_euler", 73, (0, 0, 0)), key(cart, "rotation_euler", 120, (0, 0, 2.5))
ride = camera("Ride", 24, (0, -4, 1.8), (1.45, 0, 0), "VERTICAL")
ride.parent = cart
ride.data.dof.use_dof, ride.data.dof.aperture_fstop, ride.data.dof.focus_distance = True, 4, 3.5

# Slides along and keeps its eye on a thing that moves.
watch = camera("Watch", 50)
key(watch, "location", 121, (-4, -5, 1)), key(watch, "location", 168, (4, -5, 2.5))
follow = watch.constraints.new("TRACK_TO")
follow.target, follow.track_axis, follow.up_axis = face, "TRACK_NEGATIVE_Z", "UP_Y"

# Its lens moves.
zoom = camera("Zoom", 24, fit="HORIZONTAL")
key(zoom.data, "lens", 169, 24), key(zoom.data, "lens", 216, 85)

hold = camera("Hold", 40, (2, -5, 1)) # Has a marker and no key.
camera("Still", 40, (2, -5, 3)) # Has neither.
thing("Crate", at=(3, 3, 0))

shots = {"Arrive": (1, 72), "Ride": (73, 120), "Watch": (121, 168), "Zoom": (169, 216), "Hold": (217, 240)}
if actions:
    hold["seconds"] = 1.0
else:
    for name, (first, _) in shots.items():
        scene.timeline_markers.new(name, frame=first).camera = scene.objects[name]

# The lines of the guide, so that they stay true.
guide = (Path(__file__).resolve().parents[3] / "docs/film-shots.md").read_text(encoding="utf8")
exec(re.search(r"```python\n(.*?)```", guide, re.S)[1])

output.parent.mkdir(parents=True, exist_ok=True)
names = bpy.ops.export_scene.gltf.get_rna_type().properties.keys()
options = {"export_cameras": True, "export_extras": True, "export_lights": True}
if not actions:
    options.update(export_animation_mode="SCENE", export_pointer_animation=True)
missing = [name for name in options if name not in names]
print("Exporter options this Blender does not have:", missing or "none")
bpy.ops.export_scene.gltf(filepath=str(output), export_format="GLB", **{k: v for k, v in options.items() if k not in missing})

truth = {name: [] for name in shots}
turned = lambda v: [v[0], v[2], -v[1]]  # Blender's Z is up, glTF's Y is.
for frame in range(1, 241):
    scene.frame_set(frame)
    graph = bpy.context.evaluated_depsgraph_get()
    for name, (first, last) in shots.items():
        if not first <= frame <= last:
            continue
        item = scene.objects[name].evaluated_get(graph)
        place = item.matrix_world
        corner = item.data.view_frame(scene=scene)[0]
        eye, ahead = place.translation, -place.col[2].to_3d().normalized()
        truth[name].append({
            "at": (frame - first) / 24, "eye": turned(eye), "forward": turned(ahead), "up": turned(place.col[1].to_3d().normalized()),
            "yfov": 2 * math.atan(abs(corner[1] / corner[2])),
            "face": (scene.objects["Face"].evaluated_get(graph).matrix_world.translation - eye).dot(ahead),
        })
output.with_suffix(".json").write_text(json.dumps({"blender": bpy.app.version_string, "aspect": scene.render.resolution_x / scene.render.resolution_y, "actions": actions, "truth": truth}))
