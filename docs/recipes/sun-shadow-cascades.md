# Sun shadow cascades

Reserve shadow pages at `Pipeline` creation and enable camera-fitted sun cascades out to a world distance in metres.

```cpp
#include "host/world.hpp"

// Configure 4 camera-fitted sun shadow cascades reaching 80 metres from the camera.
inline engine::gpu::Quality makeCascadedQuality(const engine::materials::Environment& sky,
                                                unsigned cascades = 4, unsigned pageSize = 1024) {
    engine::gpu::Quality q;
    q.photometric = true;
    q.environment = &sky;
    q.outputPass = true;
    q.shadowPages = cascades; // At least `cascades` pages per active view (1..4).
    q.pageSize = pageSize;    // 128, 256, 512 or 1024 pixels per page edge.
    return q;
}

// Call once right after creating or restarting the Pipeline.
inline void enableSunCascades(engine::gpu::Pipeline& pipeline, unsigned cascades = 4, float distance = 80.f) {
    pipeline.setSunCascades(cascades, distance); // Zero turns cascades off.
}
```

## What you should see

Crisp shadows near the camera transition smoothly into wider cascades out to 80 metres and fade cleanly over the final 10% of `distance`, following the camera as it moves and turns without shimmering.

## Likely mistakes

- **Calling `setSunCascades(4, 80.f)` without setting `Quality::shadowPages >= 4`**: `Pipeline` throws `std::invalid_argument` naming `Quality::shadowPages`.
- **Forgetting to call `setSunCascades()` again after `host::restartRenderer()`**: cascades reset to off on every new `Pipeline` instance.
