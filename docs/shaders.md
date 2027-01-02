# Write your own surface shader

Change how a mesh looks, or move its vertices, with one Slang file. The stock lights, shadows, fog and display stay in place. A hole you cut in the surface also appears in its shadow, on Direct3D 12 and WebGPU.

## Use it

[C++](#use-it-in-c) and [TypeScript](#use-it-in-typescript) games take the same `.slang` file.

<!-- C++ -->

The [starter project](../examples/starter/README.md) has a [toon](../examples/starter/template/shaders/toon.slang), a [dissolve](../examples/starter/template/shaders/dissolve.slang) and a [wobble](../examples/starter/template/shaders/wobble.slang) shader running on your own model. The wobble [moves the vertices](#move-the-surface).

**Vertex motion is a material choice.** The starter already sets `q.shaders = looks::shaders;` in `raster.hpp`. No tier or Effects switch controls it. Stage `raysynapse_stage_material(game NAME wobble SOURCE shaders/wobble.slang VERTEX)` and select wobble with 3. Use 1 to restore the ordinary material. In your loop supply the same shader list and a matching material shader index and displacement bound. Motion cannot be inferred safely because an understated bound clips the moving silhouette.

<!-- /C++ -->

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

<!-- C++ -->

### Use it in C++

Compile it with your player.

```cmake
raysynapse_stage_pipeline(my_player)
raysynapse_stage_photometric(my_player)
raysynapse_stage_material(my_player NAME stripes SOURCE shaders/stripes.slang)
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

Pass time through `parameters`. To give one copy its own numbers use [`Stage::parameters`](stage.md), or `DrawStyle::parameters` in a draw policy.

For another `Quality::pageFilter` than soft add `FILTERS compact` or `FILTERS soft compact hard`, and call `raysynapse_stage_page_filters(my_player)`.

<!-- /C++ -->

### Use it in TypeScript

Save `stripes.slang` in `src/`. The command below builds `public/shaders.json` and downloads the compiler once (60 MB).

```sh
npx raysynapse shaders            # Add --watch while you work on one.
```

| Shader dependency | When you edit it |
| --- | --- |
| `import palette;` with `palette.slang` beside the shader, `__include`, or a literal `#include` path, including one named by a single local `#define` | The command snapshots these files and rebuilds affected shaders. `--watch` follows known files. |
| A path only Slang can resolve, such as a chain of macros or an overridden include default | Finish saving and rerun the command manually. It reports the dependency and compiles from disk. It skips caching and the solid-surface marker because the file could contain `discard`. |

```ts
const renderer = await createRenderer({ canvas, shaders: './shaders.json' });
const banner = renderer.createShape('box', { size: [2, 1, 0.05], material: { shader: 'stripes', parameters: [6, 0, 0, 0] } });
const [left, right] = [-1.5, 1.5].map((x) => renderer.spawn(banner, { position: [x, 1, 0] }));
renderer.start((seconds, time) => { right.parameters = [6, time * 0.2, 0, 0]; }); // One copy alone. The other keeps the numbers of its material.
```

On a loaded model set `model.material('Cloth').shader = 'stripes'`. Null gives the stock surface back. Run the command again after an update of the package.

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
| `wetting` | How the surface [takes water](rain-and-snow.md#say-how-a-material-takes-water): `WETTING_AUTOMATIC`, `WETTING_SEALED`, `WETTING_POROUS`, `WETTING_FOLIAGE` or a mix by weight. It starts at `Material::wetting` |
| `height` | Height within the material, from 0 to 1, for example from a height map. Water and thin snow fill the low parts first. It starts at 0.5 |

`view` points from the surface to the camera. `lit` is linear light already multiplied by the exposure, before fog and tone mapping. A white unlit surface at an exposure of 2 arrives as 2.

### Look behind the surface

Ask what stands behind a pixel, for water, foam, heat haze, a force field or a soft edge.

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

Both work in `materialSurface` too. In a shadow pass everything is far away and black. Set `blend` on the material of water, or its ground lies in shadow. See the [lake recipe](recipes/clear-water.md).

### Keep glass, cloth and lacquer

A material can also have [lobes](surfaces.md#glass-cloth-and-brushed-metal), such as frosted glass. For TypeScript write `// raysynapse: lobes` on a line of its own in the shader.

<!-- C++ -->

In C++ add `LOBES` and set `Quality::lobes`.

```cmake
raysynapse_stage_lobes(my_player)
raysynapse_stage_material(my_player NAME frost SOURCE shaders/frost.slang LOBES)
```

<!-- /C++ -->

`materialSurface` then changes what the glass or cloth starts from, and `lit` holds the result with what shows through it.

### Move the surface

Add a third function to move vertices on the GPU, for waves, cloth in the wind or a pulse.

```hlsl
// parameters: x = height, y = radians per unit, z = radians per second, w = phase.
// Lengths are in the mesh's own units, the units of its file.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    v.position.y += i.parameters.x * sin(i.parameters.y * i.position.x - i.parameters.z * i.time + i.parameters.w);
}
```

Declare on the material how far it can move a vertex. In TypeScript that is `displacement: 0.25` beside `shader`.

<!-- C++ -->

In C++ also stage it with `VERTEX`.

```cmake
raysynapse_stage_material(my_player NAME waves SOURCE shaders/waves.slang VERTEX)
```

```cpp
material.shader = 0;
material.parameters = {.25f, 3.1416f, 3, 0};
material.displacement = .25f; // In mesh units, like the function. Culling and shadows grow by it.
```

<!-- /C++ -->

- **Units.** The function and `Material::displacement` use the units of the mesh, before the draw's world transform. For a model drawn at a scale of 0.01 divide lengths in metres by 0.01, as the [starter's looks.hpp](../examples/starter/template/looks.hpp) does.
- **Keep the surface closed.** Derive the offset from `position`, `time` and `parameters` only. An offset along `normal` or from `uv` opens a crack at every hard edge and seam.
- **Keep the normal yourself.** The engine does not recompute it. [wobble.slang](../examples/starter/template/shaders/wobble.slang) turns it with the shape.
- **Every pass sees the same shape.** The function runs after skinning and morphs, and shadows follow it.

| `MaterialVertexInput` | Meaning |
| --- | --- |
| `position`, `normal`, `tangent` | Mesh space in mesh units, after skinning, morphs and the posed GPU skin. `tangent.w` is the handedness |
| `uv`, `color` | Texture coordinate and vertex colour. The colour is the authored one even when motion is packed into it |
| `parameters` | Your four numbers, as in the other two functions |
| `time` | `ViewInput::time` in seconds. A 32-bit float steps by about 1 ms after 2 hours and 8 ms after 18 hours. Keep it small: wrap it at a period of your motion, or pass the time since the effect started |
| `origin` | World position of the draw's origin, to vary the motion between copies |

## Cost

- **Programs.** Saving a shader or showing a new one in the browser can take over two seconds. Include a model using it at startup.
- **Fixed materials.** If `shader`, `blend` and `doubleSided` stay fixed, set `Quality::fixedMaterials`. The [browser](progress.md#start-a-later-visit-sooner) compiles and stores only visible combinations. [Native Vulkan](../raysynapse/device/vulkan/scene-programs.cpp) creates pipelines on first use, which can stall. Stage every shader.
- **Looking behind.** A view that shows such a surface copies its solid scene once. [Glass](surfaces.md#glass-cloth-and-brushed-metal) shares the copy. It takes 30 MB at 1920 × 1080. `behind` reads a few pixels, `behindAlong` some 20, up to 230 behind objects. In a lake over half the picture that adds 1.6 to 2.5 ms. [Measurements](progress.md#look-behind-a-surface).
- **Lobes.** With `LOBES` a browser loads about 0.2 MB more for each shader, and as much again with light probes.
- **TypeScript.** The first shader adds about 40 kB to the download, compressed, and each more about 10.
- **Holes.** The GPU skips the hidden parts of a surface before your shader runs, unless its file or one it includes says `discard`. To keep this, cut holes with `s.alpha` and set `cutoff` on the material. In the browser this covers materials without a `cutoff`, on Apple and NVIDIA GPUs, and on Apple GPUs only shaders without a vertex function. [Measurements](progress.md#skip-hidden-surfaces-with-your-own-shaders).
- **Shadow pages.** Cached shadow pages redraw when the parameters, material factors or map indices change. Maps replaced with `setMaterialMaps` redraw them too.
- **Moving surfaces.** A moving draw runs the function twice in the camera pass and once in each shadow pass. While its time or parameters change, the shadow pages around it redraw every frame.

## Limits

- **Photometric raster Pipeline only.** The forward `Device` draws the stock surface in its rest shape.
- **Unsupported combinations.** The Pipeline rejects `Quality::shaders` together with ray tracing, the sky atmosphere, sample-rate cutouts, joint filtering or the experimental lighting options. `Quality::computeBend` cannot be combined with a moving shader. The message names the conflict.
- **Names** take lowercase letters, digits and underscores, up to 32 characters. Each shader adds programs for every pass, so merge looks that differ only in a parameter.
- **Reserved name.** `terrain_layers` is the engine's [terrain layer program](terrain.md#layers). Stage it with `raysynapse_stage_terrain_layers`.
- **Lobes.** Without `LOBES`, or its line in TypeScript, your shader draws alone, without the glass or sheen of its material. With it, [skin](skin.md) gets the softer edge and never the blur, an [iris](eyes.md) keeps its own colour, and a [coat with its own roughness](surfaces.md#car-paint-and-lacquer) keeps its own smooth surface, whatever normal your shader sets. Such a shader cannot read `Quality::hostPictures`.
- **Only the solid scene lies behind.** `behind` finds solid surfaces and the fire behind them, not glass, smoke in front or other blended surfaces. A blended surface and glass find a solid one that looks behind itself. Two solid ones do not find each other.
- **What the picture does not show is a guess.** Behind an object and past the edge of the picture the ground goes on from what shows beside. Thin lines or dark patches can stay.
- **Mirrored views.** In a [flat mirror](reflections.md) a solid surface draws as if nothing lay behind it, and a blended one is left out.
- **Shadow passes have no view direction.** For a hole that follows the player use [cutaways](cutaways.md).
- **Fine normal maps.** Very fine maps can sparkle more than on the stock surface. `Effects::filterNormals` softens them.
- **Picking uses the rest shape.** So do [`game::Picker`](gameplay.md) and the CPU bounds. For a hit that follows the surface, compute the same offset on the CPU.
- **Animated texture coordinates** have no separate geometric velocity.

## When it fails

| Message | What to do |
| --- | --- |
| An include changed while compiling | Finish saving and rerun `npx raysynapse shaders`. The previous `shaders.json` remains usable |
| A compiler error in your `.slang` file | Fix the named line and rerun `npx raysynapse shaders`. The player keeps its last linked shaders and the command preserves the previous `shaders.json`. When the project has `node_modules`, retries reuse successful programs whose shader and local includes are unchanged |
| A C++ player still shows an old material after an edit | Run `cmake --build <build-dir> --target my_player`, then restart the player or reload the page. A successful rebuild removes obsolete material markers and programs. Give each native player its own shader directory |
| "The surface shaders were compiled for another version" | Run `npx raysynapse shaders` again after an update of the package |
| "... asks for the surface shader ..., which this game does not have" | Correct the name in `material.shader`, or compile the new file |
| A shader file is missing at startup | Add `raysynapse_stage_material` with the same name and rebuild. For compact or hard shadow pages also list the filter and call `raysynapse_stage_page_filters` |
| "Material shader index is outside Quality::shaders" | Use -1 or an index into `Quality::shaders` |
| "Material::displacement of ... must be from 0 to 10000 mesh units" | Declare the reach of `materialVertex` in mesh units, 0 or more |
| "Material::displacement of ... is not finite in world space" | The reach times the draw's scale overflows. Use a smaller scale or reach |
| "Quality::computeBend cannot be combined with host shader ..." | Turn off `computeBend` or stage the shader without `VERTEX` |
| A CMake warning that the source defines `materialVertex` | Add `VERTEX` to `raysynapse_stage_material`. Without it the function is not run |
| A CMake error that the source has no `materialVertex` | Define the function, or remove `VERTEX` |

- **The glass is solid or the velvet is flat.** Stage the shader with `LOBES` and set `Quality::lobes`.
- **The water is black.** Nothing solid lies behind it, or the shader multiplies by a distance of `BEHIND_FAR`. Give the lake a bed.
- **The ground under the water is dark.** The water throws a shadow. Set `blend` on its material.
- **A moving surface pops out of view or loses its shadow.** It moves further than `Material::displacement` declares, which is a host error. Declare more.
- **After a teleport or a time jump.** Set `ViewInput::cut`. When a material jumps, change the history stamp of its surface.
- **Turn it off.** Leave `Quality::shaders` empty. The output is then identical to a build without it.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#your-own-shaders)
