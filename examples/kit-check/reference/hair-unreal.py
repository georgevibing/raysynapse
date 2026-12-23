# Draw the hair comparison with Unreal Engine 5.9, the shipped reference.
#   node hair-unreal.mjs <Unreal folder> <folder of hair-scene.mjs>
# starts the editor with this script. Writes <name>-<shot>-<i>.f32 for every number in the options:
# linear scene colour before the tone curve, top row first. No Unreal code or content is copied.
import array, json, math, os, struct, time
import unreal

folder, options = os.environ['REFERENCE_SCENE'], json.loads(os.environ['REFERENCE_OPTIONS'])
data = json.load(open(os.path.join(folder, 'scene.json')))
place = lambda v: unreal.Vector(-100 * v[2], 100 * v[0], 100 * v[1])  # Metres, +Y up, to Unreal's axes.
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level('/Game/Hair')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for thing in actors.get_all_level_actors():
    actors.destroy_actor(thing)


def load(file, kind):
    name = 'Import/' + file.replace('.', '_')
    task = unreal.AssetImportTask()
    for key, value in (('filename', os.path.join(folder, file)), ('destination_path', '/Game/' + name),
                       ('automated', True), ('replace_existing', True)):
        task.set_editor_property(key, value)
    tools.import_asset_tasks([task])
    found = [unreal.load_asset(p) for p in unreal.EditorAssetLibrary.list_assets('/Game/' + name)]
    return next(a for a in found if isinstance(a, kind))


# An even white sky, as a Radiance picture.
with open(os.path.join(folder, 'white.hdr'), 'wb') as file:
    file.write(b'#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 64 +X 128\n' + struct.pack('4B', 128, 128, 128, 129) * (64 * 128))
white = load('white.hdr', unreal.TextureCube)
made = {}


def material(strands, colour, roughness, scatter):
    key = (strands, *colour, roughness, scatter)
    if key in made:
        return made[key]
    m = tools.create_asset(f'M_{len(made)}', '/Game', unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_HAIR)
    m.set_editor_property('tangent_space_normal', False)
    node = lambda kind, x, y: edit.create_material_expression(m, getattr(unreal, 'MaterialExpression' + kind), x, y)

    def number(value, slot, y):
        n = node('Constant', -300, y)
        n.set_editor_property('r', value)
        edit.connect_material_property(n, '', getattr(unreal.MaterialProperty, slot))

    paint = node('Constant3Vector', -300, 0)
    paint.set_editor_property('constant', unreal.LinearColor(*colour, 1))
    edit.connect_material_property(paint, '', unreal.MaterialProperty.MP_BASE_COLOR)
    # The direction of the strand, from root to tip. That way its two highlights lie on the sides that they have in Cycles.
    way = node('Custom', -300, 500)
    way.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    way.set_editor_property('code', 'return normalize(float3(P.y, -P.x, 0));' if strands == 'around' else 'return float3(0, 0, -1);')
    pin = unreal.CustomInput()
    pin.set_editor_property('input_name', 'P')
    way.set_editor_property('inputs', [pin])
    edit.connect_material_expressions(node('WorldPosition', -600, 500), '', way, 'P')
    edit.connect_material_property(way, '', unreal.MaterialProperty.MP_NORMAL)
    number(scatter, 'MP_METALLIC', 100)  # Has the name Scatter for hair.
    number(.5, 'MP_SPECULAR', 200)
    number(roughness, 'MP_ROUGHNESS', 300)
    number(1, 'MP_CUSTOM_DATA0', 400)  # Backlit.
    edit.recompile_material(m)
    made[key] = m
    return m


tresses = {}
for name in ('along', 'around'):
    thing = actors.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0, 0, 0))
    thing.set_actor_rotation(unreal.Rotator(0, 0, 90), False)  # The import turns +Z to +Y. The camera looks along +X.
    thing.static_mesh_component.set_static_mesh(load(f'{name}.glb', unreal.StaticMesh))
    tresses[name] = thing
# As wide a highlight as the truth: Unreal squares its roughness, Chiang's model fits a curve.
width = lambda r: math.sqrt(.726 * r + .812 * r * r + 3.7 * r ** 20)
shots = [(shot, i, material(shot['strands'], shot['colour'], width(shot['roughness']), scatter))
         for shot in data['shots'] for i, scatter in enumerate(options['scatters'])]

sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 0))
lamp = sun.light_component
lamp.set_mobility(unreal.ComponentMobility.MOVABLE)
for name in ('light_source_angle', 'light_source_soft_angle'):
    lamp.set_editor_property(name, 0)
