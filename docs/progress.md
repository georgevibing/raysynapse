# Test log

[Roadmap](roadmap.md) · [Acceptance tests](qualification.md)

## 18 December 2026

**Baseline** · Public a431ea6, Windows, RTX 4090, driver 616.92. Built the unchanged model viewer in separate Release directories on both D3D12 and Emscripten. Both viewer CPU suites passed. Preserve the existing single-frame configuration, the rangefinder and the same camera pose for disabled comparisons. The website flights use custom shader passes and are outside this comparison.

The work below covers the first two phases. All production decisions remain open until the combined release gate passes.

## Night Line and model viewer

The [stage tutorial](../examples/night-line/README.md) runs on the stock pipeline. The comparison target is the renderer, with scene-specific behaviour isolated in the example. Work in progress on top of a431ea6 uses local build fingerprints below. All rows still require independent held-out motion, unchanged disabled paths, a second application and the release gate on one revision.

| Row | What runs | Open check |
|---|---|---|
| P1.1 | Neutral and optional filmic transforms, balance, contrast, saturation. Grey ramp and history tests. | Compare chart, skin and emissive colours to independent transforms. |
| P1.2 | Optional pre-display 5 by 5 filter. An earlier sparse kernel missed neighbours. | The [CPU reference](finish-oracle.md) flags excessive energy variation. Measure both GPUs, then compare a pyramid control and test scaling. |
| P1.3 | Existing Low, Standard and High. [Offline planner](quality-plan.md) tested separately. | Five qualified profiles, fallback, offline Reference and resize/restore. |
| P1.4 | Studio selects temporal sampling. Stage selects four-sample photometric rendering. | Grille stability, disocclusion, fresh route and supersampled comparison. |
| P1.5 | Five inspector layers and [review CLI](viewer-review.md). | Surface, shadow, complexity, overdraw and mip layers, counters and full profiling UI. |
| P2.1 | Clipped albedo plate on red luggage. | Layered normals, roughness, animated receivers and a projection oracle. |
| P2.2 | Seeded CPU motes with a 64 KiB dynamic vertex tail. | GPU alternative, depth fades, wind, trails and density sweep. |
| P2.3 | Focal length, sensor height, EV and fixed-pose captures. | Compare blur and focus moves against the [lens reference](lens-reference.md). Integrate paths in the players. |
| P2.4 | Rigid clock hand and separate [rig playback](playback.md) on both players. | Crossfades, morph and skin reference motion, shadows and bounds. |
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

**Other checks.** With Studio off the 1440 × 810 rangefinder RGB matched a431ea6 exactly on each API. Browser Studio on then off also restored the image exactly. Both viewers exercised the staged camera and separate ribbon rig. The browser accepted the hall GLB, exported its import report and retained the previous scene on invalid data. Viewer CPU tests passed on Windows and Wasm. A separate planner sweep checked 77,760 combinations. The [colour and bloom checker](finish-oracle.md) passed its CPU tests. Its model predicts that 28 of 32 bloom phases fail the energy gate, up to 16.88% high. Both direct GPU comparisons remain open.
