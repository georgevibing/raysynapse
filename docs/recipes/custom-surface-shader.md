# Custom surface shader

Add a Slang surface shader under `shaders/`, list it in `Quality::shaders`, and assign `Material::shader`.

Save as `shaders/pulse.slang`:

```slang
// Animated emissive Fresnel rim driven by parameters.x (time) and parameters.y (strength).
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    s.roughness = saturate(s.roughness * 0.6);
}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    float rim = pow(1.0 - saturate(dot(s.normal, view)), 2.5);
    float pulse = 0.5 + 0.5 * sin(i.parameters.x * 4.0);
    return lit + float3(0.2, 0.85, 1.0) * (rim * pulse * i.parameters.y);
}
```

Register in `main.cpp`:

```cpp
#include "host/world.hpp"

// Add "pulse" to Quality::shaders (index 0 here), then point a model's materials at it.
inline void enablePulseShader(raysynapse::gpu::Quality& quality, host::World& world,
                              const host::Model& model, float timeSeconds, float strength = 1.5f) {
    quality.shaders = {"pulse"};
    for (auto& mat : world.materials(model)) {
        mat.shader = 0; // Index into Quality::shaders; -1 restores the stock PBR surface.
        mat.parameters = {timeSeconds, strength, 0.f, 0.f};
    }
}
```

## What you should see

The model renders with stock PBR lighting plus a pulsing cyan Fresnel outline along grazing edges, identical on Windows D3D12 and WebGPU.

## Likely mistakes

- **Not adding `"pulse"` to `Quality::shaders` (or exceeding `shaders.size()`)**: `Pipeline::draw` throws `std::invalid_argument` if `Material::shader` is out of range for `Quality::shaders`.
- **Forgetting to restart the pipeline after changing `Quality::shaders`**: surface shaders compile at `Pipeline` construction; call `host::restartRenderer(...)` when the list changes.
