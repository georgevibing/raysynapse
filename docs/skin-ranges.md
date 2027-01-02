# Incremental skinned vertex uploads

When many CPU-skinned actors share a scene and only some change in a frame, the device copies only the vertices that changed instead of the whole deformation tail. D3D12 raster, Vulkan and WebGPU can all copy these ranges.

## Use it

CPU-skinned actors share one contiguous deformation tail starting at `scene.deform.firstVertex`. By default every publication (`++scene.deform.revision`) makes each device copy the whole tail. Record the changed vertex ranges and it copies only those. [GPU skinning](skinning.md) is the experimental alternative and uses this path as its [fallback](skinning.md#cpu-fallback).

### Publish actors

Use `raysynapse::animation::skinRange` from `raysynapse/animation/skin-range.hpp` in place of `actor.skin`. It has the same arguments, result and failure behaviour and records the actor's range on success.

```cpp
#include "raysynapse/animation/skin-range.hpp"

using namespace raysynapse;
render::Scene scene;                        // caller-owned static content first
auto walker = animation::appendActor(scene, walkerPath);
auto runner = animation::appendActor(scene, runnerPath);
animation::Player walk, run;
walk.bind(walker.rig);
walk.play(walker.rig.clip("walk"));
run.bind(runner.rig);
run.play(runner.rig.clip("run"));
// ... create the device ...

// Each frame, after advancing players and before submitting:
if (walk.advance(dt) && !animation::skinRange(scene, walker, walk))
    handleRejectedPose();                   // nothing published, so do not submit this frame
// `runner` is paused this frame: skip it and the device copies only walker's vertices.
```

`walkerPath`, `runnerPath` and the clip names are your content. With packed motion, publish every actor each frame, including paused ones, so its previous position advances.

`raysynapse::animation::SkinCache` publishes through `skinRange`, so a cached actor records its own range when it skins. An exact repeat publishes nothing while the shared revision is also unchanged. After another actor publishes, the cache skins its actor again on the next `publish`, even for the same pose. If one actor moves every frame, skip `publish` for paused actors to keep their ranges out of the upload.

### Write vertices directly

Hosts that deform vertices themselves increment the revision once per publication and record every range they wrote under it.

```cpp
// write scene.vertices[first, first + count)
++scene.deform.revision;
if (!scene.deform.record(first, count))
    reportInvalidRange();                   // your handler, devices upload the whole tail
```

- **Several ranges** under one revision are joined into one conservative hull. Record before the next device submission.
- **One step per publication.** Skipping a revision, leaving one unrecorded or moving backwards clears the history on the next `record`.
- **Never reuse a revision number.** A device that already committed it uploads nothing and keeps its old vertices.

## Cost

- **CPU players.** Binding several players to one immutable rig on the same thread lets them reuse the same tables of weights and packed colours. Each needs its own pose and output. Active shape keys use that output as temporary storage. Keep it separate from the rig and from other players. [Binding and lifetime](../raysynapse/animation/README.md#use-it-in-another-application)
- **History.** 136 bytes in every scene. It never allocates.
- **Upload.** Overlapping and adjacent ranges are merged. More than `SkinUpload::MAX_RANGES` (8) ranges are joined across their smallest gaps, so a few unchanged vertices may be copied.
- **D3D12 upload memory** grows to a power of two, capped at the complete tail. A small edit can use a small buffer even with a large [mesh stream](streaming.md). Each frame slot keeps its high-water capacity, and full uploads can still allocate the complete tail per slot.
- **Ray tracing** still refits after any copy.

## Limits

<a id="fallback-limits"></a>
Each device remembers the revision it last committed. When the revision changes, the next submission uploads the whole tail if:

- **the current revision is not the last one recorded** (`scene.deform.recorded`), for example after a legacy producer such as `actor.skin` or `++scene.deform.revision` alone,
- **a revision in between** was unrecorded, cleared, overwritten or poisoned,
- **it is more than `Scene::Deformation::HISTORY` (16) revisions behind**, or the revision moved backwards,
- **a recorded range ends beyond `scene.vertices`**, or
- **the changed ranges cover at least three quarters of the tail.**

Each device tracks its own revision. A lagging device, or one whose submission failed, retries everything since its last commit. A picture that the queue accepted counts as committed, even when presenting it fails. A change made while a view is being recorded goes into the next one.

- **Not with GPU ownership.** Do not publish ranges to a pipeline that owns the tail through GPU skinning or bends.
- **Fixed layout.** The vertex count, draw count and tail start change only through a [scene edit](../raysynapse/device/README.md#edit-a-scene-under-its-pipeline). Changing them any other way needs a new device.
- **Unseen misses.** `record` cannot see the size of `scene.vertices`, so a range that ends beyond it returns true and the device uploads the whole tail. A valid range that misses some written vertices cannot be detected, and devices may keep the old data there.
- **`SkinCache`** does not support packed motion.

## When it fails

- **`skinRange` returns false.** Draw bounds, revision and history stay unchanged, so do not submit this frame. A wrong player or broken range also leaves the vertices alone. A pose with non-finite bounds is rejected after its vertices were written: publish a valid pose for that actor before drawing again.
- **`record` returns false.** An empty range, one that starts before `firstVertex` or one that overflows 32 bits poisons the revision. Later valid calls under that revision also return false and devices upload the whole tail. The next recorded revision starts fresh. At revision 0 or without a declared tail, `record` returns false and changes nothing.
- **Stale vertices on screen.** A revision number was reused, or a recorded range missed vertices you wrote. Increase the revision by one per publication and record every range.
- **Turn it off.** Call `actor.skin` directly. Devices then upload the whole tail for that revision.

[Compiled example](../examples/skin-probe/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#skinned-vertex-ranges)
