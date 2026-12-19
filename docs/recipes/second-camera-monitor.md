# Show a second camera on a monitor

Configure persistent `engine::gpu::RenderTarget` views, render both cameras, record state for `./dev check`, and append `host::Overlay` so the HUD and reload errors stay visible.

```cpp
#include "host/hud.hpp"
#include <array>

// Call after creating or resizing Pipeline (only when dimensions change).
inline void setupDualTargets(engine::gpu::Pipeline& pipeline, unsigned width, unsigned height) {
    const std::array<engine::gpu::RenderTarget, 2> targets{{
        {.width = width, .height = height}, // Target 0: main viewport.
        {.width = 384, .height = 216},      // Target 1: picture-in-picture monitor.
    }};
    pipeline.setTargets(targets);
}

// Call in MyGame::draw() in place of pipeline->setHud(...) + observed.draw(...).
inline void drawDualView(engine::gpu::Pipeline& pipeline, host::World& world, host::Observed& observed,
                         host::Overlay& hud, const engine::render::Perspective& mainCam,
                         const engine::render::Perspective& pipCam, const engine::gpu::Lighting& light,
                         const engine::gpu::Effects& effects, unsigned width, unsigned height, float time,
                         bool motionFilter, const engine::stage::UpdateReport& animation,
                         std::string_view problem, std::string_view output, unsigned cascades) {
    const engine::render::ViewInput mainView{mainCam, width, height, time, engine::render::Sampling::temporal};
    const engine::render::ViewInput pipView{pipCam, 384, 216, time, engine::render::Sampling::temporal};
    pipeline.renderTo(0, mainView, light, effects, world.stage.policy(), observed.statsPtr());
    observed.record(mainCam, light, cascades, effects.exposure.mode == engine::gpu::ExposureMode::automatic,
                    pipeline.lightStats().lights);
    pipeline.renderTo(1, pipView, light, effects, world.stage.policy());

    engine::gpu::Hud frameHud;
    frameHud.target(0, {0.f, 0.f, float(width), float(height)})
            .rect({float(width) - 408.f, 16.f, 392.f, 224.f}, {0.05f, 0.05f, 0.08f, 0.9f})
            .target(1, {float(width) - 404.f, 20.f, 384.f, 216.f});
    hud.append(frameHud, width, height, time, world.text, motionFilter, animation, problem, output);
    pipeline.present(frameHud);
}
```

## What you should see

The main view fills the window with a live 384×216 picture-in-picture monitor in the top-right corner, while the starter HUD, `./dev` problem channel and `./dev check` state snapshot (`camera`, `stats`, `lights`, `hud`) all remain complete.

## Likely mistakes

- **Skipping `observed.statsPtr()` and `observed.record(...)`**: `./dev check` and `./dev shot` will emit `camera: null` and zero draw counts even though the frame renders.
- **Skipping `hud.append(frameHud, ...)` or calling `pipeline.draw()` before `pipeline.present(frameHud)`**: omitting `append` hides the starter HUD and reload errors; calling `draw()` mid-batch throws `std::logic_error`.
