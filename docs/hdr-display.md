# HDR display output

A photometric `gpu::Pipeline` can send highlights above paper white to an HDR display. On Windows the swap chain switches to FP16 scRGB. In the browser the canvas becomes `rgba16float` with extended tone mapping. Diffuse white and the HUD stay at paper white, so an HDR picture looks like the SDR one with brighter highlights. Off is the default and draws the same pixels as before.

## Turn it on

```cpp
#include <engine/device/pipeline.hpp>

gpu::Quality quality{.photometric = true};
quality.outputPass = true; // Required for HDR. Stage engine_stage_output(game) in CMake.
gpu::Pipeline pipeline(scene, config, quality);
pipeline.setOutput({.hdr = gpu::Hdr::available}); // Between frames, any time.

const auto state = pipeline.output();
std::printf("%s, %s\n", state.hdr ? "HDR" : "SDR", state.hdr ? state.format.c_str() : state.reason.c_str());
```

The [starter](../examples/starter/template/main.cpp) asks for `Hdr::available` at every quality. Press **5** to switch it off and on. The HUD line that appears says which one is in use and why.

## Controls

`gpu::Output` is validated by `setOutput`, which throws `std::invalid_argument` naming the field. It never throws because a display lacks HDR.

| Field | Unit | Default | Range | What it does |
|---|---|---|---|---|
| `hdr` | | `off` | `off`, `available`, `always` | `available` uses HDR when the display or browser reports it. `always` uses HDR regardless, which offscreen pipelines use for HDR captures |
| `paperWhite` | nits | 203 | 80 to 1000 | Diffuse white and the HUD. 203 is the reference white of ITU-R BT.2408 |
| `peak` | nits | 0 | 0, or paper white to 10000 | Where the tone curve ends. Zero takes the display's reported peak on Windows, or 1000 when none is reported and in the browser |

`pipeline.output()` returns `OutputState`: `hdr`, the surface `format`, `paperWhite` and `peak` in use (zero in SDR), the `displayPeak` Windows reported, and `reason` when HDR was requested and not used.

## What the curve does

Without HDR nothing changes. With HDR the SDR curve s, with the [display finish](finish.md) if any, is lifted toward the headroom W = peak / paper white: h = s · (1 + (W − 1) · s³), applied to the brightest channel so hue holds. W = 1 is the SDR curve. A metered mid-grey card moves by under 1% at a 1000-nit peak, highlights roll off to the peak and more headroom never makes a value darker. Contrast grading pivots in paper-white units and leaves values above paper white alone. The CPU tests in `engine/device/output-tests.cpp` check these properties.

| Backend | Surface | Value written |
|---|---|---|
| D3D12 | `R16G16B16A16_FLOAT`, `DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709` | Linear scRGB: h · paperWhite / 80, as 1.0 is 80 nits |
| WebGPU | `rgba16float`, `toneMapping: {mode: "extended"}`, sRGB colour space | Extended sRGB-encoded h. 1.0 is the system's SDR white |

On D3D12 `paperWhite` sets the nits of display value 1 and, with `peak`, the headroom. The browser maps value 1 to its own SDR white, so there `paperWhite` changes only the headroom W = peak / paperWhite, and with it how far highlights are lifted. A page cannot read the display's peak, so the browser headroom is an assumption: `peak` if given, otherwise 1000 nits over 203. On a 400-nit panel whose SDR white is near 200 nits, the compositor has about 2× headroom and clips values the curve lifted above that, without a roll-off. Set `peak` lower for such displays. Chromium screenshots of an extended canvas show values up to 1 exactly; the check found code 125 for an expected 125.

## Moving between displays