lamp.set_editor_property('atmosphere_sun_light', False)
lamp.set_editor_property('dynamic_shadow_distance_movable_light', 70)
lamp.set_editor_property('dynamic_shadow_cascades', 1)
lamp.set_editor_property('shadow_bias', 2)  # Without it rings lie over the tress.
unreal.SystemLibrary.execute_console_command(world, 'r.Shadow.MaxCSMResolution 4096')

sky = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 0)).light_component
sky.set_mobility(unreal.ComponentMobility.MOVABLE)
sky.set_editor_property('source_type', unreal.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
sky.set_editor_property('cubemap', white)
sky.set_editor_property('lower_hemisphere_is_black', False)

width, height = data['width'], data['height']
target = unreal.RenderingLibrary.create_render_target2d(world, width, height, unreal.TextureRenderTargetFormat.RTF_RGBA32F)
eye = actors.spawn_actor_from_class(unreal.SceneCapture2D, unreal.Vector(0, 0, 0))
view = eye.capture_component2d
view.set_editor_property('texture_target', target)
view.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_SCENE_COLOR_HDR)
for name in ('capture_every_frame', 'capture_on_movement'):
    view.set_editor_property(name, False)
view.set_editor_property('always_persist_rendering_state', True)
view.set_editor_property('override_custom_near_clipping_plane', True)
view.set_editor_property('custom_near_clipping_plane', 1)
settings = view.get_editor_property('post_process_settings')
for name, value in (('auto_exposure_method', unreal.AutoExposureMethod.AEM_MANUAL), ('auto_exposure_bias', 0),
                    ('auto_exposure_apply_physical_camera_exposure', False)):
    settings.set_editor_property('override_' + name, True)
    settings.set_editor_property(name, value)
view.set_editor_property('post_process_settings', settings)
eye.set_actor_location(place(data['eye']), False, False)
eye.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(data['eye']), place(data['target'])), False)
view.set_editor_property('fov_angle', math.degrees(2 * math.atan(math.tan(data['fov'] / 2) * width / height)))

# Shaders compile in the background, and until then a surface is grey. So show every material once, wait, and
# only then average the last frames of every picture.
waited, total, ready = [0], [], [0]
seen, first = set(), []
for shot, i, paint in shots:
    if paint.get_name() not in seen:
        seen.add(paint.get_name())
        first.append((shot, paint))
SETTLE, AVERAGE = 40, 8


def warm():
    if first:
        shot, paint = first[0]
        for name, thing in tresses.items():
            thing.static_mesh_component.set_visibility(name == shot['strands'])
        tresses[shot['strands']].static_mesh_component.set_material(0, paint)
        unreal.AutomationLibrary.finish_loading_before_screenshot()
        view.capture_scene()
        first.pop(0)
        ready[0] = time.time() + 45
        return True
    view.capture_scene()
    return time.time() < ready[0]


def tick(_):
    if warm():
        return
    shot, i, paint = shots[0]
    if waited[0] == 0:
        for name, thing in tresses.items():
            thing.set_is_temporarily_hidden_in_editor(name != shot['strands'])
            thing.static_mesh_component.set_visibility(name == shot['strands'])
        tresses[shot['strands']].static_mesh_component.set_material(0, paint)
        lamp.set_editor_property('intensity', shot['irradiance'])
        sky.set_editor_property('intensity', shot['even'])
        sky.recapture_sky()
        sun.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(shot['sun']), unreal.Vector(0, 0, 0)), False)
        unreal.AutomationLibrary.finish_loading_before_screenshot()
        total.clear()
    waited[0] += 1
    view.capture_scene()
    if waited[0] < SETTLE:
        return
    pixels = unreal.RenderingLibrary.read_render_target_raw(world, target, False)
    flat = [c for p in pixels for c in (p.r, p.g, p.b)]
    total[:] = [a + b for a, b in zip(total, flat)] if total else flat
    if waited[0] < SETTLE + AVERAGE:
        return
    out = array.array('f', (v / (AVERAGE + 1) for v in total))
    with open(os.path.join(folder, f"{os.environ['REFERENCE_NAME']}-{shot['name']}-{i}.f32"), 'wb') as file:
        out.tofile(file)
    unreal.log(f"HAIR wrote {shot['name']} {i}, largest {max(out):.3f}")
    waited[0] = 0
    shots.pop(0)
    if not shots:
        unreal.unregister_slate_post_tick_callback(handle)
        unreal.SystemLibrary.quit_editor()


handle = unreal.register_slate_post_tick_callback(tick)
