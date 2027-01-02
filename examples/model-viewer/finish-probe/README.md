# WebGPU colour and bloom probe

Run a 21 × 16 diagnostic on an RTX 4090 to measure the [display curve](../../../raysynapse/device/shaders/display.slang) and the [resolve shader's local glow](../../../raysynapse/device/shaders/resolve.slang). Use the [oracle](../../../docs/engineering/finish-oracle.md) to compare the results with the intended supersampled response. This example does not change the renderer or install controls in the viewer.

## Run it

Use Node 24, Slang with `slangc` on your path and Playwright with its Chromium browser installed. For a separate tools installation, pass `--slangc` and `--playwright` with absolute paths to the compiler and JavaScript package entry. From the repository root, run

```sh
node --test examples/model-viewer/finish-probe/probe.test.mjs
node examples/model-viewer/finish-probe/compile.mjs
node examples/model-viewer/finish-probe/capture.mjs --out out/finish-probe/web-one.json --eval
```

The first two commands use no GPU. Set `SLANGC` to the compiler path to include the compile check in the test suite. Capture rebuilds the shaders and requires a **new output path** each time. Use `--headed` if headless Chromium cannot see a hardware adapter. Use `--help` for alternative browser settings.

In a checkout, the tool checks both shader files against `HEAD` after normalizing line endings. A changed shader or mismatched `--revision` stops capture. In an exported source tree or without Git, supply `--revision` with the full 40-character source revision. The tool records it as `supplied-unverified`. The two content digests are computed in both modes. The optional `--adapter` and `--driver` arguments check Chromium's observations.

With `--eval`, exit 0 means the numeric checks passed. Exit 1 preserves the JSON and identifies differences. Exit 2 signals an input, build or capture problem. Recheck a saved run without using the GPU by running

```sh
node examples/model-viewer/finish-oracle.mjs --eval out/finish-probe/web-one.json
```

## What it measures

The [compiler helper](compile.mjs) copies the original `sceneUnits`, `readScene`, `bloomPixel` and `opticalBloom` functions and the display statements into a generated include under `out/finish-probe/`. It stops on missing or ambiguous anchors. [Slang](probe.slang) includes the original display functions directly.

For each stimulus a [full-screen triangle](field.slang) writes two four-sample RGBA16F targets. The colour texture carries identical RGB values in each sample. The auxiliary texture tags each sample with a distinct ID. A compute pass reads both multisampled textures and verifies the four IDs at every pixel. The probe records linear colour, shader-quantized SDR codes and full linear bloom fields before strength scaling. Subpixel motion uses controlled bilinear input coverage. These are isolated filter measurements. Natural triangle coverage, real swap-chain conversion, temporal history, sky and full-size viewer performance require separate checks.

## Rasterize a small emitter

Use this when a moving highlight shrinks or flashes. Add `--geometry nominal` to draw actual squares. Run from an x64 developer prompt with the [native prerequisites](native.md) and browser tools.

```sh
node examples/model-viewer/finish-probe/native.mjs --geometry nominal --out out/area-win.json --eval
node examples/model-viewer/finish-probe/capture.mjs --geometry nominal --out out/area-web.json --eval
```

Expect exit 1 on both players at nominal size. Keep the JSON. Repeat with `--geometry dense` and fresh filenames for the magnified control. Omit the option for the original filter test. Exit 2 means the measurement itself failed.

The full-screen triangle initializes black and tags each sample. Two more triangles draw an achromatic square with radiance 8 multiplied by 1 or 0.5. This models emission over black, without testing the transparent blend pipeline. Both APIs rasterize 32 horizontal phases per size and intensity, then 64 positions for the smallest source. The dense control enlarges the 2 px square by 4× and the others by 8× per axis, keeping the raster target 21 × 16. Energy is measured in raster units and centroid error in original pixels. Halos have the same kernel in raster space, so compare energy and centroid across scales, not radius.

In the `geometry-1` JSON, inspect `report.missed` first. A missing sample cannot be recovered by changing the filter. Each `results` entry includes the integrated-area target, observed coverage, energy and centroid errors, and a flat row-major `postSampleMask` array. The three numbers per pixel are production bloom, per-sample extraction and the four-bit coverage mask. The [independent calculation](area-oracle.mjs) predicts both channels from that mask. A residual above 0.00002 invalidates the run. The exit code with `--eval` checks the per-sample alternative against 3% energy and 0.5 pixel centroid limits. Inspect `report.postFailures` for the production control. The [results](../../../docs/progress.md#measure-real-emitter-coverage) leave the live effect Experimental.

### Check which emitters would get extra samples

After a nominal capture, run this CPU comparison from the repository root.

```sh
node examples/model-viewer/finish-probe/selection.mjs out/area-win.json
```

Look at grid 8. `fromMask` spends extra samples only where the four hardware samples already saw the square. `fromBounds` visits every pixel the projected square intersects. Each result counts fields outside the 3% energy or half-pixel centroid limit and the equivalent number of 2D midpoint tests. These are isolated squares over black. Their constant emitted radiance cancels in the ratio. The comparison excludes occlusion, texture filtering, the halo pass and GPU time.

Check `offsetBounds` before choosing a grid. Its 32 positions and non-aligned width expose accidental agreement with the original phase spacing. A zero exit means the report was computed. Inspect the failure counts. If the file is incomplete or was captured at dense scale, repeat the nominal capture with a fresh output name.

## Bloom pyramid

[pyramid.mjs](pyramid.mjs) is the schema-3 probe of `BloomFilter::pyramid`: the engine's D3D12 pyramid through [pyramid/native.cpp](pyramid/native.cpp), or the same shaders in Chromium. See [schema 3](../../../docs/engineering/finish-oracle.md#schema-3-the-bloom-pyramid).

## Measured baseline on 18 December 2026

The exported shaders were supplied as `f60eef4df4531445e587c95a91b4ac83e60b5d1d`. Slang 2026.24 produced the WGSL. Chromium 160.0.8195.19 used NVIDIA GeForce RTX 4090 with driver 32.0.16.1692. All 25,536 pixel checks saw four sample IDs.

All 35 colour cases met the numeric limits. Peak SDR error was 0.491 code disabled and 0.484 code enabled. The neutral ramp had zero channel spread and no reversals. Across 41 bloom fields, **28 of 32 moving positions failed the 3% energy limit**. At a half pixel the response was 16.883% high. Maximum centroid error against the reflected target was 0.0904 px, with 0.619 px physical inward displacement at the corner. No dark leakage was detected. The largest absolute difference from the current dense CPU kernel was 0.000000159 per channel. This isolates an energy error in the algorithm. The [D3D12 probe](native.md) reproduces the energy error. Production qualification remains open.

| SHA-256 identity | Digest |
| --- | --- |
| Shared shader paths and normalized sources | `ab5b0a92da512ca4438b6ec12e4e649495f429d04243be308deeda3cb85d1d63` |
| Extracted Slang include | `1c76ea91912e30ba087dcfbf2083660a7b3a38550e01a3d86434fb7f022d0f95` |
| Compiled vertex, fragment and compute WGSL | `3267c917d78f45ce3bb8a44b356d30bbbcaef7e6179edf77be8f1440b2e41d50` |
