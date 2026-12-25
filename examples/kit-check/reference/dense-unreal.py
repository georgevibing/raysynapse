# Draw and time the stone town of dense-scene.mjs with Unreal Engine 5.9, the shipped reference.
#   node dense-unreal.mjs <Unreal folder> <folder of dense-scene.mjs> [unreal | unreal-full | unreal-lods | unreal-lods-full | unreal-every][-film]
# starts the editor with this script. Every mesh keeps the detail that the option asks for: Nanite, or detail
# levels that Unreal makes and switches itself. No Unreal code or content is copied.
import array, json, math, os, time
import unreal

folder, name, options = os.environ['REFERENCE_SCENE'], os.environ['REFERENCE_NAME'], json.loads(os.environ['REFERENCE_OPTIONS'])
data = json.load(open(os.path.join(folder, 'scene.json')))
place = lambda v: unreal.Vector(-100 * v[2], 100 * v[0], 100 * v[1])  # Metres, +Y up, to Unreal's axes.
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
meshes = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level('/Game/Dense')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for thing in actors.get_all_level_actors():
    actors.destroy_actor(thing)


def load(file, kind):
    path = '/Game/Import/' + file.replace('.', '_')
    task = unreal.AssetImportTask()
    for key, value in (('filename', os.path.join(folder, file)), ('destination_path', path), ('automated', True), ('replace_existing', True)):
        task.set_editor_property(key, value)
    tools.import_asset_tasks([task])
    found = [unreal.load_asset(p) for p in unreal.EditorAssetLibrary.list_assets(path)]
    return next(a for a in found if isinstance(a, kind))


def material(part, about):
    m = tools.create_asset('M_' + part, '/Game', unreal.Material, unreal.MaterialFactoryNew())
    colour = edit.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -300, 0)
    colour.set_editor_property('constant', unreal.LinearColor(*about['base'], 1))
    edit.connect_material_property(colour, '', unreal.MaterialProperty.MP_BASE_COLOR)
    rough = edit.create_material_expression(m, unreal.MaterialExpressionConstant, -300, 300)
    rough.set_editor_property('r', about['roughness'])
    edit.connect_material_property(rough, '', unreal.MaterialProperty.MP_ROUGHNESS)
    edit.recompile_material(m)
    return m


parts = {}
for part, about in data['materials'].items():
    begun = time.time()
    mesh = load(part + '.glb', unreal.StaticMesh)
    nanite = mesh.get_editor_property('nanite_settings')
    nanite.set_editor_property('enabled', options['nanite'])
    if options['every']:  # What draws once Nanite is off.
        nanite.set_editor_property('fallback_target', unreal.NaniteFallbackTarget.PERCENT_TRIANGLES)
        nanite.set_editor_property('fallback_percent_triangles', 1.0)
        nanite.set_editor_property('fallback_relative_error', 0.0)
    meshes.set_nanite_settings(mesh, nanite, True)
    if not options['nanite'] and not options['full']:
        steps = [unreal.StaticMeshReductionSettings(.5 ** i, 1) for i in range(7)]
        meshes.set_lods(mesh, unreal.StaticMeshReductionOptions(True, steps))
    mesh.set_material(0, material(part, about))
    parts[part] = mesh
    unreal.log(f'DENSE {part}: {meshes.get_number_verts(mesh, 0)} vertices and {mesh.get_num_triangles(0)} triangles without Nanite, {meshes.get_lod_count(mesh)} levels, {time.time() - begun:.1f} s')
begun = time.time()
for p in data['placed']:
    actor = actors.spawn_actor_from_object(parts[p['mesh']], place(p['at']), unreal.Rotator(0, 0, 90 - math.degrees(p['yaw'])))
    actor.set_actor_scale3d(unreal.Vector(p['scale'], p['scale'], p['scale']))
unreal.log(f"DENSE {len(data['placed'])} objects in {time.time() - begun:.0f} s")

sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 0))
lamp = sun.light_component
lamp.set_mobility(unreal.ComponentMobility.MOVABLE)
strong = max(data['sunlight']) or 1
lamp.set_editor_property('intensity', strong if any(data['sunlight']) else 0)
lamp.set_light_color(unreal.LinearColor(*(c / strong for c in data['sunlight']), 1), True)
lamp.set_editor_property('atmosphere_sun_light', False)
lamp.set_editor_property('dynamic_shadow_distance_movable_light', 8000)  # 80 m, as in ours. Virtual shadow maps ignore it.
lamp.set_editor_property('dynamic_shadow_cascades', 4)
sun.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(data['sun']), unreal.Vector(0, 0, 0)), False)
for x, y, z, r, g, b, far in data.get('lamps', ()):  # The same fall-off as ours: candela over the distance squared, and Unreal's window at the range.
    bulb = actors.spawn_actor_from_class(unreal.PointLight, place((x, y, z))).light_component
    bulb.set_mobility(unreal.ComponentMobility.MOVABLE)
    bulb.set_editor_property('intensity_units', unreal.LightUnits.CANDELAS)
    bulb.set_editor_property('intensity', max(r, g, b))
    bulb.set_light_color(unreal.LinearColor(r / max(r, g, b), g / max(r, g, b), b / max(r, g, b), 1), True)
    bulb.set_editor_property('attenuation_radius', 100 * far)
    bulb.set_editor_property('source_radius', 1)
# An even sky of one colour, as in ours.
with open(os.path.join(folder, 'even.hdr'), 'wb') as file:
    most = max(data['sky'])
    file.write(b'#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 64 +X 128\n' + bytes([*(round(128 * c / most) for c in data['sky']), 129]) * (64 * 128))
