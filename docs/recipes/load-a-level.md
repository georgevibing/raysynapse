# Load a level and read a spawn point

Read where the player starts and where triggers stand from the level that `game.json` names, using custom properties set in Blender. See [Build a level in Blender](../levels.md).

```json
{ "player": { "model": "robot.glb" }, "level": "yard.glb" }
```

```cpp
#include "host/world.hpp"

#include <utility>
#include <vector>

// The node whose custom property "spawn" is the given text, for example "player".
struct SpawnPoint { glm::vec3 position{0}; float heading = 0; bool found = false; };
inline SpawnPoint findSpawn(const host::World& world, std::string_view who = "player") {
    if (!world.level) return {}; // No "level" in game.json.
    for (const auto i : world.level->having("spawn")) {
        const auto& node = world.level->nodes()[i];
        if (!node.is("spawn", who)) continue;
        const auto facing = glm::mat3(node.world) * glm::vec3(0, 0, 1); // +Z of the node, as heading 0.
        return {node.position(), std::atan2(facing.x, facing.z), true};
    }
    return {};
}

// Every node with "trigger" set to name, and its "radius" in metres (1 if it has none).
inline std::vector<std::pair<glm::vec3, float>> findTriggers(const host::World& world, std::string_view name) {
    std::vector<std::pair<glm::vec3, float>> out;
    if (!world.level) return out;
    for (const auto i : world.level->having("trigger")) {
        const auto& node = world.level->nodes()[i];
        const auto* radius = node.property("radius");
        if (node.is("trigger", name))
            out.emplace_back(node.position(), radius && radius->type == raysynapse::stage::LevelProperty::Type::number ? float(radius->number) : 1.f);
    }
    return out;
}
```

## What you should see

`findSpawn(*world)` returns the empty's position and facing. Read it once after the level loads, as `world->start(position, heading)` does in `main.cpp`. A level saved again while `./dev` runs keeps the player where it is. `findTriggers(*world, "gate")` returns one entry for the shipped yard.

## Likely mistakes

- **Comparing a number with text**: Blender stores `1` as a number. `node.is` only matches text, so read numbers with `node.property(key)->number`.
- **Keeping `nodes()` references across a reload**: a level save replaces `world->level`. Look the nodes up again after `reload`.
