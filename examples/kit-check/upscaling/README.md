# FSR input comparison

This opt-in test host compares recorded inputs with AMD's signed FSR 3.1 provider and original HLSL passes. Browser replay uses WebGPU. The isolated Windows replay calls the production Direct3D 12 upscaler without Pipeline or a window, using hardware or WARP. Vendor files stay outside the renderer and games.

## Use it

First build the isolated replay with the already installed Emscripten environment, a populated checkout-local cache and GLM from `out/core` or the folder in `GLM_SOURCE`:

```sh
node examples/kit-check/upscaling/build-replay.mjs
node examples/kit-check/upscaling/build-replay.mjs --link
```

On the machine reserved for GPU review, select the existing Playwright installation with `PLAYWRIGHT_PATH`. Run each sequence separately so the launcher keeps its 90-second process limit:

```sh
node examples/kit-check/upscaling/replay.mjs --sequence hairline-pan-quality --tier wide
```

Sequence names are in [replay-fixtures.hpp](replay-fixtures.hpp). Repeat with `--tier narrow` when tier1 is offered and enabled. Exit 0 means the port runs correctly; it does not judge picture quality. The replay checks flat brightness within 1%, finite output and an empty picture staying empty, alongside resource and replay contracts. It prints all other picture measurements as `METRIC`. An incomplete/validation/device/deadline failure does not qualify as a recording.

Supply SDK 2.4.0, its signed runtime folder and DXC. Set `FFX_KITS_PATH` to its `Kits/FidelityFX` directory, `FSR_RUNTIME_DIR` to the dedicated directory containing only `amd_fidelityfx_loader_dx12.dll` and `amd_fidelityfx_upscaler_dx12.dll`, and `DXC_PATH` to the existing `dxc.exe`. From the checkout in a Windows developer PowerShell:

```powershell
cmake -S examples/kit-check/upscaling -B out/upscaling-reference -A x64 -DKIT_CHECK_UPSCALING_REFERENCE=ON "-DFFX_KITS_PATH=$env:FFX_KITS_PATH"
cmake --build out/upscaling-reference --config Release --target upscaling-reference --parallel 2
$upscaleReferenceExe = '.\out\upscaling-reference\Release\upscaling-reference.exe'
& $upscaleReferenceExe --mode runtime --dll-dir $env:FSR_RUNTIME_DIR --expected-version 3.1.6 --input out/upscaling-1c/port-wide --output out/upscaling-1c/amd-runtime
node examples/kit-check/upscaling/compare.mjs out/upscaling-1c/port-wide out/upscaling-1c/amd-runtime --out out/upscaling-1c/compare-runtime
```

The host prints all provider names and verifies the actual context's provider ID/name after applying the selected version override. `reference.json` records provenance. Auto exposure, sharpening and debug flags are off. The host derives vertical API FOV from the recorded horizontal tangent; `preExposure` is the accumulated `deltaPreExposure`, while the exposure image remains a separate input.

For the first differing pass, record one sequence with `--dump-passes --sequence NAME --tier wide`, then:

```powershell
& $upscaleReferenceExe --mode passes --dxc $env:DXC_PATH --sequence hairline-pan-quality --input out/upscaling-1c/port-wide --output out/upscaling-1c/amd-passes
node examples/kit-check/upscaling/compare.mjs out/upscaling-1c/port-wide out/upscaling-1c/amd-passes --sequence hairline-pan-quality --passes --out out/upscaling-1c/compare-passes
```

Use a separate replay artifact directory under `out/` for pass dumps when both whole-picture tiers are already exported; copy the three built replay artifacts there and pass that directory as the launcher's positional argument. Original AMD HLSL is included from the external SDK and compiled with the supplied DXC. Its arithmetic is unchanged. The fixed permutation is FP32, no-wave SPD, analytic Lanczos, no sharpening. No signed DLL is needed for `--mode passes`.

### Windows recorded-input comparison

With the same SDK and signed runtime, make all fifteen input sequences once and feed them to both implementations on the same adapter. The native replay also needs the pinned Slang compiler on `PATH` and the ordinary GLM dependency. From a Windows developer PowerShell:

