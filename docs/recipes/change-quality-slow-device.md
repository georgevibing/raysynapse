# Change quality for a slow device

Create the starter pipeline with `raster::prepared(sky)`. Call the helper below from `Game::choose()` after the host sets `host::preset`. Keep `raster::Controls` as a game member. The starter already does this in `main.cpp`.

```cpp
#include "raster.hpp"

inline void applyQualityPreset(engine::gpu::Pipeline& pipeline, raster::Controls& controls,
                               std::string& problem) {
    controls.choose(pipeline, problem);
}
```

## What you should see

Switch levels with F5–F8 on Windows or the quality box in the browser. Low draws one small sun map and skips bloom. Medium and High fit three and four cascades. The player, pose and camera stay in place.

## Likely mistakes

- **An unprepared profile** leaves the previous tier selected. Inspect `problem` in the HUD. Reserve both profiles at startup before selecting them.
- **A pause on resize** can still occur when the new pixel cap changes the drawable size. Compare at 1280 × 720 to keep the size fixed.
- **An unsupported combination** names both settings. Turn off the optional Enter switch before reserving fog, ambient occlusion or screen reflections. Reflections can share a second sun map size but not a second sample count.
