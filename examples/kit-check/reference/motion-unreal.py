# Draw the motion comparison with Unreal Engine 5.9, the shipped reference.
#   node motion-unreal.mjs <Unreal folder> <folder of motion-scene.mjs>
# starts the editor with this script. Writes <name>/<move>-<frame>.exr as a player sees the frame and
# <name>/<move>-<frame>-<0..3>.exr of the same pose held until it settles, in linear light without the tone
# curve. No Unreal code or content is copied.
import json, math, os, time
import unreal

folder, name, options = os.environ['REFERENCE_SCENE'], os.environ['REFERENCE_NAME'], json.loads(os.environ['REFERENCE_OPTIONS'])
data = json.load(open(os.path.join(folder, 'scene.json')))
out = os.path.join(folder, name + '-raw')
os.makedirs(out, exist_ok=True)
place = lambda v: unreal.Vector(-100 * v[2], 100 * v[0], 100 * v[1])  # Metres, +Y up, to Unreal's axes.
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level('/Game/Motion')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for thing in actors.get_all_level_actors():
    actors.destroy_actor(thing)


def load(file, kind):
    path = 'Import/' + file.replace('.', '_').replace('-', '_')
    task = unreal.AssetImportTask()
    for key, value in (('filename', os.path.join(folder, file)), ('destination_path', '/Game/' + path),
                       ('automated', True), ('replace_existing', True)):
        task.set_editor_property(key, value)
    tools.import_asset_tasks([task])
    found = [unreal.load_asset(p) for p in unreal.EditorAssetLibrary.list_assets('/Game/' + path)]
    return next(a for a in found if isinstance(a, kind))


def texture(file, slot):
    t = load(file, unreal.Texture2D)
    if slot == 'normal':
        t.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_NORMALMAP)
        t.set_editor_property('flip_green_channel', True)  # glTF's green points up, Unreal's down.
    if slot == 'orm':
        t.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_MASKS)
    t.set_editor_property('srgb', slot == 'colour')
    t.set_editor_property('never_stream', True)  # A capture may ask for the small versions only.
    return t


KIND = {'normal': 'SAMPLERTYPE_NORMAL', 'orm': 'SAMPLERTYPE_MASKS', 'colour': 'SAMPLERTYPE_COLOR'}


