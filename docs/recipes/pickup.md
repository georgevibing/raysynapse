# Spawn pickups, collect on proximity and assert score

Spawn tinted copies in `MyGame`'s constructor, remove each within 1 m, draw a counter on `host::Overlay`, report custom state, and prove it with `./dev shot`.

```cpp
#include "host/hud.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include <cmath>
#include <span>
#include <string>
#include <vector>

struct Pickups {
    struct Item { raysynapse::stage::Object handle; glm::vec3 at; };
    std::vector<Item> items;
    int score = 0, total = 0;
    // Call in MyGame's constructor (safe before first sync). Spots e.g. {{0,0,-2},{2,0,-2},{2,0,0}}.
    void spawn(host::World& world, std::span<const glm::vec3> spots) {
        const auto& m = world.models.front();
        total = int(spots.size());
        for (const glm::vec3 p : spots) {
            const auto h = world.stage.spawn(m.model, glm::scale(host::World::placed(m, p, 0.f), glm::vec3(.5f)));
            (void)world.stage.tint(h, {1.f, .85f, .25f});
            items.push_back({h, p});
        }
    }
    // Call in MyGame::update() after moving position.
    void update(host::World& world, glm::vec3 pos, float time) {
        const auto& m = world.models.front();
        std::erase_if(items, [&](const Item& it) {
            if (glm::length(glm::vec2(pos.x - it.at.x, pos.z - it.at.z)) < 1.f) {
                (void)world.stage.remove(it.handle); ++score; return true;
            }
            const glm::vec3 bob = it.at + glm::vec3(0.f, .12f * std::sin(time * 3.f), 0.f);
            (void)world.stage.move(it.handle, glm::scale(host::World::placed(m, bob, time * 2.f), glm::vec3(.5f)));
            return false;
        });
    }
    // Call drawHud() in MyGame::draw() before pipeline->setHud(hud.draw(...)), and writeState() in MyGame::state().
    void drawHud(host::Overlay& hud) const {
        hud.text("Collected " + std::to_string(score) + " / " + std::to_string(total), {32.f, 200.f}, 26.f, {1.f, .95f, .4f, 1.f});
        if (total > 0 && score >= total) hud.text("All collected!", {32.f, 240.f}, 32.f, {.4f, 1.f, .55f, 1.f});
    }
    void writeState(host::StateWriter& out) const {
        out.integer("score", score); out.integer("remaining", int(items.size()));
        out.integer("total", total); out.flag("allCollected", total > 0 && score >= total);
    }
};
```
```sh
./dev shot --input '[{"shot":"start"},{"hold":"w","seconds":0.5},{"shot":"got1"},{"hold":"d","seconds":0.5},{"shot":"got2"},{"hold":"s","seconds":0.5},{"shot":"all"}]' --json
```

## What you should see
Three half-size gold bobbing copies at `(0,0,-2)`, `(2,0,-2)` and `(2,0,0)` vanish as you reach each one; `shots[*].game.score` steps 0 → 1 → 2 → 3 (`allCollected: true`, green `All collected!`) directly in `./dev shot --json`.

## Likely mistakes
- **Counting pickups by `objects[].name`**: spawned copies share the model name (`"robot.pack"`), so assert `game.score` and `game.remaining` via `Game::state`.
- **Placing text outside `y = 195..460` or replacing `pipeline->setHud`**: stay inside `host::Overlay::safeTop..safeBottom` and queue via `hud.text(...)`.
