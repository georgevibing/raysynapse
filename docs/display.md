# Draw several cameras and a HUD

Render several cameras into your own targets, show one on a monitor inside the scene, then lay the views, bars and text over the window. This is experimental. The forward [Device](../engine/device/device.hpp) and the photometric HDR [Pipeline](../engine/device/pipeline.hpp) share one uploaded scene across every view.

## Use it

Start with the [forward Device](../engine/device/README.md#integrate-a-player), or go to [several HDR views](#draw-several-hdr-views) for shadows, spot lights and history per camera. In [Night Shift](../examples/game/README.md) **V** toggles a split view, and its [draw function](../examples/game/game.hpp) drives either renderer.

### Compose a frame

`engine_stage_forward(my_player)` also stages the two HUD shaders. This example uses your scene, a screen mesh and a font atlas in `scene.textures`. Assign the ID from `addScreenMaterial` to the screen mesh before constructing the renderer and device.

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

Call `configure` once, and again only to change a size or material. Keep the `Hud` between frames to reuse its storage. The screen mesh shows the security view in both halves.

- **Order.** `renderTo` copies the packet, so one renderer can prepare every view. Draw a feed before the views that show it, or they show its previous image.
- **Persistence.** A feed keeps its last image, so a security camera can update less often than the players. An identical `setTargets` does nothing. A changed set starts every feed black and undrawn.
- **Deformation.** Publish skinning before the first `renderTo` of a frame and leave it until `present` returns, so all views share one pose. Node transforms and visibility can differ per view.
- **Monitors.** Use a white, opaque, unlit material with zero alpha cutoff, as in `addScreenMaterial`, and white vertex colours and UVs from 0 to 1. The feed replaces only the albedo map. A monitor seen by its own camera shows its original texture.
- **Monitor colour.** A monitor applies fog, exposure and the display transform again, so it usually looks darker than the same feed drawn with `hud.target`.
- **Scaling.** Draw a small target into a larger rectangle to scale resolution. Crop with the third `target` argument, `{u, v, du, dv}`. `Device::resize` affects only the window.
- **Clear hint.** With a custom `Lighting::clear`, put the same colour in `RenderTarget::clearHint`. [Windows then clears faster](engineering/how-it-works.md#second-views-hud-and-vsync).

### Present without vsync

On Windows set `Config::vsync = false` to present without waiting, with tearing where the system allows it. The default is true. The browser and offscreen devices ignore it.

### HUD coordinates and colour

| Call | Draws |
|---|---|
| `target(id, rect, uv, tint)` | A rendered target. Its alpha is ignored |
| `rect(rect, color)` | A solid rectangle |
| `sprite(texture, rect, uv, color)` | Part of a scene texture, by index into `scene.textures` |
| The same three with a `HudStyle` last | [Turned, swept, rounded or adding light](#turn-sweep-and-light-up-the-hud) |
| `text(texture, string, origin, size, color)` | One cell per byte from a 16 × 16 atlas |
| `clip(rect)`, `unclip()` | Trim later calls to a rectangle on the CPU |
| `clear()` | Remove all calls and the clip, keep the allocation |

| Input | Rule |
|---|---|
| Rectangle | `{x, y, width, height}` in window pixels from the top left. Later calls draw on top |
| UV | Normalised, 0 to 1 |
| Colour | Straight alpha in display units from 0 to 1, as in an image editor. Blended after tone mapping, without jitter |
| Sprite or font texture | `rgba8` or `srgb8` with straight alpha, added to the scene before creating the device. The engine ships no font |
| Texture levels | A sprite drawn smaller than its picture reads the smaller levels in `Texture::levels`, so fine lines stay even. With one level they break up |
| Text | The byte value picks the cell, row by row from the top left. `'\n'` starts a line and a space only advances. Leave a transparent margin in each cell |

For real fonts and Unicode see [text](text.md). On Windows, `capture` after `present` on an offscreen device includes the HUD.

### Turn, sweep and light up the HUD

`rect`, `sprite` and `target` take a `HudStyle` as their last argument. Name only the fields you need.

```cpp
const float size = 64;
hud.sprite(icon, {40, 40, size, size}, {0, 0, 1, 1}, glm::vec4(1), {.corner = 8});           // A rounded skill icon.
hud.rect({40, 40, size, size}, {0, 0, 0, .7f}, {.sweep = left / cooldown, .corner = 8});     // What is left of its cooldown.
hud.sprite(needle, {200, 30, 12, 120}, {0, 0, 1, 1}, glm::vec4(1), {.turn = angle});         // A gauge.
hud.sprite(flash, {20, 20, 104, 104}, {0, 0, 1, 1}, {1, .6f, .2f, glow}, {.add = 1});        // Light when it is ready.
```

| Field | Default | What it does |
|---|---|---|
| `add` | 0 | 0 covers what is behind and 1 adds light to it. Between them a picture does both, like fire with smoke in it |
| `turn` | 0 | Radians clockwise about the middle of the box |
| `sweep` | 1 | The part of a full circle that shows, clockwise from the top of the box. 0 draws nothing. It turns with the box |
| `corner` | 0 | Radius of the corners in pixels. Half the shorter side makes a circle or a pill |

These boxes have smooth edges at any position and size. `clip` cuts them along its own upright rectangle. The starter's `host::Overlay` takes the same argument.

### HUD over the HDR pipeline

Use `setHud` with the single-view `Pipeline::draw`. Stage the shaders with `engine_stage_hud(my_player)` after `engine_stage_pipeline`. A host that also calls `engine_stage_forward` already has them.

```cpp
hud.clear();
hud.text(font, "PAUSED", {40, 40}, {16, 28});
pipeline.setHud(hud); // Copied. Applies to every later draw.
pipeline.draw(view, light);
pipeline.setHud({});  // Restore the original output.
```

`setHud` rejects `target` calls, because `draw` has no targets. Pass those to `present`, which uses only the `Hud` you give it. Editing the HUD never resets history. Captures include it.

### Draw several HDR views

A photometric raster `Pipeline` takes the same targets and `Hud`. Each target keeps its own HDR images, camera cuts and temporal history. Stage three sets of shaders.

```cmake
engine_stage_pipeline(my_player)
engine_stage_photometric(my_player)
engine_stage_hud(my_player)
```

This example draws a monitor feed, a player with a torch and a top-down map, each with fog and a sun shadow. Create the pipeline once with `Quality{.photometric = true}`.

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

Expect the torch cone in all three views, sun shadows under your casters and a map without perspective. The torch casts no shadow until you [reserve shadow pages](#cast-spotlight-shadows-in-every-view).

Draw feeds first, as with the Device. Set `ViewInput::cut` for a jump in a camera. These restart temporal history:

| Event | Restarts |
|---|---|
| A target skipped in a batch | That target, on its next draw. It keeps its image meanwhile |
| A changed target set | Every target, which also starts black and undrawn |
| `Lighting::exposure`, or `Effects` other than `finish`, `exposure`, `fog`, `center` and `extent` | The view that uses it |
| A changed light set without `continuousLighting` | Every view |
| `reset()`, `Pipeline::resize` or a loading screen | Every target |
| A window frame drawn with `Pipeline::draw` | Every target skipped in it |

- **Mixing with `Pipeline::draw`.** A target drawn only between window frames therefore shows one aliased sample at no saving in cost. To antialias it, draw it with `renderTo` in every batch and show the window as a target through `present`, as [District](../examples/district/main.cpp) does.
- **Resize.** `Pipeline::resize` changes only the window images. Call `setTargets` too if targets follow the window.
- **Per-view settings.** Lights stay set until the next `setLights`. `Lighting`, `Effects` and the draw policy belong to each `renderTo`, so [depth of field and motion blur](game-optics.md) can stay on the player alone. [Local probes](local-probes.md) also go in `Effects`.
- **Cameras.** Perspective and [parallel](cameras.md#light-a-parallel-view) views can share a frame.
- **Loading screens.** `present` with no `renderTo` clears the window to its display-encoded `clear` colour and draws the HUD. On Windows draw a full-window HUD rectangle for a coloured screen.

### Cast spotlight shadows in every view

Reserve a page pool when you create the pipeline, then choose lights by their position in the list passed to `setLights`:

```cpp
engine::gpu::Quality quality{.photometric = true, .shadowPages = 8, .pageSize = 512};
// After setLights and before the first renderTo of the frame:
pipeline.setShadowPages({.lights = {0}, .divisions = 1});
```

- **One pool.** All views and the window share it. A page is reused while its light, resolution and casters match. Moving casters or lights redraw the pages they touch. Hiding the player's body in first person does not leak into the map.
- **Once per frame.** Choose the lights before the first `renderTo`.
- **Pages per light.** With `divisions = 1`, a spot up to 60° half-angle needs one page. A wider spot or a point light needs six.
- **Lamp meshes.** A light inside an opaque lamp mesh is blocked by it. Leave that light out of the list or clear `castsShadow` on the mesh.

| `Quality::pageFilter` | Edges | Needs |
|---|---|---|
| `soft` (default) | Soft, looks best | Nothing more |
| `compact` | Soft, with fewer samples | `engine_stage_page_filters(my_player)` |
| `hard` | Sharp, slightly stepped, cheapest | `engine_stage_page_filters(my_player)` |

## Cost

A host that never calls these functions keeps the original path and never loads the HUD shaders.

- **Every view draws again.** Each `renderTo` repeats the directional light pass, the scene and the resolve. Shrink or refresh secondary views less often first. `Quality::sceneSamples` applies to the whole Pipeline. [FramePacer and scaledTarget](../engine/device/pacing.hpp) help choose a size.
- **First use.** The first `setTargets` loads the HUD program and allocates the images, so call it while loading. The Windows [pipeline cache](pipeline-cache.md) can reuse compiled programs.
- **Changing the set.** On Windows `setTargets` waits for the GPU when the set changes. Frames never read back or wait beyond the usual fences.
- **HUD.** Consecutive calls with the same source share one draw, with or without a style. A quad uploads 96 bytes a frame. `displayStats()` reports the last frame.
- **Spotlight shadows.** A 512 px page is 1 MiB of depth. On Direct3D 12 each target keeps up to three page-table upload buffers of about 0.3 MB. A reserved pool selects a larger surface shader for every view, even with no light chosen, so leave `shadowPages` at zero when you do not need it. See [Night Shift's measured cost](progress.md#cast-spotlight-shadows-in-every-view).

<a id="memory-and-speed"></a>

| Memory | Size |
|---|---|
| A set of Pipeline targets | Up to **768 MiB** |
| A Pipeline target pixel | 40 bytes with one scene sample, 100 with four |
| Three 1920 × 1080 Pipeline targets at four samples | About 593 MiB before reflections. With reflections the set exceeds the cap |
| [Reflections](reflections.md) reserved at 1920 × 1080 | About 26.4 MiB more per view, even at zero strength. Use fewer targets or reduce their dimensions |
| Forward Device targets at their limit | About 256 MiB of colour and depth |

Old and new sets coexist during a replacement. The scene, shadow map and window images are extra. [`pipeline.targetStorage(index)`](frame-stats.md#read-target-storage) reports the images in use.

## Limits

- **Size.** Up to 16 targets and 33,554,432 pixels in total. Up to 65,536 HUD quads, one per rectangle, sprite, target or visible character.
- **HUD pictures in one sheet.** The smaller levels mix neighbours. Leave 4 pixels between pictures that you draw at a quarter of their size.
- **Added light on an HDR screen.** Windows adds it in linear light, so a glow over a bright scene looks a little different there.
- **Forward Device targets** are 8-bit display colour without MSAA and need `Config::materialMaps = false`. `renderTo` takes only direct packets: leave `ViewInput::gpuDriven` false, even with `Config::gpuCulling` on.
- **Pipeline targets** need photometric raster with fixed material maps and no compute bend. A parallel view rejects `Quality::reversedDepth`, an atmosphere and active ray tracing.
- **Monitors.** A feed has one mip, so a distant screen can shimmer. Filtering and perspective also change its pixels.

| | Direct3D 12 | WebGPU |
|---|---|---|
| How the 768 MiB is counted | Allocation sizes reported by the adapter, which can be larger than the pixel total | The pixel total above |
| Changing the set | Waits for the GPU | Does not wait. The browser frees old images after submitted work |
| `renderTo` calls per `present` | No separate check | Up to 64 |
| Largest side | 16,384 pixels | The smaller of 16,384 and the device texture limit |

## When it fails

| What happens | What to do |
|---|---|
| `setTargets` throws `std::length_error` | This synchronous rejection keeps the old set. Use fewer or smaller targets, or recreate the pipeline with `sceneSamples = 1` |
| `setTargets` rejects a size, material ID or clear hint | The current set stays. Correct the value. Hints must be finite and within 0 to 1 |
| `setTargets` asks for photometric raster with fixed maps and no compute bend | Recreate the pipeline without ray tracing, `materialMaps` or `computeBend`, or draw one view with `draw` |
| `renderTo` throws `std::invalid_argument` | Correct the target, size, camera, lighting or effects and repeat that view. Earlier views stay recorded. An unknown target or a packet prepared at another size is rejected before anything is recorded |
| The forward Device's `renderTo` throws `std::logic_error` | More than 64 calls since the last `present`. Present first |
| A `Hud` call throws | An invalid rectangle, UV, colour or `HudStyle`, a quad beyond the capacity or a `hud.target` ID of 16 or above. The failed call adds no quads |
| `present` rejects the HUD | It names a target missing from the current set, a target not drawn since the set changed, or a missing or unsupported texture. The views stay recorded. Correct the `Hud` or pass an empty one and call `present` again without repeating `renderTo` |
| `setShadowPages` throws `std::logic_error` or asks you to present offscreen views | Choose shadowed lights before the first `renderTo` of a frame, or call `present` first |
| `present` without a view asks for photometric raster | A frame with only the HUD needs the same pipeline as render targets. Otherwise draw a view with `setHud` |
| `draw`, `render` or `setTargets` asks you to present | Finish the recorded views with `present` |
| A `hud-vs` or `hud-ps` file is missing | Add `engine_stage_hud(my_player)` and rebuild |
| "Recreate the pipeline after a failed submission" | Direct3D 12 stopped partway through a frame. Destroy the pipeline and build a new one |

- **The monitor stays black.** Check that the security view is drawn and that the mesh uses the chosen material.
- **A device error.** Recreate the device. See [lifetime and inputs](../engine/device/README.md#lifetime-and-inputs).
- **In the browser.** A missing surface image skips that `present`: draw again next frame. WebGPU errors can arrive after a call returns, when the old targets may be gone. Recreate the affected resources as the [browser recovery rules](../engine/device/webgpu/README.md#browser-startup-and-lifetime) say.
- **Turn it off.** `setTargets({})` releases the targets: return to `render` or `draw`. `setShadowPages({})` removes the spotlight shadows, and a pipeline recreated with `shadowPages = 0` drops their cost. `pipeline.setHud({})` removes the HUD.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#second-views-hud-and-vsync)
