# Write your own surface shader

**Vertex motion is a material choice.** The starter already sets `q.shaders = looks::shaders;` in `raster.hpp`. No tier or Effects switch controls it. Stage `engine_stage_material(game NAME wobble SOURCE shaders/wobble.slang VERTEX)` and select wobble with 3. Use 1 to restore the ordinary material. In your loop supply the same shader list and a matching material shader index and displacement bound. Motion cannot be inferred safely because an understated bound clips the moving silhouette.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Change how a mesh looks with one Slang file. The stock lights, shadows, fog and display stay in place. A hole you cut in the surface also appears in its shadow. This works in the photometric raster [Pipeline](../engine/device/README.md) on Direct3D 12 and WebGPU without changes to the engine.

The [starter project](../examples/starter/README.md) has a [toon](../examples/starter/template/shaders/toon.slang), a [dissolve](../examples/starter/template/shaders/dissolve.slang) and a [wobble](../examples/starter/template/shaders/wobble.slang) shader running on your own model. The wobble moves the vertices, as described in [Move the surface](#move-the-surface).

## Draw stripes

Save this as `shaders/stripes.slang`. Both functions are required.

```hlsl
// parameters: x = stripes per metre, y = scroll offset
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float wave = frac(i.local.y * i.parameters.x + i.parameters.y);
    if (wave < .5) discard;
    s.roughness = .3;
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
```

Compile it with your player.

```cmake
engine_stage_pipeline(my_player)
engine_stage_photometric(my_player)
engine_stage_material(my_player NAME stripes SOURCE shaders/stripes.slang)
```

List the name once, then choose it on a material.

```cpp
gpu::Quality quality{.photometric = true};
quality.shaders = {"stripes"};
gpu::Pipeline pipeline(scene, config, quality);

auto& material = scene.materials[banner];
material.shader = 0;                        // Index into quality.shaders. -1 is the stock surface.
material.parameters = {6, time * .2f, 0, 0}; // Your four numbers. Change them on any frame.
```

Set `DrawStyle::parameters` in the draw policy instead to give two objects with one material different values.

## What the functions receive

`materialSurface` runs in the camera pass and in every shadow pass. Use `discard` or lower `s.alpha` below the material cutoff to cut both. `materialColor` runs in the camera pass after lighting and before fog. Return `lit` to keep the stock lighting.

| `MaterialInput` | Meaning |
| --- | --- |
| `position` | World position in metres |
| `local` | Position in the mesh's own space. Patterns stay attached when it moves. On a skinned mesh this is the posed position, so a pattern slides as the pose changes. Use `uv` to keep it fixed |
| `normal` | World normal on the visible side, before the normal map |
| `uv`, `color` | Texture coordinate and vertex colour |
| `parameters` | Your four numbers |

| `MaterialSurface` | Meaning |
| --- | --- |
| `color`, `alpha` | Linear base colour and coverage after textures and factors |
| `normal` | World normal. Normalized again afterwards |
| `roughness`, `metallic`, `occlusion` | From 0 to 1. Values outside are clamped |
| `emissive` | Linear radiance |

`view` points from the surface to the camera. `lit` is linear light already multiplied by the exposure, before fog and tone mapping. A white unlit surface at an exposure of 2 arrives as 2. Compare it with values you scale the same way.

## Rules

- Pass time through `parameters`. Cached shadow pages redraw when the parameters, material factors or map indices change. Maps replaced with `setMaterialMaps` redraw them too.
- `position` and `normal` in a shadow pass describe the same surface point. The view direction is not available there, so a camera-dependent `discard` is not supported.
- Use up to 16 shaders. Names take lowercase letters, digits and underscores, up to 32 characters.
- The name `terrain_layers` is reserved for the engine's [terrain layer program](terrain.md#layers). `engine_stage_material` refuses it; stage it with `engine_stage_terrain_layers`.
- Every shader adds its own GPU programs. With `shadowPages`, `engine_stage_material` compiles the soft filter. If you set `Quality::pageFilter` to another one, name it, for example `FILTERS compact` or `FILTERS soft compact hard`, and also call `engine_stage_page_filters(my_player)` for the stock surfaces.
- `Effects::filterNormals` still softens fine normal maps, but the extra pass that averages sun highlights inside a pixel runs only on the stock surface. Very fine maps can sparkle more.
- Vertices move only in a shader staged with `VERTEX`. See [Move the surface](#move-the-surface).

## Move the surface

Add a third function to move vertices on the GPU, for water, cloth in the wind, a pulse or a squash. It is optional. A file without it compiles exactly as before.

```hlsl
// parameters: x = height, y = radians per unit, z = radians per second, w = phase.
// Lengths are in the mesh's own units, the units of its file.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    v.position.y += i.parameters.x * sin(i.parameters.y * i.position.x - i.parameters.z * i.time + i.parameters.w);
}
```

Stage it with `VERTEX`, and declare how far it can move a vertex on the material.

```cmake
engine_stage_material(my_player NAME waves SOURCE shaders/waves.slang VERTEX)
```

```cpp
material.shader = 0;
material.parameters = {.25f, 3.1416f, 3, 0};
material.displacement = .25f; // In mesh units, like the function. Culling and shadows grow by it.
```

**Units.** The function works in mesh space, in the units the mesh was authored in, before the draw's world transform. Declare `Material::displacement` in the same units. A model drawn at a scale of 0.01, such as a file in centimetres, needs its reach and lengths divided by 0.01 to move by metres. The [starter's looks.hpp](../examples/starter/template/looks.hpp) converts its numbers with the model's scale. The Pipeline grows the world bounds by the declared reach times the draw's largest stretch, so a non-uniform scale such as (0.5, 2, 1) is covered by its long axis.

| `MaterialVertexInput` | Meaning |
| --- | --- |
| `position`, `normal`, `tangent` | Mesh space in mesh units, after skinning, morphs and the posed GPU skin. `tangent.w` is the handedness |
| `uv`, `color` | Texture coordinate and vertex colour. The colour is the authored one even when motion is packed into it |
| `parameters` | Your four numbers, as in the other two functions |
| `time` | `ViewInput::time` in seconds. A 32-bit float steps by about 1 ms after 2 hours and 8 ms after 18 hours. Keep it small: wrap it at a period of your motion, or pass the time since the effect started |
| `origin` | World position of the draw's origin, to vary the motion between copies |

`MaterialVertex` starts with the posed `position`, `normal` and `tangent`. Change them in mesh space. Keep the normal of a moved surface yourself, as in [wobble.slang](../examples/starter/template/shaders/wobble.slang). The engine does not recompute it.

**Keep the surface closed.** A hard edge, a UV seam or the join between two parts stores the same position twice, with a different normal or UV. Vertices that share a position must move the same way, so derive the offset from `position`, `time` and `parameters` only. An offset along `normal` or from `uv` opens a crack at every such seam. The starter's wobble pushes away from the model's vertical axis for this reason. Moving the normal and tangent with the shape needs the derivative of the offset. The wobble shows the Jacobian and its cofactor, which turns the normal.

**Every pass sees the same shape.** The camera pass (`material-<name>-scene-vs`), the sun map (`-light-vs`) and the shadow pages (`-page-vs`) run the function, so the sun and local shadows follow the moved surface. The same programs serve 1 and 4 samples, display targets and the layer view. The forward `Device` draws the rest shape.

**Motion vectors.** For temporal resolve, the vertex programs run the function twice: with this frame's time and parameters, and with the previous frame's. The Pipeline keeps the last parameters of each draw per view. A cut (`ViewInput::cut`), a restart, a reloaded scene or a draw added by an edit has no previous frame, so it moves with this frame's values and leaves no trail. Set `cut` when you teleport the camera or jump the time. A shader that reads only `time`, `parameters` and the vertex gets exact velocity. The previous position is evaluated with this frame's `normal`, `tangent`, `uv` and `color`, so an offset that depends on a normal changed by the pose since the last frame has a small velocity error. Anything else, such as a value from a texture you replace, moves without history.

**Bounds.** Culling, the sun map's caster list and the choice of shadow pages use the world bounds grown by `Material::displacement` times the draw's largest stretch. It must be from 0 to 10000 mesh units. `MeshBuilder::material` and `prepare` reject anything else, or a reach that is not finite in world space, and name the material. A policy can add to `DrawStyle::padding`, which starts at that world value. Moving a vertex further than you declared is a host error. The camera then culls the draw when its rest bounds leave the view. The sun map loses its shadow when the rest bounds leave the sun box. A shadow page draws the surface only if the rest bounds reach the page, so the shadow vanishes under a page that does not hold them, and can remain from a coarse page that does. Which one you get changes as the camera moves. To see the declared reach, draw the padded bounds with [debug lines](draw-tools.md): `lines.box(draw.minimum - reach, draw.maximum + reach, node.world, colour, 2)`, with `reach` in mesh units as declared. A surface that leaves the box has a reach that is too small.

**Order.** CPU skinning, morphs and GPU skinning come first. The function then moves the posed vertex. `Quality::computeBend` cannot be combined with a moving shader. The Pipeline refuses it and names both settings.

**Cost.** A moving draw runs the function twice in the camera pass and once in each shadow pass. While its time or parameters change, the shadow pages its padded bounds touch redraw every frame. Pages it cannot reach stay cached. A draw whose shader stays on the same time and parameters redraws nothing. kit-check measures this: with the wave 24 m from the camera, 4 of 10 pages redraw when it moves and none when it stops. In the starter, a wobbling robot redraws the pages around it, the same as a walking one. A Pipeline without moving shaders keeps its stock programs and output.

**Picking** with [`game::Picker`](gameplay.md) and the CPU bounds use the rest shape. For a hit that follows the surface, evaluate the same offset on the CPU at the hit point, or move a separate collision shape on the CPU.

kit-check [compares a travelling wave](../examples/kit-check/README.md#moving-surfaces) with the analytic curve on both GPU backends.

The hook works in the same space as shipped engines: the Position block of Unity's [Shader Graph vertex context](https://docs.unity3d.com/Packages/com.unity.shadergraph@17.0/manual/Built-In-Blocks.html) is an object-space position, and Godot's [`VERTEX` in `vertex()`](https://docs.godotengine.org/en/stable/tutorials/shaders/shader_reference/spatial_shader.html) is in model space by default. Both pages leave culling bounds and motion vectors to other settings.

## Where it does not apply

A material with both `shader` and [lobes](meshes.md#glass-cloth-and-brushed-metal) draws your shader without its glass, sheen or specular, so a game can switch a cloth or glass model to a host look and back. The brush direction in `Instance.detail.xy` is shared: glTF anisotropy and the library brush both write it, and your shader can read it there. `Quality::lobes` uses one of the 16 shader slots, so a pipeline with lobes takes at most 15 host shaders.

The forward `Device` draws the stock surface and ignores `shader`. The Pipeline rejects `Quality::shaders` together with ray tracing, the sky atmosphere, sample-rate cutouts, joint filtering or the experimental lighting options. The message names the conflict. Leave `Quality::shaders` empty to turn the feature off. The output is then identical to a build without it.

| Message | What to do |
| --- | --- |
| A compiler error in your `.slang` file | Fix the named line. The build stops before the player links |
| A shader file is missing at startup | Add `engine_stage_material` with the same name and rebuild. For compact or hard shadow pages also list the filter and call `engine_stage_page_filters` |
| "Use at most 16 host shaders" | Merge related looks and choose between them with a parameter |
| "Material shader index is outside Quality::shaders" | Use -1 or an index into `Quality::shaders` |
| "Material::displacement of ... must be from 0 to 10000 mesh units" | Declare the reach of `materialVertex` in mesh units, 0 or more |
| "Material::displacement of ... is not finite in world space" | The reach times the draw's scale overflows. Use a smaller scale or reach |
| "Quality::computeBend cannot be combined with host shader ..." | Turn off `computeBend` or stage the shader without `VERTEX` |
| A CMake warning that the source defines `materialVertex` | Add `VERTEX` to `engine_stage_material`. Without it the function is not run |
| A CMake error that the source has no `materialVertex` | Define the function, or remove `VERTEX` |

[kit-check](../examples/kit-check/README.md) compares these paths on both GPU backends.

## Cost

A vertex hook can run again for sun and page shadows. A save can exceed two seconds.

## Limits

Update the displacement bound. A shader override on a lobed material suppresses the lobes.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md)
