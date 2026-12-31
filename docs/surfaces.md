# Glass, cloth and car paint

Give a surface what plain paint cannot show: glass that bends the view behind it, a soft rim on velvet, highlights that stretch along brushed metal, and a clear coat over car paint or lacquer. A model from Blender brings them along, and the same materials draw on Direct3D 12 and WebGPU.

## Turn it on

**Glass, sheen, anisotropy and clear coat follow the model** on every tier. In `raster.hpp` leave `switchQuality = false`. Load a GLB with one of them. Keep `engine_stage_lobes(game)` in CMake. In your loop set `q.lobes = true;`. For a plain draw set `fx.disableLobes = true;`. A [reflective floor](reflections.md) can share the glass build. Compare with `fx.reflections = 0;` to isolate the reflected highlight.

Supply the floor in `q.reflectionPlanes` to retain off-screen objects behind the glass. Check a lit lens in motion for bright flecks.

### Glass, cloth and brushed metal

In code, set `Material::lobes` ([MaterialLobes](../engine/render/lobes.hpp)) and draw in a photometric raster Pipeline with `Quality::lobes = true`. Every field starts neutral, so a material that leaves it alone draws exactly as before.

```cpp
auto glass = b.material({.name = "bottle", .base = {0.9f, 1, 0.95f, 1}, .roughness = .05f,
                         .lobes = {.transmission = 1, .ior = 1.5f, .thickness = .02f,
                                   .attenuationColour = {.4f, .8f, .5f}, .attenuationDistance = .05f}});
auto velvet = b.material({.name = "cushion", .base = {.3f, .02f, .08f, 1}, .roughness = .9f,
                          .lobes = {.sheenColour = {1, .4f, .6f}, .sheenRoughness = .4f}});
auto steel = b.material({.name = "pot", .base = {.9f, .9f, .9f, 1}, .roughness = .35f, .metallic = 1,
                         .lobes = {.anisotropy = .8f, .anisotropyRotation = 0}});
```

| Field | Default | Meaning |
|---|---|---|
| `transmission` | 0 | Fraction of the dielectric base that lets light through, 0–1. The base colour tints it |
| `ior` | 1.5 | Index of refraction, 1–5. 1.5 is the stock 4% reflectance |
| `thickness` | 0 | Mesh units along the normal, 0–1000, scaled by the node. 0 is a thin wall that does not bend the view |
| `attenuationColour`, `attenuationDistance` | white, infinite | Light that travels the distance in metres inside turns to the linear colour (Beer–Lambert) |
| `sheenColour`, `sheenRoughness` | black, 0 | Linear colour and roughness, each 0–1, of a soft rim on cloth |
| `specular`, `specularColour` | 1, white | Strength and linear tint of the dielectric reflectance, each 0–1 |
| `anisotropy`, `anisotropyRotation` | 0, 0 | Strength 0–1 and radians from the mesh tangent. Highlights stretch along the direction |

Each lobe can also take a map: a scene texture index in `MaterialLobes`, `-1` for none, sampled with the material's UVs and multiplied into the factor as glTF defines it.

| Map | Channels | Texture |
|---|---|---|
| `transmissionMap` | red | linear |
| `sheenColourMap` | RGB | sRGB |
| `sheenRoughnessMap` | alpha | linear |
| `specularMap` | alpha | linear |
| `specularColourMap` | RGB | sRGB |
| `anisotropyMap` | red and green: direction in the tangent frame, 0.5 is zero. Blue: strength | linear |

glTF files carry lobes as `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` and `_anisotropy`, and the [importers](engineering/import-report.md) read them. The library brush (`materials::Surface::anisotropy`) is not a lobe and stays the stock brush. The [model viewer](../examples/model-viewer/README.md) draws them at Cinematic when a model uses them.

### Car paint and lacquer

`Material::coat` lays a clear coat over any surface. On its own it is a little glossier than the surface below and shares its bumps. Give it a roughness of its own and it becomes a smooth layer: sharp reflections over metal flakes, varnish over wood grain, a wet film over skin or stone.

```cpp
auto paint = b.material({.name = "paint", .base = {.55f, .02f, .02f, 1}, .roughness = .5f, .metallic = .6f,
                         .coat = 1, .lobes = {.coatRoughness = .05f}});
```

| Field | Default | Meaning |
|---|---|---|
| `Material::coat` | −1, off | Strength of the coat, 0–1 |
| `coatRoughness` | −1 | Roughness of the coat, 0–1, on the smooth normal of the mesh. −1 follows the base and its normal map |
| `coatNormalScale` | 1 | Strength of the coat's own normal map |

| Map | Channels | Texture |
|---|---|---|
| `coatMap` | red: strength | linear |
| `coatRoughnessMap` | green: roughness | linear |
| `coatNormalMap` | tangent-space normal, for orange peel or drops | linear |

