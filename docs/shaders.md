# Write your own surface shader

Change how a mesh looks with one Slang file. The stock lights, shadows, fog and display stay in place. A hole you cut in the surface also appears in its shadow. This works in the photometric raster [Pipeline](../engine/device/README.md) on Direct3D 12 and WebGPU without changes to the engine.

The [starter project](../examples/starter/README.md) has a [toon](../examples/starter/template/shaders/toon.slang) and a [dissolve](../examples/starter/template/shaders/dissolve.slang) shader running on your own model.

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
- Every shader adds its own GPU programs. With `shadowPages`, `engine_stage_material` compiles the soft filter. If you set `Quality::pageFilter` to another one, name it, for example `FILTERS compact` or `FILTERS soft compact hard`, and also call `engine_stage_page_filters(my_player)` for the stock surfaces.
- `Effects::filterNormals` still softens fine normal maps, but the extra pass that averages sun highlights inside a pixel runs only on the stock surface. Very fine maps can sparkle more.
- Vertices do not move. Deform a mesh with [skinning](skinning.md) or [edit its vertices](streaming.md).

## Where it does not apply

A material with both `shader` and [lobes](meshes.md#glass-cloth-and-brushed-metal) draws your shader without its glass, sheen or specular, so a game can switch a cloth or glass model to a host look and back. The brush direction in `Instance.detail.xy` is shared: glTF anisotropy and the library brush both write it, and your shader can read it there. `Quality::lobes` uses one of the 16 shader slots, so a pipeline with lobes takes at most 15 host shaders.

The forward `Device` draws the stock surface and ignores `shader`. The Pipeline rejects `Quality::shaders` together with ray tracing, the sky atmosphere, sample-rate cutouts, joint filtering or the experimental lighting options. The message names the conflict. Leave `Quality::shaders` empty to turn the feature off. The output is then identical to a build without it.

| Message | What to do |
| --- | --- |
| A compiler error in your `.slang` file | Fix the named line. The build stops before the player links |
| A shader file is missing at startup | Add `engine_stage_material` with the same name and rebuild. For compact or hard shadow pages also list the filter and call `engine_stage_page_filters` |
| "Use at most 16 host shaders" | Merge related looks and choose between them with a parameter |
| "Material shader index is outside Quality::shaders" | Use -1 or an index into `Quality::shaders` |

[kit-check](../examples/kit-check/README.md) compares these paths on both GPU backends.
