# Recover animation and bound a Stage edit

A [Stage](stage.md) can keep the last complete pose of an animated copy when a clip goes wrong. Check the return value of `update` once per simulation step. Check pending bulk data before synchronizing a large edit.

## Handle a bad frame

This function fits between the input and drawing code in a game that already has a Stage. It advances every copy once. Passing seconds below zero, NaN or infinity rejects the entire step. The stage holds the pose, clears stale CPU motion and starts fresh on the next good step. You can draw the frozen pose after sync or skip that frame while you fix the clock.

```cpp
#include <engine/stage/stage.hpp>
#include <iostream>

bool step(engine::stage::Stage& stage, float seconds) {
    const auto result = stage.update(seconds);
    if (result)
        return true;
    std::cerr << result.message() << " (" << result.failed << " affected)\n";
    if (result.error == engine::stage::UpdateError::invalidTime)
        return false;
    if (result.error == engine::stage::UpdateError::invalidPose) {
        // Use the rest of the frame. Sample the first key on the next step.
        if (auto* player = stage.player(result.first))
            (void)player->seek(0);
    }
    return true;
}
```

- `UpdateReport::failed` counts affected copies. `first` is the handle of the first one, or empty for a clock error. Keep your own object names for logging. A successful result has `error == UpdateError::none`.
- `invalidPose` means a sampled pose could not be published. Positions, appearance and draw bounds stay at the last good pose. The play clock still advances. You can also play a different clip, or remove the copy if a known good sample fails. A recovered copy starts with its motion history reset. Other copies advance normally.
- `invalidPlayer` means the player was cleared, replaced with one from another rig, or failed to advance. Treat `stage.player(object)` as borrowed. Restore the original player if you kept it, or remove the object and spawn it again from its model.
- The CPU path keeps a single reusable scratch buffer sized to the largest animated copy spawned so far. It checks each result and copies the complete pose to the scene. When a moving copy freezes, the stage publishes a range only if previous positions need clearing. The GPU path checks new joint matrices and shape changes together before publishing. It rejects extreme coordinates or transforms that could overflow the conservative bound. A device error still follows the renderer's own recovery path.

Existing calls that ignore the return value keep working. Rebuild consumers and update any member function pointers that expected `void`. The stronger publication guarantee applies to Stage. Direct callers of [lower-level skinning](skin-ranges.md) still own the destination buffer.

## Limit bulk edits

Here `device` is the pipeline created for this stage. Set the limit before a batch. For example, reserve an allowance of 4 MiB per synchronization.

```cpp
auto limits = stage.budget();
limits.editBytes = 4ull << 20;
stage.budget(limits);

// Load or spawn this batch here.
const auto bytes = stage.pendingEditBytes();
if (bytes <= limits.editBytes)
    (void)stage.sync(device);
```

Before drawing a changed scene, complete its sync. If the batch is too large, keep the last presented image and schedule an explicit larger allowance for a loading screen. Set `limits.editBytes = bytes`, apply it with `stage.budget(limits)` and retry `sync` once. Restore your normal limit before admitting more work. Calling `sync` directly over the limit throws `stage::Full` with `budget == "editBytes"`. The full edit remains queued. No device call is made.

This guard defaults to unlimited. It counts the submitted vertex and index ranges, including repetitions and relocations, plus each changed texture slot once with its mip levels. Repeated texture edits with `retexture` count only the last image for that slot. Each GPU spawn also charges one complete set of rest vertices and skin influences, even when reusing space. The device reads these at draw time. The limit excludes device allocation, alignment, buffer rebuilds, draw metadata and per-frame pose data including palette and morph updates. It cannot divide a single edit or enforce a time limit. Group work into separate syncs or choose [streaming](streaming.md) for a fixed resident capacity.

With `Skin::gpu`, `Budget::gpuVertices` limits growth of the animated vertex region, including gaps. It defaults to the dispatch ceiling `render::Skinning::MAX_VERTICES` and cannot exceed it. Lowering it leaves existing storage intact. On `Full` with `budget == "gpuVertices"`, remove a copy with enough contiguous space to fit its replacement or use a CPU stage. Raising `vertexBytes` alone cannot raise this limit.

## Reproduce the checks

From the checkout run `make portable`. The [Stage tests](../engine/stage/tests.cpp) exercise a finite input whose last morph overflows, an unbound player, a second healthy copy, motion after recovery and an over-budget edit retried at its exact byte count. Both CPU poses and GPU palette preparation run in this test without a graphics device. Use [the device checks](../examples/stage-check/README.md) to verify actual rendering.

## Cost

Replacing large groups may overlap retired storage with new allocations.

## Limits

Keep the old scene until replacement succeeds.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md)
