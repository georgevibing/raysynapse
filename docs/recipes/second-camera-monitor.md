# Show a second camera on a monitor

Configure persistent `engine::gpu::RenderTarget` views on `Pipeline`, render both cameras, and composite them in a `Hud`.

```cpp
#include "host/world.hpp"
#include <array>

// Call once after creating or resizing the Pipeline; call drawDualView() instead of pipeline.draw().
inline void setupDualTargets(engine::gpu::Pipeline& pipeline, unsigned width, unsigned height) {
    const std::array<engine::gpu::RenderTarget, 2> targets{{
        {.width = width, .height = height}, // Target 0: main viewport.
        {.width = 384, .height = 216},      // Target 1: picture-in-picture security monitor.
    }};
    pipeline.setTargets(targets);
}

inline void drawDualView(engine::gpu::Pipeline& pipeline, host::World& world,
                         const engine::render::Perspective& mainCam, const engine::render::Perspective& pipCam,
                         const engine::gpu::Lighting& light, const engine::gpu::Effects& effects,
                         unsigned width, unsigned height, float time) {
    const engine::render::ViewInput mainView{mainCam, width, height, time, engine::render::Sampling::temporal};
    const engine::render::ViewInput pipView{pipCam, 384, 216, time, engine::render::Sampling::temporal};
    pipeline.renderTo(0, mainView, light, effects, world.stage.policy());
    pipeline.renderTo(1, pipView, light, effects, world.stage.policy());

    engine::gpu::Hud hud;
    hud.target(0, {0.f, 0.f, float(width), float(height)})
       .rect({float(width) - 408.f, 16.f, 392.f, 224.f}, {0.05f, 0.05f, 0.08f, 0.9f})
       .target(1, {float(width) - 404.f, 20.f, 384.f, 216.f});
    pipeline.present(hud);
}
```

## What you should see

The main camera fills the window while a live 384×216 picture-in-picture feed from the second camera updates smoothly in the top-right corner with independent temporal history.

## Likely mistakes

- **Calling `pipeline.draw()` after `renderTo()` without calling `pipeline.present(hud)` first**: `Pipeline` throws `std::logic_error` if an offscreen batch is not presented first.
- **Passing window dimensions in `pipView` instead of the target's `384 × 216`**: `renderTo` requires `ViewInput::width/height` to match the `RenderTarget` extent exactly.