def material(part, about, white):
    m = tools.create_asset(f"M_{part}{'_white' if white else ''}", '/Game', unreal.Material, unreal.MaterialFactoryNew())
    node = lambda kind, x, y: edit.create_material_expression(m, getattr(unreal, 'MaterialExpression' + kind), x, y)
    into = lambda n, pin, slot: edit.connect_material_property(n, pin, getattr(unreal.MaterialProperty, slot))

    def number(value, slot, y):
        n = node('Constant', -300, y)
        n.set_editor_property('r', value)
        into(n, '', slot)

    def paint(value, slot, y):
        n = node('Constant3Vector', -300, y)
        n.set_editor_property('constant', unreal.LinearColor(*value[:3], 1))
        into(n, '', slot)

    m.set_editor_property('two_sided', about['twoSided'])
    maps = {}
    for i, (slot, file) in enumerate(about['maps'].items()):
        maps[slot] = node('TextureSample', -600, 300 * i)
        maps[slot].set_editor_property('texture', textures[file])
        maps[slot].set_editor_property('sampler_type', getattr(unreal.MaterialSamplerType, KIND[slot]))
    if about['alpha'] == 'MASK':
        m.set_editor_property('blend_mode', unreal.BlendMode.BLEND_MASKED)
        m.set_editor_property('opacity_mask_clip_value', about['cutoff'])
        if options.get('dither'):  # What Unreal's own hair cards do.
            code = node('MaterialFunctionCall', -300, 700)
            code.set_editor_property('material_function', unreal.load_asset('/Engine/Functions/Engine_MaterialFunctions02/Utility/DitherTemporalAA'))
            edit.connect_material_expressions(maps['colour'], 'A', code, 'Alpha Threshold')
            into(code, '', 'MP_OPACITY_MASK')
            m.set_editor_property('opacity_mask_clip_value', .3333)
        else:
            into(maps['colour'], 'A', 'MP_OPACITY_MASK')
    if about['alpha'] == 'BLEND':
        m.set_editor_property('blend_mode', unreal.BlendMode.BLEND_TRANSLUCENT)
        m.set_editor_property('translucency_lighting_mode', unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
        into(maps['colour'], 'A', 'MP_OPACITY')
    if white:
        m.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
        paint([1, 1, 1] if part == 'hair' else [0, 0, 0], 'MP_EMISSIVE_COLOR', 0)
        edit.recompile_material(m)
        return m
    if 'colour' in maps:
        into(maps['colour'], 'RGB', 'MP_BASE_COLOR')
    else:
        paint(about['base'], 'MP_BASE_COLOR', 0)
    if part == 'hair':
        m.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_HAIR)
        paint([0, -1, 0], 'MP_NORMAL', 500)  # The strands run along the texture's v.
        number(.5, 'MP_METALLIC', 100)  # Has the name Scatter for hair.
        number(data['hair']['along'], 'MP_ROUGHNESS', 300)
    else:
        if 'normal' in maps:
            into(maps['normal'], 'RGB', 'MP_NORMAL')
        if 'orm' in maps:
            into(maps['orm'], 'G', 'MP_ROUGHNESS')
            into(maps['orm'], 'R', 'MP_AMBIENT_OCCLUSION')
        else:
            number(about['roughness'], 'MP_ROUGHNESS', 300)
    if part in ('face', 'limb'):
        base = [.55, .36, .28]  # The mean of the picture, for the profile alone.
        path = [.6 * 1000 * d * (1.85 - a + 7 * abs(a - .8) ** 3) for a, d in zip(base, data['distance'])]  # See skin-unreal.py.
        profile = tools.create_asset(part + 'Profile', '/Game', unreal.SubsurfaceProfile, unreal.SubsurfaceProfileFactory())
        settings = profile.get_editor_property('settings')
        for key, value in (('surface_albedo', unreal.LinearColor(*base, 1)), ('mean_free_path_distance', max(path)),
                           ('mean_free_path_color', unreal.LinearColor(*(p / max(path) for p in path), 1)),
                           ('world_unit_scale', .01), ('enable_burley', True), ('enable_mean_free_path', True)):
            settings.set_editor_property(key, value)
        profile.set_editor_property('settings', settings)
        m.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_SUBSURFACE_PROFILE)
        m.set_editor_property('subsurface_profile', profile)
        number(1, 'MP_OPACITY', 600)
    edit.recompile_material(m)
    return m


textures = {file: texture(file, slot) for about in data['materials'].values() for slot, file in about['maps'].items()}
parts = {}
for part, about in data['materials'].items():
    mesh = load(part + '.glb', unreal.StaticMesh)
    nanite = mesh.get_editor_property('nanite_settings')
    nanite.set_editor_property('enabled', False)  # A character is a skinned mesh, which a new project draws without it.
    mesh.set_editor_property('nanite_settings', nanite)
    actor = actors.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0, 0, 0))
    actor.static_mesh_component.set_mobility(unreal.ComponentMobility.MOVABLE)
    actor.static_mesh_component.set_static_mesh(mesh)
    parts[part] = (actor, material(part, about, False), material(part, about, True))
    unreal.log(f'MOTION {part} {mesh.get_bounds().box_extent}')

sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 0))
lamp = sun.light_component
lamp.set_mobility(unreal.ComponentMobility.MOVABLE)
strong = max(data['sunlight'])
lamp.set_editor_property('intensity', strong)
lamp.set_light_color(unreal.LinearColor(*(c / strong for c in data['sunlight']), 1), True)
lamp.set_editor_property('atmosphere_sun_light', False)
lamp.set_editor_property('transmission', True)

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
target = unreal.RenderingLibrary.create_render_target2d(world, width, height, unreal.TextureRenderTargetFormat.RTF_RGBA16F)
eye = actors.spawn_actor_from_class(unreal.SceneCapture2D, unreal.Vector(0, 0, 0))
view = eye.capture_component2d
view.set_editor_property('texture_target', target)
# The picture after the temporal resolve, linear and without the tone curve.
view.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_FINAL_COLOR_HDR)
flags = []
for flag, on in (('TemporalAA', True), ('AntiAliasing', True), ('MotionBlur', False), ('Bloom', False), ('LensFlares', False),
                 ('Vignette', False), ('Grain', False), ('EyeAdaptation', False), ('LocalExposure', False)):
    entry = unreal.EngineShowFlagsSetting()
    entry.set_editor_property('show_flag_name', flag)
    entry.set_editor_property('enabled', on)
    flags.append(entry)
