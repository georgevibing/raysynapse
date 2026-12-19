# Change quality for a slow device

Respond to `host::preset` changes in `Game::choose()` by rebuilding the `Pipeline` with lower shadow and bloom cost.

```cpp
#include "host/world.hpp"
#include "raster.hpp"

// Override Game::choose() to rebuild the Pipeline whenever host::preset changes (F5-F8 or ?quality=low).
inline void applyQualityPreset(std::unique_ptr<engine::gpu::Pipeline>& pipeline, host::World& world,
                               const engine::gpu::Config& config, const engine::materials::Environment& sky) {
    host::restartRenderer(pipeline, world, config, [&] {
        engine::gpu::Quality q = raster::quality(sky);
        if (host::preset == host::Preset::low) {
            q.shadowResolution = 512;
            q.shadowPages = 0; // Single shadow map around player instead of cascades.
        }
        return q;
    });
    raster::shadows(*pipeline); // Re-apply sun cascades when the new preset enables them.
}
```

## What you should see

Switching between Low, Medium, and High (via `F5`–`F8` on Windows or `?quality=low|medium|high` in the browser) cleanly drops shadow resolution, cascades, and bloom on slower devices without losing game state.

## Likely mistakes

- **Creating the new `Pipeline` before destroying the old one**: one window/canvas owns one swap chain at a time; `host::restartRenderer` resets the old `unique_ptr` first.
- **Forgetting to re-apply `raster::shadows(*pipeline)` and `pipeline->setOutput(...)` after restart**: every new `Pipeline` starts with cascades off and SDR output.
