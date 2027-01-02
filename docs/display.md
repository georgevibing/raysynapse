# Draw several cameras and a HUD

Show a map in the HUD, put a camera feed on a monitor or split the window between players. The experimental forward [Device](../raysynapse/device/device.hpp) and HDR [Pipeline](../raysynapse/device/pipeline.hpp) reuse one uploaded scene across views.

## Use it

For a game that draws its window with `Pipeline::draw`, go to [a live view in the HUD](#show-a-live-view-in-the-hud). To split the window between cameras, go to [several HDR views](#draw-several-hdr-views). Or start with the [forward Device](../raysynapse/device/README.md#integrate-a-player). In [Night Shift](../examples/game/README.md) **V** toggles a split view, and its [draw function](../examples/game/game.hpp) drives either renderer.

### Compose a frame

Keep each target alive through presentation. Correct a refused HUD and retry without stepping the simulation.

`raysynapse_stage_forward(my_player)` also stages the two HUD shaders. This example uses your scene, a screen mesh and a font atlas in `scene.textures`. Assign the ID from `addScreenMaterial` to the screen mesh before constructing the renderer and device.

```cpp
#include <raysynapse/device/device.hpp>
#include <raysynapse/render/renderer.hpp>
#include <array>

enum View : unsigned { security, player, guest };

// White, opaque and unlit. Returns an index into scene.materials.
unsigned addScreenMaterial(raysynapse::render::Scene& scene) {
    scene.materials.push_back({.name = "monitor", .base = glm::vec4(1), .blend = false, .unlit = true});
    return static_cast<unsigned>(scene.materials.size() - 1);
}

void configure(raysynapse::gpu::Device& device, unsigned screenMaterial) {
    const std::array targets{
        raysynapse::gpu::RenderTarget{320, 180, screenMaterial}, // Appears on that material in other views.
        raysynapse::gpu::RenderTarget{960, 1080},
        raysynapse::gpu::RenderTarget{480, 540}}; // Half resolution, stretched by the HUD.
    device.setTargets(targets);
}

void frame(raysynapse::gpu::Device& device, raysynapse::render::Renderer<>& renderer,
           const std::array<raysynapse::render::ViewInput, 3>& views, const raysynapse::gpu::Lighting& light,
           raysynapse::gpu::Hud& hud, unsigned font, float health) {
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

Call `configure` once, and again only to change a size or material. Keep the `Hud` between frames to reuse its storage.

- **Order.** Draw a feed before the views that show it, or they show its previous image.
- **Persistence.** A feed keeps its last image, so a security camera can update less often than the players. An identical `setTargets` does nothing. A changed set starts every feed black and undrawn.
- **Deformation.** Publish skinning before the first `renderTo` of a frame and leave it until the frame ends, so all views share one pose. Node transforms and visibility can differ per view.
- **Monitors.** Use a white, opaque, unlit material with zero alpha cutoff, white vertex colours and UVs from 0 to 1. A monitor applies fog, exposure and the display transform again, so it usually looks darker than the same feed drawn with `hud.target`.
- **Scaling.** Draw a small target into a larger rectangle to scale resolution. Crop with the third `target` argument, `{u, v, du, dv}`.
- **Clear hint.** Put a custom `Lighting::clear` in `RenderTarget::clearHint` too. [Windows then clears faster](engineering/how-it-works.md#second-views-hud-and-vsync).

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

Use `setHud` with the single-view `Pipeline::draw`. Stage the shaders with `raysynapse_stage_hud(my_player)` after `raysynapse_stage_pipeline`. A host that also calls `raysynapse_stage_forward` already has them.

```cpp
hud.clear();
hud.text(font, "PAUSED", {40, 40}, {16, 28});
pipeline.setHud(hud); // Copied. Applies to every later draw.
pipeline.draw(view, light);
pipeline.setHud({});  // Restore the original output.
```

Editing the HUD never resets history. Captures include it. `present` uses only the `Hud` you give it.

### Show a live view in the HUD

A character in an inventory, a portrait, a map or a rear mirror is a camera with a render target, shown by a `Hud::target` quad. The window keeps drawing with `draw`. Declare the target once, while the game loads. Stage the shaders [as below](#draw-several-hdr-views).

```cpp
const raysynapse::gpu::RenderTarget portrait{480, 720};
pipeline.setTargets({&portrait, 1});
```

Then every frame:

```cpp
hud.clear();
if (inventoryOpen) {
    hud.rect({1290, 170, 500, 740}, {.05f, .06f, .08f, .9f});
    hud.target(0, {1300, 180, 480, 720}, {0, 0, 1, 1}, glm::vec4(1), {.corner = 12});
}
pipeline.setHud(hud);
if (inventoryOpen)
    pipeline.renderTo(0, portraitView, portraitLight, portraitEffects, stage.policy());
pipeline.draw(view, light, effects, stage.policy()); // Last. It shows the window and ends the frame.
```

Expect a live picture inside the panel. The window looks and costs the same as without it.

| To | Do this |
|---|---|
| Keep its edges clean | Give the view `Sampling::temporal` and draw it in every frame that shows it. It is then as clean as the window, with its own history and exposure |
| Close it | Stop calling `renderTo`. The target keeps its last picture and starts its history again when you draw it next |
| Draw it once, for an icon | Call `renderTo` for it in one frame. In a browser repeat it until `targetStorage(id)` is not 0 after the call, for the images come some frames after `setTargets`. Under an [open sky](open-sky.md) call it in every frame until `openSkyState().cloudsComing` is false, or its clouds are missing |
| Open it on something else | Set `ViewInput::cut` for the first frame, so that automatic exposure starts there too |
| Place the character | Put a second copy in the same scene where the window's camera does not see it, such as behind its far plane. Give the view its own `Lighting`, and an `Effects::center` and `extent` around the copy |
| Turn the character | Move the copy with `stage.move` |
| Fill the background | Give `Lighting::clear` the colour of your panel, or stand the copy in front of an unlit plane with the panel's picture. There is [no transparent background](#limits) |
| Put a frame or a label on top | Add it to the HUD after `target`. Quads draw in the order of the calls |

### Draw several HDR views

A photometric raster `Pipeline` takes the same targets and `Hud`. Stage three sets of shaders.

```cmake
raysynapse_stage_pipeline(my_player)
raysynapse_stage_photometric(my_player)
raysynapse_stage_hud(my_player)
```

This example draws a monitor feed, a player with a torch and a top-down map, each with fog and a sun shadow. Create the pipeline once with `Quality{.photometric = true}`.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <array>

namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;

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

Expect the torch cone in all three views and a map without perspective. The torch casts no shadow until you [reserve shadow pages](#cast-spotlight-shadows-in-every-view).

Set `ViewInput::cut` for a jump in a camera. These restart temporal history:

| Event | Restarts |
|---|---|
| A target left out of a window frame | That target, on its next draw. It keeps its image meanwhile |
| A changed target set | Every target, which also starts black and undrawn. The window keeps its history |
| `Lighting::exposure`, or `Effects` other than `finish`, `exposure`, `fog`, `center` and `extent` | The view that uses it |
| A changed light set without `continuousLighting` | Every view that draws with it |
| `reset()`, `Pipeline::resize` or a loading screen | Every target |

- **Ending a frame.** Use `present` when targets fill the window, as in [District](../examples/district/main.cpp), and `draw` when the window has a view of its own.
- **Resize.** `Pipeline::resize` changes only the window. Call `setTargets` too if targets follow it. A browser shows the scene of the earlier size, scaled, until it [has the memory](graphics-failures.md#resize-without-memory-in-a-browser).
- **Per-view settings.** `Lighting`, `Effects` and the draw policy belong to each `renderTo`, so [depth of field and motion blur](game-optics.md) can stay on the player alone.
- **Cameras.** Perspective and [parallel](cameras.md#light-a-parallel-view) views can share a frame.
- **Loading screens.** `present` with no `renderTo` clears the window to its display-encoded `clear` colour and draws the HUD. For a coloured screen on Windows draw a full-window rectangle.

### Cast spotlight shadows in every view

Reserve a page pool when you create the pipeline, then choose lights by their position in the list passed to `setLights`:

```cpp
raysynapse::gpu::Quality quality{.photometric = true, .shadowPages = 8, .pageSize = 512};
// After setLights and before the first renderTo of the frame:
pipeline.setShadowPages({.lights = {0}, .divisions = 1});
```

- **One pool.** All views and the window share it, so reserve pages for every view that draws these shadows. Views that find too few take them from each other and draw them again each frame. A small view can set `Effects::shadows` to false instead.
- **Moving things.** Moving casters or lights redraw the pages they touch.
- **Once per frame.** Choose the lights before the first `renderTo`.
- **Pages per light.** With `divisions = 1`, a spot up to 60° half-angle needs one page. A wider spot or a point light needs six.
- **Fine shadows.** [Contact shadows](contact-shadows.md#light-a-scene-with-lamps) work for these lamps too.
- **Lamp meshes.** An opaque lamp mesh blocks the light inside it. Leave that light out or clear `castsShadow` on the mesh.

| `Quality::pageFilter` | Edges | Needs |
|---|---|---|
| `soft` (default) | Soft, looks best | Nothing more |
| `compact` | Soft, with fewer samples | `raysynapse_stage_page_filters(my_player)` |
| `hard` | Sharp, slightly stepped, cheapest | `raysynapse_stage_page_filters(my_player)` |

## Cost

A host that never calls these functions keeps the original path and never loads the HUD shaders.

- **Idle views** cost memory only. Allocate closed menus during loading.
- **Every `renderTo`** repeats directional lighting, scene rendering and resolve. A [480 × 720 character view](progress.md#show-a-live-view-in-the-hud) costs little. [FramePacer and scaledTarget](../raysynapse/device/pacing.hpp) help size larger views. Refresh them less often if needed.
- **First use.** Call `setTargets` during loading to allocate images and load the HUD program. Changing targets on Windows waits for the GPU.
- **HUD.** Consecutive calls sharing a source use one draw. Each quad uploads 96 bytes per frame. Check `displayStats()` after drawing.
- **Output pass shaders.** Stage the four linear atmosphere resolves with both `raysynapse_stage_output` and `raysynapse_stage_atmosphere`, in either order. Package from fresh folders to exclude stale native programs.
- **Spotlight shadows.** Each 512 px depth page costs 1 MiB. Reserving pages enlarges every view's surface shader even without selected lights. Keep `shadowPages` at zero unless needed. On Direct3D 12 [pages can save time](progress.md#what-the-shadows-of-lamps-cost).

<a id="memory-and-speed"></a>

| Memory | Size |
|---|---|
| A set of Pipeline targets | Up to the [GPU memory that is free](memory.md#keep-memory-for-your-own-work). **768 MiB** in a browser |
| A Pipeline target pixel | 40 bytes with one scene sample, 100 with four |
| Three 1920 × 1080 Pipeline targets at four samples | About 593 MiB, and 673 with reflections |
| [Reflections](reflections.md) reserved at 1920 × 1080 | About 26.4 MiB more per view, even at zero strength. Use fewer targets or reduce their dimensions |
| A forward Device target pixel | 8 bytes of colour and depth |

Old and new sets coexist during a replacement. [`pipeline.targetStorage(index)`](frame-stats.md#read-target-storage) reports the images in use.

## Limits

- **Size.** Up to 16 targets. Up to 65,536 HUD quads, one per rectangle, sprite, target or visible character.
- **HUD pictures in one sheet.** The smaller levels mix neighbours. Leave 4 pixels between pictures drawn at a quarter of their size.
- **HDR screens.** The light of `add` looks a little different there on Windows.
- **Forward Device targets** are 8-bit display colour without MSAA and need `Config::materialMaps = false`. `renderTo` takes only direct packets: leave `ViewInput::gpuDriven` false, even with `Config::gpuCulling` on.
- **Pipeline targets** need photometric raster with fixed material maps and no compute bend. A parallel view rejects `Quality::reversedDepth`, an atmosphere and active ray tracing.
- **No transparent background.** A target is an opaque picture. [Why](engineering/how-it-works.md#second-views-hud-and-vsync).
- **Bounce light beside a window.** All views share one store of [bounce light](indirect-light.md). A target beside a window with probes reads those probes, which lie around the window's camera. Beside a window with the surface grid it draws without. `Pipeline::diffuseLight()` names what the last view used.
- **Monitors.** A distant screen can shimmer. Its feed shows in views drawn with `renderTo`. The window's own `draw`, and the camera of that feed, show the original texture.

| | Direct3D 12 | WebGPU |
|---|---|---|
| How memory is counted | Allocation sizes reported by the adapter, which can be larger than the pixel total | The pixel total above, as on Vulkan |
| Changing the set | Waits for the GPU | Does not wait. The browser says some frames later whether it has the memory. Until then a target draws into the earlier image with its ID, at the size of that one. Without one the window waits if the HUD shows the target. With [upscaling](upscaling.md) the window always waits. With `Config::repeatable` the set changes at once |
| `renderTo` calls per window frame | No separate check | Up to 64 |
| Largest side | 16,384 pixels | The smaller of 16,384 and the device texture limit |

## When it fails

| What happens | What to do |
|---|---|
| A target keeps plainer edges, and `temporalState().historyBytes` is 0 after you drew it | There was no memory for its history. It [returns when the memory is free](memory.md#keep-memory-for-your-own-work). In a browser call `setTargets({})` and then set your list again |
| In a browser a target stays black or keeps its earlier size, and `output().imagesReason` names render targets | There was no memory for the new set. The earlier one goes on, and the window draws as before. Set fewer or smaller targets, or `setTargets({})` first. The pipeline asks for the same set again after an edit of the scene or 300 views. With [upscaling](upscaling.md) the window keeps its last picture, `upscaleState()` has the reason, and only another set goes on |
| `setTargets` throws `The render targets need ... MiB of GPU memory and ... MiB are available` | The old set stays. Use fewer or smaller targets, or recreate the pipeline with `sceneSamples = 1` |
| `setTargets` rejects a size, material ID or clear hint | The current set stays. Correct the value. Hints must be finite and within 0 to 1 |
| `setTargets` asks for photometric raster with fixed maps and no compute bend | Recreate the pipeline without ray tracing, `materialMaps` or `computeBend`, or draw one view with `draw` |
| `renderTo` throws `std::invalid_argument` | Correct the target, size, camera, lighting or effects and repeat that view. Earlier views stay recorded. An unknown target or a packet prepared at another size is rejected before anything is recorded |
| The forward Device's `renderTo` throws `std::logic_error` | More than 64 calls since the last `present`. Present first |
| A `Hud` call throws | An invalid rectangle, UV, colour or `HudStyle`, a quad beyond the capacity or a `hud.target` ID of 16 or above. The failed call adds no quads |
| `setHud` says that `setTargets` declared fewer targets | Call `setTargets` first or correct the ID. The previous HUD stays |
| `draw` says that a render target has no picture yet, or is not declared any more | Nothing was drawn and the window keeps its last picture. Call `renderTo` for that target or set a HUD without it, then call `draw` again in the same frame. After `renderTo` nothing is thrown while the first picture is still being prepared: the window keeps its last picture until it is there |
| `present` rejects the HUD | It names a target missing from the current set, a target not drawn since the set changed, or a missing or unsupported texture. The views stay recorded. Correct the `Hud` or pass an empty one and call `present` again without repeating `renderTo` |
| `setTargets`, `setShadowPages` or `setOutput` asks you to draw or present first | A `renderTo` has begun a frame. Make the change before it, or finish the frame with `draw` or `present` |
| `setLights` says that `Quality::shadowPages` is smaller than the pages needed | The lamps you chose with `setShadowPages` stay chosen, by their place in the list, and the new ones need more pages. The old lamps stay and the next frame draws them. Where spots become point lights, call `setShadowPages({})`, then `setLights`, then choose again. Or reserve more pages |
| `present` without a view asks for photometric raster | A frame with only the HUD needs the same pipeline as render targets. Otherwise draw a view with `setHud` |
| `Device::render` or `Device::setTargets` asks you to present | Finish the recorded views with `present` |
| A `hud-vs` or `hud-ps` file is missing | Add `raysynapse_stage_hud(my_player)` and rebuild |
| "Recreate the pipeline after a failed submission" | Direct3D 12 or the browser stopped partway through a frame. In a browser the rest of the message says what it refused. Destroy the pipeline and build a new one |

- **The monitor stays black.** Check that the security view is drawn and that the mesh uses the chosen material.
- **A device error.** After a late WebGPU rejection or failed D3D12 fence signal, recreate the device and targets. See [lifetime and inputs](../raysynapse/device/README.md#lifetime-and-inputs) and the [browser recovery rules](../raysynapse/device/webgpu/README.md#browser-startup-and-lifetime).
- **In the browser.** A missing surface image skips that frame: draw again in the next one.
- **Turn it off.** `setTargets({})` releases the targets. Set a HUD without them too. `setShadowPages({})` removes the spotlight shadows. `pipeline.setHud({})` removes the HUD.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#second-views-hud-and-vsync)