It draws with lamps, the sun, the environment and [screen reflections](reflections.md). A glTF file carries it as `KHR_materials_clearcoat` with the same three maps, and the importers read it. In a [material library](../engine/materials/README.md#surface-contract) set `coat` and `coatRoughness`.

## Cost

When a pane blurs the scene behind it, the renderer blends the two nearest image levels explicitly. This costs a second texture sample at fractional levels. The copy can include smoke behind a pane and ordinary blends drawn before that smoke. Surfaces that sample the copy draw later. Each depth-writing pane updates the depth used for the remaining smoke.

- **Lobes keep a scene copy** of `8 × width × height × 4/3` bytes, about 10.7 bytes per pixel and 16 MiB at 1672 × 941, whether or not a surface is transmissive. Direct3D 12 shares one between views and WebGPU keeps one per view and display target. The copy runs only in frames that draw a transmissive surface. Sheen, specular and anisotropy cost no measurable time.
- **A clear coat** adds one highlight per light and one environment lookup, only on the materials that have one.
- **Lobe maps** add up to nine textures per material. On WebGPU the lobed pass uses three bind groups, up to 16 sampled textures and up to 5 storage buffers.
- **First glass in a running game.** Saving the first lobed model into a running starter restarts its renderer once, as a shader save does.

## Limits

- **Lobes draw only in a photometric raster Pipeline.** Elsewhere, and with `Effects::disableLobes`, the stock surface draws: brushed metal keeps its stretched highlight, glass is opaque with a full shadow, and sheen and specular are ignored. Ray tracing does not see the lobes.
- **Glass shares a scene copy.** It cannot show another layer of refraction or guarantee visibility of blended surfaces behind it. An ordinary blend can enter the copy when it precedes a plume and can safely draw before the pane. Smoke boxes sort by their centres, so a box straddling a pane may lose the part behind the pane. A box between overlapping panes uses the farther pane's depth and can be missing from the nearer pane's copy. It bends the view by one screen offset of at most an eighth of the view (`lobes::maxScreenOffset`).
- **Glass casts a full shadow or none.** Its strength is `1 − transmission × (1 − metallic)`. Below 0.5 it casts none. Shadows ignore colour, attenuation and maps. For a window that shadows its frame but not its pane, give the frame and the glass two materials.

![Shadow pages (left) and sun cascades (right), 3× crops at the kit-check yard camera, about 10 m away. Top: the removed partial shadow of two casters of strength 0.5. Bottom: the binary rule, a caster of strength 0.55 (left) casts a full shadow and one of 0.45 (right) none](lobe-shadows.png)

- **On a Windows computer that draws with its processor** (`--software`) and has shadow pages, skin, glass, cloth, hair and lacquer draw as plain surfaces. The log says so and `pipeline.plainLobes()` is true. No graphics card needs this.
- **Without `Quality::lobes`** a coat follows the surface below it, as it does when `coatRoughness` is −1.
- **A coat's maps have less room in a browser and on Vulkan.** Direct3D 12 always draws them. The other two draw the coat evenly, with its own roughness and strength, when its strength and roughness maps differ in size or format, or when another material of the scene has such a pair of sheen or specular maps. `pipeline.coatMapsLimited()` tells you. Save each pair at one size to keep the maps.
- **Incompatible settings.** Lobes require photometric raster without the atmosphere, sample cutouts, directional refinement, joint filtering, differential motion, separate coverage, a second raster profile, compact or hard page filters, live material maps or compute bends. [Supplied indirect light](indirect-light.md) can stay on. See the [compatibility table](game-api.md#which-features-work-together).
- **Skin and wax** have [their own guide](skin.md). A material is glass or skin, never both. So do [eyes](eyes.md), whose iris lies behind a cornea, and [hair](hair.md), which has strands.
- **Shader slots.** Lobes take one of the 16 host shader slots. A material with your own surface shader keeps its lobes when that shader is [staged with `LOBES`](shaders.md#keep-glass-cloth-and-lacquer), and else draws without them.
- **Glass takes no [ambient occlusion](ambient-occlusion.md).** What shows through it keeps its own shade. Paint, cloth and brushed metal darken in a crease like any other surface.
- **Lobe and coat maps from files** draw on the UV set of the base colour without a texture transform, except in the model viewer. The thickness map is not drawn.

## When it fails

| Message | What to do |
|---|---|
| `Material 'bottle': the forward Device does not draw MaterialLobes::transmission. Use a Pipeline with Quality::lobes` | Draw lobed materials in a photometric Pipeline |
| `Material 'bottle': invalid MaterialLobes::ior` | Bring the named field into its range |
| `Material 'paint': invalid MaterialLobes::coatRoughness (coat maps need a coat with its own roughness, 0-1)` | A coat takes maps once it has a surface of its own. Set `coatRoughness` |
| `Material 'Velvet': MaterialLobes::sheenColourMap is not a scene texture` | Use a scene texture index or -1 |
| The scene compiler refuses a map, naming the material and the map | A transmission, direction or coat map shares an image with a colour map. Give it its own image |
| `Quality::lobes` throws naming another setting | Turn one of the two off |
| A WebGPU device is refused, naming `Quality::lobes` and three limits | The device has fewer than 16 textures, 8 storage buffers or 4 bind groups |

- **Turn lobes off.** Set `fx.disableLobes = true;` for a plain draw, or leave `Quality::lobes` off.

[Compiled example](../examples/meridian/main.cpp) · [See it on a car](../examples/worlds/flats.md) · [How this was measured](engineering/measurements.md#meshes-154) · [How it works](engineering/how-it-works.md#meshes-and-materials)