```powershell
cmake -S examples/kit-check/upscaling -B out/upscaling-native-reference -A x64 -DKIT_CHECK_UPSCALING_REFERENCE=ON -DKIT_CHECK_UPSCALING_NATIVE_REPLAY=ON "-DFFX_KITS_PATH=$env:FFX_KITS_PATH"
cmake --build out/upscaling-native-reference --config Release --target upscaling-inputs upscaling-reference upscaling-native-replay --parallel 2
& out/upscaling-native-reference/Release/upscaling-inputs.exe out/upscaling-native/inputs
& out/upscaling-native-reference/Release/upscaling-reference.exe --adapter software --mode runtime --expected-version 3.1.6 --dll-dir $env:FSR_RUNTIME_DIR --input out/upscaling-native/inputs --output out/upscaling-native/amd
node examples/kit-check/upscaling/native-replay.mjs --software --debug --player out/upscaling-native-reference/Release/upscaling-native-replay.exe --shaders out/upscaling-native-reference/native-replay-shaders --input out/upscaling-native/inputs --out out/upscaling-native/port --reference out/upscaling-native/amd
```

Use a fresh output directory. The native host uploads each recorded colour, depth, motion and mask image directly to the upscaler in [passes/fsr31.hpp](../../../raysynapse/device/passes/fsr31.hpp), preserves the recorded constants and resets, and reads back its half-float result. It never uses the scene transport or input compositor. `port-narrow` contains the browser-compatible frame files, manifests and captures. The wrapper checks completed sequences, the debug layer and the matching DXGI adapter identity, then calls [compare.mjs](compare.mjs) with the unchanged parity and quality limits. It retains `native.json`, logs and `comparison/report.json` even when comparison fails.

The Windows workflow draws AMD's pictures in the `reference` job on `windows-2022` and ours in the `replay` job on `windows-latest`, which gets the same input files. AMD's signed program crashes on Server 2025's software adapter, and that of Server 2022 has no Shader Model 6.5 for our shaders. The two software adapters have the same identity, so only their LUIDs may differ. For hardware, remove `--software` and change AMD's `--adapter software` to `--adapter hardware`; use the recorded adapter identities to confirm the same device was selected.

### Browser integration check

This separate entry point draws the starter's authored robot and ground through the public Pipeline API. It does not change the starter or viewer. From a developer shell with the pinned tools and dependencies already present, configure the ordinary starter build with the test hook:

```sh
emcmake cmake -S examples/starter/template -B out/upscaling-diagnostic -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_ROOT="$PWD" -DCMAKE_PROJECT_INCLUDE="$PWD/examples/kit-check/upscaling/diagnostic.cmake"
cmake --build out/upscaling-diagnostic --parallel 2
node examples/kit-check/upscaling/diagnostic.mjs --current out/starter-web/player --base out/base/starter-player
```

Supply the same offline dependency overrides and Emscripten cache as the ordinary starter build. The current starter must be built from its unchanged entry point; the preserved base must be built from `a98f8249` using the same toolchain and flags. No step downloads a browser. `PLAYWRIGHT_PATH` may name the existing Playwright installation.

