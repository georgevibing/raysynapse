# Change upscaling from a menu

In a photometric game, stage `raysynapse_stage_output(game)` and `raysynapse_stage_upscaling(game)` after the camera and material programs. Use `prepareUpscaling(q)` before constructing the Pipeline, then call `chooseUpscaling` between frames on its render thread. Keep view dimensions at output size and use temporal sampling. See [upscaling](../upscaling.md).

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <stdexcept>

inline void prepareUpscaling(raysynapse::gpu::Quality& q) {
    q.outputPass = true;
    q.upscale = raysynapse::gpu::Upscale{}; // Prepared, initially Off.
}

inline raysynapse::gpu::UpscaleState chooseUpscaling(raysynapse::gpu::Pipeline& pipeline,
                                                bool enabled) {
    using namespace raysynapse::gpu;
    pipeline.setUpscale({.mode = enabled ? UpscaleMode::quality : UpscaleMode::off,
                         .technique = UpscaleTechnique::fsr});
    return pipeline.upscaleState();
}

inline void rejectBadUpscaling(raysynapse::gpu::Pipeline& pipeline) {
    try { pipeline.setUpscale({.mode = static_cast<raysynapse::gpu::UpscaleMode>(99)}); }
    catch (const std::invalid_argument&) {
        // The last valid request remains. A following draw can still use it.
        pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality});
    }
}
```

## What you should see

After the next completed draw, read `upscaleState()` again. `requested` says Quality; `active` names built-in FSR or the fallback, with a reason and the real dimensions. Off restores the saved reconstruction settings. The HUD stays at output size. The state copy returned immediately after a setter still describes the last completed picture.

## Likely mistakes

- **Omitting preparation** makes `setUpscale` reject the call. Create with a present `Quality::upscale`, even when starting Off.
- **Showing only the request** hides fallback. Display `active`, `reason`, `detail` and actual dimensions too.
- **A bad enum** leaves the last request intact. Correct it as above, then continue drawing; do not throw away the Pipeline.
