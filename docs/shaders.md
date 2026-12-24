# Write your own surface shader

Change how a mesh looks, or move its vertices, with one Slang file. The stock lights, shadows, fog and display stay in place. A hole you cut in the surface also appears in its shadow, on Direct3D 12 and WebGPU.

## Use it

The [starter project](../examples/starter/README.md) has a [toon](../examples/starter/template/shaders/toon.slang), a [dissolve](../examples/starter/template/shaders/dissolve.slang) and a [wobble](../examples/starter/template/shaders/wobble.slang) shader running on your own model. The wobble [moves the vertices](#move-the-surface).

**Vertex motion is a material choice.** The starter already sets `q.shaders = looks::shaders;` in `raster.hpp`. No tier or Effects switch controls it. Stage `engine_stage_material(game NAME wobble SOURCE shaders/wobble.slang VERTEX)` and select wobble with 3. Use 1 to restore the ordinary material. In your loop supply the same shader list and a matching material shader index and displacement bound. Motion cannot be inferred safely because an understated bound clips the moving silhouette.

### Draw stripes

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

Pass time through `parameters`. Set `DrawStyle::parameters` in the draw policy instead to give two objects with one material different values.

With `shadowPages`, `engine_stage_material` compiles the soft filter. If you set `Quality::pageFilter` to another one, name it, for example `FILTERS compact` or `FILTERS soft compact hard`, and also call `engine_stage_page_filters(my_player)` for the stock surfaces.

### What the functions receive

`materialSurface` runs in the camera pass and in every shadow pass. Lower `s.alpha` below the material cutoff or use `discard` to cut both. Prefer `s.alpha`: it is [faster](#cost). `materialColor` runs in the camera pass after lighting and before fog. Return `lit` to keep the stock lighting.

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
| `baked` | Scales the bounce of [baked light](baked-light.md#switch-the-lights-off). It starts at 1. Other light ignores it |

`view` points from the surface to the camera. `lit` is linear light already multiplied by the exposure, before fog and tone mapping. A white unlit surface at an exposure of 2 arrives as 2. Compare it with values you scale the same way.

### Move the surface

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

- **Units.** The function works in mesh space, in the units the mesh was authored in, before the draw's world transform. Declare `Material::displacement` in the same units, from 0 to 10000. A model drawn at a scale of 0.01, such as a file in centimetres, needs its reach and lengths divided by 0.01 to move by metres. The [starter's looks.hpp](../examples/starter/template/looks.hpp) converts its numbers with the model's scale.
- **Bounds.** Culling and shadows use the world bounds grown by the declared reach times the draw's largest stretch. A policy can add to `DrawStyle::padding`, which starts at that world value.
- **Keep the surface closed.** A hard edge, a UV seam or the join between two parts stores the same position twice. Derive the offset from `position`, `time` and `parameters` only. An offset along `normal` or from `uv` opens a crack at every such seam.
- **Keep the normal yourself.** `MaterialVertex` starts with the posed `position`, `normal` and `tangent`. Change them in mesh space. The engine does not recompute the normal. [wobble.slang](../examples/starter/template/shaders/wobble.slang) shows how to turn it with the shape.
- **Every pass sees the same shape.** The function runs after skinning and morphs. Shadows and motion vectors follow the moved surface.

| `MaterialVertexInput` | Meaning |
| --- | --- |
| `position`, `normal`, `tangent` | Mesh space in mesh units, after skinning, morphs and the posed GPU skin. `tangent.w` is the handedness |
| `uv`, `color` | Texture coordinate and vertex colour. The colour is the authored one even when motion is packed into it |
| `parameters` | Your four numbers, as in the other two functions |
| `time` | `ViewInput::time` in seconds. A 32-bit float steps by about 1 ms after 2 hours and 8 ms after 18 hours. Keep it small: wrap it at a period of your motion, or pass the time since the effect started |
| `origin` | World position of the draw's origin, to vary the motion between copies |

## Cost

- **Programs.** Every shader adds its own GPU programs. A save can exceed two seconds. A browser game waits only for the shaders that its scene shows at the start and compiles the others behind the game. If a new model needs one too soon, the page can stand still for about two seconds. To avoid that, keep one model with that shader in the scene from the start.
- **Later visits.** The browser stores finished programs, and programs that nothing draws can push out the ones a visit needs. If no material changes its `shader`, `blend` or `doubleSided` in play, set `Quality::fixedMaterials`. The browser then compiles only what the scene draws. In one flight with six shaders a later visit started after 1.5 s instead of 4. A combination that appears after all still draws, and the page can stand still for about two seconds. [Measurements](progress.md#start-a-later-visit-sooner).
- **Stock programs.** A Pipeline without moving shaders keeps its stock programs and output.
- **Holes.** The GPU skips the hidden parts of a surface before your shader runs, unless its file or one it includes says `discard`. To keep this, cut holes with `s.alpha` and set `cutoff` on the material. In the browser this covers materials without a `cutoff`, on Apple and NVIDIA GPUs, and on Apple GPUs only shaders without a vertex function. [Measurements](progress.md#skip-hidden-surfaces-with-your-own-shaders).
- **Shadow pages.** Cached shadow pages redraw when the parameters, material factors or map indices change. Maps replaced with `setMaterialMaps` redraw them too.
- **Moving surfaces.** A moving draw runs the function twice in the camera pass and once in each shadow pass. While its time or parameters change, the shadow pages its padded bounds touch redraw every frame. Pages it cannot reach stay cached. A draw whose shader stays on the same time and parameters redraws nothing. In the starter, a wobbling robot redraws the pages around it, the same as a walking one.

## Limits

- **Photometric raster Pipeline only.** The forward `Device` draws the stock surface, ignores `shader` and draws the rest shape.
- **Unsupported combinations.** The Pipeline rejects `Quality::shaders` together with ray tracing, the sky atmosphere, sample-rate cutouts, joint filtering or the experimental lighting options. `Quality::computeBend` cannot be combined with a moving shader. The message names the conflict.
- **16 shaders.** Names take lowercase letters, digits and underscores, up to 32 characters. `Quality::lobes` uses one of the 16 slots, so a pipeline with lobes takes at most 15 host shaders.
- **Reserved name.** `terrain_layers` is the engine's [terrain layer program](terrain.md#layers). `engine_stage_material` refuses it. Stage it with `engine_stage_terrain_layers`.
- **Lobes.** A material with both `shader` and [lobes](surfaces.md#glass-cloth-and-brushed-metal) draws your shader without its glass, sheen or specular, so a game can switch a cloth or glass model to a host look and back. The brush direction in `Instance.detail.xy` is shared: glTF anisotropy and the library brush both write it, and your shader can read it there.
- **Shadow passes have no view direction.** `position` and `normal` in a shadow pass describe the same surface point. The view direction is not available there, so a camera-dependent `discard` is not supported. For a hole that follows the player use [cutaways](cutaways.md).
- **Fine normal maps.** `Effects::filterNormals` still softens them, but the extra pass that averages sun highlights inside a pixel runs only on the stock surface. Very fine maps can sparkle more.
- **Picking uses the rest shape.** So do [`game::Picker`](gameplay.md) and the CPU bounds. For a hit that follows the surface, evaluate the same offset on the CPU at the hit point, or move a separate collision shape on the CPU.
- **Animated texture coordinates** have no separate geometric velocity.

## When it fails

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

- **A moving surface pops out of view or loses its shadow.** It moves further than `Material::displacement` declares, which is a host error. To see the declared reach, draw the padded bounds with [debug lines](draw-tools.md): `lines.box(draw.minimum - reach, draw.maximum + reach, node.world, colour, 2)`, with `reach` in mesh units as declared. A surface that leaves the box has a reach that is too small.
- **A moved surface cracks at its seams.** The offset depends on `normal` or `uv`. Derive it from `position`, `time` and `parameters` only.
- **After a teleport or a time jump.** Set `ViewInput::cut` when you teleport the camera or jump the time. Use a changed history stamp to invalidate a surface when its material jumps.
- **Turn it off.** Leave `Quality::shaders` empty. The output is then identical to a build without it.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#your-own-shaders)
