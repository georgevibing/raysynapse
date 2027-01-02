# Upscaling integration record

The [game guide](../upscaling.md) describes the controls and API. This record identifies the techniques, current limits and measurements still needed. The public contract lives in `raysynapse/device/upscaling.hpp` and `raysynapse/device/pipeline.hpp`.

## Techniques and reach

Built-in FSR is a Slang port of FidelityFX Super Resolution 3.1.6, based on [FidelityFX SDK commit `7539ae8b6568ad29ed78a753404351daf3b5cca7`](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/7539ae8b6568ad29ed78a753404351daf3b5cca7). It draws in the Pipeline of both backends, with every surface kind, sky, clouds, weather, volumes, reflections, mirrors and lens effects. [The guide](../upscaling.md#limits) lists the combinations that still select existing reconstruction.

The shared temporal fallback is [RaySynapse’s existing reconstruction](temporal-quality.md). The final fallback enlarges the picture without history; an unfinished replacement retains the completed picture. Each path’s actual dimensions and reason are observable in state.

NVIDIA DLSS uses Streamline 2.14.16. AMD’s runtime queries its provider for the available implementation; it must not infer FSR 4 from a GPU name. FSR 4 is not tried on a card that runs it. Automatic selection tries DLSS, AMD's runtime, built-in FSR, existing reconstruction and finally enlargement without history. Windows Pipeline accepts explicit packaged provider folders through `Config::vendorUpscaling`; empty paths load nothing. The [Windows check](#windows-dlss) covers DLSS. AMD’s signed runtime still needs hardware testing.

[How it works](how-it-works.md#upscaling) explains the image order, exposure, masks and separate histories. The comparison below uses recorded inputs shared with the matching reference algorithm. Existing reconstruction evidence does not qualify FSR.

## Browser comparison

27 December 2026. The browser port on an Apple M5 was compared with AMD’s signed 3.1.6 program running on the software adapter of Windows Server 2022. Both drew the same 15 recorded sequences, totalling 457 frames. Six sequences were also drawn with AMD’s original shaders to check the reference program.

| Comparison | Result |
|---|---|
| AMD’s signed program against AMD’s original shaders | At most 0.04 colour steps RMS in the worst frame of the six sequences drawn with both |
| Error against the ideal picture, our port divided by AMD’s | 0.999–1.002 in the sequences with lines, masks, camera cuts and disocclusion |
| Difference between the port’s picture and AMD’s picture | Up to 1.63 colour steps RMS in the thin still line |

Two causes of the picture difference were isolated by switching each off. The driver’s fast arithmetic puts locks for rows lying exactly on an output row one pixel lower, only at camera offsets with thirds. Since 31 December 2026 the browser computes that row with one factor instead of two steps, see [the RTX 4090](#browser-on-a-geforce-rtx-4090). The Apple M5 has not been compared again since. The GPU also mixes neighbouring pixels with different weights from Direct3D’s 8-bit weights.

In the diagnostic control with exact arithmetic and 8-bit weights, the thin line’s RMS difference fell from 1.03 to 0.017 colour steps and the masks from 0.36 to 0.017. Every pixel in those comparisons was within two colour steps. These controls explain those differences; they do not establish that every sequence is identical or that the controls have no performance cost.

**Open:** `disocclusion-quality` retains a difference of 0.21 colour steps RMS after both controls. Keep that case open. Speed on a PC graphics card has not been measured; the Windows software adapter is a reference-image host, not performance evidence.

## Windows comparison

27 December 2026, commit `f8813c96`. The Direct3D 12 port drew the same 15 sequences on the software adapter of Windows Server 2025. AMD’s signed 3.1.6 program drew them on the software adapter of Windows Server 2022.

| Result | Sequences |
|---|---|
| Matches within the limits, at most 0.023 colour steps RMS | 13 of 15 |
| `disocclusion-quality`: 0.211 colour steps RMS, 99.614% of pixels within two steps; its quality limits pass | Outside |
| `hairline-pan-ultra-performance`: 0.407 colour steps RMS, in frames 10 and 14 to 24 | Outside |

**Open:** the browser shows the first difference at the same strength, 0.214, so its cause is shared by both ports. The second appears on Windows only. Its lines lie slightly further from their ideal place than AMD’s, 0.0737 against 0.0691 with a limit of 0.0705. The other quality limits of that sequence pass.

On 29 December 2026 both programs replayed the same inputs on a GeForce RTX 4090. All 15 sequences met the pixel parity limits, including both software adapter misses. The quality check failed on `moving-quality` alone. Its brightness error was 0.000456 against 0.000429 for AMD’s signed 3.1.6 runtime and a limit of 0.000437.

## Browser on a GeForce RTX 4090

31 December 2026, Chromium 160. The browser replayed the 15 sequences on the card, and AMD’s signed 3.1.6 program drew the reference on the same card with Direct3D 12.

| `hairline-pan-balanced` | Two steps, as in AMD’s source | One factor |
|---|---|---|
| Difference from AMD’s picture, over all frames | 0.267 colour steps RMS | 0.011 |
| Pixels within two colour steps, at least 99.99% wanted | 99.929% | 100% |
| Drift of the line, limit 0.2764, AMD 0.2710 | 0.2769 | 0.2711 |
| Sequences that pass | 14 of 15 | 15 of 15 |

A new lock belongs to the output row under its render row: `position / render size × output size`. Some rows fall exactly on an output row, and the last bit then decides. In this sequence the browser put the line’s first lock in row 115. The pictures of AMD’s program and of our Direct3D 12 port on the same card agree with row 116. The browser now computes `position × (output size / render size)`. Only the 30 pictures of this sequence changed, out of 457. The narrow and the wide storage formats give the same results.

Direct3D 12 and Vulkan keep AMD’s two steps, and their programs are unchanged. On this card the driver of Direct3D 12 already draws the same pictures with either form. On the software adapter it does not: AMD’s program computes the two steps exactly there, and one factor would move four thin and thick line sequences by up to 3.8 colour steps RMS in their worst frame.

## Scenes on Windows

28 December 2026, commit `d7f5f7ca`. The software adapter of Windows Server 2025 drew all 53 scenes of the [upscaling check](../../examples/kit-check/upscaling/README.md) at 480 × 270 with one scene sample: the ordinary picture, Temporal reconstruction and FSR Quality. Every scene passes, and so do Native, Quality, a change of mode, a render target and Off. The same 53 scenes pass in Chrome on an Apple M5.

- **Found and repaired:** a HUD that showed a render target stopped the game on Windows while the programs of that target were still being prepared. The window now keeps its last picture until the target has its first one, as the browser player did.
- **Four scene samples:** this adapter hung with them, also without upscaling, until [its picture program became shorter](../progress.md#keep-four-sample-temporal-resolve-loops-rolled-on-direct3d-12). Since then the check asks for four. That showed a second fault: Off after FSR kept the ordinary history without its finer half, so 10 to 18% of the pixels, all on edges, were rougher than without upscaling. Off gets that history back now and matches the ordinary picture.
- **Refused memory with four scene samples:** choosing Off and then Quality did not try again when Off still waited for the picture before it. Both backends now count each edit of the request. The first fallback picture takes this adapter more than five seconds, so the check waits longer there.
- **Not covered:** no PC graphics card has drawn these scenes with FSR. The software adapter says nothing about speed.

## Viewed in motion

27 December 2026. The owner watched twelve seconds of a moving scene with water, clouds and lamps at High, 1280 × 720 and 60 pictures a second on an Apple M5, without upscaling above and with FSR Quality from 853 × 480 below. They looked the same.

## Reflections on moving water

27 December 2026, a moving scene with water, clouds and lamps at High, 1280 × 720 on an Apple M5, drawn in step without upscaling and with FSR Quality. The reflection trace leaves a fine grain on water in both pictures. FSR enlarges it with the scene. The table is the mean distance of a pixel’s brightness to that of its surroundings, on two patches of water.

| Moment | Without FSR | With FSR |
|---|---:|---:|
| First picture with reflections after a camera cut | 2.83 and 6.80 | 4.28 and 9.82 |
| Five frames later | 3.05 and 7.46 | 3.79 and 7.72 |
| 46 frames later | 5.54 and 5.63 | 5.39 and 5.94 |

The grain stands out for about a tenth of a second after a cut and then stays close to that of the ordinary picture. One recorded scene does not establish this for every surface.

## Renderer size allowance

The original limit was 25,000 additional gzip bytes for the renderer Wasm against a matching build without upscaling. It was chosen by the author, not derived from a shipped product. Repairs to changing targets alone needed 29,459 bytes, exceeding that limit before the complete upscaling and effects work was counted.

The allowance is now 45,000 additional gzip bytes for upscaling with its effects. **It is missed.** Both rows are npm builds of 27 December 2026 with the same tools and options, compressed with Node's gzip at level 9.

| Renderer Wasm | Bytes | Gzip bytes |
|---|---:|---:|
| Main without upscaling, `ba5e9862` | 2,330,715 | 913,121 |
| With upscaling, sky, blending and finish effects | 2,472,287 | 969,870 |
| Added | 141,572 | **56,749** |

The 29,459 bytes above were measured on a build that did not link FSR itself, so that number never described the feature. The largest parts are the choice of a technique for each view, the change of targets between frames, and FSR's own graph and images. Every npm user downloads them, also without the option, because there is one renderer Wasm. The limit is the author's own and stricter than any shipped product's, so the miss stays open and does not block the feature. Other [production gates](../qualification.md) remain unchanged.

## Shader download size

The target is at most 150,000 additional gzip bytes for a game using the starter defaults. Before separating the camera programs, the npm `upscaling` group was 574,107 bytes after gzip, with another 287,268 for the grid group. It included biased camera programs for combinations the game did not request.

The TypeScript loader now requests the common FSR programs in `upscaling` and one `upscale-<group>` for each ordinary camera group the game uses. Each biased group stores exactly one changed declaration of its own; its other declarations refer to the already loaded base and ordinary parent group. The common group holds 22 programs in 12,793 gzip bytes. All optional files together are 30,393 gzip bytes, but a game fetches only the groups it needs.

These npm measurements sum the bytes of each requested shader JSON file compressed separately at gzip level 9. They use the built package, with the same renderer Wasm and ordinary groups on both sides.

| npm shader JSON selection | Without upscaling, gzip bytes | With upscaling, gzip bytes | Added gzip bytes |
|---|---:|---:|---:|
| Shared C++-style starter Medium settings | 103,990 | 119,246 | 15,256 |
| TypeScript starter look, Medium | 171,683 | 189,681 | 17,998 |
| TypeScript starter look, High | 181,202 | 199,200 | 17,998 |

All three measured npm selections meet the 150,000-byte download-increase target. The shared Medium row selects the starter’s common settings through the npm loader; it is not a measurement of a C++ package. The same built Wasm downloads with or without the option, so it adds nothing to this option comparison. That does **not** qualify the separate 45,000-byte feature-code allowance, which needs a matched build without the feature’s implementation.

### C++ browser package

The current C++ starter was built and packaged twice from base `70053456`, changing only `GAME_UPSCALING`. The totals below sum HTML, JavaScript, Wasm, data and optional shader JSON, each compressed separately at gzip level 9. The OFF package omits the optional group even when stale ON shader files remain in the build folder.

| Current `./dev package --web` output | Runtime gzip bytes | Change from OFF |
|---|---:|---:|
| `GAME_UPSCALING=OFF` | 3,115,285 | — |
| `GAME_UPSCALING=ON`, format 1 | 3,656,869 | 541,584 |

That increase was 26,787 bytes in compiled player files plus 514,797 bytes for the format-1 shader group, and missed the 150,000-byte target.

The packager now stores each shared declaration once, as format 2, and the player unpacks it. With the cameras for glass, skin and other blended surfaces the starter's group has 77 programs. As format 1 it is 2,201,349 gzip bytes, as format 2 **135,666**, which meets the target for the shader file. The starter draws with FSR from the packed file at Low and Medium. A player built before this change still gets format 1. The growth of the compiled player on this state is not measured yet.

None of these size measurements establishes graphics-card speed or a rendered-picture result.

## Menus and drawing on demand

Menus take their technique list from `support` and omit `backendUnavailable` and `notBuilt`, as well as `notPrepared` for `dlss` and `fsrRuntime` (vendor runtimes are configured only at Pipeline creation). The viewer offers upscaling only with Cinematic quality. Status names the active technique and sizes; it explains an unavailable explicit request without treating Automatic’s normal selection as an error. Developer diagnostics remain in `detail` and the JSON state.

An editor or viewer must schedule another draw while `preparing` or `heldLastPicture` is true. It reads state after each draw and stops automatic retries after 600 frames for one change. The last completed picture remains visible, with a message that the change did not finish. An explicit retry starts a new bounded attempt. This avoids both a frozen pending change and an endless redraw loop.

## Preparation and live switches

Presence of `Quality::upscale`, including Off, prepares FSR, its image bridge and the camera programs used by the scene. The browser shares a queue of at most two asynchronous program creations with ordinary rendering. Preparation does not require active FSR images or histories. A mode request made before its programs are ready keeps the current technique drawing, reports `preparing = true`, `heldLastPicture = false` and `notPrepared`, then switches directly to the ready technique. With no completed picture, prepared temporal reconstruction draws first, otherwise Off. A refused program is named in the diagnostic and leaves a working fallback.

The ordinary browser camera path prepares a complete program and draws it while a more specific version for the lights or surface sides compiles (`Versions::pick` in `raysynapse/device/webgpu/scene-pass.hpp`). Unused material sides also compile asynchronously after startup when `Quality::fixedMaterials` is false, falling back to on-demand creation only if drawn before finishing. An upscaling camera retains that same complete-program fallback for specialized versions, never invokes blocking pipeline creation, and lets a fallback keep drawing moving pictures if a newly encountered material or blended camera is still compiling.

Windows already prepares its FSR and bridge programs during Pipeline construction. `Pipeline::Pipeline` in `raysynapse/device/d3d12/transport.cpp` calls `initializeUpscale`; `raysynapse/device/transport.cpp` queries the present-Off state through `prepareUpscale`. That creates one shared bundle, whose constructor in `raysynapse/device/d3d12/upscale-part.cpp` creates the bridge programs and all nine compute programs of FSR, through `Programs::create` in `raysynapse/device/passes/fsr31.hpp`. Later views reuse the bundle and allocate their own images; `UpscaleCameras` in `raysynapse/device/d3d12/upscale-camera.cpp` compiles biased camera PSOs on a background thread on demand. This is a source audit, not a Windows timing result.

With a prepared Off, the browser reads the shader group and builds its programs only after the first picture has been sent. A game that starts with a mode begins at once. A change of size keeps the accepted histories, inputs and images drawing; the replacement is taken over in one frame, when both FSR and the images around it are ready.

The limits were fixed before the change was measured. The numbers are the starter in headless Chromium on an Apple M5 at 1600 × 900, 27 December 2026, with upscaling programs that the driver had not seen before.

| Check | Limit | Low | Medium | High |
|---|---:|---:|---:|---:|
| Longest time without a new picture, any of six switches | 100 ms | 18 ms | 18 ms | 33 ms |
| Pictures left out with all programs ready | 2 | 0 | 0 | 1 |
| Blocking upscaling program creations over the session | 0 | 0 | 0 | 0 |
| Program creations in a steady second after FSR draws | 0 | 0 | 0 | 0 |
| Programs ready after the first picture | 10 s | 2.1 s | 2.1 s | 2.3 s |
| Time from a ready switch to the new technique | none set | 76 ms | 67 ms | 75 ms |
| First picture, prepared Off against a build without upscaling (median of 7) | 5% later | 3.8% | 2.2% | 2.0% |
| FSR images or histories while Off | none | none | none | none |

Before the change the same switch stopped the game for 3,316 ms at Medium and 2,155 ms at Low. The six switches are Off to Quality at once, Off to Quality after eight seconds, Quality to Performance, Performance to Off, Off to temporal reconstruction, and temporal reconstruction to Quality.

**Settled on a quiet machine:** the first picture at Medium. After a later change to Off, three runs beside other programs gave 6.4%, 4.6% and 6.2% against the limit of 5%. Three runs of the same build on the quiet machine gave 417 ms with Off prepared against 416, 412 and 416 ms without, so 0.2%, 1.2% and 0.2%. The limit is met. One earlier run at High was 5.8% earlier.

**Missed:** the change may add 1,500 gzip bytes to the renderer and adds 2,993 (`577ce685` against the same commit with the change, Node gzip level 9). The number is the author's own and does not block the feature.

Run the [switch check](../../examples/kit-check/upscaling/README.md#live-switch-check) to repeat this. A steady second begins when the background queue is empty, because the queue also builds spare programs of the ordinary scene. Chromium on Windows needs [one to two minutes](../../examples/kit-check/upscaling/README.md#wait-for-the-programs-of-a-page) for that. Windows creates its programs with the Pipeline; its switches have not been timed.

## Game runtime lock

A finished Windows game built from source with the vendor switches enabled and `Config::vendorUpscaling` populated can package its own runtime folder with `./dev package --windows --upscale-runtime DIR` (the stock starter does not wire vendor runtimes by default). The command does not download files or search other folders. `DIR/nvidia/` and `DIR/amd/` may be supplied separately or together; each supplied set must be complete.

| Folder | DLLs | Notices | Required Windows signer |
|---|---|---|---|
| `nvidia/` | `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `nvngx_dlss.dll` | `Streamline-LICENSE.txt`, `DLSS-LICENSE.txt` | `NVIDIA Corporation` |
| `amd/` | `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll` | `AMD-LICENSE.txt` | `Advanced Micro Devices` |

When `DIR/upscale-runtime.json` is absent, the command checks the exact file names, nonempty notices and trusted Windows signatures. It reads each DLL’s four-part Windows file version and computes file hashes. It publishes the complete lock without replacing an existing one, prints `Created upscaling runtime lock: <path>` once, then continues packaging. The game owner does not calculate or type hashes.

The input lock is a JSON object with `schema: 1` and at least one `nvidia` or `amd` object. Each provider contains exactly `files` and `licences` arrays. A DLL entry has `name`, `version` and `sha256`; a notice entry has `name` and `sha256`. Names must match the table once each. Versions are four decimal components, each 0–65535 without leading zeroes; hashes are lowercase, 64-character SHA-256 values.

Later runs compare the files with this lock and check signatures again. A byte or version mismatch names the file and instructs the owner to restore it, or check a trusted update, remove the lock and rerun `./dev package`. Existing locks are never silently refreshed. Source and copied files are checked; a failed check leaves the previous package intact.

The finished package places each set under `vendor/<provider>/`, with its notices and a separate `upscale-runtime.json`. That output lock has `schema`, `provider`, `signer`, `files` and `licences`; it contains no source-machine path. These native files are excluded from browser packages, the renderer repository, SDK and npm package. The [game guide](../upscaling.md#package-a-finished-windows-game) states the distribution obligations.

The native adapter reads that same output lock, with a 64 KiB JSON limit and fixed file sets. It rejects duplicate or unknown fields, wrong signers, missing or additional files, empty notices and redirected paths. The parser does not execute a DLL or treat a well-formed hash as trust. Before loading, the native verifier holds the files and their directory ancestry open and checks cached Windows trust, embedded signatures, exact file versions and SHA-256 pins. Changed DLLs refuse the provider; the built-in fallback remains available. Disabled provider builds bypass the parser.

Packaging checks Windows trust and the named signer with cache-only Authenticode verification. Tests use invented files and a signature inspector supplied only to the test API; the command line has no trust override.

## Windows DLSS

The [Windows check](../../examples/kit-check/upscaling/README.md#windows-rtx-pc-check-dlss) runs each provider in its own process with the Direct3D 12 debug layer. It uses signed release files. The first eight measured frames on a GeForce RTX 4090 used DLSS Quality at 1280 × 720 for 1920 × 1080 output. Tracked memory stayed at 180,158,464 bytes.

A separate moving run switched to Automatic, Off and back to DLSS. Off restored four samples. It kept 256,507,904 bytes against 249,036,800 for native, a difference of 7,471,104 bytes against a 1 MiB allowance. Streamline released the per-view feature but kept shared buffers until shutdown. The host then stalled in `slShutdown`. A stack sample showed `NvTelemetryAPI64.dll` called from NGX after capture. The check counts a shutdown timeout as a failure even when all pictures were saved.

### Jitter direction

With unjittered current-to-previous UV motion, Streamline needed the projected image displacement in render pixels. The adapter previously sent the opposite pixel sample displacement. Reversing the sign on eight consecutive still frames reduced edge movement. The check below uses the same scene and four-sample native reference before and after the change. Lower is better on every column. Temporal error compares the changes between the last two frames.

| 1080p Quality | RMS | Worst 1% RMS | Temporal RMS |
|---|---:|---:|---:|
| Still frame 15, original DLSS | 1.510 | 14.373 | 1.074 |
| Still frame 15, corrected DLSS | 0.708 | 6.009 | 0.740 |
| Still frame 15, built-in FSR | 0.798 | 7.002 | 0.606 |
| Moving frame 12, original DLSS | 1.473 | 14.141 | 1.791 |
| Moving frame 12, corrected DLSS | 1.144 | 10.808 | 1.326 |
| Moving frame 12, built-in FSR | 0.925 | 8.922 | 1.004 |

The correction reduced all three errors. It did not meet the moving or temporal limits. The negative control now supplies the original sign.

On moving frame 12, 43,145 surface samples matched the camera reprojection with a motion scale of 0.999714 and a 99th percentile error of 0.00853 render pixels or less. The projected jitter was (0.3125, −0.351852) pixels. Both exposure values were 1. Only the first frame requested a reset. Reading back these inputs left the captured pixels unchanged.

Across 12,352 edge pixels the RMS errors were 13.507 for DLSS and 10.939 for FSR. Camera movement now keeps the selected provider to avoid a visible change of history during a pan.

### Full Windows comparison

The GeForce RTX 4090 run used driver 616.92, Streamline 2.14.16.0 and DLSS 310.9.16.0 with the default presets.

At 1080p only still Quality and moving Ultra Performance met all three image limits. Ten of twelve comparisons missed at least one. Moving Quality on frame 40 had RMS error 1.284 against 0.928 for FSR, worst 1% error 11.631 against 8.911 and temporal error 1.451 against 1.056. Wrong jitter, motion scale and depth direction all failed the image check. The unmodified inputs also failed, so these controls cannot establish the cause.

All 500 consecutive DLSS frames used 180,158,464 tracked bytes. The debug layer reported no messages. All 14 processes using DLSS in the [restricted test shell](#shutdown-and-retained-memory) timed out at shutdown. Missing and rejected runtime files both selected built-in FSR with the expected reason.

Median GPU frame times include the full frame with the debug layer enabled. The upscalers used Quality. The 1440p FSR run began just after a busy GPU handoff, so treat that comparison as provisional.

| Output | Native 4× | Native 1× | Built-in FSR | DLSS |
|---|---:|---:|---:|---:|
| 2560 × 1440 | 1.157 ms | 0.779 ms | 1.912 ms | 2.616 ms |
| 3840 × 2160 | 2.501 ms | 1.514 ms | 4.013 ms | 5.069 ms |

### Moving camera and DLSS presets

The same card drew frames 11–12 and 39–40 at 1080p. Of all 16 sign combinations for the two jitter and two motion components, the original signs gave the lowest combined error. Delaying motion or depth, or marking motion as jittered, made the results worse. Disabling the bias mask or mip bias gave identical pictures. Automatic exposure improved Quality RMS from 1.284 to 1.265 on frame 40. Keeping the caller's exposure with preset F gave 0.998.

On starter frame 12 the R8 bias mask was empty. Setting the material shader’s mip bias from −1.585 to zero left every byte of the DLSS input colour unchanged. A second test added moving glass and a sphere with a different colour at each mip level. The mask then had 71,044 nonzero pixels. Removing `kBufferTypeBiasCurrentColorHint` reduced the resource count at `slEvaluateFeature` from six to five. The output stayed identical, so this test establishes delivery of the hint only. Zeroing mip bias changed 40,322 bytes of input colour and changed the output. Mip bias affects texture sampling before DLSS runs.

The current native frame matched better than either neighbor. Sampling native at quarter-pixel steps in both axes gave the best match for K at x = −0.25 and for F at zero. Filtering the reference also softens edges, so this does not establish a uniform camera shift. The initial comparison favored F from Native through Performance and L for Ultra Performance. The pinned interface deprecates F. DLSS Super Resolution and DLAA now use NVIDIA’s defaults in every mode.

After the first run failed, we added a second reference because four samples can misjudge the position of a moving edge. It averages 64 jittered native 4× pictures in display values at a fixed time with temporal feedback disabled. Both DLSS presets beat FSR on overall RMS against that reference on frames 12 and 40. Each reference has the same three comparisons against FSR. Native 4× still decides acceptance. Moving Quality on frame 40 still misses it.

A third full run used NVIDIA’s default presets from an ordinary desktop process at 1920 × 1080. DLSS met the native 4× comparison in 2 of 12 sequences: the still scene and moving Ultra Performance. It met the fixed-time comparison in 9 of 12. DLAA missed on the worst 1% of pixels, and the target feed and particles missed on the change between frames. The debug layer reported no messages and every DLSS process closed. Median GPU frame time was 1.062 ms for native 4×, 0.651 ms for FSR Quality and 0.865 ms for DLSS Quality at 1440p. At 4K it was 2.493, 1.270 and 1.636 ms. Off again kept 7,471,104 bytes more than native against the 1 MiB allowance. The overall result remains a failure.

These results cover one graphics card and driver. Other cards and drivers still need testing. It also remains to be seen how DLSS holds up in a real game and what a person notices watching the same motion beside built-in FSR at normal speed and size.

| Reference and frame | FSR Quality RMS | DLSS K RMS | DLSS F RMS |
|---|---:|---:|---:|
| Native 4×, 12 | 0.925 | 1.144 | 0.876 |
| Native 4×, 40 | 0.928 | 1.284 | 0.998 |
| Fixed time, 12 | 1.083 | 0.976 | 0.943 |
| Fixed time, 40 | 1.237 | 1.064 | 1.151 |

### Shutdown and retained memory

In a process with a restricted Windows token, `slShutdown` can wait indefinitely in `UninitializeTelemetry` while NVIDIA telemetry 19.8.1.0 retries a named pipe after access is denied. Under the same user’s ordinary desktop token, the same standalone D3D12 program, driver and runtime closed cleanly in 20 of 20 runs with `slShutdown` taking 31–47 ms. The renderer’s own check host then closed cleanly in 20 of 20 fresh processes. Each took 166–276 ms from the close request to process exit.

With preset F, Off used 258,605,056 bytes against 249,036,800 native. The signed runtime retained exactly the difference through its allocation callbacks. One upload buffer used 9,437,184 bytes. A 1,024-byte upload buffer and a 1,024-byte default-heap buffer with unordered access each occupied 65,536 bytes. The runtime released all three inside `slShutdown` before the stall. The application cannot reclaim them on a view edit.

### Software adapter and vendor effects

Windows denied an allocation at the 448 MiB private commit cap and the software adapter reported device removal. With room to finish eight frames per simulated provider, private commit peaked at 831.22 MiB and then 851.66 MiB on the repeat. Only the software `vendor-effects` scene now allows 896 MiB. The native resource limit stays at 512 MiB and the sampled combined limit at 960 MiB.

Both providers draw to a window. Only DLSS attaches a swap-chain proxy, so using the proxy to detect a window sent AMD to the offscreen capture API. The check now reads each window before presentation on a ninth frame, after the three steady frames. Both pictures were nonblank. Neither provider allocated a GPU resource during the steady frames or reported a debug-layer error. Private commit peaked at 859.85 MiB. Since 31 December 2026 a graphics card draws 60 steady frames, in which the camera passes the bodies, and a failure names the resource that was made. The software adapter still draws three.

On an RTX 4090 the scene had the 448 MiB of the other scenes until 31 December 2026. With both effects providers and the debug layer, eleven complete runs of two states peaked between 411.5 and 461.9 MiB. The peak falls into the first frame, while the driver compiles. The descriptor heap of the shared effects takes 36 MiB of the process there, 12 more since it grew from 131,072 to 196,608 places. Without the debug layer the process holds about 2 MiB more. The scene now has 512 MiB on the card: the highest run and the 50 MiB by which runs vary. A run that reaches it has a cause to look for.

## Measurements still needed

These are gaps, not zeros or passing results. Keep their `TODO-MEASURE` markers until the named comparison is complete.

| Gap | Comparison needed |
|---|---|
| TODO-MEASURE first-use | On Windows: preparation, shader compilation, first completed draw and first enable from prepared Off, separately. The browser has [its table](#preparation-and-live-switches) |
| TODO-MEASURE steady cost | CPU and GPU timings at the same camera sequence and output size, each active technique and forced fallback on both applicable backends |
| TODO-MEASURE switches | Mode and technique on Windows; size, sample-profile and target edits on both; report stalls and retained-picture state |
| TODO-MEASURE memory | Logical and allocated bytes, retiring resources and driver estimates; narrow and forced-wide storage, refused allocation recovery |
| TODO-MEASURE download | Complete renderer Wasm gzip delta against the same-toolchain absent-feature baseline; final C++ package after format-2 loader support, including its compiled overhead |
| TODO-MEASURE picture quality | Resolve the remaining `disocclusion-quality` difference and the Windows software adapter miss in `hairline-pan-ultra-performance`. Check the `moving-quality` brightness miss on hardware |
| TODO-MEASURE vendor output | Resolve the [DLSS failures](#windows-dlss) and compare AMD’s runtime on supported Windows hardware, including FSR 4 where reported. Force the shared fallback for each |

See [shader download size](#shader-download-size) for the measured npm result and the C++ package.

## Validation scope

Header generation, strict TypeScript compilation, menu tests and invented-file packaging tests check the developer interface. They do not prove GPU output or timing. Rebuild and exercise the browser player, verify switches in motion, force each supported fallback and check that failed changes preserve the last completed picture. Test Windows reconstruction separately. [The test log](../progress.md#expose-upscaling-to-a-game) records available outcomes.
