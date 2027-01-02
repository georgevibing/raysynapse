# Skeletal animation

Enable `RAYSYNAPSE_BUILD_ANIMATION` to link `RaySynapse::animation`. A [Player](animation.hpp) samples a borrowed [Rig](animation.hpp) with C++23, GLM and the renderer's vertex type. The CPU path uses SIMD on x64 and Wasm with a scalar fallback. It needs no device, editor, importer or Node installation. Enable `RAYSYNAPSE_BUILD_ASSETS` too for the [scene adapter](import.hpp). Both targets are optional.

For actors managed by Stage, check [pose failures and recovery](../../docs/stage-recovery.md) after each update. A rejected copy keeps its previous complete pose. Scratch storage and the commit step belong to Stage. Direct skinning callers still own any partial output on failure.

[face.hpp](face.hpp) moves a [face](../../docs/faces.md) over any pose and [swing.hpp](swing.hpp) lets [hair and straps](../../docs/swinging-parts.md) follow it. Both are a `Finish`: call `apply` after the clip, the graph and IK, and before the skin.

For states, blend spaces, transitions, layers, markers, root motion and IK, include [graph.hpp](graph.hpp). See [Drive a character with an animation graph](../../docs/animation-graph.md). `Player::drive` shows the pose it computes, and `advance` then keeps that pose until the next `play`, `seek` or `resumeFrom`.

Call [skinRange](skin-range.hpp) instead of `actor.skin` to record only the actor's vertex range for the device upload. See [Skinned vertex ranges](../../docs/skin-ranges.md) and [Skinning](../../docs/skinning.md) for the device path.

## Try a moving mesh

In a developer shell from the directory containing `raysynapse`, use a C++23 compiler, Ninja, CMake and Node 24. This fixture uses built-in Node modules.

```sh
node raysynapse/animation/ribbon.mjs out/ribbon.rig
cmake -S raysynapse -B out/pose -G Ninja -DRAYSYNAPSE_BUILD_ANIMATION=ON -DRAYSYNAPSE_BUILD_ASSETS=ON -DBUILD_TESTING=ON
cmake --build out/pose
ctest --test-dir out/pose -R "raysynapse-(animation|living|rig)" --output-on-failure
```

The [ribbon](ribbon.mjs) is a double-sided green strip at Z = 0.30. Look down −Z. At time zero it spans X = ±0.27 and Y = ±0.65. At one second the top edge has moved 0.84 to the right and a morph has raised it 0.12. The middle and bottom rows stay still. It returns to rest at two seconds. CMake also generates this fixture for tests and the independent sample. Depend on `raysynapse-animation-pack` and read its `PACK_PATH` property for the generated path. Keep fixtures and build tools out of release content.

## Frame a moving actor

Include [motion-bounds.hpp](motion-bounds.hpp) and call `auto box = raysynapse::animation::clipBounds(actor.rig);` once after loading. Check the optional before using its actor-local `minimum` and `maximum`. Transform the eight corners into the host frame and union with the scene for a stable camera or shadow fit. Use the player's live bounds after skinning for a tighter current-pose test.

This calculation includes rest, every clip, crossfades, signed morph deltas and cubic tangents. It visits active vertex influences and then the hierarchy. It allocates a pair of three-component double vectors per vertex when morphs are present. It never advances a player. Invalid rigs or unrepresentable ranges return an empty optional.

Rotating joints allow all directions. The fit can be loose for articulated chains or ill-conditioned bind matrices. Check extreme scales and cancellations against the live pose. Host edits, layers, IK and procedural changes outside clip playback need separate bounds.

## Use it in another application

```cmake
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
add_subdirectory(raysynapse)
target_link_libraries(my_player PRIVATE RaySynapse::animation)
```

