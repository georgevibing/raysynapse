# Test log

[Roadmap](roadmap.md) · [Acceptance tests](qualification.md)

## Inspect a shading normal

**19 December 2026 · P1.5 · Experimental.** [Mode 6](controls.md#check-a-shading-normal) on the raster pipeline, based on `4586616`. The source viewer and metrics checks request a single frame, keep the current MSAA setting and invalidate history on both transitions. Modes 0–5 keep their meanings.

- **Design.** [PBRT](https://pbr-book.org/4ed/Geometry_and_Transformations/Applying_Transformations) describes why transforming a normal differs from transforming a vector. [Three.js r180](https://github.com/mrdoob/three.js/blob/r180/src/renderers/shaders/ShaderLib/meshnormal.glsl.js#L70-L78) encodes the shaded normal. Use the existing world-space surface result for a camera-independent [world normal view](https://dev.epicgames.com/documentation/en-us/unreal-engine/viewport-modes-in-unreal-engine#worldnormal). A light-space buffer misses camera visibility and a separate mesh pass can disagree on coverage. Resolve the actual samples over black, respecting [partial coverage](https://pbr-book.org/4ed/Sampling_and_Reconstruction/Sampling_Theory). The raw branch reuses the HDR target and skips lighting. The active draw still incurs geometry, texture, shadow and submission costs.
- **Checks before hardware.** Slang 2026.24 compiled basic and physical transport and resolve for WGSL and DXIL, including the four-sample resolve. MSVC syntax checked device tests, transport, viewer main and optics tests. The browser and metrics tests cover 5 → 6 → 0, no jitter, no history feedback and rejection of blank or wrong-axis proof frames.
- **Player checks.** Engine tree `bd7ea206`, metrics tree `828f9197`, control `07f6782`. The [OPEN control](viewer-review.md#verify-the-normal-inspector) read (127,127,255) at +Z on RTX 4090 D3D12 and Chromium WebGPU. Sixty centre checks across 1× and 4×, front/back/front, cutout below and above threshold, half opacity, opaque and tilted faces stayed within one code. The tiny 1× browser timing failed on a zero timestamp. Retain the untimed image check and measure the hall. At yaw 11°, pitch 5° and zoom 1.25, switching the browser inspector on, changing azimuth 30° → 210°, exposure 0 → +2 and temperature 0 → +0.5 left the central crop identical. Restoring settings and cycling to 0 recovered colour.
- **Motion and failure.** Compare poses 0, 4, 9, 13, 16, 19, 23, 26, 29 of a 30-tick out-and-back sweep at 4×. The [Meridian plate](progress.md#match-blender-normal-direction) gave identical results with authored and generated tangents in all three modes per API. Against the previous engine, the same plate, rangefinder and initial panel matched in all 54 default pairs and 27 browser Studio pairs. D3D12 Studio matched 25/27. On the rangefinder at tick 19, (896,447) green shifted 53 → 54. At 23, (1025,560) red shifted 35 → 34. Substituting prior scene, resolve and all DXIL separately retained both differences. A control rerun also varied at 23. No visible difference found in independent review. Exact Studio parity remains open.
- **Frame cost.** [Night Line orbit](viewer-review.md#verify-the-normal-inspector), 1672 × 941, 4×, 60 warmup + 360 measured frames per trial, three trials in alternating mode order per build. Default GPU p95 ranged from 4.89–4.96 ms on D3D12 and 5.77–5.83 ms on WebGPU, compared with 4.91–4.94 and 5.77–5.90 ms on the control. Studio measured 5.09–5.11 and 6.03 ms. Mode 6 measured 0.94 and 1.90–2.03 ms. Across all candidate trials, GPU p99 stayed below 6.23 ms and CPU p95 below 0.65 ms. Reported payload stayed at 425,189,376 and 358,866,924 bytes. Builds ran in separate batches. These are isolated pass costs. Presentation, animated deformation, independent game reuse and the [production gates](qualification.md) remain open.
- **Artifacts.** Local review `c37-integrated/out` includes `live-02`, `mask1`, `mask4`, `sweep.json`, `sweep-*`, `prior-*`, `live-read.log` and `timing-{hall,prior}/trials.json`.

## Keep a static sign readable

**19 December 2026 · P2.5 · Experimental.** [Convert a pixel sign](import-report.md#keep-the-lettering-on-a-glowing-sign). Source baseline `f6c025d`. A textured 2 × 2 quad with white, black, grey and red cells packs as one uniform white emitter. Strict preview reports `material.emissive_texture` and exits 2. The offline CLI now warns once before writing. Its fallback bytes match the existing compiler. Filtered import still rejects the map.

- **Decision.** [glTF emission](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/Specification.adoc#emissive-parameter) and [Three.js r180](https://github.com/mrdoob/three.js/blob/r180/src/renderers/shaders/ShaderChunk/emissivemap_fragment.glsl.js#L3-L13) multiply decoded RGB into emission. Base colour would respond to the light. The three existing map slots already carry surface data. For small hard edges use linear emission per colour, with [strength](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_emissive_strength) applied once. Accept extra triangles and draw calls only for an explicitly converted prop. General filtered maps need a sampler, pack and runtime design.
- **Pack checks.** With dependencies installed, run `node --test examples/model-viewer/panel-runs.test.mjs examples/model-viewer/pack-glb.test.mjs` and `node engine/assets/gltf-tests.mjs out/offline`. Both converted files pass strict preflight. The [round trip](../examples/model-viewer/light-panel.integration.mjs) samples one interior point per source cell from decoded triangles and inverts the transfer. Each pack covered all 469 points once and recovered every RGB byte at strength 4. OPEN uses three materials, 296 triangles versus 930 for individual cells, 259 offline vertices and 395 browser vertices. The optional generator writes 13,732 bytes.
- **Visible failure and repair.** The first 138-triangle version passed the cell test but had 162 unpaired interior edges. At 1× the [normal inspector](#inspect-a-shading-normal) exposed three holes in the browser. At 4× each of the nine poses on each player had 2–22 isolated pixels with blue below 255 surrounded by four full-blue neighbours. Split the long edges at adjacent corners before triangulating. The pack test now requires all interior edges paired. The same 18 captures have zero isolated gaps. An independent reviewer checked the lettering and both players at ticks 0, 23 and 26. Compare `live-01` with `live-02` and `sweep-open` with `sweep-open-v2` under the same review. No filtered emissive maps, distance guarantee or general texture performance claim.

## Two playable games

**19 December 2026 · P1.3–P1.5, P2.2, P2.3, P2.5, P3.3 and P3.5 · Experimental.** Start [Night Shift](night-shift.md#turn-on-the-station-lights) with `./dev.cmd game -- --pipeline` or [Tidal Relay](../examples/orbit/README.md) with `./dev.cmd orbit`. On the web open [the station](https://georgevibing.github.io/raysynapse/night-shift/?pipeline) or [the reef](https://georgevibing.github.io/raysynapse/tidal-relay/). These are independent examples built against the same public headers. Base `f6c025d`, engine tree `8cf5fd70fcf8cb651b5a37d04acf112540a7a5c9`. The [previous camera checks](#zoom-and-change-resolution-in-play) and [departing train](#follow-the-departing-train) remain useful controls.

### Light, cameras and surfaces

- **P1.3 and P1.4.** A monitor, player view and optional counter camera share the hall. Each [render target](display.md) tracks its own history. Sun shadows, the moving signal lamp, 15 local sources, an optional 16th flashlight, haze, temporal AA and native-size UI run together. The main and side cameras use temporal sampling. The monitor uses a single sample. Local lights do not cast shadows in this mode. Keep forward Device as the default station fallback while the production checks are open.
- **P2.3 and P2.5.** The [clerk clips](../examples/game/author/kimodo/README.md) stay unchanged. Four [new swatches](../examples/game/surfaces.md) replace seven albedo maps and save 7 MiB of decoded texture data. Compare `-DGAME_SURFACES=OFF` separately. The [room bake](local-probes.md) adds eight diffuse samples and one parallax-corrected reflection volume. Furniture and moving trains can still reflect incorrectly. The first blind review preferred a brighter counter but found the uniform muddy. A cool fill from the ticket grille improved separation. In the next shuffled stills one reviewer picked the revised lighting for all four views, most strongly for the face, gloves and blue jacket. The badge ran pale, thin tile edges remained bright and a small train alignment difference made that comparison weak. These are preferences for the complete treatment. In a separate blinded comparison of only `--no-probes` against the final bake on D3D12, the reviewer preferred the bake at smoke counts 1, 225 and 355. The split at 55 read more clearly without it. Keep the switch. The two screenshots in the [player guide](../examples/game/README.md) match the final baked frames at 55 and 225 by SHA-256.
- **P1.5 and P2.2.** Try `--lines` over the counter. [Triangle sorting](draw-tools.md) is optional for overlapping transparent meshes. Tests use ray intersections and reject excess pair work. Split only interacting surfaces. No cost or correctness claim for arbitrary glass, cycles or GPU-only vertex motion. [Focus and motion blur](game-optics.md) are disabled by default. Compare with `--pipeline --lens` and keep the [offline reference](lens-reference.md) for occlusion and shutter tests.
- **Limits found in review.** Forward Device's pixel ceiling alone allowed a 4K request at 2× to exceed Pipeline's 768 MiB. The game now reserves 48 MiB for padding and clamps both halves proportionally. [Regression](../examples/game/play-tests.cpp) covers 4K at 1.5× and 2×, split and full. A nondefault adapter request must still match the actual adapter.

### Frame cost and delivery

[Repeat the route](../examples/game/measure/README.md) at 1920 × 1080, render scale 1, one scene sample, 192 warmup ticks and 720 measured ticks. Run `--mode check` first. Compare three alternating pairs in `--mode time --runs 3`, then `--mode probe --renderer pipeline --runs 3` separately. Reject an unexpected API, fallback or wrong view before comparing times. Each pass allocation covers all cameras. Target 60 Hz with CPU p95 ≤4 ms and GPU p95 ≤16.67 ms. The host clock includes synchronous waits. Native probe times serialize targets. Browser pass times exclude copies and composition.

RTX 4090, driver 616.92, Windows High performance power plan, Release with MSVC and Emscripten 7.0.5, Chromium 160.0.8195.19. Reports in `out/game-measure/ship-{check,time,probe}`. The two players both showed the monitor, side camera and moving clerk at warm tick 251. WebGPU recorded three sets of light, scene and resolve passes and one HUD. Each of the following ranges covers three runs. All times are milliseconds.

| Run | First submit | CPU p95 | CPU p99 | Wall p95 | Worst wall |
|---|---:|---:|---:|---:|---:|
| D3D12 forward | 438–443 | 3.11–3.35 | 3.55–3.91 | 3.11–3.35 | 8.09 |
| D3D12 Pipeline | 470–484 | 3.26–3.31 | 4.83–5.25 | 3.26–3.31 | 16.96 |
| WebGPU forward | 746–759 | 1.60–2.00 | 2.00–2.30 | 7.40 | 8.40 |
| WebGPU Pipeline | 780–849 | 1.80–1.90 | 2.10–2.20 | 7.40 | 8.20 |

| Pipeline GPU | Setup p95 | Light p95 | Scene p95 | Resolve p95 | Total mean | Total p95 | Total p99 | Worst |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Budget | 1.17 | 3.00 | 9.00 | 3.50 | — | 16.67 | <20 | — |
| D3D12 | ≤0.01 | 0.26–0.28 | 1.92–1.93 | 0.10–0.11 | 1.41–1.42 | 2.38 | 2.40 | 2.70 |
| WebGPU | 0.00 | 0.32–0.33 | 2.05–2.06 | 0.19–0.20 | 1.64–1.65 | 2.52 | 2.54 | 2.76 |

Each trial met its percentile targets. In all three native Pipeline runs the worst wall interval was a target rebuild at split entry (tick 36). Two exceeded one 60 Hz frame. The previous build reached 20.21 ms at exit (tick 72) in `out/game-measure/final-time`. No interval exceeded 33 ms. Check target reuse before claiming seamless switches. DXGI sampled up to 306,794,496 local bytes. WebGPU has no equivalent counter here. The smaller browser player delivered 17,375,355 bytes on loopback. First submission includes decode. A cold browser over the network can take longer. These tests do not establish presentation latency or the [release gate](qualification.md).

- **Other adapters.** No RTX 3060-class card was available. On the integrated AMD Radeon Graphics, `game.exe --pipeline --low-power --size 1920x1080 --measure --gpu-probe --smoke 252` reported 236.08 ms GPU p95 over the 60 post-warmup ticks. Scene shading alone took 203.76 ms p95 against 9 ms, light 21.99 against 3 and resolve 10.83 against 3.5. Stop that route at the missed budget. Chromium still selected the 4090 under a low-power request and the AMD identity check rejected it. Neither qualifies a midrange device. Keep the 4090 as the current production target.
- **First load.** The original loopback player transferred 73,613,336 body bytes. The [post-link step](../examples/game/compress.mjs) reduced the 71,753,649-byte asset file to 15,510,993 bytes by gzip and verified the decompressed bytes. The server needs no compression configuration. Test raw and corrupt bodies with `node --test examples/game/input.test.mjs`. Network startup depends on the host.

### Replace meshes during play

**P3.3.** [Reserve a stream](streaming.md) before constructing the device. Tidal Relay cycles through 24 reef sites using 12 visible pages, one spare and a 64 KiB payload ceiling per frame. A 900-tick native run delivered ten buoys. The CPU suite also exercises 108,000 simulated ticks. This is a fixed upper bound on draws and mesh size. Texture replacement submits the entire set on a direct view. Multiple Pipeline targets still require fixed maps. Disk scheduling and eviction policy belong to the game.

A review caught two cases outside the reef. Padded images could exceed the device allowance even when raw bytes fit. The shared admission check rejects the 1,537th tiny map and leaves unrelated edits usable. D3D12 staging previously reserved the complete deformation suffix for a one-triangle edit. Each retired slot now packs just the changed ranges and grows geometrically up to the suffix size before opening the command list. A short earlier soak was stopped for these corrections. Use the [real-time pilot](../examples/orbit/README.md#run-the-streaming-soak) separately from CPU simulation.

At 1920 × 1080 on D3D12, run `out/orbit/player/orbit.exe --soak 1800 --size 1920x1080`, seed 466401, executable SHA-256 `58da012a73ad4096092546758d55e01b549dd55ae2174abc3449212ff4058a80`. With the high-resolution timer, all 108,000 slots ran after 60 warmup frames. In `out/endurance/soak.json` the game counters include warmup. There were 221,027 spawns, 7,216 mesh adds, 7,204 removes, 7,204 replacements and 14,414 map batches. Peak upload 65,512 bytes, peak live 12, zero retries and zero pending at the end.

| 30-minute run | Mean | p95 | p99 | Worst |
|---|---:|---:|---:|---:|
| Host simulation and submission, ms | 0.463 | 0.752 | 0.883 | 2.053 |
| Start-to-start including timer, ms | 16.667 | 17.038 | 17.154 | 18.782 |

No intervals exceeded 33.33 ms. 41,709 exceeded 16.67 ms without skipping a scheduled slot. Process private commit started and peaked at 327,626,752 bytes and ended at 327,413,760. The final 13 minute samples were constant. This is offscreen on one RTX 4090, with low-priority CPU builds during part of the run. It measures neither display latency nor GPU residency. The browser check uses four seconds. Large asynchronous levels, faults during long travel, a second full-duration project and the [production exits](roadmap.md#phase-3--handle-production-scale) remain open.

### Checks and remaining work

- Run `make check`, `make portable`, `make game`, `make orbit` and `make site`. The core, portable and standalone editor suites passed 32, 42 and 44 tests respectively. The [mesh](streaming.md) and [glass](draw-tools.md) tutorial programs printed the four-step replacement and an exact order for 28 triangles. Camera fixtures checked 3,456 parallel receivers. A clean CMake parent using only the engine ran on a hidden D3D12 window and offscreen with four scene samples, 14 mixed target draws, five HUD batches, a resize, a live replacement and eight rejection controls. Back to direct drawing, history restarted. Night Shift's 4K scale-2 smoke reached split at count 38. Lens and line opt-ins rendered together on D3D12 at 115 and WebGPU at 225. The fixed 1.85 m setting originally blurred the face in the portrait. The example now uses axial face distance, about 74 cm at the salute. A play test checks this distance and recovery when the clerk leaves the frame. This checks integration only.
- Run the [station check](../examples/game/review.md) with `--pipeline --smoke 225 --smoke-scale 1.5`, repeat with defaults, then the [reef check](../examples/orbit/README.md#repeat-a-run). Chromium won both shifts, reached 1,052 spawns and nine reef replacements at tick 560, resized and returned from flight. Intercepting each data file with HTTP 404 produced a readable error and one Reload restored rendering. Site checks included keyboard search for the streaming tutorial at 1440 and 390 CSS pixels.
- The [shared acceptance checks](qualification.md) remain open. Next, retest split changes without target allocations during play. Require the same images, memory within budget and no transition above 16.67 ms across three repetitions. Keep the existing path if a retained view shows a stale frame or costs more than its limit.

### Why these techniques

- [Godot viewports](https://docs.godotengine.org/en/stable/tutorials/rendering/viewports.html) and [Three.js render targets](https://threejs.org/manual/en/rendertargets.html) illustrate independent cameras and texture outputs. Use explicit producer order and reject feedback. [D3D12 fences](https://learn.microsoft.com/en-us/windows/win32/direct3d12/fence-based-resource-management) and [WebGPU queue completion](https://www.w3.org/TR/webgpu/#dom-gpuqueue-onsubmittedworkdone) govern retirement independently of game handles.
- [Low-frequency irradiance and box projection](local-probes.md#how-it-works) keep the bake independent of the window resolution. Compare [Unity's box projection](https://docs.unity3d.com/Manual/AdvancedRefProbe.html). For shutter and focus, [GPU Gems 3 on motion](https://developer.nvidia.com/gpugems/gpugems3/part-iv-image-effects/chapter-27-motion-blur-post-processing-effect) and [foreground blur](https://developer.nvidia.com/gpugems/gpugems3/part-iv-image-effects/chapter-28-practical-post-process-depth-field) motivate using depth and motion. The single resolve cannot recover hidden surfaces. [FidelityFX DoF](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/depth-of-field/) is a useful comparison when a separate pass is affordable.
- [Microsoft's cache contract](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_cached_pipeline_state), [Godot](https://docs.godotengine.org/en/stable/tutorials/performance/pipeline_compilations.html) and [Unreal](https://dev.epicgames.com/documentation/en-us/unreal-engine/optimizing-rendering-with-pso-caches-in-unreal-engine) distinguish compilation work from runtime reuse. The [native cache](pipeline-cache.md) accepts only a local opt-in directory. Its D3D12 hardware test exercises graphics and compute, a new description, hits, damage, driver refusal and fallback. A cache hit alone establishes no frame-time gain.

## Match Blender normal direction

**18 December 2026 · P2.5 · Experimental.** [Make a pair of Meridian plates](import-report.md#try-the-meridian-plate) with Blender 5.1.0, drop each in the browser viewer and compile each for Windows. Viewer tree `4d989788` on `abd5424`. No engine, shader or pack format change.

- **Correction to the previous control.** The [strip test](#mirrored-normal-maps) correctly identified shared corners. Its reference incorrectly used increasing V for the green direction. Blender reverses V during glTF export and retains the original bitangent sign. [MikkTSpace’s glTF convention](https://github.com/donmccurdy/mikktspace-wasm/blob/main/README.md#usage), [glTF Transform 4.5.1](https://github.com/donmccurdy/glTF-Transform/blob/v4.5.1/packages/functions/src/tangents.ts#L105-L106) and [Three.js r180](https://github.com/mrdoob/three.js/blob/r180/examples/jsm/utils/BufferGeometryUtils.js#L96-L102) agree. Fix the two generated bases in the browser. Preserve supplied tangents, winding, node reflection and degenerate fallback. A shader-wide inversion would break authored assets. Two tests failed before the fix. All 17 [packing tests](../examples/model-viewer/pack-glb.test.mjs) pass, including flat, indexed and reflected cases.
- **Evidence.** The original 17,212-triangle plate has two wave panels with opposite U, six materials and raised lettering. Both exports pass strict preflight. Compare yaw 11°, pitch 5°, zoom 1.25, 1440 × 810 at 12 light azimuths from 0° through 330° in steps of 30°. In x 325–1127, y 200–610, the old WebGPU import without tangents differed from Blender’s authored version by 57,229–60,189 RGB pixels per pose. Now zero on all 12. The supplied-tangent browser images stayed unchanged. Offline compiler to D3D12 also matched its authored control at every angle. Independent review confirmed the result. The input GLB SHA-256 prefixes are `476fab4ac91e` and `c385d052fb35`. Rebuilding twice changed some UV and tangent floats on untextured parts, up to 0.000101, with no change to the mapped panels or image.
- **Remaining difference.** At 300° browser brass looks sharper than Windows. Giving both players the identical authored pack (`3e0acbf3eb33`) left mean absolute RGB error at 4.040 byte levels. A diagnostic switch from [8× anisotropy](../engine/device/webgpu/scene-pass.cpp) to [trilinear filtering](../engine/device/d3d12/device.cpp) in the browser reduced that to 0.593. It did not explain every pixel. Keep the current filters. This is separate from the sign error and from full tangent baker equivalence.

## Follow the departing train

**18 December 2026 · P1.3 and P1.4 · Experimental.** [Repeat a pose](../examples/game/review.md#compare-the-departing-train) with `--smoke-scale`. Game tree `2f011d36` keeps the player from `abd5424`. The review reports actual dimensions and rejects missing or mismatched targets. At 1280 × 720, 610 frames at 1× and 2× and 60 frames at 0.75× in split view reached 1280 × 720, 2560 × 1440 and 480 × 540 main targets respectively. Interactive checks passed after each run.

- **Motion.** RTX 4090, driver 32.0.16.1692, D3D12 and Chromium 160.0.8195.19 WebGPU. Read back frames 360 and 550–610 in separate untimed runs, 248 images. Use one-based counts. In x 350–929, y 395–561 track the rightmost column with at least 24 red body pixels (R > 55, R > 1.8G and R > 1.35B). The tail moves from x 630 to 386 with no reversal and stays within two pixels of 2× on both players. Independent review identified post occlusion at 597. Lettering at 551 and the moving door lamp at 586 still alias. No missing carriage. Keep 1× and offer higher scale where affordable.
- **Cost.** After a warmup per scale, run three pairs of 610-frame shifts in 1/2, 2/1, 1/2 order without screenshots. Median of run-mean CPU steps at 1× and 2× was 2.62 and 2.69 ms on native, 1.26 and 1.26 ms in Chromium. Separate interactive browser CPU p95 was 1.6 ms and frame interval p95 7.1 ms. These are smoke observations. GPU timestamps, production AA and the release matrix remain open.

## Mirrored normal maps

**Updated finding.** The [Blender comparison](#match-blender-normal-direction) supersedes this strip’s handedness reference. The vertex split remains necessary.

**18 December 2026 · P2.5 · Experimental.** [Check a normal map](import-report.md#check-a-normal-map) in the browser viewer. Model viewer tree `61375289` on `3d82b0d`, compared with `c806b20`. Engine unchanged. Run `node --test examples/model-viewer/pack-glb.test.mjs examples/model-viewer/import-report.test.mjs examples/model-viewer/batch-report.test.mjs`.

- **Surface.** A folded UV island produced a tangent along Y where the face needed −X. Keep authored tangents. For generated tangents on normal-mapped meshes, split only shared corners with opposite UV orientation before accumulation. This follows the [MikkTSpace warning about reusing indices](https://github.com/mmikk/MikkTSpace/blob/3e895b49d05ea07e4c2133156cfa94369e19e409/mikktspace.h#L77-L80) without implementing the full baker. Retain the rotation sign from the [Khronos transform matrix](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_texture_transform/README.md#overview). Regressions include strips, fans, supplied tangents and an ordinary island.
- **Pixels.** Use a four-triangle strip, fold the right half of its U coordinates and compare the generated basis against eight explicitly split vertices with authored ±X tangents. The packed files matched (SHA-256 starts `af00548437cf`). On RTX 4090, D3D12 Balanced 1440 × 810 loading the browser packs went from 144,890 different pixels to zero. Chromium WebGPU 1280 × 720 went from 114,448 to zero in the model area (x 350–949, y 200–539). The full browser image retained 2,155 differing header pixels. The reflected node also matched its reference. The ordinary control was unchanged. These are separate comparisons within each API.
- **Import.** Both checks read the same factors. Preserve the [authored normal scale](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/schema/material.normalTextureInfo.schema.json) as in [Three.js](https://github.com/mrdoob/three.js/blob/r180/examples/jsm/loaders/GLTFLoader.js#L3525-L3535) and [Filament](https://github.com/google/filament/blob/v1.56.0/libs/gltfio/src/AssetLoader.cpp#L1404) within the pack's 0–8 range. Check [occlusion strength](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/schema/material.occlusionTextureInfo.schema.json) separately. Nine altered Night Line exports previously read as compatible. Five now warn and four reject. In the actual browser the unchanged hall matched pixel for pixel, scale 12 warned and −1 left the last model loaded. Strict batch exits were 0, 2 and 3.
- **Cost.** On the 26,732,980-byte hall, Node 24.21 inspected the same in-memory buffer 20 times for warmup, then three alternating pairs of 100. Baseline p95 was 0.877 / 0.532 / 0.771 ms and candidate 0.647 / 0.626 / 0.796 ms, worst candidate 2.495 ms. No speed claim. This excludes file I/O, decoding, packing and rendering. Next check a baked prop in motion through separate loaders.

## Turn past the counter

**18 December 2026 · P1.3 and P1.4 · Experimental.** On `c806b20`, run [Night Shift](night-shift.md) in Chromium WebGPU at 1280 × 720, 1× on RTX 4090. At fixed 60 Hz callbacks, press R at 0 and E at 1. Hold Up 2–10, Left 7–21, A 9–53 and Right 22–52 inclusive. Tap F at 10 and 40. Stop after frame 72.

- Against flashlight always off or on from frame 1 as appropriate, all 73 frames matched in rows 100–547, excluding status overlays. Press 1, 3 and 0 at frames 18, 28 and 36 in a second pass. All 18 frames at changed scale differed. All 55 outside matched the original PNGs exactly.
- The 2× control still differed on thin edges. At frame 38 the 99th percentile maximum channel difference reached 69 codes in x 400–894, y 335–484. This checks scale recovery, without certifying temporal AA, native motion or frame time. Independent review caught the action prompt covering Tally's face. [The expanded hall](#the-last-train) moved it below the character and replayed the turn. Next follow the train through the railings on both players.

## The last train

**18 December 2026 · P2.3, P2.4 and P2.5 · Experimental.** [Meet the crew](night-shift.md#meet-the-crew). Night Shift surrounds the ticket office with a furnished hall, a city and a departing sleeper. The player can leave the clerk standing on the tiles, walk him past the windows and get a salute. The host supplies all geometry, clips, lighting, cutaways and input. Tested game tree `44f07b1f` against `c806b20`, engine tree unchanged at `8a28fa5e`. See [capture hashes and credits](../NOTICES.md#night-shift-and-renderer-examples).

- **Movement.** [Recreate the uniform](../examples/game/README.md#edit-the-clerk-in-blender) in Blender 5.1. The 10,946 triangles use 15 rigid joints. All 109 samples survived a rebuild from the header and export from the saved file. 29 quaternion components changed by one quantization unit. An independent 240 Hz pose check on the boot geometry found a knee snap. Easing the pelvis into double support reduced the largest joint second difference at the walk loop from 66.6 to 12.9 mm per sample squared. Maximum planted boot drift on the corrected straight walk was 0.145 mm. This excludes blends and turns. The [play tests](../examples/game/play-tests.cpp) check both feet, floor contact, flight, gaze, repeated cues and train reset.
- **Visibility.** Replayed 19 fixed WebGPU views of the original counter and the new station at 1280 × 720, including both galleries, rear, ceiling, flight and split. A long strafe cropped the boots, then the tracking camera put a column in front of the clerk at floor coordinates (3.065, 3.47) m. [Cut away](../examples/game/cutaway.hpp) just the obstructing pillar in the split. The clerk stayed visible in all 34 aisle captures. A separate 73-frame flashlight turn showed prompts over Tally. Moving the prompts above the toast cleared his face and lantern. A second reviewer checked the 315-frame walk and salute take. The final player reproduced all 21 selected samples from that take exactly.
- **Hardware.** Windows Release on RTX 4090, driver 32.0.16.1692. Run `make game`, then `./dev game --no-build -- --smoke 196 --scale 1.5 --capture out/salute.png`. Repeat at 60, 360 and 600 for the split and departing train. Direct3D 12 mean CPU time was 3.41 ms for the 196-frame run. Run `make game-web` and [the browser check](../examples/game/review.md) with `--smoke 196`. Chromium 160.0.8195.19 on hardware WebGPU at 1× won, entered the portrait, returned, resized and restored. Interactive median and p95 were 1.4 and 1.6 ms for CPU steps, 6.9 and 7.1 ms for frame intervals. These are smoke observations with different scales and overlapping work, without GPU timestamps or a performance comparison.

The pillar cutaway switches immediately and leaves the contact patch. Fine tile seams can sparkle at native resolution. Static patches do not simulate moving lights. Next check a continuous walk and turn beside an obstacle in a different game before generalizing the camera or motion rules.

## Zoom and change resolution in play

**18 December 2026 · P1.3 and P2.3 · Experimental.** [Try the controls](night-shift.md#try-a-different-resolution). Night Shift changes its main and side render targets before drawing the HUD, following the [spatial scaling approach](https://dev.epicgames.com/documentation/en-us/unreal-engine/screen-percentage-with-temporal-upscale-in-unreal-engine). The player lens uses [perspective projection](https://pbr-book.org/4ed/Cameras_and_Film/Projective_Camera_Models) with the [Three.js r180 half-angle convention](https://github.com/mrdoob/three.js/blob/r180/src/cameras/PerspectiveCamera.js#L181-L189). Dividing the half-angle tangent by two doubles the projected size without walking the camera forward. The example owns the key framing, controls and timings. No renderer defaults changed.

Tested `examples/game` tree `aee529f2` against `825aec9`, engine tree `8a28fa5e`. Release builds used the same station pack (SHA-256 starts `985a05579f25cb1e`), RTX 4090, Windows driver 32.0.16.1692, D3D12 and Chromium 160.0.8195.19 WebGPU.

- **Picking.** A reviewer found that zooming after picking left a stale prompt. At a 0.06 radian offset the key was still offered after 100 ms of zoom, then disappeared on a zero-time step. The regression failed before the fix. The game now uses the displayed lens for actions and the incoming lens for the next prompt. [Play tests](night-shift.md#run-the-play-tests) cover the miss, 30/60/120 Hz, reset and inspection.
- **Players.** Run `out/game/player/game.exe --debug --smoke 180 --capture out/end.png` and the [browser check](../examples/game/review.md). Both won. The native PNG matched the previous build byte for byte. With `--scale 1.125 --limit 60`, the live window returned from 960×540 and 1920×1080 to 1440×810. Split, focus loss and reset passed. Independent inspection of six browser stills found no blocking issue. The footer omits the shortcuts, so use H.
- **Return.** A separate browser replay used `?play&drag&scale=1.125` at 1280×720 and 60 fixed steps/s. Take the key, tilt up, hold Z, try 1 then 3, release and press 0. Fly forward, up and right, change scale, restore, land, resize to 390×844, zoom and restore. The first comparison differed around the fading Controls button by up to three channel levels. With reduced motion all six full-page PNGs (frames 9, 64, 99, 123, 135, 168) matched both the previous build and a run without zoom or scale changes. These samples do not certify every intervening frame.
- **Cost.** Three alternating 360-frame native smoke runs per build gave mean CPU times of 3.51–4.02 ms before and 3.66–3.98 ms after. No speedup established. Browser interactive CPU step p95 was 1.6 ms over the initial sample, with 7.1 ms frame interval p95. In a separate warmed run holding Z, alternate 1 and 3 in both orders, returning via 2 each time. Across 12 switches, the switching step took 1.3–2.2 ms and the next interval 6.8–7.0 ms. These are CPU and scheduling observations. GPU timestamps, independent motion, reuse, production budgets and the combined phase checks remain open.

Next, check thin moving geometry through a lighting change at normal speed. Use the existing [temporal controls](#follow-the-brass-edge-through-motion) only if a visible defect recurs.

## Night Shift and game APIs

**18 December 2026.** Start [Night Shift](night-shift.md) at the railway counter. The host owns the rules, assets, controls, sound policy and timing. The public interfaces also work without that player. Baseline `e187087` includes [Relay](#relay-and-held-poses). Existing applications must opt in to the new rendering paths.

### Design checks

- **Discover and run.** [Command Line Interface Guidelines](https://clig.dev/#output) and [Anthropic's tool design study](https://www.anthropic.com/engineering/writing-tools-for-agents) both favour evaluating the complete task. Try listing commands in a checkout with no compiler, inspecting a launch plan, passing an unknown name and forwarding arguments containing spaces. The [launcher](dev.md) must preserve individual arguments and distinguish missing tools from a failed build.
- **P1.3, P1.5, P2.3.** [Three.js cameras](https://threejs.org/docs/pages/OrthographicCamera.html) keep scale independent of distance. [Camera and viewport conventions](https://learnopengl.com/Getting-started/Coordinate-Systems) differ across APIs. Use the same unjittered lens for a [screen marker and a picking ray](cameras.md), top-left UV and zero-to-one clip depth. Check a camera cut and non-square targets. [DirectXTK's sprite batch](https://github.com/microsoft/DirectXTK12/blob/main/Src/SpriteBatch.cpp) and [Dear ImGui's WebGPU backend](https://github.com/ocornut/imgui/blob/master/backends/imgui_impl_wgpu.cpp) demonstrate batched textured geometry. Keep [HUD and view composition](display.md) ordered, reject target feedback and retire buffers after use under the [D3D12 barrier](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12) and [WebGPU usage](https://www.w3.org/TR/webgpu/#resource-usages) rules. [CPU frame counts](frame-stats.md) cannot establish GPU time. [Separate simulation from presentation](https://gafferongames.com/post/fix_your_timestep/). Pace against absolute deadlines to avoid accumulating late callbacks. P1.4 and P3.4 remain open for temporal sampling and automatic resource planning.
- **P2.1, P2.4.** [EnTT identifiers](https://github.com/skypjack/entt/wiki/Entity-Component-System#the-registry-the-entity-and-the-component), [Three.js ray filters](https://threejs.org/docs/pages/Raycaster.html) and [Godot bone attachments](https://docs.godotengine.org/en/stable/classes/class_boneattachment3d.html) informed [actor handles, layers and sockets](gameplay.md). Recycle prepared slots with a generation check. Keep policy outside the renderer. As in [PBRT](https://www.pbr-book.org/4ed/Primitives_and_Intersection_Acceleration/Bounding_Volume_Hierarchies) and [Wald et al.](https://www.sci.utah.edu/~wald/Publications/2007/DynBVH/togbvh.pdf), bounding volumes reject candidates before testing triangles. Refit after edits. Repeated large moves can make traversal expensive. Require the same nearest hit as an exhaustive search.
- **P2.2, P4.4.** [Godot particles](https://docs.godotengine.org/en/stable/tutorials/3d/particles/index.html) and [the Vulcan fire study](https://developer.nvidia.com/gpugems/gpugems/part-i-natural-effects/chapter-6-fire-vulcan-demo) illustrate how emission, motion and appearance interact. [Weather](weather.md) separates deterministic sampling from staged drawing. A bounded field trades simulation history for repeatable seeks. The [forward light](forward.md) uses inner and outer cone cosines like a [spotlight with a penumbra](https://threejs.org/docs/pages/SpotLight.html). Distance fog approximates extinction along the view. Neither path models multiple scattering.
- **P2.4, P4.2.** [glTF joint matrices](https://github.khronos.org/glTF-Tutorials/gltfTutorial/gltfTutorial_020_Skins.html), the [skinning course](https://skinning.org/direct-methods.pdf), [Godot's shader](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/skeleton.glsl) and [Unreal's cached paths](https://dev.epicgames.com/documentation/en-us/unreal-engine/skeletal-mesh-rendering-paths-in-unreal-engine) motivate two independent options. [Send only changed ranges](skin-ranges.md) when CPU vertices are needed for contacts. [Send joint transforms](skinning.md) when the GPU can reuse the deformation. Retain the CPU reference for comparison. Linear blending can lose volume under twist. Dual quaternions would change authored results and require different treatment of scale.
- **P2.5, P3.3.** [Godot's poll-before-get pattern](https://docs.godotengine.org/en/stable/tutorials/io/background_loading.html) and [Filament's asynchronous loader](https://github.com/google/filament/blob/main/libs/gltfio/include/gltfio/ResourceLoader.h) separate preparation and publication. [Load from a file or bytes](loading.md) and commit only the newest successful ticket. [WebAssembly threads](https://emscripten.org/docs/porting/pthreads.html) require deployment support. In a single-thread build the final decode can block a poll. Test cancellation, replacement and a bad pack while the old scene remains drawable. This leaves residency management and eviction open.
- **P3.1.** Compare [D3D12 indirect drawing](https://learn.microsoft.com/en-us/windows/win32/direct3d12/indirect-drawing), [a compute culling implementation](https://vkguide.dev/docs/gpudriven/compute_culling/) and [WebGPU indirect draws](https://www.w3.org/TR/webgpu/#dom-gpurendercommandsmixin-drawindexedindirect). [GPU culling](culling.md) must preserve material order and visible geometry. The dispatch, argument storage and synchronization may cost more than direct submission on small scenes. Compare the same camera at a frustum edge with the feature off.
- **P3.2.** [Garland and Heckbert](https://www.cs.cmu.edu/~garland/quadrics/quadrics.html) measure collapse cost against surface planes. [meshoptimizer](https://github.com/zeux/meshoptimizer) treats seams and attribute error explicitly. [Three.js](https://threejs.org/docs/pages/LOD.html) offers distance thresholds and hysteresis, while [Godot](https://docs.godotengine.org/en/stable/tutorials/3d/mesh_lod.html) accounts for projected size. Test [detail selection](lod.md) on both sides of each transition and with different view sizes. A local reduction estimate alone cannot guarantee a silhouette, correct alpha coverage or a deformation bound.

### Candidate checks

**18 December 2026. Experimental.** Engine tree `8a28fa5e2fb25f329a04fa65dc069e7484260b1c`. RTX 4090, driver 32.0.16.1692, Windows D3D12 and Chromium 160.0.8195.19 on hardware WebGPU. These were untimed correctness runs. Keep direct draws and CPU skinning available.

- **Play.** Run `./dev game -- --smoke 180 --debug --capture out/win.png` and the [browser check](night-shift.md#run-the-play-tests). Both reached Line Clear at 1280 × 720. Repeated the native run at 1005 × 607 and 0.75 scale, then tested the split at 1153 × 721 and 1.5 scale. The browser exercised controls, flight, 390 × 844 resize and restoration separately. Fixed overlapping controls, a floating marker in the second view and clipped text. Independent inspection covered stills from both players. The win used scripted input.
- **Compose.** A separate two-view test with five quads in three batches matched on all 131,072 pixels after resize. In the static HDR test the overlay changed exactly 3,072 pixels on both devices. Removing it restored the original frame. Temporal composition and DXR remain open.
- **Animate.** Run the [skin comparison](../examples/skin-probe/README.md) with and without motion output. Across 56 images, CPU and GPU differed by at most one 8-bit RGB level. Moving masks overlapped exactly. A stale-pose control failed at 0.638 intersection over union. The cut control rejected 4.716% residual motion. Minor shadow stippling is visible on both paths. Reusing the wrong history through nested weather and detail policies failed three tests before correction and none after.
- **Select and draw.** The [culling comparison](culling.md#check-it) matched eight direct views on each backend, including moved, hidden and merged draws. The WebGPU fallback matched again without indirect first instance. `make lod` produced sphere levels of 2,208, 1,104 and 552 triangles. A flat grid exposed an error estimate based on too few neighbours. Checking the affected neighbourhood and preserving corners passed the original tolerance. `make weather` and the [weather example](weather.md) covered clear, rain, snow, dust, fog, fire and a combined field.
- **Reuse.** `make check` passed 28 core tests, the examples and 267 Node checks with four optional skips. `make portable` passed 38. Studio passed 42 native and 41 WebAssembly tests. A clean MSVC parent passed seven independent checks. Targeted AddressSanitizer runs covered actor reuse, weather and skinning. The renderer also passed native and web smoke checks with an independent game.
- **Next decision.** Compare GPU time, frame deadlines and peak memory against direct submission and CPU skinning in two different games before changing defaults. Reject missing draws, old poses after a cut or a missed budget. The browser's cooperative loader still has a synchronous decode step. Large streamed levels, automatic residency, sustained frame pacing and independent motion review remain open.

### Fly while holding the key

**18 December 2026. P2.3.** In [Night Shift](night-shift.md#finish-a-shift) on `6fd8076`, press **E** twice at the starting counter. Backtick announced flight but inspection still caught the mouse and movement keys. **Space** left the player at the counter. The new [play test](../examples/game/play-tests.cpp) failed at takeoff. Stow the key when switching either way and give backtick priority over **E** in the same step. Keep the walking pose and the inventory. Independent review also found the message about picking up the key obscured the inspection instructions. Put them on separate rows.

Run `make game` to test the station and three other inputs, including inspecting in flight and returning on foot. All passed. Eight unedited D3D12 scripted frames, including both alternate scales, matched the originals. In Chromium WebGPU on the RTX 4090, open `./dev game --web -- play drag` at 1280 × 720. After the two key presses, use **F** while resizing to 390 × 844 and 844 × 390. The inspection hint and message remain legible. Restore 1280 × 720, press backtick, hold **Space** for about 0.7 seconds to reach the station clock and press backtick to return. Drag 145 pixels right and 78 up, press **E** and wait for **Line Clear**. **R** restored the original prompt. This check used keyboard and drag input, without pointer lock or the scripted route. The engine is unchanged.

## Keep playback after resize

**18 December 2026. P1.3, P1.4 and P2.5 remain Experimental.** The source browser viewer follows the [Windows fallback](../examples/model-viewer/viewer.hpp) after a resize fails. Require an increase in the restoration count and a usable scene. Retry the last successful raw dimensions once in the same animation callback. Keep the requested device pixel size separate from the capped canvas. Repeated frames reuse the successful size until another resize, an accepted quality change or a new scene. Preserve the image proportions. Initial draw, capture, timing and the WebAssembly exports remain strict. No shared engine changes.

**Control.** [Reproduce the failed resize](viewer-review.md#exercise-a-failed-resize). Night Line counter, High, Studio, RTX 4090, Chromium hardware WebGPU. The two failure trials used the same WebAssembly binary (SHA-256 prefix `7fde9ff6cfbc`) and injected an exception after the canvas changed size. Counter pack `985a05579f25`, sign `4944bd8dd192`. On `b8081cd` the pipeline was restored, yet the callback stopped. With the new controls the take kept advancing at 1280 × 720, fitted into 1184 × 840 with a warning. A separate regular build used 1184 × 840. A unit control counted no additional resize attempts during 60 frames at the rejected size.

**Second failure and fix.** On the first attempt, pausing and returning to the same window size changed 55,947 pixels in the ordinary run and 58,461 after recovery, counting differences above two 8-bit codes. Start a fresh temporal sequence on pause and on returning to the original extent after recovery. Both paused returns matched their originals byte for byte. Original, portrait, return, pause, paused return, Performance, High, after the cut and resumed take matched across builds. The different-sized views were deliberately excluded. Both accepted held W across resize with Studio off. Independent review confirmed the fallback kept the 16:9 image and warning. The flight ended against dark geometry, which limits visual review of navigation. The six [equivalent preset views](#equivalent-preset-switches-and-texture-checks) still matched. These are controlled callbacks. A real device loss, allocation pressure, presentation latency and the separate thin-edge motion failures remain unqualified.

**Material authoring.** A leaf marked `CUTOUT` passed metadata inspection and then failed packing. Use the same [alpha validation](../examples/model-viewer/web/import-report.mjs) in both paths. Follow the [glTF material definition](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/schema/material.schema.json) for mask thresholds and double-sided flags. Run `node --test examples/model-viewer/import-report.test.mjs examples/model-viewer/pack-glb.test.mjs examples/model-viewer/batch-report.test.mjs examples/model-viewer/quality-plan.test.mjs`. All 57 passed, including bad enums, oversized float values, inactive materials and legal cutoffs above one. The two real Relay exports kept identical batch reports, both with the animation warning and strict exit 2. This only inspects the active material metadata.

## Equivalent preset switches and texture checks

**18 December 2026. P1.3, P1.4 and P2.5 remain Experimental.** The source web viewer used to discard history on every preset choice. The [C++ planner](../examples/model-viewer/quality-plan.hpp) keeps it when the stage, render size, sample count and shadow size stay the same. In the browser, update the label alone in that case. Redrawing a paused take would advance its samples. An actual output change still draws and resets. This is a player change. Existing renderer binaries and defaults are unchanged.

**Reproduction.** [Switch quality in the counter take](viewer-review.md#switch-quality-in-motion) on an RTX 4090, Chromium WebGPU, Studio, 1672 × 941, 4× MSAA, 2048 shadow. Use the same counter pack, rig and WebAssembly player for both runs. At frame 35, compare holding High with selecting Cinematic after 16 samples. Resume with P and switch after eight 60 Hz callbacks. Compare again at callbacks 1, 5 and 9 after the first switch. UI hidden, count pixels with a difference greater than two in any 8-bit RGB channel.

| Source web controls | Paused | Moving 1 | Moving 5 | Moving 9 |
|---|---|---|---|---|
| Before, `d96aadd` | 121,524 | 227,038 | 145,955 | 142,810 |
| Preserve equivalent output | 0 | 0 | 0 | 0 |

All six fixed screenshots including the two pre-switch controls matched byte for byte with uninterrupted playback after the fix. A settled paused switch scheduled zero new viewer frames instead of 16. The UI showed the selected preset. The driver advances callbacks and waits for screenshots, so it cannot establish interactive frame rates. This check is specific to the browser. The existing native selection path already uses the planner. [Resize recovery](#keep-playback-after-resize) was tested next. Keep the stationary flash and reprojection issues separate.

**Import check.** The metadata inspector previously accepted an active texture referring to sampler 99 when only one sampler existed. The [live packer](../examples/model-viewer/web/pack-glb.mjs) refused the same file. Share its accepted [sampler fields](https://github.com/KhronosGroup/glTF/blob/main/specification/2.0/schema/sampler.schema.json) with [preflight](import-report.md#check-several-exports). Run `node --test examples/model-viewer/import-report.test.mjs examples/model-viewer/pack-glb.test.mjs examples/model-viewer/batch-report.test.mjs`. All 48 tests passed. Eight invalid bindings are rejected, unused textures remain harmless and valid non-default samplers still warn. The viewer continues to approximate custom filters.

## Relay and held poses

**18 December 2026. P2.4, P2.5 and P1.3 remain Experimental.** [Run Relay](../examples/relay/README.md) with its own Win32 and browser hosts. It exercises two Blender instruments, a lamp driven by authored contact sockets, 180 ms blends, seek, replacement, free flight and two raster quality settings. [Source viewer](#live-asset-replacement) evidence covers different content. Neither player changes existing game defaults.

**Decision.** Base `8f3c312`. [Pose caching work at Disney](https://media.disneyanimation.com/uploads/production/publication_asset/162/asset/Handling_Scene_Constraints_for_Pose-Based_Caching.pdf) highlights invalidation under constraints. [Godot](https://github.com/godotengine/godot/blob/4.4-stable/scene/3d/skeleton_3d.cpp) tracks dirty joint poses. Compare complete evaluated matrices and morph weights after all edits. Preserve the clock and all source samples. Unlike [texture palette playback](https://developer.nvidia.com/gpugems/gpugems3/part-i-geometry/chapter-2-animated-crowd-rendering) or [a compute skin cache](https://dev.epicgames.com/documentation/en-us/unreal-engine/skeletal-mesh-rendering-paths-in-unreal-engine), this keeps the CPU vertices and bounds available for game contact checks without new shader or buffer formats. Splitting fixed parts out of a rig would still upload every moving sample and require separate coordinated assets. Retain the direct path for continuously changing rigs, multiple writers and packed motion.

**Predeclared checks.** Compare [unconditional skinning](../examples/relay/check.cpp) with [one saved pose](../engine/animation/skin-cache.hpp). Require exact vertices, bounds, contact and image recovery and at least half the updates removed on a 360-step two-clip route. Check the [existing budgets](qualification.md#the-shared-release-gate) and require lower average CPU submission outside the baseline spread. Use three warmed alternating trials per path, per API. No cost credit for loading or a change below noise.

**Findings.** The original font scale produced local coordinates above the 10 m application guard. Applying scale before joining lettering fixed the import. The first shot crowded the controls. Both variants now use the wider framing. The application rejects a missing contact or actions that miss the authored open and closed checks. Regenerating the same source produced up to one float step of UV variation. Keep a single compiled pair per comparison.

**Build and correctness.** Engine tree `1b212d56d22245abc2ea6df2f44be665f9940399`, Relay tree `7477ef84028f498229db1e1d3c70f107757fd40f`. [Build and controls](../examples/relay/README.md#repeat-the-checks). Windows MSVC 19.51 and Emscripten Release. The contact test also passed with MSVC AddressSanitizer in an external CMake parent using only the engine export. For the primary Blender 5.1 key, SHA-256 prefix `a987e7f362e88e26`, 360 steps with a change to Reply required 68 skins instead of 360 at 3,334,144 vertex bytes each. All vertex data, bounds and contact states matched the direct path at every step. A separate ribbon checks a one-ULP morph change, a joint edit, explicit reset, a damaged range, a second writer and rebind. A scene-wide revision can prevent any gain if multiple writers alternate.

**Player check.** Hardware D3D12 raster and Chromium WebGPU on RTX 4090, driver 616.92. Both accepted the spare (`f90eff74e8d54a30`), rejected a truncated rig, resumed the prior clip and switched back. In-browser and window controls worked. Both restored exact paused pixels after rejection, High to Low to High, and free flight with actual translation and rotation. Native also restored the fixed view after resize. All 22 native and 21 web shots matched the pre-cache application on the same API. Across 21 shared views the largest mean absolute RGB difference was 0.000245 in 8-bit codes on the forward step. The contact light changed 80,230 pixels by more than two codes. An independent reviewer saw the release and the returning light in the numbered blend frames. The lever partially obscures the gap. A separate 8.32 s browser recording covers orbit, blend, preset changes, replacement and resize. This is sampled review. Full unseen motion, packed motion, fast camera history, forced device failure and game reuse remain open.

**Timing controls.** Run the [Relay comparison](../examples/relay/README.md#repeat-the-checks) at 1672 × 941, High with 4× MSAA. The first 12 ticks produced five vertex updates with reuse and twelve without on each API. The exact timing entry points reproduced the corresponding illuminated and dark frames before measurement. The timing loop resets Call, warms up for 60 ticks and measures 360 without captures. It waits for completion on both APIs. The draw interval excludes presentation and event handling. The GPU counters cover passes, with CPU publication and submission measured separately.

**Results.** Three runs per mode in direct, reuse, reuse, direct, direct, reuse order on each API. CPU submit includes evaluating the animation. Means cover all measured frames. Ranges give per-run means. Percentiles use the worst run. Times in ms.

| Player | Pose path | Mean submit (range) | Submit p95 / p99 | Mean GPU | GPU p95 / p99 | Max completion |
|---|---|---|---|---|---|---|
| D3D12 | Direct | 0.824 (0.810–0.839) | 1.373 / 1.520 | 0.802 | 0.853 / 0.856 | 2.547 |
| D3D12 | Reuse | 0.253 (0.228–0.290) | 1.108 / 1.529 | 0.700 | 0.798 / 0.806 | 2.530 |
| WebGPU | Direct | 1.787 (1.754–1.809) | 2.300 / 2.500 | 1.442 | 1.966 / 2.032 | 6.900 |
| WebGPU | Reuse | 0.467 (0.464–0.469) | 1.905 / 2.241 | 1.266 | 1.770 / 1.835 | 6.600 |

On this repeated Call clip the update counter advanced 72 times between measured frames 0 and 359 with reuse, versus 359 directly. Explicit GPU payload stayed at 301,457,408 bytes on Windows and 259,960,920 in Chromium. Mean CPU savings cleared the baseline spread. Native submit p99 still reached 1.529 ms on a reuse trial. No completion crossed 33 ms. The two paths use the same shaders. GPU timestamps include changing uploads and clock conditions. Do not extrapolate these timings to continuously moving crowds or paced gameplay.

**Next decision.** Use the direct path for previous-position motion. Check moving gameplay through a quality change before claiming either phase. The instrument provides a second application and moving content, with a limited view of the contacts. Independent unseen motion, consumer activation and the combined release checks remain open.

## Live asset replacement

**18 December 2026 · P2.4, P2.5, P1.1, P1.3, P1.4 · Experimental.** Source base `1c11ff6`, measurement manifest `2111b9871dbc4c477eae9ce577c8aba91f74b22bbf14b2f6717796be0bc164ed`. [Press U](playback.md#reload-a-running-scene) to reread a local scene. [Four Windows grade flags](controls.md#match-a-graded-capture) reproduce the browser settings. No change to the renderer library or ordinary camera defaults.

**Approach.** Keep authored clips separate from the static pack. A [glTF animation](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#animations) names channels and samplers. A rest-pose preview cannot replace that data. As in [Filament resource loading](https://github.com/google/filament/blob/3cd45c525741b83078ae0559b2ec213b70f60462/libs/gltfio/include/gltfio/ResourceLoader.h) and [Three.js GLTFLoader](https://github.com/mrdoob/three.js/blob/76a4374c9fdc9a1a82572143797c4807e015a335/examples/jsm/loaders/GLTFLoader.js), distinguish input preparation from presentation. Stage the replacement privately with the existing viewer loader. Rebuilding the whole page would discard the previous scene on a failed import. One live surface limits recovery after GPU allocation failure.

**Player check.** [Reload sequence](viewer-review.md#check-a-live-replacement) on RTX 4090, Windows D3D12 and hardware Chromium WebGPU. Both retained the sign on a truncated rig, loaded the bending ticket, refused a mismatched surface index and returned to the sign. Blending, seeking, quality changes and free flight remained usable. Native High at 1280×720 retained +0.5 EV. On the final pass, key to successful title change took 355–406 ms over four swaps. Browser High at 2048×1152 took 247 and 291 ms to the UI acknowledgement. These include file or loopback access, scene preparation and observer delay. They exclude presentation and are unsuitable for seamless streaming.

**Failed control and fix.** With Studio on at frame 35, an unnecessary redraw following rejection changed 71,046 pixels by more than two display codes. Redraw only if the GPU surface was rebuilt. Restart accumulation for a grade edit on a paused take. The [browser test](../examples/model-viewer/review/reload.mjs) now compares clean screenshots. After the fix, the graded image, a fresh seek, the refused load and the return from Performance to High matched exactly. At a fixed frame after the first cut, resizing to 1280×720 and back and entering and leaving flight restored identical pixels. A live pause between frames and a later integer seek have different times.

**Grade check.** At counter frame 35, High, filmic, bloom 0.12, set exposure 0.5 EV, temperature 0.25, contrast 1.2 and saturation 1.25. Native flag order preserved the output. The unchanged and explicit-default native images matched the previous player byte for byte. Across APIs the graded mean absolute RGB error was 0.0122 codes, peak 105 at (725,424) on the sign. The same location differed by 59 with the default finish. Thin details still need motion review. The moving highlight and contact holds remain open.

**Steady playback.** [Moving counter](viewer-review.md#check-a-moving-actor), RTX 4090, D3D12 raster and Chromium hardware WebGPU, 1672×941 at 4× MSAA. The timing entry point checked camera, tick, finish and clean versus instrumented output first. Three alternating trials per mode after 60 ticks of warmup, 360 measured each. Worst per-trial percentiles in ms. Explicit payload was 415,621,120 bytes native and 371,246,700 in Chromium.

| Player | Mode | GPU p95 / p99 | CPU submit p95 / p99 | Completion p95 / p99 |
|---|---|---|---|---|
| Windows | Studio off | 7.083 / 7.282 | 1.955 / 2.170 | 8.812 / 9.140 |
| Windows | Studio on | 7.592 / 7.670 | 1.938 / 2.090 | 9.425 / 9.778 |
| Chromium | Studio off | 8.978 / 10.027 | 3.755 / 4.100 | 22.375 / 23.855 |
| Chromium | Studio on | 9.568 / 10.879 | 3.945 / 4.720 | 24.200 / 39.595 |

GPU and submission passed the shared limits. This harness waits for completion. It excludes interactive presentation, editing and reload. Six WebGPU waits went over 33 ms. The longest was 191.675 ms in the first Studio trial, measured index 4, with 2.540 ms submit and 7.995 ms GPU. The two later Studio trials peaked below 25 ms. In a [separate queue trace](viewer-review.md#locate-a-browser-submission-spike) with reversed order, none of 2,160 timed browser frames exceeded 33 ms. Studio index 4 took 17.845–24.345 ms with six writes totalling 1,577,000 bytes and one submit. The original stall lacks an aligned queue trace. Cause unresolved. Reopen on recurrence with a scheduler and queue trace from that same frame.

**Limits.** Same scene family and viewer on two platforms. A separate application, held-out motion, full colour calibration, continuous streaming and forced GPU failure recovery remain unverified. Keep the existing [production criteria](qualification.md).

## Water and moving surfaces

**18 December 2026 · P2.2 experimental, P2.3 example capture.** Based on `e951dd6` with the README update from `5f16380`, [The Last Coal](../examples/last-coal/README.md) reflects the iron, flame and smoke in a shallow pool. Press **P** to compare surfaces, **C** to change framing and **M** for sound. [Particle Lab](../examples/particle-lab/README.md) now supports moving receivers and lifetime curves on WebGPU. These results extend [Grain and motion](#grain-and-motion). The alpha 3 archives are unchanged.

### Particles

| Try this | Evidence | Limit |
|---|---|---|
| [Supply intermediate CPU poses](fx-events.md#catch-a-rotating-tip) | Windows and Wasm caught the 0.35 mm particle missed by the endpoint sweep. Two segments gave 5.86 µs error against the circular path. Native ASan and 36,000 linear comparisons passed with 15,103 contacts and no timing or ID changes. | Use actual intermediate animation. Linear interpolation cannot recover a missed bend. |
| [Import a rig](fx-events.md#check-an-imported-rig) | The sign's tip moved 0.391 mm off its chord around 2.625 s. Two intervals recovered the hit. At 32 intervals the difference from 64 separate sweeps fell to 1.87 µs. A second rig gave 0.013 µs. | Offline mesh probe. The live mixed viewer still needs this input. |
| [Move the GPU mesh](particle-batch.md#move-a-receiver) | D3D12 and Chromium WebGPU on the RTX 4090 passed motion, chain, replacement, replay and reset controls with 130,383 slot comparisons each. The 257 moving triangles, two bounces and 128 translated shear checks passed. | One sweep per tick. Bounded advancement can stop an ambiguous particle. Refreshing 32,768 faces uploads 3,669,984 bytes. The local browser-side packing test ran in Node with a mock queue. Median refit was 3.96 ms versus 45.87 ms to sort again. Neither measures transfer or drawing. |
| [Edit lifetime colour, alpha and size](particle-batch.md#change-size-and-colour-over-life) | The translated shader matched the CPU within 2.39e−7 over 4,369 samples. Both devices passed pixel tests. [Paused edits](../examples/particle-lab/README.md#check-a-live-appearance-edit) preserved the pool. CPU and WebGPU editor runs both reported 540 live particles and 655 hits. | 16 keys and 528 bytes per optional curve. Appearance changes leave collision radius alone. |

Use the [device tests](particle-batch.md#check-both-paths) and [sampling limits](gpu-particles.md#pose-pairs). Particle Lab supplies its own glow and effect graph. Integrated weather, ribbon depth crossings, multiple simultaneous outputs and an independent application with measured costs remain open.

### Reflections and the film

The [water comparison](../examples/last-coal/review/README.md#compare-the-water) uses the grain burn, scattering and heat distortion in both versions. The extra pass belongs to the example. The [dielectric operations](medium.md) take ordinary vectors, a plane and an index ratio. The translated shader passed 42,069 checks, with maximum reflectance error 9.13e−6 and plane error 2.12e−6. Three near-critical float checks reached 0.000809 against double precision. Inverting the ratio and reversing the plane sign each failed the test as intended.

- [x] **Negative controls.** With water off at tick 100 the ordinary camera matched the saved `2ff7767` image exactly on each API. Hidden and repeat pairs were exact. The new water changed 520,437 pixels on Windows at the low angle. The held orbit, gust and cutoff passed on both APIs. The two APIs differed by 0.044 code values on average for the low image, with a maximum of 57.
- [x] **Visible corrections.** Reject the first double highlight from the submerged bed and the second framing that hid the flame behind a stone. Matching the distant paving haze removed bright slivers visible through smoke. The next camera correction kept the nearest foot inside the orbit. Two independent agent reviews of decoded frames preferred the reflection. The dark underside, soft flame edges and persistent crack pattern remain visible. At 15.27 s the reflected tip briefly reaches the edge. These reviews do not establish human approval.
- [x] **Capture.** [Record the film](../examples/last-coal/README.md#record-the-film). Both players replayed all 540 frames at 1672 × 941 after a two-second warmup. Peak frame mean absolute difference was 0.137 codes at frame 193. At that frame 99% of channel differences were within two codes but one pixel reached 147. An independent comparison traced the difference to a fine glowing crack on the front log that stays with the grain across frames 190–195. It is visible in enlarged comparisons. The reflected motion agreed at frame 30 and at the return in frames 459–463. On 8 × 8 block averages all 540 browser frames were closer to the same-index Windows frame than to its neighbours. This checks timing only. Across all frames the mean was 0.064. The largest single difference was 189 at (755, 665) on frame 433. At 15 sampled frames a Lanczos reduction of the 4K native render differed from direct interactive rendering by 1.04–1.67 codes on average. In the lower centre (x 415–1229, y 555–904) the difference reached 2.99 at frame 493. This tests spatial sampling of the same volume. It is not a physical reference. The final camera controls reproduced the native 4K poster, the ordinary shore capture and all 15 WebGPU controls exactly.
- [x] **Distribution.** All 540 native source images at 3840 × 2160 were distinct. Full video and audio decode passed at 4K, 1920 × 1080 and 1600 × 900. Each file contains 18 seconds at 30 Hz with 864,000 samples per channel, −16.0 LUFS, −2.7 dBTP and a 1 LU reduction in mono. The [recording register](../examples/last-coal/audio/sources.json) identifies the source frames, stereo mix and delivered website files. This is a fixed-step export. The 4K capture includes file writes and has no real-time performance claim.

### Timings at interactive resolution

Release build, RTX 4090, driver 616.92, Chromium 160.0.8195.19 on D3D11 and native D3D12. Seed 42, 1672 × 941, 4× MSAA, 256 slots, 60 Hz simulation. Replayed after the camera control change. The tick 420 timing probe changed over 156,000 pixels at the original camera and over 519,000 at the water. Three alternating pairs per API and camera, 60 warm and 360 measured ticks per run with capture off. All times in milliseconds. Ranges give per-run p95. Other percentiles and paired increases show the largest result. Includes simulation and drawing. Excludes compilation, presentation and readback.

| Camera / API | Original GPU p95 | Water GPU mean / p95 / p99 / max | Simulation / display p95 | Submit mean / p95 / p99 / max | Added GPU / submit p95 |
|---|---|---|---|---|---|
| Fire · native | 5.681–5.702 | 6.384 / 6.641–6.678 / 6.982 / 7.096 | 0.506 / 6.148 | 0.144 / 0.209 / 0.245 / 0.351 | 0.976 / 0.030 |
| Fire · web | 7.667–7.916 | 7.948 / 8.582–8.681 / 9.075 / 9.266 | 0.635 / 8.013 | 0.040 / 0.130 / 0.145 / 0.170 | 1.015 / 0.005 |
| Shore · native | 5.023–5.075 | 6.107 / 6.334–6.351 / 6.522 / 6.676 | 0.525 / 5.825 | 0.147 / 0.218 / 0.267 / 0.287 | 1.325 / 0.057 |
| Shore · web | 5.910–6.026 | 7.054 / 7.505–7.579 / 7.902 / 8.214 | 0.610 / 6.923 | 0.039 / 0.130 / 0.145 / 0.180 | 1.669 / 0.015 |

No GPU sample exceeded 16.67 ms across 8,640 measured ticks. No submission or GPU time exceeded 33 ms. The added RGBA16F target costs 48.015 MiB at this size and 253.13 MiB for UHD export. Both builds allocate it even with reflection drawing off for immediate toggles. Reuses depth, adds no per-frame mesh upload. Resource arithmetic excludes driver overhead, cold compilation and presentation images. The UHD path exceeds the interactive incremental allocation goal. Peak residency and sustained moving-camera timing are unqualified.

**Next decision.** A second project must drive the new controls through a real moving receiver, including displacement across the camera, with event parity, depth and upload checks. Keep hardware timing, residency, human visual assessment and the other [V4–V6 requirements](last-coal-plan.md#6-order-of-work) open where unproven. The [film](../examples/last-coal/README.md#record-the-film) uses scripted camera positions and cuts. It does not qualify the P2.3 lens or motion blur.

## Pocket Cosmos

**18 December 2026 · P2.5 and P3.1.** The [in-memory drawing example](drawing.md) uses the stock mesh pipeline. An empty builder and a hand-authored triangle exercise the small cases. The full assembly uses the same headers to make a graduated brass dial and enamel planet. The player default remains the rangefinder. Neither the asset import target nor GPU-driven visibility is qualified by this example.

### Controls

Use the alpha 3 sources based on `5515993` and compare the two paths on the same release build. Set `--orrery` or `?orrery` for repeated indexed instances. Add `--single-draws` or `&single` for individual draws. Reject a missing mark, material change, stale placement after reset, extra instance across a hidden ID, or any mismatch in visible draw coverage. Compare the rangefinder before and after reload. Keep the existing [production budgets](qualification.md). Require the complete matrix before any performance claim. The fallback is the default opaque depth sort.

### CPU checks

`make example` prepares 328 placements in full view. The run encoder produces 28 indexed calls, including a single run of 144 dial marks. Four alternating MSVC Release assembly trials on a Ryzen 9 7900X placed 4,096 quads in 0.471–0.487 ms with shared geometry versus 1.325–1.384 ms with copies. Vertex and index payload alone falls from 1,146,880 to 280 bytes. This excludes capacity, node storage and GPU work. Repeat with `ctest --test-dir out/core -R engine-mesh-tests -V`. See [primitive limits](primitives.md), [path tests](paths.md) and [mesh validation](meshes.md). Rebuild the C++ consumers and shaders together.

### Player comparison

On the RTX 4090, driver 616.92, paired captures initially differed at 36 pixels on D3D12 and 43 in Chromium. The control changed both batching and opaque depth order. Keeping author order in both paths eliminated every differing pixel at the tested poses (1440 × 810 Windows, 1350 × 850 browser). The default front-to-back sort remains available. Changing the order can change the winning surface where depths tie.

The seven-position light sweep with stops, reversals and shadow controls produced 60 identical PNG pairs between the two draw modes across three quality settings (51 WebGPU, nine D3D12). Both modes passed all 37 motion checks. An independent reviewer saw stair-stepping on thin metallic edges, strongest at Low, and jagged shadows on the right of the globe and plinth in both modes. Reproduce in the Balanced light sweep at 1.08 and 1.28 radians. These checks cover a fixed camera, not real-time camera motion. Chromium 160.0.8195.19 submitted 56 indexed calls instead of 656 across two passes, with a largest run of 144. Three paired Windows Balanced trials using `--capture out/frame.png --benchmark` with `--orrery`, then with or without `--single-draws`, used 12 warm and 60 measured frames each. CPU submission p95 in milliseconds was 0.097, 0.098, 0.211 individually and 0.106, 0.075, 0.090 batched. The distributions overlap. These are short diagnostics and do not establish a GPU speedup. Next test occlusion-heavy scenes with 4× MSAA, GPU timestamps and a second application before changing defaults.

## C25 capture and import checks

**18 December 2026 · Experimental.** Three offline tools are available from source. These changes leave the renderer and interactive viewer defaults unchanged. The two trials below used separate local instrumented builds based on `f4a3caa`. They are research results, outside the released controls. All ten Phase 1 and 2 rows remain open.

### Tools to try

- **P1.5** [Inspect slow frames](viewer-review.md#find-the-slowest-frames). The reader checked 330 trials across 24 complete runs and 118,800 measured frames. It refused a legacy trace missing the invalid-write counter. It recovered a WebGPU submission of 13.63 ms and completion of 31.20 ms at index 292 of the third viewer trial. No cause assigned. The full set of debug views, resource reconciliation and known-fault tests remains open.
- **P2.5** [Check a batch](import-report.md#check-several-exports). The 3,684,476-byte ticket flagged animations, skins and morphs. Strict mode returned 2. A batch of 128 inputs with long extension names retained all rejections under the 2 MiB limit. This checks metadata. Decoding, extension fixtures and a validated round trip through two hosts remain open.
- **P2.3** [Export a camera sequence](lens-reference.md#export-a-lens-sequence). MSVC and Emscripten passed the lens and manifest checks including axial projection, jitter signs, pinhole, shutter time and invalid arguments. A capture tool must render and accumulate each supplied sample.

### What changes with focus

The [thin-lens model](https://pbr-book.org/4ed/Cameras_and_Film/Projective_Camera_Models) predicts a change in visibility across the pupil. Use displaced cameras aimed through a common focus plane as the control for a future [screen-space comparison](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/depth-of-field/). Keep focus-dependent magnification in the pinhole control.

On RTX 4090, D3D12 and Chromium WebGPU at 1672×941, 4× MSAA, sample [the ticket](../examples/night-line/README.md#bend-the-ticket) at frame 38. Use 31.26 mm, a 24 mm sensor height, focus 0.26 m, unity gain and no temporal history or jitter. The local test shifted each frustum independently of temporal jitter, resampled the pose and rig under the same lighting, checked matching RGB sample metadata, then averaged the exposed linear channels before the filmic display transform. The complete 180° shutter spans 1/60 s. Each sample needs three measurement draws. These are offline images.

| f/4 trial | Whole-image RMS change in 8-bit codes | p99 | Worst channel |
| --- | ---: | ---: | ---: |
| Fixed time, 32 to 96 samples | 0.677 | 2 | 58 |
| Full shutter, 32 to 64 samples | 0.930 | 3 | 95 |

Both APIs gave the same rounded changes. The maximum difference **between APIs** at 96 fixed samples was 0.165 codes before rounding. Independent review found readable destination and date, soft foreground and visible speckling on the brass. The largest shutter discrepancy lands at (536,302) on that highlight. Compare independent full shutter sequences and inspect foreground leakage before using these as ground truth. Never compare a partial shutter prefix with a complete interval. Point-source, moving fence, focus reversal, motion stability and live cost still need proof.

### Ticket highlight and paper edge

**18 December · P1.4 and P2.3 · Parked.** Reuse the [ticket settings](#what-changes-with-focus) at tick 76 on both APIs, diagnostic builds of `f4a3caa`. At (536,302), sample 8 of 32, zeroing only the last lamp reduced linear red from 19.076 to 0.060. Leave the lamp on. Two halves of a 1,024-sample lens and shutter estimate still differed by up to 35.77 display codes on brass and 6.45 on paper.

Fix time and aperture position at that sample. Compare 4× MSAA with four separately shaded rays and midpoint grids, preserving texture gradients. Going from 16×16 to 32×32 changed peaks by 2.55 and 4.76 codes, above the two-code limit. Against the finer estimate, four rays improved brass RMS from 3.053 to 1.705 but worsened peak paper error from 85.69 to 91.31. Reject the replacement. No timing claim. Revisit [coverage at (1317,347)](roadmap.md#parked-issues) only with a new method or visible gameplay evidence.

### Rejecting mixed samples

A [sampling analysis](https://pbr-book.org/4ed/Sampling_and_Reconstruction/Sampling_Theory) separates a current-frame miss from a history error. Following [adaptive temporal sampling](https://research.nvidia.com/publication/2018-08_adaptive-temporal-antialiasing) and the [TSR history review](https://dev.epicgames.com/documentation/en-us/unreal-engine/temporal-super-resolution-in-unreal-engine), test the cost of discarding history at mixed coverage before adding more samples.

The isolated counter trial rejected history reads and stores when any of four HDR samples differed. Compare nine 6×6 patches at ticks 39–41, 119–121 and 269–271 around (928,454), (555,590) and (646,509) against each API's 64×64 spatial integration. The stock patches replayed exactly. Signed frame-difference error dropped from 36.764 to 32.190 codes on D3D12 and 33.675 to 31.635 on WebGPU. Cross-API image RMS dropped from 12.155 to 1.549, yet both still jumped from 47 to 242 red at 120–121 against 103 at both ticks. **Reject** the change. These patches cannot qualify the full motion route. Next isolate current coverage on that moving highlight and compare against selected extra samples before further reprojection work.

The separate side-shadow trial reassigned 210 pages without increasing the total. Tick 40 improved, but a 23-code step remained at (1160,379) on tick 41 and the ledge hardened. The [receiver-plane approximation](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/cascaded-shadow-maps) on curved paper is suspect. Check the winning blocker per hardware tap against the area control. No speed claims for rejected variants or instrumented captures.

## C23 ticket bend and motion rejection

**P2.4 and P1.4 · 18 December 2026 · Experimental.** [Bend the ticket](../examples/night-line/README.md#bend-the-ticket) in Night Line. Use [the comparison](viewer-review.md#compare-a-surface-correction) for the deliberately difficult five-joint rig. Both use a morph and a skin. Studio and surface correction are opt-in. The viewer stage selects an independent draw. The library takes caller geometry.

### What changes in motion

The paper now curls across the clip and casts a moving shadow on the walnut. Sparse keys increased sampled peak longitudinal stretch from 2.35% to 7.41%. Sampling the arc every tick reduced it to 0.289% at a lift of 50.3 mm. This change to the authored example accounts for most of the visible improvement.

Skinning a normal as a locally rigid vector misses the [spatial gradient of the weights](https://cims.nyu.edu/gcl/papers/EG2014-Lighting.pdf). The optional [CPU pass](../engine/animation/surface.hpp) follows the triangle and vertex stages of [Epic's tangent recomputation](https://dev.epicgames.com/documentation/en-us/unreal-engine/skeletal-mesh-rendering-paths-in-unreal-engine#recomputetangents). It caches rest angles and [UV directions](https://pbr-book.org/4ed/Shapes/Triangle_Meshes), then rebuilds frames after deformation. Preserve artist normals by default. Split shared edges at hard or mirrored seams. Validate normal maps in the target application before opting in.

| Blender 5.1 interior comparison | Worst normal error | Above 0.5° out of 402,325 |
|---|---:|---:|
| Stress, stock transforms | 6.7793° | 159,005 |
| Stress, local least-squares differential with rest correction | 0.6366° | 44 |
| Stress, reconstructed triangles | 0.1146° | 0 |
| Arc, stock transforms | 0.3704° | 0 |
| Arc, reconstructed triangles | 0.2660° | 0 |

Both final GLBs passed Khronos validation with zero errors and warnings. Positions stayed within 0.038 mm. Live and clip bounds and previous positions passed. Recheck the cut edges, tangents, morph-only objects, an unrelated model and an independent active host. These checks cover geometric agreement with Blender. They do not establish glTF conformance.

On the arc at tick 41, enabling the pass changes at most one RGB code in either player. Dark bands beside the serial number move at ticks 39–41. In a copy of `ticket.stage`, change only `shadow -0.07` to `point -0.07`. In the 80 × 130 crop at (1112,340), the shadow changes up to 24 codes. Check the winning blocker against a converged light integral and the serrated cast edge on the board. The full-frame native to browser peak at 41 reaches 71 codes. Independent motion, cross-API differences and [release qualification](qualification.md) remain open.

### Cost of the difficult bend

The isolated viewer used the ticket changes on `d7d0a77`, before the separate Particle Lab merge. RTX 4090, driver 616.92, Chromium 160.0.8195.19, 1672 × 941 at 4× MSAA. The timing entry point reproduced all five untimed probes exactly per variant and API. Reconstructing the surface changed 115,111 native and 115,104 browser pixels at tick 41. Three alternating pairs per API ran 60 warm and 360 measured frames each. Each column gives the worst trial in milliseconds except for explicit GPU bytes.

| API | Frame | GPU p95 / p99 | CPU p95 / p99 | Longest frame | Bytes |
|---|---|---:|---:|---:|---:|
| D3D12 | Stock | 7.287 / 7.494 | 1.621 / 1.838 | 9.40 | 437,837,824 |
| D3D12 | Reconstructed | 7.383 / 7.615 | 1.922 / 2.077 | 9.85 | 437,837,824 |
| WebGPU | Stock | 7.799 / 8.061 | 3.125 / 3.480 | 20.34 | 393,384,880 |
| WebGPU | Reconstructed | 7.864 / 7.995 | 3.365 / 3.610 | 20.93 | 393,384,880 |

All twelve trials met the frame, submission and payload limits. The difference in worst CPU p95 was +0.301 ms native and +0.240 ms in Chromium. The clock log ends about seven seconds early. Keep the earlier 8.595 ms CPU p99 outlier open. This offscreen test excludes presentation and capture. Check the combined revision, display pacing and held-out content before qualifying.

### Why the counter flashes

The six-shadow counter control at `97c2197` uses Studio, a 31.26 mm focal length and no bloom. A four-sample diagnostic and independent float replay traced the history decision. The shipping shader is unchanged.

- At tick 39 near (928,432), the vertical spread across samples is 0.00157 px before storage on both APIs. Half precision rounds it to 0 and 0.01436 px, straddling the 1/128 px test. At tick 40 at (928,454), native blends 43.8% history while the browser loses support and blends none. Red is 232 and 176 against 199 at 64 × 64 offsets with four samples each.
- At tick 270 at (646,509), draws 101 and 102 agree in order. Motion already straddles the threshold before storage at 0.00976 and 0.00611 px. History is 0 and 86.5%. Red is 53 and 229. A preliminary reference near 99 still needs convergence. Extra storage precision alone cannot fix both.
- At ticks 120–121, red jumps from 47 to 242 with zero history. Keep this sampling defect separate. Next compare surface identity and depth correspondence with the [FSR2 reconstruction approach](https://github.com/GPUOpen-Effects/FidelityFX-FSR2/blob/master/src/ffx-fsr2-api/shaders/ffx_fsr2_reconstruct_dilated_velocity_and_previous_depth.h), with history disabled and with converged current-time integration. Keep the original thresholds and the unseen take.

## Grain and motion

**P2.2 · 18 December 2026 · Experimental.** [The Last Coal](../examples/last-coal/README.md) starts a separate flame sheet at exposed grain and carries smoke into the cool light. [Particle Lab](../examples/particle-lab/README.md#add-a-second-burst) now saves connected nodes. These changes follow alpha 3 on main. The release archives are unchanged. Compare the [previous checklist](#particle-lab) before qualifying a feature.

| Capability | Verified in this study | Open |
|---|---|---|
| Moving and skinned CPU receivers | [Two-joint example](fx-events.md#move-a-collision-mesh) on Windows and Wasm, native sanitizer, 400 motion controls. Both players report a hit at 0.329955 of the step and 180.049 m/s. | Chords between poses can miss curved motion. Check the live viewer rig. |
| Static GPU contact | [Optional interaction kernel](particle-batch.md#use-a-larger-receiver), 257 drops on 32,768 triangles per API. CPU translation also matches 4,096 linear sweeps and the tie case. | Moving GPU receivers, overlapping worst cases and a second application. |
| Chained emission | Impact and death on both APIs, 13,107 families in the translated probe. Replay, overflow, pause, recovery and 130,383 slot comparisons pass. | One parent per child, 64 slots per family, eight generations. GPU curve evaluation remains open. |
| Authoring | Typed ports, two linked bursts, undo, duplicate, JSON v1 import and v2 replay, keyboard and mobile checks. Static mesh on WebGPU, moving floor and ribbons through Wasm fallback. | One active simulation, 32 nodes. Depth-tested ribbons, materials, weather and multiple outputs remain open. |
| Volume transport | [Direct and indirect lighting and curved rays](medium.md). The 50,652 shader comparisons differ from double precision by at most 5.93e−8 on the additional channels. | Indirect light is diffuse and local. The screen-space receiver cannot see occluded geometry or caustics. |

### What changed in the fire

Start with the [matched capture commands](../examples/last-coal/review/README.md#compare-the-wood-and-flame) and the [research notes](last-coal-plan.md). The flame tests used the public baseline `f4a3caa` and isolated candidate 7. The example alone owns the wood, flow controls, lighting coefficients and camera.

- **Rejected** the first pass. A violet halo surrounded the diagonal log and the cracks looked uniformly lit. Mask the cooler gas with the same vents that feed the simulation, and reduce the glow on intact fibres.
- **Rejected** a regularly dithered ray and a fixed 0.43-cell step. The former produced a screen pattern. An independent reviewer counted seven red peaks on the left flame shoulder in the latter at row 295, x462–530 in the close-up. [Sampling studies](https://ep.liu.se/ecp/094/008/ecp13094008.pdf#page=2) distinguish this spatial aliasing from random noise. Compare against a 0.072-cell integration of the same fields.
- **Rejected** dense sampling throughout the inner region. It resolved the bands but raised WebGPU p95 by as much as 5.07 ms. Candidate 7 uses the preceding fuel, heat and reaction values to raise the sample rate before reaching a luminous sheet. The pitch spans 0.144 to 0.48 cells. The mean largest channel error on the shoulder fell from 3.32 to 0.43 codes, p99 from 14 to 2, over x465–574, y245–353. Each is compared against a dense render of its own fields.
- **Retained** the original burn as an independent control. The new switches cost no new grid allocation. A second diffuse bounce uses two spare channels at half grid resolution. The browser build needs the matching Wasm interface and shaders. Rebuild and deploy the whole player.

### Cost at the entrance camera

RTX 4090, driver 616.92, Chromium 160.0.8195.19, Windows Release, 1672 × 941, 4× MSAA, seed 42. Each of three rotating orders measured 360 frames after 60 warm frames. Each timing path first captured tick 420 with its switches checked. Timed runs exclude capture. Values below are milliseconds. The original uses both previous optics. The candidate uses all three switches.

| API | Original GPU p95 | New GPU p95 | Largest GPU p99 | Worst GPU frame | Largest paired p95 increase | Max CPU submit p95 / p99 |
|---|---:|---:|---:|---:|---:|---:|
| D3D12 | 3.72–3.75 | 6.00–6.05 | 6.31 | 6.69 | 2.32 | 0.211 / 0.252 |
| WebGPU | 4.42–4.55 | 7.73–7.77 | 8.18 | 8.87 | 3.35 | 0.125 / 0.195 |

No measured GPU frame missed 16.67 ms. The GPU and submission increases passed the 4 ms and 0.5 ms limits. This is one camera on the supported device. Keep P2.2 Experimental pending independent integrated use, moving-view performance, presentation pacing and peak resident memory. Local evidence includes `perf6`, `perf7`, `review4`, `review7`, `dense6cap`, `motion7` and the [batch controls](particle-batch.md#check-both-paths).

### Motion and recovery

- The 27 stills per API include the reverse view at 2.71828 radians. Independent review found no regular bands at the flame shoulder. The camera move in `motion7` and `web7` contains 360 distinct consecutive frames per API. The largest frame mean difference was 0.0753 SDR codes or less at frame 248. The worst p99 was 1 code, with isolated larger differences up to 180 codes at (733, 521) on frame 110. This point lies on a brass rivet. The other 80 pixels of its 9 × 9 patch differ by at most one code per channel. Inspect coverage and moving specular highlights separately.
- Check the small teeth at the tip on frame 176, rapid thinning on 223–224 and a brief flare near (790, 515) on 334. All three are still visible. In eight matched frames, using 0.072-cell steps changed any single channel by at most 11 codes. In the flare region the number of pixels with green at or above 120 went from 64 to 649 to 1,219 to 4, compared with 63, 648, 1,222 and 4 for the dense pass. Revisit the simulation before changing integration again.
- With all three new controls off, all 13 WebGPU captures match the prior sound study exactly. Five native captures match exactly, including the volume-off pair. The other eight differ by at most one code on up to 741 pixels each. The native high control misses exact recovery on 384 pixels. Preserve `base7` and the old reference.
- The translated particle kernel reproduced a missed 0.0001-radius sphere at an edge and vertex on a 10-unit step. Subtracting nearly equal squared distances erased the radius. The new test computes the discriminant from the cross product instead. A separate control places a sliding particle and a larger death child at the floor without counting an impact. Build the [interaction probes](particle-batch.md#check-both-paths) to repeat both. The standalone CMake check used a copy of the engine without examples or scene assets.

## Particle Lab

**P2.2 · 18 December 2026 · Experimental.** This older checklist precedes [Grain and motion](#grain-and-motion). Start with [the editor](../examples/particle-lab/README.md) or use the primitives directly. Controls for the four optics variants are in the [fire review](../examples/last-coal/review/README.md). The [shared gate](qualification.md) remains in force. The disabled reference is the public renderer at `d7d0a77`.

| User task | Checked here | Still open for production |
|---|---|---|
| Hit arbitrary static triangles | [Swept spheres](fx-events.md) pass 1,600 comparisons, face, edge, corner and high-speed misses | Moving and skinned receivers, dense contacts and depth against the active player |
| Trigger another emitter | Seeded impact and death rules, eight generations, minimum speed, drop counters and replay | GPU child queues and broad event graphs |
| Vary size and colour | Up to 16 linear keys, live edits, empty and invalid curves | General key evaluation in GPU simulation |
| Draw a path | [Indexed strips](trails.md) pass expiry, breaks, wrapping, stationary drift and end-on checks | Textured depth-tested strips through crossings, tight bends and reversal in a second host |
| Edit an effect | [Sparks and rain](../examples/particle-lab/README.md), pause, step, touch controls, JSON round-trip and CPU fallback | Other devices, user-defined materials and general graph editing |
| Run a GPU pool | [Batch controls](particle-batch.md) for two backends | Matched workload timing and second live host |
| Light a volume | [Single scattering](medium.md) checked against phase normalization, a slab and shader translation | Moving opaque occlusion, multiple scattering and independent motion review |
| Bend the background | [Weak refraction](medium.md) checked against a linear gradient and foreground depth guard | Strong gradients, silhouettes and production motion checks |

**How to repeat.** Run `make check portable coal site` and the [editor checks](../examples/particle-lab/README.md#run-locally). Run the [batch probes](particle-batch.md#check-both-paths) separately. The Windows CPU test also passed with AddressSanitizer and the same emitter tests ran in Node through Emscripten. An isolated 1,024-particle diagnostic over 128 triangles measured 0.0273–0.0275 ms p95 with contacts and 0.0031–0.0032 ms without them over three pairs of 120 steps. These CPU-only samples had concurrent work. They exclude upload and drawing.

**Controls that caught problems.** Sub-threshold path edits could collapse the previous segment to zero and produce a nonfinite frame. The regression uses X positions 0, 1.1, 0.5 and 0 in units of 100 nm. Preserve the last anchor when refreshing an almost stationary sample. Raw resting contacts can spawn unwanted bursts. Keep counting contacts but apply the caller's speed threshold before child emission. The example uses 0.35 m/s. The translated [medium oracle](medium.md) checked 50,652 inputs. Maximum normalized source error was 2.43×10⁻⁶, absolute bend error 3.27×10⁻¹² and tap-weight error 2.05×10⁻⁶.

**Editor design.** [Reeves](https://graphics.cs.cmu.edu/courses/15-869-F07/Papers/Reeves-1983-PSA.pdf) separates particle birth and evolution. [Particle rules](https://people.cs.uchicago.edu/~jhr/papers/2011/padl-particles.pdf) motivate explicit, repeatable changes. [Unity simulation](https://docs.unity3d.com/ja/6000.0/ScriptReference/ParticleSystem.Simulate.html) exposes restart and fixed steps. [Niagara](https://dev.epicgames.com/documentation/en-us/unreal-engine/editor-ui-reference-for-niagara-effects-in-unreal-engine) keeps a curve tool close to the timeline and preview. The lab uses an editable size graph with keyboard equivalents. Replay the first 120 fixed steps on motion edits, and reuse live state for appearance edits. CPU and GPU birth distributions differ. Keep both modes selectable and do not compare their pictures as identical simulations.

### Hardware checks for Particle Lab and the fire

The tested engine tree is `c33b076fa902197fce88304c934bd669ca40da07`. The trial host was built on `d7d0a77` with the changes in this entry. On an RTX 4090, driver 616.92, both D3D12 and Chromium 160.0.8195.19 on hardware WebGPU passed 130,383 sorted slot comparisons each across 0, 1, 129, 1,024 and 65,536 slots at 30, 60 and 120 Hz. Both probes checked a rendered indirect pixel, velocity-field sampling, a floor collision, loaded records, active cutoff, a reversed camera, restart and drain. These are isolated pool tests. The editor uses a separate draw pipeline. Its GPU preview handles floor contacts. The CPU preview handles swept triangles, ribbons and secondary emission.

The editor recovered the initial CPU frame after switching between rain and sparks, saving and reloading JSON, and switching to the GPU and back. The initial resize callback had cleared a paused preview between drawing and capture on hardware. Keeping an unchanged canvas size fixed that race. The review now rejects an empty frame and checks raw RGBA before and after the first resize. Try a reduced-motion desktop window, then a 390 × 844 phone viewport. The latter is a layout check in desktop Chromium.

From a fresh build of both fire players, run the [optics review](../examples/last-coal/review/README.md) with `--mode all --held-orbit 3.742`. Add `--reference DIR` for the older paired captures. The 1672 × 941 four-sample example used 338,539 triangles and a capacity of 256 motes. Separate endpoint probes at tick 420 confirmed each switch altered the rendered image on each API. Three alternating trials per variant used 60 warm and 360 measured frames each. Recorded ranges below are GPU milliseconds. Timed trials exclude capture. Use the independent native repeat (`--api native --mode timing`) because CPU work overlapped the first native pair of the full run.

| Variant | D3D12 p95 | D3D12 p99 | WebGPU p95 | WebGPU p99 |
|---|---:|---:|---:|---:|
| Original | 3.360–3.387 | 3.517–3.531 | 4.056–4.213 | 4.210–4.360 |
| Scattering | 3.432–3.447 | 3.566–3.672 | 4.105–4.305 | 4.365–4.484 |
| Refraction | 3.430–3.446 | 3.558–3.589 | 4.199–4.328 | 4.368–4.595 |
| Both | 3.489–3.503 | 3.620–3.744 | 4.316–4.322 | 4.396–4.549 |

All 24 selected trials met the frame and CPU submission thresholds. Worst GPU time was 3.916 ms native and 4.790 ms web. CPU submission p95 stayed at or below 0.203 and 0.125 ms respectively. CPU p99 stayed at or below 0.271 and 0.160 ms. No recorded GPU or submission interval exceeded 33 ms. The two comparison batches are `glass02` and `glass03`. Keep the initial `glass01` sweep and the failed fuel-cut comparison separate. There is no new full-resolution texture. Pipeline memory, clock alignment, total peak residency, display pacing and sustained load remain open.

**Regression checks.** Recovery at tick 100 and hidden-mode controls matched exactly on each device. The initial dynamic DXIL branch changed red by one 8-bit code at (754, 231) on the disabled fuel cut. Keeping a dedicated disabled composite restored every native reference in the 13-frame standard replay. The browser also matched all 13. For a cross-API comparison, the largest difference in the tick 100 combined image is 60 codes at (861, 498) against 61 in the original. The combined mean absolute difference is 0.02337 codes. The worst endpoint probe remains 162 codes at (756, 512), against 161 in the original. Investigate the existing edge mismatch before qualifying.

**Independent review.** In both players the upper curls of smoke are easier to distinguish and the part near the wood takes on more warmth. Heat displacement alone is subtle. A pale horizontal streak behind the left branch near (720, 455) in the gust warrants inspection. Thin flame bands, a broad yellow centre and a hard puddle edge on the left remain visible. Reviewers checked gust ticks 123–125 and the raised and held views. Keep both switches opt-in. The next comparison needs an independently rendered background line pattern through hot gas and an opaque foreground edge. Reject any displacement outside the gas or across that edge, then check sustained motion, the second host and full memory costs.

**Raised refraction sweep.** Run the same review with `--plume --out out/plume`. At each tick from 116 to 139 compare the original shimmer to refraction alone at elevation 0.54. The 48 paired comparisons across both APIs changed 44,640–55,982 pixels by more than one code per frame. The worst native difference is 154 red codes at (797, 583) on tick 124, inside a bright detail of the charred wood. The peak web difference is 153 codes. The largest change in the signed difference between consecutive frames is 138 codes at (731, 489) on tick 138 on both APIs. The paving streak occurs in the baseline. The new displacement makes it more conspicuous near (701, 354) on tick 129. Confirm the medium is in front of the affected wood with the depth control above. The sequence covers 0.4 seconds of simulated motion. Capture time is excluded from all performance results.

## P2.2 · Local fire and mixed motion

[The Last Coal](../examples/last-coal/README.md) is a standalone experiment built from source. [Track the study](last-coal-plan.md#6-order-of-work) independently of the [production gate](qualification.md). The reference device is an RTX 4090, Windows D3D12 raster and Chromium hardware WebGPU, 1672 × 941, four samples on opaque geometry.

- **Source and replay.** [The CPU pool](fx-runtime.md) supports caller-defined emitters and bounded bursts independently of the fire example. Its tests cover restart, drain, replay, stale handles and capacity. [The GPU pool](gpu-particles.md) has a separate persistent slot for each spark or flake. The default draw sorts by depth and uses indirect instance counts. A dense control is available. The [browser restart test](../examples/last-coal/review/README.md#restart-in-place) matched every RGB code after changing fuel, camera and wind, at 0, 1, 1,024 and 65,536 ordered slots and 256 dense slots. This checks replay at tick 100. It cannot certify performance at every count.
- **Transport.** The [solver](pyro.md) advects local fuel, heat, soot, reaction progress and velocity. Mode 5 uses bounded quadratic sampling. The trilinear control in mode 4 retains the midpoint trace and rolling flow. Pressure residuals remain measurable. Both modes use eight pressure sweeps. The 64 × 128 × 64 simulation buffers cost 40 MiB before images, particles and geometry.
- **Visual review.** The first high jet clipped the frame and obscured the fuel. A shorter source with more lateral flow exposed the grate and separated the tips. The first independent still review rated the strongest early image 7/10 for flame, 4/10 for smoke and 5/10 for fuel and light. Three blinded frame-sequence reviews of the fifth take on each player gave medians of 6.5 for fire, 6 for smoke, 5 for light and 6 for motion. Both players showed a flat flame edge at 4.5 s and a nearly simultaneous loss of the jets after cutting fuel. The foreground reflection followed the flame. These were agent reviews of decoded frames. They cannot establish human approval or certify playback quality.
- **Reuse.** The [mixed viewer test](fx-runtime.md) exercises one animated ribbon and 256 CPU dust particles together in Night Line. It checks deformation range ownership, particle opacity and cuts independently from the fire. The animated model is a diagnostic fixture.

### Renderer boundary audit

**18 December 2026 · P2.2, baseline 428989f.** The renderer accepts scene and effect data from the caller. The former CPU wood preset, three-segment bindings, spark and ash policy, combustion sources, six-region light extraction and flame shading crossed that boundary. The procedural meshes, scanned surfaces, shot and audio were already local to the example.

| Area | Finding and check |
| --- | --- |
| Scene, assets, materials, animation, world and editor | No bundled models, audio, images or automatic scene loads found in the 190 baseline engine files. Test geometry and the optional diagnostic studio stay separate from runtime targets. Disable testing and the sample when checking a library-only parent. |
| CPU | [Emitter v2](fx-runtime.md) accepts point, line and cylindrical sources, XYZ acceleration and drag. A fresh CMake parent using only the engine copy emitted 24 particles and drained to zero. Test the disabled, overflow, replay and stale-handle cases with `make check`. |
| GPU | [Particle operations](gpu-particles.md) support caller-defined appearance and custom motion. The generic and example shaders both compiled to DXIL, WGSL and CPU. The CPU translations checked ordering to 65,536 slots. [Flow](flow.md) transported four channels one cell across an odd-sized grid with both interpolation modes. |
| Host | [The Last Coal](../examples/last-coal/README.md) defines its burn state, particle motion, collisions, combustion, light extraction, composition and art. The shader bindings and setup for the two players belong to the example. |
| Regression | `node --test tools/boundary.test.mjs` caught all six historical leaks in a replay of the baseline files. It checks files, direct dependencies and known identifiers. Review indirect dependencies and new recipes manually. |

**Device replay.** Rebuild both players, then run `node examples/last-coal/review/run.mjs --mode all --held-orbit 4.137 --out out/coal-check-boundary` with a fresh output folder and the [review prerequisites](../examples/last-coal/review/README.md). The RTX 4090, driver 32.0.16.1692, produced byte-identical PNGs against the sound checkpoint in all 16 checks on each API. The 720 sound cues matched exactly. The median of three detailed GPU p95 times was 3.544 ms on D3D12 and 4.120 ms on Chromium WebGPU. Paired increments were 2.587 and 3.714 ms. No submission stalls. These are regression checks for the example. Cross-API pixel differences from take seven still apply.

**Independent input.** Separate RTX 4090 probes on D3D12 and Chromium WebGPU exercised the standalone kernels without the example shader. Five of seven slots moved from (3, −2, 7) to (3.125, −2, 7) in 125 ms and retained the supplied style. Two stayed disabled. The 9 × 5 × 7 [passive field test](flow.md#check-the-kernels) matched the expected one-cell shift for both modes.

The opt-in API changed on main. Shipped alpha downloads are unchanged. Keep P2.2 Experimental. Recheck moving contacts, trails, weather and an independent GPU host before qualification.

### The Last Coal · sound

**18 December 2026 · P2.2 example on 7bf9e68.** Press **M** in either player for the [live mix](../examples/last-coal/audio/README.md). Press it again for the field recordings alone. The Windows capture now has a stereo soundtrack. No change to the renderer or shaders.

**Listening test.** Two independent AI reviewers compared anonymized 12-second mixes at −18.0 LUFS. Both chose the quieter guitar over the sustained high note. It left the pullback and the lull before the gust easier to hear. Both flagged a wooden knock around 2.7 s. The final edit attenuates that pair of transients. The wind swell at 5.5–6.3 s can sound like passing traffic in isolation. This was an audio comparison, without human listening approval.

**Checks.** Run `make coal coal-web` and the [browser audio test](../examples/last-coal/review/README.md#check-the-live-mix). Hardware Chrome decoded exact 23, 29, 32 and 52 s stereo loops, recovered from two 503s, produced a measurable signal, changed wind and music, suspended, resumed, rewound and closed the mix on video handoff. No MP3 requests preceded the first gesture. A local Windows comparison of 6,528,000 stereo PCM frames to FFmpeg differed by at most one signed 16-bit code after trimming decoder padding. Two XAudio2 device cycles used silent buffers. Decoded samples alone occupy about 24.9 MiB on Windows or 49.8 MiB as browser floats. Playback overhead under load remains unmeasured.

**Recording.** The [source register](../examples/last-coal/audio/sources.json) identifies the seven auditions and five selected recordings. The final 8,064,056-byte MP4 decoded through 360 frames at 1600 × 900. FFmpeg measured −18.1 LUFS and −3.6 dBTP on the 12 s stereo AAC. The compressed video stream SHA-256 stayed `f932029be74b70d5ffa19266524c15e458870ac8a2df90f07f95183bfbe60af0`.

**Sound off.** Repeat `node examples/last-coal/review/run.mjs --mode all --held-orbit 4.137 --out out/coal-check-sound` in a fresh directory. On the RTX 4090, driver 32.0.16.1692, all 16 PNGs per player matched take seven byte for byte. The median of three detailed GPU p95 times was 3.471 ms on D3D12 and 4.144 ms in Chromium 160.0.8195.19. Paired increments over off were 2.511 and 3.740 ms. No submission stalls. The [seventh take](#the-last-coal--seventh-take) still defines the visual issues and next experiment.

### The Last Coal · seventh take

**What changed.** The [surface shader](../examples/last-coal/coal.slang) now keeps the hot part of a crack inside the recessed mesh. Local gas heat, six moving light regions and the cooling reserve drive the glow. A wet film joins the standing water to the scanned stones. The plume carries the smoke boundary with the rising curl. The [fuel bed](../examples/last-coal/bed.slang) lets the two joints burn out separately. The offline CPU checks now live beside the example so a host can copy the engine without their generated headers.

**Matched review.** All three independent agent reviewers preferred the new Windows recording over take six with randomized labels. They saw better smoke motion at 4–5 seconds and a small final flame around 11.1 seconds. Median scores for the new sequence were 6 for flame, 7 for smoke, 5 for contact light and 7 for motion. Two preferred the finer flame edges of the earlier take. Nobody judged either sequence to be real footage. The reviews used decoded frames and consecutive samples, without human playback approval.

**Remaining defect.** At frame 249 the thin curl on the left shows bands. An isolated full-step interleaved gradient offset changed these to diagonal dots. Scrambling strata over groups of four rays left conspicuous grain. Stronger fine folds did not fix the sampling error. Keep these trials out of the player. Next compare integration over the length of a step against a much finer reference, then inspect the light on the cut ends and inner rim.

**RTX 4090, same protocol as take six.** All four optical controls, fresh repeats and hidden versus off matched exactly on both players. Browser restart repeated at tick 100 for all five pool configurations. Detailed simulation and display times below use the worst p95 of three runs. No measured GPU or submission time exceeded 33 ms in 6,480 frames.

| Player | Detailed GPU p95 / p99 | Simulation p95 | Display p95 | Submit p95 / p99 | Added GPU / submit p95 |
| --- | --- | --- | --- | --- | --- |
| Windows | 3.335 / 3.495 | 0.499 | 2.826 | 0.263 / 0.297 | 2.377 / 0.088 |
| Chromium | 4.232 / 4.431 | 0.874 | 3.578 | 0.125 / 0.150 | 3.634 / 0.060 |

The browser off cost rose from 0.369–0.378 to 0.598–0.633 ms as the surface pass changed. The full detailed view also cost more. The lower paired difference alone does not establish a speedup. Memory residency is still unmeasured.

**Agreement.** At the standard view the maximum RGB difference was 61 at (861, 498). The 4.137 radian view reached 100 at (899, 526). The p99 difference was one code in each. Across 27 matched frames from the recorded orbit the mean channel error was 0.042 codes. The worst was 163 red codes at (830, 494) in frame 30. Isolate that fuel edge before claiming parity.

**Web example.** The updated poster uses frame 54 at 93,564 bytes. The recording is 7,699,749 bytes. It decoded through 360 frames at 1600 × 900 and 30 fps. Both source recordings also decoded through 360 frames at 1672 × 941.

### The Last Coal · sixth take

**Optical controls.** All 1,573,352 pixels matched the expected RGB values on each player. Clear and absorbing slabs returned (153, 102, 64) and (83, 51, 27). The two-layer filter and the opaque blocker returned (93, 62, 39) and (6, 14, 25). Hidden and disabled matched exactly. The detailed and off captures each repeated exactly on their own player. Changing wind, fuel or interpolation changed the image.

**Cost in milliseconds.** Three rotated trials of detailed, linear and off per player, each with 60 warm and 360 measured frames. These are the worst percentiles across trials and the largest paired differences of percentiles. GPU time sums passes per frame. Submission excludes presentation, startup and readback. None of the 6,480 measured frames crossed 33 ms on either timer.

| Player | Detailed GPU p95 / p99 | Simulation p95 | Display p95 | Submit p95 / p99 | Added GPU / submit p95 |
| --- | --- | --- | --- | --- | --- |
| Windows | 3.235 / 3.368 | 0.497 | 2.729 | 0.202 / 0.259 | 2.289 / 0.122 |
| Chromium | 4.092 / 4.186 | 0.855 | 3.403 | 0.125 / 0.150 | 3.716 / 0.060 |

Skipping empty blocks reproduced the matched still but left a 4.57 ms added browser cost. Sharing optical depth between the primary view and water in the retired velocity buffer brought this take under the 4 ms target. The explicit mesh, textures, simulation and one set of display buffers total about 136.65 MiB before particle buffers, additional presentation images and staging. Peak residency and the incremental memory limit remain unverified.

**Cross-player differences.** Mean absolute RGB error was 0.025 codes at the standard angle and 0.029 at a separate 4.137 radian view. Both p99 values were one code. Bright fuel edges still differ. The largest red channel differences were 105 at (817, 603) and 107 at (896, 573). This fails exact agreement across players.

**Review.** Three new blind sequence reviews tied the players at median scores of 7.3 for flame, 6 for smoke, 5 for contact light and 6.7 for motion. Separating fuel reserves improved the falling flame. The front log still has a bright straight groove, the smoke column narrows too evenly at 4–5 seconds and the last roots still go dark too close together. Inspect the left flame at 8.1 seconds for stripes. The next comparison needs irregular glowing fractures, local light response and a less confined plume. This remains an experimental tutorial.

**Web delivery.** The home page requested only the 98,184-byte poster for this example. The local reduced-motion browser visit reached the paused view at tick 100 in 691 ms, then 589 ms on re-entry, with 5,873,282 resource bytes each time. These two localhost observations exclude internet latency. Play, stepping, fuel, wind, camera changes, quality, restart, the recording and the tutorial were checked. The optional 8,154,159-byte Windows recording decoded through all 360 frames at 1600 × 900 and 30 fps. It uses take six with a 1672 × 941 source and frame 58 for the poster.

The roadmap remains Experimental. A responsive example cannot certify the full particle scale, ordered transparency, trails, weather, the rest of Phase 2 or the independent consumer. Keep disabled controls, stable IDs and the [review procedure](../examples/last-coal/review/README.md) with the next attempt.

## 18 December 2026

**Baseline** · Public a431ea6, Windows, RTX 4090, driver 616.92. Built the unchanged model viewer in separate Release directories on both D3D12 and Emscripten. Both viewer CPU suites passed. Preserve the existing single-frame configuration, the rangefinder and the same camera pose for disabled comparisons. The website flights use custom shader passes and are outside this comparison.

The work below covers the first two phases. All production decisions remain open until the combined release gate passes.

## Night Line and model viewer

The [stage tutorial](../examples/night-line/README.md) runs on the stock pipeline. The comparison target is the renderer, with scene-specific behaviour isolated in the example. Work in progress on top of a431ea6 uses local build fingerprints below. All rows still require independent held-out motion, unchanged disabled paths, a second application and the release gate on one revision.

| Row | What runs | Open check |
|---|---|---|
| P1.1 | Neutral and optional filmic transforms, balance, contrast, saturation. Grey ramp and history tests. | 35 diagnostic colours passed on each API. Check calibrated assets in the complete pipeline and compare a second highlight transform. |
| P1.2 | Optional pre-display 5 by 5 filter. An earlier sparse kernel missed neighbours. | Both GPU probes reproduce the [energy failure](finish-oracle.md). Compare prefiltered highlights, pyramid and scaling controls. |
| P1.3 | [Four live presets](quality-plan.md) in both players. | Reference convergence, forced allocation failure and quality under motion. |
| P1.4 | Studio selects temporal sampling. Stage selects four-sample photometric rendering. | Resolve the [stationary flash](#isolate-a-stationary-flash) and [coverage and history errors](#c13-coverage-and-frame-comparison) against a converged motion control. |
| P1.5 | Five inspector layers, [paired frame comparison](viewer-review.md#find-a-one-frame-flash) and [queue trace](viewer-review.md#locate-a-browser-submission-spike). | Surface, shadow, complexity, overdraw and mip layers, counters and full profiling UI. |
| P2.1 | Clipped, mipmapped 07 plate with receiver coverage checks. | Layered normals, roughness, animated receivers and a projection oracle. |
| P2.2 | Seeded CPU motes with a 64 KiB dynamic vertex tail. | GPU alternative, depth fades, wind, trails and density sweep. |
| P2.3 | Focal length, sensor height, EV, [camera moves, cuts and stills](optics.md#stage-camera-takes). | Compare blur and focus moves against the [lens reference](lens-reference.md). Check shutter integration and unseen motion. |
| P2.4 | [Mixed stage and clip playback](playback.md), cuts, 250 ms crossfades [clip bounds](#c18-counter-motion) and [offline skinning checks](#c20-counter-lighting-and-motion). | Compare a real mixed rig with independent sampling, contact shadows, velocities and unseen motion. |
| P2.5 | Blender export, local pack compilation, browser GLB report and failure handling. | Full extension matrix and round trips. Unsupported formats remain listed in the [viewer](../examples/model-viewer/README.md). |

### First performance checkpoint

Night Line revision 3, 15 local lights without local shadows, clock, label and motes. Pack SHA-256 `2bf1787c09c394b0a3035dbb9353cc96407a46cdb336824544444d97ce36dcbc`, instrumented build `fe3ff82eace7f48194ebf64b6de5872f24e55c9f34c33080fec19b5f65d1882f`. An isolated host called the viewer draw path at 1672 by 941 with four samples on both APIs. The actual controls were checked through the timed entry point before each batch. Each of four variants ran three alternating trials of 60 warmup and 360 measured frames. Captures were separate. These are worst trial percentiles for Studio with the default finish. They exclude UI, presentation and cold start.

| RTX 4090 | GPU p95 / p99 ms | Submit p95 / p99 ms | Explicit bytes |
|---|---|---|---|
| D3D12 | 1.656 / 1.779 | 0.285 / 0.352 | 330162176 |
| Chromium WebGPU | 2.425 / 2.490 | 0.390 / 0.540 | 300507920 |

Independent review found unreadable shadow detail, repeated shutters, bright sign glare, ambiguous lamp silhouettes and aliased text. The sRGB export was already corrected in revision 2. The next iteration separated lamps, moved the hidden decal, built out the central desk behind the grille and added six shadow lights. Initial allocation of 144 pages silently fell back for 36 requests. Each cube face needs a coarse page in addition to the four detailed pages. Test 180 pages against the same no-fallback requirement. The timings above do not cover this change.

### C7 · Six shadowed lamps

**Decision.** The warmed timing check passed on this set. Motion failed independent review. The rows stay experimental or in progress. Reproduce the timing and sign route with the [review guide](viewer-review.md). C7 source manifest SHA-256 `8df5761700fd374556cac6ab62da3c8d27b417d62401fcac55b42ce06f96e289`, pack `0ebe11d6f88cea724b5f0edcea3978ba4d0ab4f366889b3e39e3c2d67a375a28`, stage `5f035cfefd37c7afcec90da262575d50931e0ba690fd3f45fa03dd84a91e8e69`. Three clean Blender 5.1 builds produced the same pack after quantizing evaluated export UVs. The authoring mesh remains editable.

We raised the page pool to 180 for six local emitters. The driver requires zero fallback in the active stage. Rejected earlier runs included a missing WebGPU pass label and a stale source build. The driver checks source digests, the actual camera, time and lighting, and the matching clean and instrumented frame before timing. Short readback checks reached 4.985 ms CPU p95. They are separate from steady submission.

**Timing.** Windows RTX 4090, driver 616.92, Chromium 160.0.8195.19. 1672 × 941, four samples. The orbit used three trials per variant with alternating order, 60 warmup and 360 measured frames per trial. All 24 timed trials passed their numerical gates. Worst trial percentiles for the ordinary Studio toggle (`viewer`) follow. Setup ranges include all four variants.

| Backend | GPU p95 / p99 ms | Submit p95 / p99 ms | Explicit bytes | Setup ms |
|---|---|---|---|---|
| D3D12 | 5.387 / 5.433 | 0.415 / 0.484 | 398385152 | 310–368 |
| Hardware WebGPU | 6.685 / 6.816 | 0.565 / 0.680 | 354081740 | 827–906 |

Relative to the temporal-only control, the largest paired GPU p95 increases for the ordinary and warmer finishes were 0.210 and 0.238 ms on D3D12, 0.328 and 0.262 ms on WebGPU. The maximum measured wall interval was 11.415 ms. This serialized test excludes interactive pacing, browser UI and capture. It does not characterize other scenes or GPUs.

**Motion.** A reviewer found that bulbs followed the sample pattern. The opening 45 frames of the 120-frame [marquee move](../examples/night-line/marquee.json) showed the following residual span in pixels over 15 bulbs. The same route now serves as a regression. The original pack (`dd92ddbee3451`) and the stabilized export have identical mesh positions. Repeating C7 with the original pack reproduced both spans to four decimals.

| Current-frame reconstruction | D3D12 X / Y | WebGPU X / Y |
|---|---|---|
| C5 uncorrected | 0.943 / 0.877 | 0.943 / 0.877 |
| C6 bilinear | 0.213 / 0.205 | 0.203 / 0.211 |
| C7 [clamped cubic](optics.md#jitter-compensation) | 0.180 / 0.192 | 0.173 / 0.192 |

At tick 29 the upper brass rim of the right lamp at (1517,141) still changes to RGB (242,166,121) on D3D12 versus (19,17,8) on WebGPU. The flash existed before the change. Compare reversed depth and log the winning face, depth and colour per sample. At (463,724) ticks 81 and 83 show dust particle 211 crossing the grille. Freeze moving content in the return-pose control. Follow with a supersampled comparison and a new blind route.

**Other checks.** With Studio off the 1440 × 810 rangefinder RGB matched a431ea6 exactly on each API. Browser Studio on then off also restored the image exactly. Both viewers exercised the staged camera and separate ribbon rig. The browser accepted the hall GLB, exported its import report and retained the previous scene on invalid data. Viewer CPU tests passed on Windows and Wasm. A separate planner sweep checked 77,760 combinations. The [colour and bloom checker](finish-oracle.md) passed its CPU tests. Its model predicts that 28 of 32 bloom phases fail the energy gate, up to 16.88% high. See the subsequent paired GPU comparison below.

### C9 · Live settings, depth precision and a paired diagnostic

**Scope.** The [preset selector](quality-plan.md) ships in source builds of the viewer. The normal camera keeps its Balanced default. A stage selects reversed D32 for the scene pass, preserving the CPU camera and shadow projections. The optional [grade](finish.md) and filter are unchanged from f60eef4. All ten Phase 1 and 2 rows have an experimental implementation. None has production sign-off.

**Preset checks.** Captured the camera and Night Line on D3D12 at 960 × 540, 1440 × 810 and 2048 × 1152, with Cinematic at the last resolution. The stage High and Cinematic PNGs match exactly as expected. In Chromium both scenes switched through keys 1, 2, 3, 4, 5 and 2, resized from 1672 × 941 to 430 × 860 and back, and returned from flight. The camera switched from one to four samples at Cinematic. The stage retained four. Reference remained unavailable. An early server rejected the new quality module. The corrected allowlist serves it and has a test. Keep an induced device allocation failure and offline convergence open.

**Motion.** An isolated control changed only staged depth. It removed the tick 29 upper rim flash. The five-frame spot check improved, so we repeated all 120 frames on both players. Across 188,802,240 pixel observations the count with any channel differing by more than 64 codes between APIs fell from 2,736 to 2,046. Global RGB RMS fell from 0.442 to 0.390 code. The new viewer reproduced every corrected frame byte for byte on each API. This is a regression comparison on a known route. Frame 107 at (493,528) still has a red-channel disagreement of 209. Log the winning primitive, face orientation, depth and radiance per sample on frames 106–108. Depth precision alone has not established which primitive won. The [motion tool](motion-review.md) checks image digests and distinguishes the 37 exact camera returns from adjacent views. Moving dust, clock time, history and light lists can change on return.

**Colour and bloom.** The [D3D12](../examples/model-viewer/finish-probe/native.md) and [WebGPU](../examples/model-viewer/finish-probe/README.md) probes reused the published shader functions. Each verified all four sample IDs at 25,536 pixels. Both passed 35 swatches and both failed 28 of 32 bloom phases with peak energy error 16.883%. The opt-in paired numerical test fails on these files. Each probe writes the same colour into four lanes. This isolates the nonlinear filter after fractional coverage has already been averaged. It does not measure real geometric subpixel coverage or swap-chain conversion.

An offline alternative estimated a compact source from a pixel plus absolute horizontal, vertical and mixed neighbour differences. It recovered a translated one-pixel emitter, but a two-by-two emitter at linear intensity 8 reached 57.42% energy error on an eighth-pixel grid. Rejected. The next comparison needs the bright contribution before spatial integration, a linear scatter control and larger emitters. Track both the [analytical response](finish-oracle.md) and the existing post-coverage defect. Preserve constant fields. Compare the spatial response described by [Spencer et al.](https://www.froyok.fr/blog/2021-12-ue4-custom-bloom/resources/papers/physically-based_glare_effects_for_digital_images.pdf) with [Epic’s convolution approach](https://dev.epicgames.com/documentation/en-us/unreal-engine/bloom-in-unreal-engine) and the [Filament downsample](https://github.com/google/filament/blob/main/filament/src/materials/bloom/bloomDownsample.mat). The current filter still requires hardware verification after a correction.

**Recovery.** On Windows, both the camera and stage switched through 1–5, returned to Balanced and handled three size changes in a live window. A separate copy without `physical-resolve4-ps.dxil` reported Cinematic → High on the rangefinder. Its PNG matched High exactly. The stage refused to render without the required program. With Studio off both standard rangefinder images again matched a431ea6 exactly on their respective APIs. The web toggle restored the original. The native ribbon at 0 and 2 seconds matched exactly and differed at 1 second. Chromium passed pause, step, rewind, import report and failed-load recovery checks.

**C9 timing.** Use the [review commands](viewer-review.md) with the C7 pack and stage. Both players reported source manifest SHA-256 `fd4113bc4c568bf122a99cefd4eb45e78463d0d835f0d45f82d0320f6c7acddd`. The same 4090, browser, resolution, four samples and alternating trial protocol apply. All 24 warmed trials passed the numerical budgets. Worst trial percentiles for the ordinary Studio look follow.

| Backend | GPU p95 / p99 ms | Submit p95 / p99 ms | Explicit bytes | Setup ms |
|---|---|---|---|---|
| D3D12 | 5.200 / 5.260 | 0.373 / 0.491 | 398385152 | 308–392 |
| Hardware WebGPU | 6.357 / 6.488 | 0.570 / 0.650 | 354081740 | 850–897 |

The ordinary and warm grades added at most 0.249 and 0.237 ms GPU p95 on D3D12 and 0.263 ms each on WebGPU relative to temporal only. The longest measured interval was 11.38 ms. Short instrumented readback checks reached 5.38 ms CPU p95 on WebGPU. Keep those separate. These are serialized 1672 × 941 draws on a single workload. They do not measure display pacing, certify each resolution preset, or establish a speedup over C7. A real-time preset and a grade in the timing matrix are independent choices.

### C10 · Recessed sign joint

**Independent motion review.** On 97194f5 the new [fanlight route](../examples/night-line/fanlight.json) completed 120 frames on each player with 59 exact return poses. History reset at ticks 0 and 67. The reviewer found blue sky through the joint above the enamel at ticks 67–74. Across the sequence, 2,052 pixels differed by more than 64 RGB codes in at least one channel between APIs. At tick 85, (1259,545) above the right grille read (48,34,26) on D3D12 versus (243,186,146) on WebGPU. The two players agreed at that point on both adjacent frames. The history diagnostic changed from red to green across APIs while displayed depth and motion looked the same. Those views quantize the underlying values. They cannot establish the cause.

**Geometry correction.** The top of the enamel at 3.1395 m left a 6 mm opening below the cap. Added a recessed packing strip and a second 1 mm strip between the stacked mouldings in the [Blender source](../examples/night-line/station.py). No shader or camera changes. An independent rebuild reproduced pack SHA-256 `25678c6d172295934c48bb0545846b432113d779cbd6470d001b8ba7af5a86f3`. On both APIs the three probes at y = 326, x = 541, 632 and 950 on tick 72 changed from blue values of 173, 174 and 172 to 10, 9 and 9 respectively. Use the [capture commands](viewer-review.md) to repeat this test. Preserve the 97194f5 pack separately when rebuilding.

**C10 timing.** The new pack used the same C9 source manifest, stage, GPU, drivers, resolution and trial protocol. All 24 warmed orbit trials passed their numerical limits. Each of the eight timing reports passed validation. Worst trial percentiles for the ordinary Studio look and setup ranges over all looks follow.

| Backend | GPU p95 / p99 ms | Submit p95 / p99 ms | Explicit bytes | Setup ms |
|---|---|---|---|---|
| D3D12 | 5.109 / 5.196 | 0.360 / 0.434 | 398385152 | 315–399 |
| Hardware WebGPU | 6.423 / 6.423 | 0.550 / 0.650 | 354098668 | 834–894 |

Relative to temporal only, the ordinary and warmer finishes added at most 0.231 and 0.249 ms GPU p95 on D3D12 and 0.262 and 0.328 ms on WebGPU. The longest interval was 13.56 ms. Preflight with readbacks reached 5.065 ms CPU p95. These serialized tests leave interactive pacing and other workloads open.

**Retest.** The independent reviewer found the joint closed on approach (67–74) and return (112–119) on both players. All four sampled rays at (541,326) on tick 72 hit the new steel strip. Both players repeated the same 120 poses and reset history only at 0 and 67. The seven rangefinder control PNGs from the native preset sweep and Chromium start, resize and Cinematic checks matched C9 byte for byte. Offline Reference remains unavailable.

**Motion still fails.** The corrected pair has 2,059 observations over 64 codes, up from 2,052. Ten crossed above the threshold and three fell below or onto it. An independent count using the inclusive 64 bucket gives 2,138 versus 2,130. The strict comparison uses the inclusive 65 bucket. The worst pixel at tick 85 is unchanged. The left lamp at tick 58, (504,190) also still differs by 181 red codes. Before changing history rejection, capture the pre-history radiance, projected coordinates, four previous depths, depth margins and bilinear weights at these points and unblocked neighbours, including the two adjacent ticks. Identify the first differing input or comparison. Keep this route for regression and withhold a fresh route for independent review.

### C11 · Match the lens and isolate highlight instability

**Player change.** The [viewer lens](optics.md) now evaluates the focal ratio and arctangent in double precision before rounding to float. At 31.26 mm on a 24 mm sensor, a3b3b0c reported 0.733061135 radians natively and 0.733061194 in Chromium. On the [fanlight and marquee paths](viewer-review.md), 172 of 240 eye positions differed. The corrected builds agreed on all recorded fields of view, eyes, forward vectors and light directions. The 240 native frames matched C10 byte for byte. The seven rangefinder control PNGs were unchanged. Both viewers passed the preset checks. No history or bloom shader change shipped.

**Two known paths.** Used the C10 pack and stage for every pair on the same RTX 4090, 1672 × 941, four samples, ordinary Studio finish. Count each pixel once per frame if any RGB channel differs by more than 64 codes between APIs. Parentheses give the largest difference. Repeated the full C10 marquee capture because C9 used an older pack. Each row is a separate build against a3b3b0c. Both APIs matched the listed source manifest prefix for each build.

| Build | Fanlight | Marquee | Decision |
|---|---|---|---|
| C10 `fd4113bc4c56` | 2,059 (195) | 2,057 (209) | Control |
| A · RGB agreement `7e3118ea2173` | 169 (169) | 144 (190) | Reject |
| B · Perceptual clipping `6b77d0fa680a` | 168 (169) | 140 (191) | Reject |
| C11 · Lens only `ca59d697cd3e` | 1,575 (195) | 1,866 (209) | Keep camera correction. P1.4 stays open. |

**First differing decision.** Two isolated shader probes recorded 32-bit intermediates in a strip at the top of the display. They affected rows through 52, away from the inspected patches. The sampled RGB neighbourhoods matched the ordinary controls. At fanlight tick 84, (1253,543), the maximum difference between motion samples was 0.008974 px on D3D12 versus 0.007179 px on WebGPU. The 1/128 px test cleared stored depth on D3D12. At tick 85, (1259,545), both started at linear red 0.003704. Bilinear support was 0.5174 versus 1.0, resulting in zero versus 0.6741 history weight. At tick 57, (503,190), the lamp differed in the opposite direction, 0.007175 versus 0.008571 px. A CPU replay matched all 216 depth-validity and 432 history-use decisions. This explains the switches in those probes. It leaves the source of the motion rounding difference open.

**Rejected filters.** A multiplied feedback by squared RGB agreement after clipping. B used exposure-scaled Reinhard compression before YCoCg variance clipping and reduced trust on large disagreements. Both preserved the motion and depth thresholds. See the [TAA survey](https://doi.org/10.1111/cgf.14018), [Playdead feedback](https://github.com/playdeadgames/temporal/blob/master/Assets/Shaders/TemporalReprojection.shader) and [FSR2 accumulation](https://github.com/GPUOpen-Effects/FidelityFX-FSR2/blob/master/src/ffx-fsr2-api/shaders/ffx_fsr2_accumulate.h). Both removed the three targeted API splits at fanlight 58 and 85 and marquee 107. Both still failed at fanlight 50 (857,514) and marquee 19 (1497,150). Independent review found more shimmer on moving grille slats, especially with A. For the close marquee section, tracked red contrast step RMS on D3D12 across 27 bars rose from 4.48 to 6.91 with A and 5.16 with B.

**Current-time reference.** Held the scene at each selected tick and drew 8 × 8 and 16 × 16 midpoint grids of single-sample photometric projections per pixel at the original viewport. Recorded linear half-float RGB and sample indices in an isolated history target without feedback, recentering, grading or bloom. Averaged in double precision before applying the standard display transform. A pilot set the reference sample count after pipeline creation and failed its output index check. Discarded it. A constant-folded control also gave a different WebGPU lens, so both controls were rebuilt with runtime lens inputs. Verified matching submitted poses per API before comparison.

For each centre, use a 16 × 16 patch and ticks t−1, t, t+1. Divide the RMS of signed RGB frame-step errors by that of unjittered four-sample raster. The gate requires ≤0.70. Each entry below gives D3D12 / WebGPU against the 16 × 16 grid. The zero-feedback column keeps jitter and reconstruction. These experiments used the original per-API lens, separate from the C11 correction.

| Centre | Zero feedback | C10 | A | B |
|---|---|---|---|---|
| Fanlight 58 (504,190) | 1.52 / 1.52 | 1.81 / 1.77 | 1.53 / 1.53 | 1.52 / 1.52 |
| Fanlight 85 (1259,545) | 2.20 / 2.20 | 2.81 / 3.04 | 2.20 / 2.21 | 2.24 / 2.25 |
| Marquee 29 (1517,141) | 1.36 / 1.36 | 1.50 / 1.50 | 1.36 / 1.36 | 1.38 / 1.38 |
| Marquee 107 (493,528) | 2.76 / 2.76 | 3.65 / 3.17 | 2.76 / 2.76 | 2.81 / 2.81 |

The same decisions held against the 8 × 8 grid. The lamp patch still moved by up to 158 codes between reference grids. Do not claim convergence. The no-feedback control also failed. Stop tuning history weights and examine the actual sampling footprint, the current-frame filter and the edges that need more samples. Compare [adaptive sampling](https://research.nvidia.com/publication/2018-08_adaptive-temporal-antialiasing) and [the DirectX sample](https://learn.microsoft.com/en-us/samples/microsoft/xbox-gdk-samples/temporalantialiasing/). Refine the reference before full-route and independent motion review.

**Bloom design.** The [CPU coverage probe](finish-oracle.md#why-sample-coverage-matters) reproduces the 16.88% half-pixel excess. Applying the curve before averaging the four samples recovers the integrated energy of translated 1 px and 2 px squares in this experiment. A 0.375 px square missed every sample at 30 of 64 positions. Keep the original hardware failure. Next compare actual subpixel emitter geometry with independently varied coverage, transparency and radiance. Check each sample before filtering and use an area reference for non-integer sizes.

**C11 timing.** All 168 build inputs per API matched the viewer source under review. The same 4090, browser, C10 stage, 1672 × 941 four-sample orbit and alternating 60 warmup / 360 measured protocol apply. All 24 warmed trials passed the numerical budgets. All eight timing manifests validated. Worst trial percentiles for the ordinary Studio look and setup ranges over all looks follow.

| Backend | GPU p95 / p99 ms | Submit p95 / p99 ms | Explicit bytes | Setup ms |
|---|---|---|---|---|
| D3D12 | 5.106 / 5.154 | 0.342 / 0.379 | 398385152 | 307–405 |
| Hardware WebGPU | 6.423 / 6.554 | 0.560 / 0.655 | 354098668 | 840–900 |

The ordinary and warmer finishes added at most 0.237 and 0.238 ms GPU p95 on D3D12 and 0.328 and 0.262 ms on WebGPU relative to temporal only. The longest interval was 11.205 ms. Separate preflight readbacks reached 5.075 ms CPU p95. No timing claim for A or B, display pacing or the reference instrument. Both roadmap phases remain Experimental.

### C12 camera takes and luggage

**Path to the player.** Build [Night Line](../examples/night-line/README.md#play-the-ten-second-take) from source. **T** plays an opt-in ten-second take in the viewer on Windows and WebGPU. The default stage still opens in orbit. Press **P** to pause, **J/L** to step, **K** to replay and **T** to leave. Frame 96 looks at the case. Frame 97 cuts to the clock. Frame 193 cuts to the hall. The temporal history is invalidated even if a display update jumps past a cut. The [stage format](optics.md#stage-camera-takes) is example code. The render library has no new dependency or scene-specific logic.

**P2.3.** Orbit-relative framing cannot reach the case while keeping the same lens. The new path interpolates eye and target in metres and keeps the clipping planes fixed for the take. It checks the entire direction segment for a zero or nearly vertical look. A shot index distinguishes a cut from a quick move. A separate playback clock drives animated objects and pauses for inspection. Review caught a step from 96.75 to 98 and different time clamps at 15 fps. Both now use active elapsed time and step to the adjacent integer. The CPU suite exercises the fractional boundary, rejected segments, large coordinates, rollback, exact cuts and reversals. The independent JS [measurement route](viewer-review.md#capture-the-railway-hall) recomputes the camera, checks the active mode and requires an automatic reset on each cut.

**P2.1 and P2.5.** The opening exposed a leather joint crossing the 07 plate. The 17 × 9 cm plate now spans 71–161 mm above the floor, with 17 mm above the lower welt and 19 mm to the next joint. A conservative check on both exported GLBs found six potentially intersecting triangles on the previous case and none on the new one. For each static triangle whose X range overlaps the plate and whose front reaches Z = 2.0061 m, test its Y range against the plate. The nearest new interval clears by 17 mm. The example samples the lettering four times per texel at 512 × 256 before building linear-light mips. In Blender both cases gained strap stitching, latch plates, hinge barrels, lever hardware, corner fittings, feet and shaped leather grips. Built on Blender 5.1, the pack contains 551113 vertices, 334344 triangles and 92 source draws. Known-route review found the first ending cropped the case number and both side boards. The wider ending includes the case, lit 07, route map and departures together. The clock surround and lamps still read as stylized. The straps and corner plates need further close-up work. Moving receivers, layered materials and an independent projection check remain open.

**Controls.** The first framing passed all 24 warmed trials. For the ordinary Studio finish, worst GPU p95 was 4.722 ms on D3D12 and 5.898 ms on WebGPU. The long capture driver kept all decoded RGBA images for a pass at once, over 3.7 GB for 601 frames. It now stores digests and keeps the PNGs on disk. Only preflight retains the small image pairs it compares. The revised composition and driver were tested together below.

**Revised take.** RTX 4090, Windows D3D12 and Chromium 160.0.8195.19 hardware WebGPU, 1672 × 941, four samples. The shared engine tree is `85dff95`. SHA-256 prefixes for the pack, stage, timed route and native build manifest are `0f4eeca0bef4`, `729674de10c9`, `874cf8e7e318` and `294c57ec2b3f`. Both source manifests matched all 170 inputs. Use [the review commands](viewer-review.md#capture-the-railway-hall) with `--route take`. Timed ticks 60–419 include both cuts. Each of four variants completed three alternating trials per API after 60 warmup ticks per trial. All 24 warmed trials passed the numerical budgets and all eight manifests validated. Worst trial percentiles for the ordinary Studio look follow, with setup ranges across all variants.

| Backend | GPU p95 / p99 ms | Submit p95 / p99 ms | Explicit bytes | Setup ms |
|---|---|---|---|---|
| D3D12 | 4.673 / 5.035 | 0.339 / 0.426 | 403234816 | 324–340 |
| WebGPU | 5.964 / 6.291 | 0.570 / 0.715 | 358857580 | 856–881 |

The two graded looks added at most 0.241 ms on Windows and 0.328 ms on WebGPU relative to temporal only. The longest measured interval was 10.99 ms. Separate preflight readbacks reached 5.17 ms CPU p95. All 18 temporal trials reset only on ticks 0, 194 and 386. These are synchronized measurements, excluding display pacing, setup and readbacks. The earlier orbit and the new take have different content and motion. Their costs cannot measure a speedup.

Seven CPU suites passed per player. Thirteen invalid stage and command cases failed without producing a PNG. Both interactive players crossed the first cut forward and back, held the camera for flight, resumed and returned to orbit. The default stage has no active camera track until requested. P1.2 and P1.4 retain the earlier bloom and motion failures. P2.3 still needs focus, aperture, shutter integration, independent motion, external reuse and the combined release check.

**Full motion.** Captured every tick from 0 to 600 on both players with the viewer look. Submitted eye, direction, FOV, time, history resets and draw counts matched. Three clock rotation components differed by about 0.00000006 at ticks 393, 465 and 466. The first 386 decoded frames per API exactly matched the previous framing. All 215 frames of the final shot changed. Independent still review found the clock intact across the cut and both boards and the matching 07s visible at the end. The case number remains small. In Chromium, hiding the controls gave exact RGB recovery after stepping across the first cut and back, flying and returning, and resetting the orbit. With the panel visible up to 104 pixels in the controls changed. All four native rangefinder looks matched C11 exactly. The capture runner alone peaked at 281.5 MiB of resident memory during the revised full take. This excludes the renderer processes and GPU payload.

**Motion failure.** Across both API outputs the RGB RMS difference is 0.177 codes. There are 2325 pixel positions over 64 codes counted across the frames, including a 209-code difference at tick 403, (1292,50). Small aggregate error hides isolated flashes. In the 7 × 7 patch at that point the maximum differences on ticks 402–404 are 0, 209, 1. Holding the 31.26 mm focal length, temporal sampling and exposure fixed, removing bloom gives 0, 209, 1 and disabling filmic too gives 0, 199, 1. The error survives both controls. Other sensitive positions are 64 (599,488), 169 (1278,512), 382 (231,850) and 384 (860,199). The standard temporal-only timing control uses the nominal 42° lens. It is not a matched per-pixel control here.

Reproduce with `--route take --mode capture --frames 601 --variants viewer`. For the two extra variants copy the `looks` object from the run's `inputs.json`, keeping `default` unchanged. Add `neutral` from `studio` with `focal` set to 31.26 and `filmic` from `viewer` with `bloom` set to zero. Save as `looks.json` and add `--looks looks.json --variants neutral,filmic --capture-at 63,64,65,168,169,170,381,382,383,384,385,402,403,404` in a fresh run. Next inspect individual coverage samples and history selection at those points against a converged current-time reference. This known take cannot serve as held-out review.

## C13 coverage and frame comparison

**Try it.** Rebuild [Night Line](../examples/night-line/README.md) in a fresh directory, press **T** and look at the right pendant after the second cut. The brass shells are closed and back faces culled. The stage also refuses to put the 07 plate on a partial or stepped receiver. Both are example changes. The [capture comparison](viewer-review.md#find-a-one-frame-flash) works on other paired metrics captures. The stock renderer and its defaults are unchanged. See [the ten-row review](phase-review.md) for what each trial rules out.

### What changed the decision

Retain [C12](https://github.com/georgevibing/raysynapse/tree/a510d67f2e2a4826af8792f587e7facd86384a49) as the original stress input. Night Line, 1672 × 941, four samples, 31.26 mm, GPU and browser as in C12. Use `--route take --mode capture --frames 405 --variants viewer --capture-at 62,63,64,65,167,168,169,170,311,312,313,314,380,381,382,383,384,385,401,402,403,404`. Two independent diagnostic builds wrote raw values to a 1152 × 6 strip. Both reproduced all other pixels on both APIs throughout those 22 frames. Diagnostics are excluded from release builds.

* **Current frame.** At tick 403 (1292,50), D3D12 sample 0 had linear red 159.375 and the other seven samples across the two players had 0.0392. At 382 (231,850), sample 1 had 10.77 vs 0.048. Both players rejected history in each case. Zeroing only the RGB of the point at (1.64,3.91,1.08) reduced the first peak from 209 to 2 codes. The point at (−1.3,2.46,0.64) independently reduced the other from 200 to 3. Both original lights remain enabled.
* **Geometry.** CPU projection placed those samples within 0.002 px of a brass rim silhouette and a bevel joint. Depth and light response implicate an inside rim face at 403 and two front faces at 382. Direct primitive IDs and the exact cause of the rasterization difference are still unverified. Removing native precision constraints increased the count above 64 codes from 142 to 180. Closing the open arcs and enabling culling on solid brass reduced it to 138. All eight exported brass groups had opposing edge pairs across 37,972 triangles. Increasing all brass bevels to five segments and smoothing them fixed both selected pixels while increasing the count to 312. Rejected.
* **History.** At 64 and 313 the preceding frame rejected one velocity on WebGPU. At 169 the current sample velocity spread was 0.747 and 1.760 times the existing bound on D3D12 and WebGPU. At 384 a change in vertical motion produced bilinear support 1 vs 0.999878. A homogeneous reprojection trial formed the clip-space difference from matrix and world differences before interpolation. It made all four selected pixels agree but increased the count to 146 and RGB RMS from 0.210 to 0.234. Rejected.

### Compare each player to fixed time

On the original pack render the same frozen pose, light and simulation time with no feedback or reconstruction. Integrate linear RGB at pixel-centred regular 8×8, 16×16 and 32×32 offsets using separate single-sample hardware renders. Use single-pixel stratification with sample centres (i+0.5)/N in each axis, one full draw per offset. Map the average with the neutral display transform. The diagnostic stored samples as half floats in separate texels. Verify each sample ID, reset and pose before averaging. A first readout failed because the ordinary shader’s sample counter wraps at 1,024. The measurement build passes the full count. Discard that first readout. Jitter changed the number of grid references at 64 and 403. Light counts, shadow allocation, draw counts, triangles and fallback state were constant. Still check exhaustive light lists independently.

The table reports the largest channel error **at the selected pixel** against that API’s own 32×32 reference with bloom and filmic finish disabled. The last column is the worst 16→32 change across that 6×6 patch on either backend. Windows / browser. These are isolated spatial comparisons, separate from the signed temporal RMS requirement.

| Tick | Pixel | C12 | Reprojection trial | Reference change |
|---|---|---|---|---|
| 64 | 599,488 | 85.5 / 1.3 | 85.5 / 85.5 | 0.46 |
| 169 | 1278,512 | 57.3 / 28.1 | 57.3 / 57.3 | 6.46 |
| 313 | 888,214 | 201.1 / 5.9 | 201.1 / 201.1 | 2.43 |
| 382 | 231,850 | 36.0 / 155.9 | 36.0 / 155.9 | 8.82 |
| 384 | 860,199 | 104.9 / 164.4 | 164.4 / 164.4 | 8.88 |
| 403 | 1292,50 | 199.8 / 1.1 | 199.8 / 1.1 | 0.03 |

The closed brass candidate at 403 gives 1.1 / 1.1 against its own reference. At 382 a further 64×64 grid changes the patch by up to 1.39 codes from 32×32. The trim still flashes. The grids share the raster material shader. They are independent of temporal feedback and still subject to shading or geometry errors. Do not extrapolate reference convergence to the entire sequence.

### Integration checks

The old area sum accepted duplicated half-panels. The new check compares facing, depth, area and pairwise overlaps in the plate’s UV plane before creating any scene resources. A valid split panel with a T-junction passes. Missing pieces, duplicated coverage, overlaps hiding a matching gap, reversed faces, a 2 mm step and a plate fragmented beyond the example limit fail cleanly. The same instance can retry. Both players passed seven CPU suites each. The new streaming comparator reproduced the original independent 601-frame assessment exactly, including the 209-code maximum, 2,325 locations over 64 and RMS 0.176731.

**Extra coverage trial.** On C12, independently redraw the fixed scene at four offsets (±⅛ pixel on each axis) with four MSAA samples per draw. Average in linear space before the neutral transform. Compare 6×6 patch RMS against a single unjittered four-sample draw and the 32×32 reference. Both APIs gave the same decisions. At 313 RMS fell from about 20.23 to 5.54 and at 382 from 36.58 to 27.93. At 64 it rose from 3.94 to 6.90. Reject a blanket four-redraw solution. This is a fixed-time spatial study. It establishes neither temporal stability nor live speed. Next instrument the winning faces, try selective extra samples on the failing edges and check unchanged fine detail on untouched surfaces. Retain all six points, C11 controls and the independent motion requirement.

**Full take.** Source inputs SHA-256 manifest prefix `bac4f68fb564` on both players, 174 fresh inputs each, stage `729674de10c9`, pack `985a05579f25`, route `05f3d73cff5d`. All 601 pairs at 60 Hz now have RMS 0.176408 codes, 206,444 pixel-frame positions above two codes and 2,321 above 64. Peak 203 at 384 (860,199). The lamp no longer flashes. At 403 (1292,50), red over 401–405 changed on Windows from 43/43/252/42/39 to 43/43/43/42/39, matching WebGPU. Independent review of adjacent frames and picks 76, 269 and 532 reported no new holes. A small glint also disappeared at (392,460). Keep the known trim, clock and N edge at (1124,359) over 402–405 as regressions. These frames cannot stand in for unseen motion.

**Cost.** RTX 4090, Chromium 160.0.8195.19 on hardware, 1672 × 941, 4× MSAA. Use `--route take --mode timing --variants default,studio,viewer,cinema`. All 24 warmed trials passed the numerical budgets and eight manifests validated. Worst trial percentiles for `viewer`, with setup and memory across all variants follow.

| API | GPU p95 / p99 ms | Submit p95 / p99 ms | Setup ms | Explicit bytes |
|---|---|---|---|---|
| D3D12 | 4.665 / 4.975 | 0.450 / 0.529 | 333–464 | 403234816 |
| WebGPU | 5.505 / 5.964 | 0.635 / 0.765 | 939–1202 | 358866924 |

Largest paired increase over temporal alone for either grade with bloom was 0.456 ms native and 0.263 ms web. Maximum measured interval was 10.935 ms. Readback preflight reached 6.42 ms CPU p95 and 13.304 ms GPU p95 in Chromium. These short probes include extra work and precede the warmed trials. Clock logging started partway through and cannot explain the preflight or prove a speedup. Display pacing, independent projects, continuous held-out motion and the combined release check stay open. No qualification status changes.

## C14 camera reporting and coverage

### Check a Blender import

Run the [camera check](import-report.md#check-a-blender-camera) in the WebGPU viewer. Export one model with and without a camera. The static viewer now identifies the camera it omits and which UV set survives. A malformed active camera stops packing before the previous scene is replaced. No engine, scene format, shader, stage camera or Windows importer change.

The [C13 source](https://github.com/georgevibing/raysynapse/tree/056967c59214c3b8a0d52334a8d206c3b736cd91) supplied the comparison. Blender 5.1 exported Night Line without cameras (GLB SHA-256 prefix `c298fd2ee494`), then with perspective camera node 92 and identical binary payload. A third export used a second UV set for an emissive image on the case. [Khronos Validator](https://github.com/KhronosGroup/glTF-Validator) 2.0.0-dev.3.10 found zero errors and 47 generated-tangent warnings per file. Camera omission, the extra UV set and uniform emission fallback all appeared in the saved report. The live browser rejected an invalid far plane and retained the previous image byte for byte. The camera-free and camera-equipped views also matched. This checks disclosure of loss. Preserving authored framing, the mapped emission and separate UVs still requires work.

At 1672 × 941 High, fresh hardware Chromium players on RTX 4090, alternating old / new, new / old, old / new. File selection to the camera file title took 540 / 555, 544 / 543 and 568 / 543 ms. All six captures matched (`4d82b72a4192`). Maximum observed sum of browser process working sets was 1,192,026,112 / 1,190,920,192 bytes old / new. Sampling every 15 ms plus process enumeration can miss peaks and count shared pages twice. These are cold UI measurements, separate from GPU allocation and frame budgets. No speed claim. Candidate module SHA-256 prefixes `af7423a4c00d` for report and `fdafc2383935` for packer.

### Measure real emitter coverage

Use [the geometry diagnostic](../examples/model-viewer/finish-probe/README.md#rasterize-a-small-emitter) on D3D12 and Chromium WebGPU. The two-triangle emitter and four samples per pixel distinguish lost coverage from loss during nonlinear extraction. The production shader is the post-average control. The alternative extracts each covered sample first. Preserve the earlier 28/32 failures in the duplicated-lane probe. Its fractional RGB input differs from actual raster coverage.

| Square side | Trials per API at nominal size | Post-average failures | Per-sample failures | Completely missed |
|---|---:|---:|---:|---:|
| 0.375 px | 128 | 128 | 128 | 54 |
| 1 px | 64 | 48 | 0 | 0 |
| 2 px | 64 | 64 | 0 | 0 |

The 0.375 px grid lost all samples at 30 of 64 positions on each API. The horizontal sweeps lost 12 of 32 at each intensity. Per-sample extraction removes the large shift in energy at one pixel but cannot recover absent samples. The dense control magnified each footprint by 4× or 8× per axis and normalized centroid distances back to nominal pixels. All 256 per-sample cases met the numeric energy and centroid bounds at this scale. Both APIs agreed on every mask. This experiment measures energy and centroid only. The larger footprint changes the apparent spread of the fixed filter. Retain the current default. Test a bounded additional sample pass on selected subpixel emitters against this reference, then compare the real sign in motion and charge the full path against the 0.6 ms budget.

Final probe program SHA-256 prefixes `cf8f26216b26` (DXIL) and `6ef00b238a2d` (WGSL), driver 32.0.16.1692. Both controls reproduced all 28 earlier bloom failures. All swatches matched the corresponding control within each build. The integrated D3D12 diagnostic differed from the first isolated build in the post-average channel by up to 0.000000716. The masks and alternative were bit-identical. Both builds met the predeclared 0.00002 field residual check. Across the final runs the largest residual was 0.000001558.

### Identify the winning face

Use the [22 C13 diagnostic poses](#what-changed-the-decision) with the original and capped packs. For an isolated instrumented draw expand original indices in order. Pass a flat triangle index from the vertex ID and encode it plus facing in two half-float channels. Keep red and view depth, record the surface normal and inspect all four samples in each 3 × 3 patch. An independent decoder matched all 9,504 original red, alpha and view-depth samples against the earlier capture. Modified channels affect temporal history, so discard this diagnostic for final-image and pacing comparisons.

| Tick and lane | D3D12 original | WebGPU original | Capped pack |
|---|---|---|---|
| 403, 0 | 144732 back | 144681 front | Both 144729 front |
| 382, 1 | 236989 front | 236990 front | 237085 vs 237086 front |

Indices are zero-based. The first pair shares a cap edge. The second pair shares a bevel edge with opposing winding and separate vertex normals. At 382 the observed normals differ by about 45° and linear red is 10.77 vs 0.048. Nominal projection places that sample about 0.00167 pixel from the shared edge. The recorded depth varying is interpolated at the pixel centre. It cannot settle the actual per-sample depth test. [Rasterization rules](https://learn.microsoft.com/en-us/windows/win32/direct3d11/d3d10-graphics-programming-guide-rasterizer-stage-rules) explain this distinction. [Filament's geometric filtering](https://github.com/google/filament/blob/30c80ec479abd3e693c33a5ea095ccc7b0b44ee4/shaders/src/surface_shading_lit.fs#L219-L223) uses the geometric normal. A within-face derivative alone can miss the jump across this split edge. Isolate the two faces, their sample depths and order before changing roughness or history. Keep the four independent history defects and the unseen route separate.

## C15 coverage and receiver checks

Tests use [68e317d](https://github.com/georgevibing/raysynapse/tree/68e317dfd4828f7e6ada0673e9caecffc95f5814) on the RTX 4090, Windows D3D12 and Chromium WebGPU. Keep the current player defaults and the original [qualification limits](qualification.md).

### Follow a missing light

Replay the [nominal captures](../examples/model-viewer/finish-probe/README.md#check-which-emitters-would-get-extra-samples) through `selection.mjs`. Both 256-field reports agree. An 8×8 midpoint grid triggered by the real four-sample mask failed 116 fields and evaluated the equivalent of 44,288 tests. Selecting every overlapping pixel from known bounds preserved energy across all 256 with 57,792 tests. One centroid missed the half-pixel limit at (6.375, 8.375) with a 0.5303 px shift. With width √0.13 px and 32 positions off the original lattice, the bounds rule failed 32 of 32 at 8×8 and 14 at 32×32. Reject both as general solutions. At 128×128 the latter passes with 688,128 tests for just 32 squares. Next compare analytical area for emissive surfaces against a budgeted fallback with occlusion. The real bloom pass still fails its [original control](#measure-real-emitter-coverage).

For an occlusion control, leave only [6.48,6.50] × [8.48,8.50] visible from a 0.375 px square centred at (6.3125,8.3125). Exact area binned at (6,8) conserves energy yet moves the centroid by 0.693 px. [Integrate](https://josiahmanson.com/research/scanline_rasterization/scanline_rasterization.pdf) a separable [triangle filter](https://pbr-book.org/4ed/Sampling_and_Reconstruction/Image_Reconstruction) of radius one over the remnant instead. The four weights are 0.2601, 0.2499, 0.2499 and 0.2401. They restore the interior centroid but spread the peak. Move the same remnant to [−0.50,−0.48] on both axes at the viewport corner. Cropping loses 73.99% of the energy. Returning the weight to the nearest pixel still misses the centroid limit. Keep the edge failure visible. This calculation assumes a uniform source and opaque rectangular blockers. The player does not implement that filter.

### Separate a depth tie from edge coverage

At the two [C14 samples](#identify-the-winning-face), instrumented builds loaded each stored D32 sample in the resolve pass. See [WGSL depth loads](https://www.w3.org/TR/WGSL/#textureload) and [Direct3D rasterization](https://learn.microsoft.com/en-us/windows/win32/direct3d11/d3d10-graphics-programming-guide-rasterizer-stage-rules). The unchanged reference matched all 2,592 sampled records in colour, normal and interpolated view depth. In separate runs, collapse competing faces around each ray, then reverse only one pair at a time. Preserve scene bounds, camera, sample phase, material and exposure.

| Original pack | Observed on the isolated sample | Consequence |
|---|---|---|
| 403, sample 0 | Both faces reached it. Native depth bits 1007169137 for both. In WebGPU the front had 1007169141 and the back had 1007169137. | Native reversed its physical winner with order. WebGPU kept the nearer front in reverse Z. The closed cap made both choose the front. |
| 382, sample 1 | Only 236989 covered it on native and only 236990 on web. Isolating the opposite face left clear depth zero. | Reversing order kept the two different winners. Changing the depth comparison cannot restore absent coverage. |

For a separate CPU check, clip opaque projected triangles to the jittered pixel and subtract nearer regions using affine reciprocal depth. Compare with a 2048² midpoint grid. Both integrals agree within 0.000002 in area on identical inputs. Camera arithmetic alone shifted an estimate by 0.00017. The bright bevel at 382 occupies approximately 6% and the rear cap at 403 has essentially zero visible area in the static model. This control omits airborne effects and decals. It does not measure radiance. Keep the four independent history failures open.

### Follow the brass edge through motion

Keep the released geometry. In 22 matched Night Line frames the number of pixels with an absolute channel difference above 64 between players grew from 160 to 172 and 426 with two denser Blender bevels (six and twelve segments). At tick 382 the gap at (231,850) fell from 200 to 6 and 4 codes. That one pixel hides the regression.

[Projected normal filtering](https://www.jcgt.org/published/0010/02/02/) and [Filament's implementation](https://github.com/google/filament/blob/30c80ec479abd3e693c33a5ea095ccc7b0b44ee4/shaders/src/surface_shading_lit.fs#L219-L223) address shading variance. Neither supplies missing coverage. Before broadening the highlight, compare [centre, centroid and sample interpolation](https://www.w3.org/TR/WGSL/#interpolation) for normals and tangents on the six-segment control. Across 11 matched frames the counts above 64 were 106, 100 and 93 respectively. The worst difference remained at least 202.

For each API separately, compare the moving neutral output at 382 with 4,096 current-time samples per pixel. The 32×32 and 64×64 estimates differed by less than 0.09 code over the 6×6 patch. Sample interpolation reduced peak channel error at (231,850) from 19.60 to 2.60 on Windows and from 14.60 to 1.60 on web. Patch RMS rose from 45.06 to 49.73 and from 44.91 to 49.70. At (231,851) the reference red value was 28 on both. Both players produced 175 with centre and 203 with sample interpolation. Preserve the separate failures at 64, 169, 313 and 384.

In a display-only diagnostic at (231,851), encode current red, recentered red and final red as three separate channels after the neutral transfer. Leave both history buffers and the moving camera untouched. On both APIs at tick 380 we read 28, 187 and 187. At 381 we read 28, 179 and 183. At 382 we read 28, 28 and 175. At 385 we still read 28, 28 and 159. The final channel matched the clean red channel in the entire diagnostic region and the surrounding image matched exactly on all 13 shared captures per player. History explains the measured residual at 382. Earlier recentering also changes the signal. Measure the same dense control through the crossing before deciding which earlier changes are valid. Keep [reconstruction and history validation](https://www.leiy.cc/publications/TAA/TemporalAA.pdf) separate.

Reject the sample variant. On the same six-segment take, GPU p95 rose from 4.43–4.45 to 10.83–10.88 ms on D3D12 and from 5.51–5.64 to 13.04–13.11 ms on WebGPU. These were two warmed runs per variant, in opposite orders, 60 warmup and 360 measured frames each at 1672×941 with 4× MSAA. The timing entry point reproduced the active view and differed from its off control. This rejection test stops short of the three-trial release minimum. No shader or geometry change ships from this experiment.

### Check the panel receiver

The [projection tests](../engine/render/fx-tests.cpp) intersect pairs of boundary lines in triangle coordinates independently of production polygon clipping. Compare UVs, total area and area on each receiving face within 0.0001. Six box planes, mirrored UVs, negative scale, sloped and folded panels, the acceptance angle and twelve deterministic transforms passed native and Wasm tests. A local fault injection replaced one of two equal triangles by its neighbour. Total area stayed correct and the per-face check rejected it. The check also rejected a 0.001 UV shift and a nonfinite UV. Moving layered receivers, grazing contact and the full release gate remain open.

### Compare the same shot

In Studio, [switch curves with F](controls.md#compare-just-the-tone-curve) at fixed exposure with glow off. On RTX 4090, Night Line frame 97 and the rangefinder at 2048 × 1152, High, returned exactly to their starting RGB on Windows D3D12 and Chromium WebGPU. The stage changed by 8.24 codes on average between curves on each API. The browser button matched the shortcut. Windows accepted either order of the tone and Studio options and rejected missing or unknown names.

Check neutral against filmic separately on each API. Over four pairs (9,437,184 pixels), the worst channel lay 0.549 code outside the predicted interval. None exceeded two. The deliberately mismatched shots failed. On the stage, 284,245 Windows and 284,252 browser pixels had an interval wider than four codes. Retain the linear inputs for the next calibrated chart and skin comparison. These intervals alone cannot qualify colour or performance.

Across players the stage mean absolute differences were 0.018 code or less. The largest differences were 144 neutral and 162 filmic at (995,1060). The rangefinder peaked at 44 and 46 at (1383,668). Inspect the linear samples there before attributing these peaks to the transform.

### Check the surface before clipping history

Continue the [edge crossing](#separate-a-depth-tie-from-edge-coverage). Following [Yang et al.](https://www.leiy.cc/publications/TAA/TemporalAA.pdf#page=7) and the [FSR2 reconstruction bounds](https://github.com/GPUOpen-Effects/FidelityFX-FSR2/blob/1680d1edd5c034f88ebbbb793d8b88f8842cf804/src/ffx-fsr2-api/shaders/ffx_fsr2_upsample.h#L84-L104), test a diagnostic clamp when the four jitter-adjusted samples agree on a surface but the larger cubic footprint crosses an edge. Verify [sample positions](https://filmicworlds.com/blog/temporal-super-resolution-via-multisampling/) before generalizing this test to other adapters.

Reject this clamp. Over 35 captures in 405 ticks at 1672 × 941, 4× MSAA, cross-API neutral differences over 64 codes rose from 196 to 2,175 pixel observations on the six-segment control and 193 to 2,107 on the original. Finished output worsened on both. At ticks 369–385 compare a 6 × 6 patch with 32 × 32 fixed-time samples per pixel on each API. Spatial RMS improved from 43.74 to 43.05 codes on Windows and 43.72 to 42.60 on web. Frame-difference RMS worsened from 37.82 to 39.05 and 37.78 to 39.22. The 16 × 16 control gave the same decision. Refine ticks 374 and 378 before judging individual pixels there.

At (231,851) on tick 383, alpha was 0.99951171875 on Windows and 1 on web. The exact opacity predicate alone explained 15,214 of 15,270 different clamp decisions across ticks 377–385. The second trial relied on motion validity for blended samples and removed both exact alpha comparisons. Neutral differences over 64 codes fell to 189 on the six-segment control and 181 on the original. At tick 382 both players recovered 28 red codes at (231,851), close to 28.22. Across the patch spatial RMS improved to 32.57 and 32.54, yet frame-difference RMS rose to 39.13 and 39.08.

Reject both variants. On both players (228,851) jumped from 222 to 29 red codes at tick 380 while the reference stayed near 29. At (228,852) on tick 374, the second trial produced 29 against 199 in the reference and the original. Trace why the footprint excluded a bright contribution on that sample before changing reconstruction. Keep the two failed controls and the stock shader.

## C18 counter motion

18 December 2026 · P2.4 remains Experimental. The [ticket counter](../examples/night-line/README.md#flip-the-counter-sign) uses the regular viewer, a compiled actor, the hall pack, six shadowed lights and 256 motes. **M** blends clips, **N** cuts and **Shift** reverses selection. Neither the sign nor the take is in the engine. [Repeat the measurement](viewer-review.md#check-a-moving-actor).

**What failed.** The old camera fit missed the fast tip and skipped the ninth clip. A constant roundoff margin failed after 96 morph adds or 16 successive half-turns. The [tests](../examples/model-viewer/clip-tests.cpp) now include these, binding cancellation, cubic overshoot, a 250 ms interrupted blend and packed previous positions. [The revised fit](phase-review.md) accumulates morph intervals in skinning order and allows for chain depth. Bounds remain loose for ill-conditioned inputs. A take could also inherit a paused rig. After the clock fix the browser displayed stale clip time on return to a paused orbit. The label now reads the submitted state.

**What ran.** The 22,009-vertex, 24,908-triangle sign uses 16 draws. An independent Blender 5.1 evaluation of the hinge matched the C++ player across three clips at 60 Hz including endpoints, 543 poses in all. Worst difference below 0.000016° and 0.000001 m. This checks the pivot, leaving skin and morph normals and blended geometry open. Tested stepping, pause, blend, cut and free flight in both players. On the first clip both APIs held the scene box and shadow fit for 461 ticks with no escaped actor box. History reset at ticks 0, 122 and 192. In 56 matched pairs the worst RGB mean absolute difference was 0.0087 SDR codes. A single channel differed by 163 codes at (646,509) on tick 270. Check it against current-time coverage before attributing the difference to a backend. Contact under the feet is weak. Changing a fill to a seventh shadowed source did not establish satisfactory contact.

**Cost.** The first 50,441-vertex asset missed WebGPU CPU p95 on all three runs at 4.605–4.745 ms. Reshaping the bearings and adjusting normals and bevel tessellation reduced it to 20,030 vertices with four maps but required 73 draws. CPU p95 reached 3.965 ms. Grouping by rigid parent and material kept the triangle count while reducing submissions. The unrigged dust control reached GPU p95 of 3.270 / 4.129 ms and CPU p95 of 0.415 / 0.630 ms on Windows / Chromium. The actor is still expensive. These exploratory batches ran separately.

**Matched timing.** RTX 4090, D3D12 and hardware Chromium WebGPU, 1672 × 941, 4× MSAA. Three alternating default and Studio trials per player with 60 warmup and 360 measured ticks per trial. Each API started with an untimed check of pixels, camera, clock and activation through both paths. Worst p95 / p99 across trials, in ms. The default control has the same actor with Studio off. This harness waits for completion and excludes presentation.

| Player | Look | GPU | CPU submission | Wall | Max payload in bytes |
|---|---|---|---|---|---|
| Windows | Default | 6.641 / 6.838 | 1.823 / 1.987 | 8.403 / 8.601 | 407756800 |
| Windows | Studio | 7.037 / 7.240 | 1.772 / 2.044 | 8.823 / 9.326 | 407756800 |
| Chromium | Default | 8.126 / 8.520 | 3.705 / 4.000 | 21.390 / 21.925 | 363374700 |
| Chromium | Studio | 8.389 / 8.847 | 3.795 / **8.595 fail** | 22.360 / 24.350 | 363374700 |

**Keep the miss.** The first grouped build reached WebGPU Studio CPU p95 / p99 of 3.400 / 3.795 ms. After the paused label correction the same render binaries missed the 8 ms CPU p99 limit in the last Chromium trial. Ticks 251, 266, 277 and 292 took 10.34, 8.59, 9.08 and 13.63 ms on CPU while GPU totals stayed between 7.14 and 7.93 ms. No warmed wall sample exceeded 33 ms. The browser UI is absent from the test harness. The cause needs a trace of CPU scheduling, vertex transfer and queue submission. Three fresh WebGPU Studio replays reached 3.445–3.650 ms CPU p99. The same four ticks took 2.045–3.050 ms. This rules out a deterministic spike on those poses alone. It leaves the original failure open.

**Visual hold.** Independent review found improved bearing seats and lettering through the turn. At (555,590) the stationary collar jumped 195 codes from tick 120 to 121. Check it alongside (928,454) on tick 40. Compare coverage with a current-time reference, then inspect temporal history. The [qualification checks](qualification.md) still require independent unseen motion, a second application exercising these controls and a same-revision retest. No phase promotion.

Source base `428989f` plus this change. Measurement source manifest `77ec7296d54c4ce431b384e1df866fa15171ea61196d5434842b3be37befee37`, rig SHA-256 `4944bd8dd192766004acbe009bddc2aeefcad9fafad7f9d053133ecf6e5e13c5`, pack `985a05579f25cb1edf78786ea326991f849b5146e7320a6846f79f2be826d742`. Local records under `out/phase12/metrics/` use `c18-baseline`, `c18-live`, `c18-revised`, `c18-joined`, `c18-hud`, `c18-replay`, `c18-final` and `c18-edge`.

## C20 counter lighting and motion

18 December 2026 · P1.4, P1.5 and P2.4 remain Experimental. Reproduce with [the viewer review](viewer-review.md#check-a-moving-actor). The [counter take](../examples/night-line/README.md#flip-the-counter-sign) changes one local light. The engine, ordinary railway hall and default viewer settings are unchanged.

**Contact.** In the optional take the central light now casts from under the trim at Z = 0.49 m. Compare the original `point 0 2.46 0.64`, the same point with shadows, the relocated point without shadows and the final shadow at identical candela, range and emitter radius. Compare with and without the rig. At tick 120, project pixel centres onto the counter at Y = 1.108 m. Use two strips 53 to 56.75 mm forward of the rig origin, within 9 mm of X = ±159 mm in local space. With bloom off, the left and right mean red reductions against the bare surface were 3.74 and 7.38 codes on Windows, 3.72 and 7.38 on WebGPU. With the relocated light unshadowed they were 0.82 and 0.85 on Windows, 0.84 and 0.87 on WebGPU. The original Windows reductions were 0.82 and 0.83. This is subtle. An independent reviewer saw better contact during the turn and less light reaching the desk lamp behind the grille. An exposed pendant alone had little effect. Keep the original hall as a control.

**Skinning.** Run the [offline rig check](playback.md#check-a-rig-before-opening-the-player) on the ribbon and sign. Both the native and Wasm checkers evaluated 121 ribbon poses and 588 sign poses, including 45 transition poses on the sign. Across the sign's 22,009 vertices, maximum displacement error was below 0.00000005 m and normal error below 0.000026°. No previous-position or bounds misses. A separate mutated ribbon at tick 23 vertex 2 caught 0.11 mm displacement, a normal perturbation and a one-float-step previous position error. The synthetic controls combine signed morphs, several bindings, reflected scale and crossfades. A real blended character, independent curve sampling and displayed motion vectors remain open.

### Isolate a stationary flash

Use the **original** [six-shadow stage](https://github.com/georgevibing/raysynapse/blob/97c2197d48c69ca231777781f410439f610b5614/examples/night-line/counter.stage), Studio at 31.26 mm and zero bloom. Capture 39–41, 119–121 and 269–271. Take a 6×6 patch about (928,454), (555,590) and (646,509) respectively, starting three pixels above and left. The following experiments used separate instrumented builds of `97c2197`.

- For each time, magnify the unjittered [projection](https://pbr-book.org/4ed/Cameras_and_Film/Projective_Camera_Models) about the pixel corner by 8, 16, 32 and 64 along each axis. Keep the viewport, clock and physical lights fixed. Read each linear RGB channel immediately after the four-sample resolve, retaining the high 24 bits of each float. Average the magnified pixels in linear space before the filmic shoulder. This changes derivatives and uses the same shading code. It gives a spatial control independent of temporal reconstruction, with four coverage samples per grid point. It cannot certify independent light transport.
- Across those patches, 32→64 changed RMS by 0.130 code on Windows and 0.128 in Chromium. Maximum changes were 1.01 and 1.13 codes. Hold close decisions. At (555,590) both dense controls put red near 103 on both ticks 120 and 121. The live result was 47 then 242. Linear red at the current pixel was 0.039 then 0.043. At (555,591) a local highlight drove three samples to 7.19, 14.60 and 11.28 on tick 121. The fourth local term was 0.031. The bright neighbour enters the reconstruction support before history. At tick 40 the dense estimate was 199 versus 232 and 176. At 270 it was 99 versus 53 and 229. Keep the latter two cross-device disagreements open.

| Nine frames, three patches | D3D12 spatial / frame-step RMS | WebGPU spatial / frame-step RMS | Mean patch range relative to dense, D3D12 / web |
| --- | --- | --- | --- |
| Current | 26.905 / 36.764 | 26.273 / 33.675 | 1.020 / 1.022 |
| Isotropic variance | 22.227 / 30.021 | 21.512 / 26.435 | 0.896 / 0.897 |
| Principal axes | 23.855 / 33.224 | 23.039 / 29.840 | 0.901 / 0.901 |

**Reject both filters.** Compare a [Filament-style geometric filter](https://github.com/google/filament/blob/3cd45c525741b83078ae0559b2ec213b70f60462/shaders/src/surface_shading_lit.fs#L211-L226) with [projected roughness axes](https://www.jcgt.org/published/0010/02/02/). Use unit-box variance, cap added slope variance at 0.04 and preserve authored geometry. The first lost contrast. The second still jumped 139 codes on the stationary collar. Patch range is a diagnostic proxy. Neither test substitutes for the locked single-sample comparison, edge contrast, pan or withheld motion.

Next separate the winning surface and previous-depth support at ticks 40 and 270. Test [adaptive spatial sampling](https://research.nvidia.com/publication/2018-08_adaptive-temporal-antialiasing) on uncertain raster tiles against a [separate history validation control](https://github.com/GPUOpen-Effects/FidelityFX-FSR2/blob/1680d1edd5c034f88ebbbb793d8b88f8842cf804/src/ffx-fsr2-api/shaders/ffx_fsr2_accumulate.h). Keep the browser path portable and account for classification, extra shading and fallback. No further filter-weight sweep.

### Counter timing and upload trace

On RTX 4090, capture 461 consecutive ticks and 44 stills per API. The new take reports 210 shadow pages, no fallback, 359,864 triangles and packed motion starting at draw 94. Compare the **default** and **viewer** variants using the [timing commands](viewer-review.md#check-a-moving-actor). Both include the seventh light. Each clean/check preflight matched exactly. The worst results across three alternating trials of 60 warmup and 360 measured ticks at 1672 × 941, 4× MSAA were as follows.

| Player | Variant | GPU p95 / p99 ms | CPU submit p95 / p99 ms | Max synchronized wall ms | Explicit bytes |
| --- | --- | --- | --- | --- | --- |
| D3D12 | Default | 7.342 / 7.635 | 1.832 / 2.140 | 9.783 | 415,621,120 |
| D3D12 | Studio | 7.793 / 8.048 | 1.922 / 2.101 | 10.210 | 415,621,120 |
| WebGPU | Default | 8.323 / 8.585 | 3.595 / 3.895 | 23.110 | 371,246,700 |
| WebGPU | Studio | 8.651 / 9.110 | 3.620 / 4.005 | 28.135 | 371,246,700 |

All 12 warmed trials passed. WebGPU setup and untimed preflight were slower, including CPU p95 of 8.255 ms in the Studio preflight. This synchronized test cannot measure interactive pacing or isolate the incremental cost of the seventh shadow against an older build.

A separate [browser trace](viewer-review.md#locate-a-browser-submission-spike) measured six writes totalling 1,577,000 requested bytes and one submit in each of 420 frames. Write calls took 0.535 ms p95, queue submission 0.015 ms and remaining synchronous work 3.050 ms. These are separate percentiles. The earlier [8.595 ms CPU p99](#c18-counter-motion) did not recur. Keep the failed trial and compare both tracing orders with clock data on a recurrence. The trace cannot assign a cause to the earlier spike.

**Next.** Check the skinning and upload costs when only dust moves. Verify a real joint and morph blend against independent sampled positions. Keep the new counter light in the example and test unseen motion before drawing any production conclusion.
