# Draw the eye comparison with Unreal Engine 5.9, the shipped reference.
#   node eye-unreal.mjs <Unreal folder> <folder of eye-scene.mjs>
# starts the editor with this script. Writes <name>-<shot>-<i>.f32 for every number in the options:
# linear scene colour before the tone curve, top row first. No Unreal code or content is copied.
import array, json, math, os, struct
import unreal

folder, options = os.environ['REFERENCE_SCENE'], json.loads(os.environ['REFERENCE_OPTIONS'])
data = json.load(open(os.path.join(folder, 'scene.json')))
place = lambda v: unreal.Vector(-100 * v[2], 100 * v[0], 100 * v[1])  # Metres, +Y up, to Unreal's axes.
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level('/Game/Eye')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
# A new level can start with a sky, a sun and a landscape.
for thing in actors.get_all_level_actors():
    actors.destroy_actor(thing)


def load(file, kind):
    name = 'Import/' + file.replace('.', '_')  # The level has the name Eye already.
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
picture, white = load('eye.png', unreal.Texture2D), load('white.hdr', unreal.TextureCube)
picture.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_EDITOR_ICON)
picture.set_editor_property('never_stream', True)  # A capture does not ask for the sharp copies.
shape, axis = data['eye'], place((0, 0, 1)).normal()
rim, plane = shape['iris'] / 10, data['plane'] * 100  # Centimetres.
# No light spreads below the surface here, in any renderer.
profile = tools.create_asset('Profile', '/Game', unreal.SubsurfaceProfile, unreal.SubsurfaceProfileFactory())
unreal.SystemLibrary.execute_console_command(world, 'r.SSS.Scale 0')


def material(name, hollow, gain):
    m = tools.create_asset(name, '/Game', unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_EYE)
    m.set_editor_property('subsurface_profile', profile)
    m.set_editor_property('tangent_space_normal', False)
    node = lambda kind, x, y: edit.create_material_expression(m, getattr(unreal, 'MaterialExpression' + kind), x, y)

    def number(value, y):
        n = node('Constant', -900, y)
        n.set_editor_property('r', value)
        return n

    def vector(value, y):
        n = node('Constant3Vector', -900, y)
        n.set_editor_property('constant', unreal.LinearColor(*value, 1))
        return n

    def custom(code, inputs, width, x, y):
        n = node('Custom', x, y)
        n.set_editor_property('code', code)
        n.set_editor_property('output_type', getattr(unreal.CustomMaterialOutputType, f'CMOT_FLOAT{width}'))
        pins = []
        for key, _ in inputs:
            pin = unreal.CustomInput()
            pin.set_editor_property('input_name', key)
            pins.append(pin)
        n.set_editor_property('inputs', pins)
        for key, (source, output) in inputs:
            edit.connect_material_expressions(source, output, n, key)
        return n

    uv, forward = node('TextureCoordinate', -1300, 0), vector((axis.x, axis.y, axis.z), 700)
    mask = custom(f"return 1 - smoothstep(.97, 1, length(UV - .5) / {shape['uv']});", [('UV', (uv, ''))], 1, -1000, 100)
    # The exact height of the surface above the iris, in radii of the iris, which is what the function takes.
    height = custom(f'return float3(1, 1, 1) * (dot(P, A) - {plane}) / {rim};', [('P', (node('WorldPosition', -1300, 200), '')), ('A', (forward, ''))], 3, -1000, 200)
    bend = node('MaterialFunctionCall', -600, 0)
    bend.set_material_function(unreal.load_asset('/MetaHumanCharacter/Lookdev_UHM/Eye/Material_Functions/MF_refractedUVs'))
    for source, pin in ((uv, 'UV'), (number(shape['uv'], 300), 'IrisUVRadius'), (number(shape['ior'], 350), 'InternalIoR'), (mask, 'mask'),
                        (number(1, 400), 'DepthScale'), (number(0, 450), 'DepthPlaneOffset'), (height, 'MidPlaneDisplacement'), (forward, 'EyeDirectionWorld')):
        if not edit.connect_material_expressions(source, '', bend, pin):
            raise RuntimeError(f'MF_refractedUVs has no input {pin}')
    # Past the rim lies the wall round the iris, not the white.
    hold = custom(f"float2 p = (R - .5) / {shape['uv']}; return M > 0 ? .5 + p * min(1, .99 / max(length(p), 1e-6)) * {shape['uv']} : UV;",
                  [('R', (bend, 'RefractedUV')), ('M', (mask, '')), ('UV', (uv, ''))], 2, -300, 0)
    sample = node('TextureSample', -100, 0)
    sample.set_editor_property('texture', picture)
    edit.connect_material_expressions(hold, '', sample, 'UVs')
    colour = custom('return C * lerp(1, G, M);', [('C', (sample, 'RGB')), ('G', (vector(gain, 800), '')), ('M', (mask, ''))], 3, 100, 0)
    edit.connect_material_property(colour, '', unreal.MaterialProperty.MP_BASE_COLOR)
    edit.connect_material_property(mask, '', unreal.MaterialProperty.MP_CUSTOM_DATA0)
    f0 = ((shape['ior'] - 1) / (shape['ior'] + 1)) ** 2
    for value, slot, y in ((hollow, 'MP_CUSTOM_DATA1', 500), (f0 / .08, 'MP_SPECULAR', 550), (data['roughness'], 'MP_ROUGHNESS', 600), (1, 'MP_OPACITY', 650)):
        edit.connect_material_property(number(value, y), '', getattr(unreal.MaterialProperty, slot))
    edit.connect_material_property(node('VertexNormalWS', 100, 300), '', unreal.MaterialProperty.MP_NORMAL)
    edit.connect_material_expressions(forward, '', node('TangentOutput', 100, 700), '')
    edit.recompile_material(m)
    return m


