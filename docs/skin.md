# Skin, wax and marble

Let light spread under a surface, as it does in skin. The edge of a shadow turns soft and red, small bumps lose their hard look, and an ear glows when a lamp stands behind it. Wax, marble, milk and leaves use the same settings. It draws on Direct3D 12 and WebGPU.

## Turn it on

**Skin is a material choice.** Set `lobes.scatter` on the material of a face. Medium and High then spread its light in the picture and Low softens the edge of its shadow. In `raster.hpp` leave `q.scatterBlur = scatter;` in `prepared` and keep `raysynapse_stage_scatter(game)` in CMakeLists.txt. In your loop set `q.lobes = q.scatterBlur = true;`. Compare with `fx.scatterBlur = false;`.

### Set up a face

```cpp
auto face = b.material({.name = "face", .base = {.8f, .55f, .42f, 1}, .roughness = .55f,
                        .coat = .3f,                                            // The oil on top: a second, sharper highlight.
                        .lobes = {.coatRoughness = .3f,
                                  .scatter = 1,
                                  .scatterDistance = {.0011f, .0004f, .0002f}}}); // Metres for red, green and blue.
```

| Field | Default | Meaning |
|---|---|---|
| `scatter` | 0, off | Share of the diffuse light that spreads below the surface, 0–1 |
| `scatterDistance` | 0.001 each | How far red, green and blue spread, 0.000001–1 metre. Half of the light leaves within one and a half times that |
| `thickness` | 0 | How thick the body is, in mesh units scaled by the node. Above 0, light from behind shines through, less the thicker it is |
| `scatterMap` | −1 | Linear texture. Red scales `scatter` and green scales `thickness` |

| Material | A start for `scatterDistance` |
|---|---|
| Light skin | 0.0011, 0.0004, 0.0002 |
| Dark skin | 0.0010, 0.0003, 0.00015 |
| Marble | 0.0028, 0.0019, 0.0013 |
| Candle wax, a toy or a stylised face | Three to five times the skin values |

The distances are real metres. A head modelled at ten times its size needs ten times the distance. Keep the colour of the skin in the base colour as before. Paint the red of `scatterMap` black where a beard, a brow or make-up covers the skin.

The oil is a smooth film until you say otherwise, and a smooth film looks like plastic. When the face has a normal map, set `lobes.coatNormalMap` to the same texture. Its pores then break the highlight.

### Let light through the ears

A leaf or a sheet of wax has one `thickness`. A head needs a map, or all of it would glow. One call works it out from the mesh of a loaded model, while the level loads:

```cpp
stage.bakeThickness(model, "face"); // After lobes.scatter and scatterDistance are set.
```

It takes about a second and replaces the `scatterMap` and `thickness` of that material. The texture coordinates of the face must not overlap. Without a Stage, `render::thicknessMap` in `raysynapse/render/thickness.hpp` makes the same texture from vertices and indices.

In a [material library](../raysynapse/materials/README.md#surface-contract) set `scatter`, `scatterDistance` and `thickness`. The [skin recipe](recipes/skin.md) sets up a loaded model.

### See which one drew

`pipeline.scatterMode()` says how the last view drew such surfaces: `none` when it showed none, `edge` for the softer shadow edge and `blur` for the spread light. The starter reports it as `rendering.scatterMode`.

## Cost

- **The blur** runs only in a view that shows such a surface. It draws those surfaces once more in a pass of their own and adds up to 15 small passes over the picture. A face that fills the view costs most, a third of what [Unreal Engine 5.9 takes for it](progress.md#a-face-in-motion-beside-unreal).
- **Moving edges.** D3D12 samples two mip levels per tap and blends depth with light. Vulkan and WebGPU use the sampler for this blend. The [D3D12 pass cost](progress.md#vulkan-diffusion-and-exposure) increased by about 0.01 ms on the tested RTX 4090 at 1620×1080. Restage scattering shaders after updating.
- **Memory.** A view that has shown one keeps about 33 bytes a pixel, 69 MB at 1920 × 1080, or 69 bytes a pixel with four scene samples. A second camera has its own.
- **Without the blur** the softer edge is a few steps in the same shader and takes no memory.
- **`thickness`** adds one shadow lookup for each lamp where the surface turns away from it.
- **A scene without scattering** has no extra pass and no extra image. In a browser the staged programs add to the download.
- **On a laptop** a close-up of a face beside a car [holds 60 frames a second](progress.md#a-face-and-a-car-on-a-macbook-air) at Medium on a MacBook Air. Test on your slowest device.

## Limits

- **The softer edge draws instead** without `Quality::scatterBlur`, with `Effects::scatterBlur` off, on blended materials, in mirrored views, in a render target without [memory for its images](memory.md#keep-memory-for-your-own-work), and in a browser when the [lobe maps of the scene cannot be packed](surfaces.md#limits). It softens the shadow where a surface curves away from the light. It does not soften the edge of a shadow that falls across a face.
- **Low draws the softer edge** in the starter. It has no blur and none of its memory.
- **The sun and the lamps shine through thin parts.** The sky and probe light do not.
- **Thickness does not follow the pose.** It is one value or one map. A thin part takes no shadow from a thing that almost touches its far side.
- **Light does not cross a gap** wider than six times the widest distance in the scene, and than a 500th of the way to the camera. Lips that just touch share their light.
- **Sixteen different distances** in one scene. A further material is blurred like the closest one.
- **Skin or glass.** A material scatters light or transmits it, never both.
- **[Ambient occlusion](ambient-occlusion.md) sees only what is on screen.** It darkens the creases of a face, but bake the shade inside nostrils and ears into the occlusion map.
- **glTF has no agreed setting for skin yet.** The importers list `KHR_materials_diffuse_transmission` and do not draw it. Set skin in code or in a material library.
- **Skin needs [`Quality::lobes`](surfaces.md#limits)** and shares its incompatible settings. The forward Device refuses it by name.

## When it fails

| Message or symptom | What to do |
|---|---|
| `invalid MaterialLobes::scatterDistance` | Give each colour 0.000001 to 1 metre. A colour that does not spread still needs a small value |
| `invalid MaterialLobes::scatter (a material scatters light or transmits it ...)` | Set `scatter` or `transmission` to 0 |
| `invalid MaterialLobes::scatterMap (needs scatter above 0)` | Set `scatter` before you give it a map |
| `Quality::scatterBlur` throws naming `Quality::lobes` | Set both |
| A missing file whose name starts with `scatter` or holds `lobes-scatter` | Add `raysynapse_stage_scatter(game)` and build again |
| `scatterMode()` stays at `edge` | See the first limit |
| The face looks like wax | The distances are too large, or the model is smaller than life |
| The whole head glows with a lamp behind it | It has one `thickness` and no map. Call `bakeThickness` |
| `set lobes.scatter before its scatter map`, or `before you bake its thickness` | Do that first. The message names the material |
| `bakeThickness` changes nothing | The model has no texture coordinates, or the part is thicker than twenty times the distance |

[How it works](engineering/how-it-works.md#skin-wax-and-marble) · [How this was measured](progress.md#spread-light-under-skin) · [See it on a face](../examples/worlds/flats.md)
