# Give a mesh a material

**Glass, sheen and anisotropy follow the model** on Medium and High. No tier edit is needed in `raster.hpp`. Leave `switchQuality = false` and load a GLB with transmission, sheen or anisotropy. Low uses plain surfaces to avoid the extra shading. Transmission casts a binary shadow at 0.5. Keep `engine_stage_lobes(game)` in CMake. In your loop set `q.lobes = true;` and `fx.disableLobes = false;`. Use `fx.disableLobes = true;` for a plain draw. Avoid reflections and supplied indirect surfaces in that Pipeline.

**Live map overrides are off** because the starter needs scene edits and the renderer refuses overrides on that path. There is no tier entry in `raster.hpp`. Enable `ENGINE_MATERIAL_MAPS` at build time and set `q.materialMaps = true;` in `prepared`. Use `pipeline.setMaterialMaps(maps);` with your own fixed scene. There is no Effects field. Keep `engine_stage_photometric(game)`, use [one profile](choose.md#one-profile-without-material-hooks) and omit render targets and lobes. Use ordinary imports for a game that edits its scene.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Build a surface from your own triangles, [a primitive](primitives.md) or [a path](paths.md). [MeshBuilder](../engine/render/mesh.hpp) registers the geometry once. Each placement can have its own material, transform, parent and visibility. This C++23 API is part of `engine::render` and needs only GLM.

## Make a two-tone kite

Save this as `main.cpp`. The kite has two faces. Make one copper and the other blue. A second kite uses the same four vertices with one finish. Expect `4 vertices, 3 draws, picked copper` without opening a window.

```cpp
#include <engine/render/mesh.hpp>
#include <engine/render/renderer.hpp>
#include <array>
#include <iostream>

namespace r = engine::render;

int main() {
    r::MeshBuilder b;
    const glm::vec3 corners[] = {{0,1,0}, {-.6f,0,0}, {0,-1.2f,0}, {.6f,0,0}};
    const std::uint32_t faces[] = {0,1,2, 0,2,3};
    const std::uint32_t counts[] = {3,3};
    auto kite = b.geometry(r::triangles(corners, faces), counts);
    auto copper = b.material({.name="copper", .base={.96f,.53f,.36f,1},
                              .roughness=.3f, .metallic=1});
    auto blue = b.material({.name="blue", .base={.03f,.12f,.85f,1}});
    b.mesh(kite, std::array{copper, blue});
    b.mesh(kite, blue, glm::translate(glm::mat4(1), {1.5f,0,0}));

    auto scene = b.finish();
    r::Renderer<> renderer(scene);
    r::Perspective camera{{0,0,4},{0,0,-1},1.f,1.f,.1f,20.f};
    const auto& frame = renderer.prepare({.camera=camera, .width=512, .height=512});
    std::cout << scene.vertices.size() << " vertices, " << frame.opaque.size() << " draws";
    if (auto ray = camera.ray(.45f,.5f))
        if (auto hit = r::raycast(scene,*ray))
            std::cout << ", picked " << scene.materials[scene.draws[hit->draw].material].name;
    std::cout << '\n';
}
```

In a new application, copy [engine/](../engine/README.md) beside `main.cpp`. Save this as `CMakeLists.txt` in the same folder.

```cmake
cmake_minimum_required(VERSION 3.28)
project(MeshDemo LANGUAGES CXX)
add_subdirectory(engine)
add_executable(kite main.cpp)
target_link_libraries(kite PRIVATE engine::render)
```

With Ninja and a C++23 developer shell, run these commands. On Windows run `./build/kite.exe` in the final step. CMake downloads pinned GLM on first configure.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/kite
```

For a complete example on screen, explore [Pocket Cosmos](../examples/model-viewer/orrery.hpp). To draw the kite, pass the same finished scene to the [hardware device](../engine/device/README.md). The host supplies the window or canvas, camera and lighting. Keep the scene alive while the renderer and device use it.

## Choose a surface

- `triangles(positions, indices, uv, colors)` accepts spans. Use counterclockwise faces as seen from outside. Omit the indices to make each three consecutive positions a separate face. Supply one UV and linear RGBA per position or omit either for zero UVs and white. The function copies the input.
- With indexed data, larger adjacent faces contribute more to shared normals. Duplicate vertices at sharp edges, UV seams and mirrored UV islands. Use `recomputeFrames(geometry)` after editing positions or UVs. It rejects zero-area faces, unreferenced vertices and normals that cancel. Missing or collapsed UVs get a perpendicular tangent. Use real UVs for normal mapping.
- Already have [Vertex](../engine/render/scene.hpp) data? Supply `Geometry{vertices, indices}` to preserve authored normals and tangents. Use unit perpendicular vectors and tangent W of +1 or −1. Keep tangents matched to your baking tool for MikkTSpace maps. Local positions and UVs must be finite with absolute values up to 10¹².
- For one placement, call `b.mesh(geometry, material)`. For many, reuse the handle from `b.geometry(std::move(geometry))`. The optional second argument lists consecutive **index counts**, each a positive multiple of three. They must cover the entire buffer once. Supply one material per section for separate draws or a single material to draw everything together.

## Paint and texture

Pass [Material](../engine/render/material.hpp) to `b.material`. Use linear base RGBA, vertex colour, metallic, roughness, coat, reflection and alpha cutoff in [0, 1]. The default coat sentinel −1 disables coating. Emissive RGB accepts [0, 65504]. Normal scale accepts [0, 8]. Set `blend` for sorted straight alpha, `doubleSided` to show backs or `wireframe` for edges. Set `unlit = true` to skip lighting and show the base colour plus emission under the current exposure and display settings. For named presets or brushed finishes, see [material policies](../engine/materials/README.md).

Add textures before their materials. Keep raw map slots at −1 and bind the builder's texture handles in the second argument. Try this before finishing the scene.

```cpp
auto swatch = b.texture({"ink", 1, 1, 1, r::Format::srgb8, {12, 72, 196, 255}});
auto ink = b.material({.name="ink", .roughness=.65f}, {.albedo=swatch});
b.mesh(kite, ink, glm::translate(glm::mat4(1), {-1.5f,0,0}));
```

Supply tightly packed mips in descending size, one or more levels. Use sRGB8 or sRGB BC7 for albedo. Use linear RGBA8, RGBA16F or BC7 for normal and ORM (occlusion, roughness, metallic). BC7 needs base dimensions divisible by four and device support. Use RGBA8 for a portable fallback. The alpha of the ORM map scales the material's emission, so a glow can follow a pattern. Write 255 there for an even glow. A material without an ORM map glows evenly. The builder checks dimensions up to 16,384 per axis, mip lengths and format, with a 512 MiB limit per texture. Your device may have lower limits. See [asset preparation](../engine/assets/README.md) for image import.

## Glass, cloth and brushed metal

Set `Material::lobes` ([MaterialLobes](../engine/render/lobes.hpp)) for glass, velvet, a tinted window or a brushed pot. Every field starts neutral, so a material that leaves it alone draws exactly as before.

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

Turn them on in a photometric raster Pipeline with `Quality::lobes = true` and `engine_stage_lobes(game)` in CMake. Without it the stock surface draws: brushed metal keeps its stretched highlight, glass is opaque and casts a full shadow, and sheen and specular are ignored. The forward Device refuses a material with transmission, a changed `ior`, sheen or specular, naming the material and the field, for example `Material 'bottle': the forward Device does not draw MaterialLobes::transmission. Use a Pipeline with Quality::lobes`. It draws glTF anisotropy as the stock brush. The [model viewer](../examples/model-viewer/README.md) turns lobes on at Cinematic and the starter at Medium and High, each only when a model in the scene uses them, because the Pipeline keeps a scene copy while `Quality::lobes` is on. When a saved model brings the first lobed material into a running starter game, the game starts its renderer again once, as it does for a saved shader, and the lobes draw from the next frame.

The library brush (`materials::Surface::anisotropy`) stays the stock brush. A material that only has the brush is not lobed and draws the same pixels with and without `Quality::lobes`. glTF `KHR_materials_anisotropy` is a lobe and uses the glTF roughness stretch.

The Pipeline draws opaque surfaces, copies the HDR image and its view depth to a scene colour with a blurred mip chain, then draws transmissive surfaces from it and finally blended ones. A transmissive surface sees the opaque scene behind it but not other glass or blended surfaces, so smoke behind a window disappears. It refracts with one screen offset, as the [glTF sample viewer](https://github.com/KhronosGroup/glTF-Sample-Renderer) does, so the top of a thick sphere shows what is behind it, not what is beneath. The offset is at most an eighth of the shorter side of the view (`lobes::maxScreenOffset`). Where the lookup would leave the view or land on a surface nearer than the glass, the glass shows the scene directly behind it, unbent. Rougher glass reads a blurrier level. Ray tracing does not see the lobes.

Glass casts a shadow or none, never part of one. Its shadow strength is `1 − transmission × (1 − metallic)`, from the factors. Below 0.5 the surface casts no shadow; from 0.5 up it casts a full one, in the sun map, shadow pages and sun cascades alike. Clear glass casts none, glass with transmission 0.55 none, clear glass with metallic 0.55 a full shadow, and opaque and cloth surfaces a full shadow. A shadow of part strength was drawn by dropping that share of the caster in a pattern of shadow texels; on the page and cascade filters it showed as a hatch and a dot grid that moved with the camera, so it was removed (below). Shadows are not coloured by the base colour, attenuation or a transmission map. Without `Quality::lobes` glass casts a full shadow. For a framed window that shadows its frame but not its pane, give the frame and the glass two materials.

![Shadow pages (left) and sun cascades (right), 3× crops at the kit-check yard camera, about 10 m away. Top: the removed partial shadow of two casters of strength 0.5. Bottom: the binary rule, a caster of strength 0.55 (left) casts a full shadow and one of 0.45 (right) none](lobe-shadows.png)

Sheen softens its light-side terminator as Estevez and Kulla do ([2017](https://blog.selfshadow.com/publications/s2017-shading-course/imageworks/s2017_pbs_imageworks_sheen.pdf), eq. 4), the one non-reciprocal step. glTF anisotropy and the brush keep the stock hard cut where the surface turns from the sun.

With `Quality::lobes` the Pipeline keeps a scene colour of `8 × width × height × 4/3` bytes, whether or not a surface is transmissive. On Direct3D 12 one copy serves every view and display target. It is sized to the largest view, never shrinks, and waits for the GPU to finish when a larger view first needs it to grow. On WebGPU each view and display target has its own copy, made again when that view is resized. At 1672 × 941 one copy is about 16 MiB. The copy runs only in frames that draw a transmissive surface. The copy and mips took about 0.03 ms on an RTX 4090 at 4× samples, measured on spheres. Sheen, specular and anisotropy cost no measurable time in the same test. These are indicative numbers from one machine.

`Quality::lobes` throws, naming both settings, with ray tracing, the atmosphere, sample cutouts, directional refinement, joint filtering, differential motion, separate coverage, a second raster profile, compact or hard page filters, material maps, compute bends, indirect surfaces and screen-space reflections (the lobed shaders have no variants for these last two). Blended and alpha-cutout lobed materials, sun cascades and display targets work, and kit-check runs each of them. It uses one of the 16 host shader slots. A material with a host surface shader draws that shader without its lobes, including a shader that moves vertices, in every pass and its shadow. An invalid value throws `std::invalid_argument` naming the material and the field, for example `Material 'bottle': invalid MaterialLobes::ior`. See the [compatibility table](game-api.md#which-features-work-together).

With [ambient occlusion](ambient-occlusion.md) (`Quality::ambientOcclusion`) lobed surfaces are not occluded: the lobe programs have no occlusion term, so glass, cloth and brushed metal keep their sky and bounce light in a crease while stock surfaces beside them darken as before. A blended surface drawn after glass is occluded as it is without the glass. Kit-check `--lobes` checks the three on both backends.

Each lobe can also take a map, a scene texture index in `MaterialLobes` (`-1` for none), sampled with the material's UVs and multiplied into the factor as glTF defines it: `transmissionMap` red, `sheenColourMap` RGB in sRGB, `sheenRoughnessMap` alpha, `specularMap` alpha, `specularColourMap` RGB in sRGB, and `anisotropyMap` red and green as a direction in the tangent frame (0.5 is zero) and blue as strength. Give colour maps an sRGB texture and the others a linear one. A map index outside the scene throws naming the material and the map, for example `Material 'Velvet': MaterialLobes::sheenColourMap is not a scene texture`. Shadows still use the factors.

With `Quality::lobes` Direct3D 12 keeps the six maps separate, for nine descriptors per material. WebGPU puts the scene copy at binding 18 in group 0. Group 1 holds the base maps and group 2 holds the lobes. WebGPU combines sheen roughness with sheen colour and specular strength with specular colour. The scalar goes into linear alpha at each mip. RGB keeps its original transfer function. Map IDs and files stay unchanged.

Packing requires RGBA8 or sRGB8 maps with matching dimensions and mip counts within each pair. A missing channel gets white. Each distinct nonempty pair costs one extra four-byte-per-texel upload with its mip chain, alongside the original maps. The renderer reuses it until either input is replaced. If a pair cannot be packed, the scene uses six independent lobe maps, preserving both footprints. Both shader layouts are prepared by `engine_stage_lobes` on WebGPU. A scene edit can select either without recompilation. The lobed pass uses three bind groups and samples 12 textures with pages or 11 without. The independent layout requires 14 or 13 respectively. The pass also reads 4 storage buffers per stage with shadow pages and 3 without, one more of each with ambient occlusion (its field). Fog and GPU skinning add none: the fog's buffer is always in the layout, and skinning runs in a compute pass of its own. WebGPU guarantees 16 textures, 8 storage buffers and 4 bind groups. A device created below any of the three is refused naming `Quality::lobes` and the three limits. A missing map binds white, or for the direction a 1 × 1 half-float map that leaves the factors unchanged; the Pipeline adds both to the scene once. Each scene edit makes the lobed materials' map bind groups on WebGPU again.

glTF files carry these as `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` and `_anisotropy`. The [importers](engineering/import-report.md) read the factors and the transmission, sheen, specular and anisotropy maps. The engine scene compiler (`compileScene`) draws a map on UV0 without a texture transform, as it requires for the base colour, and refuses a transmission or direction map that shares an image with a colour map, naming the material and the map. The rig compiler (`compileRig`, which the starter uses) draws a map on UV0 without a transform too, so a skinned cloth character keeps its sheen colour and direction maps; it stores a map in sRGB for the sheen and specular colours and in linear for the others, a separate copy when one image serves both. The model viewer draws a map on the material's UV set and transform. Any other map and the thickness map are listed and not drawn: the factor draws across the material. A `Stage` and `render::append` move lobe maps with the model's textures, as they move the colour map. A scene pack or rig stores the lobes as the optional `LOBE` chunk of its `SCENE002` extension table ([layout](../engine/assets/README.md#material-lobes-the-lobe-chunk)). A reader without it skips the chunk and draws the base material; version 1 packs never carry lobes.

In [volumetric fog](fog.md) and with `Lighting::fogDensity` the scene copy holds the fog in front of the opaque surfaces, and the glass surface adds the fog in front of itself, so the glass passes the copy minus that front fog: what is seen through clear glass matches the fogged scene without it. kit-check compares a fogged terrain through a clear pane (transmission 1, specular 0, roughness 0) with the frame without the pane: within 1 code on both backends, with volumetric fog at 1 and 4 samples, with the sun map, cascades and a point light's shadow pages, and with `fogDensity`. Adding the front fog twice missed by 27 codes with volumetric fog and by 28 with `fogDensity`. The distance fog is not added to the clear colour, so where clear glass is in front of the sky and the fog is brighter than the sky in a channel, that channel is darker through the glass.

With GPU skinning (a Stage with `Skin::gpu` and `Quality::skinning = stage.skinning()`) a posed character's own materials can be glass, cloth or brushed metal, and lobed models beside it draw as elsewhere. The skinning shader writes the posed vertices that every program reads, and the lobe factors travel with each draw's instance, so the colour, light and shadow programs see both. kit-check poses the starter robot on the GPU, gives its body transmission 1 and its trim sheen, and compares them with a static copy posed on the CPU at three poses: they match to the byte on both backends. The glass body casts no shadow and the sheen trim a full one, following the pose on the sun map, pages and cascades. The character beside a clear pane, a sheen sphere and an anisotropic sphere is unchanged by turning lobes on, at 1 and 4 samples with the sun map and cascades. [Hills](../examples/hills/README.md) shows a glass pane beside its GPU-posed robot with `HILLS=glass`.

On [textured terrain](terrain.md#layers) lobed meshes and glass draw in the same pass as the layers. Lobes on a terrain layer are refused naming the layer and `Material::lobes`. On WebGPU each program binds its own group 2 before drawing. The copy stays in group 0. On D3D12 the Pipeline restores the copy in the `MAPS` table after a layered run. kit-check draws spheres with sheen and anisotropy on a layered terrain and glass in front of it, terrain first and lobed first, at 1 and 4 samples, with the sun map and with cascades.

The scene stores colour at the view's pre-exposure (see [exposure](exposure.md)), and the scene copy holds the same values, so glass adds what is behind it without exposing it again. Glass shows the scene behind it at the same brightness as the uncovered scene at every exposure, with automatic exposure and with HDR output; kit-check checks gains of 0.5, 1 and 2 against the CPU, and glass that skipped the gain misses by 25 to 32 codes. The [bloom pyramid](finish.md#bloom-pyramid) reads the resolved image after the transmissive and blended surfaces. Glass and sheen add no light that is not in the scene or the sun: transmission passes at most the copied scene, and sheen peaks below the stock specular highlight. The pyramid has no firefly filter, so a bright refracted highlight spreads as the same highlight would without glass.

## Place, animate and pick

- `auto parent = b.group(local)` adds a transform without a draw. Both `group(local, parent, name)` and `mesh(shape, material, local, parent, name)` default to identity, no parent and an empty name. Use invertible, orientation-preserving affine matrices with finite inverse and entries up to 10¹² in absolute value, including the composed world matrix. Bake reflections into vertices, winding and tangent frames.
- `b.finish()` transfers ownership and resets the builder. Keep the returned node ID from `mesh` or `group`. Set `scene.nodes[id.index()].local` and call `scene.updateWorld()` after changing transforms. Set `visible = false` on a parent to hide its subtree. Scene node, material and texture indices remain valid in that scene. Geometry handles are for construction only. Rebuild the renderer and device for topology changes.
- `camera.ray(u,v)` starts at the near plane and ends at the far plane. Screen coordinates go from (0,0) at top left to (1,1) at bottom right. `raycast` returns the closest visible CPU triangle or an empty optional. Hits contain draw index, triangle within the draw, distance from the ray origin, world position, geometric normal facing the ray origin, barycentric weights and UV. Exact ties favour the first draw and triangle. Picking respects sidedness and parent visibility. It treats wireframes and alpha as solid faces and ignores shader displacement and custom visibility policies. It scans draw bounds, then the triangles in candidate draws. For large scenes, use a spatial index for frequent queries.

## Cost and recovery

Call `b.reserve(nodes, draws)` to preallocate a large batch. Registration validates every vertex and index and caches per-section bounds. Each later placement costs one node and one draw per selected section with no extra vertex or index storage. For adjacent copies using the same geometry and material, try `scene.instanceRuns = true` **before** renderer and device creation. It preserves opaque submission order. Compare against the default front-to-back path for your scene.

The builder allows 65,536 each of nodes, draws and registered geometries, 16,384 materials, 4,096 textures, 16 million vertices and 96 million stored indices. Validation throws `std::invalid_argument` before committing a failed operation. Correct the data and retry, using handles from the same builder since the last finish. Recreate any input you moved. An empty scene is valid for CPU assembly. Register visible geometry before creating a hardware player.

Run `make core` and `ctest --test-dir out/core -R engine-mesh-tests -V`. The [test](../engine/render/mesh-tests.cpp) places 4,096 quads in alternating trials. Shared geometry stores 280 bytes versus 1,146,880 bytes for independent copies. The timings cover CPU assembly through finish. Byte counts exclude capacity and node and draw records. Measure hardware frame cost separately.

## Cost

Lobes reserve a mipmapped scene copy, about 10.7 bytes per pixel.

## Limits

Glass shadows are binary at 0.5. Lobes skip ambient occlusion and cannot share screen reflections or indirect panels. Use plain materials on Low.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#meshes-154)

### Implementation notes

[Technical notes](engineering/measurements.md#meshes-154)
