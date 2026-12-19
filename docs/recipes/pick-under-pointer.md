# Pick the object under the pointer

Cast an unjittered camera ray from normalized screen coordinates `(u, v)` and intersect the scene on the CPU.

```cpp
#include <engine/render/camera.hpp>
#include <engine/render/mesh.hpp>
#include <optional>

// u and v are top-left normalized pointer coordinates in [0, 1] (x / width, y / height).
inline std::optional<engine::render::MeshHit> pickUnderPointer(const engine::render::Perspective& camera,
                                                               const engine::render::Scene& scene,
                                                               float u, float v) {
    const auto ray = camera.ray(u, v);
    if (!ray) return std::nullopt; // Invalid camera or pointer outside [0, 1].
    return engine::render::raycast(scene, *ray);
}
```

## What you should see

Moving the pointer over a mesh returns `MeshHit` containing the exact nearest `draw` index, `triangle`, world `position`, `normal`, `distance`, and `uv`, stable across TAA frames because `Perspective::ray` is unjittered.

## Likely mistakes

- **Calling `raycast(stage.scene(), *ray)` expecting moved `Stage` objects to reflect `Stage::move()`**: `Stage` applies transforms through `Stage::policy()`, not `Scene::nodes`; call `scene.updateWorld()` for direct `Scene` meshes or test rays against `stage.objects()` transforms and `stage.bounds()`.
- **Passing pixel coordinates instead of `[0, 1]`**: divide `mouseX / width` and `mouseY / height`; `camera.ray(u, v)` returns `std::nullopt` outside `[0, 1]`.
