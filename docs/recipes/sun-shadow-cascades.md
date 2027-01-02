# Sun shadow cascades

For a fixed fit, set `q.sunCascades = 4` and `q.sunDistance = 80.f` before constructing the pipeline. With `q.shadowPages` at zero, it reserves four pages automatically. The example below reserves a pool explicitly so you can change the fit while playing.

```cpp
#include "host/world.hpp"

// Configure 4 camera-fitted sun shadow cascades reaching 80 metres from the camera.
inline raysynapse::gpu::Quality makeCascadedQuality(const raysynapse::materials::Environment& sky,
                                                unsigned cascades = 4, unsigned pageSize = 1024) {
    raysynapse::gpu::Quality q;
    q.photometric = true;
    q.environment = &sky;
    q.outputPass = true;
    q.shadowPages = cascades; // At least `cascades` pages per active view (1..4).
    q.pageSize = pageSize;    // 128, 256, 512 or 1024 pixels per page edge.
    return q;
}

// Call once right after creating or restarting the Pipeline.
inline void enableSunCascades(raysynapse::gpu::Pipeline& pipeline, unsigned cascades = 4, float distance = 80.f) {
    pipeline.setSunCascades(cascades, distance); // Zero turns cascades off.
}
```

## What you should see

Crisp shadows near the camera transition smoothly into wider cascades out to 80 metres and fade cleanly over the final 10% of `distance`, following the camera as it moves and turns without shimmering.

## Likely mistakes

- **Calling `setSunCascades(4, 80.f)` without setting `Quality::shadowPages >= 4`**: `Pipeline` throws `std::invalid_argument` naming `Quality::shadowPages`.
- **Forgetting to call `setSunCascades()` again after `host::restartRenderer()`**: when you only reserve a pool, the new pipeline warns and uses the sun map. Set the fit in `Quality` to keep it through restarts.
