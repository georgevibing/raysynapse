# Know why the graphics card failed

When a graphics card stops, a game usually closes without a word. Here the first call that fails says why, in plain words, and names the steps that the card was working on. While you develop, mistakes in the use of the card show up in your log at once. It works on Windows and in the browser.

## Turn it on

**The report of a stopped card is always there.** On Windows one more line in the `Config` of the pipeline lets it name the step. The starter has it:

```cpp
config.markPasses = true;
```

The frame that fails throws `raysynapse::gpu::DeviceLost`. Its text is meant for a crash report, and `report()` has the parts:

```cpp
try {
    pipeline->draw(view, light, effects);
} catch (const raysynapse::gpu::DeviceLost& error) {
    keepForLater(error.what(), error.report().json());
    throw; // Or go on: destroy this Pipeline first, because it holds the lost device, and then make a new one.
}
```

On Windows it reads like this:

> The graphics device was lost: a GPU command took longer than Windows allows, or accessed memory outside its resources (DXGI_ERROR_DEVICE_HUNG, the name of the card). It was working on: Fog. Just before: Depth, Shadow page (4). Still to come: Bloom, Output, HUD.

A browser does not tell how far the card came, so there you get the steps of the last frame. In the starter's page, `game.deviceLost` has the report.

### Find mistakes while you develop

