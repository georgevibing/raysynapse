# Upscaling

Draw a smaller scene and rebuild it at the screen’s size to save drawing work. Menus and text stay sharp. Upscaling is off by default. Built-in FSR is the normal choice on Windows and in the browser. DLSS is experimental and requires your game to supply NVIDIA’s signed files.

## Turn it on

### In the starter

In your game’s `CMakeLists.txt`, change `GAME_UPSCALING` from `OFF` to `ON`. Run `./dev --web --clean` for the browser or `./dev --clean` on Windows. The menu gains a mode and technique, starting at Off. See [the starter](../examples/starter/README.md).

<a id="experimental-vulkan"></a>
### Vulkan

Follow the [native build](../raysynapse/device/README.md#try-vulkan) and [paired example](../raysynapse/device/tests/pictures/upscale-tests.cpp). Start with single-sample photometric raster. Check `upscaleState(target)` for each feed. Ship the staged FSR notice.

| Vulkan path | What to expect |
| --- | --- |
| Built-in FSR 3.1 | Needs independent blending and D32 depth. Wide storage costs more memory. Selection checks hardware limits, the reported local budget and other views. |
| Reconstructed effects | Test [thin surfaces and scene readers](../raysynapse/device/tests/pictures/upscale-materials-tests.cpp), [volumes](../raysynapse/device/tests/pictures/upscale-volumes-tests.cpp), [reflections](../raysynapse/device/tests/pictures/upscale-planar-tests.cpp), [virtual geometry](../raysynapse/device/tests/pictures/upscale-clusters-tests.cpp), [ray shadows](../raysynapse/device/tests/pictures/upscale-ray-tests.cpp) or [sky and weather](../raysynapse/device/tests/pictures/upscale-air-tests.cpp) separately. Held clouds can still differ from D3D12. |
| [Fallbacks](progress.md#vulkan-reconstruction-and-simulation) | Small views can use temporal reconstruction. Disabling jitter can select spatial resizing. Full ray tracing, a custom resolve and cameras without a compatible single-sample profile draw at native size, and `detail` says why. Check [sample switches](../raysynapse/device/tests/pictures/upscale-samples-tests.cpp). |
| Refused allocation | The next technique draws. A failed optional raster switch keeps the last submitted picture. Check `heldLastPicture`, `reason`, `detail` and `gpuBytes`. |
| Vendor runtimes | Both report `backendUnavailable`. |

### In your C++ loop

Use a photometric raster `Pipeline`. Enable device, assets and animation when adding `raysynapse/`; link `RaySynapse::device` and `RaySynapse::stage`. Stage upscaling after your other camera and material groups:

```cmake
raysynapse_stage_pipeline(game)
raysynapse_stage_photometric(game)
raysynapse_stage_output(game)
raysynapse_stage_upscaling(game)
```

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/stage/stage.hpp>

// stage, config, view, light and effects belong to your game.
raysynapse::gpu::Quality q{.photometric = true};
q.outputPass = true;
q.upscale = raysynapse::gpu::Upscale{}; // Prepared, starting Off.
raysynapse::gpu::Pipeline pipeline(stage.scene(), config, q);
pipeline.setUpscale({.mode = raysynapse::gpu::UpscaleMode::quality});

// After the game's edits and animation, before each draw:
(void)stage.sync(pipeline);
view.sampling = raysynapse::render::Sampling::temporal;
pipeline.draw(view, light, effects, stage.policy());
const auto state = pipeline.upscaleState();
```

Keep Stage alive longer than Pipeline. Settings and state are copies. Dimensions are output pixels; call `resize` when they change and set `view.cut` after a camera jump. Change settings between draws. `setUpscale({})` restores Off. Omitting `q.upscale` prepares nothing; recreate the Pipeline to enable it later.

For experimental Windows vendor upscaling in a source build (`add_subdirectory(raysynapse)`; unavailable in the installed C++ SDK, vcpkg or Conan), configure with `RAYSYNAPSE_ENABLE_STREAMLINE=ON` for DLSS and/or `RAYSYNAPSE_ENABLE_FSR_SIGNED=ON` for AMD, and call `raysynapse_stage_upscale_notices(game)` to copy the MIT interface notices beside the executable. Those switches fetch only hash-pinned MIT headers, never DLLs; default builds download nothing. Before constructing Pipeline, supply your game's identity and the absolute packaged `vendor/nvidia` and/or `vendor/amd` folders:

```cpp
config.vendorUpscaling = {
    .projectId = game.projectId,
    .engineVersion = game.version,
    .nvidiaRuntime = game.nvidiaRuntime,
    .amdRuntime = game.amdRuntime,
};
```

Each folder contains the [packaged runtime lock](#package-a-finished-windows-game). Empty paths load nothing. DLSS needs a stable nonzero UUID and engine version, or a nonzero assigned `applicationId`. Construct this Pipeline before any other D3D12 or DXGI use; its own startup order is automatic.

### In TypeScript

```ts
import { checkSupport, createRenderer } from 'raysynapse';
const support = await checkSupport(); // Before the renderer downloads.
if (!support.ok) throw new Error([support.title, ...support.steps].join(' '));
const renderer = await createRenderer({
  canvas: document.querySelector('canvas')!,
  pipeline: { upscale: { mode: 'off' } },
});
// Load your content and start the loop as in the TypeScript guide.
renderer.setUpscale({ mode: 'quality', technique: 'fsr' });
const state = renderer.upscaleState(); // Also renderer.stats.upscale.
renderer.setUpscale({ mode: 'off' });
```

This browser API uses one canvas per renderer. It downloads extra shaders only with a present `upscale` option. See [TypeScript](typescript.md) for the game loop.

### Offer it in a menu

Mode chooses how much scene detail to draw; technique chooses how to rebuild it.

| Mode | Picture |
|---|---|
| Off | The game’s saved image settings |
| Native | Full-size temporal antialiasing (DLAA with DLSS) |
| Quality | Smaller scene, favouring detail |
| Balanced | Less drawing work and less fine detail |
| Performance | A smaller scene again |
| Ultra Performance | The smallest scene and greatest detail loss |

With [Auto](reach.md#what-auto-does-during-play) or `quality: 'auto'`, a slow card gets a lower quality preset, and the mode keeps its scene size.

Automatic chooses a supported technique. Read `support` to fill the list; hide choices with `backendUnavailable` or `notBuilt`, and hide `dlss` and `fsrRuntime` when their reason is `notPrepared` (vendor runtimes are configured only at Pipeline creation). The viewer requires Cinematic quality.

Show what draws and its sizes first. The `modes` of a technique hold the sizes that it draws. Explain a fallback only for an explicit choice that could not draw. While Off, say “Off”. Keep `detail` in the developer console or JSON state, not in player messages.

**Tools that draw on demand must keep drawing** while `preparing` or `heldLastPicture` is true. Read state after every draw, without repeating the setter. Limit this to 600 frames per change; then stop automatic retries, keep the last picture and show a restart or retry message. The active technique and sizes describe that last picture; before any completed draw they are Off and zero.

In the browser, a present `upscale` option starts program preparation in the background, including when its mode is Off. If you enable it before preparation finishes, the current technique keeps drawing: `preparing` is true, `heldLastPicture` is false and `reason` is `notPrepared`. A game that starts with upscaling uses prepared temporal reconstruction, otherwise Off, until FSR is ready.

### Package a finished Windows game

The stock starter does not enable `RAYSYNAPSE_ENABLE_STREAMLINE`/`RAYSYNAPSE_ENABLE_FSR_SIGNED` or set `Config::vendorUpscaling` by default. For a Windows game that enables those source-build switches in `CMakeLists.txt` and passes its identity and `vendor/<provider>/` folders in `Config::vendorUpscaling` (for example in `host/windows.cpp`), put your own complete signed release files (`bin/x64`, never unsigned files from `development`) and notices in `DIR/nvidia/` and/or `DIR/amd/`, then run `./dev package --windows --upscale-runtime DIR`. [The record](engineering/upscaling.md#game-runtime-lock) lists exact names. The first run checks signatures, creates `upscale-runtime.json` automatically and reports its path; later runs compare it and copy each set into `vendor/<provider>/`.

A changed file stops packaging and names it. Restore the locked file, or check a trusted update, remove the lock and rerun. Failure keeps the last package. RaySynapse ships no vendor DLLs or headers; these files never enter the repository, SDK, npm package or browser build. This summary is not legal advice; read the linked terms before shipping.

| Before shipping | Terms to check |
|---|---|
| NVIDIA DLSS | [NVIDIA DLSS licence](https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt). Distribute only inside a finished application, never alone or under an open source licence. [Notify NVIDIA](https://developer.nvidia.com/sw-notification) before commercial release. Name the use and show NVIDIA’s marks on splash screens, in the about box if present and in credits; provide player terms at least as protective. NVIDIA may name the game and its maker as a user. Ship signed `bin/x64` release files only (never `development`). |
| Streamline and AMD | Include the MIT notices with their files: [Streamline licence](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/license.txt) and [AMD FidelityFX licence](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/7539ae8b6568ad29ed78a753404351daf3b5cca7/Kits/FidelityFX/docs/license.md). |

## Cost

Rebuilding the image takes time and memory, even when the smaller scene costs less. Each active view keeps earlier pictures; read `gpuBytes` for memory use. Prepared Off keeps programs without images or histories. Windows creates its programs with the Pipeline. A change of mode allocates new images. In the browser it does not stop the game; see [the switch measurements](engineering/upscaling.md#preparation-and-live-switches).

A browser downloads the extra shaders only when your game prepares upscaling. TypeScript fetches those for the cameras your game uses; `./dev package --web` stores them in one small file. See [download sizes](engineering/upscaling.md#shader-download-size).

Check `Pipeline::memory()` and compare frame times with Off. See the [Windows results](engineering/upscaling.md#windows-dlss).

## Limits

DLSS is experimental and off by default. It missed the [Windows image quality check](engineering/upscaling.md#windows-dlss). At full size (DLAA), the picture can look less steady than with built-in FSR. So can particles and a second camera shown in the HUD. When you switch to Off, NVIDIA’s library can keep some memory until the game closes.

DLSS needs Direct3D 12, a supported NVIDIA card and driver, signed release files and a game identity. At most four views can use it. NVIDIA’s library chooses the preset for each mode. After four frames that reach no window, a render target with DLSS keeps its last picture until the window shows a frame. Choose `UpscaleTechnique::fsr` if you only call `renderTo`. AMD’s experimental runtime still needs hardware testing. Browsers cannot load either runtime.

Camera motion keeps the DLSS mode and history. Moving edges can differ from native. Check `upscaleState().active`, `reason` and `detail` after changing settings.

If a runtime is unavailable (browser, another card, missing files, fifth view or no memory), the renderer tries AMD’s runtime if supplied, then built-in FSR 3.1.6, existing temporal reconstruction and finally spatial enlargement. It keeps the last completed picture while a change prepares.

Built-in FSR draws surfaces, glass, smoke, fire, particles, the sky with its clouds, weather, reflections, mirrors, bloom and lens blur. The renderer’s earlier reconstruction draws instead, and `detail` says why, with:

- an orthographic camera, path tracing, or a resolve shader or distance field of your own;
- clouds in a scene drawn less than 256 pixels wide;
- [wires kept visible](meshes.md#keep-a-wire-visible) together with motion blur, compact focus blur or local bloom, and solid parts of them with caps;
- `coverageBloom`.

In recorded tests, FSR comes about as close to the ideal picture as AMD’s own program, except for a small difference where motion reveals hidden surfaces. See [the comparison](engineering/upscaling.md#browser-comparison).

Active upscaling uses one scene sample; Off can restore four where supported. Reconstruction can soften detail; enlargement without earlier pictures can shimmer. There is no frame generation. See [combinations](game-api.md#which-features-work-together).

## When it fails

- **Invalid setting:** correct the named mode or technique. C++ throws `invalid_argument`; TypeScript reports an option error. The old request survives.
- **Invalid vendor identity or path:** correct the named `Config.vendorUpscaling` field before constructing Pipeline. Missing files, rejected signatures or unsupported hardware are provider refusals; inspect `support` while the fallback draws.
- **Not prepared:** while `preparing` is true, keep drawing and let the current technique run. If `upscale` was absent at construction, recreate with it present and the staged programs. For a bad C++ target index, use a current target.
- **Program refused:** read its name in `detail`; a fallback keeps drawing. Correct missing files or update the graphics driver, then choose Off and the mode again. In C++ that repeats a failed download; TypeScript needs a new renderer.
- **Too little memory or an unsupported combination:** read `reason`, lower the size or choose Off. The renderer uses a fallback or keeps the last picture. To try again, choose Off and then the mode, or change the mode, the technique or the size. A refused history of earlier pictures also comes back by itself: the renderer asks again after 300 pictures.
- **Device lost:** use the game’s device recovery. DLSS stays away until the game starts again: the new `Pipeline` reports `startupTooLate` and a fallback draws.

[Compiled example](recipes/upscaling.md) · [How it works](engineering/how-it-works.md#upscaling)
