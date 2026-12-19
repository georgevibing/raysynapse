# RaySynapse production roadmap

19 December 2026 · [Build and limits](build.md) · [Test protocol](qualification.md) · [Implementation log](progress.md) · [Earlier engineering review](phase-review.md)

## Building a game

Start with [a first frame](build.md), [a mesh](drawing.md) or [a playable rig](playback.md). This is a general-purpose renderer. A game supplies its own assets, camera, inputs and gameplay.

Try the photometric Pipeline in [Night Shift](night-shift.md) with `./dev.cmd game -- --pipeline` or pilot the tug in [Tidal Relay](../examples/orbit/README.md) with `./dev.cmd orbit`. Both games also run in a WebGPU browser. The [two game checks](progress.md#two-playable-games) build on the [first game APIs](progress.md#night-shift-and-game-apis).

**Game use** describes the documented path in the current source. **Usable** means you can perform the named task today. **Limited** means a common use still needs a workaround or can visibly fail. Follow the links for setup and tested scope. The [production requirements](#production-requirements) below track the broader promises separately.

| Feature | What works today | What to watch for |
|---|---|---|
| P1.1 Colour | **Usable** · [Switch curves and grade a shot](controls.md) in Studio. | Use [grade flags](controls.md#match-a-graded-capture) on Windows or sliders in the browser. Calibrated colour remains open. |
| P1.2 Bloom | **Limited** · [Toggle glow](controls.md) on bright surfaces. | Tiny lights can disappear. Give important cues a visible shape even with bloom off. |
| P1.3 Presets | **Usable** · [Switch viewer settings](quality-plan.md) with 1–4. In Night Shift [change resolution](night-shift.md#try-a-different-resolution) with 1–3 and restore with 0. | Night Line uses 4× throughout. High and Cinematic look the same there. Offline Reference is unavailable. |
| P1.4 Antialiasing | **Limited** · [Compare Studio temporal sampling](optics.md) with the single-frame path. | Thin highlights can flash or leave trails. Press **Y** to compare with Studio off. |
| P1.5 Inspection | **Usable** · [Count camera draws](frame-stats.md#inspect-one-camera-in-pipeline), [draw debug lines](draw-tools.md), [cycle inspection views](controls.md) and [inspect a slow frame](viewer-review.md#find-the-slowest-frames). | The trace reader runs offline. [Shaded normals](controls.md#check-a-shading-normal) work on raster at 1× and 4×. [Albedo mip estimates](controls.md#check-texture-detail) cover raster textures. Overdraw is missing. |
| P2.1 Decals | **Limited** · [Project a colour plate](fx.md) onto a rigid panel or [attach a ticket to a moving parcel](fx.md#keep-the-projection-attached). | Reproject after deformation. The decal cannot edit the receiver’s normal or roughness. |
| P2.2 Effects | **Limited** · [Author particle bursts](../examples/particle-lab/README.md#add-a-second-burst), [trigger impacts](fx-events.md), [edit size and colour over life](particle-batch.md#change-size-and-colour-over-life) and [draw trails](trails.md). | [Move a mesh on GPU](particle-batch.md#move-a-receiver) or [sample a curved path on CPU](fx-events.md#catch-a-rotating-tip). [Try five weather effects](weather.md) or press T for dust in Night Shift. Fast rotation can escape a single sweep. |
| P2.3 Camera | **Usable** · [Pause and fly](night-shift.md#pause-and-inspect-a-frame), [zoom during play](night-shift.md#try-a-different-resolution), [run a take, cut, replay and fly](optics.md#stage-camera-takes) or [record a 4K sequence](../examples/last-coal/README.md#record-the-film). | [Switch between inspection and flight](progress.md#fly-while-holding-the-key) or [combine orthographic and perspective views](display.md). Compare [live lens effects](game-optics.md) with the [offline sequence](lens-reference.md). The live filter can miss occluded detail. |
| P2.4 Animation | **Usable** · [Play, seek and blend](playback.md) compiled clips or [reuse a held pose](../engine/animation/README.md#skip-a-held-pose). | Press **U** to [reload a rig](playback.md#reload-a-running-scene). [Compare GPU deformation](skinning.md) with [partial uploads](skin-ranges.md) before choosing a path. |
| P2.5 Assets | **Limited** · [Inspect Blender exports](import-report.md#check-several-exports) and [select the intended UV map](import-report.md#keep-the-right-uv-map). | Browser GLB preview shows the rest pose. Recompile for animation. [Check normal direction with a Blender export](import-report.md#try-the-meridian-plate) before packing. [Convert a flat glowing sign](import-report.md#keep-the-lettering-on-a-glowing-sign). Review lost maps, cameras and unsupported extensions. |
| P3.1 Drawing | **Limited** · [Cull opaque commands on the GPU](culling.md). | The forward path can fall back to CPU culling. Compare on your own scene before switching. |
| P3.2 Geometry | **Limited** · [Generate and switch detail levels](lod.md). | Test surface detail and edges. The estimate samples original vertices. |
| P3.3 Loading | **Limited** · [Decode an asset](loading.md) and [replace geometry and maps during play](streaming.md). | Reserve space before drawing. The host selects what to load and evict. Single-threaded browser builds still decode in one poll. |

## Work order

**Build games on Pipeline.** Use the HDR path for new game features. Keep Device as the lightweight option and the default fallback for Night Shift while the new path is experimental. Prioritize visible gameplay defects, [1080p frame cost and download size](../examples/game/measure/README.md), then [live resource changes](streaming.md). Keep new fire, weather, hair, virtual geometry and showcase projects on hold. Revisit Vulkan if Linux or Android becomes a target.

**Night Shift.** [Meet the crew](night-shift.md#meet-the-crew) with **C**, use **V** to follow the clerk on foot and turn to watch the 23:07 leave. The [station and motion checks](progress.md#the-last-train) cover the game example.

**Game API follow-up.** [Night Shift](progress.md#night-shift-and-game-apis) now supports [live resolution changes and zoom](progress.md#zoom-and-change-resolution-in-play). Preserve the new near-miss test when changing interaction prompts. [Tidal Relay](../examples/orbit/README.md) exercises spawning, an overhead camera and streamed geometry. Measure culling, deformation and uploads at the same camera and resolution before enabling them by default.

**Completed in the viewer.** [Reload an animated prop](progress.md#live-asset-replacement) on both players, keep the old scene after a rejected import and [match a grade](controls.md#match-a-graded-capture) across tools. The sign and ticket exercise one viewer and one environment. Reload pauses rendering.

**Latest browser checks.** [Equivalent preset switches and texture checks](progress.md#equivalent-preset-switches-and-texture-checks) preserve the moving take and catch broken sampler references before packing. [Playback now survives a restored resize](progress.md#keep-playback-after-resize). Check ordinary play through high-speed turns and lighting transitions next. Prioritize a visible problem or repeated frame miss before further isolated tests.

**Separate application.** [Relay](../examples/relay/README.md) uses public animation and rendering calls for two Blender instruments. [Check the result](progress.md#relay-and-held-poses) before repeating the test. The next reuse check needs independent game content and motion, including actual previous positions.

[Inspect live cameras](progress.md#inspect-a-live-camera) with **G** and **P**. The latest normal-play misses occurred when the split targets changed. Follow these two game tasks next.

1. **Avoid a hitch when opening the second camera (P1.3, P2.3).** Compare the existing [retained layouts](progress.md#keep-camera-views-ready) under a real window resize and memory pressure with the ordinary fallback. Keep the memory bound. Make the low-hitch choice accessible to players if it preserves images and improves repeated cuts.
2. **Explain the cost of a view (P1.5).** Pair the [camera report](frame-stats.md) with a bounded estimate of active and retained target bytes. Validate against real target allocations on each API. Distinguish shared storage and opaque driver costs. Use the result for layout choice.

**Current decision.** Both combined phase checks are open. The [browser completion wait](progress.md#live-asset-replacement) reached 191.675 ms once. Keep the failed trace and capture scheduling on recurrence. A passing build or an isolated demo cannot close them. Work across Phases 1, 2 and 3 in parallel. Prioritize P3.3 when fixed content limits gameplay. Use the [test log](progress.md) to check existing results before repeating work.

## Parked issues

These investigations retain their original failures and still count against the affected production claims. Resume only on the stated trigger or a new user request.

| Issue | Keep for reproduction | Reopen when |
|---|---|---|
| P2.1 · Parcel contact | [The wrapper meets the floor](progress.md#inspect-a-live-camera) under the station roof. Use paused side views to check placement. Leave the geometry and directional bias alone. | A supported local shadow path can compare the grille spotlight on both views, or a typical drop shows a physical gap. |
| P1.5 · Native scene cost | [Studio](progress.md#estimate-albedo-detail) rose 0.04–0.09 ms at median trial p95 with mip inspection off. Use the existing raster path within its budget. | A game shows a meaningful loss or a separately compiled inspector can isolate the cost without a startup regression. |
| P1.3 / P2.3 · First mixed switch | [First use](progress.md#switch-resolution-with-the-camera) can miss 60 Hz. Keep one scale for both views when the first cut is critical. | The host knows both sizes before play or can prepare a replacement off the critical path. |
| P1.5 · Studio repeatability | [Two single-code differences](progress.md#inspect-a-shading-normal) on the D3D12 rangefinder. Use default mode for exact comparisons. | A change is visible, the difference grows, a deterministic Studio capture is required or draw-level evidence identifies a cause. |
| P1.4 · Train trim | [Door lamp and lettering](progress.md#follow-the-departing-train) step at 1×. Try 1.5× or 2×. | An important cue vanishes or a new coverage method can be compared on the saved route. |
| P2.5 · Brass filtering | [Same pack control](progress.md#match-blender-normal-direction). Use a single player for judging a bake. | A project needs matched filtering or a selectable sampler is available to measure at equal cost. |
| P1.4 / P2.3 · Brass glint and paper edge | [Fixed lens and time comparison](progress.md#ticket-highlight-and-paper-edge). Keep the current renderer. The alternative worsened the paper edge. | A normal play route shows the defect, or a new coverage method can handle the paper silhouette without losing the highlight. |
| P1.2 · Very small emitters | [0.375 px emitter](progress.md#measure-real-emitter-coverage). Both extraction orders missed 54 of 128 positions. Use larger shapes for cues. | A gameplay cue disappears or an approach supplies coverage that the four samples missed. |
| P1.5 · Browser submission spike | [Counter frame 292](progress.md#c18-counter-motion). Three repeats did not reproduce the miss. Keep the trace and the current submission path. | It recurs in play or a new trace can separate scheduling, upload and submission. |
| P1.3 / P2.3 · Offline Reference setting | [Lens sequence and limits](progress.md#what-changes-with-focus). Keep the option unavailable. | A converged reference is available for a specific feature decision or a project needs offline output. |

## Production requirements

“AAA” is the quality target for a stated workload and platform. **Planned** has no accepted implementation. **In progress** includes prototypes. **Experimental** has a runnable opt-in. **Verified** requires the row and all [common checks](qualification.md) on one candidate. A phase closes only when its rows also pass together. Keep creative approval separate.

## Phase 1 · Make the stock image look better

Use the rangefinder and the Blender railway hall as contrasting tests of ordinary mesh rendering. Preserve the existing single-frame viewer as the off control. Aim for readable dark metal, neutral whites, bright coloured signs and stable wire-sized detail in motion.

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P1.1 | [Colour management](controls.md#compare-just-the-tone-curve) · [Player evidence](progress.md#compare-the-same-shot) · [Live check](progress.md#live-asset-replacement) | Experimental | Selectable neutral and filmic output, white balance, saturation, contrast, controlled highlight compression and a graded reference. Compare two credible transforms, grey ramps, colour chart, skin and emissive hues. No clipped hue shifts or doubled encoding. |
| P1.2 | [HDR bloom](finish-oracle.md) · [Missing light](progress.md#follow-a-missing-light) | Experimental | Scale-aware, energy-tested highlights before display encoding. No star pattern, edge darkening, pulsing, fog over blacks or contaminated exposure and history. |
| P1.3 | [Quality presets](quality-plan.md) · [Live check](progress.md#live-asset-replacement) · [Relay](progress.md#relay-and-held-poses) · [Browser checks](progress.md#keep-playback-after-resize) · [Render targets and scale](display.md) · [In play](progress.md#zoom-and-change-resolution-in-play) · [Restore during a turn](progress.md#turn-past-the-counter) · [Scripted scale](progress.md#follow-the-departing-train) · [Multiple views](display.md) · [Local light](local-probes.md) · [Target reuse](progress.md#keep-camera-views-ready) · [Game checks](progress.md#two-playable-games) · [Mixed scales](progress.md#switch-resolution-with-the-camera) · [Web startup](progress.md#load-the-station-sooner) · [Retry](progress.md#recover-a-slow-start) | Experimental | Document Performance, Balanced, High, Cinematic and Reference by actual resolution, AA, lighting and cost. Select, fall back, resize and restore across both players. Reference uses converged sampling and reports its offline cost separately. |
| P1.4 | [Antialiasing and reconstruction](progress.md#isolate-a-stationary-flash) · [Motion rejection](progress.md#c23-ticket-bend-and-motion-rejection) · [Mixed samples](progress.md#rejecting-mixed-samples) · [Live check](progress.md#live-asset-replacement) · [Browser checks](progress.md#keep-playback-after-resize) · [Unjittered projection](cameras.md) · [Moving edges](progress.md#turn-past-the-counter) · [Train](progress.md#follow-the-departing-train) · [View history](display.md) · [Game checks](progress.md#two-playable-games) | Experimental | Stable thin detail through pan, light changes, occlusion, animated transparency and cuts. Test reactive masks, sharpening and changing render scale against a supersampled control. No trailing or disappearing lines. |
| P1.5 | [Camera counts](progress.md#inspect-a-live-camera) · [Mips](progress.md#estimate-albedo-detail) · [Inspector and frame comparison](viewer-review.md#find-a-one-frame-flash) · [Normals](progress.md#inspect-a-shading-normal) · [Queue trace](viewer-review.md#locate-a-browser-submission-spike) · [Slow frames](viewer-review.md#find-the-slowest-frames) · [CPU counters and pacing](frame-stats.md) · [Lines](draw-tools.md) · [Frame costs](../examples/game/measure/README.md) · [PSO cache](pipeline-cache.md) · [Game checks](progress.md#two-playable-games) | Experimental | Explain an image and a frame-time spike using depth, velocity, history, exposure, surface, shadow, light complexity, overdraw and mip views, draw and memory counters, per-pass GPU and submit times. Export a reproducible report. No diagnostics in ordinary frames. |

**Phase exit.** Switch the same scene from performance to cinematic and back under motion, using a documented preset in a fresh external application. Require a blind visual improvement over baseline, passing [image and timing gates](qualification.md) and exact recovery without stale state. Custom flight shaders do not qualify this path.

## Phase 2 · Bring projects to life

Exercise an authored sign, moving effects, a camera rack and an animated import. Use neutral and cinematic settings side by side. Keep the renderer free of scene names and application rules.

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P2.1 | [Ticket](progress.md#follow-a-dispatch-ticket) · [Decals and localized wear](progress.md#check-the-panel-receiver) · [Switch](night-shift.md) | Experimental | Clipped colour, normal and roughness layers adhere on corners and moving receivers. Validate depth, blend order and UVs through extreme angles and overlap. No bleeding onto unrelated surfaces. |
| P2.2 | [Particles and environmental effects](fx-runtime.md) · [Weather](weather.md) · [Transparent triangles](draw-tools.md#choose-a-transparent-path) · [Game checks](progress.md#two-playable-games) | Experimental | Reusable GPU simulation and fallback with deterministic emission, depth fades, sorted transparency, wind, animated sprites and trails. Test dust, rain, smoke and sparks through reversals and camera crossings with bounded live storage. |
| P2.3 | [Paused flight](progress.md#inspect-a-live-camera) · [Cinematic camera](optics.md#stage-camera-takes) · [Lens control](progress.md#what-changes-with-focus) · [Projection](cameras.md) · [Zoom](progress.md#zoom-and-change-resolution-in-play) · [Clerk camera](progress.md#the-last-train) · [Live lenses](game-optics.md) · [Switch cost](progress.md#keep-camera-views-ready) · [Game checks](progress.md#two-playable-games) · [Mixed scales](progress.md#switch-resolution-with-the-camera) | Experimental | Reproducible sensor, focal length, exposure, focus, aperture, shutter, camera paths and clean capture. Check depth of field, bokeh and motion blur against lens and time integration through foreground edges. |
| P2.4 | [Animated models](playback.md) · [Counter study](progress.md#c20-counter-lighting-and-motion) · [Ticket](progress.md#c23-ticket-bend-and-motion-rejection) · [Live check](progress.md#live-asset-replacement) · [Relay](progress.md#relay-and-held-poses) · [Skinning](skinning.md) · [Clerk motion](progress.md#the-last-train) | Experimental | Play, scrub, blend, restart and seek skinned and morphed clips. Match independent poses, bounds, normals, deformation motion vectors and shadows. Rejected loads leave the previous scene usable. |
| P2.5 | [Blender and glTF workflow](import-report.md#check-a-blender-camera) · [Evidence](progress.md#check-a-blender-import) · [Batch](import-report.md#check-several-exports) · [Live check](progress.md#live-asset-replacement) · [Relay](progress.md#relay-and-held-poses) · [Browser checks](progress.md#keep-playback-after-resize) · [Bytes and files](loading.md) · [Uniform rig](progress.md#the-last-train) · [Mirrored normals](progress.md#mirrored-normal-maps) · [Blender control](progress.md#match-blender-normal-direction) · [Glowing signs](progress.md#keep-a-static-sign-readable) · [PNG fallback](progress.md#keep-embedded-png-alternatives) · [Station finishes](../examples/game/surfaces.md) · [Game checks](progress.md#two-playable-games) · [Rig maps](progress.md#keep-the-rig-texture) · [JPEG](progress.md#compile-blender-jpeg-maps) · [UV selection](progress.md#keep-the-selected-uv-set) | Experimental | Predictable export, batch preparation and import report. Verify UV sets, cameras, lights, emissive textures, KTX2, Meshopt, Draco and extensions against known fixtures. Diagnose unsupported content before loss. Round trip a real authored asset in both hosts. |

**P2.5 scene authoring.** [Create meshes in C++](drawing.md) or use the existing importer. [Pocket Cosmos](progress.md#pocket-cosmos) tests generated geometry, shared materials and optional instancing on both players. The glTF extension and round-trip requirements stay open.

**P2.2 tools and primitives.** [Connect nodes](../examples/particle-lab/README.md#add-a-second-burst), [hit a moving or skinned mesh on CPU](fx-events.md#move-a-collision-mesh), or [bounce particles from moving triangles on the GPU](gpu-particles.md#pose-pairs). Use [ribbons](trails.md) and [volume lighting and refraction](medium.md) independently. [Current results](progress.md#water-and-moving-surfaces) extend the [previous checklist](progress.md#particle-lab). Remaining work includes large moving receivers, outdoor weather, depth crossings and independent application timing.

**P2.2 study.** Track [The Last Coal](last-coal-plan.md#6-order-of-work) separately from the mixed rig, weather, trails and depth controls. Its fire and smoke are experimental custom passes. Both players offer [optional spatial sound and music](../examples/last-coal/audio/README.md) with **M**. [Audio and replay checks](progress.md#the-last-coal--sound) cover the example. Start with the [CPU emitters](fx-runtime.md), [GPU particles](gpu-particles.md) and [grid transport](flow.md). See the [renderer boundary audit](progress.md#renderer-boundary-audit) and the separate [fire walkthrough](pyro.md). Compare the [new grain burn](../examples/last-coal/review/README.md#compare-the-wood-and-flame) with the [seventh take](progress.md#the-last-coal--seventh-take). [Compare reflections](../examples/last-coal/review/README.md#compare-the-water) with **P** and [watch the new film](../examples/last-coal/README.md#record-the-film).

**Phase exit.** Deliver an independently reusable scene and short tutorials from Blender export to a recorded shot. The shot must combine all five features, survive edits, cuts, toggles, free flight and reload, and pass Phase 1 again. A CPU geometry helper or a bind-pose preview alone cannot close these rows.

## Phase 3 · Handle production scale

Live scene changes can proceed alongside Phases 1 and 2. Keep both combined checks and their quality and performance tests active as the renderer scales. Review implementation, tests and measurements together. Return specific defects for revision and independently trace critical visual or timing regressions before accepting changes.

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P3.1 | GPU-driven drawing · [CPU submission baseline](progress.md#pocket-cosmos) · [Indirect draws](culling.md) | Experimental | Wire the existing visibility work into the standard pipeline. Zero false rejects against unculled and exhaustive shadow controls through turns, edits and teleports. Show a measured win over CPU submission. |
| P3.2 | Automatic geometry LOD · [Static meshes](lod.md) | Experimental | Generate and select levels with measurable screen error. Preserve silhouettes, masks, skinning, contacts and casters. Test every boundary in both directions. |
| P3.3 | Geometry and texture streaming · [Async loads](loading.md) · [Live changes](streaming.md) · [Tidal Relay](../examples/orbit/README.md#run-the-streaming-soak) · [Game checks](progress.md#two-playable-games) | Experimental | Travel through more than four times the residency budget with asynchronous reads, eviction and pressure. Simulate failed, late and reordered reads. Recover without holes, stale data, duplicate objects or growth. |
| P3.4 | Render graph · [Explicit target lifetime](display.md) | Planned | Validate declarations, hazards, transient aliasing, subresources and lifetimes. Compare deterministic captures and peak memory with the explicit path. Reject cycles and invalid access before submission. |
| P3.5 | Hardware compatibility · [1080p targets](../examples/game/measure/README.md) · [Hardware results](progress.md#two-playable-games) | Experimental | Qualify a second real GPU class with budgets declared beforehand, native and browser. If Linux or Android becomes a target, evaluate native Vulkan using the same contracts. Exercise device loss, capability reporting and unsupported feature fallback. |

**Phase exit.** Two unrelated large projects must survive thirty minutes of repeat travel, mutation, pressure and return with stable residency, zero validation errors, no upload-induced stalls above 33 ms and passing visuals and costs. The current qualification target stays RTX 4090. Other hardware is an explicit future expansion.

## Phase 4 · Specialized high-fidelity rendering

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P4.1 | Global illumination and reflections | Planned | Compare multi-bounce diffuse and rough specular transport against converged references. Include off-screen sources, moving blockers, leakage, energy, reflection stability and disocclusion. |
| P4.2 | Characters · [Skinning](skinning.md) | Experimental | Skin scattering, eyes, hair and scalable deformation must survive close-ups, backlight, changing expressions, motion and dense crowds. Match measured or licensed references and accurate contacts. |
| P4.3 | Vegetation | Planned | Species variation, two-sided transmission, wind and distant coverage must hold from ground to canopy. No visible cards, detached roots, repetition, pops or unstable shadow detail. |
| P4.4 | Water, weather and atmosphere · [Atmosphere controls](weather.md) | Experimental | Test shoreline, refraction, reflection, spray, fog, clouds and low sun as a coupled system. Verify continuity and extinction against analytic and converged solutions. |
| P4.5 | Virtual geometry and texturing | Planned | Stress high-detail scans and large texture sets far beyond residency. Preserve seams, material identity, contact and subpixel detail under pressure with a graceful fallback. |

**Phase exit.** Repeat the earlier release gates on an interior with moving characters and an outdoor traversal combining vegetation, water and weather. Independent reviewers must find no unresolved visible failures on held-out routes. Publish supported distances, quality, memory and performance per workload.

## Updating progress

When a capability changes, update the game-use table, work order and affected production row together. Keep the [log](progress.md) current with the revision or source fingerprint, activation, evidence, remaining failure and next decisive check. Keep technical sign-off separate from art direction. These phases do not supersede the individual [many-light](many-lights.md) or other experimental feature limits.
