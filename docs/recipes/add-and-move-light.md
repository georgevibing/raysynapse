# Add and move a local light

Submit clustered point lights and spotlights to `raysynapse::gpu::Pipeline::setLights` and animate them each frame.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/lights.hpp>
#include <array>
#include <cmath>

// Call in update() or draw() before pipeline.draw(). Intensity is linear candela; angles are radians.
inline void updateLocalLights(raysynapse::gpu::Pipeline& pipeline, glm::vec3 center, float timeSeconds) {
    raysynapse::render::lights::Light torch;
    torch.position = center + glm::vec3(std::cos(timeSeconds) * 2.f, 1.4f, std::sin(timeSeconds) * 2.f);
    torch.range = 10.f;
    torch.intensity = {45.f, 22.f, 8.f}; // Warm linear candela.
    torch.radius = 0.08f;

    raysynapse::render::lights::Light spot;
    spot.position = center + glm::vec3(-2.5f, 3.2f, 2.5f);
    spot.range = 14.f;
    spot.intensity = {30.f, 48.f, 80.f}; // Cool spotlight.
    spot.direction = glm::normalize(center - spot.position);
    spot.inner = glm::radians(16.f);
    spot.outer = glm::radians(28.f);

    const std::array lights{torch, spot};
    pipeline.setLights(lights);
}
```

## What you should see

A warm orange point light orbits the character while a cool blue spotlight aims down at it. Both illuminate nearby floor tiles and metallic surfaces cleanly on D3D12 and WebGPU.

## Likely mistakes

- **Using `outer` <= `inner` or angles in degrees**: `setLights` expects radians with `0 <= inner < outer <= pi/2` and throws `std::invalid_argument` otherwise.
- **Leaving `Quality::photometric = false`**: local light clustering runs only on photometric pipelines (the starter enables `photometric = true` in `raster.hpp`).
