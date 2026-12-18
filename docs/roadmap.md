# RaySynapse production roadmap

18 December 2026 · [Build and limits](build.md) · [Test protocol](qualification.md) · [Implementation log](progress.md) · [Engineering review and priorities](phase-review.md)

The goal is a renderer that gives a new project a credible image, stable motion and predictable cost through documented public interfaces. “AAA” here is a project acceptance bar for a stated workload and platform. It is not a certification or a promise that every asset will look good.

**Reading the table.** Planned means no accepted implementation. In progress includes prototypes. Experimental requires a runnable opt-in. Verified requires the row's evidence and all common checks on a single candidate. A phase closes only when its rows also pass **together**. Preserve measurements even when a design fails. Creative approval belongs to the project owner.

## Phase 1 · Make the stock image look better

Use the rangefinder and the Blender railway hall as contrasting tests of ordinary mesh rendering. Preserve the existing single-frame viewer as the off control. Aim for readable dark metal, neutral whites, bright coloured signs and stable wire-sized detail in motion.

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P1.1 | [Colour management](controls.md#compare-just-the-tone-curve) · [Player evidence](progress.md#compare-the-same-shot) | Experimental | Selectable neutral and filmic output, white balance, saturation, contrast, controlled highlight compression and a graded reference. Compare two credible transforms, grey ramps, colour chart, skin and emissive hues. No clipped hue shifts or doubled encoding. |
| P1.2 | [HDR bloom](finish-oracle.md) · [Missing light](progress.md#follow-a-missing-light) | Experimental | Scale-aware, energy-tested highlights before display encoding. No star pattern, edge darkening, pulsing, fog over blacks or contaminated exposure and history. |
| P1.3 | [Quality presets](quality-plan.md) | Experimental | Document Performance, Balanced, High, Cinematic and Reference by actual resolution, AA, lighting and cost. Select, fall back, resize and restore across both players. Reference uses converged sampling and reports its offline cost separately. |
| P1.4 | [Antialiasing and reconstruction](progress.md#isolate-a-stationary-flash) · [Motion rejection](progress.md#c23-ticket-bend-and-motion-rejection) · [Mixed samples](progress.md#rejecting-mixed-samples) | Experimental | Stable thin detail through pan, light changes, occlusion, animated transparency and cuts. Test reactive masks, sharpening and changing render scale against a supersampled control. No trailing or disappearing lines. |
| P1.5 | [Inspector and frame comparison](viewer-review.md#find-a-one-frame-flash) · [Queue trace](viewer-review.md#locate-a-browser-submission-spike) · [Slow frames](viewer-review.md#find-the-slowest-frames) | Experimental | Explain an image and a frame-time spike using depth, velocity, history, exposure, surface, shadow, light complexity, overdraw and mip views, draw and memory counters, per-pass GPU and submit times. Export a reproducible report. No diagnostics in ordinary frames. |

**Phase exit.** Switch the same scene from performance to cinematic and back under motion, using a documented preset in a fresh external application. Require a blind visual improvement over baseline, passing [image and timing gates](qualification.md) and exact recovery without stale state. Custom flight shaders do not qualify this path.

## Phase 2 · Bring projects to life

Exercise an authored sign, moving effects, a camera rack and an animated import. Use neutral and cinematic settings side by side. Keep the renderer free of scene names and application rules.

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P2.1 | [Decals and localized wear](progress.md#check-the-panel-receiver) | Experimental | Clipped colour, normal and roughness layers adhere on corners and moving receivers. Validate depth, blend order and UVs through extreme angles and overlap. No bleeding onto unrelated surfaces. |
| P2.2 | [Particles and environmental effects](fx-runtime.md) | Experimental | Reusable GPU simulation and fallback with deterministic emission, depth fades, sorted transparency, wind, animated sprites and trails. Test dust, rain, smoke and sparks through reversals and camera crossings with bounded live storage. |
| P2.3 | [Cinematic camera](optics.md#stage-camera-takes) · [Lens control](progress.md#what-changes-with-focus) | Experimental | Reproducible sensor, focal length, exposure, focus, aperture, shutter, camera paths and clean capture. Check depth of field, bokeh and motion blur against lens and time integration through foreground edges. |
| P2.4 | [Animated models](playback.md) · [Counter study](progress.md#c20-counter-lighting-and-motion) · [Ticket](progress.md#c23-ticket-bend-and-motion-rejection) | Experimental | Play, scrub, blend, restart and seek skinned and morphed clips. Match independent poses, bounds, normals, deformation motion vectors and shadows. Rejected loads leave the previous scene usable. |
| P2.5 | [Blender and glTF workflow](import-report.md#check-a-blender-camera) · [Evidence](progress.md#check-a-blender-import) · [Batch](import-report.md#check-several-exports) | Experimental | Predictable export, batch preparation and import report. Verify UV sets, cameras, lights, emissive textures, KTX2, Meshopt, Draco and extensions against known fixtures. Diagnose unsupported content before loss. Round trip a real authored asset in both hosts. |

**P2.5 scene authoring.** [Create meshes in C++](drawing.md) or use the existing importer. [Pocket Cosmos](progress.md#pocket-cosmos) tests generated geometry, shared materials and optional instancing on both players. The glTF extension and round-trip requirements stay open.

**P2.2 tools and primitives.** [Connect nodes](../examples/particle-lab/README.md#add-a-second-burst), [hit a moving or skinned mesh on CPU](fx-events.md#move-a-collision-mesh), or [run static mesh contacts and child chains on the GPU](particle-batch.md#use-a-larger-receiver). Use [ribbons](trails.md) and [volume lighting and refraction](medium.md) independently. [Current results](progress.md#grain-and-motion) extend the [previous checklist](progress.md#particle-lab). Remaining work includes GPU motion, weather, depth crossings, independent application use and timing.

**P2.2 study.** Track [The Last Coal](last-coal-plan.md#6-order-of-work) separately from the mixed rig, weather, trails and depth controls. Its fire and smoke are experimental custom passes. Both players offer [optional spatial sound and music](../examples/last-coal/audio/README.md) with **M**. [Audio and replay checks](progress.md#the-last-coal--sound) cover the example. Start with the [CPU emitters](fx-runtime.md), [GPU particles](gpu-particles.md) and [grid transport](flow.md). See the [renderer boundary audit](progress.md#renderer-boundary-audit) and the separate [fire walkthrough](pyro.md). Compare the [new grain burn](../examples/last-coal/review/README.md#compare-the-wood-and-flame) with the [seventh take](progress.md#the-last-coal--seventh-take). Judge the smoke and dying flame during the camera move.

**Phase exit.** Deliver an independently reusable scene and short tutorials from Blender export to a recorded shot. The shot must combine all five features, survive edits, cuts, toggles, free flight and reload, and pass Phase 1 again. A CPU geometry helper or a bind-pose preview alone cannot close these rows.

## Phase 3 · Handle production scale

Begin Phase 3 when Phases 1 and 2 have both passed their combined checks. Keep their quality and performance tests active as the renderer scales. Review implementation, tests and measurements together. Return specific defects for revision and independently trace critical visual or timing regressions before accepting changes.

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P3.1 | GPU-driven drawing · [CPU submission baseline](progress.md#pocket-cosmos) | Planned | Wire the existing visibility work into the standard pipeline. Zero false rejects against unculled and exhaustive shadow controls through turns, edits and teleports. Show a measured win over CPU submission. |
| P3.2 | Automatic geometry LOD | Planned | Generate and select levels with measurable screen error. Preserve silhouettes, masks, skinning, contacts and casters. Test every boundary in both directions. |
| P3.3 | Geometry and texture streaming | Planned | Travel through more than four times the residency budget with asynchronous reads, eviction and pressure. Simulate failed, late and reordered reads. Recover without holes, stale data, duplicate objects or growth. |
| P3.4 | Render graph | Planned | Validate declarations, hazards, transient aliasing, subresources and lifetimes. Compare deterministic captures and peak memory with the explicit path. Reject cycles and invalid access before submission. |
| P3.5 | Hardware compatibility | Planned | Qualify a second real GPU class with budgets declared beforehand, native and browser. Evaluate native Vulkan using the same contracts. Exercise device loss, capability reporting and unsupported feature fallback. |

**Phase exit.** Two unrelated large projects must survive thirty minutes of repeat travel, mutation, pressure and return with stable residency, zero validation errors, no upload-induced stalls above 33 ms and passing visuals and costs. The current qualification target stays RTX 4090. Other hardware is an explicit future expansion.

## Phase 4 · Specialized high-fidelity rendering

| ID | Deliverable | Stage | Required result |
|---|---|---|---|
| P4.1 | Global illumination and reflections | Planned | Compare multi-bounce diffuse and rough specular transport against converged references. Include off-screen sources, moving blockers, leakage, energy, reflection stability and disocclusion. |
| P4.2 | Characters | Planned | Skin scattering, eyes, hair and scalable deformation must survive close-ups, backlight, changing expressions, motion and dense crowds. Match measured or licensed references and accurate contacts. |
| P4.3 | Vegetation | Planned | Species variation, two-sided transmission, wind and distant coverage must hold from ground to canopy. No visible cards, detached roots, repetition, pops or unstable shadow detail. |
| P4.4 | Water, weather and atmosphere | Planned | Test shoreline, refraction, reflection, spray, fog, clouds and low sun as a coupled system. Verify continuity and extinction against analytic and converged solutions. |
| P4.5 | Virtual geometry and texturing | Planned | Stress high-detail scans and large texture sets far beyond residency. Preserve seams, material identity, contact and subpixel detail under pressure with a graceful fallback. |

**Phase exit.** Repeat the earlier release gates on an interior with moving characters and an outdoor traversal combining vegetation, water and weather. Independent reviewers must find no unresolved visible failures on held-out routes. Publish supported distances, quality, memory and performance per workload.

## Updating progress

For each change update the affected row and [log](progress.md) with the revision or source fingerprint, activation, evidence, remaining failure and next decisive check. Keep technical sign-off separate from art direction. These phases do not supersede the individual [many-light](many-lights.md) or other experimental feature limits.
