# Draw several cameras and a HUD

**Experimental** · [Forward Device](../engine/device/README.md#integrate-a-player) · [Cameras](cameras.md) · [Frame statistics](frame-stats.md)

Render a scene from several cameras into your own targets, show one on a monitor inside the scene, then lay the views, bars and text over the window. The forward [Device](../engine/device/device.hpp) shares one uploaded scene across every view. The HDR [Pipeline](../engine/device/pipeline.hpp) accepts the same HUD after its display resolve. Hosts that never call these functions keep the original render path and never load the HUD shaders. For a complete player around the forward Device, see [Night Shift](../examples/game/README.md), where V toggles a split view.

## Compose a frame

`engine_stage_forward(my_player)` also stages the two HUD shaders. They load on the first `setTargets` or `present`. This example uses your scene, a screen mesh and a font atlas in `scene.textures`. Call `addScreenMaterial` and assign the returned ID to the screen mesh before constructing the renderer and device.

```cpp
#include <engine/device/device.hpp>
#include <engine/render/renderer.hpp>
#include <array>

enum View : unsigned { security, player, guest };

// White, opaque and unlit. Returns an index into scene.materials.
unsigned addScreenMaterial(engine::render::Scene& scene) {
    scene.materials.push_back({.name = "monitor", .base = glm::vec4(1), .blend = false, .unlit = true});
    return static_cast<unsigned>(scene.materials.size() - 1);
}

void configure(engine::gpu::Device& device, unsigned screenMaterial) {
    const std::array targets{
        engine::gpu::RenderTarget{320, 180, screenMaterial}, // Appears on that material in other views.
        engine::gpu::RenderTarget{960, 1080},
        engine::gpu::RenderTarget{480, 540}}; // Half resolution, stretched by the HUD.
    device.setTargets(targets);
}

void frame(engine::gpu::Device& device, engine::render::Renderer<>& renderer,
           const std::array<engine::render::ViewInput, 3>& views, const engine::gpu::Lighting& light,
           engine::gpu::Hud& hud, unsigned font, float health) {
    // Each input matches its target size and camera aspect, with Sampling::single and gpuDriven off.
    // Keep health in [0, 1].
    for (const unsigned id : {security, player, guest})
        device.renderTo(id, renderer.prepare(views[id]), light);
    hud.clear();
    hud.target(player, {0, 0, 960, 1080});
    hud.target(guest, {960, 0, 960, 1080});
    hud.rect({40, 1020, 300, 20}, {0, 0, 0, .6f});
    hud.rect({40, 1020, 300 * health, 20}, {.85f, .15f, .1f, 1});
    hud.text(font, "LEFT PLAYER", {40, 980}, {16, 28});
    device.present(hud);
}
```

Call `configure` once, and again only to change a size or material. Keep the `Hud` between frames to reuse its storage. The screen mesh should show the security view in both players' halves. If it stays black, check that the security view is drawn and that the mesh uses the chosen material.

- **Order.** `renderTo` copies the packet before returning, so one renderer can prepare every view. Draw a feed before the views that show it. Otherwise they show its previous image.
- **Persistence.** A feed keeps its last image across frames until the target set changes, so a security camera can update less often than the players. Passing an identical set to `setTargets` does nothing. A changed set starts every feed black and undrawn, including targets whose size stayed the same.
- **Clear hint.** If a view uses a custom `Lighting::clear`, set the same colour in the target's fourth field, `RenderTarget::clearHint`, for example `RenderTarget{960, 1080, UINT32_MAX, light.clear}`. Every component must be finite and in [0, 1]. The default matches `Lighting{}`. A matching hint lets Windows clear faster and avoids debug layer warning 820 for that clear. The first draw that sees an undrawn monitor clears that monitor to black, which may cause a one-time mismatch with a nonblack hint. To avoid that warning, draw monitors first with a matching `Lighting::clear`. The hint never changes a pixel. `Lighting::clear` still sets the colour, and WebGPU validates the hint, then ignores it. Changing only the hint leaves the old targets unchanged, including their old hint. To apply a new one, call `setTargets({})` first, then draw every target again.
- **Deformation.** Publish skinning and other vertex deformation before the first `renderTo` of a frame, then leave it alone until `present` returns. All views of one frame must share the same pose. Node transforms and visibility travel in each packet and can differ between views.
- **No feedback.** A view into a target with a `material` uses the original scene materials, so a monitor seen by its own camera shows its original texture. Views into targets without a material see every feed. This keeps a target from being sampled while it is drawn, which the [WebGPU usage rules](https://www.w3.org/TR/webgpu/#resource-usages) forbid within one pass. On Windows each view uses [resource barriers](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12) to switch its target between drawing and sampling.
- **Monitor material.** Use a white, opaque, unlit material with zero alpha cutoff, as in `addScreenMaterial`, and give the mesh white vertex colours and UVs covering 0 to 1. The feed replaces only the albedo map. It is still multiplied by the base factor and vertex colour, and emission is added. A lit material also applies its normal map and lighting. A feed has one mip, so a distant screen can shimmer.
- **Monitor colour.** A feed already holds display colour. The scene decodes it as sRGB albedo, then applies fog, exposure and the display transform a second time. Even an unlit white monitor therefore looks different from the same feed drawn with `hud.target`, usually darker at an exposure of 1. Filtering and perspective also change its pixels. Use `hud.target` when you need the direct image.
- **Scaling.** Target size is independent of the window. Draw a smaller target to a larger rectangle for resolution scaling. Use the third `target` argument, `{u, v, du, dv}`, to crop. `Device::resize` affects only the window.
- **Presentation.** On Windows set `Config::vsync = false` to present without waiting, with tearing where the system allows it. The default is true. The browser and offscreen devices ignore it.

## HUD coordinates and colour

| Call | Draws |
|---|---|
| `target(id, rect, uv, tint)` | A rendered target. Its alpha is ignored |
| `rect(rect, color)` | A solid rectangle |
| `sprite(texture, rect, uv, color)` | Part of a scene texture, by index into `scene.textures` |
| `text(texture, string, origin, size, color)` | One cell per byte from a 16 × 16 atlas |
| `clip(rect)`, `unclip()` | Trim later calls to a rectangle on the CPU |
| `clear()` | Remove all calls and the clip, keep the allocation |

- Rectangles are `{x, y, width, height}` in window pixels from the top left. UVs are normalised. Later calls draw on top.
- Colours are straight alpha in display units from 0 to 1, the values you would pick in an image editor. Blending happens after tone mapping, without temporal jitter. Use textures with straight alpha.
- Sprites and fonts need `rgba8` or `srgb8` scene textures. Both show their stored values. Add atlases to the scene before creating the device. The engine ships no font.
- Text uses the byte value as the cell, row by row from the top left. `'\n'` starts a new line and a space only advances. Leave a transparent margin in each cell to avoid bleeding when scaled.

## HUD over the HDR pipeline

Stage the shaders with `engine_stage_hud(my_player)` after `engine_stage_pipeline`. A host that also calls `engine_stage_forward` already has them.

```cpp
hud.clear();
hud.text(font, "PAUSED", {40, 40}, {16, 28});
pipeline.setHud(hud); // Copied. Applies to every later draw.
pipeline.draw(view, light);
pipeline.setHud({});  // Restore the original output.
```

The pipeline has one view, so `target` calls are rejected. Editing the HUD never resets temporal history. Captures include it.

## Limits and recovery

- Up to 16 targets and 33,554,432 pixels in total, about 256 MiB of colour and depth. Up to 65,536 HUD quads, one per rectangle, sprite, target or visible character. Consecutive calls with the same source share one draw. Read `displayStats()` for the last presented frame and [frame statistics](frame-stats.md) for draw counts.
- Up to 64 `renderTo` calls per `present`, counting repeated draws into one target. The next call throws `std::logic_error` until you present.
- Targets are 8-bit display colour without MSAA. Multi-view is a forward Device feature and needs `Config::materialMaps = false`.
- `renderTo` accepts only direct packets. Leave `ViewInput::gpuDriven` false for these views, even with `Config::gpuCulling` enabled. Only `Device::render` draws GPU-driven packets.
- On Windows, a view that can show a monitor not yet drawn first clears that monitor to black, once per target set. With `Config::debug` this can report warning 820 once per such monitor. Drawing monitors first avoids it.
- `setTargets` rejects bad sizes, material IDs and clear hints that are not finite or fall outside 0 to 1, and keeps the current set. `renderTo` rejects an unknown target or a packet prepared at another size before recording anything.
- `Hud` checks each call as you make it. Invalid rectangles, UVs or colours, quads beyond the capacity and `hud.target` IDs of 16 or above throw at once, and the failed call adds no quads.
- `Device::present` checks what depends on the device. It throws if the HUD names a target missing from the current set, a target not drawn since the set last changed, or a texture that is missing or has an unsupported format.
- A HUD rejected by `present` leaves the recorded views intact. Correct the `Hud` or pass an empty one, then call `present` again without repeating `renderTo`.
- After `renderTo`, call `present` before the next `render` or any change of targets, which otherwise throw. A missing `hud-vs` or `hud-ps` file means the staging call is missing.
- `setTargets` waits for the GPU on Windows, like a resize, only when the set changes. Frames never read back or wait beyond the usual frame fences. Windows records all views into one command list. WebGPU submits each view separately.
- To turn everything off, call `setTargets({})` to release the targets and return to `render`.
- On Windows, `capture` after `present` on an offscreen device includes the HUD.
- After a device error, recreate the device. See [lifetime and inputs](../engine/device/README.md#lifetime-and-inputs).

The [CPU checks](../engine/device/hud-tests.cpp) cover layout, clipping, batching and validation. Compare a monitor in motion, a window resize and both backends on hardware before relying on a new setup.