sky = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 0)).light_component
sky.set_mobility(unreal.ComponentMobility.MOVABLE)
sky.set_editor_property('source_type', unreal.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
sky.set_editor_property('cubemap', load('even.hdr', unreal.TextureCube))
sky.set_editor_property('lower_hemisphere_is_black', False)
sky.set_editor_property('intensity', most)
sky.recapture_sky()

width, height = data['width'], data['height']
target = unreal.RenderingLibrary.create_render_target2d(world, width, height, unreal.TextureRenderTargetFormat.RTF_RGBA8_SRGB)
light = unreal.RenderingLibrary.create_render_target2d(world, width, height, unreal.TextureRenderTargetFormat.RTF_RGBA32F)
eye = actors.spawn_actor_from_class(unreal.SceneCapture2D, unreal.Vector(0, 0, 0))
view = eye.capture_component2d
view.set_editor_property('texture_target', target)
view.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
flags = []
for flag, on in (('TemporalAA', True), ('AntiAliasing', True), ('MotionBlur', False), ('Bloom', False), ('LensFlares', False), ('Vignette', False),
                 ('Grain', False), ('EyeAdaptation', False), ('LocalExposure', False), ('AmbientOcclusion', False), ('Fog', False), ('Atmosphere', False)):
    entry = unreal.EngineShowFlagsSetting()
    entry.set_editor_property('show_flag_name', flag)
    entry.set_editor_property('enabled', on)
    flags.append(entry)
view.set_editor_property('show_flag_settings', flags)
for key in ('capture_every_frame', 'capture_on_movement'):
    view.set_editor_property(key, False)
view.set_editor_property('always_persist_rendering_state', True)
view.set_editor_property('use_ray_tracing_if_enabled', options['rays'])  # A capture ignores the project's setting without it.
view.set_editor_property('override_custom_near_clipping_plane', True)
view.set_editor_property('custom_near_clipping_plane', 100 * data['near'])
view.set_editor_property('fov_angle', math.degrees(2 * math.atan(math.tan(data['fov'] / 2) * width / height)))
settings = view.get_editor_property('post_process_settings')
for key, value in (('auto_exposure_method', unreal.AutoExposureMethod.AEM_MANUAL), ('auto_exposure_bias', -1.6),  # dense-compare.mjs brings the light of both to one brightness.
                   ('auto_exposure_apply_physical_camera_exposure', False), ('bloom_intensity', 0), ('vignette_intensity', 0)):
    settings.set_editor_property('override_' + key, True)
    settings.set_editor_property(key, value)
view.set_editor_property('post_process_settings', settings)


def pose(f):
    eye.set_actor_location(place(f['eye']), False, False)
    eye.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(f['eye']), place(f['look'])), False)
    view.capture_scene()


def still(file):
    """The picture, and the light in it after the temporal resolve and before the tone curve."""
    unreal.RenderingLibrary.export_render_target(world, target, folder, file + '.png')
    view.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_FINAL_COLOR_HDR)
    view.set_editor_property('texture_target', light)
    view.capture_scene()
    pixels = unreal.RenderingLibrary.read_render_target_raw(world, light, False)
    with open(os.path.join(folder, file + '.f32'), 'wb') as out:
        array.array('f', (c for p in pixels for c in (p.r, p.g, p.b))).tofile(out)
    view.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
    view.set_editor_property('texture_target', target)


def warm():
    """Shaders compile and Nanite streams its clusters in the background. Two runs must then differ by their detail only.
    Jitter and noise follow the number of the frame, so every run ends this at a multiple of 1024."""
    if options['every']:
        unreal.SystemLibrary.execute_console_command(world, 'r.Nanite 0')
    drawn, until = 0, time.time() + 90
    while time.time() < until or drawn % 1024:
        pose(data['shots']['street'][0])
        drawn += 1
        yield
    unreal.AutomationLibrary.finish_loading_before_screenshot()


def film():
    """The first 60 frames of each shot as they play, one a step, in light after the temporal resolve."""
    yield from warm()
    whole = unreal.RenderingLibrary.create_render_target2d(world, width, height, unreal.TextureRenderTargetFormat.RTF_RGBA16F)
    view.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_FINAL_COLOR_HDR)
    view.set_editor_property('texture_target', whole)
    for shot, frames in data['shots'].items():
        for hold in range(256):
            view.set_editor_property('camera_cut_this_frame', hold == 0)
            pose(frames[0])
            yield
        for i, f in enumerate(frames[:60]):
            if i:
                pose(f)
            unreal.RenderingLibrary.export_render_target(world, whole, folder, f'{name}-{shot}-{i}.exr')
            yield


def run():
    """Each shot plays from its start to six places on its way, several pictures a step to keep the card fast."""
    yield from warm()
    for shot, frames in data['shots'].items():
        for hold in range(60):
            view.set_editor_property('camera_cut_this_frame', hold == 0)
            pose(frames[0])
            yield
        for i, f in enumerate(frames):
            for back in range(3, 0, -1):  # Finer steps than ours, so that four pictures a step still move on.
                pose(frames[max(0, i - back)])
            if i % 20 == 10:
                unreal.log(f'DENSE sample {shot} {i}')
                unreal.SystemLibrary.execute_console_command(world, 'ProfileGPU')
            pose(f)
            yield
            if i in (0, len(frames) // 2, len(frames) - 1):
                for _ in range(20):
                    pose(f)
                    yield
                still(f'{name}-{shot}-{i}')
        yield


steps = film() if options['film'] else run()


def tick(_):
    try:
        next(steps)
        return
    except StopIteration:
        open(os.path.join(folder, f'{name}-done.f32'), 'wb').close()
    except Exception as error:
        unreal.log_error(f'DENSE stopped: {error}')
    unreal.unregister_slate_post_tick_callback(handle)
    unreal.SystemLibrary.quit_editor()


handle = unreal.register_slate_post_tick_callback(tick)
