# Standalone photometric meter

Follow [Build the studio](../device/README.md#build-the-studio) and set
`ENGINE_STUDIO_BENCHMARK=ON` to build the optional `engine-meter` target.
Use a fresh output directory for each run. A Windows example from the
meter binary directory renders the built-in receiver under a distant light.

```powershell
'23 0 0 0 0 2' | .\engine-meter.exe take raster capture 1672 941 - - 4 0 0 1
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
opting in separately need `engine_stage_photometric` and
`engine_stage_joint_filtering` on their target.

## Compare differential motion

Value 16 selects `Quality::differentialMotion` when creating the pipeline.
It changes motion vectors on every draw. The shot still controls temporal
sampling, so use successive frames in one process to exercise history.
Use photometric raster or Windows DXR, without atmosphere, shadow pages,
sample cutouts or joint filtering. Compare 0 against 16, or 1 against 17
with normal filtering. Applications opting in need `engine_stage_photometric`
and `engine_stage_differential_motion`.

```powershell
$frames = '20 0 0 4 0 2', '20 1 0 4 0 2', '20 2 0 4 0 2'
$frames | .\engine-meter.exe standard raster capture 1672 941 - - 4 0 0 1
$frames | .\engine-meter.exe differential raster capture 1672 941 - - 4 16 0 1
```

In the JavaScript meter driver pass `{ differentialMotion: true }` to
`native` or `web`. Only enabled runs add `differentialMotion` to
`run.json`. Omit the option for the original pipeline and report format.

For timing preflight only, add `captureLast: true` alongside `mode: 'timing'` in the JS driver. The native CLI accepts `--capture-last` after both optional paths (use `- -` if absent). This saves `last.png` after rendering the last frame through the timing entry point. Check it against a known sensitive image from the same API. Discard the whole invocation and omit this option for all measured runs.
