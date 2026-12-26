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

### Look behind the surface

Ask what stands behind a pixel, for water that gets darker with depth, foam, heat haze, a force field or a soft edge.

```hlsl
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    Behind seen = behindAlong(refract(-view, s.normal, 1 / 1.33), 4); // As water bends it, 4 metres far.
    return lit + seen.color * exp(-seen.distance * float3(1, .3, .2)); // Red goes first.
}
```

| Call | What it finds |
| --- | --- |
| `behind(offset, blur)` | What stands behind this pixel. `offset` looks beside it, right and up, and `blur` softens the colour. Both are parts of the picture's height, so .02 is a fiftieth. Leave out what you do not need |
| `behindAlong(direction, metres, blur)` | What a ray meets that leaves the surface in this world direction. One that meets nothing within `metres` goes on straight to what shows at its end |

| `Behind` | Meaning |
| --- | --- |
| `color` | Its light, in the units of `lit` |
| `distance` | Metres from the surface to it, along the ray with `behindAlong`. `BEHIND_FAR`, 65504, for the sky |
| `depth` | Metres that it lies below the surface, straight down. `saturate(1 - behind().depth / .1)` is a line of foam ten centimetres deep |
| `position` | Its place in the world |

Both work in `materialSurface` too, so foam takes light and shadow like any colour. What stands in front of the surface never shows in it. In a shadow pass everything is far away and black. Set `blend` on the material of water, or its ground lies in shadow. See the [lake recipe](recipes/clear-water.md).

### Keep glass, cloth and lacquer

Add `LOBES` for a material that also has [lobes](surfaces.md#glass-cloth-and-brushed-metal), such as frosted glass.

```cmake
engine_stage_lobes(my_player)
engine_stage_material(my_player NAME frost SOURCE shaders/frost.slang LOBES)
```

Set `Quality::lobes`. `materialSurface` then changes what the glass or cloth starts from, and `lit` holds the result with what shows through it.

### Move the surface

Add a third function to move vertices on the GPU, for water, cloth in the wind, a pulse or a squash.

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

- **Units.** The function works in the units of the mesh, before the draw's world transform. Declare `Material::displacement` in the same units, from 0 to 10000. A model drawn at a scale of 0.01 needs its reach and lengths divided by 0.01 to move by metres, as in the [starter's looks.hpp](../examples/starter/template/looks.hpp).
- **Keep the surface closed.** Derive the offset from `position`, `time` and `parameters` only. An offset along `normal` or from `uv` opens a crack at every hard edge and seam.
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

- **Programs.** Every shader adds GPU programs. A save can exceed two seconds. A browser game waits only for the shaders that its scene shows at the start. If a new model needs another too soon, the page can stand still for two seconds, so keep one model with it in the scene.
- **Later visits.** If no material changes its `shader`, `blend` or `doubleSided` in play, set `Quality::fixedMaterials`. The browser then compiles and stores only what the scene draws. [Measurements](progress.md#start-a-later-visit-sooner).
- **Looking behind.** A view that shows such a surface copies its solid scene once. [Glass](surfaces.md#glass-cloth-and-brushed-metal) shares the copy. It takes 30 MB at 1920 × 1080. `behind` reads a few pixels, `behindAlong` some 20, up to 230 behind objects. In a lake over half the picture that adds 1.6 to 2.5 ms. [Measurements](progress.md#look-behind-a-surface).
- **Lobes.** With `LOBES` a browser loads about 0.2 MB more for each shader, and as much again with light probes.
- **Holes.** The GPU skips the hidden parts of a surface before your shader runs, unless its file or one it includes says `discard`. To keep this, cut holes with `s.alpha` and set `cutoff` on the material. In the browser this covers materials without a `cutoff`, on Apple and NVIDIA GPUs, and on Apple GPUs only shaders without a vertex function. [Measurements](progress.md#skip-hidden-surfaces-with-your-own-shaders).
- **Shadow pages.** Cached shadow pages redraw when the parameters, material factors or map indices change. Maps replaced with `setMaterialMaps` redraw them too.
- **Moving surfaces.** A moving draw runs the function twice in the camera pass and once in each shadow pass. While its time or parameters change, the shadow pages around it redraw every frame.

## Limits

- **Photometric raster Pipeline only.** The forward `Device` draws the stock surface, ignores `shader` and draws the rest shape.
- **Unsupported combinations.** The Pipeline rejects `Quality::shaders` together with ray tracing, the sky atmosphere, sample-rate cutouts, joint filtering or the experimental lighting options. `Quality::computeBend` cannot be combined with a moving shader. The message names the conflict.
- **16 shaders.** Names take lowercase letters, digits and underscores, up to 32 characters. `Quality::lobes` takes one of the 16.
- **Reserved name.** `terrain_layers` is the engine's [terrain layer program](terrain.md#layers). `engine_stage_material` refuses it. Stage it with `engine_stage_terrain_layers`.
- **Lobes.** Without `LOBES` your shader draws alone, without the glass or sheen of its material. With it, [skin](skin.md) gets the softer edge and never the blur, an [iris](eyes.md) keeps its own colour, and a [coat with its own roughness](surfaces.md#car-paint-and-lacquer) keeps its own smooth surface, whatever normal your shader sets. Such a shader cannot read `Quality::hostPictures`.
- **Only the solid scene lies behind.** `behind` finds solid surfaces and the fire behind them, not glass, smoke in front or other blended surfaces. A blended surface and glass find a solid one that looks behind itself. Two solid ones do not find each other.
- **What the picture does not show is a guess.** Behind an object and past the edge of the picture the ground goes on from what shows beside. Thin lines or dark patches can stay where one thing stands close behind another.
- **Mirrored views.** In a [flat mirror](reflections.md) a solid surface draws as if nothing lay behind it, and a blended one is left out.
- **Shadow passes have no view direction.** A `discard` that depends on the camera is not supported. For a hole that follows the player use [cutaways](cutaways.md).
- **Fine normal maps.** `Effects::filterNormals` softens them, but the pass that averages sun highlights inside a pixel runs only on the stock surface. Very fine maps can sparkle more.
- **Picking uses the rest shape.** So do [`game::Picker`](gameplay.md) and the CPU bounds. For a hit that follows the surface, evaluate the same offset on the CPU at the hit point.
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

- **The glass is solid or the velvet is flat.** Stage the shader with `LOBES` and set `Quality::lobes`.
- **The water is black.** Nothing solid lies behind it, or the shader multiplies by a distance of `BEHIND_FAR`. Give the lake a bed.
- **The ground under the water is dark.** The water throws a shadow. Set `blend` on its material.
- **A moving surface pops out of view or loses its shadow.** It moves further than `Material::displacement` declares, which is a host error. Declare more.
- **After a teleport or a time jump.** Set `ViewInput::cut` when you teleport the camera or jump the time. Use a changed history stamp to invalidate a surface when its material jumps.
- **Turn it off.** Leave `Quality::shaders` empty. The output is then identical to a build without it.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#your-own-shaders)