Set `config.debug = true`, or start a Windows build with `--debug`. Windows then checks each call. What it finds goes to your [log](console.md#write-to-the-log) under `gpu`: each message once, and how often it came at the end. An error also throws. In a debugger the game stops at the call.

`config.debugShaders = true`, or `--debug-shaders`, also checks what shaders read and write. A report then names the memory at the wrong address too. Install **Graphics Tools** in the optional features of Windows for both.

A browser always checks. Its errors go to the same log.

<a id="experimental-vulkan"></a>
### Vulkan

A capture, resize, resource upload or readback can be the first call to report a stopped device. Catch `DeviceLost` around the render loop and its resource changes. The first report stays available through `Pipeline::lost()` until you destroy the pipeline. A lost window surface raises `VulkanSurfaceLost` separately. Recreate the surface and renderer on a live window.

Use `config.markPasses = true` to keep up to 256 named passes from a submission. Vulkan emits labels when `VK_EXT_debug_utils` is available. See `report().waiting` for context on a device loss. It cannot identify the command that stopped the GPU.

Set `config.debug = true` to enable `VK_LAYER_KHRONOS_validation`. Warnings and errors go to the log. Errors also throw at a command or fence boundary. The optional `config.debugShaders` requests GPU-assisted validation and enables debug. Install the validation layer first.

### Try it

`pipeline->loseDevice()` ends the graphics device as a failing driver would. In [Physics Yard](../examples/physics-yard/README.md), open the console with **F1** and type `lose-device`.

### Go on after a failure

Every frame throws now, and so do changes such as `setTargets`. Destroy every `Pipeline` of the lost device first, then make a new one with the same scene. Your game, its bodies and its sounds stay. A browser page needs a new `GPUDevice` first, so a reload is simpler. [Save](saving.md) before.

### Go on after a frame without memory

When the graphics card has too little free memory for one frame, many effects make do with less, and their state says so. A refused [mirror](reflections.md) or finer history does not make `resize` or `selectViews` throw: read `reflectionState().missingMirrorBytes` and `temporalState().technique`. A frame that cannot do without throws a `std::runtime_error` that names what was missing. On Windows you keep the same `Pipeline` and the last picture, and draw again next frame. Without a [temporal scale](lighting-motion.md) ambient occlusion and fog go on. `Pipeline::resize` and `setOutput` throw there, and the old size or output stays.

### Resize without memory in a browser

A browser says after the frame whether it had memory for a larger window. Until then the scene, also when [upscaled](upscaling.md), keeps the earlier size and shows scaled. Your HUD already has the new size.

After a refusal the earlier size stays and nothing throws. The log and the state say why:

```cpp
const auto shown = pipeline->output();
if (!shown.imagesReason.empty())
    tellPlayer(shown.imagesReason); // The scene draws at shown.width x shown.height.
```

When the small image for scaling is refused too, the window is empty until there is room.

The renderer asks again after 300 views, after a scene edit, and at once for another size. `selectViews` keeps the earlier history and reflections in the same way, and `selectRaster` the earlier shadow pages.

The [finer history](lighting-motion.md) of the window comes some frames after its first temporal view. Until then, and after a refusal, edges are plainer and `temporalState().technique` is `stock`.

Old and new images briefly need room together. Without it, make a new `Pipeline` of the new size.

### Test without a graphics card

`config.softwareAdapter = true`, or `--software`, lets the processor draw on Windows. The first frame can take a minute and later ones about a second. A build server can check that your game draws. Only [skin, glass, cloth, hair and lacquer](surfaces.md#limits) look plainer there.

## Cost

`markPasses` writes four bytes at the start and the end of each step, and a frame has 20 to 60 of them. The report costs nothing before a failure. `debug` slows the processor down, and `debugShaders` makes a frame many times slower. Leave both out of the game you ship.

## Limits

- **More than one step can be named**, because a card works on several at once. Begin with the first.
- **The report names a step and not a line.** To look inside a frame, [record one for PIX or RenderDoc](frame-capture.md).
- **Going on after a frame without memory works on Windows only.** In a browser only [size, view profile, shadow pages, finer history](#resize-without-memory-in-a-browser) and [render targets](display.md#when-it-fails) keep the earlier images. A refused image of [bloom](finish.md), [focus](game-optics.md), [outlines](outlines.md), [soft skin](skin.md) or `Linear display` before [exposure](exposure.md) ends the `Pipeline`, also after a resize.
- **Nothing is sent.** Ask your players before your game sends it.
- **A card that hangs takes about two seconds** until Windows gives up. A browser may take longer.
- **A crash of the driver itself** can end the game before anything can be written.

## When it fails

- **`The GPU has no memory left for: ...`.** Other programs or your own scene fill the card. [Draw again](#go-on-after-a-frame-without-memory) in the next frame. When it keeps coming, lower the [quality](reach.md).
- **`The GPU has too little free memory for ...` in a browser.** The game [goes on with less](#resize-without-memory-in-a-browser). Lower the [quality](reach.md) or close other tabs.
- **`WebGPU refused the images of the window` or `the shadow pages`.** The first ones of a new `Pipeline` did not fit. Choose a smaller size.
- **`WebGPU rejected a view update`.** Mostly an effect found no memory in a browser. Make a new `Pipeline`, smaller or with a lower [quality](reach.md).
- **`Enable Graphics Tools validation failed`.** Graphics Tools are not installed. Add them in the optional features of Windows, or start without `debug`.
- **`D3D12 validation error: ...`.** The text says which call was wrong. When it comes from your own shader or pass, look there. Otherwise [report it](https://github.com/georgevibing/raysynapse/issues).
- **`... still holds its lost device`.** Destroy every `Pipeline` of the lost device first. A library of your game can hold it too.
- **The report has no step on Windows.** `markPasses` was off, or the card cannot mark its work.
- **It took longer than Windows allows.** Look for an endless loop in your own shader, or lower the [quality](reach.md).
- **`The graphics driver refused a short version of ...`.** In a browser, mostly on a Mac. A fuller program draws the same picture, but slower. `pipeline->programState()` counts these, and `renderer.stats.programs` does in TypeScript.
- **`The graphics driver refused ... Its surfaces may be missing`.** Only surfaces of that program are missing. Make the named shader shorter, or turn off a setting that its material uses. Wait with the first frame until `pipeline->compiling()` is 0, as the starter does. A program that is needed sooner and refused stops the graphics card.
- **`memory access out of bounds` in a browser.** In a build of your own the stack may be too small. Link with [`-sSTACK_SIZE=1048576`](../raysynapse/device/webgpu/README.md#browser-startup-and-lifetime), as the starter does.
- **`The Windows software adapter does not support Shader Model 6.5`.** Use a newer Windows.
- **`The software adapter cannot draw material lobes together with shadow pages`.** This is a warning, and the game goes on with [plainer surfaces](surfaces.md#limits). To see the full look with `--software`, leave out `Quality::sunCascades` and `Quality::sunDistance`.