On Windows the pipeline asks DXGI which display holds most of the window, as the [D3D12HDR sample](https://github.com/microsoft/DirectX-Graphics-Samples/tree/master/Samples/Desktop/D3D12HDR) does. It checks on `resize` and every 30 window frames while `Hdr::available` is set. Each direct draw and each `present` counts once, including a HUD-only loading screen. Drawing several targets with `renderTo` before that `present` does not advance the count. A check costs about 0.02 µs while the DXGI factory is current and the window is on the same monitor, which reuses the last answer. Otherwise it makes a new factory and lists every adapter and output, about 0.3 ms on the test machine (`IDXGIFactory::IsCurrent` turns false when displays or their HDR mode change). Turning Windows HDR off or dragging the window to an SDR display switches back to 8-bit sRGB within 30 frames. The swap chain change drains the GPU once. A failed query never stops a frame: the output stays as it is, `output().reason` says what failed and the next check asks again. In the browser the pipeline checks `matchMedia('(dynamic-range: high)')` at the same times and reconfigures the canvas.

## Captures and targets

- `Pipeline::capture("frame.png")` on an HDR surface saves an SDR rendition: paper white becomes display white and brighter light clips. Use a `.pfm` path for the raw linear scRGB floats.
- Render targets stay 8-bit. Their pictures use the SDR curve, and a monitor in the scene shows them at paper white.
- The HUD composites at paper white. On D3D12 it blends in linear light, so the soft edges of text are slightly lighter than in SDR. In the browser it blends as in SDR.

## Cost and limits

- An HDR window runs the output pass every frame: one RGBA16F image the size of the window and a full-screen pass. The FP16 swap chain doubles the bytes of each back buffer.
- Requires `Quality::outputPass`; `setOutput` with HDR throws `Output::hdr requires Quality::outputPass` otherwise. The forward `Device` has no HDR output.
- `setOutput` cannot be called while a batch is open.
- Wide gamut is not used. Colours stay within Rec.709.
- The browser path needs extended canvas tone mapping, in Chrome 129 or later. A browser that reports an HDR display but ignores `toneMapping` clips the canvas at SDR white while `output()` still reports HDR.

## Recovery

`pipeline.setOutput({})` returns to SDR on the next frame. When the display loses HDR the pipeline returns to SDR by itself and `output().reason` says why.

## Try it

On Windows, turn on **Use HDR** under Settings, System, Display, then run the starter with `./dev start` and press **5**. The HUD line reads `5  HDR 445 nits peak` on a display that reports 445 nits. Bright sky and specular highlights should get brighter while the robot's diffuse colours and the HUD stay as they were. Drag the window to an SDR display and the line changes to the reason within half a second. In Chromium on an HDR display, open the starter page and press **5**: the line reads `5  HDR 1000 nits peak`, or `5  SDR. The browser reports a standard dynamic range display`.

## Tests

On a real display run the starter with `playtest.exe --hdr-probe 300 [--debug]`. It plays the tour in a window, presses **5** at frames 100 and 200 and prints `output()` every 30 frames and after each press:

```
hdr-probe frame=90 hdr=1 format=R16G16B16A16_FLOAT scRGB (linear Rec.709, 1 = 80 nits) peak=445.761 displayPeak=445.761 paperWhite=203 reason=""
hdr-probe frame=102 hdr=0 format=R8G8B8A8_UNORM sRGB peak=0 displayPeak=0 paperWhite=0 reason=""
```

`kit-check <new folder> --exposure --debug` renders three HDR cards and a HUD panel offscreen with `Hdr::always`, saves `.pfm` and `.png` files, and `node examples/kit-check/check.mjs --exposure <folder>` compares each value with the CPU reference within one FP16 code. The browser run checks the canvas configuration and the screenshot codes. With no view, `pipeline.present(hud, {.25f, .5f, .75f, 1})` should show a coloured background and HUD at the same paper white. Set `Config::offscreenClear` to that colour before creating a D3D12 offscreen pipeline to match the resource clear hint. The check reads both regions separately on each backend. See [automatic exposure](exposure.md#tests).

## Sources

- ITU-R [BT.2100](https://www.itu.int/rec/R-REC-BT.2100) for HDR signal levels and ITU-R [BT.2408](https://www.itu.int/pub/R-REP-BT.2408) for the 203-nit reference white.
- Microsoft, [Using DirectX with high dynamic range displays and Advanced Color](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/high-dynamic-range) for scRGB and display detection.
- W3C [WebGPU, GPUCanvasToneMapping](https://www.w3.org/TR/webgpu/#gpucanvastonemapping) and Chrome's [What's New in WebGPU (Chrome 129)](https://developer.chrome.com/blog/new-in-webgpu-129) for the extended canvas.
- Lagarde & de Rousiers, [Moving Frostbite to Physically Based Rendering 3.0](https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf), for the pre-exposed pipeline the output pass sits on.
