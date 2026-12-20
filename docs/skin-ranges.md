# Incremental skinned vertex uploads

CPU-skinned actors share one contiguous deformation tail starting at `scene.deform.firstVertex`. By default every publication (`++scene.deform.revision`) makes each device copy the whole tail. When many actors share a scene and only some change in a frame, record the changed vertex ranges. D3D12 raster and WebGPU then copy only those ranges. Ray tracing still refits after any copy.

This is the CPU path. [GPU skinning](skinning.md) is the experimental alternative and uses this path as its [fallback](skinning.md#cpu-fallback). Do not publish ranges to a pipeline that owns the tail through GPU skinning or bends. The vertex count, draw count and tail start change only through a [scene edit](../engine/device/README.md#edit-a-scene-under-its-pipeline). Changing them any other way requires a new device.

## Publish actors

Use `engine::animation::skinRange` from `engine/animation/skin-range.hpp` in place of `actor.skin`. It has the same arguments, result and failure behavior and records the actor's range on success.

```cpp
#include "engine/animation/skin-range.hpp"

using namespace engine;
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

`walkerPath`, `runnerPath` and the clip names are your content. A failed `skinRange` leaves draw bounds, revision and history unchanged. A wrong player or broken range also leaves the vertices alone. A pose that produces non-finite bounds is rejected after its vertices were written, so publish a valid pose for that actor before drawing again. Calling `actor.skin` directly still works and makes devices upload the whole tail for that revision.

With packed motion, publish every actor each frame, including paused ones, so its previous position advances.

`engine::animation::SkinCache` publishes through `skinRange`, so a cached actor records its own range when it skins. An exact repeat publishes nothing only while the shared revision is also unchanged. After another actor publishes, the cache skins and records its actor again on the next `publish`, even for the same pose. If one actor moves every frame, skip `publish` for paused actors to keep their ranges out of the upload. `SkinCache` does not support packed motion.

## Write vertices directly

Hosts that deform vertices themselves increment the revision once per publication and record every range they wrote under it.

```cpp
// write scene.vertices[first, first + count)
++scene.deform.revision;
if (!scene.deform.record(first, count))
    reportInvalidRange();                   // your handler, devices upload the whole tail
```

Several `record` calls under one revision are joined into one conservative hull. Record before the next device submission. An empty range, one that starts before `firstVertex` or one that overflows 32 bits returns false and poisons the revision. Later valid calls under that revision also return false. Devices then upload the whole tail, and the next recorded revision starts a fresh entry. `record` also returns false, without changing anything, at revision 0 or without a declared tail.

`record` cannot see the size of `scene.vertices`. A range that ends beyond it returns true, and each device uploads the whole tail instead. A valid range that misses some written vertices cannot be detected, and devices may keep the old data there.

Increase the revision by one per publication. Skipping a revision, leaving one unrecorded or moving backwards clears the history on the next `record`. Never reuse a revision number. A device that already committed that number uploads nothing and keeps its old vertices.

## Fallback limits

Incremental uploads depend on complete records and increasing revisions. Each device remembers the revision it last committed. When the revision changes, the next submission uploads the whole tail in any of these cases.

- the current revision is not the last one recorded (`scene.deform.recorded`), for example after a legacy producer such as `actor.skin` or `++scene.deform.revision` alone,
- a revision between that commit and the current one was unrecorded, cleared, overwritten or poisoned,
- it is more than `Scene::Deformation::HISTORY` (16) revisions behind, or the revision moved backwards,
- a recorded range ends beyond `scene.vertices`, or
- the changed ranges cover at least three quarters of the tail.

Overlapping and adjacent ranges are merged. More than `SkinUpload::MAX_RANGES` (8) ranges are joined across their smallest gaps, so a few unchanged vertices may be copied. Each device tracks its own revision. A lagging device, or one whose submission failed, retries everything since its last commit.

On D3D12 each frame slot waits for its fence, then reserves upload memory before opening its command list. It packs disjoint source ranges together. Capacity grows to a power of two, capped at the complete tail. A small edit can therefore use a small buffer even with a large [mesh stream](streaming.md). Each slot keeps its high-water capacity. Full uploads can still allocate the complete tail per slot.

The compact history is a ring of 16 entries of 8 bytes (first vertex and count) plus one 64-bit `recorded` revision. It takes 136 bytes in every scene and never allocates. Entries hold no revision number, so they count only relative to `recorded`. Recording a new revision replaces one entry. Only a gap or rollback clears the ring. Aggregate initialization such as `scene.deform = {firstDraw, firstVertex, revision}` still compiles and starts with an empty history.

Three.js merges pending update ranges of one attribute in [`WebGLAttributes`](https://github.com/mrdoob/three.js/blob/dev/src/renderers/webgl/WebGLAttributes.js#L81-L109) and keeps the list until upload. RaySynapse instead keys a fixed ring by revision, so several devices can each catch up from their own last commit.

## Tests

- `engine/device/tests.cpp` (`skinRanges`) covers the history footprint, multiple actors, adjacent and reversed ranges, lagging devices, retries, poisoned revisions in both orders, legacy revisions, rollback, history overflow, fragmentation and the topology guard.
- `engine/animation/skin-range-tests.cpp` takes a rig pack path as its only argument. It appends two copies of that pack and checks real publication, rejected players, clearing after a legacy revision and the bounded history.
- `engine/animation/import-tests.cpp` (`heldPose`) checks that `SkinCache` records the published actor range, that exact repeats leave the revision and history unchanged and that adjacent actors record consecutive ranges.

## Cost

Keep palettes and dynamic vertex ranges within the reserved capacity.

## Limits

Validate joint indices and keep a CPU skinning path for unsupported cases.

[Compiled example](../examples/skin-probe/main.cpp) · [How this was measured](progress.md)
