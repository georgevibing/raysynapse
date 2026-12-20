# Show a loading state

Stream scene packs off the render thread with `engine::assets::Stream` (link `engine::assets-stream` in `CMakeLists.txt`) and wait for WebGPU `Pipeline::compiling()` to reach zero.

```cpp
#include "host/world.hpp"
#include <engine/assets/stream.hpp>
#include <engine/text/hud.hpp>
#include <string>

struct LevelLoader {
    engine::assets::Stream<engine::render::Scene> stream;

    void start(const std::filesystem::path& packPath) {
        (void)stream.submit(engine::assets::Source::file(packPath), engine::assets::sceneDecoder());
    }

    // Returns true while still loading or compiling browser shaders; draws a status bar into hud.
    bool busy(engine::gpu::Pipeline& pipeline, engine::stage::Stage& stage, engine::gpu::Hud& hud,
              engine::text::Fonts& fonts, engine::text::Fonts::Id font, std::string& lastError) {
        const auto status = stream.poll();
        if (status == engine::assets::LoadStatus::ready) {
            if (auto scene = stream.take()) (void)stage.spawn(stage.load(std::move(*scene), "zone"));
        } else if (status == engine::assets::LoadStatus::failed) {
            lastError = stream.error();
            (void)stream.take();
        }
        const unsigned pending = pipeline.compiling();
        if (status != engine::assets::LoadStatus::loading && pending == 0) return false;
        hud.clear();
        const std::string msg = pending ? "Compiling shaders (" + std::to_string(pending) + ")..." : "Loading level...";
        engine::text::draw(hud, fonts, font, msg, {32.f, 32.f}, {.size = 24.f});
        pipeline.present(hud); // Black: the window's clear hint on Windows.
        return true;
    }
};
```

## What you should see

While the background pack decodes or WebGPU finishes compiling shaders, the window presents a responsive loading screen instead of freezing, then seamlessly enters gameplay once ready. `present` with no view in the batch shows only the clear colour and the HUD, so the loading screen needs no scene. Keep the clear black: on Windows another colour takes a slower clear and the debug layer reports warning 820. For a coloured screen, draw a full-window HUD rectangle first. Before 20 December 2026 it threw "Render at least one view before present" whenever the pack was still loading.

## Likely mistakes

- **Calling `pipeline.draw()` while `pipeline.compiling() > 0` on the web**: drawing works, but forces synchronous shader compilation that can hitch the browser tab for a second.
- **Not calling `stream.take()` after `LoadStatus::failed`**: `poll()` keeps reporting `failed` until `take()` consumes the failure (or a new `submit()` supersedes it).
