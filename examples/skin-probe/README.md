# Skinning probe

A noninteractive test host that compares GPU skinning (`gpu::Quality::skinning`) with the CPU reference (`animation::skinRange`) on the same pipeline settings. It is a standalone CMake consumer of `raysynapse/`, and it uses no assets. `main.cpp` generates two tapered columns, their bone chains, weights and clips.

- 640×360, single sampling, no jitter, no indirect or temporal feedback, raster shadows.
- Static ground prefix, then a deformation tail of 158 + 92 vertices by default. The last workgroup is partial.
- By default, two actors with 3 and 4 joints and distinct palette offsets. Up to four weighted influences per vertex in sparse slots. Each tip uses slot 7.
- Clips key rotation, translation and nonuniform scale. Both modes sample with `Player::seek`.
- GPU mode writes palettes with `animation::writePose` and sets actor-local draw bounds from `Skinning::bounds`. CPU mode publishes vertex ranges.

| Frame | First actor | Second actor | Checks |
|---|---|---|---|
| 0 | rest | rest | |
| 1 | moved | moved | changed from 0 |
| 2 | opposite | opposite | changed from 0 and 1 |
| 3 | held | held | equal to 2, nothing published |
| 4 | moved | held | only the first actor changes, each pixel matches 1 or 2 |
| 5 | rest | rest | equal to 0 |
| 6 | moved | moved | equal to 1, more frames than the D3D12 fenced slots |

### Motion mode

The optional motion mode draws the same seven frames with `Effects::packedMotion` and `Finish::debug = 2`. The captures show screen velocity. Red and green hold the signed x and y velocity and blue holds its length, all scaled to 16 pixels. The basic mode stays the default.

- CPU mode calls `skinRange(..., true)` for every actor on every frame, including held actors, so the previous position advances. GPU mode publishes only changed palettes and takes the prior pose from the device history.
- Frame 5 sets `ViewInput::cut`. The GPU prior pose resets to the current pose. CPU mode publishes the pose twice on frames 0 and 5 for the same result.
- Frames 0, 3 and 5 must be still. Frames 1, 2, 4 and 6 must move, and 6 repeats 1.

The probe has no fallback. In GPU mode an unsupported device, a missing `skin` shader or a rejected palette is an error.

### Direct output

