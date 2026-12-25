# Know why the graphics card failed

When a graphics card stops, a game usually closes without a word. Here the first call that fails says why, in plain words, and names the steps that the card was working on. While you develop, mistakes in the use of the card show up in your log at once. It works on Windows and in the browser.

## Turn it on

**The report of a stopped card is always there.** On Windows one more line in the `Config` of the pipeline lets it name the step. The starter has it:

```cpp
config.markPasses = true;
```

The frame that fails throws `engine::gpu::DeviceLost`. Its text is meant for a crash report, and `report()` has the parts:

```cpp
try {
    pipeline->draw(view, light, effects);
} catch (const engine::gpu::DeviceLost& error) {
    keepForLater(error.what(), error.report().json());
    throw; // Or make a new Pipeline and go on.
}
```

On Windows it reads like this:

> The graphics card stopped: one piece of work took longer than Windows allows, or used memory that it must not (DXGI_ERROR_DEVICE_HUNG, the name of the card). It was working on: Fog. Just before: Depth, Shadow page (4). Still to come: Bloom, Output, HUD.

A browser does not tell how far the card came, so there you get the steps of the last frame. In the starter's page, `game.deviceLost` has the report.

### Find mistakes while you develop

Set `config.debug = true`, or start a Windows build with `--debug`. Windows then checks each call. What it finds goes to your [log](console.md#write-to-the-log) under `gpu`: each message once, and how often it came at the end. An error also throws. In a debugger the game stops at the call.

`config.debugShaders = true`, or `--debug-shaders`, also checks what shaders read and write. A report then names the memory at the wrong address too. Install **Graphics Tools** in the optional features of Windows for both.

A browser always checks. Its errors go to the same log.

### Try it

`pipeline->loseDevice()` ends the graphics device as a failing driver would, without harm. In [Physics Yard](../examples/physics-yard/README.md), open the console with **F1** and type `lose-device`. Do this once in your own game, to see what a player would see.

### Go on after a failure

Destroy the old `Pipeline` and make a new one with the same scene. Your game, its bodies and its sounds are not touched. In a browser, the page must ask for a new `GPUDevice` first, so a reload is simpler. [Save](saving.md) before.

### Test without a graphics card

`config.softwareAdapter = true`, or `--software`, lets the processor draw on Windows. The first frame can take a minute and later ones about a second, but the picture is complete, so a build server can check that your game draws.

## Cost

`markPasses` writes four bytes at the start and the end of each step, and a frame has 20 to 60 of them. The report costs nothing before a failure. `debug` slows the processor down, and `debugShaders` makes a frame many times slower. Leave both out of the game that you ship.

## Limits

- **More than one step can be named**, because a card works on several at once. Begin with the first.
- **The report names a step and not a line.** To look inside a frame, [record one for PIX or RenderDoc](frame-capture.md). The steps have the same names there.
- **It stays on the computer.** Nothing is sent. Ask your players before your game sends it.
- **A card that hangs takes about two seconds** until Windows gives up. A browser may take longer.
- **A crash of the driver itself** can end the game before anything can be written.

## When it fails

- **`Enable Graphics Tools validation failed`.** Graphics Tools are not installed. Add them in the optional features of Windows, or start without `debug`.
- **`D3D12 validation error: ...`.** The text says which call was wrong. When it comes from your own shader or pass, look there. Otherwise please [report it](https://github.com/georgevibing/raysynapse/issues) with the text.
- **The report has no step on Windows.** `markPasses` was off, or the card cannot mark its work.
- **It took longer than Windows allows.** Look for a loop without an end in your own shader, or for a setting that is far too high for this card. Then lower the [quality](reach.md).
- **`The software adapter of this Windows has no Shader Model 6.5`.** Use a newer Windows.
