# Draw several cameras and a HUD

**Experimental** · [Forward Device](../engine/device/README.md#integrate-a-player) · [Cameras](cameras.md) · [Frame statistics](frame-stats.md)

Render a scene from several cameras into your own targets, show one on a monitor inside the scene, then lay the views, bars and text over the window. The forward [Device](../engine/device/device.hpp) and the photometric HDR [Pipeline](../engine/device/pipeline.hpp) both share one uploaded scene across every view. Start with the Device below, or go to [several HDR views](#draw-several-hdr-views) for shadows, spot lights and temporal history per camera. Hosts that never call these functions keep the original render path and never load the HUD shaders. For a complete player, see [Night Shift](../examples/game/README.md), where V toggles a split view. Its [draw function](../examples/game/game.hpp) drives either renderer.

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
- **Clear hint.** If a view uses a custom `Lighting::clear`, set the same colour in the target's fourth field, `RenderTarget::clearHint`, for example `RenderTarget{960, 1080, UINT32_MAX, light.clear}`. Every component must be finite and in [0, 1]. The default matches `Lighting{}`. A matching hint lets Windows clear faster and avoids debug layer warning 820 for that clear. The first draw that sees an undrawn monitor clears that monitor to black, which may cause a one-time mismatch with a nonblack hint. To avoid that warning, draw monitors first with a matching `Lighting::clear`. The hint never changes a pixel. `Lighting::clear` still sets the colour. WebGPU and the HDR Pipeline validate the hint, then ignore it. Changing only the hint leaves the old targets unchanged, including their old hint. To apply a new one, call `setTargets({})` first, then draw every target again.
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

## Draw several HDR views

A photometric raster `Pipeline` takes the same targets and `Hud`. Each target keeps its own HDR images, camera cuts and temporal history. Stage three sets of shaders.

```cmake
engine_stage_pipeline(my_player)
engine_stage_photometric(my_player)
engine_stage_hud(my_player)
```

This example draws a monitor feed, a player with a torch and a top-down map. Every view has fog and a directional shadow. Supply your own scene, cameras and screen material, then create the pipeline once with `Quality{.photometric = true}`.

```cpp
#include <engine/device/pipeline.hpp>
#include <array>

namespace gpu = engine::gpu;
namespace render = engine::render;

enum HdrView : unsigned { feed, eye, map };

// Call after construction and when a size changes.
void configureViews(gpu::Pipeline& pipeline, unsigned screenMaterial) {
    const std::array targets{gpu::RenderTarget{320, 180, screenMaterial},
                             gpu::RenderTarget{960, 1080}, gpu::RenderTarget{960, 1080}};
    pipeline.setTargets(targets);
}

// Match each camera aspect to its target. Set orthoHeight above 0 on the map camera.
void drawViews(gpu::Pipeline& pipeline, const std::array<render::Perspective, 3>& cameras,
               gpu::Hud& hud, float time, bool cut) {
    gpu::Lighting sun;
    sun.fogColor = {.05f, .06f, .08f};
    sun.fogDensity = .04f;
    sun.clear = glm::vec4(sun.fogColor, 1); // Linear here, so the background meets the fog.

    const auto& player = cameras[eye];
    const render::lights::Light torch{.position = player.eye, .range = 12, .intensity = {60, 55, 45},
                                      .direction = player.forward, .outer = glm::radians(24.f),
                                      .inner = glm::radians(14.f)}; // Half-angles in radians.
    pipeline.setLights(std::span(&torch, 1));

    gpu::Effects effects;
    effects.center = {0, 0, 0}; // Fit the shadow volume to your casters and receivers.
    effects.extent = 12;
    effects.continuousLighting = true; // The torch moves every frame. Keep history.

    const auto show = [&](unsigned id, unsigned width, unsigned height, render::Sampling sampling) {
        pipeline.renderTo(id, {.camera = cameras[id], .width = width, .height = height, .time = time,
                               .sampling = sampling, .cut = cut}, sun, effects);
    };
    show(feed, 320, 180, render::Sampling::single);
    show(eye, 960, 1080, render::Sampling::temporal);
    show(map, 960, 1080, render::Sampling::temporal);

    hud.clear();
    hud.target(eye, {0, 0, 960, 1080});
    hud.target(map, {960, 0, 960, 1080});
    pipeline.present(hud);
}
```

Expect the torch cone in all three views, sun shadows under your casters and a map without perspective. The torch casts no shadow until you [reserve shadow pages](#cast-spotlight-shadows-in-every-view). [Night Shift](../examples/game/game.hpp) uses the same calls in `Game::draw`, with its room lamps and flashlight in `Game::lightRoom` and its shadow volume in `Game::configureLighting`.

- **Loading screens.** `present` with no `renderTo` in the batch clears the window to its `clear` colour and draws the HUD. The colour is display-encoded, like a HUD colour. On Windows the window is created with an opaque black clear hint: another colour clears more slowly and the debug layer reports warning 820, so draw a full-window HUD rectangle for a coloured screen. It restarts every target's history and needs the same photometric raster pipeline as render targets.
- **Order and persistence.** Draw feeds first, as with the Device. A target that you skip keeps its image and starts fresh history on its next draw. A window frame drawn with `Pipeline::draw` counts as a frame every target skipped: a target drawn between window frames restarts its history each time and shows a single, aliased jittered sample, with no saving in cost. To antialias a target over time, draw it with `renderTo` in every batch and show the window as a target through `present`, as [District](../examples/district/main.cpp) does with its monitor. Passing the same set again does nothing. A changed set starts every target black, undrawn and without history.
- **Cuts and resets.** Set `ViewInput::cut` for a jump in that camera. Changing `Effects` other than `finish`, `exposure`, `fog` or the sun map's footprint (`center`, `extent`), or changing `Lighting::exposure`, restarts history for the view that uses it. Without `continuousLighting`, a changed light set restarts every view. `reset()` also restarts them all.
- **Resize.** `Pipeline::resize` changes only the window images and restarts all history. Call `setTargets` too if your targets follow the window.
- **Per-view settings.** Lights stay set until the next `setLights`. `Lighting`, `Effects` and the draw policy belong to each `renderTo`, so you can keep [depth of field and motion blur](game-optics.md) on the player alone. [Local probes](local-probes.md) are also passed in `Effects` and need a baked environment.
- **Cameras.** Perspective and [parallel](cameras.md#light-a-parallel-view) views can share a frame. A parallel view rejects `Quality::reversedDepth`, an atmosphere and active ray tracing.

### Cast spotlight shadows in every view

Reserve a page pool when you create the pipeline, then choose lights by their position in the list passed to `setLights`:

```cpp
engine::gpu::Quality quality{.photometric = true, .shadowPages = 8, .pageSize = 512};
// After setLights and before the first renderTo of the frame:
pipeline.setShadowPages({.lights = {0}, .divisions = 1});
```

- All views and the window share one pool. A page is reused while its light, resolution and casters match the previous view. Moving casters or lights redraw the pages they touch, and hiding the player's body in first person does not leak into the map.
- Choose the lights once per frame. Changing the selection after `renderTo` throws `std::logic_error` until you call `present`.
- With `divisions = 1`, a spot up to 60° half-angle needs one page. A wider spot or a point light needs six. A 512 px page is 1 MiB of depth.
- A light inside an opaque lamp mesh is blocked by it. Leave that light out of the list or clear `castsShadow` on the mesh.
- Pick the edge filter with `Quality::pageFilter`. `soft` is the default and looks best. `compact` keeps soft edges with fewer samples. `hard` has sharp, slightly stepped edges and costs least. Compact and hard need `engine_stage_page_filters(my_player)` in CMake.
- On Direct3D 12 each target keeps up to three upload buffers of about 0.3 MB for the page table.
- Reserving a pool selects a larger surface shader for every view, even with no light chosen. [Night Shift's measured cost](progress.md#cast-spotlight-shadows-in-every-view) added 1.0 ms with hard edges and 2.5 ms with soft edges on an RTX 4090. Leave `shadowPages` at zero when you do not need it.

Call `setShadowPages({})` to remove the shadows. Recreate the pipeline with `shadowPages = 0` to recover the cost as well.

### Memory and speed

Call [`pipeline.targetStorage(index)`](frame-stats.md#read-target-storage) to track the active set and any images reserved for future views. During replacement both sets may be alive. WebGPU can report a device error asynchronously. Leave headroom for the previous set and other GPU resources.

Each set of targets may use up to **768 MiB**, on top of the limits of 16 targets and 33,554,432 pixels. Every pixel needs 40 bytes with one scene sample and 100 bytes with four. Three 1920 × 1080 targets at four samples take about 593 MiB.

| | Direct3D 12 | WebGPU |
|---|---|---|
| How the 768 MiB is counted | Allocation sizes reported by the adapter, which can be larger than the pixel total | The pixel total above |
| Changing the set | Waits for the GPU | Does not wait. The browser frees old images after submitted work |
| `renderTo` calls per `present` | No separate check | Up to 64 |
| Largest side | 16,384 pixels | The smaller of 16,384 and the device texture limit |

- The old and new sets exist together while one replaces the other, so allow for both. The scene, shadow map and window images are extra. The window keeps its own HDR images even when you draw only to targets.
- Every `renderTo` repeats the directional light pass, the scene and the resolve. Start by reducing the size or refresh rate of secondary views. `Quality::sceneSamples` applies to the whole Pipeline. [FramePacer and scaledTarget](../engine/device/pacing.hpp) help choose a size.
- The first `setTargets` loads the HUD program and allocates the images. Call it while loading. On Windows the optional [pipeline cache](pipeline-cache.md) can reuse compiled programs between runs.

### Recover from an error

| What happens | What to do |
|---|---|
| `setTargets` throws `std::length_error` | This synchronous rejection keeps the old set. Use fewer or smaller targets, or recreate the pipeline with `sceneSamples = 1` |
| `setTargets` asks for photometric raster with fixed maps and no compute bend | Recreate the pipeline without ray tracing, `materialMaps` or `computeBend`, or draw one view with `draw` |
| `renderTo` throws `std::invalid_argument` | Correct the target, size, camera, lighting or effects and repeat that view. Earlier views stay recorded |
| `present` rejects the HUD | The views stay recorded. Correct the `Hud` or pass an empty one and call `present` again |
| `setShadowPages` asks you to present offscreen views | Choose shadowed lights before the first `renderTo` of a frame |
| `present` without a view asks for photometric raster | A frame with only the HUD needs the same pipeline as render targets. Otherwise draw a view with `setHud` |
| `draw` or `setTargets` asks you to present | Finish the recorded views with `present` |
| A `hud-vs` or `hud-ps` file is missing | Add `engine_stage_hud(my_player)` and rebuild |
| "Recreate the pipeline after a failed submission" | Direct3D 12 stopped partway through a frame. Destroy the pipeline and build a new one |

In the browser, a missing surface image skips that `present`. Draw the views again on the next frame. WebGPU allocation and validation errors can arrive after a call returns. The old targets may already be gone. Recreate the affected resources and follow the [browser recovery rules](../engine/device/webgpu/README.md#browser-startup-and-lifetime). To turn targets off, call `setTargets({})` and return to `draw`.

Image quality, memory peaks and frame time depend on your scene. Measure them on both backends before choosing sizes.

## HUD over the HDR pipeline

For real fonts and Unicode see [text](text.md).

Use `setHud` with the single-view `Pipeline::draw`. Stage the shaders with `engine_stage_hud(my_player)` after `engine_stage_pipeline`. A host that also calls `engine_stage_forward` already has them.

```cpp
hud.clear();
hud.text(font, "PAUSED", {40, 40}, {16, 28});
pipeline.setHud(hud); // Copied. Applies to every later draw.
pipeline.draw(view, light);
pipeline.setHud({});  // Restore the original output.
```

`setHud` rejects `target` calls because `draw` has no targets to show. Pass those to `present` instead. `present` uses only the `Hud` you give it. Editing the HUD never resets temporal history. Captures include it.

## Limits and recovery

These limits describe the forward Device. The `Hud` checks apply to both renderers. See [several HDR views](#memory-and-speed) for the Pipeline.

- Up to 16 targets and 33,554,432 pixels in total, about 256 MiB of colour and depth. Up to 65,536 HUD quads, one per rectangle, sprite, target or visible character. Consecutive calls with the same source share one draw. Read `displayStats()` for the last presented frame and [frame statistics](frame-stats.md) for draw counts.
- Up to 64 `renderTo` calls per `present`, counting repeated draws into one target. The next call throws `std::logic_error` until you present.
- Targets are 8-bit display colour without MSAA. Several views need `Config::materialMaps = false`.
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

## Cost

Extra display views and diagnostics consume GPU time.

## Limits

Check the actual display mode. Use SDR to compare ordinary screenshots.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md)
