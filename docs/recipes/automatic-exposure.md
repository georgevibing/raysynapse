# Automatic exposure

Enable `Quality::outputPass`, turn on `ExposureMode::automatic` each frame, and read back the adapted EV100 without stalling.

```cpp
#include <raysynapse/device/pipeline.hpp>

// Call during draw() to fill Effects::exposure; pass frame delta time in seconds (0 holds exposure).
inline raysynapse::gpu::Exposure makeAutoExposure(float frameSeconds, float compensationEv = 1.8f) {
    raysynapse::gpu::Exposure e;
    e.mode = raysynapse::gpu::ExposureMode::automatic;
    e.compensation = compensationEv; // +1 EV doubles display brightness.
    e.minimum = -6.f;
    e.maximum = 18.f;
    e.brighter = 3.f; // Adapts faster into bright areas (1/s).
    e.darker = 1.f;   // Adapts slower into dark areas (1/s).
    e.seconds = frameSeconds;
    return e;
}

// Read the most recent finished GPU exposure without waiting (may be empty on the first 2-3 frames).
inline float currentEv100(const raysynapse::gpu::Pipeline& pipeline, float fallbackEv = 0.f) {
    const auto reading = pipeline.exposure();
    return reading ? reading->ev100 : fallbackEv;
}
```

## What you should see

Moving between dark shadows and sunlit areas smoothly adapts scene brightness like an eye, and `pipeline.exposure()` reports the live `ev100`, `gain`, and `metered` scene luminance without blocking the CPU.

## Likely mistakes

- **Using `ExposureMode::automatic` with `Quality::outputPass = false`**: `Pipeline::draw` throws `std::invalid_argument` unless `outputPass = true` (and `raysynapse_stage_output` is staged in CMake).
- **Leaving `compensation = 0` on a bright outdoor scene**: mean log-luminance metering pulls the average toward mid-grey; tune `compensation` (e.g. `+1.8f` EV in the starter) for sunlit scenes.
