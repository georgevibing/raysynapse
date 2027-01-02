# Place and remove a model

Load a model from `models/` via `game.json`, spawn extra copies at run time with `Stage::spawn`, and remove them with `Stage::remove`.

```json
{
  "$schema": "./game.schema.json",
  "player": { "model": "robot.glb", "actions": { "idle": "Idle", "walk": "Walk", "turn": "Turn" } },
  "scene": {
    "sky": [0.3, 0.45, 0.7],
    "sun": { "toward": [0.5, 1, 0.45], "light": [3.4, 3.1, 2.7] },
    "objects": [
      { "model": "robot.glb", "size": 1.6, "at": [2.5, 0, -2.0], "turn": -35 }
    ]
  }
}
```

```cpp
#include "host/world.hpp"

// Spawn a second copy of an already-loaded model at (x, y, z) metres, turned by heading (radians).
inline raysynapse::stage::Object placeExtraCopy(host::World& world, std::size_t modelIndex,
                                            glm::vec3 position, float heading) {
    const auto& model = world.models.at(modelIndex);
    return world.stage.spawn(model.model, host::World::placed(model, position, heading));
}

// Remove a previously spawned copy. Returns false for stale or unknown handles; call sync() before draw.
inline bool removeExtraCopy(host::World& world, raysynapse::stage::Object object) {
    return world.stage.remove(object);
}
```

## What you should see

A second copy stands on the ground at `[2.5, 0, -2.0]` metres, scaled to 1.6 m and rotated `-35` degrees around `+Y` (`game.json` uses degrees; C++ uses radians). `placeExtraCopy` adds a live handle and `removeExtraCopy` despawns it on the next `world.stage.sync(pipeline)`. Spawning in `MyGame`'s constructor before the first `sync()` is safe: edits stay queued until `draw()` syncs.

## Likely mistakes

- **Forgetting `world.stage.sync(pipeline)` before `pipeline.draw(...)`**: spawned or removed objects do not update on the GPU until `sync()` runs.
- **Confusing degrees (`game.json` `turn`) with radians (C++ `heading`) or passing a singular transform**: `Stage::spawn` throws `std::invalid_argument` on singular or non-finite matrices.