view.set_editor_property('show_flag_settings', flags)
for key in ('capture_every_frame', 'capture_on_movement'):
    view.set_editor_property(key, False)
view.set_editor_property('always_persist_rendering_state', True)
view.set_editor_property('override_custom_near_clipping_plane', True)
view.set_editor_property('custom_near_clipping_plane', 5)
view.set_editor_property('fov_angle', math.degrees(2 * math.atan(math.tan(data['fov'] / 2) * width / height)))
settings = view.get_editor_property('post_process_settings')
for key, value in (('auto_exposure_method', unreal.AutoExposureMethod.AEM_MANUAL), ('auto_exposure_bias', 0),
                   ('auto_exposure_apply_physical_camera_exposure', False), ('bloom_intensity', 0), ('vignette_intensity', 0)):
    settings.set_editor_property('override_' + key, True)
    settings.set_editor_property(key, value)
view.set_editor_property('post_process_settings', settings)

SETTLE, STILLS, FIRST, WARM = 40, 4, 19, 120


def pose(f, white, cut):
    for actor, *_ in parts.values():
        actor.set_actor_rotation(unreal.Rotator(0, 0, 90 - math.degrees(f['yaw'])), cut)  # The import turns +Z to +Y.
    lamp.set_visibility(not white)
    sun.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(f['sun']), unreal.Vector(0, 0, 0)), False)
    eye.set_actor_location(place(f['eye']), False, False)
    eye.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(place(f['eye']), unreal.Vector(0, 0, 0)), False)
    if cut:
        view.set_editor_property('camera_cut_this_frame', True)
    view.capture_scene()


def write(file):
    unreal.RenderingLibrary.export_render_target(world, target, out, file + '.exr')


def wear(white):
    for actor, plain, unlit in parts.values():
        component = actor.static_mesh_component
        for i in range(component.get_num_materials()):
            component.set_material(i, unlit if white else plain)
    unreal.AutomationLibrary.finish_loading_before_screenshot()


def film():
    """One frame of the editor for every step."""
    runs = [(m['name'], m['frames'], False) for m in data['moves']]
    runs.append(('cover', data['moves'][-1]['frames'], True))
    for white in (False, True):
        wear(white)
        until = time.time() + WARM / (3 if white else 1)
        while time.time() < until:  # Shaders compile in the background, and until then a surface is grey.
            pose(runs[0][1][0], white, False)
            yield
    for move, frames, white in runs:
        wear(white)
        wanted = [i for i in range(len(frames)) if (i in (0, 54, 90, 119) if white else i >= FIRST)]
        begun = time.time()
        for k in range(SETTLE):
            pose(frames[0], white, k == 0)
            yield
        for i, f in enumerate(frames):
            pose(f, white, False)
            if i in wanted:
                write(f'{move}-{i:03}')
            yield
        for i in wanted:
            for k in range(SETTLE):
                pose(frames[i], white, k == 0)
                yield
            for k in range(STILLS):
                write(f'{move}-{i:03}-{k}')
                pose(frames[i], white, False)
                yield
        unreal.log(f'MOTION {move} took {time.time() - begun:.0f} s')


def cost():
    """The close view of kit-check --motion-cost. Unreal writes what each of its passes takes into its log."""
    wear(False)
    until, k = time.time() + WARM, 0
    f = dict(data['moves'][0]['frames'][0])

    def draw():
        a = .1 * math.sin(.05 * k)
        f['eye'] = [.36 * math.sin(a), 0, .36 * math.cos(a)]
        pose(f, False, False)

    while time.time() < until:
        draw()
        k += 1
        yield
    write('cost')
    for _ in range(12):
        for _ in range(60):  # Several pictures a step, so that the graphics card does not slow down.
            for _ in range(4):
                draw()
                k += 1
            yield
        unreal.SystemLibrary.execute_console_command(world, 'ProfileGPU')
        for _ in range(4):
            draw()
            k += 1
        yield


steps = cost() if options.get('cost') else film()


def tick(_):
    try:
        next(steps)
        return
    except StopIteration:
        open(os.path.join(folder, f'{name}-done.f32'), 'wb').close()
    except Exception as error:
        unreal.log_error(f'MOTION stopped: {error}')
    unreal.unregister_slate_post_tick_callback(handle)
    unreal.SystemLibrary.quit_editor()


handle = unreal.register_slate_post_tick_callback(tick)
