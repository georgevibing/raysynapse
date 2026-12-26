# GPU skeletal skinning

Your characters deform on the graphics card, on Direct3D 12 and WebGPU. From your rest vertices, joint influences and one palette per actor, the device skins every actor into the vertex stream before any scene pass.

## Turn it on

The [stage](stage.md#pose-crowds-on-the-gpu) does all of this for you. Read on to drive it yourself. To upload less with CPU skinning, see [skinned vertex ranges](skin-ranges.md).

**CPU skinning is the default** because a missing palette or an incomplete deformation tail gives the wrong pose. A tier edit in `raster.hpp` cannot build a skeleton. In `prepared`, after supplying the setup below, set `q.skinning = &skinning;` and in CMake add `engine_stage_skinning(game)`. In your loop keep the setup alive, set `scene.poser = &skinning;` and update its palettes before drawing. There is no Effects switch. Remove both pointers to return to CPU poses. Do not combine with compute bend or explicit triangle order.

### What the caller supplies

- **A deformation tail.** `Scene::deform.firstDraw` and `firstVertex` mark the last vertices of `Scene::vertices`.
- **One `render::SkinActor` per mesh** with rest vertices, `render::SkinWeights` (8 joints, 8 weights), palette size and its first scene vertex. Actors fill the tail contiguously, in order, up to the last vertex. `animation::skinActor` tags the actor with its `Rig` address, so keep the rig in place.
- **One palette per actor**, written before every `Pipeline::draw`. A palette matrix maps bind space to the draw's local space: joint world × inverse bind, as `Player::writePalette` writes it.

`render::Skinning` ([skinning.hpp](../engine/render/skinning.hpp)) needs GLM only.

### Pose actors yourself

The adapter in [animation/skinning.hpp](../engine/animation/skinning.hpp) writes a `Player` pose. Append every actor after the static content, then create the setup and the pipeline. `scene`, `config`, both rig paths and the clip `0` are yours.

```cpp
#include "engine/animation/import.hpp"
#include "engine/animation/skin-range.hpp" // CPU fallback below
#include "engine/animation/skinning.hpp"
#include "engine/device/pipeline.hpp"
#include "engine/render/skinning.hpp"
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>

using namespace engine;

// Keep these objects in place. Players and the setup refer to the rigs by address.
std::array actors{animation::appendActor(scene, walkerPath), animation::appendActor(scene, runnerPath)};
std::array<animation::Player, 2> players;
for (std::size_t i = 0; i < actors.size(); ++i)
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
engine_stage_pipeline(my-game)
engine_stage_skinning(my-game) # skin.dxil and skin-posed.dxil on Windows, skin.wgsl on WebGPU
```

### Add and remove actors while the game runs

Build the setup from the scene alone and it starts empty. Actors then arrive and leave between frames, together with a [scene edit](../engine/device/README.md#edit-a-scene-under-its-pipeline). The scene needs no deformation tail until the first actor arrives.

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

- **`add`** places an actor in a free part of the tail and returns the number to write its palette with. It starts in its rest pose and its first frame has no motion. The edit need not list its vertices.
- **`remove`** frees the number, vertices and palette rows. Hide or reuse its draws yourself.
- **`follow`** takes the tail's new place after you moved it. `add` calls it. Call it yourself before `Pipeline::edit` when the tail moved and no actor was added.
- **`restart`** forgets one actor's earlier pose. Use it when an actor jumps to another place.
- **`reshape`** replaces one actor's rest vertices. For shape keys, apply the player's weights with `animation::morphRest(rig, player, vertices)`, then write the palette.
- **`scene.poser = &skinning`** makes a pipeline or forward Device created without this setup throw instead of drawing the rest pose. The stage sets it.

### Skip actors nobody sees

Tell the setup which actors no draw shows, such as levels of detail that are not in use. The [stage](stage.md) does this for its hidden copies.

```cpp
(void)skinning.show(actor, false); // Its draws are hidden. The device skips it.
(void)skinning.show(actor);        // Before its draws appear again.
```

A hidden actor keeps its number and may still take poses. Its first frame back has no motion, so it needs no `restart`.

### Behavior and compatibility

- **Bounds.** The renderer culls with draw bounds. Update every draw of the actor from `Skinning::bounds(actor)` after writing its pose. For stable shadow and camera fits, use `animation::clipBounds(rig)` from [motion-bounds.hpp](../engine/animation/motion-bounds.hpp) and check the returned optional.
- **Colours per actor.** Actors share their rig's vertices. To dye one, change `scene.vertices` first and set `actor.rest = std::span(scene.vertices).subspan(actor.firstVertex, rig.vertices.size())`.
- **The GPU owns the tail.** Do not change `Scene::deform.revision` while this pipeline exists. Change the tail layout only with a scene edit. The deformed vertices never return to `scene.vertices`.
- **Works with** `Pipeline::edit`, `setTargets`, `renderTo`, `present`, `Quality::alternateRaster` and `selectRaster`. Poses and motion carry over an edit, also when the vertex buffer grows. The first view of a window frame poses the tail and the others share it. With `Quality::temporalScale`, a camera cut drops that view's history and keeps the shared pose.
- **Packed motion.** With `Effects::packedMotion` the kernel writes the previous position and packed RGB8 into COLOR, like `Player::skin(output, true)`. Leave `firstPackedDraw` at its default. Without packed motion, deformation produces no velocity and temporal accumulation may ghost.

### CPU fallback

A pipeline skins its whole tail on the GPU or none of it. `writePose` returns `GpuPose::morphs` when a morph target with deltas has a nonzero weight. Then send the shape with [`reshape`](#add-and-remove-actors-while-the-game-runs) or switch to the CPU, and publish every actor with [`skinRange`](skin-ranges.md). This continues the example above.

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

- **First frame.** Rest vertices and influences upload once. Later only new and reshaped actors do.
- **Each posed frame** uploads 48 bytes per joint, or 96 with packed motion, plus 16 bytes for each group of neighbouring vertices, with no readback or wait. A still pose without packed motion skips all of it.
- **Only what a frame draws is posed,** in the view or in a shadow. A [simpler version](lod.md) uses fewer vertices. [Some features need whole bodies](engineering/how-it-works.md#skinning).
- **Device memory.** 192 bytes per tail vertex, rounded up to a power of two for a setup that grows. Palette buffers reserve 96 bytes per joint, once on WebGPU and once per frame slot on D3D12. `SceneStorage::skinning`, returned by `Pipeline::edit`, is the size in bytes after the next frame.
- **Switching to the CPU** creates a pipeline, which can stall.

## Limits

- **Experimental.** The raster path has not passed [qualification](qualification.md) and use with D3D12 ray tracing (DXR) is unverified. Compare both on your hardware with the [skinning probe](../examples/skin-probe/README.md).
- **Nothing falls back automatically.** Your code switches, as in the [CPU fallback](#cpu-fallback).
- **Sizes.** Up to eight influences per vertex, 65535 × 128 tail vertices and 65536 joints across actors.
- **WebGPU** also needs four storage buffers per shader stage, each skinning buffer within `maxStorageBufferBindingSize` and at most `maxComputeWorkgroupsPerDimension` × 128 tail vertices.
- **Morph targets.** `writePose` refuses active morph targets, and `Skinning::reshape` sends them as new rest vertices. Motion vectors follow the joints alone unless [temporal reconstruction](lighting-motion.md) can reuse the previous posed vertices. A shape change in the frame of a buffer growth, an actor added, shown again or restarted, or a retried dispatch has no motion vector. Set `ViewInput::cut` for that frame or pose those actors on the CPU.
- **Results stay on the GPU.** Use the `Player` pose or CPU skinning for collisions and picking. With packed motion, COLOR loses alpha and higher colour precision.
- **Not combined.** `Quality::computeBend` cannot be combined with skinning, because both own the tail.
- **Threads and lifetime.** Change palettes only between draws, on the render thread. The `Skinning` object must outlive the pipeline and cannot be copied or moved.

## When it fails

- **The setup throws `std::invalid_argument`.** It names non-finite rest data, positive weights on out-of-range joints (zero-weight slots need no valid joint), negative or non-finite weights, sums outside 1 ± 0.001, gaps, overlaps, a missing tail, more than 65535 × 128 vertices or more than 65536 joints. `add` throws the same way and leaves the setup as it was.
- **`writePose` returns `GpuPose::invalid`.** A wrong rig, even of the same size, an unbound player or a non-finite pose. Reject the frame and fix the input.
- **`writePose` returns `GpuPose::morphs`.** Use `reshape` or the [CPU fallback](#cpu-fallback).
- **`setPalette` or `writePalette` returns false.** A wrong size or a non-finite matrix. The previous palette stays.
- **The draw throws.** `Scene::deform.revision` changed, or the tail layout changed without a scene edit.
- **An edit throws `std::invalid_argument`.** The tail moved and the setup did not `follow`. Nothing changed. On WebGPU an edit throws `std::length_error` when the tail no longer fits one storage buffer of the device.
- **`add`, `remove` or `follow` throws `std::logic_error`.** A setup built from a list of actors stays fixed. Build it from the scene alone.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#skinning)
