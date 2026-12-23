# Draw the clear coat comparison with Unreal Engine 5.9, the shipped reference.
#   node coat-unreal.mjs <Unreal folder> <folder of coat-scene.mjs>
# starts the editor with this script. Writes unreal-sun.f32 and unreal-studio.f32: linear scene
# colour before the tone curve, top row first. No Unreal code or content is copied.
import array, json, math, os
import unreal

folder = os.environ['COAT_SCENE']
data = json.load(open(os.path.join(folder, 'scene.json')))
place = lambda v: unreal.Vector(-100 * v[2], 100 * v[0], 100 * v[1])  # Metres, +Y up, to Unreal's axes.
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level('/Game/Coat')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
# A new level can start with a sky, a sun and a landscape.
for thing in actors.get_all_level_actors():
    actors.destroy_actor(thing)
unreal.log(f'COAT actors left: {[type(a).__name__ for a in actors.get_all_level_actors()]}')

def load(file, name, **settings):
    task = unreal.AssetImportTask()
    for key, value in (('filename', os.path.join(folder, file)), ('destination_path', '/Game'),
                       ('destination_name', name), ('automated', True), ('replace_existing', True)):
        task.set_editor_property(key, value)
    tools.import_asset_tasks([task])
    asset = unreal.load_asset('/Game/' + name)
    for key, value in settings.items():
        asset.set_editor_property(key, value)
    unreal.log(f'COAT {name} {type(asset).__name__}')
    return asset


def coat_material(name):
    material = tools.create_asset(name, '/Game', unreal.Material, unreal.MaterialFactoryNew())
    material.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_CLEAR_COAT)
    colour = edit.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -400, 0)
    colour.set_editor_property('parameter_name', 'Base')
    edit.connect_material_property(colour, '', unreal.MaterialProperty.MP_BASE_COLOR)
    for i, (name, slot) in enumerate((('Metallic', 'MP_METALLIC'), ('Roughness', 'MP_ROUGHNESS'),
                                      ('Coat', 'MP_CUSTOM_DATA0'), ('CoatRoughness', 'MP_CUSTOM_DATA1'))):
        scalar = edit.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -400, 200 + 100 * i)
        scalar.set_editor_property('parameter_name', name)
        edit.connect_material_property(scalar, '', getattr(unreal.MaterialProperty, slot))
    return material


material = coat_material('M_Coat')
edit.recompile_material(material)

# The flakes tilt the base only, so they go to the bottom normal. World axes leave no doubt about
# the direction of a texture or a tangent.
flaked = coat_material('M_Flakes')
flaked.set_editor_property('tangent_space_normal', False)
flakes = load('flakes.png', 'Flakes', srgb=False, mip_gen_settings=unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS,
              compression_settings=unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
lean = data['lean']
axis = lambda v: 'float3({:.8f}, {:.8f}, {:.8f})'.format(-v[2], v[0], v[1])
right, up, out = axis((1, 0, 0)), axis((0, math.cos(lean), -math.sin(lean))), axis((0, math.sin(lean), math.cos(lean)))
position = edit.create_material_expression(flaked, unreal.MaterialExpressionWorldPosition, -900, 700)
centre = edit.create_material_expression(flaked, unreal.MaterialExpressionVectorParameter, -900, 800)
centre.set_editor_property('parameter_name', 'Centre')
image = edit.create_material_expression(flaked, unreal.MaterialExpressionTextureObject, -900, 1000)
image.set_editor_property('texture', flakes)
image.set_editor_property('sampler_type', unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
tilt = edit.create_material_expression(flaked, unreal.MaterialExpressionCustom, -500, 800)
tilt.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT3)
pins = []
for name in ('Position', 'Centre', 'Flakes'):
    pin = unreal.CustomInput()
    pin.set_editor_property('input_name', name)
    pins.append(pin)
tilt.set_editor_property('inputs', pins)
tilt.set_editor_property('code', f'''float3 p = (Position - Centre) * .01;
float2 uv = float2(dot(p, {right}) / {data['panelSize'][0]} + .5, .5 - dot(p, {up}) / {data['panelSize'][1]});
float3 n = Texture2DSampleLevel(Flakes, FlakesSampler, uv, 0).rgb * 2 - 1;
return normalize(n.x * {right} + n.y * {up} + n.z * {out});''')
for source, name in ((position, 'Position'), (centre, 'Centre'), (image, 'Flakes')):
    edit.connect_material_expressions(source, '', tilt, name)
bottom = edit.create_material_expression(flaked, unreal.MaterialExpressionClearCoatNormalCustomOutput, -100, 800)
edit.connect_material_expressions(tilt, '', bottom, '')
flat = edit.create_material_expression(flaked, unreal.MaterialExpressionVertexNormalWS, -400, 700)
edit.connect_material_property(flat, '', unreal.MaterialProperty.MP_NORMAL)
edit.recompile_material(flaked)


def painted(s, name, parent):
    coat = tools.create_asset(name, '/Game', unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    edit.set_material_instance_parent(coat, parent)
    edit.set_material_instance_vector_parameter_value(coat, 'Base', unreal.LinearColor(*s['base'], 1))
    for name, key in (('Metallic', 'metallic'), ('Roughness', 'roughness'), ('Coat', 'coat'), ('CoatRoughness', 'coatRoughness')):
        edit.set_material_instance_scalar_parameter_value(coat, name, s[key])
    return coat


spheres, panels = [], []
mesh = unreal.load_asset('/Engine/EditorMeshes/EditorSphere')
size = data['radius'] * 100 / mesh.get_bounds().box_extent.x
for i, s in enumerate(data['spheres']):
    ball = actors.spawn_actor_from_class(unreal.StaticMeshActor, place(s['centre']))
    ball.set_actor_scale3d(unreal.Vector(size, size, size))
    component = ball.static_mesh_component
    component.set_static_mesh(mesh)
    component.set_material(0, painted(s, f'MI_{i}', material))
    component.set_editor_property('cast_shadow', False)
    spheres.append(component)
for i, s in enumerate(data['panels']):
    panel = actors.spawn_actor_from_class(unreal.StaticMeshActor, place(s['centre']))
    # The engine's plane is 1 m wide and faces up. Lean it until it faces the camera.
    panel.set_actor_rotation(unreal.MathLibrary.make_rot_from_zx(place((0, math.sin(lean), math.cos(lean))), place((1, 0, 0))), False)
    panel.set_actor_scale3d(unreal.Vector(data['panelSize'][0], data['panelSize'][1], 1))
    component = panel.static_mesh_component
    component.set_static_mesh(unreal.load_asset('/Engine/BasicShapes/Plane'))
    paint = painted(s, f'MI_Panel_{i}', flaked)
    at = place(s['centre'])
    edit.set_material_instance_vector_parameter_value(paint, 'Centre', unreal.LinearColor(at.x, at.y, at.z, 1))
    component.set_material(0, paint)
    component.set_editor_property('cast_shadow', False)
    panels.append(component)

toward = place(data['sun']['direction'])
sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 0))
sun.set_actor_rotation(unreal.MathLibrary.find_look_at_rotation(toward, unreal.Vector(0, 0, 0)), False)
lamp = sun.light_component
lamp.set_mobility(unreal.ComponentMobility.MOVABLE)
lamp.set_editor_property('intensity', data['sun']['irradiance'])
for name in ('light_source_angle', 'light_source_soft_angle'):
    lamp.set_editor_property(name, 0)
