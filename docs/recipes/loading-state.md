# Show a loading state

Stream scene packs off the render thread with `raysynapse::assets::Stream` (link `RaySynapse::assets-stream` in `CMakeLists.txt`) and wait for WebGPU `Pipeline::compiling()` to reach zero. Call `if (loader.busy(...)) return;` at the top of `draw()` before `world->stage.sync(*pipeline)` (returning `true` on the spawn frame also keeps placement after `sync()` safe until the next frame's `sync()`).

```cpp
#include "host/world.hpp"
#include <raysynapse/assets/stream.hpp>
#include <raysynapse/text/hud.hpp>
#include <string>

struct LevelLoader {
    raysynapse::assets::Stream<raysynapse::render::Scene> stream;

    void start(const std::filesystem::path& packPath) {
        (void)stream.submit(raysynapse::assets::Source::file(packPath), raysynapse::assets::sceneDecoder());
    }

    // Returns true while loading, compiling shaders, or on the frame a pack spawns (so Stage::sync runs next frame).
    bool busy(raysynapse::gpu::Pipeline& pipeline, raysynapse::stage::Stage& stage, raysynapse::gpu::Hud& hud,
              raysynapse::text::Fonts& fonts, raysynapse::text::Fonts::Id font, std::string& lastError) {
        const auto status = stream.poll();
        bool spawned = false;
        if (status == raysynapse::assets::LoadStatus::ready) {
            if (auto scene = stream.take()) {
                (void)stage.spawn(stage.load(std::move(*scene), "zone"));
                spawned = true;
            }
        } else if (status == raysynapse::assets::LoadStatus::failed) {
            lastError = stream.error();
            (void)stream.take();
        }
        const unsigned pending = pipeline.compiling();
        if (!spawned && status != raysynapse::assets::LoadStatus::loading && pending == 0) return false;
        hud.clear();
        const std::string msg = pending ? "Compiling shaders (" + std::to_string(pending) + ")..." : "Loading level...";
        raysynapse::text::draw(hud, fonts, font, msg, {32.f, 32.f}, {.size = 24.f});
        pipeline.present(hud); // Black: the window's clear hint on Windows.
        return true;
    }
};
```

## What you should see

While the background pack decodes or WebGPU finishes compiling shaders, the window presents a responsive loading screen instead of freezing, then seamlessly enters gameplay once ready. `present` with no view in the batch shows only the clear colour and the HUD, so the loading screen needs no scene. Keep the clear black: on Windows another colour takes a slower clear and the debug layer reports warning 820. For a coloured screen, draw a full-window HUD rectangle first. Before 20 December 2026 it threw "Render at least one view before present" whenever the pack was still loading.

## Likely mistakes

- **Drawing without a `Stage::sync` after `stage.spawn`**: calling a loader after `world->stage.sync(*pipeline)` and continuing into `draw()` on the spawn frame throws `Rebuild renderer after scene topology changes`. Call `busy()` before `world->stage.sync(*pipeline)` and return `true` on the spawn frame so the next frame syncs first.
- **Calling `pipeline.draw()` while `pipeline.compiling() > 0` on the web**: drawing works, but forces synchronous shader compilation that can hitch the browser tab for a second.
- **Not calling `stream.take()` after `LoadStatus::failed`**: `poll()` keeps reporting `failed` until `take()` consumes the failure (or a new `submit()` supersedes it).
