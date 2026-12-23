# Draw the skin comparison with Unreal Engine 5.9, the shipped reference.
#   node skin-unreal.mjs <Unreal folder> <folder of skin-scene.mjs>
# starts the editor with this script. Writes unreal-<shot>.f32: linear scene colour before the tone
# curve, top row first. No Unreal code or content is copied.
import array, json, math, os
import unreal

folder = os.environ['REFERENCE_SCENE']
data = json.load(open(os.path.join(folder, 'scene.json')))
place = lambda v: unreal.Vector(-100 * v[2], 100 * v[0], 100 * v[1])  # Metres, +Y up, to Unreal's axes.
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level('/Game/Skin')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
# A new level can start with a sky, a sun and a landscape.
for thing in actors.get_all_level_actors():
    actors.destroy_actor(thing)

meshes = {}


def mesh(name):
    if name not in meshes:
        task = unreal.AssetImportTask()
        for key, value in (('filename', os.path.join(folder, name + '.glb')), ('destination_path', '/Game/' + name),
                           ('automated', True), ('replace_existing', True)):
            task.set_editor_property(key, value)
        tools.import_asset_tasks([task])
        found = [unreal.load_asset(p) for p in unreal.EditorAssetLibrary.list_assets('/Game/' + name)]
        meshes[name] = next(a for a in found if isinstance(a, unreal.StaticMesh))
        box = meshes[name].get_bounds()
        unreal.log(f'SKIN {name} at {box.origin} reaches {box.box_extent}')
    return meshes[name]


def skin(t, name):
    material = tools.create_asset(name, '/Game', unreal.Material, unreal.MaterialFactoryNew())
    colour = edit.create_material_expression(material, unreal.MaterialExpressionConstant3Vector, -400, 0)
    colour.set_editor_property('constant', unreal.LinearColor(*t['base'], 1))
    edit.connect_material_property(colour, '', unreal.MaterialProperty.MP_BASE_COLOR)
    for i, (value, slot) in enumerate(((0, 'MP_SPECULAR'), (1, 'MP_ROUGHNESS'), (1, 'MP_OPACITY'))):
        scalar = edit.create_material_expression(material, unreal.MaterialExpressionConstant, -400, 200 + 100 * i)
        scalar.set_editor_property('r', value)
        edit.connect_material_property(scalar, '', getattr(unreal.MaterialProperty, slot))
    if 'distance' in t:
        # Unreal starts from the same glow (Christensen and Burley 2015) but takes a mean free path,
        # which its shader divides by .6 and by a factor of the colour. At a unit scale of .01 it
        # counts in millimetres.
        path = [.6 * 1000 * d * (1.85 - a + 7 * abs(a - .8) ** 3) for a, d in zip(t['base'], t['distance'])]
        profile = tools.create_asset(name + '_Profile', '/Game', unreal.SubsurfaceProfile, unreal.SubsurfaceProfileFactory())
        settings = profile.get_editor_property('settings')
        for key, value in (('surface_albedo', unreal.LinearColor(*t['base'], 1)), ('mean_free_path_distance', max(path)),
                           ('mean_free_path_color', unreal.LinearColor(*(p / max(path) for p in path), 1)),
                           ('world_unit_scale', .01), ('enable_burley', True), ('enable_mean_free_path', True)):
            settings.set_editor_property(key, value)
        profile.set_editor_property('settings', settings)
        unreal.log(f'SKIN {name} {settings.export_text()}')
        material.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_SUBSURFACE_PROFILE)
        material.set_editor_property('subsurface_profile', profile)
    edit.recompile_material(material)
    return material


skins, things = {}, {}
for shot in data['shots']:
    things[shot['name']] = []
    for t in shot['things']:
        key = json.dumps([t['base'], t.get('distance')])
        if key not in skins:
            skins[key] = skin(t, f'M_{len(skins)}')
        actor = actors.spawn_actor_from_class(unreal.StaticMeshActor, place(t['at']))
        actor.set_actor_rotation(unreal.Rotator(0, 0, 90), False)  # The import turns +Z to +Y. The camera looks along +X.
        component = actor.static_mesh_component
        component.set_static_mesh(mesh(t['mesh']))
        for i in range(component.get_num_materials()):
            component.set_material(i, skins[key])
        component.set_editor_property('cast_shadow', bool(shot['shadows']))
        things[shot['name']].append(component)

sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 0))
lamp = sun.light_component
lamp.set_mobility(unreal.ComponentMobility.MOVABLE)
for name in ('light_source_angle', 'light_source_soft_angle'):
    lamp.set_editor_property(name, 0)
lamp.set_editor_property('atmosphere_sun_light', False)
lamp.set_editor_property('transmission', True)
# With Unreal's virtual shadow maps, the default of a new project, skin lets no light through and the
# head has spots of shadow. Its older shadow maps, fitted closely to the scene, come nearer to the
# truth in every shot.
lamp.set_editor_property('dynamic_shadow_distance_movable_light', 150)
lamp.set_editor_property('dynamic_shadow_cascades', 1)
unreal.SystemLibrary.execute_console_command(world, 'r.Shadow.MaxCSMResolution 4096')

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

# Shaders compile in the background. Wait for them, then average the last frames, since Unreal picks
# its samples at random.
shots, waited, total = list(data['shots']), [0], []
SETTLE, AVERAGE = 80, 16


def tick(_):
    shot = shots[0]
    if waited[0] == 0:
        for name, parts in things.items():
            for part in parts:
                part.set_visibility(name == shot['name'])
        lamp.set_editor_property('intensity', shot['irradiance'])
        lamp.set_editor_property('cast_shadows', bool(shot['shadows']))
        sun.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(shot['sun']), unreal.Vector(0, 0, 0)), False)
        eye.set_actor_location(place(shot['eye']), False, False)
        eye.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(shot['eye']), place(shot['target'])), False)
        view.set_editor_property('fov_angle', math.degrees(2 * math.atan(math.tan(shot['fov'] / 2) * width / height)))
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
    with open(os.path.join(folder, f"{os.environ['REFERENCE_NAME']}-{shot['name']}.f32"), 'wb') as file:
        out.tofile(file)
    unreal.log(f"SKIN wrote {shot['name']}, largest {max(out):.3f}")
    waited[0] = 0
    shots.pop(0)
    if not shots:
        unreal.unregister_slate_post_tick_callback(handle)
        unreal.SystemLibrary.quit_editor()


handle = unreal.register_slate_post_tick_callback(tick)
