# Show a second camera on a monitor

Draw a live picture of another camera in the HUD. The window keeps drawing as before, `./dev check` still records its state, and `host::Overlay` keeps the starter HUD and reload errors visible.

```cpp
#include "host/hud.hpp"

// Call after creating the Pipeline, or before every draw. The same list again does nothing.
inline void setupMonitor(raysynapse::gpu::Pipeline& pipeline) {
    const raysynapse::gpu::RenderTarget monitor{.width = 384, .height = 216};
    pipeline.setTargets({&monitor, 1});
}

// Call in MyGame::draw() in place of pipeline->setHud(...). Keep observed.draw(...) after it.
inline void drawMonitor(raysynapse::gpu::Pipeline& pipeline, host::World& world, host::Overlay& hud,
                        const raysynapse::render::Perspective& camera, const raysynapse::gpu::Lighting& light,
                        const raysynapse::gpu::Effects& effects, unsigned width, unsigned height, float time,
                        bool motionFilter, const raysynapse::stage::UpdateReport& animation,
                        std::string_view problem, std::string_view output) {
    raysynapse::gpu::Hud frameHud;
    frameHud.rect({float(width) - 408.f, 16.f, 392.f, 224.f}, {.05f, .05f, .08f, .9f})
            .target(0, {float(width) - 404.f, 20.f, 384.f, 216.f});
    hud.append(frameHud, width, height, time, world.text, motionFilter, animation, problem, output);
    pipeline.setHud(frameHud); // Quads draw in this order, so text lies over the picture.
    const raysynapse::render::ViewInput view{camera, 384, 216, time, raysynapse::render::Sampling::temporal};
    pipeline.renderTo(0, view, light, effects, world.stage.policy());
}
```

Use the same three calls for a character in an inventory, a portrait or a mirror. See [a live view in the HUD](../display.md#show-a-live-view-in-the-hud).

## What you should see

The main view fills the window with a live 384×216 picture-in-picture monitor in the top-right corner, while the starter HUD, `./dev` problem channel and `./dev check` state snapshot (`camera`, `stats`, `lights`, `hud`) all remain complete.

## Likely mistakes

- **Calling `renderTo` after `observed.draw`**: `draw` ends the frame, so the monitor shows the picture of the frame before. On the first frame `draw` throws, because the monitor has no picture yet.
- **Drawing the monitor only now and then**: its history starts again each time, so its edges look rough. Draw it in every frame that shows it, or leave it out for as long as it is hidden.
- **Giving the camera the aspect of the window**: use the aspect of the target, `384.f / 216.f`, or the picture is stretched.
