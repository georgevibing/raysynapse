# Check display colour and bloom

[Display finish](../finish.md) · [Qualification gates](../qualification.md#image-checks) · [Viewer](../../examples/model-viewer/README.md)

Use the [offline checker](../../examples/model-viewer/finish-oracle.mjs) to compare the [display curve](../../raysynapse/device/shaders/display.slang) and [resolve filter](../../raysynapse/device/shaders/resolve.slang) with independent double-precision calculations. From the repository root, run

```sh
node examples/model-viewer/finish-oracle.mjs --reference
node --test examples/model-viewer/finish-oracle.test.mjs
node examples/model-viewer/finish-oracle.mjs --eval out/finish-d3d12.json
```

The first command prints the reference and the second runs the CPU tests. The last requires a separately recorded capture file. Set both `FINISH_D3D12` and `FINISH_WEBGPU` to capture file paths before running the tests to check a matched pair. Without either path the capture test is skipped. Supplying only one path fails the test.

For real raster coverage, run the [square emitter comparison](../../examples/model-viewer/finish-probe/README.md#rasterize-a-small-emitter) separately. It logs the production response, a per-sample alternative and the observed coverage mask before evaluating energy.

## Capture contract

Schema 2 replaces the incomplete schema 1 measurements. Take the dimensions, exposure, finish controls and case definitions from `--reference`. Produce one JSON object per backend. A capture tool is required to read the GPU buffers. The checker performs no rendering. Use the [WebGPU](../../examples/model-viewer/finish-probe/README.md) and [D3D12](../../examples/model-viewer/finish-probe/native.md) probes for matched raster and compute readbacks.

- Use `schemaVersion` 2, `dimensions` of 21 × 16 with fields `width` and `height`, `exposure` 1 and the five `finish` fields from the reference. The probe expects filmic enabled, temperature zero, debug off and positive bloom. Render single frames with no history, sky or ambient contribution.
- Record `device.backend` as `d3d12` or `webgpu`, the RTX 4090 `adapter` string, `isFallbackAdapter` false, `samples` 4, `driver` and the Chromium `browser` version for WebGPU. Include the 40-character `revision`, shared shader source digest `shaderSha256` and compiled entry point digest `playerSha256` in lowercase hex. Use the same revision and shader sources for both captures.
- Supply all 35 entries from the three `colour` arrays in `colourReadbacks`. Keep each `id`, `coord` and `inputLinear` exactly as specified. Render **each swatch as a separate uniform field**. Neighbouring bright swatches would contaminate the filter. Record `disabledLinear` as three exposed linear channels before display mapping. With photometric raster, use single temporal sampling and `Measurement::exposed` separately for each channel. Restore `Measurement::none` for `disabledEncoded` with finishing off and `finishedEncoded` with finishing on. Both are RGB UNORM8 codes divided by 255. The active curve includes the linear contribution of `0.25 × bloom` times the extracted uniform value. The skin and chart patches use synthetic linear colours.
- Supply all 41 `bloom` cases in `bloomReadbacks`, including `emptyField`. Keep `id`, `kind`, `coord` and `inputLinear` from the reference. Coordinates denote pixel centres starting at (0, 0) in the upper left. For points, distribute linear input to adjacent texels by bilinear coverage. For constant and empty cases fill the field. Read back `linearRGB` as 1,008 row-major numbers in RGB order, the entire linear halo before strength scaling and display encoding. This requires a diagnostic output of `opticalBloom`. The normal exposed meter bypasses bloom. The WebGPU probe reads linear colour directly from the four-sample texture and checks all four sample IDs.

## Why sample coverage matters

Run `node examples/model-viewer/coverage-probe.mjs` to compare the order of filtering and averaging on CPU. Add `--json` for the individual exposure and motion cases. Run `node --test examples/model-viewer/coverage-probe.test.mjs` to check the model. The probe reads no assets and changes no viewer settings.

A pixel with four equal samples of 4 and a pixel with samples 8, 8, 0, 0 both average to 4. With the current soft knee their intended halo energies differ. Applying the curve separately to each sample keeps that distinction. A linear control gives the same energy in either order.

Inspect the width sweep too. A one-pixel square can translate across this regular four-sample pattern without changing the total hit count. Narrower squares can fall between every sample. The sweep compares a rotated four-point pattern with exact area on disjoint squares over black. It uses half-open boundaries and models alpha as a linear multiplier of covered radiance. A GPU may use different positions, sample shading or material blending. Keep the paired hardware test and the original 32 positions.

## Expected failures and limits

The 32 horizontal positions step by ⅛ pixel over four periods. The baseline applies the soft knee after pixel coverage. The intended target extracts full intensity first and integrates coverage, the closed-form supersampled result for this translated impulse and mirrored binomial filter. At intensity 8 the expected integrated signal is 56/15. At half-pixel the baseline produces 48/11, **16.88% high**. At ⅛ pixel it is 4.87% low. In the CPU model 28 of 32 positions exceed the 3% limit. Agreement with the baseline alone cannot pass this check.

Centroid error uses the intended reflected kernel with a 0.5 px limit. A boundary impulse moves inward 7/16 px per boundary axis, giving 0.619 px displacement at the corner. `maxSourceOffsetPx` keeps that physical shift visible separately. The checker also flags missing halo samples, leakage above 0.000001 in dark areas, incorrect flat response, grey ramp reversals, neutral spread over one code and SDR error over two codes.

The evaluator exits 0 for a numeric match, 1 for a mismatch or 2 for invalid data. Inspect the named failing cases and recapture both backends after a correction. Offline files cannot authenticate their source. **`hardwarePassed` always stays false.** Keep raw captures and the independent review separate. These checks cover small synthetic fields. Full-size hardware runs, motion, calibrated colour targets and the rest of the [release gate](../qualification.md) remain necessary.

## Schema 3: the bloom pyramid

Schema 3 checks [`BloomFilter::pyramid`](../finish.md#bloom-pyramid). Schema 2 and its recorded failures are unchanged. `--reference 3` prints the suite: a 96 × 64 field with four levels, 32 points at x = 40 + p/8 (p = 0 to 31) and y = 32, a centre point, five points at the edges and corner, a coloured point, flat greys of 0.18 and 2.0 and an empty field. Each point is a bilinear splat of light 8 per channel. The double-precision pyramid in the checker is the reference.

```sh
node examples/model-viewer/finish-oracle.mjs --reference 3
node examples/model-viewer/finish-probe/pyramid.mjs --native out/pyramid-probe/pyramid-probe.exe --out out/pyramid-d3d12.json --debug --eval
node examples/model-viewer/finish-probe/pyramid.mjs --web --out out/pyramid-webgpu.json --eval
node examples/model-viewer/finish-oracle.mjs --eval out/pyramid-d3d12.json
```

Build the native probe with CMake from [finish-probe/pyramid](../../examples/model-viewer/finish-probe/pyramid/CMakeLists.txt) in an x64 developer prompt with `slangc` on PATH. It runs the engine's own D3D12 `BloomPyramid` and the display pass's `bloomGlow`. The web probe compiles the same Slang to WGSL and runs it in Chromium with the bindings of `raysynapse/device/webgpu/bloom.hpp`. Both upload each field as the RGBA16F linear image, read back the normalized blur before the mix and refuse to run on anything but a hardware RTX 4090.

| Gate | Limit | Compared with |
|---|---|---|
| Energy of a point | 3% | The light put in. An edge point is compared with the reference pyramid, which loses light past the mirrored edge as the GPU does |
| Centroid of a point | 0.5 px | The input position. An edge point moves inward by up to 9.6 px with the mirror, so it is compared with the reference pyramid |
| Flat field | 3% per value | The input grey |
| Empty field | 0.000001 | Zero |

The report also gives the largest difference from the reference field as a fraction of its peak, and the range of halo radius over the 32 phases, which shows spokes or a changing shape. Each gate has a fault in `finish-oracle.test.mjs` that must fail it. The tests also show that Karis firefly weights at full strength break the energy gate on a moving point, which is why they are not used.

Recorded on 19 December 2026 at `d42b602` and later, RTX 4090 driver 32.0.16.1692, D3D12 with the debug layer and Chromium 160: all 42 cases passed on both backends with identical readbacks. Largest energy error 0.10% (RGBA16F input), centroid error 0.057 px, dark leakage 0, field difference 0.07% of peak, halo radius 14.91 to 14.97 px.