Add `--direct` to the native executable or browser capture command and use a new directory. You can also use `?direct` or `?direct&motion` on the page. The four ground vertices put the tail at byte 256. GPU mode requests [direct output](../../docs/skinning.md#write-poses-straight-into-the-scene) and checks `Pipeline::directSkinning()` before drawing. The CPU reference and checker stay the same. Without the flag the probe checks the separate result buffer.

### Compact weights

Choose one weight option on the native executable or browser capture command. GPU mode checks the slot count and bytes per vertex before drawing. All three formats keep full-precision weights.

| Option | GPU format | Browser pages for CPU and GPU |
|---|---|---|
| Default | Eight slots, 64 bytes | `?cpu` and no query |
| `--compact` | Four slots, 32 bytes | `?cpu` and `?compact` |
| `--pairs` | Eight slots with two joint indices per word, 48 bytes | `?cpu&pairs` and `?pairs` |
| `--shared-full` | Eight slots, 64 bytes, repeated weights | `?cpu&shared-full` and `?shared-full` |
| `--shared-full --fixed-rest` | Same weights with identical immutable rest shapes | `?cpu&shared-full&fixed-rest` and `?shared-full&fixed-rest` |

With `--pairs`, the right column has eight joints and blends five to eight per vertex. Its joint indices start after the left column's three joints. The left column keeps its sparse weights. The GPU requests `Skinning::Weights::compact` and checks that `compactWeights()` is false and `weightStride()` is 48. Both captures use the same longer chain on the right. Try each option with and without `--motion` and `--direct` in fresh directories. The checker needs only the directory and, for motion captures, `--motion`.

### Repeated weights and independent palettes

`--shared-full` gives two 158-vertex columns the same weight span with five to eight live influences. They use different rest cross sections, opposite animation tracks and separate palettes at joint offsets 0 and 8. Adding `--fixed-rest` makes both rest meshes identical and requests `Skinning::Rest::fixedScene`. GPU setup checks `Weights::shared` through the resulting shared rows and 64-byte stride. Frame 4 must show the left column from frame 1 alongside the right column from frame 2. Compare the motion captures too, including the cut on frame 5.

On WebGPU the runner writes `skin.json` with the checked setup row counts and the reservation reported by `Pipeline::edit({}).skinning`. Expect 158 weight rows and 316 rest rows, or 158 rest rows with `--fixed-rest`. WebGPU expands both streams to 316 destinations, rebasing joint indices during upload. Its logical skin reservation is 40,448 bytes with direct output and 60,672 bytes with separate output in either case. These checks cover sharing in the setup and expansion on WebGPU. Device-side row reuse is specific to D3D12.

## Setup

Run every command from the repository root. The checker needs `pngjs`, which this command installs from the lockfile.

```sh
pnpm install --frozen-lockfile
```

Both builds use CMake and Ninja. Choose a new build directory if an existing one was configured with another generator.

## Native (Windows, D3D12)

Use a Visual Studio x64 developer shell.

```sh
cmake -S examples/skin-probe -B out/skin-probe -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/skin-probe
out/skin-probe/player/skin-probe.exe --out out/skin-probe/captures
node examples/skin-probe/check.mjs out/skin-probe/captures

out/skin-probe/player/skin-probe.exe --motion --out out/skin-probe/motion
node examples/skin-probe/check.mjs out/skin-probe/motion --motion

out/skin-probe/player/skin-probe.exe --pairs --direct --out out/skin-probe/pairs
node examples/skin-probe/check.mjs out/skin-probe/pairs
```

With a multi-config generator such as Visual Studio, build with `--config Release` and run `out/skin-probe/player/Release/skin-probe.exe`.

`--out` must name a new or empty directory. The executable runs CPU mode, then GPU mode, each on one reused pipeline. It prints both adapters and writes `cpu-0.png`…`cpu-6.png` and `gpu-0.png`…`gpu-6.png`. Any error exits with a nonzero status. `--motion` writes the same filenames, so give it its own directory. Add the optional `--debug` flag to enable the device debug layer.

## Web (WebGPU)

Use a shell with Emscripten activated.

```sh
emcmake cmake -S examples/skin-probe -B out/skin-probe-web -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/skin-probe-web
```

Capture both modes with the Playwright runner, then check them.

```sh
node examples/skin-probe/capture.mjs out/skin-probe-web/player out/skin-probe-web/captures
node examples/skin-probe/check.mjs out/skin-probe-web/captures

node examples/skin-probe/capture.mjs out/skin-probe-web/player out/skin-probe-web/motion --motion
node examples/skin-probe/check.mjs out/skin-probe-web/motion --motion

node examples/skin-probe/capture.mjs out/skin-probe-web/player out/skin-probe-web/pairs --pairs --direct
node examples/skin-probe/check.mjs out/skin-probe-web/pairs

node examples/skin-probe/capture.mjs out/skin-probe-web/player out/skin-probe-web/shared --shared-full
node examples/skin-probe/check.mjs out/skin-probe-web/shared

node examples/skin-probe/capture.mjs out/skin-probe-web/player out/skin-probe-web/fixed --shared-full --fixed-rest --direct
node examples/skin-probe/check.mjs out/skin-probe-web/fixed

node examples/skin-probe/capture.mjs out/skin-probe-web/player out/skin-probe-web/fixed-motion --shared-full --fixed-rest --direct --motion
node examples/skin-probe/check.mjs out/skin-probe-web/fixed-motion --motion
```

The runner needs `@playwright/test` with its Chromium installed. If Playwright is outside this checkout, set `VIEWER_PLAYWRIGHT` to the absolute path of its module. The runner serves the player on a temporary loopback port and writes the PNG files, `browser.json` and `adapter-<mode>.json`. Use a new or empty output directory for each run. The runner accepts any hardware WebGPU adapter by default. On a machine with several GPUs, add the optional `--adapter` flag with part of a GPU name, such as `--adapter 4090`, to fail the run unless that GPU is active. The optional `--headed` flag shows the browser.

To run the page by hand, serve `out/skin-probe-web/player/` over HTTP in desktop Chromium with hardware WebGPU. `index.html?cpu` runs the CPU reference. `index.html` without a query runs GPU skinning. `?cpu&motion` and `?motion` run the same pair in motion mode. Use one page load per mode. The page rejects fallback adapters.

To drive the page from your own Playwright script, use a 640×360 canvas at device scale factor 1.

```js
const info = await page.evaluate(() => window.ready); // adapter info, or rejects
const frames = await page.evaluate(() => window.skinProbe.frames);
for (let i = 0; i < frames; ++i) {
  await page.evaluate(i => window.skinProbe.draw(i), i); // waits for GPU work and a frame
  await page.locator('#probe').screenshot({ path: `captures/${mode}-${i}.png` });
}
if ((await page.evaluate(() => window.errors)).length) throw new Error('page errors');
```

`draw` rejects out-of-order frames, failed submissions, WebGPU validation errors, device loss and uncaught page errors. Then run `node examples/skin-probe/check.mjs captures`. Save motion captures to a separate directory and add `--motion`.

## Checker

`check.mjs` requires all 14 captures at 640×360. It prints per-frame content statistics, per-comparison difference fractions and moved-pixel coverage. Any of these conditions gives a nonzero exit status.

- A frame is blank or flat.
- A pose change is smaller than 1% of pixels above a channel difference of 16.
- A held, rest-return or repeated frame differs from its original in more than 0.05% of pixels above a channel difference of 2.
- The range frame matches neither source pose in more than 0.3% of pixels.
- CPU and GPU frames differ in more than 0.2% of pixels above 2, or more than 0.05% above 16, or the mean difference exceeds 0.05.
- The pixels that moved from the rest frame overlap with an IoU below 0.98 between CPU and GPU.

With `--motion` it requires the same 14 files and dimensions and skips the colour sequence checks. A pixel is moving when blue exceeds 16, just over 1 pixel of motion. Any of these conditions fails the check.

- CPU and GPU frames exceed the same difference limits as above.
- At least 0.05% of pixels move in frame 0, 3 or 5.
- No more than 0.25% of pixels move in frame 1, 2, 4 or 6.
- The moving pixels overlap with an IoU of 0.98 or less between CPU and GPU, or between frames 1 and 6 of one mode.

## Limits

- One fixed scene. The probe exercises the skinning upload, palettes, ranges and bounds. Motion mode adds packed previous positions and the cut reset. Neither mode tests morph targets, temporal blending or ray tracing.
- The CPU and GPU arithmetic order may differ, so the checker tolerates sparse rounding differences.
- The thresholds assume an opaque canvas at device scale 1. Browser screenshots and native captures are not compared with each other.
