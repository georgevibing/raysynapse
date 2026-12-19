# Place a model

Load a model from `models/` via `game.json` or spawn an extra copy at run time with `engine::stage::Stage::spawn`.

```json
{
  "$schema": "./game.schema.json",
  "player": { "model": "robot.glb", "actions": { "idle": "Idle", "walk": "Walk", "turn": "Turn" } },
  "scene": {
    "sky": [0.3, 0.45, 0.7],
    "sun": { "toward": [0.5, 1, 0.45], "light": [3.4, 3.1, 2.7] },
    "objects": [
      { "model": "robot.glb", "size": 1.6, "at": [2.5, 0, -2.0], "turn": -0.6 }
    ]
  }
}
```

```cpp
#include "host/world.hpp"

// Spawn a second copy of an already-loaded model at (x, y, z) in metres, turned by heading (radians).
inline engine::stage::Object placeExtraCopy(host::World& world, std::size_t modelIndex,
                                            glm::vec3 position, float heading) {
    const auto& model = world.models.at(modelIndex);
    const glm::mat4 at = host::World::placed(model, position, heading);
    return world.stage.spawn(model.model, at);
}
```

## What you should see

A second copy of the model stands on the ground at `[2.5, 0, -2.0]` metres, scaled to 1.6 m and rotated `-0.6` radians around `+Y`. Calling `placeExtraCopy` adds another live handle; call `world.stage.sync(pipeline)` before drawing so the GPU uploads it.

## Likely mistakes

- **Forgetting `world.stage.sync(pipeline)` before `pipeline.draw(...)`**: newly spawned objects stay invisible until synced.
- **Passing a singular or NaN transform matrix to `spawn`**: `Stage::spawn` throws `std::invalid_argument` if the transform has zero volume or non-finite values.
