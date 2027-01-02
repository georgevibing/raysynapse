# Standalone photometric meter

For native Vulkan use the [native commands](#measure-a-vulkan-frame) below.

Follow [Build the studio](../device/README.md#build-the-studio) and set
`RAYSYNAPSE_STUDIO_BENCHMARK=ON` to build the optional `raysynapse-meter` target.
Use a fresh output directory for each run. A Windows example from the
meter binary directory renders the built-in receiver under a distant light.

```powershell
'23 0 0 0 0 2' | .\raysynapse-meter.exe take raster capture 1672 941 - - 4 0 0 1
```

The four values after the two file arguments select scene samples, filtering
flags, shadow pages and depth mode. The same filtering word is argument seven
of `_prepareMeter` on WebAssembly. Add the values for the requested options.

| Value | Meaning |
| --- | --- |
| 1 | Filter normals |
| 2 | Sample cutouts at each of four MSAA sites |
| 4 | Reserve the optional joint pipeline |
| 8 | Use joint filtering on eligible opaque draws |
| 16 | Generate differential motion vectors |

For a mapped pack replace the first `-` with its path. Compare 1, 5 and 13
to test ordinary normal filtering, reservation alone and activation. Use 3,
7 and 15 with sample cutouts. Activation needs both 1 and 4 and colour
output. Reservation requires photometric raster without atmosphere or shadow
pages. The masked and blended paths keep their ordinary shaders. The
instrument stages the optional program in its own build only. Applications
opting in separately need `raysynapse_stage_photometric` and
`raysynapse_stage_joint_filtering` on their target.

## Measure a Vulkan frame

Configure the [Vulkan studio](../device/README.md#studio-captures-on-vulkan)
first. From the same checkout root, enable the optional instruments.
Use a fresh output directory for each command. On Windows add `.exe` and
pipe the same input lines from PowerShell.

```sh
cmake -S raysynapse -B out/studio-vk -DRAYSYNAPSE_STUDIO_BENCHMARK=ON
cmake --build out/studio-vk --target raysynapse-studio raysynapse-meter -j 2
printf '1 2\n0 0\n0 1\n0 2\n' | out/studio-vk/sample/player/raysynapse-studio out/vk-ticks --benchmark vulkan-raster timing
printf '23 0 0 0 0 2\n' | out/studio-vk/sample/meter/raysynapse-meter out/vk-meter vulkan-raster capture 321 241 - - 1 0 0 0
```

With the workspace packages installed, run the [combined check](../../tests/vulkan-benchmark.mjs) from the root with `node tests/vulkan-benchmark.mjs out/studio-vk out/vk-meter-check`. Add `--rays` on hardware with Vulkan ray queries. It checks the fixed input schedule, rejects DXR and software arguments and compares the meter capture to its timed final frame. Discard these short runs when measuring performance.

The studio takes a warmup count and measured length followed by one
shot and 60 Hz ribbon tick per frame. Expect the Vulkan backend, technique,
adapter, tracing state and two `Frame` records. Use `control` for serialized
frames without timestamps and `capture` for the two measured PNGs. The
meter takes six integers per frame. Its example writes `0.png` and
`frames.csv`. Use `timing` to collect the CSV without image readback.

Use `vulkan-ray` to require hardware ray queries or `vulkan-legacy` for the
meter's legacy raster controls. Check the printed adapter. These commands
run offscreen and omit `--software`. They do not select a DXR or WebGPU
comparison run.

Timing requires graphics queue timestamps and a single camera. Use
`capture` when timestamps are unavailable. `gpuMs` covers the submitted
camera before presentation or readback. The light, scene and resolve
intervals exclude early preparation. Ray-shadow tree work counts toward
scene time. `videoBytes` counts tracked Vulkan allocations, including
host-visible buffers. This is separate from the studio's peak process
working set in bytes. Disable `RAYSYNAPSE_STUDIO_BENCHMARK` and rebuild to
remove the instrumentation.

## Compare differential motion

Value 16 selects `Quality::differentialMotion` when creating the pipeline.
It changes motion vectors on every draw. The shot still controls temporal
sampling, so use successive frames in one process to exercise history.
Use photometric raster or Windows DXR, without atmosphere, shadow pages,
sample cutouts or joint filtering. Compare 0 against 16, or 1 against 17
with normal filtering. Applications opting in need `raysynapse_stage_photometric`
and `raysynapse_stage_differential_motion`.

```powershell
$frames = '20 0 0 4 0 2', '20 1 0 4 0 2', '20 2 0 4 0 2'
$frames | .\raysynapse-meter.exe standard raster capture 1672 941 - - 4 0 0 1
$frames | .\raysynapse-meter.exe differential raster capture 1672 941 - - 4 16 0 1
```

In the JavaScript meter driver pass `{ differentialMotion: true }` to
`native` or `web`. Only enabled runs add `differentialMotion` to
`run.json`. Omit the option for the original pipeline and report format.

For timing preflight only, add `captureLast: true` alongside `mode: 'timing'` in the JS driver. The native CLI accepts `--capture-last` after both optional paths (use `- -` if absent). This saves `last.png` after rendering the last frame through the timing entry point. Check it against a known sensitive image from the same API. Discard the whole invocation and omit this option for all measured runs.
