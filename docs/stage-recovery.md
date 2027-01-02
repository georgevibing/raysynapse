# Recover animation and bound a Stage edit

A [Stage](stage.md) keeps the last complete pose of an animated copy when its clock or clip goes wrong, and tells you which copy failed. You can also cap how much data one sync sends, so an oversized edit stays queued instead of reaching the device.

## Use it

### Handle a bad frame

Check the result of `update` once per simulation step, between the input and drawing code. It advances every copy once.

```cpp
#include <raysynapse/stage/stage.hpp>
#include <iostream>

bool step(raysynapse::stage::Stage& stage, float seconds) {
    const auto result = stage.update(seconds);
    if (result)
        return true;
    std::cerr << result.message() << " (" << result.failed << " affected)\n";
    if (result.error == raysynapse::stage::UpdateError::invalidTime)
        return false;
    if (result.error == raysynapse::stage::UpdateError::invalidPose) {
        // Use the rest of the frame. Sample the first key on the next step.
        if (auto* player = stage.player(result.first))
            (void)player->seek(0);
    }
    return true;
}
```

- **`UpdateReport::failed`** counts affected copies. `first` is the handle of the first one, or empty for a clock error. Keep your own object names for logging. A successful result has `error == UpdateError::none`.
- **Other copies advance normally.** A recovered copy starts with its motion history reset.
- **Existing calls that ignore the return value keep working.** Rebuild consumers and update any member function pointers that expected `void`.

### Limit bulk edits

Set the limit before a batch. Here `device` is the pipeline created for this stage, and the allowance is 4 MiB per synchronization.

```cpp
auto limits = stage.budget();
limits.editBytes = 4ull << 20;
stage.budget(limits);

// Load or spawn this batch here.
const auto bytes = stage.pendingEditBytes();
if (bytes <= limits.editBytes)
    (void)stage.sync(device);
```

Complete the sync before drawing a changed scene.

| `Budget` field | Meaning | Default |
|---|---|---|
| `editBytes` | Bytes one `sync` may send: submitted vertex and index ranges, including repetitions and relocations, each changed texture slot once with its mip levels, and the rest vertices and skin influences of each GPU spawn | Unlimited |
| `gpuVertices` | With `Skin::gpu`, how far the animated vertex region may grow, gaps included. At most `render::Skinning::MAX_VERTICES` | `render::Skinning::MAX_VERTICES` |

Repeated `retexture` edits to one slot count only the last image. Lowering `gpuVertices` leaves existing storage intact.

## Cost

- **Memory.** The CPU path keeps one reusable scratch buffer, sized to the largest animated copy spawned so far.
- **A frozen copy** publishes a range only if previous positions need clearing.
- **Replacing large groups** may overlap retired storage with new allocations.

## Limits

- **`editBytes` counts data, not time.** It excludes device allocation, alignment, buffer rebuilds, draw metadata and per-frame pose data, including palette and morph updates. It cannot divide a single edit or enforce a time limit. Group work into separate syncs, or choose [streaming](streaming.md) for a fixed resident capacity.
- **`gpuVertices` cannot pass the dispatch ceiling.** Raising `vertexBytes` alone does not raise it.
- **The pose guarantee is Stage's.** Direct callers of [lower-level skinning](skin-ranges.md) still own the destination buffer.
- **A device error** follows the renderer's own recovery path.
- **Keep the old scene until a replacement succeeds.**

## When it fails

- **`invalidTime`.** Seconds below zero, NaN or infinity reject the whole step. The stage holds the pose, clears stale CPU motion and starts fresh on the next good step. Draw the frozen pose after sync, or skip that frame while you fix the clock.
- **`invalidPose`.** A sampled pose could not be published. Positions, appearance and draw bounds stay at the last good pose, and the play clock still advances. On the GPU path, joint matrices or shape changes with extreme coordinates, or transforms that could overflow the conservative bound, are rejected this way. Seek to the first key as above, play a different clip, or remove the copy if a known good sample fails.
- **`invalidPlayer`.** The player was cleared, replaced with one from another rig, or failed to advance. Treat `stage.player(object)` as borrowed. Restore the original player if you kept it, or remove the object and spawn it again from its model.
- **`sync` throws `stage::Full` with `budget == "editBytes"`.** The full edit stays queued and no device call is made. Keep the last presented image. For a loading screen, set `limits.editBytes = bytes`, apply it with `stage.budget(limits)` and retry `sync` once. Restore your normal limit before admitting more work.
- **`stage::Full` with `budget == "gpuVertices"`.** Remove a copy with enough contiguous space to fit its replacement, or use a CPU stage.
- **Turn it off.** `editBytes` is unlimited by default.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#recover-from-a-bad-edit)
