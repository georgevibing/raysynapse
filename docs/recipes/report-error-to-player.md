# Report an error to the player

Catch stage or reload failures into `host::Game::problem` so the game stays running with its last good frame.

```cpp
#include "host/world.hpp"
#include <exception>
#include <string>

// Safely attempt an optional spawn or animation step without crashing the player.
inline bool trySpawnReward(host::World& world, const host::Model& model, glm::vec3 pos,
                           std::string& problemOut) {
    try {
        (void)world.stage.spawn(model.model, host::World::placed(model, pos, 0.f));
        problemOut.clear();
        return true;
    } catch (const raysynapse::stage::Full& full) {
        problemOut = "Stage budget full (" + full.budget + "): " + full.what();
        return false;
    } catch (const std::exception& err) {
        problemOut = err.what();
        return false;
    }
}

// Forward Stage::update() pose failures into Game::problem so the HUD shows them.
inline void checkAnimationReport(const raysynapse::stage::UpdateReport& report, std::string& problemOut) {
    if (!report) problemOut = std::string(report.message());
}
```

## What you should see

When a budget limit or invalid reload hits, the game continues rendering its last good frame while `host::Overlay` displays the warning text in amber near the bottom of the screen until the next good edit clears `problem`.

## Likely mistakes

- **Letting `Stage::load()` or `Stage::spawn()` throw uncaught from `update()`**: an uncaught exception aborts the frame loop (`RS-RUN-EXCEPTION`) instead of recovering.
- **Treating a stopped graphics card like a small mistake**: `raysynapse::gpu::DeviceLost` means that no frame will follow. [Its report](../graphics-failures.md) says why.
- **Swallowing `host::Lost`**: when `host::restartRenderer()` throws `host::Lost`, there is no live renderer left — let `host::Lost` propagate so the host closes cleanly.
