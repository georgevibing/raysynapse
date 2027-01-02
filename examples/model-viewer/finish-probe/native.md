# D3D12 colour and bloom probe

Use this Windows counterpart to the [WebGPU probe](README.md) to check whether a highlight changes brightness as it moves across a pixel. Both probes use the same [raster](field.slang) and [compute](probe.slang) sources and the production [resolve functions](../../../raysynapse/device/shaders/resolve.slang). The [oracle](../../../docs/engineering/finish-oracle.md) checks both results against an independent supersampled response.

Use the same [geometry controls](README.md#rasterize-a-small-emitter) for the D3D12 and WebGPU paths. The original filter test stays available without flags.

## Run it

For a portable CPU check, run `node --test examples/model-viewer/finish-probe/native.test.mjs` with Node 24. For a native build, use x64 Visual Studio developer PowerShell with a Windows SDK and Slang on your path. Set `SLANGC` or use `--slangc` for a separate compiler installation. Run these commands from the repository root.

```powershell
node examples/model-viewer/finish-probe/native.mjs --compile-only
node examples/model-viewer/finish-probe/native.mjs --out out/finish-probe/d3d-one.json --eval
```

The first command builds [native.cpp](native.cpp), compiles all three DXIL stages and checks the binary request offline. Set `FINISH_NATIVE_BUILD=1` in the test environment to include this check and rejection of malformed requests in the test suite. The second command requires a desktop NVIDIA RTX 4090 with Shader Model 6.5 and 4× MSAA. Use `--debug` with Windows Graphics Tools for D3D12 validation.

In a checkout the driver compares the shared shader files with `HEAD` after normalizing line endings. In a source export, add `--revision` with the full 40-character source revision. This records `supplied-unverified`. The two probes compute separate source and compiled shader hashes. The optional `--driver` and `--adapter` flags check the actual DXGI driver version and adapter name.

Use a new JSON filename for each capture. Each run keeps its own compiled shaders, executable and binary files under `out/finish-probe/native/run-*`. To change that parent directory pass `--build-dir`. If compilation reports a DXIL validation mismatch, check that `dxcompiler.dll` and `dxil.dll` come from the same x64 SDK. The driver prefers a matching pair under `WindowsSdkVerBinPath` when available. Run `--compile-only` again before recapturing.

## Compare both backends

Capture [WebGPU](README.md) on the same revision, driver and shader sources. In PowerShell, check the two files with

```powershell
$env:FINISH_D3D12 = 'out/finish-probe/d3d-one.json'
$env:FINISH_WEBGPU = 'out/finish-probe/web-one.json'
node --test examples/model-viewer/finish-oracle.test.mjs
```

The pair test requires **both** captures to meet the numeric thresholds. A known energy defect still fails this test even when the backends agree. For individual reports, use `--eval` during capture or run `node examples/model-viewer/finish-oracle.mjs --eval out/finish-probe/d3d-one.json`. Exit 0 means the numeric checks pass. Exit 1 preserves the failing cases. Exit 2 signals bad input or a build or capture error.

## Measured baseline on 18 December 2026

The exported shaders were supplied as `f60eef4df4531445e587c95a91b4ac83e60b5d1d`. The D3D12 run used NVIDIA GeForce RTX 4090, driver 32.0.16.1692. The normalized shader and extracted include hashes matched the [WebGPU baseline](README.md#measured-baseline-on-18-december-2026). The combined vertex, fragment and compute DXIL SHA-256 was `0d082058a52974f8244851ae4ffe03221bc693272ad357b962763c2cac0e03ce`.

All 25,536 pixels returned the four sample IDs. All 35 colour cases met the limits. Peak SDR error was 0.491 code disabled and 0.484 enabled. The neutral ramp had zero channel spread and no reversals. Across 41 bloom fields, **28 of the 32 moving positions exceeded the 3% energy limit**. At a half pixel the response was 16.883% high. Maximum centroid error against the reflected target was 0.0904 px, with 0.619 px physical inward displacement at a corner. Dark leakage was zero. Maximum absolute difference from the current CPU kernel was 0.000000159 per channel. Both APIs reproduce the same energy defect.

The 21 × 16 fields use identical RGB in each lane of a four-sample RGBA16F texture and a second texture with per-sample IDs. The probe controls subpixel coverage by distributing input between adjacent pixels. It quantizes SDR codes in the shader. Full-size viewer captures, real swap-chain conversion, temporal history, motion and performance still need independent review. Offline data cannot certify hardware. The checker always reports `hardwarePassed: false`.