ball = actors.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0, 0, 0))
ball.set_actor_rotation(unreal.Rotator(0, 0, 90), False)  # The import turns +Z to +Y. The camera looks along +X.
part = ball.static_mesh_component
mesh, meshes = load('eye.glb', unreal.StaticMesh), unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
fine = meshes.get_lod_build_settings(mesh, 0)
for name in ('use_high_precision_tangent_basis', 'use_full_precision_u_vs'):
    fine.set_editor_property(name, True)
fine.set_editor_property('recompute_normals', False)
meshes.set_lod_build_settings(mesh, 0, fine)
part.set_static_mesh(mesh)
materials = [material(f'M_{i}', h, g) for i, (h, g) in enumerate(zip(options['hollows'], options['gains']))]

sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 0))
lamp = sun.light_component
lamp.set_mobility(unreal.ComponentMobility.MOVABLE)
for name in ('light_source_angle', 'light_source_soft_angle'):
    lamp.set_editor_property(name, 0)
lamp.set_editor_property('atmosphere_sun_light', False)
lamp.set_editor_property('dynamic_shadow_distance_movable_light', 40)
lamp.set_editor_property('dynamic_shadow_cascades', 1)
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

# Shaders compile in the background. Wait for them, then average the last frames, since Unreal picks
# its samples at random.
shots = [(shot, i) for shot in data['shots'] if shot['name'] in options['shots'] for i in range(len(materials))]
waited, total = [0], []
SETTLE, AVERAGE = 80, 16


def tick(_):
    shot, i = shots[0]
    if waited[0] == 0:
        part.set_material(0, materials[i])
        lamp.set_editor_property('intensity', shot['irradiance'])
        sky.set_editor_property('intensity', shot['even'])
        sky.recapture_sky()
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
    with open(os.path.join(folder, f"{os.environ['REFERENCE_NAME']}-{shot['name']}-{i}.f32"), 'wb') as file:
        out.tofile(file)
    unreal.log(f"EYE wrote {shot['name']} {i}, largest {max(out):.3f}")
    waited[0] = 0
    shots.pop(0)
    if not shots:
        unreal.unregister_slate_post_tick_callback(handle)
        unreal.SystemLibrary.quit_editor()


handle = unreal.register_slate_post_tick_callback(tick)
