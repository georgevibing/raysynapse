# Load and unload part of a level

Load a compiled `.pack` zone into `raysynapse::stage::Stage`, spawn its props, and unload the whole zone to reclaim GPU memory.

```cpp
#include "host/world.hpp"

struct LevelZone {
    raysynapse::stage::Model model{};
    std::vector<raysynapse::stage::Object> props;

    void enter(raysynapse::stage::Stage& stage, const std::filesystem::path& packPath,
               std::span<const glm::vec3> positions) {
        if (stage.loaded(model)) return;
        const auto bytes = host::readFile(packPath);
        model = stage.load(bytes, packPath.filename().string());
        props.clear();
        for (const glm::vec3 p : positions)
            props.push_back(stage.spawn(model, glm::translate(glm::mat4(1.f), p)));
    }

    void leave(raysynapse::stage::Stage& stage) {
        // unload() removes every spawned copy and releases vertex, index and texture slots.
        (void)stage.unload(model);
        model = {};
        props.clear();
    }
};
```

## What you should see

Calling `enter()` spawns every prop in the zone on the next `stage.sync(pipeline)`, and calling `leave()` removes all of them in one step, returning their bytes to `stage.stats()` for the next zone.

## Likely mistakes

- **Loading past a `Stage::Budget` limit without catching `raysynapse::stage::Full`**: `Stage::load` and `spawn` throw `Full` (naming the reached budget field) and leave the stage unchanged.
- **Keeping raw `Stage::materials(model)` spans or `rig(model)` pointers after `unload(model)`**: unloading invalidates every borrowed view and handle belonging to that model.
