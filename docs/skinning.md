# GPU skeletal skinning

**CPU skinning is the default** because a missing palette or an incomplete deformation tail gives the wrong pose. A tier edit in `raster.hpp` cannot build a skeleton. In `prepared`, after supplying the setup below, set `q.skinning = &skinning;` and in CMake add `engine_stage_skinning(game)`. In your loop keep the setup alive, set `scene.poser = &skinning;` and update its palettes before drawing. There is no Effects switch. Remove both pointers to return to CPU poses. Do not combine with compute bend or explicit triangle order.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Opt-in compute skinning for `engine::gpu::Pipeline` on D3D12 and WebGPU. The caller supplies rest vertices, up to eight joint influences per vertex and one palette per actor. The device skins the whole deformation tail and copies the result into the vertex stream before any scene pass. CPU skinning stays the default. To reduce its uploads, see [skinned vertex ranges](skin-ranges.md).

For characters that come and go, the [stage](stage.md#pose-crowds-on-the-gpu) does all of this for you. Read on to drive it yourself, or to [add and remove actors](#add-and-remove-actors-while-the-game-runs) in your own scene.

**Status.** The raster path is experimental and has not passed [qualification](qualification.md). Use with D3D12 ray tracing (DXR) is unverified. Run the [skinning probe](../examples/skin-probe/README.md) to compare GPU and CPU skinning on your hardware.

## What the caller supplies

- A scene with a declared deformation tail, `Scene::deform.firstDraw` and `firstVertex`, covering the last vertices of `Scene::vertices`.
- One `render::SkinActor` per mesh with rest vertices, `render::SkinWeights` (8 joints, 8 weights), palette size and its first scene vertex. Actors must fill the tail contiguously, in order, up to the last vertex. `animation::skinActor` also tags the actor with its `Rig` address, so keep the rig in place. `writePose` then returns `GpuPose::invalid` for any other rig, even one of the same size.
- One palette per actor, written before every `Pipeline::draw`. A palette matrix maps bind space to the draw's local space (joint world × inverse bind, as `Player::writePalette`).

`render::Skinning` ([skinning.hpp](../engine/render/skinning.hpp)) depends only on GLM. It copies and validates the setup once and throws `std::invalid_argument` for non-finite rest data, positive weights on out-of-range joints (zero-weight slots need no valid joint), negative or non-finite weights, sums outside 1 ± 0.001, gaps, overlaps, a missing tail, more than 65535 × 128 vertices or more than 65536 joints. Weights are renormalized like the CPU path.

## Usage

The adapter in [animation/skinning.hpp](../engine/animation/skinning.hpp) converts a `Rig` and writes a `Player` pose. [skinning-tests.cpp](../engine/animation/skinning-tests.cpp) exercises it.

Append every actor after the static content, then create the setup and the pipeline. Here `scene`, `config`, both rig paths and the clip index `0` are your content.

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

Call `poseGpu` once per frame after advancing the players. Draw only when it returns `posed`. The [CPU fallback](#cpu-fallback) shows the complete frame and handles the other results.

Without a `Player`, use `skinning.setPalette(actor, matrices)` or `skinning.writePalette(actor, fill)`. Both return false for a wrong size or a non-finite matrix and keep the previous palette. Check the result before drawing.

## Shader staging

Stage the compute shader next to the stock shaders.

```cmake
engine_stage_pipeline(my-game)
engine_stage_skinning(my-game) # skin.dxil and skin-posed.dxil on Windows, skin.wgsl on WebGPU
```

## Add and remove actors while the game runs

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

- **`add`** places an actor anywhere in the tail that no other actor uses and returns its number. Write its palette with that number. It starts in its rest pose and its first frame has no motion. An actor that cannot be used throws `std::invalid_argument` and leaves the setup as it was. You need not list the actor's vertices in the edit, because the device writes them itself.
- **`remove`** frees the number, the vertices and the palette rows for the next actor. Hide or reuse its draws yourself.
- **`follow`** takes the tail's new place after you moved it, for example to make room below it for static meshes. Actors keep their place relative to the start of the tail. `add` calls it. Call it yourself before `Pipeline::edit` when the tail moved and no actor was added. An edit with a setup that did not follow throws `std::invalid_argument` and changes nothing.
- **`restart`** forgets one actor's earlier pose, so the next frame draws it without motion. Use it when a hidden actor is shown again.
- **`reshape`** replaces one actor's rest vertices. For shape keys, use `animation::morphRest(rig, player, vertices)` to apply the player's weights as `Player::skin` does, then write the palette with `skinning.writePalette`. The default path tracks the joints alone. [Temporal reconstruction](lighting-motion.md) also tracks shape changes when it can reuse the previous posed vertices.
- Set `scene.poser = &skinning` so that a pipeline or forward Device created without this setup throws `std::invalid_argument` instead of drawing the rest pose. The stage sets it.
- A setup built from a list of actors stays fixed. `add`, `remove` and `follow` throw `std::logic_error` on it.

Storage for rest vertices, influences and results doubles when the tail outgrows it. `SceneStorage::skinning`, returned by `Pipeline::edit`, is the size in bytes after the next frame. On WebGPU an edit throws `std::length_error` when the tail no longer fits one storage buffer of the device.

## Behavior and compatibility

- **Uploads.** Rest vertices and influences upload with the first frame. Later only the ranges of new and reshaped actors are sent. A dispatched frame uploads 48 bytes per joint, or 96 with packed motion, plus a 16-byte profile. The device skips the upload, dispatch and vertex copy when no palette changed and neither this frame nor the last submitted one uses packed motion. D3D12 writes the palette buffer of the current fenced frame slot. WebGPU uses ordered queue writes. Skinning adds no readback or per-frame wait.
- **Device memory.** Each tail vertex adds 192 bytes, with 64 each for the rest vertex, the influence and the output. With a setup that grows, room is rounded up to a power of two. Palette buffers reserve 96 bytes per joint. WebGPU has one and D3D12 has one per frame slot in use.
- **The GPU owns the tail.** Do not change `Scene::deform.revision` while this pipeline exists. The next draw throws if the revision changed, or if the tail layout changed without a [scene edit](#add-and-remove-actors-while-the-game-runs). The deformed vertices never return to `scene.vertices`.
- **Scene edits.** `Pipeline::edit` works with skinning. After an edit the device skins the tail again, also when the vertex buffer was replaced by a larger one. Poses and motion carry over.
- **Render targets.** `setTargets`, `renderTo` and `present` work with skinning. The first view recorded for a present poses the tail and the others share the result. With `Quality::temporalScale` enabled, a camera cut drops that view's history and preserves the other views' shared pose. The [motion replay](../examples/kit-check/README.md#reproject-the-previous-pose) checks two cameras with one crowd.
- **Shape changes.** With temporal reconstruction and packed motion, each thread reads the previous position from its own output slot before replacing it. This needs 48 bytes per joint plus the profile, with no second position buffer. On buffer growth, an actor restart or addition, or a retry after an interrupted dispatch, the whole batch uses both palettes again. A simultaneous change of shape then has no vector of its own. Set `ViewInput::cut` for that frame or use CPU posing for those actors.
- **Second raster profile.** `Quality::alternateRaster` and `selectRaster` work with skinning.
- **Same algorithm as the CPU path.** Both blend affine matrices, use cofactor normals, orthogonalize the tangent and flip handedness on reflection. UVs are preserved, and so is RGBA without packed motion. Arithmetic order can differ, so do not expect identical bits.
- **Packed motion and temporal views.** With `Effects::packedMotion` the kernel writes the previous position and packed RGB8 into COLOR, like `Player::skin(output, true)`. The prior pose is the last one successfully submitted. The first frame and a direct window reset use the current pose instead. Leave `firstPackedDraw` at its default, because the whole tail is packed. Without packed motion, deformation produces no velocity and temporal accumulation may ghost.
- **Bounds.** The renderer culls with draw bounds. Update every draw of the actor from `Skinning::bounds(actor)` after writing its pose. For stable shadow and camera fits, use `animation::clipBounds(rig)` from [motion-bounds.hpp](../engine/animation/motion-bounds.hpp) and check the returned optional.
- **Ray tracing.** The D3D12 code refits the tail BLAS after a copy. This combination is unverified.
- **GPU only results.** Skinned vertices are not read back and are not authoritative for CPU collisions or picking. Use the `Player` pose or CPU skinning there. With packed motion COLOR holds the previous position and RGB8, so alpha and higher color precision are lost.

## Why linear blend skinning

Each palette matrix is the joint transform times its inverse bind matrix, as in the [glTF skinning tutorial](https://github.khronos.org/glTF-Tutorials/gltfTutorial/gltfTutorial_020_Skins.html). Blending these matrices linearly follows the same method as `Player::skin`. It can lose volume under large rotations, as described in the [direct methods course notes](https://skinning.org/direct-methods.pdf). [Dual quaternions](https://dcgi.felk.cvut.cz/home/zara/papers/KavanEtAll-TOG08.pdf) avoid that loss for rigid joints but need two phases to support scale and shear (§4.2). Linear blending handles both in one pass.

## CPU fallback

A pipeline skins its whole tail on the GPU or none of it. Nothing falls back automatically. `writePose` returns `GpuPose::morphs` when a morph target with deltas has a nonzero weight. Then either send the shape with [`reshape`](#add-and-remove-actors-while-the-game-runs) or switch to the CPU as below. `GpuPose::invalid` means a wrong rig, an unbound player or a non-finite pose, so reject the frame and fix the input.

After the switch, publish every actor with [`skinRange`](skin-ranges.md). This continues the example above.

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

Destroy the GPU pipeline before the first `skinRange` call, because that call changes the tail revision. The new pipeline starts with empty temporal history. Apply lights, shadow pages, material maps and the HUD to it again. Creating a pipeline can stall, so use the CPU route from the start for actors that often morph. Set `primed = false` when you turn packed motion on later.

If `render::Skinning` or the GPU pipeline throws during setup, create the pipeline without `Quality::skinning` and start with `cpu = true`.

## Cost

GPU skinning needs per-instance palette data and motion history.

## Limits

Rebuild or return to CPU poses when a rig exceeds the reserved layout.

- Up to eight influences per vertex, 65535 × 128 tail vertices and 65536 joints across actors.
- WebGPU also needs four storage buffers per shader stage, each skinning buffer within `maxStorageBufferBindingSize` and at most `maxComputeWorkgroupsPerDimension` × 128 tail vertices.
- `writePose` refuses active morph targets. `Skinning::reshape` sends them as new rest vertices.
- `Quality::computeBend` cannot be combined with skinning, because both own the tail.
- Change palettes only between draws, on the render thread. The `Skinning` object must outlive the pipeline and cannot be copied or moved.
- The portable test compares a CPU reference of the GPU data layout with `Player::skin`. It does not run the shader. The [skinning probe](../examples/skin-probe/README.md) runs it on hardware with one fixed scene. The [stage check](../examples/stage-check/README.md) runs a setup that grows, moves and shrinks, through the window, a render target and the second raster profile, and compares every frame with CPU skinning. Neither covers ray tracing.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md)
