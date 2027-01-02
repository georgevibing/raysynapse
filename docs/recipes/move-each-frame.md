# Move a model each frame

Move a live stage object smoothly in `update()`, or teleport it across a jump without a motion-blur streak.

```cpp
#include "host/world.hpp"
#include <cmath>

// Orbit an object smoothly around a centre point; pass teleport=true on respawns or cuts.
inline void moveEachFrame(host::World& world, const host::Model& model, raysynapse::stage::Object obj,
                          float timeSeconds, bool teleport = false) {
    const float angle = timeSeconds * 0.8f;
    const glm::vec3 pos(std::cos(angle) * 3.f, 0.f, std::sin(angle) * 3.f);
    const float heading = -angle;
    const glm::mat4 transform = host::World::placed(model, pos, heading);
    const auto motion = teleport ? raysynapse::stage::Motion::teleport : raysynapse::stage::Motion::continuous;
    (void)world.stage.move(obj, transform, motion);
}
```

## What you should see

The object glides in a 3-metre circle around the origin facing its travel direction, with clean temporal anti-aliasing and no ghosting. When `teleport` is `true`, the object snaps to its new pose without smearing across the screen.

## Likely mistakes

- **Moving with `Motion::continuous` on a respawn or camera cut**: temporal history reprojects from the old position and causes a one-frame ghost trail; pass `raysynapse::stage::Motion::teleport`.
- **Forgetting `model.fit` (via `host::World::placed`)**: raw `glm::translate` skips the model's foot-origin and metre-scale fit, sinking or resizing the mesh.
