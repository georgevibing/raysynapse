# Scene compilation and loading

For rigid models use `raysynapse::assets::loadScene(path, {.deriveThinFeatures = true})` to infer [local widths](../render/README.md#supply-the-width-of-a-thin-mesh) after loading. The default leaves `Scene::thin` empty. Existing pack bytes and version numbers stay unchanged. When combining models or adding animation, call `raysynapse::render::deriveThinFeatures(scene)` once after assembly to skip deformed ranges. Pass `stage.skinning()` as the second argument to include eligible single-joint parts in a GPU-skinned scene.

Use `RaySynapse::assets` to load a validated [render scene](../render/scene.hpp). The library depends on `RaySynapse::render` and the C++ standard library. The compiler runs offline. A scene can have no textures, one shared material, many instances or supplemental images such as a custom lighting atlas.

For loading packs in a game player, see [Loading](../../docs/loading.md). [Night Shift](../../examples/game/README.md) reads the Night Line station pack.

For a fixed scene uploaded directly to a Pipeline, [leave large mip chains in the pack](../../docs/loading.md#leave-large-textures-in-the-pack) with `ReadOptions::deferTextureBytes`. Keep the file unchanged while a new upload is possible. The scene keeps its source even after a successful upload. Use `Texture::byteCount()` to include deferred pixels in the logical size.

For your own storage, supply a shared immutable [`render::TextureSource`](../render/scene.hpp). Leave `Texture::bytes` and `finer` empty. Return the complete packed mip size from `size()`. In `read` fill the entire destination, starting with the largest level, or throw. The span expires on return. Images can be read concurrently and again on another upload. Call `texture.materialize()` to move to owned pixels before CPU access or editing. This reads the chain once and releases that texture's source on success.

Set `ReadOptions::keepLastTexel = true` to retain the four bytes of the 1×1 level for deferred `srgb8` and `rgba8` images with a complete mip chain. The default skips all deferred bytes. Call `texture.source->lastTexel()` while you hold the source to read those bytes without loading the other levels. The RGB channels keep their original encoding. Incomplete chains, other formats and custom sources that omit this optional method return an empty span. A custom source can expose an immutable four-byte span for its lifetime without doing I/O in `lastTexel()`. Rebuild clients that implement `TextureSource` when updating the library. Existing packs need no conversion.

## Try it without an exporter

In a developer shell, from the directory containing `raysynapse`, run the following with CMake, Ninja, a C++23 compiler and Node 24. This fixture uses only built-in Node modules. The build reuses an existing `glm::glm` target or downloads the pinned version.

```sh
node raysynapse/assets/studio.mjs out/studio.pack
cmake -S raysynapse -B out/standalone-assets -G Ninja -DRAYSYNAPSE_BUILD_ASSETS=ON -DBUILD_TESTING=ON
cmake --build out/standalone-assets
ctest --test-dir out/standalone-assets --output-on-failure
```

The [card generator](studio.mjs) writes two coloured cards sharing one mesh and one sRGB image. [The test](tests.cpp) checks the source data, reserves, transforms and visible draw count, then rejects invalid files. CMake also generates the fixture itself in the build tree. Retrieve its absolute path with `get_target_property(path raysynapse-studio-pack PACK_PATH)` and add a dependency on `raysynapse-studio-pack` from a test or sample target. Keep it out of release content.

## Use it in another application

```cmake
set(RAYSYNAPSE_BUILD_ASSETS ON)
add_subdirectory(raysynapse)
target_link_libraries(my_player PRIVATE RaySynapse::assets)
```

```cpp
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/renderer.hpp>

void readExample(const std::filesystem::path& path) {
    auto scene = raysynapse::assets::loadScene(path);
    raysynapse::render::Renderer<> renderer(scene);
    // Keep scene alive and its topology fixed while preparing frames.
}
```

Follow [the frame example](../render/README.md#first-frame) to record commands. A browser host places the pack in the Wasm filesystem before loading. Native and Wasm read identical bytes.

[ReadOptions](pack.hpp) lets a host select its eight-byte signature, configure an exclusive bound on the magnitude of positions and transform components, require a minimum texture count, match a known vertex count and reserve extra vertex and index capacity. The signature view must remain valid through the call. For a container with a custom prefix, open an `raysynapse::assets::Reader`, consume the prefix and call `readScene(reader, options)`. The payload must end at EOF.

Use `auto scene = raysynapse::assets::loadScene(path, {.validateSurface = true})` for standard metallic-roughness assets. It rejects bad map transfer functions, non-finite UVs, invalid vertex colours and factors, mirrored draw transforms, invalid tangent frames and vertices outside a draw's bounds. These extra checks run during loading. Leave the option off for custom shaders that repurpose channels. Both modes check that the payload can hold at least the declared records before allocating scene arrays.

## Compile a static glTF scene

The optional [glTF compiler](gltf.mjs) uses these build-time dependencies. Run these commands at the renderer repository root. Node resolves the compiler dependencies from this checkout even if the files being compiled belong to another project.

```sh
pnpm install --frozen-lockfile
node raysynapse/assets/compile.mjs models/display.glb out/display.pack
```

Use `-DRAYSYNAPSE_TEST_GLTF=ON` alongside the build options above to [round-trip procedural GLBs](gltf-tests.mjs) through the compiler and reader. These tests cover PNG mip generation, missing names, the default material, generated normals, untextured triangles, large coordinates and recovery after an image conversion failure.

- Export a rigid triangle scene. Bake mirrored transforms into the mesh and keep world transforms nonsingular with positive determinant. The importer chooses the default scene or the first available scene, retains the hierarchy, decodes Meshopt, dequantizes attributes and generates flat normals if missing. Select [one common UV set](../../docs/engineering/import-report.md#keep-the-right-uv-map) per material. The ordinary compiler packs that set into UV0, including when a second set supplies the maps. Each primitive needs a finite pair per vertex. Extra sets, UV animation and separate per-map coordinates are outside the pack format. The importer generates missing UV tangents using MikkTSpace, then welds vertices while preserving seams. It then [orders the triangles](triangle-order.mjs) of each mesh so that the GPU reuses vertices it has just transformed. A material with alpha mode `BLEND` keeps the order of its file.
- For a static GLB with an optional WebP or KTX2 alternative, keep an embedded PNG or JPEG as the core texture source. The default compiler can then build without a compressed decoder. With a Basis directory it still selects the KTX2. A required extension or another direct reference to the unsupported image still blocks conversion. Custom `prepareTextures` hooks retain the original sources. Match the [material sidecar](../materials/README.md#gltf-sidecars) to the same selection.
- Use PNG, JPEG or KTX2 maps. The ordinary compiler validates JPEG dimensions before decoding to PNG in memory. Keep each JPEG within 16,384 pixels per side and 16,777,216 pixels total. Prefer opaque photos for JPEG. Keep alpha, normal and packed data maps lossless. The static `prepareTextures` hook sees the original JPEG and can replace it before decoding. KTX2 textures with Basis ETC1S or UASTC (including GLBs that require `KHR_texture_basisu` with no PNG/JPEG fallback) decode automatically using the pinned Basis Universal `v1_50_0_2` Wasm transcoder cached under `out/tools/basis-1.50.0.2/` and verified by SHA-256. The legacy third CLI argument (`basisDirectory`) still works when you want to transcode KTX2 directly to BC7 using a local transcoder directory; only give it trusted code. Base colour PNG mips use alpha-weighted area filtering in linear light with sRGB decoding. Normal and metallic-roughness PNGs filter each linear channel independently so a zero data value in alpha preserves RGB. Split images used in both colour spaces.
- Pass `--textures fast` (default during development) to store uncompressed RGBA8/sRGB8 mips for sub-second iteration, or `--textures compressed` to encode block-aligned textures as universal UASTC 4×4 (`uastc` / `uastcsrgb`, 1 byte/texel = 25% of RGBA8 GPU bytes). See [Compressed textures for every WebGPU device](#compressed-textures-for-every-webgpu-device).
- A material has one uniform emissive RGB value. The default `compile.mjs` CLI warns once on stderr if any input material references `emissiveTexture`, even an unused material. It preserves the previous pack and exit behaviour. Split luminous regions into separate materials before export. The filtered path still rejects emissive maps. Direct `compileScene` callers can check `source.getEmissiveTexture()` in `describeMaterial` on the default path.
- Supported material data includes linear base colour, emissive colour and strength, roughness, metallic, normal scale, alpha mode and cutoff, and two-sided rendering. Bake texture transforms and any extra material effects before exporting. Use the [animation compiler](../animation/README.md) for skins, morph targets and animation tracks.
- To author a [material library alongside the pack](../materials/README.md#gltf-sidecars), pass a collector to `compileScene`. The optional `describeMaterial(source, record, textures)` callback observes each original glTF material, its adjusted pack record and the shared image list. Read them without mutation. The collector keeps scalar clear coat, anisotropy, unlit mode and stable map names in a separate JSON file.
- For custom processing use `await compileScene(input, output, options)`. The optional `adjustMaterial(values)` mutates the named factors in [geometry.mjs](geometry.mjs). `transformUV(nodeName)` returns `[scaleU, scaleV, offsetU, offsetV]` or `undefined`. `prepareTextures(textures)` can replace embedded images before encoding. `extraTextures` appends image records or lazy suppliers after material maps. `basisDirectory` and `magic` correspond to the transcoder directory and signature.
- Write generated packs under your build output. The writer renames the temporary file after all images succeed. On a conversion failure the previous file survives. Fix the source and build again. Keep the pack and its runtime reader on the same format version.

## Filter tiled material maps

The experimental `surfaceFiltering` option defaults to false. It converts repeated, linearly sampled PNG or JPEG maps into the existing three SCENE001 slots with full RGBA8 mip chains. No extra shader code is required. Run the following to generate six diagnostic materials and a machined control with two alternative surface finishes.

```sh
node raysynapse/assets/fidelity-tests.mjs out/control
node raysynapse/assets/fidelity-controls.mjs out/control --turned
node raysynapse/assets/compile.mjs out/control/turned.glb out/control/turned-filtered.pack --surface-filtering
node raysynapse/assets/fidelity-reference.mjs out/control/panels-filtered.pack
```

Inspect `panels-control.pack` alongside `panels-filtered.pack`. The filtered opaque checker retains red and blue in the distance. The mask retains the openings through the first three reductions. The two glossy surfaces share a normal map and get different roughness chains. Inspect `dial-filtered.pack` and `turned-filtered.pack` from (0, 0, 3) m looking down −Z with +Y up, 40° vertical field of view and 16:9 aspect. The first deliberately exposes uncorrelated slope noise. The second has a spiral tool feed. Keep test content out of release. CTest runs the panel and dial controls with `RAYSYNAPSE_TEST_GLTF=ON`.

For authoring, create one collector per source. Compile and serialize in a fresh output directory. Apply the sidecar through the material policy before uploading textures. Switch both files together after validation.

```js
import { writeFileSync } from 'node:fs';
import { compileScene } from './raysynapse/assets/gltf.mjs';
import { collectMaterials } from './raysynapse/materials/from-gltf.mjs';

const library = collectMaterials({ project: 'instrument', scene: 'test' });
await compileScene('out/control/turned.glb', 'out/control/instrument.pack', {
  ...library, surfaceFiltering: true,
});
writeFileSync('out/control/instrument.json', library.serialize());
```

The standalone sidecar command also accepts a trailing `--surface-filtering`. Use the same options for the pack and sidecar. A standalone sidecar export reads metadata and cannot validate encoded pixels. Pack replacement is atomic per file. Keep the prior pair until the new pair loads. Remove the flag and recompile both outputs to return to the ordinary importer.

- After resolving resources, the [filtered preflight](surface-bounds.mjs) checks buffer, accessor, sparse and meshopt ranges before expansion. Give each stream a valid stride and enough bytes in its own view. Omitted sparse offsets start at zero even with an offset base. The decoded accessors together, and the expanded meshopt views together, can take up to 1,024 times the bytes of the buffers, which is the highest ratio of the meshopt codec. A larger count is refused as damage. Shared instances reuse their mesh. File loading, peak process memory and image decoding still need their own budgets.
- For sparse overlays, leave `target` and `byteStride` off both buffer views. Sparse values inherit the base accessor type and component type. Supply strictly increasing unsigned indices below the base count. Declare `EXT_meshopt_compression` in `extensionsUsed` if present. The filtered reader checks the actual decoded index slice of each accessor before applying any overlay. A valid optional fallback cannot repair an invalid selected stream. For a reported sparse index error, regenerate the paired index and value arrays together and recompile. Keep the prior pack until the new one passes. Standalone metadata export does not run this geometry check.
- Supply either an affine matrix or translation, rotation and scale on each node. Use finite float values and unit quaternions within 0.0005. Supply complete URI or embedded PNG or JPEG payloads with matching MIME types. With a texture replacement hook the payload checks apply to its resulting images.
- Use one effective UV set and one transform for all texture slots on each material. Different materials can share textures and use different mappings. Supply consecutive `TEXCOORD_n` attributes from zero, one `VEC2` per position. Use floats or normalised unsigned bytes or shorts. Signed or unnormalised integers need `KHR_mesh_quantization` in both extension lists.
- `KHR_texture_transform.texCoord` overrides the slot's `texCoord` (default zero). Supply the fallback set too unless the transform extension is required. Declare the extension in `extensionsUsed`. After dequantisation the compiler applies scale, rotation in radians and offset, in that order, then writes UV0. Omit unused properties to request identity defaults. Supply exactly two finite numbers for scale and offset. The compiler preserves authored tangent frames with normals and generates missing ones on the transformed UVs.
- Reference each image by its numeric index. Alternate image source extensions are unsupported. Omit the sampler or use repeat wrapping, linear magnification and trilinear minification. Invalid sampler references and explicit null or zero modes fail before packing.
- Bake different mappings, unsupported wrap and filter modes, instancing extensions, material variants or emissive maps in the authoring application. Use the collector for scalar coat, anisotropy and unlit settings. Independent coat roughness and texture effects outside the three bindings are unsupported.
- Albedo is sRGB with linear alpha. Opaque imports ignore unused alpha. Blend and mask mips use alpha-weighted colour. Mask coverage approximates the periodic bilinear area above the effective cutoff including the base factor. Bake non-unit vertex alpha into masked base textures. Coarse mips and oblique footprints cannot guarantee exact coverage, especially at one texel. Keep normal maps linear with positive Z. Author atlas gutters before filtering.
- ORM stores red occlusion with strength applied, green perceptual roughness and blue metallic. Its alpha scales the material's emission. `compile.mjs` copies the alpha of the source image, which is one in an ordinary export. [model.mjs](../animation/README.md#import-a-model-for-play) writes the pattern of a glow texture there. A missing occlusion source gives white even when the metallic-roughness texture has data in red. A separate occlusion-only source gets white green and blue. Inputs of different sizes use periodic bilinear sampling at the largest width and height. Limit each source and combined surface to 16,777,216 texels and 16,384 per axis. Use the ordinary path for prefiltered KTX2.
- For an active normal map, the compiler bakes the roughness factor into green, adds unresolved variance from scaled normals during reduction and sets the packed factor to one. This may add an ORM image. A single scalar lobe approximates directional or multimodal scratches. Recompile after changing normal scale, roughness or mask threshold to recalibrate the mips. Runtime material edits multiply the already compiled response.
- In this mode `prepareTextures` receives source images before semantic splitting. The optional fourth callback argument to `describeMaterial` reports `{ surfaceFiltering }`. On filtered imports the image list exposes final names through `getName()`. One source image may produce several bindings with different colour spaces, cutoffs or normal scales. Name collisions receive deterministic suffixes such as `~2`. Bind by the resulting sidecar IDs. Reserve extra texture slots after the returned material maps.

## Compressed textures for every WebGPU device

A developer does nothing by default during development: `./dev` runs the importer with `--textures fast` (uncompressed RGBA8/sRGB8) so live model saves stay well under 2 s. When you package to share (`./dev package`), the starter runs the same importer with `--textures compressed`, storing universal **UASTC 4×4** blocks (`Format::uastc` = 9 for linear maps, `Format::uastcsrgb` = 10 for sRGB maps) inside the existing `SCENE001` and `SKIN0001` packs.

```sh
node raysynapse/assets/compile.mjs models/prop.glb out/prop.pack --textures compressed
node raysynapse/animation/model.mjs models/hero.glb out/hero --textures compressed
# Keep a HUD-targeted texture uncompressed while compressing scene maps:
node raysynapse/animation/model.mjs models/hero.glb out/hero --textures compressed --uncompressed-texture icon
```

### What each device samples and expected bytes

At upload time, `RaySynapse::device` (when built with `-DRAYSYNAPSE_BASIS_TRANSCODER=ON`, which defaults to `OFF` in standalone `raysynapse/` builds and default offline starter `./dev` builds without a populated cache, and `ON` in `./dev package`) transcodes universal UASTC 4×4 blocks directly to the best format the active GPU reports:

| Device capabilities reported | Selected GPU format | GPU bytes vs RGBA8 | Notes |
|---|---|---|---|
| ASTC 4×4 (Apple Silicon, iOS, Android; also chosen when both ASTC and BC are present) | `astc-4x4-unorm` / `astc-4x4-unorm-srgb` | 25% (1 B/texel) | Lossless 1:1 subset of UASTC 4×4 |
| BC only (Windows D3D12, desktop WebGPU on NVIDIA/AMD/Intel) | `bc7-rgba-unorm` / `bc7-rgba-unorm-srgb` | 25% (1 B/texel) | Direct UASTC→BC7 transcode |
| ETC2 only (older WebGPU adapters without ASTC or BC) | `rgba8unorm` / `rgba8unorm-srgb` (fallback) | 100% (4 B/texel) | UASTC→ETC2 RGBA8 misses the quality bar on mips 1+ across colour, normal, ORM and cutout ([parked](../../docs/roadmap.md#parked-issues)); falls back to RGBA8 and reports `fallbackReason` in `textureStats()`. Pre-encoded `Format::etc2`/`etc2srgb` still uploads natively |
| None, or forced uncompressed | `rgba8unorm` / `rgba8unorm-srgb` | 100% (4 B/texel) | Software fallback; reported in `textureStats()` |

Web hosts request whichever of `texture-compression-bc`, `texture-compression-astc` and `texture-compression-etc2` the adapter exposes without requiring any, so an adapter with none still starts and falls back to RGBA8. Inspect the actually uploaded formats, preferred device format, fallback reason and GPU texture bytes at run time with `Device::textureStats()` / `Pipeline::textureStats()` (`uploadedFormats()`, `preferredFormat`, `fallbackReason`, `compressedCount`, `gpuBytes`) in C++, or `window.game.textures` on the starter and District web page. Force the uncompressed fallback for A/B comparison or troubleshooting with `gpu::Config::forceUncompressedTextures = true`, `--uncompressed-textures` on Windows or `?textures=uncompressed` in the browser.

### Transcoding cost and threading

Transcoding runs on the CPU via Basis Universal `v1_50_0_2` and allocates one temporary buffer of the resolved GPU format size per mip before upload. Measured in Release on one desktop CPU (`raysynapse-transcode-tests`, varied multi-mode UASTC 4×4 blocks covering modes 12, 19, 27, 28, 31): **16.79 ms** on first use (includes one-time `basisu_transcoder_init`), then steady-state **11.25 ms/MP** to BC7, **5.17 ms/MP** to ASTC 4×4 and **6.56 ms/MP** to RGBA8.

- **A new `Pipeline` or `Device` on Direct3D 12** transcodes the textures of its scene on up to 16 threads, a few ahead of the upload. What is ready and waits holds at most 256 MB. An error still names its texture and arrives where it did before. 24 MP to BC7 took 42 ms instead of 294 ms on a desktop CPU with 24 threads.
- **Synchronous upload paths** (`Device`/`Pipeline` construction in a browser, `Pipeline::edit`, `stage.retexture`, `MeshStream` map batches, `setMaterialMaps`) transcode on the caller's thread if the texture is still `Format::uastc`/`uastcsrgb`.
- **Off-thread preparation:** call `raysynapse::gpu::prepareTexture(texture, support)` or `raysynapse::gpu::prepareSceneTextures(scene, support)` (from `raysynapse/device/transcode.hpp`) on a worker thread before submitting the scene or edit; the upload then sees the resolved GPU format directly and does zero transcoding on the render thread. [District](../../examples/district/main.cpp) uses this inside its `assets::Stream` worker (in default browser builds without `-pthread`, `assets::Stream` runs cooperatively on the main thread).

### Design choice: universal UASTC 4×4 vs precompressed variants

We compared the two standard cross-device compressed texture designs:

- **(a) Universal intermediate (chosen)**: store UASTC 4×4 blocks in the pack and transcode at upload in C++ via an optional, pinned, off-by-default Basis Universal `v1_50_0_2` transcoder (`RAYSYNAPSE_BASIS_TRANSCODER`, Apache-2.0, recorded in [NOTICES.md](../../NOTICES.md)).
- **(b) Precompressed variants**: encode separate BC7, ASTC 4×4 and ETC2 RGBA8 copies per texture and select or split variants per target platform.

Design (a) was chosen for four reasons grounded in the [Khronos KTX 2.0 specification](https://registry.khronos.org/KTX/specs/2.0/ktxspec.v2.html), [`KHR_texture_basisu`](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_texture_basisu), the [Basis Universal UASTC specification](https://github.com/BinomialLLC/basis_universal/wiki/UASTC-Texture-Specification), [three.js `KTX2Loader`](https://github.com/mrdoob/three.js/blob/dev/examples/jsm/loaders/KTX2Loader.js) and [Google Filament](https://github.com/google/filament):

1. **One pack on any static host.** A single `SCENE001`/`SKIN0001` pack works on Windows D3D12, desktop WebGPU and mobile WebGPU with no server-side variant routing and no 3× archive bloat.
2. **Existing pack ABI preserved.** Adding `Format` enum values 5–10 (`astc4x4`, `astc4x4srgb`, `etc2`, `etc2srgb`, `uastc`, `uastcsrgb`) keeps every pack produced earlier loading identically without a pack version rewrite.
3. **Quality matches PBR needs.** UASTC 4×4 is a high-quality 8 bpp subset of ASTC 4×4 that transcodes cleanly to BC7 and ASTC 4×4 while preserving tangent-space normal maps, 4-channel ORM + emission-scale alpha and cutout masks. Selection priority (`ASTC 4×4 > BC7 > ETC2 RGBA8 > RGBA8`) matches three.js `KTX2Loader` and Filament's UASTC preference.
4. **Opt-in dependency.** Standalone `raysynapse/` builds keep `RAYSYNAPSE_BASIS_TRANSCODER=OFF` by default; attempting to upload a UASTC texture without the transcoder throws an explicit error naming the format and option.

### Limits

- Base dimensions must be multiples of 4 to store UASTC 4×4 blocks (D3D12 and WebGPU block-alignment requirement). Non-4-aligned textures (such as `13×19` or `1×1`) stay uncompressed (`rgba8`/`srgb8`) automatically.
- Complete mip chains down to `1×1` are encoded per level (level 3 no-RDO for linear normal/ORM maps, level 2 for sRGB colour); encoding is deterministic for identical inputs and options. Tail mips at or below 16×16 on 2D normal spheres and 4-channel ORM maps remain slightly outside the frozen per-mip gates (see the [expected-miss table](../../docs/progress.md#compressed-textures-for-every-webgpu-device) and [parked issues](../../docs/roadmap.md#parked-issues)).
- HUD sprites sample resolved 8-bit UNORM and block-compressed (`bc7`, `astc4x4`, `etc2`, and transcoded `uastc`) scene textures natively on both D3D12 and WebGPU, so dev and packaged starter builds behave identically. HDR `rgba16f` and unresolved `uastc` formats are still refused naming the format and `"HUD sprite"`. Pass `uncompressedTextures: ['name']` (or `--uncompressed-texture name`) if a host chooses to keep specific maps uncompressed under `--textures compressed`. See [feature compatibility](../../docs/game-api.md#which-features-work-together).
- On ETC2-only devices without ASTC or BC, UASTC→ETC2 RGBA8 misses the quality gates on mips 1+ across all four map kinds (colour down to 14.81 dB, normal up to 13.68°, ORM down to 10.40 dB, cutout 2.34%). Universal UASTC textures therefore fall back to uncompressed RGBA8/sRGB8 and report the reason in `TextureStats::fallbackReason`.

## Write a scene in code

Call [writePack(output, scene, options)](pack.mjs) directly from a Node script. Use [studio.mjs](studio.mjs) as a working example. The little-endian `SCENE002` (v2) format starts with an eight-byte signature (`SCENE002`), three unsigned 32-bit header fields (`version = 2`, `requiredFeatures`, `headerFlags = 0`), a length-prefixed UTF-8 `toolRevision` (`0–128` bytes), and six unsigned 32-bit counts for nodes, draws, materials, textures, vertices and indices. Nodes and textures stop at 2,147,483,647, because signed fields refer to them. Otherwise only the length of the file limits a count, and a longer one is refused before memory is taken. Integers and floats occupy four bytes. Names are a 32-bit byte count followed by 1–4096 UTF-8 bytes. Records are contiguous and use the following order, followed by a trailing `extensionCount` and tagged extension chunks (`char tag[4]`, `uint32 version >= 1`, `uint32 flags`, `uint32 byteLength`, `payload`).

**Rule for adding a section: a new section is a chunk in the v2 extension table; never a trailer.** Appending untagged bytes after the textures breaks the `extensionCount` offset and collides with other features. Register a four-character printable ASCII tag (for example `"LOBE"` for optional material lobes), assign a chunk `version >= 1`, set `flags = ExtensionFlag::none` when older v2 readers can safely fall back to base PBR (or `ExtensionFlag::required` when skipping would misrender), and never store a new section in `SCENE001` (v1) files.

### Material lobes: the LOBE chunk

Material lobes ([glass, cloth and brushed metal](../../docs/surfaces.md#glass-cloth-and-brushed-metal)) are one optional chunk in the extension table, written by `writePack` and the model viewer's packer from `materials[i].lobes` (see [lobes.mjs](lobes.mjs) `lobeSection`). It is absent when no material has lobes, so other packs keep their bytes, and a `SCENE001` writer refuses lobes. A rig carries it in its embedded `SCENE002`.

| Field | Value |
|---|---|
| Header | `tag = "LOBE"`, `version = 1`, `flags = 0` (optional), `byteLength = 4 + 96 × records` |
| Payload | `uint32` record count (1 to the material count), then per record: `uint32` material index, 17 floats (transmission, ior, thickness, attenuation colour RGB, attenuation distance with 0 for infinite, sheen colour RGB, sheen roughness, specular, specular colour RGB, anisotropy, anisotropy rotation), six `int32` texture indices (transmission, sheen colour, sheen roughness, anisotropy, specular, specular colour; −1 for none) |

Version 1 is the first released layout; the branch-only trailers before it never shipped and are not read. The reader requires the exact length, material indices without repeats, map indices below the texture count and factors inside `render::lobes::validate`. A damaged chunk is refused naming the file, `'LOBE' v1`, the problem and the rebuild command. A second `LOBE` v1 chunk is refused. A `LOBE` chunk of another version is optional data this reader cannot draw: it is skipped, counted in `PackInfo::skippedOptionalExtensions` and the base material drawn, unless it is marked required, which is refused by name. A writer that changes the layout so that the base material would be wrong sets the `required` flag.

### Clear coat: the COAT chunk

The [clear coat](../../docs/surfaces.md#car-paint-and-lacquer) of a material is one optional chunk, written from the same `materials[i].lobes` when its `coat` is above 0 (`coatSection` in [lobes.mjs](lobes.mjs)). It stands apart from `LOBE`, whose version 1 keeps its layout, and either may come first.

| Field | Value |
|---|---|
| Header | `tag = "COAT"`, `version = 1`, `flags = 0` (optional), `byteLength = 4 + 28 × records` |
| Payload | `uint32` record count (1 to the material count), then per record: `uint32` material index, 3 floats (strength above 0, roughness, normal scale) and three `int32` texture indices (strength, roughness, normal; −1 for none) |

It follows the rules of the `LOBE` chunk for lengths, repeats, damaged data and other versions. A reader without it draws the material uncoated.

### How a material gets wet: the WETS chunk

The [wetting](../../docs/rain-and-snow.md#say-how-a-material-takes-water) of materials is one optional chunk, written from `materials[i].wetting` (`wettingSection` in [lobes.mjs](lobes.mjs)) and absent when every material is `automatic`. The importers read it from the custom property `raysynapseWetting` of a glTF material.

| Field | Value |
|---|---|
| Header | `tag = "WETS"`, `version = 1`, `flags = 0` (optional), `byteLength = 4 + 8 × records` |
| Payload | `uint32` record count (1 to the material count), then per record: `uint32` material index and `uint32` wetting (1 sealed, 2 porous, 3 foliage) |

It follows the rules of the `LOBE` chunk for lengths, repeats, damaged data and other versions. A reader without it draws ordinary materials, as a pack without the chunk does.

### Simpler versions: the LODS chunk

[Simpler versions of meshes](../../docs/lod.md#models-on-a-stage) are one optional chunk, written by `writePack` from `draws[i].levels` (see [levels.mjs](levels.mjs) `levelSection`) and absent when no draw has one. The importer makes the versions with [simpler.mjs](simpler.mjs), and those of rigs with [skinned.mjs](skinned.mjs). They use the vertices of the scene, and the scene's own indices stay complete.

| Field | Value |
|---|---|
| Header | `tag = "LODS"`, `version = 1`, `flags = 0` (optional), `byteLength = 8 + 16 × versions + 4 × indices` |
| Payload | `uint32` version count, then per version: `uint32` draw, `uint32` first index and `uint32` index count into the list below, `float32` error in mesh units. Then `uint32` index count and that many `uint32` vertices |

The versions of a draw follow each other from fine to coarse, and their error never falls. Draws of one mesh may name the same indices. The reader loads them into `Scene::levels` and `Scene::levelIndices` and refuses a damaged chunk as it does `LOBE`.

`raysynapse::assets::loadScene` reads both `SCENE002` (v2) and the previous `SCENE001` (v1) format (which omits the v2 header fields and trailing extension table). Feature bits in `requiredFeatures` are `SceneFeature::uastcTextures` (`1 << 0` for `Format` 9–10) and `SceneFeature::mobileBlockTextures` (`1 << 1` for `Format` 5–8). Nonzero `headerFlags`, unknown extension flag bits (`flags & ~ExtensionFlag::knownMask`), `chunkVersion == 0`, newer versions (`SCENE003+`), unknown `requiredFeatures` bits or unknown required extension chunks throw `std::runtime_error` naming the file (`ReadOptions::sourceName` or the path passed to `loadScene`), format version, unknown feature or tag, reader version (`v1..v2`) and rebuild command. Optional trailing extension chunks (`flags == ExtensionFlag::none`) are validated and skipped safely by older v2 readers (`PackInfo::skippedOptionalExtensions`). Damaged files loaded by path (or with `ReadOptions::sourceName`) also prefix the error with the file name. Pass `PackInfo*` in `ReadOptions::info` to inspect the decoded header metadata. See [Compiled asset format stability](../../docs/releases.md#compiled-asset-format-stability-0x).

| Input | Record |
|---|---|
| `nodes` | Name, signed parent index (−1 for roots), 16 column-major local matrix floats. Parents precede children. |
| `draws` | Node, material, first index, index count, local minimum and maximum XYZ. Indices are global. |
| `materials` | Name, 11 factors (RGBA, emission RGB, roughness, metallic, normal scale, cutoff), three map indices (base, normal, metallic-roughness, −1 if missing), blend and two-sided flags. |
| `vertices` | Array of `Float32Array` chunks. Each vertex is position XYZ, normal XYZ, UV, tangent XYZW with handedness, colour RGBA. |
| `indices` | Array of `Uint32Array` triangle chunks. Draws may reuse ranges. |
| `textures` | Optional array of records or zero-argument functions returning them. Each record supplies name, width, height, format and `mips` as typed arrays in descending size. Format IDs: 0 `rgba8`, 1 `srgb8`, 2 `rgba16f`, 3 `bc7`, 4 `bc7srgb`, 5 `astc4x4`, 6 `astc4x4srgb`, 7 `etc2`, 8 `etc2srgb`, 9 `uastc`, 10 `uastcsrgb`. Unknown format IDs are rejected with a message naming `unknown(N)`. |
| `extensions` | Optional array of `{ tag, version?, bytes, required? }` trailing TLV chunks in `SCENE002` (`version` defaults to `1`; omitted when writing legacy `version: 1`). A new section is always a chunk, never a trailer. `LOBE` is written from `materials[i].lobes` and `LODS` from `draws[i].levels`. |

The reader rejects malformed signatures, newer versions, unknown required features or extensions, counts, hierarchy, transforms, positions, draw and material references, index ranges, image sizes, truncated input and trailing data with `std::runtime_error` without crashing or reading out of bounds. It loads resident buffers and assumes trusted offline assets. The author must supply accurate local bounds, useful normals and tangents, and valid texels. There is no streaming or payload checksum.

## Stream pack mip levels in Stage

On native builds, opt static packs into `Stage` mip streaming by loading a local file with `ReadOptions::streamTextureBytes` and moving the scene into `Stage::load`.

```cpp
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/stage/stage.hpp>

auto scene = raysynapse::assets::loadScene(std::filesystem::path("props.pack"), {.streamTextureBytes = 64u << 10});
auto model = stage.load(std::move(scene), "props");
```

Eligible colour, normal and ORM maps keep a resident tail near that target and stream upper levels from one shared handle. Keep the pack unchanged while `Stage` uses it.

- **Pack mip streaming.** The loader reads every released mip once to compute checksums. The remaining small levels stay in memory. All eligible images share one open pack and a single read queue. This saves the extra `.pages` file and costs an initial pass over the pixels. With native asset threads disabled, collecting a range can block on disk I/O.
- **Direct3D 12 texture sharing.** Initial upload can reuse a resource for identical owned images after full byte comparison. `textureStats()` still counts every logical slot. The allocation report in `memory()` counts the shared resource once.
- **Pack mip streaming scope.** `streamTextureBytes` targets a resident size per texture. The closest usable chain can be larger. Setting it to zero preserves ordinary loading. Byte input, browser builds, and packs using `pages` or `deferTextureBytes` keep their existing behaviour. Lobe and coat maps, unused maps, single levels and unsuitable block layouts stay intact. The first draw may use a coarser level while Stage requests detail. For a strict first-frame requirement, prepare and verify the full levels before revealing the area, or leave this option off.
- **Streamed pack failure or cancellation.** Missing, changed or corrupt reads keep the resident tail drawing. Cancelling via `CancelScope` leaves `Stage` untouched. Discard the reader and retry.
