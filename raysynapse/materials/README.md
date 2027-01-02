# Materials

Use [`RaySynapse::materials`](library.hpp) to author reusable surface definitions and apply them to an existing [render scene](../render/README.md). C++ hosts need GLM and the standard library. The [JSON adapter](io.hpp), [development editor](editor.hpp) and [glTF collector](from-gltf.mjs) are optional. The same [studio](../sample/main.cpp) exercises the runtime on Direct3D 12 and WebGPU.

To light a room from caller-supplied radiance, try [baking local light and reflection probes](../../docs/local-probes.md) with [probes.hpp](probes.hpp). The volume is independent of your material library.

## Try a finish

Build the [browser studio](../device/README.md#build-the-studio) with `-DRAYSYNAPSE_BUILD_SAMPLE=ON -DRAYSYNAPSE_BUILD_EDITOR=ON`. Serve the resulting `sample/player` directory over localhost and open `/?materials` on a hardware WebGPU browser.

1. Choose **Pigment0**. Set **Red** to `0.12` and press Enter. The left card should darken. Try **Show original** and **Show edits**. Comparison locks editing and keeps the working copy.
2. Open **Texture maps**. Change **Base colour (sRGB)** from **Ink** to **None**. The stripe disappears. **Undo** brings it back. The normal strength, brush angle and alpha cutoff controls become available with a normal map, nonzero anisotropy and mask coverage respectively.
3. Pick a colour with the swatch or type exact linear values. Sliders update live. Emission sliders use a logarithmic scale. A drag makes one history entry. With focus in the panel, Ctrl/Cmd+Z undoes and Ctrl/Cmd+Shift+Z or Ctrl/Cmd+Y redoes. Number fields keep native text undo. **Restore** resets the selected slot. **Reset all** restores the whole scene. History retains the last 64 edits.
4. **Export JSON** downloads `studio.cards.materials.json`. Reset, then **Import** the file to recover the edited result. Import validates the whole library, applies it as one undoable change and reports incompatible files inline. Edits live in memory until reload. No project file changes automatically.

The supplied panel runs on the browser studio's forward view. Native hosts can build their own UI from the same C++ descriptors. A host that fixes GPU bindings disables texture and sidedness changes. Keep both the sample and editor out of production builds.

## Use the runtime

```cmake
set(RAYSYNAPSE_BUILD_MATERIALS ON)
add_subdirectory(raysynapse)
target_link_libraries(my_player PRIVATE RaySynapse::materials)
```

Assume a validated scene with at least two draws sharing material slot 0 and an sRGB texture called `Ink`. Create instances before the renderer and device.

```cpp
#include <raysynapse/materials/library.hpp>

void example(raysynapse::render::Scene& scene, const raysynapse::render::ViewInput& view) {
    namespace mat = raysynapse::materials;
    mat::Library book;
    book.define("Paper", {.base = glm::vec4(mat::linearFromSrgb({.8f, .72f, .6f}), 1),
                          .roughness = .8f, .albedo = "Ink"});
    book.define("Varnish", {.roughness = .28f, .coat = .7f}, "Paper");
    mat::Policy finishes(scene);
    finishes.apply(0, book.resolve("Varnish"));
    const auto brush = finishes.instantiate(1, "Brushed", {
        .anisotropy = .65f, .rotation = 1.57f, .albedo = ""
    });
    finishes.checkBindings();
    raysynapse::render::Renderer<> renderer(scene);
    auto later = mat::Patch{.metallic = .9f}.apply(finishes.read(brush));
    finishes.apply(brush, later, false);
    const auto& packet = renderer.prepare(view, {}, finishes);
    // Submit packet through the host's device before the next prepare().
}
```

- A `Surface` is a value. A `Patch` changes only the supplied fields, including explicit zero, false or empty map names. A library resolves case-sensitive IDs, supports forward references and rejects duplicate IDs, missing parents, cycles or chains over 64 definitions. Call `validateAll()` before publishing a library. Resolution and instancing produce independent values. Reapply a definition to propagate later authoring changes.
- `capture(finishes)` creates a library of complete scene values in memory. `finishes.apply(resolveSlots(finishes, book))` binds every slot by name. To combine several assets, call `book.include(actorLibrary)` before resolving slots. Duplicate IDs reject the entire addition. These operations work without a file parser.
- A `Policy` borrows one scene. Construct it after loading the authored textures and before the first device upload. It indexes image names once and excludes any fallback images the device appends. Keep the scene alive and its topology fixed while preparing frames. Use the same policy for authoring and rendering. Its per-slot table stores precomputed brush axes. No JSON, trigonometry or name lookup runs in `configure`. If a custom policy overrides `configure`, delegate to `materials::Policy::configure` before changing unrelated style fields.
- Apply changes between frames on the render thread. `apply(slot, surface)` and `apply(spanOfAllSlots)` validate names, map formats and factors before writing. A true return means the texture assignments or sidedness changed. Recreate the [device](../device/README.md) before the next draw. Pass `false` as the last argument to forbid rebinding. A rejected change throws and leaves previously bound surfaces intact. Topology changes require a fresh renderer, device and policy.
- Keep material and texture names unique and nonempty. Use stable IDs up to 4096 UTF-8 bytes. Maps reference images already resident in the scene. The host owns texture loading and authoring new images.

## Surface contract

| Field | Default | Meaning |
|---|---|---|
| `base` | `[1,1,1,1]` | Linear RGBA, each 0–1. Multiplies vertex colour and albedo. |
| `emissive` | `[0,0,0]` | Linear RGB radiance, each 0–65504. The alpha of the `orm` map scales it. |
| `roughness`, `metallic` | `1`, `0` | Factors in 0–1 multiplying ORM green and blue. |
| `normalScale` | `1` | Tangent normal XY multiplier, 0–8. |
| `coat` | `0` | Strength in 0–1 of the clear coat. |
| `coatRoughness` | `-1` | Roughness in 0–1 of a coat with its own smooth surface, for car paint and lacquer. -1 follows `roughness`. Needs `Quality::lobes`, and keeps the coat maps of an imported model. |
| `anisotropy`, `rotation` | `0`, `0` | Strength in 0–1 and finite radians from the tangent toward the signed bitangent. The stock brush in `Instance.detail.xy`, drawn the same with and without `Quality::lobes`. It is not glTF `KHR_materials_anisotropy`, which a pack stores in `Material::lobes`. A brush above 0 replaces that glTF anisotropy. At 0 an apply keeps it. |
| `transmission`, `ior` | `0`, `1.5` | Fraction 0–1 of the dielectric base that lets light through, and index of refraction 1–5. |
| `thickness`, `attenuationColour`, `attenuationDistance` | `0`, `[1,1,1]`, `0` | Volume in mesh units 0–1000, linear colour 0–1 reached after the distance in metres. A distance of 0 in JSON means infinite. |
| `sheenColour`, `sheenRoughness` | `[0,0,0]`, `0` | Linear cloth rim colour and its roughness, each 0–1. |
| `specular`, `specularColour` | `1`, `[1,1,1]` | Strength and linear tint of the dielectric reflectance, each 0–1. |
| `scatter`, `scatterDistance` | `0`, `[0.001,0.001,0.001]` | [Skin, wax and marble](../../docs/skin.md). Share 0–1 of the diffuse light that spreads below the surface, and the metres that red, green and blue spread, each 0.000001–1. `thickness` above 0 lets light through from behind. Not together with `transmission`. Keeps the scatter map of the material. |
| `iris`, `irisCentre`, `irisDepth`, `corneaShape`, `pupilPainted`, `pupil`, `limbus` | `0`, `[0.5,0.5]`, `0.61`, `[0.3817,0.0356,0.0401]`, `0.35`, `0`, `0.1` | [Eyes](../../docs/eyes.md). `iris` is the radius of the iris in texture coordinates, 0–0.5, and turns the eye on. The other lengths count in radii of the iris. Set `ior` to 1.336. Not together with `transmission`, `thickness`, `sheenColour` or `specularColour`. |
| `hair`, `hairAcross`, `hairTilt`, `hairRotation` | `0`, `0.3`, `0.035`, `0` | [Hair and fur](../../docs/hair.md). `hair` is the metres in which straight light falls to a third, 0.00001–1, and turns hair on. Then the roughness across a strand 0–1, the tilt of its scales within 0.2 radians and the turn of the strands in the texture. Set `ior` to 1.55. Not together with an eye, skin, glass, cloth, `coatRoughness` or a specular tint. Leaves out `coat` and `anisotropy`. |
| `alpha`, `cutoff` | `"opaque"`, `0.5` | `opaque`, `mask` or `blend`. Mask discards below the 0–1 cutoff. |
| `doubleSided`, `unlit` | `false`, `false` | Disable back-face culling or use base plus emission without direct lighting. |
| `albedo` | `""` | sRGB base colour and linear alpha, sRGB8 or BC7 sRGB. |
| `normal`, `orm` | `""`, `""` | Linear tangent normal and packed occlusion / roughness / metallic, RGBA8, RGBA16F or BC7. Alpha of `orm` is the emission pattern, 1 for an even glow. |

The lobe fields draw in a photometric Pipeline with `Quality::lobes`. Elsewhere the stock surface draws them as described in [glass, cloth and brushed metal](../../docs/surfaces.md#glass-cloth-and-brushed-metal). Lobe fields need format version 2 (`engine.materials.v2`, `engine.material-snapshot.v2`), which the writer always produces; a stock surface writes none of them. A version 1 file that names a lobe field, or a version 3 file, is refused with the field or version in the message. The editor shows the fields under **Glass, cloth and tint** and **Skin and wax**. It locks attenuation without transmission, thickness without transmission or scattering, the distances without scattering, and sheen roughness without a sheen colour.

The default device uses the single packed UV pair. The [ordinary glTF importers](../../docs/engineering/import-report.md#keep-the-right-uv-map) map the material's shared source set to UV0 before collecting the sidecar. Packed occlusion must use that same set. Use white in ORM red when there is no occlusion. [Brush orientation](surface.slang) falls back to isotropic shading for a degenerate tangent. `Instance.detail.xy` holds the brush direction times strength, `.z` the coat and `.w` the unlit flag. These lanes belong to this policy and the corresponding [surface shader](../device/shaders/mesh.slang). Assign different meanings only in matching custom passes. The host retains its existing draw IDs, packed material records and instance stride.

## Save and load libraries

In a disconnected build, point `FETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON` at an extracted 3.12.0 source directory containing `CMakeLists.txt`. `FETCHCONTENT_FULLY_DISCONNECTED=ON` prevents even the manual archive download. If the target is missing, CTest shows both JSON checks as skipped and configuration prints the recovery step.

Enable `RAYSYNAPSE_MATERIAL_JSON` and link `RaySynapse::material-io` for a runtime that reads sidecars. Provide `nlohmann_json::nlohmann_json` or install version 3.12.0. Turning on `RAYSYNAPSE_BUILD_EDITOR` also enables this target and supplies the pinned dependency.

```json
{
  "format": "engine.materials.v2",
  "version": 2,
  "requiredFeatures": [],
  "toolRevision": "raysynapse 0.1.0-alpha.14",
  "project": "studio",
  "scene": "cards",
  "materials": {
    "Paper": { "roughness": 0.7, "doubleSided": true, "albedo": "Ink" },
    "Pigment0": { "extends": "Paper", "base": [1, 0.025, 0.01, 1], "coat": 0.3 },
    "Pigment1": { "extends": "Paper", "base": [0.01, 0.025, 1, 1], "albedo": "" }
  }
}
```

```cpp
#include <raysynapse/materials/io.hpp>

bool load(raysynapse::materials::Policy& finishes, std::string_view text) {
    using namespace raysynapse::materials;
    const auto library = parseLibrary(text, {"studio", "cards"}, "cards.materials.json");
    return finishes.apply(resolveSlots(finishes, library));
}
```

`serializeLibrary(library, scope)` writes `engine.materials.v2` (with `version`, `requiredFeatures` and `toolRevision`) and preserves inheritance. `parseLibrary` reads both `engine.materials.v2` and legacy `engine.materials.v1` files, skips optional per-material `"extensions"` objects on v2 documents, and rejects newer versions (`v3+`) or unknown `"requiredFeatures"` entries naming the file/scope, version, feature, reader version (`v1..v2`) and rebuild command. Pass `MaterialDocInfo*` to inspect decoded metadata. `serializeLibrary(capture(finishes), scope)` and the editor export fully resolved scene slots. Each import must define every current material by name. Additional definitions can serve as parents. Unspecified fields inherit the parent or surface defaults. Use `Patch::apply` for a partial edit to an existing slot.

Files are UTF-8, at most 1 MiB, with up to 16,384 definitions. Project and scene IDs use 1–80 lowercase ASCII letters, digits, hyphens, underscores or dots, begin with a letter and cannot end in a dot. The parser rejects mismatched scope, malformed or duplicate keys, unknown fields, invalid types, invalid ranges and bad inheritance. Binding validates the actual scene textures.

## Restore a scene with new instances

A library saves named surfaces. If a host loads the original pack again, it also needs to restore which draw uses each new instance. Hosts that already record their own assignments can recreate the slots with `instantiate` and continue to import v1 libraries. Otherwise use the optional snapshot API in [io.hpp](io.hpp) with `RaySynapse::material-io`. No editor dependency is required.

For a scene with two draws sharing a material, give each draw a permanent application key. This example assumes the same scene loaded twice into independent storage. In an application the second load may happen after a restart.

```cpp
#include <raysynapse/materials/io.hpp>
#include <array>

void example(raysynapse::render::Scene& first, raysynapse::render::Scene& reopened) {
    namespace mat = raysynapse::materials;
    const mat::Scope scope{"gallery", "frame"};
    const std::array<std::string, 2> keys{"frame/rail", "frame/trim"};
    mat::Policy source(first);
    source.instantiate(1, "Polished trim", {.roughness = .17f, .coat = .75f});
    const auto text = mat::serializeSnapshot(source, scope, keys);

    mat::Policy target(reopened);
    mat::restoreSnapshot(target, text, scope, keys);
    target.checkBindings();
    // Construct the renderer and device now. Keep using target while drawing.
}
```

- Supply one unique stable UTF-8 string per draw, in each pack's current order. Reorder the strings with the draws. A node name works only if it identifies one persistent primitive. Avoid generated indices and mutable display labels. Use a new scope when replacing the content behind stable IDs.
- The `engine.material-snapshot.v2` document (with backward compatibility for `engine.material-snapshot.v1`) carries `version`, `requiredFeatures`, `toolRevision`, fully resolved surface values, original draw-to-material bindings and the ordered splits made through `Policy::instantiate`. It retains earlier clones of a repeatedly split draw. Material and texture references use names. Image pixels and geometry stay in the pack. Inheritance, editor history and application flags such as wireframe stay with the host.
- Restore on a freshly loaded, unsplit scene **before creating a renderer, device or editor**. This changes topology and can invalidate slot references. A live host should stage a separate scene and device, swap after successful construction and retain old resources until every outstanding frame completes. Rebuilding the policy around an already uploaded scene loses its split history and can expose fallback images.
- Use at most 65,536 draws and 16,384 total material slots. The 1 MiB UTF-8 file and 4,096-byte ID limits may constrain smaller scenes. Split large assets into independently scoped files. Validate the file size before reading it. A rejected restore leaves the source layout and surfaces intact. Keep the last known good file until writing and validating the replacement has succeeded.
- The panel's **Export JSON** and **Import** actions continue to handle surface libraries on existing slots. Use the snapshot functions between editing sessions when topology must survive a restart. To revert, reload the original pack without a snapshot.

## glTF sidecars

Install the [offline compiler dependencies](../assets/README.md#compile-a-static-gltf-scene) in the consuming workspace. From the directory containing `raysynapse`, generate a companion JSON file for the ordinary scene pack.

```sh
node raysynapse/assets/compile.mjs models/cards.glb out/cards.pack
node raysynapse/materials/from-gltf.mjs models/cards.glb out/cards.materials.json studio cards
```

If the GLB provides a core PNG or JPEG and an optional KTX2, append `--png` to the second command when compiling without Basis. Use `--basis` instead when the first command included the Basis directory. Without a choice the exporter stops before replacing the sidecar. An optional WebP uses its core PNG or JPEG fallback. Keep `--surface-filtering` separate for plain PNG or JPEG maps.

To decode once and preserve customized factors and image names, pass a fresh collector into the same compiler invocation.

```js
import { writeFileSync } from 'node:fs';
import { compileScene } from './raysynapse/assets/gltf.mjs';
import { collectMaterials } from './raysynapse/materials/from-gltf.mjs';

const library = collectMaterials({ project: 'studio', scene: 'cards' });
await compileScene('models/cards.glb', 'out/cards.pack', {
  describeMaterial: library.describeMaterial,
});
writeFileSync('out/cards.materials.json', library.serialize());
```

`describeMaterial(source, record, textures)` runs once per material after `adjustMaterial`. The collector reads the original material extensions, adjusted factors and final names after `prepareTextures`. Keep texture order stable. It supports the existing metallic-roughness inputs, `KHR_materials_emissive_strength`, `KHR_materials_unlit`, `KHR_materials_clearcoat` strength and roughness and the factors of `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` and `_anisotropy`. Coat maps, lobe maps, emissive maps, separate AO and other unsupported material extensions must be baked or removed. The collector rejects incompatible inputs. The ordinary compiler keeps its existing behavior. Load the JSON explicitly after loading the pack to activate the extended surface data.

For [animated assets](../animation/README.md), pass a fresh collector to `await compileRig(input, output, collector)`. The rig compiler supplies the same callback with its own image names, including any texture prefix. Serialize the collector after compilation.

## Embed the editor

Set `RAYSYNAPSE_BUILD_MATERIALS` and `RAYSYNAPSE_BUILD_EDITOR` before adding the engine subdirectory. Call `raysynapse_enable_material_editor(my_dev_player)` only for the development target. This links `RaySynapse::material-editor` and defines `RAYSYNAPSE_MATERIAL_EDITOR`. Wasm builds also include [the browser panel](panel.js) and its bridge.

1. Create `raysynapse::materials::Editor editor(finishes, "studio", "cards", true)` after loading and applying defaults. The last argument enables changes requiring device recreation. It defaults to false. Preserve the policy and scene until the editor is destroyed. Keep edits on the render thread. Suspend other writes to the same fields while `editor.active()`.
2. On Wasm, call `raysynapse::materials::attachEditor(&editor)` before mounting a single panel with `const panel = window.MaterialPanel.mount(container, Module, redraw)`. Supply a function that draws the scene. The widget coalesces redraw requests per animation frame. Keep consumption of `editor.consumeRebind()` and any required device recreation in the host, before submission.
3. Native adapters can use `editor.dispatch(commandJson)`. Send `{"op":"attach"}` for slots, field labels, bounds, choices and binding locks. Send `{"op":"select","slot":0}` and `{"op":"set","patch":{"roughness":0.4}}` to edit. Surround a drag with `begin` and `end`. Other operations include `state`, `undo`, `redo`, `compare`, `restore`, `reset`, `export` and `load`. Export returns `text` and load takes `text`. Replies contain the selected slot and values, undo and redo availability and comparison state, or an `error` string.
4. Call `panel.dispose()` or send `detach` before destroying the view. Detaching ends comparison and keeps the edits in memory. Shut down UI callbacks before destroying the editor. Its destructor removes the Wasm binding.

## Bake an environment light

This experimental [pipeline](../device/pipeline.hpp) option replaces constant ambient light with a distant, world-space environment. The [meter](../sample/meter.cpp) shows both players constructing a pipeline from a baked file. Stage `raysynapse_stage_photometric(my_player)` alongside `raysynapse_stage_pipeline(my_player)`. The ordinary forward device does not use this option.

Pass row-major, scene-linear RGB values in the same colour space and radiance units as the lights. Each texel represents the centre of its latitude-longitude cell. The upper pole is +Y. The equator runs from −X at the seam through +X at the centre to +Z at three quarters. Replace this uniform neutral example with the decoded panorama for directional highlights.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>

void example(raysynapse::render::Scene& scene, const raysynapse::gpu::Config& config) {
    namespace mat = raysynapse::materials;
    // Once, offline. Store these bytes in the host's own asset bundle.
    const std::array sky{glm::vec3(2)};
    const auto bytes = mat::encodeEnvironment(mat::bakeEnvironment(1, 1, sky));
    // At load time. The pipeline borrows the decoded data only during construction.
    auto atlas = mat::decodeEnvironment(bytes);
    raysynapse::gpu::Quality quality{.photometric = true, .environment = &atlas};
    raysynapse::gpu::Pipeline pipe(scene, config, quality);
}
```

With direct and indirect sources off, a white conductor at unit exposure and ambient occlusion 1 should return linear RGB near `(2, 2, 2)` before display conversion. Use finite, nonnegative `Effects::environmentScale` for intensity. Zero removes illumination from this source and keeps the constant ambient term off. Recreate the pipeline without a bound environment to restore ambient lighting. A different environment also requires reconstruction.

- [Baking](environment.hpp) accepts 1–16384 columns, 1–8192 rows and at most 33,554,432 pixels. Channels must be finite and in [0, 65504]. Budget offline memory for the original RGB buffer, its working copy, the area-weighted pyramid and the atlas. Use 32–4096 samples per direction and power-of-two tile sizes from 32 to 512. The defaults of 256 samples and tile size 128 give 512 × 384 RGBA16F texels, or 1.5 MiB. Higher resolutions better resolve narrow sources. Keep very small intense lights separate from the panorama.
- `RSE2` stores a 32-byte little-endian header (`"RSE2"`, `version = 2`, `requiredFeatures`, `headerFlags`, `width`, `height`, payload CRC-32, `toolRevisionLength`) plus UTF-8 `toolRevision`, followed by linear RGBA half floats. `decodeEnvironment` reads both `RSE2` (v2) and legacy `RSE1` (v1, 16-byte header), populates optional `EnvironmentInfo`, and rejects newer versions (`RSE3+`), unknown feature bits, bad checksums or truncated bytes with `std::invalid_argument` naming the file (`sourceName`), version, reader version (`v1..v2`) and rebuild hint. On failure, keep the previous asset and rebake from the original source. Limit file reads to 24 MiB plus header. The checksum detects corruption; it cannot authenticate a file.
- The [shader](../device/shaders/environment.slang) samples ten specular roughness levels, diffuse irradiance divided by π and a directional response table. The brush filter and recovery of energy scattered between microfacets are approximations. This is a global source with no local parallax, geometry visibility or automatic sky background. Check narrow glints, rough finishes, grazing views and both brush directions in the target scene.

## Checks

```sh
cmake -S raysynapse -B out/materials -G Ninja -DBUILD_TESTING=ON -DRAYSYNAPSE_BUILD_MATERIALS=ON
cmake --build out/materials
ctest --test-dir out/materials -R "material|environment" --output-on-failure
```

Add `-DRAYSYNAPSE_BUILD_EDITOR=ON` for sidecar, editor, undo and binding-lock tests. With compiler dependencies installed, add `-DRAYSYNAPSE_BUILD_ASSETS=ON -DRAYSYNAPSE_TEST_GLTF=ON` to compile procedural glTF, compare pack bytes with and without collection and read both files in C++. [The browser test](panel-test.mjs) exercises the mounted studio, compares frames and checks failed import recovery and texture rebinding.