for name in ('cast_shadows', 'atmosphere_sun_light'):
    lamp.set_editor_property(name, False)

studio = load('studio-unreal.hdr', 'Studio')
sky = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 0))
dome = sky.light_component
dome.set_mobility(unreal.ComponentMobility.MOVABLE)
dome.set_editor_property('source_type', unreal.SkyLightSourceType.SLS_SPECIFIED_CUBEMAP)
dome.set_editor_property('cubemap', studio)
dome.set_editor_property('cubemap_resolution', 512)
dome.set_editor_property('intensity', 1)
dome.set_editor_property('lower_hemisphere_is_black', False)
dome.set_editor_property('cast_shadows', False)

width, height = data['width'], data['height']
target = unreal.RenderingLibrary.create_render_target2d(world, width, height, unreal.TextureRenderTargetFormat.RTF_RGBA32F)
eye = actors.spawn_actor_from_class(unreal.SceneCapture2D, place(data['camera']['eye']))
eye.set_actor_rotation(unreal.Rotator(0, 0, 0), False)
view = eye.capture_component2d
view.set_editor_property('texture_target', target)
view.set_editor_property('fov_angle', math.degrees(2 * math.atan(math.tan(data['camera']['fov'] / 2) * width / height)))
view.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_SCENE_COLOR_HDR)
view.set_editor_property('capture_every_frame', False)
view.set_editor_property('capture_on_movement', False)
settings = view.get_editor_property('post_process_settings')
for name, value in (('auto_exposure_method', unreal.AutoExposureMethod.AEM_MANUAL), ('auto_exposure_bias', 0),
                    ('auto_exposure_apply_physical_camera_exposure', False)):
    settings.set_editor_property('override_' + name, True)
    settings.set_editor_property(name, value)
view.set_editor_property('post_process_settings', settings)

# Shaders compile in the background. Wait for them, then give each shot a second of frames.
shots, waited = [('sun', True), ('studio', False), ('panelsun', True), ('panelstudio', False)], [0]


def tick(_):
    name, sunny = shots[0]
    if waited[0] == 0:
        lamp.set_visibility(sunny)
        dome.set_visibility(not sunny)
        for thing in spheres + panels:
            thing.set_visibility((thing in panels) == name.startswith('panel'))
        unreal.AutomationLibrary.finish_loading_before_screenshot()
        dome.recapture_sky()
    waited[0] += 1
    view.capture_scene()
    if waited[0] < 90:
        return
    unreal.AutomationLibrary.finish_loading_before_screenshot()
    pixels = unreal.RenderingLibrary.read_render_target_raw(world, target, False)
    out = array.array('f')
    for p in pixels:
        out.extend((p.r, p.g, p.b))
    with open(os.path.join(folder, f"{os.environ.get('COAT_NAME', 'unreal')}-{name}.f32"), 'wb') as file:
        out.tofile(file)
    unreal.log(f'COAT wrote {name}, {len(pixels)} pixels, largest {max(out):.3f}')
    waited[0] = 0
    shots.pop(0)
    if not shots:
        unreal.unregister_slate_post_tick_callback(handle)
        unreal.SystemLibrary.quit_editor()


handle = unreal.register_slate_post_tick_callback(tick)
