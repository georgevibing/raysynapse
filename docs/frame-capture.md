# Record a frame for RenderDoc or PIX

One call, or `capture` in the console, records everything that the graphics card does in a frame. Open the file in [RenderDoc](https://renderdoc.org/) or [PIX](https://devblogs.microsoft.com/pix/) and go through it step by step: every image, buffer and shader, with the same step names as in the profiler. Use RenderDoc for Vulkan or Direct3D 12, or PIX for Direct3D 12.

## Use it

### From the console

1. Start the game from **RenderDoc**. Or install **PIX** and start the game with `--capture-tool`.
2. Open the [console](console.md) with **F1** and type `capture`. `capture 3` takes three frames.
3. The answer names the file. Open it in the tool.

The Windows player of the starter has `--capture-tool`. In your own program, call this before the first `Pipeline`:

```cpp
#include <raysynapse/device/capture-tool.hpp>

const auto tool = raysynapse::gpu::prepareCapture(); // renderDoc, pix or none.
```

### From the game

Record the frame in which something went wrong:

```cpp
if (looksWrong)
    if (const auto answer = raysynapse::gpu::captureFrames("captures/wrong"); !answer)
        tell(answer.text); // Why nothing was recorded.
```

### Without a window

A frame ends when a window shows it. A test without one marks the beginning and the end:

```cpp
raysynapse::gpu::beginCapture("captures/test");
pipeline->draw(view, light, effects);
tell(raysynapse::gpu::endCapture().text);
```

`--smoke 60 --gpu-capture captures/test` does this for the last frame of a scripted run.

## Cost

Nothing until you ask, unless RenderDoc started the game or `prepareCapture` found PIX. Both watch every call, so the game is slower and its times mean little. A recording takes seconds and can have hundreds of megabytes. Leave `prepareCapture` out of the game that you ship.

## Limits

- **Native applications only.** A page cannot ask for a recording. In a browser use the [layers of the picture](picture-layers.md) and the [profiler](profiler.md), or the WebGPU Inspector extension.
- **PIX must be ready before the first `Pipeline`.** RenderDoc must start the game, because its makers ask games not to load it.
- **One tool at a time.** If RenderDoc is there, it takes the frame.
- **A tool can hide an ability of the card**, such as ray tracing. The renderer then draws the next best technique, and `graphics` in the console says so.
- **A recording holds your images and shaders.** Think before you send one.

## When it fails

- **`No capture tool is available`.** The answer says what is missing.
- **`prepareCapture must come before the first Pipeline or Device`.** Move it to the start of the program.
- **`PIX could not record`.** Record the game once from PIX itself. It says what is missing, such as the developer mode of Windows. Leave `Config::debug` off.
- **`This version of PIX has no ...`.** Install a newer one.
- **`A RenderDoc capture is already in progress`.** Wait for its end, or call `endCapture()` before you ask for more frames.
- **`RenderDoc could not begin a capture`.** Its log says why.
- **The file is not there yet.** It is written a few frames later.
