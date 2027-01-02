# HDR display output

On an HDR screen, highlights above paper white get brighter while diffuse white and the HUD stay where they were, so the picture looks like the SDR one with more headroom. Windows uses an FP16 scRGB swap chain and the browser an extended `rgba16float` canvas. Off is the default and draws the same pixels as before.

## Turn it on

The [starter](../examples/starter/template/main.cpp) asks for `Hdr::available` at every quality. Press **5** to switch it off and on. The HUD line says which one is in use and why.

- **Windows.** Turn on **Use HDR** under Settings, System, Display, then run the starter with `./dev start` and press **5**. The HUD reads `5  HDR 445 nits peak` on a display that reports 445 nits. Bright sky and specular highlights get brighter while the robot's diffuse colours and the HUD stay as they were. Drag the window to an SDR display and the line changes to the reason within half a second.
- **Browser.** In Chromium on an HDR display, open the starter page and press **5**. The line reads `5  HDR 1000 nits peak`, or `5  SDR. The browser reports a standard dynamic range display`.

- **Vulkan.** Automatic HDR requires an HWND on a monitor in HDR mode and an FP16 scRGB swapchain. Physical HDR monitor presentation on Vulkan remains unverified. Other host surfaces and offscreen captures stay in SDR in automatic mode. Choose `Hdr::always` for an offscreen scRGB capture. A surface that cannot present that format refuses the forced request. If the swapchain loses scRGB during a display change, the renderer skips the incompatible presentation and checks again before the next frame, including its first offscreen view. If forced HDR is still unavailable, select SDR with `pipeline.setOutput({})` after the `std::invalid_argument` and retry. Use `output().reason` to diagnose automatic fallback. See the [output check](../raysynapse/device/tests/pictures/output-tests.cpp).

In your own loop, reserve the output pass and ask for HDR:

```cpp
#include <raysynapse/device/pipeline.hpp>

gpu::Quality quality{.photometric = true};
quality.outputPass = true; // Required for HDR. Stage raysynapse_stage_output(game) in CMake.
gpu::Pipeline pipeline(scene, config, quality);
pipeline.setOutput({.hdr = gpu::Hdr::available}); // Between frames, any time.

const auto state = pipeline.output();
std::printf("%s, %s\n", state.hdr ? "HDR" : "SDR", state.hdr ? state.format.c_str() : state.reason.c_str());
```

| `gpu::Output` | Unit | Default | Range | What it does |
|---|---|---|---|---|
| `hdr` | | `off` | `off`, `available`, `always` | `available` uses HDR when the display or browser reports it. `always` uses HDR regardless, which offscreen pipelines use for HDR captures |
| `paperWhite` | nits | 203 | 80 to 1000 | Diffuse white and the HUD. 203 is the reference white of ITU-R BT.2408 |
| `peak` | nits | 0 | 0, or paper white to 10000 | Where the tone curve ends. Zero takes the display's reported peak on Windows, or 1000 when none is reported and in the browser |

`pipeline.output()` returns `OutputState`: `hdr`, the surface `format`, `paperWhite` and `peak` in use (zero in SDR), the `displayPeak` Windows reported, and `reason` when HDR was requested and not used. It also has the `width` and `height` the scene is drawn at, and `imagesReason` when the window [keeps an earlier size](graphics-failures.md#resize-without-memory-in-a-browser).

With `Hdr::available` the pipeline follows the window. On Windows it checks the display that holds most of the window on `resize` and every 30 window frames. In the browser it checks `matchMedia('(dynamic-range: high)')` at the same times and reconfigures the canvas.

### Paper white in the browser

The browser maps display value 1 to its own SDR white, so there `paperWhite` changes only the headroom, peak / paperWhite, and with it how far highlights are lifted. On D3D12 `paperWhite` sets the nits of display value 1. A page cannot read the display's peak, so the browser assumes `peak` if given, otherwise 1000 nits over 203. Set `peak` lower for a dim panel.

### Captures and targets

- **Captures.** `Pipeline::capture("frame.png")` on an HDR surface saves an SDR rendition: paper white becomes display white and brighter light clips. Use a `.pfm` path for the raw linear scRGB floats.
- **Render targets stay 8-bit.** Their pictures use the SDR curve, and a monitor in the scene shows them at paper white.
- **The HUD, outlines and debug lines composite at paper white.** On Windows and with Vulkan they blend in linear light, so soft edges are slightly lighter than in SDR and a half transparent tint is clearly lighter. In the browser they blend as in SDR.

## Cost

- **Every frame.** An HDR window runs the output pass: one RGBA16F image the size of the window and a full-screen pass. In the browser the image is there only when [automatic exposure](exposure.md#cost) needs one. The FP16 swap chain doubles the bytes of each back buffer.
- **Display checks.** A check on the same monitor reuses the last answer and costs almost nothing. After displays or their HDR mode change, it lists every adapter and output again, a fraction of a millisecond.
- **Switching.** The swap chain change drains the GPU once.

## Limits

- **Photometric `Pipeline` with the output pass.** The forward `Device` has no HDR output.
- **Rec.709 only.** Wide gamut is not used.
- **Browser support.** The browser path needs extended canvas tone mapping, in Chrome 129 or later. A browser that reports an HDR display but ignores `toneMapping` clips the canvas at SDR white while `output()` still reports HDR.
- **Browser headroom is a guess.** On a 400-nit panel whose SDR white is near 200 nits, the compositor has about 2× headroom and clips values the curve lifted above that, without a roll-off.
- **Display capability sets the headroom.** Without HDR the pipeline draws SDR.

## When it fails

- **A field is rejected.** `setOutput` throws `std::invalid_argument` naming the field. It never throws because a display lacks HDR: read `output().reason` instead.
- **`Output::hdr requires Quality::outputPass`.** Create the pipeline with `Quality::outputPass` and stage `raysynapse_stage_output`.
- **`Draw or present the window before changing the output`.** `setOutput` cannot be called while a batch is open. Call it between frames.
- **The window or the graphics card refuses the change.** `setOutput` throws what Windows or the driver said, and the old output stays. Go on drawing, or ask again.
- **The display loses HDR.** Turning Windows HDR off or dragging the window to an SDR display switches back to 8-bit sRGB within 30 frames, and `output().reason` says why.
- **A display query fails.** The frame still draws and the output stays as it is. `output().reason` says what failed and the next check asks again.
- **Highlights clip flat in the browser.** Set `peak` to what the panel can show.
- **Turn it off.** `pipeline.setOutput({})` returns to SDR on the next frame.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#hdr-display-70) · [How it works](engineering/how-it-works.md#hdr-screens)