With `--part absent`, `off`, `sizes`, `faults` or `samples` the command runs one independent part with a 40-second work deadline and a 46-second hard deadline, including cleanup. Run them one at a time, because one measures. The complete command has an 80-second work deadline and an 86-second hard deadline. `absent` and the complete command get up to four minutes more for [the programs of the page](#wait-for-the-programs-of-a-page). It compares all 40 base/current absent-option pictures and observes shader source texts, fetches, GPU allocation descriptors, memory and draw calls. It then draws 40 slow-camera frames at 1920×1080 per mode, reports state and per-pass GPU time, and saves PNGs of frames 1, 8 and 40. Preparation ends after 30 frames with no new programs. Frames 8–40 reject shader compilation and GPU image/buffer allocations. Missing GPU timestamps fail the timing check.

| Check | Required result |
|---|---|
| One-sample stock, native FSR and Quality | Scene-pass medians: native ≤1.25× stock, Quality ≤0.75×. The 1.10×/0.60× targets are reported separately. |
| Off from construction and after Quality | All 40 picture hashes equal absent four-sample drawing after the same reset; tracked total GPU memory ≤absent +1 MiB. |
| Initial-on, forced-wide page | No four-sample draw or multisample-reader pipeline compiled before off is requested. |
| Balanced, Performance, Ultra Performance, forced wide | FSR active at the requested size; the format tier and program counts are recorded. |
| Resize/cut/mode edits, targets and skips | Last picture retained while preparing; independent histories recover. Single sampling, disabled jitter and orthographic projection report their fallback. |
| Targets declared while off (`--part faults`) | Enable after creation, disable, replace while off, enable again, then replace while on. A pending transaction preserves the full window hash; a skipped target keeps its HUD inset hash and history even across the switch back to four samples. |
| Refused allocation and reported 4 MiB binding limit | Matching reason/detail and a completed picture; recovery at Quality after off/on. |
| Refused change from four scene samples to one | The last picture stays and no later frame asks for images. Off and the same mode between two frames is another try. |
| Memory after recovery | Save the transient overlap; require the ordinary Quality byte count on two consecutive frames within eight extra frames. |

The target checks show the feed in a fixed HUD inset and save each completed transition. Target removal finishes before the memory fault is armed; recorded allocation labels prove that an FSR graph scope was refused. The page gives FSR images that the browser has refused, and their views must leave no graphics error. The limit test overrides the enabled-device limit reported to the renderer because WebGPU does not grant limits below its defaults. The underlying device is real. `scene-timing.json`, per-mode traces, off-comparison files and `diagnostic.json` retain the measurements. The target assertions also have CPU negative controls: `node --test examples/kit-check/upscaling/diagnostic-checks.test.mjs`.

`--part effects --effect name,name` draws one small scene per effect three times: with four samples and without the option, with today's reconstruction, and with FSR from the same size. The three pictures of frames 8, 24 and 40 lie side by side in `effect-<name>-<frame>.png`. The scenes are in [effects.hpp](effects.hpp). A scene fails when FSR leaves it to another technique without naming that in its row.

Artifacts go under `out/upscaling-1d/browser`. Failures exit 1, including a timeout, missing files, missing WebGPU, a software adapter, validation errors or a failed assertion. The command closes its browser process tree and localhost server. Passing is functional evidence only; AMD image qualification remains separate.

### Live-switch check

Measure shown-picture gaps, omitted frames, background preparation time and blocking pipeline calls on the starter player built with `GAME_UPSCALING=ON`:

```sh
node examples/kit-check/upscaling/switch.mjs --player out/starter-web/player --absent out/starter-plain/player --tier medium --cold 1
```

`--absent` names the same starter built with `GAME_UPSCALING=OFF`; both are opened seven times in turn to compare the first picture. Without it that comparison is left out. `--part start` tests only the switch after 0 s, `--part later` the switch after 8 s with the four that follow, and `--part first` only the first pictures. The three together are the whole check. Give `--cold` a number that was not used before. The command salts the optional shader group so the driver compiles unseen programs, tests Off to Quality after 0 s and 8 s, then switches Quality, Performance, Off, temporal reconstruction and back to Quality. Pure limit checks and negative controls run without a browser via `node --test examples/kit-check/upscaling/switch-checks.test.mjs`.

### Wait for the programs of a page

`--part absent` and the switch check count programs, so they first wait until the page is quiet: no program is open and none is asked for. This is preparation. Every comparison follows it unchanged, and its length is printed but not judged. The wait fails when no program arrives for 60 seconds, or when programs still arrive after four minutes. It then names the open ones.

The browser builds two programs at a time, also those that no picture needs yet. On an RTX 4090 with Chromium on Windows the starter asks for 103, and the largest 37 take 4 to 20 seconds each. In a new browser profile the last one arrives 70 to 80 seconds after the page opens, and after about 113 seconds if the driver has not seen the programs either. Plan this time on the card:

| Command | Driver knows the programs | Cold driver, estimated |
|---|---:|---:|
| `diagnostic.mjs --part absent` | 1 min 45 s | 3 min |
| `switch.mjs --part start` or `--part later` | 1 min 25 s | 2 min 15 s |
| `switch.mjs` without `--absent` | 3 min | 4 min 30 s |

### Windows integration check

From a Windows developer PowerShell with the pinned tools and dependencies already present, build the same starter test hook:

```powershell
cmake -S examples/starter/template -B out/upscaling-diagnostic-native -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRAYSYNAPSE_ROOT=$PWD" "-DCMAKE_PROJECT_INCLUDE=$PWD/examples/kit-check/upscaling/diagnostic.cmake"
cmake --build out/upscaling-diagnostic-native --parallel 2
node examples/kit-check/upscaling/diagnostic-native.mjs --player out/upscaling-diagnostic-native/player/playtest.exe --software --debug --out out/upscaling-2/warp
```

`--software` draws with WARP at 480×270 for 12 frames per scenario. Pass `--part off`, `native`, `quality`, `mode-change` or `target` to run one independent part within four minutes on WARP, or omit `--part` to run all of them together. It checks native FSR, Quality, off after Quality, a mode change and an independent target. It requires zero debug messages, no programs or allocations in steady frames, off pictures equal to absent-option pictures, and pictures that are neither blank, flat nor inverted. The game asks for four samples and draws every triangle there, so that a smaller FSR scene does not leave a simpler model behind after Off. Software timings are printed per scenario and do not gate the run. A run that reaches its deadline prints the step, the state it waits for and the calls of its drawing thread. `playtest.map` beside the player names their addresses. Each PNG, target inset, state, memory, program count and log is written as soon as it exists and remains in the output folder on failure.

For the hardware check, omit `--software` and use a fresh `--out` directory. It draws 40 frames per mode at 1920×1080 with scene timing gates and an 86-second deadline. `--debug` enables the Direct3D debug layer on either adapter. The Windows workflow compiles Release and Debug and runs the split WARP parts, allocation-refusal scenes and effect scenes in parallel matrices. AMD comparison remains a separate qualification step.

The same executable also runs the shared effect scenes:

```powershell
node examples/kit-check/upscaling/diagnostic-native.mjs --player out/upscaling-diagnostic-native/player/playtest.exe --software --debug --effect homogeneous-fog,blended-glass --out out/upscaling-native-effects
```

Each scene draws with four samples, temporal reconstruction and FSR. WARP saves frames 8 and 24 at 480×270; hardware saves frames 8, 24 and 40 at 1920×1080. `effect-<name>-<frame>.png` shows the three techniques side by side. The assertions require the declared active technique or fallback, completed pictures after preparation, matching dimensions and no GPU errors. The workflow reads the scene list from [effects.hpp](effects.hpp) with [effect-list.mjs](effect-list.mjs) and reuses one Release player across a matrix with one scene per five-minute drawing step. Logs, individual pictures, triptychs and `diagnostic-effects.json` survive failures. Comma-separated groups share the command's deadline; split a group if it times out.

Ray-traced shadows need a real Direct3D 12 ray-tracing adapter. Check `Quality::rayShadows` with FSR at native and Quality sizes, both opaque and blended objects, and grid/sky/weather camera variants. Check moving sun and lamp shadows, cuts, resizing and switching FSR off; compare motion and contact with the ordinary shadow picture. Confirm the selected technique, render-size denoising inputs and no steady-frame allocations or program creation. Force the shared shadow-map fallback on that adapter too. WARP cannot prove the traced path.

### Windows RTX PC check (DLSS)

On a Windows PC with an NVIDIA RTX GPU and a local folder containing NVIDIA's signed Streamline and DLSS release files (`sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `nvngx_dlss.dll` and licence notices), run one command from the repository root:

```powershell
node examples/kit-check/upscaling/dlss-pc.mjs --sdk C:\path\to\nvidia-sdk
```

The command needs no npm packages to start and checks prerequisites up front, printing one line per missing item (MSVC/CMake/Ninja, `pnpm install` packages, Slang 2026.24, signed SDK DLLs and versions excluding `development`/`debug`, NVIDIA driver version, and free disk space) without changing any PC setting or accepting terms. It builds with `RAYSYNAPSE_ENABLE_STREAMLINE=ON` and runs the curated proof suite within 15 minutes after the build under the Direct3D 12 debug layer: all five modes (`native`, `quality`, `balanced`, `performance`, `ultraPerformance`), still and moving cameras, a mid-sequence cut, live resize and back, Off and back to DLSS, `reversedDepth`, a render target (`hud-feed`), HDR output off, transparency (`blended-glass`) and particles (`particles`), missing-file and wrong-file fallbacks to built-in FSR, three negative controls (wrong jitter sign, motion scale, and depth direction), a 500-frame memory-growth soak, and 1440p and 4K GPU timing passes for native, built-in FSR, and DLSS. It compares DLSS against the native reference beside built-in FSR on the same frames, writes `report.txt` (at most 60 lines), `comparison-sheet.png` (native, FSR, and DLSS side by side with a 4x crop), `times.json`, `memory.json`, `metrics.json`, and `report.json`, cleans up temporary DLL copies, prints one `PASS` or `FAIL` line with reasons, and stops by itself. Pass `--scenes all` for all 54 scenes, `--no-effects` for only the starter scene, or `--fetch-slang` to download Slang 2026.24 if absent.

For each scene and mode, `sequences.txt` and `report.json` give two image verdicts. The original native 4× comparison still decides the result. After the first run failed, we added a second reference because four samples can misjudge moving edges. After profiling, the player holds each of the last two frames still and averages 64 jittered native 4× pictures without temporal feedback. It saves the unrounded channel sums in `runs/<scene>-native/reference64-<frame>.rgba16` as little-endian 16-bit RGBA. Both comparisons require DLSS to match or beat built-in FSR on overall RMS error, the worst 1% of pixels and the change between frames. Rows where the requested techniques fell back are labelled separately.

The host serves window messages throughout rendering and shutdown. A DLSS process that stalls for two seconds while closing the Pipeline fails the check. Its completed measurements stay in `captured.json` so the remaining processes can run. Only a clean shutdown writes `run.json`. See the [Windows results](../../../docs/engineering/upscaling.md#windows-dlss) before enabling the runtime in a game.

### Windows check with the signed FSR runtime

Put AMD's signed `amd_fidelityfx_loader_dx12.dll` and `amd_fidelityfx_upscaler_dx12.dll`, the licence text as `AMD-LICENSE.txt` and an `upscale-runtime.json` lock in one folder. Then build and run the check:

```powershell
cmake -S examples/kit-check -B out/kit-signed -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_ENABLE_FSR_SIGNED=ON
cmake --build out/kit-signed --target kit-check-upscale-fallbacks
out/kit-signed/upscale-fallbacks-player/kit-check-upscale-fallbacks.exe out/signed-amd --signed-amd C:\path\to\amd-runtime --debug
```

It draws through the public pipeline with the signed runtime, hands over to the built-in FSR and returns to the signed runtime. It prints the active provider, its version, the render size and the adapter. A provider other than AMD's, an empty picture, a debug-layer message or a leaked resource fails the check. Any Direct3D 12 card can run it.

`--signed-nvidia` does the same with a folder of NVIDIA's signed files on an RTX card. Add `-DRAYSYNAPSE_ENABLE_STREAMLINE=ON` when you configure. It is a quick check that the runtime draws. The [DLSS check](#windows-rtx-pc-check-dlss) also measures quality, memory and time.

### Record the renderer's inputs

On the GPU review machine, use the same diagnostic build to capture 40 actual FSR submissions at 960×540 from 640×360. The camera turns for 20 frames and then holds still. This command records the bound colour, depth, motion, masks, exposure and constants, plus the FSR result. A separate stock four-sample run supplies the comparison picture.

```sh
node examples/kit-check/upscaling/record-renderer.mjs --player out/upscaling-diagnostic/player --out out/upscaling-1d1/renderer-recording --tier wide
unzip out/upscaling-1d1/renderer-recording/renderer-replay.zip -d out/upscaling-1d1/renderer-port
```

Use a fresh output directory for each attempt. The command has an 80-second work deadline and an 86-second hard deadline, including cleanup. `capture.json` records inputs, constants, adapter, hashes and byte counts; failures retain the partial archive and log. Repeat with `--tier narrow` only where tier1 is offered and enabled. The ordinary player has no recording code or readback.

The ZIP must be **smaller than 250,000,000 bytes**. Its expanded frame files need 778,763,360 bytes (about 743 MiB), plus the manifest: the existing replay format cannot hold these 40 frames uncompressed below 250 MB. Compression changes no replay bytes. Transfer the extracted directory to the Windows reference host and use the existing consumers unchanged:

```powershell
& $upscaleReferenceExe --mode runtime --dll-dir $env:FSR_RUNTIME_DIR --expected-version 3.1.6 --sequence renderer-turn-still --input out/upscaling-1d1/renderer-port --output out/upscaling-1d1/renderer-amd
node examples/kit-check/upscaling/compare.mjs out/upscaling-1d1/renderer-port out/upscaling-1d1/renderer-amd --sequence renderer-turn-still --out out/upscaling-1d1/renderer-compare
```

This reference is an independent stock picture, not an analytic ground truth. The comparison measures port/AMD parity and their errors against that picture; it does not qualify image quality for shipping. Actual capture time, compressed size and AMD agreement require the GPU run.

## Cost

The Windows host admits at most 512 MiB of accounted allocations and checks DXGI local usage. Every sequence has a 55-second watchdog; every GPU fence waits at most five seconds. A 295-second process watchdog also covers initialization, compilation and teardown. Logs report elapsed time, accounted peak and observed local peak. DXC runs before sequence timing, once per process, with bounded children in kill-on-close jobs. It is not a GPU timing benchmark: readbacks and fences separate all seven HLSL passes.

Replay caps explicit GPU payload at 16 MiB, Wasm at 256 MiB and exports at 1 GiB per artifact directory. Optional tracing adds one reusable readback buffer, 19 copies and one map per direct frame. Neither tracing nor readback allocation is enabled on the ordinary graph. Driver/browser-private memory is not measured by the WebGPU fixture.

Renderer recording adds one reusable 13,317,376-byte readback buffer, then streams one frame at a time into the ZIP. It is an input comparison, not a timing benchmark; readback and compression are included in its deadline.

## Limits

Each sequence folder contains `0001.rsup` recorded-v1 input, `0001.rgba16f` tight linear half RGBA output, and `0001.reference.rgb32f` tight linear RGB reference, all little-endian, top-left first. Input and exact-reference bytes must match between folders. Pass dumps use `passes/0001/manifest.json` and tight native-format planes; wide formats compare only their logical channels. Output alpha is deliberately excluded; colour-history alpha is compared.

The comparator uses `max(0,x)/(1+max(0,x))`, then sRGB, in floating 0–255 codes. Every frame must have RGB RMS ≤0.5 code, at least 99.99% of pixels within two codes in every RGB channel, and no eight-connected >2-code cluster bounding box wider or taller than eight pixels. It writes `report.json` plus `worst.png` (left, right, exact). These parity checks alone do not establish picture quality.

Quality requires AMD's signed-runtime provenance and matching recorded inputs. In every sequence, the port's absolute brightness error, linear RGB RMSE and temporal error must be ≤1.02 times AMD's corresponding error against the exact picture. Line sequences also compare absolute centroid bias, residual range and absolute drift. This is 2% of AMD's error, not two percentage points; zero AMD error requires zero port error. Without that reference, the result says **waiting for the reference**, never pass. The small fixtures do not satisfy the later 300-frame qualification protocol.

Quality metrics use the replay's eight-pixel inset and frames 8 through last (all frames for shorter sequences). Brightness uses summed linear RGB; temporal error is the RMS change of consecutive error images, including the frame before the warm window. Line centroids use the fixture's bright-line region. `qualityContract` in report version 2 records the exact definitions; separate full-frame luminance is diagnostic. Undefined AMD measurements remain waiting; an undefined port measurement against a defined AMD value fails.

Per-pass values allow one adjacent binary16/UNORM8 step or FP32 relative error ≤1e-5 (exact zero against zero). Every outlier is listed in `pass-outliers.jsonl`; any unexplained outlier exits nonzero even when the 99.99% share passes. `firstDivergence` names the first frame/stage/resource. The unused extra AMD SPD levels and cleared locks are retained and listed separately.

The replay has no absolute brightness, RMSE, range or drift gate for lines, thick or thin. Their metrics describe the output until the same sequence has an AMD result. No shader tuning is part of this test host.

## When it fails

- Missing external tools, an unsigned/wrong publisher DLL, a redirected DLL path or an absent exact provider is an error. Supply the intended local files; the host never substitutes another provider.
- Compare exits 0 only when parity and signed-AMD quality checks pass, 1 for numerical failures, 2 for invalid/missing inputs, and 3 while waiting for the reference. An identical-folder comparison without AMD can establish matching bytes, but cannot pass quality. Inspect the JSON and side-by-side picture before any tuning.
- The Windows host exits 2 on its sequence deadline and 124 on its command deadline; those watchdogs terminate without potentially blocking logging. Select one sequence per invocation if a batch reaches the command bound.
- Exercise the deliberate failure controls on the same recorded folder: `--control shift` moves its left image one pixel right with a clamped edge; `--control brighten` adds three mapped codes to its left image. Both must exit 1. Controls leave all input files intact; reported linear brightness still describes the original files.
- `node --test tools/upscaling-compare.test.mjs` runs CPU-only comparator controls, format tolerances, malformed-file checks and PNG decoding. Windows sources require an actual Windows build and GPU run before they can be called verified.
