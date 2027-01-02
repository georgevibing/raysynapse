# GPU skeletal skinning

On Direct3D 12, WebGPU and [native Vulkan](../raysynapse/device/README.md#try-vulkan) the graphics card poses characters before drawing, using rest vertices, joint influences and a palette per actor.

## Turn it on

For Vulkan, follow the [deformation example](../raysynapse/device/tests/pictures/deformation-tests.cpp). Check `Pipeline::directSkinning()` for direct writes.

[Stage](stage.md#pose-crowds-on-the-gpu) handles this setup for you. For smaller CPU uploads, see [skinned vertex ranges](skin-ranges.md).

**CPU skinning is the default** because a missing palette or an incomplete deformation tail gives the wrong pose. A tier edit in `raster.hpp` cannot build a skeleton. In `prepared`, after supplying the setup below, set `q.skinning = &skinning;` and in CMake add `raysynapse_stage_skinning(game)`. In your loop keep the setup alive, set `scene.poser = &skinning;` and update its palettes before drawing. There is no Effects switch. Remove both pointers to return to CPU poses. Do not combine with compute bend or explicit triangle order.

### What the caller supplies

- **A deformation tail.** `Scene::deform.firstDraw` and `firstVertex` mark the last vertices of `Scene::vertices`.
- **One `render::SkinActor` per mesh** with rest vertices, `render::SkinWeights` (8 joints, 8 weights), palette size and its first scene vertex. Actors fill the tail contiguously, in order, up to the last vertex. `animation::skinActor` tags the actor with its `Rig` address, so keep the rig in place.
- **One palette per actor**, written before every `Pipeline::draw`. A palette matrix maps bind space to the draw's local space: joint world × inverse bind, as `Player::writePalette` writes it.

`render::Skinning` ([skinning.hpp](../raysynapse/render/skinning.hpp)) needs GLM only.

### Pose actors yourself

Append actors after static content. Supply your `scene`, `config`, rig paths and clip index to this [adapter](../raysynapse/animation/skinning.hpp).

```cpp
#include "raysynapse/animation/import.hpp"
#include "raysynapse/animation/skin-range.hpp" // CPU fallback below
#include "raysynapse/animation/skinning.hpp"
#include "raysynapse/device/pipeline.hpp"
#include "raysynapse/render/skinning.hpp"
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>

using namespace raysynapse;

// Keep these objects in place. Players and the setup refer to the rigs by address.
std::array actors{animation::appendActor(scene, walkerPath), animation::appendActor(scene, runnerPath)};
std::array<animation::Player, 2> players;
for (std::size_t i = 0; i < actors.size(); ++i)
    // Keep CPU skinning available for the fallback below. For GPU only, use bindPose.
    if (!players[i].bind(actors[i].rig) || !players[i].play(0))
        throw std::runtime_error("Cannot play the actor clip");

const auto walkerWeights = animation::skinWeights(actors[0].rig);
const auto runnerWeights = animation::skinWeights(actors[1].rig);
const std::array setup{animation::skinActor(actors[0].rig, walkerWeights, actors[0].firstVertex),
                       animation::skinActor(actors[1].rig, runnerWeights, actors[1].firstVertex)};
render::Skinning skinning(scene, setup); // throws on invalid setup

gpu::Quality quality;
quality.skinning = &skinning;
std::optional<gpu::Pipeline> pipeline; // declared after skinning, so destroyed first
pipeline.emplace(scene, config, quality);

// Write every palette and its draw bounds. Stop at the first failure.
const auto poseGpu = [&] {
    for (std::size_t i = 0; i < actors.size(); ++i) {
        const auto result = animation::writePose(actors[i].rig, players[i], skinning, i);
        if (result != animation::GpuPose::posed)
            return result;
        const auto box = skinning.bounds(i);
        for (auto& draw : std::span(scene.draws).subspan(actors[i].firstDraw, actors[i].drawCount)) {
            draw.minimum = box.minimum;
            draw.maximum = box.maximum;
        }
    }
    return animation::GpuPose::posed;
};
```

Call `poseGpu` once per frame after advancing the players and draw only when it returns `posed`, as the [CPU fallback](#cpu-fallback) shows. Without a `Player`, use `skinning.setPalette(actor, matrices)` or `skinning.writePalette(actor, fill)` and check the result before drawing.

Stage the compute shader next to the stock shaders:

```cmake
raysynapse_stage_pipeline(my-game)
raysynapse_stage_skinning(my-game) # Stages all three weight layouts.
```

### Share the scene's rest pose

For a fixed list with identical rest vertices at the end of the scene:

```cpp
render::Skinning skinning(scene, setup, render::Skinning::Rest::scene);
```

Keep the scene in place and its tail unchanged while `skinning.borrowsRest()` is true. Prefix edits, palette changes and visibility changes are safe. Reacquire `rest()` after vector reallocation or reshape. Destroy a borrowing setup before CPU deformation.

### Write poses straight into the scene

Request direct output independently of CPU rest ownership.

```cpp
using Skin = raysynapse::render::Skinning;
Skin skinning(scene, setup, Skin::Rest::scene, Skin::Output::scene);
quality.skinning = &skinning;
raysynapse::gpu::Pipeline pipeline(scene, config, quality);
const bool direct = pipeline.directSkinning();
```

The shader writes into the device's scene buffer. CPU rest vertices remain available for recovery. Restrict `Pipeline::edit` vertex uploads to the prefix, even on fallback. Change shapes with `reshape`. Omit the fourth argument for separate output.

### Share weights

```cpp
using Skin = raysynapse::render::Skinning;
Skin skinning(scene, setup, Skin::Rest::scene, Skin::Output::scene, Skin::Weights::compact);
const auto d3d12Bytes = skinning.weightStride() * skinning.weightRows();
const auto webgpuBytes = skinning.weightStride() * skinning.vertices();
```

`compactWeights()` reports four GPU slots. Five active weights anywhere keep eight throughout, pairing 16-bit joint indices. Float precision and order survive.

Matching spans and joint counts share CPU, Direct3D 12 and Vulkan rows. Choose `Weights::shared` for 64-byte weights. WebGPU expands at upload. Check `sharedWeights()`. Use `influence(i)` for one vertex. `influences()` retains a flat copy.

Restage missing shaders with `raysynapse_stage_skinning`. Check both layouts with the [probe](../examples/skin-probe/README.md#compact-weights), `--compact` and `--pairs`.

### Add and remove actors while the game runs

Start empty. Add or remove actors between frames with a [scene edit](../raysynapse/device/README.md#edit-a-scene-under-its-pipeline). Declare the tail when the first actor arrives.

```cpp
render::Skinning skinning(scene); // No actor yet.
gpu::Quality quality{.photometric = true};
quality.skinning = &skinning;
gpu::Pipeline pipeline(scene, config, quality);

// Later, between two frames. `rig` is your model and `triangles` its indices.
const auto firstVertex = std::uint32_t(scene.vertices.size()), firstIndex = std::uint32_t(scene.indices.size());
const auto firstDraw = std::uint32_t(scene.draws.size());
scene.vertices.insert(scene.vertices.end(), rig.vertices.begin(), rig.vertices.end());
for (const auto index : triangles)
    scene.indices.push_back(index + firstVertex);
scene.draws.push_back({node, material, firstIndex, std::uint32_t(triangles.size()), {}, {}});
if (scene.deform.firstVertex == UINT32_MAX) // The first actor starts the tail.
    scene.deform.firstVertex = firstVertex, scene.deform.firstDraw = firstDraw;

const auto weights = animation::skinWeights(rig);
const std::size_t actor = skinning.add(animation::skinActor(rig, weights, firstVertex));
const render::SceneEdit::Range indices{firstIndex, std::uint32_t(triangles.size())}, draws{firstDraw, 1};
pipeline.edit({.indices = {&indices, 1}, .draws = {&draws, 1}});
```

| Call | Effect |
|---|---|
| `add` | Returns the actor number for palette writes. A free tail range starts in its rest pose without motion. Omit these vertices from the edit. |
| `remove` | Frees the number, vertices and palette rows. Hide or reuse the draws yourself. |
| `follow` | Updates the tail location. `add` calls it. If the tail moved without an addition, call it before `Pipeline::edit`. |
| `restart` | Drops the previous pose, for instance after teleporting. |
| `reshape` | Replaces one actor's rest vertices. Apply shape keys with `animation::morphRest(rig, player, vertices)`, then write the palette. Give both calls `animation::morphRuns(rig)` to update only the affected vertices. |
| `scene.poser = &skinning` | Makes a pipeline or forward Device reject a missing setup. The stage sets it. |

### Skip actors nobody sees

Hide unused detail levels. [Stage](stage.md) does this automatically.

```cpp
(void)skinning.show(actor, false); // Its draws are hidden. The device skips it.
(void)skinning.show(actor);        // Before its draws appear again.
```

An actor keeps its number and returns without motion.

### Behavior and compatibility

- **Bounds.** The renderer culls with draw bounds. Update every draw of the actor from `Skinning::bounds(actor)` after writing its pose. For stable shadow and camera fits, use `animation::clipBounds(rig)` from [motion-bounds.hpp](../raysynapse/animation/motion-bounds.hpp) and check the returned optional.
- **Colours per actor.** Actors share their rig's vertices. To dye one, change `scene.vertices` first and set `actor.rest = std::span(scene.vertices).subspan(actor.firstVertex, rig.vertices.size())`.
- **The GPU owns the tail.** Do not change `Scene::deform.revision` while this pipeline exists. Change the tail layout only with a scene edit. The deformed vertices never return to `scene.vertices`.
- **Works with** `Pipeline::edit`, `setTargets`, `renderTo`, `present`, `Quality::alternateRaster` and `selectRaster`. Poses and motion carry over an edit, also when the vertex buffer grows. The first view of a window frame poses the tail and the others share it. With `Quality::temporalScale`, a camera cut drops that view's history and keeps the shared pose.
- **Packed motion.** With `Effects::packedMotion` the kernel writes the previous position and packed RGB8 into COLOR, like `Player::skin(output, true)`. Leave `firstPackedDraw` at its default. Without packed motion, deformation produces no velocity and temporal accumulation may ghost.

### CPU fallback

A pipeline uses one skinning path for every actor. If `writePose` returns `GpuPose::morphs`, send the shape with [`reshape`](#add-and-remove-actors-while-the-game-runs) or publish every actor on the CPU with [`skinRange`](skin-ranges.md).

```cpp
bool cpu = false, primed = false;

const auto poseCpu = [&](bool motion, bool cut) {
    // A first or cut motion frame publishes twice so previous equals current.
    const int passes = motion && (!primed || cut) ? 2 : 1;
    for (std::size_t i = 0; i < actors.size(); ++i)
        for (int pass = 0; pass < passes; ++pass)
            if (!animation::skinRange(scene, actors[i], players[i], motion))
                return false;
    primed = true;
    return true;
};

// Returns false without drawing when any pose is rejected.
const auto drawFrame = [&](double dt, const render::ViewInput& view, const gpu::Lighting& lighting,
                           const gpu::Effects& effects) {
    for (auto& player : players)
        if (!player.advance(dt))
            return false;
    if (!cpu) {
        const auto result = poseGpu();
        if (result == animation::GpuPose::invalid)
            return false;
        if (result == animation::GpuPose::morphs) {
            pipeline.reset(); // std::optional::reset destroys the GPU pipeline first
            quality.skinning = nullptr;
            pipeline.emplace(scene, config, quality);
            cpu = true;
        }
    }
    if (cpu && !poseCpu(effects.packedMotion, view.cut))
        return false;
    pipeline->draw(view, lighting, effects);
    return true;
};
```

Destroy the GPU pipeline before the first `skinRange` call, which changes the tail revision. Apply lights, shadow pages, material maps and the HUD to it again. Set `primed = false` when you turn packed motion on later.

## Cost

For palette playback, `animation::Player::bindPose(rig)` keeps joints and clip state and releases CPU vertex work buffers. Keep the rig alive and immutable. Sampling, layers, morph weights and palette writes still work. Get bounds from the GPU skinning setup. On this binding `Player::skin` returns false without touching its output and the player's own bounds stay zero. Call `bind(rig)` again before CPU skinning. Either call rejects an invalid rig without changing the prior binding.

| Resource | Cost |
|---|---|
| CPU storage | The default copies every rest vertex. `Rest::scene` compares the bytes once and saves 64 bytes per vertex. The first valid `reshape` copies the whole tail into private storage and can stall a frame. Both paths own their influences. |
| Initial upload | A fixed setup above 262,144 vertices uploads during pipeline construction. On Direct3D 12 and Vulkan each batch waits for its copy and reuses up to 32 MiB of staging. Smaller and editable setups upload with their first pose. Later only new and reshaped actors need uploads. |
| Each posed frame | Uploads 48 bytes per joint, 96 with packed motion, plus 16 bytes per group of neighbouring vertices. No readback or wait. Still poses without packed motion skip the upload. |
| Posed vertices | Only what the view or shadows draw. [Simpler versions](lod.md) use fewer vertices. [Some features need whole bodies](engineering/how-it-works.md#skinning). |
| Immutable shapes | Use `Rest::fixedScene` with `Weights::shared` or `Weights::compact` for repeated bodies that never change shape. It borrows the scene tail. Calling `reshape` on a live actor throws `std::logic_error`. If every repeated weight span also has byte-identical rest vertices, Direct3D 12 and Vulkan keep the first copy. Check `restRows()`. WebGPU keeps all rest vertices. |
| Device memory | Rest vertices take 64 bytes per stored row. Weights take 64 bytes per row by default, 48 with paired indices or 32 with four slots. For a fixed cast count stored rows on Direct3D 12 and Vulkan and vertices on WebGPU. Sharing can split a dispatch at actor boundaries. Compact shaders can produce small rounding differences in vertex positions. A separate result takes another 64. Direct output skips that buffer and the copy after each dispatch. Fixed setups reserve exactly the declared vertices. Each view that poses adds 96 bytes per joint, once on WebGPU, twice on Vulkan and three times on Direct3D 12. Editable setups keep spare capacity for growth. Device allocation alignment still applies. `SceneStorage::skinning` counts the pose buffers beside the existing scene vertices. |
| Packing | Direct3D 12 and Vulkan pack straight into staging. WebGPU uses up to 1 MiB of temporary packing space. After the first successful upload, reshaping a fixed actor sends only rest vertices. Recreating the device uploads both streams again. The skinning shader still requires four storage bindings. |
| Switching to the CPU | Creates a pipeline, which can stall. |

## Limits

- **Experimental.** The raster path has not passed [qualification](qualification.md) and use with D3D12 ray tracing (DXR) is unverified. Compare both on your hardware with the [skinning probe](../examples/skin-probe/README.md).
- **[CPU fallback](#cpu-fallback)** requires an explicit switch.
- **Sizes.** Up to eight influences per vertex, 65535 × 128 tail vertices and 65536 joints across actors.
- **WebGPU** also needs four storage buffers per shader stage, each skinning buffer within `maxStorageBufferBindingSize` and at most `maxComputeWorkgroupsPerDimension` × 128 tail vertices.
- **Direct output** requires fixed actors. WebGPU uses separate output if the tail's byte offset violates `minStorageBufferOffsetAlignment`. Check `pipeline.directSkinning()` after each device creation.
- **Morph targets.** Use `Skinning::reshape` for active targets. See [motion after growth or a failed frame](engineering/how-it-works.md#skinning).
- **Borrowing.** A new device reads the current scene tail. The setup checks its location, count and deformation revision. It cannot detect direct writes that change bytes without publishing a revision. Use the default copy when another system can write those vertices.
- **Results stay on the GPU.** Use the `Player` pose or CPU skinning for collisions and picking. With packed motion, COLOR loses alpha and higher colour precision.
- **Not combined.** `Quality::computeBend` cannot be combined with skinning, because both own the tail.
- **Threads and lifetime.** Change palettes only between draws, on the render thread. The `Skinning` object must outlive the pipeline and cannot be copied or moved.

## When it fails

- **WebGPU skinning allocation.** An immediate failure preserves the old buffers and groups. Free memory and retry with matching scene and pose data. After `Unconfirmed WebGPU skinning allocation`, recreate the pipeline first.
- **The setup throws `std::invalid_argument`.** It names non-finite rest data, positive weights on out-of-range joints (zero-weight slots need no valid joint), negative or non-finite weights, sums outside 1 ± 0.001, gaps, overlaps, a missing tail, more than 65535 × 128 vertices or more than 65536 joints. `add` throws the same way and leaves the setup as it was.
- **Borrowed rest vertices differ.** Construction rejects even a colour or tangent difference. Match the bytes or omit `Rest::scene`. If the tail or its revision changed later, restore the original scene or create a new setup from the matching data. Give `reference` a separate output buffer.
- **`writePose` returns `GpuPose::invalid`.** A wrong rig, even of the same size, an unbound player or a non-finite pose. Reject the frame and fix the input.
- **`writePose` returns `GpuPose::morphs`.** Use `reshape` or the [CPU fallback](#cpu-fallback).
- **`setPalette` or `writePalette` returns false.** A wrong size or a non-finite matrix. The previous palette stays.
- **The draw throws.** `Scene::deform.revision` changed, or the tail layout changed without a scene edit.
- **An edit throws `std::invalid_argument`.** The tail moved and the setup did not `follow`. Nothing changed. On WebGPU an edit throws `std::length_error` when the tail no longer fits one storage buffer of the device.
- **`Skinning::Output::scene owns the tail`.** A vertex upload would overwrite positions used for motion. Restore the CPU tail and retry with only the changed prefix. Send actor shapes through `reshape`.
- **`add`, `remove` or `follow` throws `std::logic_error`.** A setup built from a list of actors stays fixed. Build it from the scene alone.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#skinning)