```cpp
#include <raysynapse/animation/import.hpp>
#include <stdexcept>

void sampleRibbon(const std::filesystem::path& path) {
    namespace anim = raysynapse::animation;
    raysynapse::render::Scene scene;
    auto ribbon = anim::appendActor(scene, path);
    anim::Player player;
    if (!player.bind(ribbon.rig) || !player.play(ribbon.rig.clip("bend"), false))
        throw std::runtime_error("Missing ribbon clip");

    scene.updateWorld();
    for (int tick = 0; tick <= 120; ++tick) {
        if (!player.seek(tick / 60.0) || !ribbon.skin(scene, player))
            throw std::runtime_error("Failed to publish pose");
        // Prepare the renderer frame and upload changes here.
    }
}
```

- Load static geometry first. Append as many actors as needed before constructing a renderer or retaining scene storage. A failed parse throws `std::runtime_error` and leaves the scene contents intact. Browser hosts mount the same bytes in the Wasm filesystem before loading.
- `Actor` owns the immutable rest rig and indices into the scene. The scene may move before renderer creation. Use the original scene or a copy with identical topology and ranges. Each appended rig has an independent root, materials, texture records and vertex slice. Set the root's `scene.nodes[actor.node].local` transform to place the actor and call `scene.updateWorld()` after transform changes.
- `bind` validates the rig and gives each player its own pose, fade source and joint matrices. Keep the rig alive, immutable and at a stable address while bound. Finish growing actor vectors before binding or use stable storage. Rebind after replacing a rig. Publish each player to distinct vertex storage. Serialize changes to one scene.
- Bind copies of one character on the same thread to let them share CPU skinning tables. Each thread keeps up to eight weak references. A match requires identical runs of normalized weights, binding indices and packed colours. Reusing an address alone cannot match. A miss builds new tables sized to the actual runs. The last player to release a table frees its arrays.
- `bindPose` skips the CPU tables for joint or palette playback. Use `bind` again before CPU skinning. Reacquire views of the pose after either successful bind, assignment or move. A rejected rig leaves the previous binding in place. For many actors sharing one immutable rig, [copy one validated prototype](#share-one-validated-pose-prototype).
- `actor.skin(scene, player)` writes only that actor's vertices, updates all its draw bounds from the current pose and increments `scene.deform.revision`. Keep animated draws and vertices in the contiguous tail beginning at `firstDraw` and `firstVertex`. Upload after all actors have been sampled and before rendering. Devices track uploaded revisions independently. Refresh acceleration structures after deformation when ray tracing. Avoid publishing unchanged poses.
- Default skinning retains vertex colour. Only opt into `actor.skin(scene, player, true)` with a matching motion shader. Vertex `COLOR.xyz` then holds the previous local position and `COLOR.w` holds the numeric RGB8 integer `r | (g << 8) | (b << 16)`. Original vertex alpha is unavailable. Use the previous rendered pose as input. On a seek or camera cut publish the new pose twice to seed zero local motion and reset the host's temporal history.

### Share one validated pose prototype

Both `bind` and `bindPose` validate the entire rig, including vertices, influences, morph deltas and clips. A crowd using the same immutable rig can pay that cost once. Copy a player before it starts a clip. Each copy owns its playback state and working pose.

```cpp
#include <raysynapse/animation/animation.hpp>
#include <stdexcept>
#include <vector>

// The caller owns the rig for the entire lifetime of the crowd.
std::vector<raysynapse::animation::Player> makeCrowd(const raysynapse::animation::Rig& rig, std::size_t count) {
    raysynapse::animation::Player prototype;
    if (!prototype.bindPose(rig))
        throw std::runtime_error("Invalid rig");
    return std::vector<raysynapse::animation::Player>(count, prototype);
}
std::vector<raysynapse::animation::Player> makeCrowd(const raysynapse::animation::Rig&&, std::size_t) = delete;
```

Keep the rig alive and unchanged at a stable address until every copy has finished using it. The original player can go out of scope. To reset a pooled player, keep the untouched prototype, assign `actor = prototype` and reacquire all pose views. Bind a fresh prototype when the rig changes.

In an MSVC Release CPU test with 65,536 vertices, 128 bones and four morph targets, spawning 24 players by binding each took 20.18 ms. One bind and 24 copies took 0.83 ms. These are medians of 11 trials after two warm-ups. Both paths produced matching poses. This measures construction alone.

## Skip a held pose

With assets enabled, include [skin-cache.hpp](skin-cache.hpp). Once the actor and its bound player are in their final locations, keep one cache beside them. For the ribbon above, replace the playback loop with the following.

```cpp
anim::SkinCache cache(scene, ribbon, player);
for (int tick = 0; tick <= 120; ++tick) {
    if (!player.advance(1.0 / 60) || !cache.publish())
        throw std::runtime_error("Cannot update the ribbon");
}
```

Advance the clock and apply any IK, layers and morph edits every tick. The cache keeps the last evaluated joint matrices and morph weights. An exact repeat retains the skinned vertices, draw bounds and deformation revision. The standard devices then skip the unchanged vertex upload. This helps doors and machines that hold a pose. Continuously changing poses still cost a skin and the input comparison.

Keep the rig immutable. Use a single writer for these vertices. The scene, actor and player must outlive the cache and stay at stable addresses. Recreate it when replacing any of them. Call `cache.reset()` after rebinding or externally editing output data. A change to the shared scene deformation revision forces another skin, so alternating actors in one scene can cancel the savings. A failed publish returns false. Repair the input and retry before drawing.

Use `actor.skin(scene, player)` to disable reuse. Keep calling `actor.skin(scene, player, true)` every required motion frame for packed previous positions. The cache covers current-pose output only. See the [repeat, joint and morph checks](import-tests.cpp).

## Control playback

| Operation | Contract |
| --- | --- |
| `staged.resumeFrom(live)` | Bind a new player to the replacement rig first. Resume both sides of an ordinary fade by unique, nonblank, case-sensitive clip names. Each keeps its loop setting and relative time. Equal durations retain exact seconds. A zero-length source maps to the beginning if looping and the end otherwise. Elapsed and total fade time stay in seconds. A missing or ambiguous name, a frozen source pose, an unbound player or self-transfer returns false without changing playback. Reapply procedural edits and reset geometry history on replacement. Keep speed and pause in the host. See [the viewer](../../examples/model-viewer/clip-player.hpp). |
| `play(id, loop, fadeSeconds)` | Starts at zero. The outgoing clip advances during a smoothstep crossfade. Interrupting a fade captures the visible blend. Use `rig.clip(name)` or `rig.bone(name)` for a first match. A miss returns −1. |
| `advance(dt)` and `seek(seconds)` | Supply finite nonnegative seconds. Advance from a host-owned clock. Seek discards fades. One-shots hold the final pose and report `finished()`. Loops wrap at the exact end. Pausing means skipping the update. |
| `layer(id, seconds, weight, additive, rootBone, loop)` | Apply only keyed channels after sampling. Use a subtree root to mask bones or −1 for the whole skeleton. Keyed morphs still apply. Additive layers apply local differences from rest. Earlier layers feed later ones. Layers and manual adjustments expire on the next sample. |
| `rotate`, `aim` and `reach` | Apply a local quaternion, limit a forward axis swing in radians or solve a two-link chain with an explicit pole. Supply targets and poles in actor space. Unreachable goals clamp without stretching. For exact two-link contact, use rigid links with uniform scale and check the resulting end position. |
| `morph(name, value, weight)` and `retimeMorph(name, seconds)` | Drive all matching shapes or resample matching curves of the current clip, preserving independent weights across mesh instances. Blend weights are in [0,1]. |
| `sampleCues` | Host-owned ordered markers fire in `(from,to]` on an unwrapped timeline. Use a negative initial time to include a cue at zero. Pass loop duration zero for one-shots. Names are borrowed views. Requests above 4,096 hits fail. |

For a code-authored rig construct parent-first bones, bindings, rest vertices and corresponding normalized influences. Add optional sparse morphs and clips. [The arm test](tests.cpp) demonstrates construction, interpolation, layering, IK, mirrored scales, motion, cues and failure handling. Call `rig.validate(error)` for diagnostics. Check all boolean results. Do not render a failed sample.

`locals()`, `joints()` and `weights()` expose views of the current pose. `player.skin(output)` takes exactly one distinct output vertex per rest vertex. Active morphs accumulate directly in the output before skinning. For packed motion the player saves each previous position before writing the new pose. `minimum()` and `maximum()` refer to the last successful skin. For a custom GPU path, `player.writePalette(matrices)` takes one `glm::mat4` per **binding**, in binding order. Each matrix is the actor-space joint transform multiplied by its inverse bind. Apply morphs before skinning. The host owns palette upload, shaders, bounds and GPU synchronization on that path.

## Import a model for play

`model.mjs` is the import that games and the viewer share. It reads `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` and `.usdz` files. [What each format keeps](../../docs/import-support.md). It takes an ordinary export, prepares what the compilers below need and writes a rig for a model with animation or a static pack for a still one.

```sh
node raysynapse/animation/model.mjs hero.glb out/hero
```

```text
hero.glb imported, 9 draws, plays Breathe, Stride, Wave
Wrote out/hero.rig
```

A file that is not glTF becomes a GLB in memory first, in [convert.mjs](../assets/convert.mjs), so everything below holds for it too. FBX, OBJ and OpenEXR files need the readers in `packages/readers` of a checkout.

The rig also gets [simpler versions](../../docs/lod.md#animated-models-on-a-stage) of the triangles, and clusters that follow the joints for a detailed model. `--no-virtual-geometry` leaves the clusters out and `--no-detail-levels` both. They are optional chunks of the scene pack inside the rig, so an older reader still draws the model. They need version 2 of the format. A stage uses the versions by itself. Your own loop gets them from `ReadOptions::detail`, with draws, vertices and indices that count from those of the actor. Skin weights are then rounded to parts of 2,047.

A model without clips becomes a still. A `.vrm` avatar, and a model with a skin and shape keys, keep their joints anyway, for [faces](../../docs/faces.md) and [parts that swing](../../docs/swinging-parts.md). `--animated` keeps any skeleton.

From a script, call `importModel(input, output)` and print `report(name, result)`, or `failure(name, error)` after a refusal. The result has `draws`, `clips`, the material names in `materials`, the notes in `dropped`, `leftOut` and `frozen` when the animation could not be used and the model was imported as a still.

- Before compiling, it decodes Draco and Meshopt geometry and WebP images, moves a texture transform shared by a material's maps into the UVs, packs separate occlusion into the surface map and keeps the pattern of a glow texture in that map's alpha, which [scales emission](../../docs/meshes.md#paint-and-texture).
- A glow texture with several colours glows in their average colour, and the report says so. A glow or occlusion map on another UV map is skipped with a note.
- KTX2 (`KHR_texture_basisu` ETC1S and UASTC) images import directly without a PNG or JPEG fallback. Extensions the renderer does not draw (such as clear coat, transmission, sheen, anisotropy, lights, cameras or unknown optional extensions) and extra unused UV maps are listed as left out—nothing is dropped silently. A required extension it cannot read or conflicting per-slot UV/transform mappings stops the import by name. See the [automated import support matrix](../../docs/import-support.md).
- [model-report.mjs](model-report.mjs) has no dependencies. `foresee(json)` gives the clips, refusals, notes and left-out features from the glTF JSON alone, and `foreseeLines` words them the same way for the browser viewer and the game build.

The [starter importer](../../examples/starter/import.mjs) adds the game's own rule on top, the player and the clip of each action from `game.json`.

## Compile glTF

Install the [offline compiler dependencies](../assets/README.md#compile-a-static-gltf-scene) where Node can resolve them from `raysynapse`. Use the same Node command on Windows and for browser assets.

```sh
node raysynapse/animation/compile.mjs models/arm.glb out/arm.rig
```

For KTX2 append a trusted Basis transcoder directory as the third argument. Without a decoder, an optional `KHR_texture_basisu` or `EXT_texture_webp` map can use its embedded core PNG or JPEG. Keep the image in `texture.source` and declare its MIME type. Required extensions never silently switch to the core image. The compiler has no WebP decoder.

JPEG maps use the [ordinary image limits](../assets/README.md#compile-a-static-gltf-scene). The `encodeImage` hook receives PNG for a JPEG source and the selected KTX2 when one exists. Return a supported PNG or supply `basisDirectory` for KTX2 output. A pass-through hook still needs that transcoder. Map names come from the selected image or a generated index. Give alternatives the same logical name when saved bindings must survive a decoder change. Generate the material sidecar with the same compile.

The compiler atomically replaces the output on success. Use a different path from the source model. A conversion failure leaves the prior file in place. Rebuild from source to revert an edit. Add `-DRAYSYNAPSE_TEST_GLTF=ON` to the CMake invocation to generate a [GLB with joints and a cubic morph](gltf-tests.mjs) and run it through the same [reader checks](import-tests.cpp) as the procedural ribbon.

For [live animation previews](../../docs/playback.md#reload-a-running-scene), put `--require-clip` before the input path or pass `{ requireClip: true }` to `compileRig`. Use a separate `.rig` destination. This rejects zero compiled clips, including exports animated only in a different scene. It accepts a single key. Check motion and stage compatibility in the player. Omit the option for a rig with no clips.

- Use the default glTF 2.0 scene or the first available scene. Keep mesh instances and joint ancestors in that tree. Use unique names for addressed bones and clips. Bake constraints and shear into local translation, quaternion rotation and scale. The host owns world placement, root motion policy, semantic joint aliases and event mappings.
- Export triangles with positions and authored normals. Give each mapped surface [one common UV set](../../docs/engineering/import-report.md#keep-the-right-uv-map). Its index may differ between materials. The compiler preserves supplied tangents and packs the selected coordinates as UV0. Bake animated UVs before export. The compiler decodes Meshopt, dequantizes attributes and generates missing UV tangents using MikkTSpace. Supply paired `JOINTS_0` and `WEIGHTS_0` and optionally set 1. Up to eight nonzero influences are sorted and normalized. Each skin has independent inverse binds. Unskinned attachments receive one rigid binding.
- Export shape labels in `extras.targetNames`. Sparse position, normal and tangent deltas apply in bind space. Bake TRS and weight tracks with increasing times in seconds and STEP, LINEAR or CUBICSPLINE interpolation. Rotation keys use XYZW order. Linear rotation uses spherical interpolation. Cubic tangents are derivatives per second.
- Use PNG, JPEG or KTX2 maps with transforms baked into the selected UV set. Supply base colour, tangent normal and packed metallic-roughness textures. Pack optional occlusion in the red channel of the same data map. Bake emission to a constant factor. The compiler retains alpha mode, cutoff, sidedness and the PBR factors. Bake other effects before export.
- `compileRig(pathOrGlbBytes, output, options)` in [gltf.mjs](gltf.mjs) accepts a path or binary GLB. Optional `preserveMaterial(name, material)` and synchronous `encodeImage(entry)` hooks let hosts choose compression. `encodeImage` returns a glTF image. Set `texturePrefix` for a host namespace.
- Pass a [material collector](../materials/README.md) to `compileRig` to export a matching sidecar. The optional `describeMaterial(source, record, textures)` callback receives a glTF material, its pack record and one shared descriptor array. `textures[i].getName()` gives the exact output name, including any prefix. Use unique names for material and map records.
- [writeRig](pack.mjs) is the low-level procedural writer.

## Binary contract

The default little-endian prefix starts with `SKIN0002` (v2): the eight-byte signature, three unsigned 32-bit header fields (`version = 2`, `requiredFeatures`, `headerFlags`), a length-prefixed UTF-8 `toolRevision` (`0–128` bytes), and counts for bones, bindings, vertices, morphs and clips. Each scalar is 32 bits. Names are length-prefixed UTF-8 bytes. Records are contiguous and unpadded.

1. Bones store name, signed parent index (−1 for roots), translation, XYZW rotation and scale.
2. Bindings store a bone index and a column-major inverse bind matrix. Each vertex then has eight binding indices followed by eight weights.
3. Morphs store name, rest weight, delta count and sparse entries of vertex index plus float3 position, normal and tangent deltas.
4. Clips store name, duration and track count. Tracks store channel, target, interpolation and key count, followed by scalar times and float4 samples. Channels 0–3 select translation, rotation, scale and weight. Interpolation 0–2 selects step, linear and cubic. Cubic samples store incoming derivative, value and outgoing derivative per key. A weight uses X and addresses a morph.
5. A `SKIN0002` rig holds `extensionCount` (`0–64`) tagged TLV extension chunks (`char tag[4]`, `uint32 version >= 1`, `uint32 flags`, `uint32 byteLength`, `payload`). Optional chunks (`flags == 0`) are skipped cleanly by older v2 readers; nonzero `headerFlags`, unknown flag bits, required unknown chunks or unknown `requiredFeatures` bits are rejected by name with the file, version, reader version (`v1..v2`) and rig rebuild command. A new section is always a chunk in this table, never an untagged trailer.
6. The ordinary [scene pack](../assets/README.md) follows with signature `SCENE002` (or `SCENE001` in legacy `SKIN0001` rigs), a single identity root and the same vertex count. `appendActor` reads both `SKIN0002` (v2) and `SKIN0001` (v1) transparently, and populates `RigPackInfo` when `ReadOptions::info` is supplied. Hosts can still supply custom eight-byte `signature` and `meshSignature` values in [ReadOptions](import.hpp). Material lobes travel as the optional `LOBE` chunk in the embedded scene pack's extension table, not the rig's ([layout](../assets/README.md#material-lobes-the-lobe-chunk)); the rig's lobe maps index the embedded pack's textures and move with them when the actor is appended. See [Compiled asset format stability](../../docs/releases.md#compiled-asset-format-stability-0x).

The reader limits a pack to 16,384 nodes, 65,536 bindings, 2,000,000 vertices, 8,192 morphs, 8,000,000 sparse deltas, 4,096 clips, 250,000 tracks and 8,000,000 stored samples. Budget for rest and deformed vertices, pose buffers, textures and upload bandwidth separately.

## Follow the deformed surface

A joint can leave one end of a sheet still while pulling the other end up. The transformed rest normals can miss that slope. Use [SurfaceFrames](surface.hpp) after skinning when the mesh itself should determine the shading. Leave it out to keep authored normals and tangents.

```cpp
#include <raysynapse/animation/surface.hpp>
#include <stdexcept>

raysynapse::animation::SurfaceFrames frames;
// Bind once with the rest vertices of an independently indexed surface.
// The index triplets refer to the full scene. firstVertex is the slice's base.
if (!frames.bind(restVertices, triangleIndices, firstVertex))
    throw std::invalid_argument("Check surface indices, positions, UVs and mirror seams");

// After each successful skin, before the upload of this pose.
if (!frames.update(deformedVertices))
    throw std::runtime_error("Check the vertex count and finite positions");
```

Use the same vertex order and span size for both calls. Split vertices along hard edges and texture seams, especially at reflected islands. Bind again after UV or topology changes. Use one instance per independently updated surface. Publish the changed vertices with the normal scene deformation revision. The helper adds no upload or revision of its own.

Bind caches the triangle indices, corner angles and UV directions. Update accumulates current face normals and U directions with those fixed weights, then orthogonalizes each tangent. This CPU approximation works best for modest stretch. It does not reproduce a particular normal-map baker. Collapsed rest triangles use equal weights. Current collapsed triangles contribute nothing. A zero total leaves the input frame alone. Degenerate UVs use the projected input tangent or a perpendicular axis. Previous positions, colour, UVs and bounds stay intact.

Use a consistent winding. Mirroring the geometry reverses its face orientation. Preserve the authored path for custom normals, severe stretch or collapsing folds where this convention is unsuitable. Check the [ticket example](../../examples/night-line/README.md#bend-the-ticket) for a selected draw and an independent geometry comparison.
