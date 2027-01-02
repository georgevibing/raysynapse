# Pick the object under the pointer

Cast an unjittered camera ray from normalized screen coordinates `(u, v)` and test live `Stage` object bounds (plus `render::raycast` for static `Scene` geometry).

```cpp
#include "host/world.hpp"
#include <raysynapse/render/camera.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

struct StageHit { raysynapse::stage::Object object; float distance; };

// host::Input does not expose a mouse cursor yet; pass {0.5f, 0.5f} for a centre crosshair
// or feed normalized pointer coordinates [0, 1] from a custom host.
inline std::optional<StageHit> pickStageObject(const raysynapse::render::Perspective& camera,
                                               const raysynapse::stage::Stage& stage, float u, float v) {
    const auto ray = camera.ray(u, v);
    if (!ray) return std::nullopt;
    std::optional<StageHit> best;
    for (const auto& info : stage.objects()) {
        glm::vec3 bmin{}, bmax{};
        if (!info.visible || !stage.bounds(info.model, bmin, bmax)) continue;
        const glm::mat4 inv = glm::inverse(info.world);
        const glm::vec3 o = glm::vec3(inv * glm::vec4(ray->origin, 1.f));
        const glm::vec3 d = glm::vec3(inv * glm::vec4(ray->direction, 0.f));
        float t0 = 0.f, t1 = best ? best->distance : std::numeric_limits<float>::infinity();
        for (int a = 0; a < 3; ++a) {
            if (std::abs(d[a]) < 1e-8f) {
                if (o[a] < bmin[a] || o[a] > bmax[a]) { t0 = 1.f; t1 = 0.f; break; }
            } else {
                float lo = (bmin[a] - o[a]) / d[a], hi = (bmax[a] - o[a]) / d[a];
                if (lo > hi) std::swap(lo, hi);
                t0 = std::max(t0, lo); t1 = std::min(t1, hi);
            }
        }
        if (t0 <= t1 && t1 >= 0.f) best = StageHit{info.object, t0};
    }
    return best;
}
```

## What you should see

Passing `(0.5f, 0.5f)` with the starter camera returns the live `Stage` handle and world-space hit distance of the robot in front of the camera (skipping hidden copies), stable across TAA frames because `Perspective::ray` is unjittered.

## Likely mistakes

- **Calling `raysynapse::render::raycast(stage.scene(), *ray)` on moved `Stage` objects**: `Stage` applies object transforms through `Stage::policy()`, not `Scene::nodes`, so `raycast(scene)` misses moved objects and hits only static ground meshes. Use `stage.objects()` + `stage.bounds()` for `Stage`, or `game::Picker` for pooled `game::World` actors.
- **Passing pixel coordinates instead of `[0, 1]`**: divide `x / width` and `y / height`; `camera.ray(u, v)` returns `std::nullopt` outside `[0, 1]`.
