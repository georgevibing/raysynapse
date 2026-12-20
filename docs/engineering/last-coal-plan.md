# RaySynapse VFX · The Last Coal

**Research and qualification plan · 18 December 2026**

This plan records the fire experiment. The [current work order](../roadmap.md#work-order) determines when development on it resumes. The demo uses custom WebGPU passes. For reusable game effects, start with the [effect APIs](../game-api.md#what-can-i-add-later).

[Project gates](../qualification.md) · [Roadmap](../roadmap.md) · [Current evidence](../progress.md)

A gust pushes a flame sideways through a gap in two split logs. One side of the iron bowl falls into shadow. A flake lifts, turns once, glows at its broken edge and lands on wet stone. The flame straightens before the smoke does. You can walk behind the fire, repeat the gust or cut the fuel. All three views have to tell the same story.

[API](#1-the-developer-experience) · [Library](#2-the-library) · [Fire](#3-the-first-scene) · [Alternatives](#4-which-implementation-wins) · [Acceptance](#5-what-counts-as-convincing) · [Work order](#6-order-of-work)

## 18 December · Fractures, smoke and refracted light

**P2.2 comparison against f4a3caa.** Freeze 1672 × 941, four samples, seed 42, exposure 1 and the original camera. Compare the old two optical controls, grain burn alone and all three together. Reject a visible gap at a flame root, stripes that slide over stationary wood, a puddle that obscures a rock boundary, smoke that lights up after the fuel runs out, or a discontinuity at the edge of a hot surface. Keep the existing frame, memory and incremental limits below. Reserve a new reverse view for the final test.

- **Where fuel escapes.** [Zhang and colleagues](https://ira.lib.polyu.edu.hk/bitstream/10397/108024/1/Zhang_Smouldering-To-Flaming_Transition_Wood.pdf) studied how air and radiation in char cracks promote a return to flame. Their specimens and airflow differ from these logs. Use the same coordinates on the wood and in the adjacent cells. Let the surface keep a fixed pattern while changing how much gas comes out. Check against this [wood fire close-up](https://commons.wikimedia.org/wiki/File:Wood_fire_closeup_%283837206924%29.jpg).
- **What gives a flame its shape.** [Nguyen, Fedkiw and Jensen](https://physbam.stanford.edu/papers/stanford2002-02.pdf) distinguish a thin reacting front from the radiation of hot products. [Houdini Pyro](https://www.sidefx.com/docs/houdini/pyro/pyro.html) separates transported fields from [the shading response](https://www.sidefx.com/docs/houdini/nodes/vop/pyroshadercore.html). Here the fuel band and reaction field choose the hot sheet. Cooler blue emission stays close to the wood. This grid cannot resolve actual millimetre cracks or recover chemical species.
- **How smoke reads.** Look for layers between the flame and the cool background. The [cinematographers of Smoke](https://sony-cinematography.com/dp-francois-dagenais-csc-weaves-together-fire-and-light-with-the-sony-venice-2-for-smoke/) and [Pieter de Vries on lighting a campfire](https://pieterdevries.com.au/2021/06/25/lighting-a-campfire-scene/) informed the separation of warm side light from cool backlight. Inspect the wind reversal and the darker curls after cutoff. No footage or photos enter the renderer.
- **How far to follow light.** [The equation of transfer](https://www.pbr-book.org/4ed/Light_Transport_II_Volume_Rendering/The_Equation_of_Transfer) includes incident light from every direction. Compare [Wrenninge’s reduced contrast approximation](https://history.siggraph.org/wp-content/uploads/2022/10/2015-Talks-Wrenninge_Art-Directable-Multiple-Volumetric-Scattering.pdf) and [Unreal's scattering octaves](https://dev.epicgames.com/documentation/unreal-engine/volumetric-clouds?application_version=4.27) with a spatial gather. Here six directions and two intervals per direction reuse two channels of the shadow cache. The diffuse second bounce reaches 12.5 cm and uses local incoming attenuation. Occlusion from thin solids between those samples is unresolved.
- **How to keep the stone still.** [Tracing in nonconstant media](https://www.research.autodesk.com/app/uploads/2023/03/ray-tracing-in-nonconstant.pdf_recJjrglGoCYKWvdj.pdf) motivates integrating the direction along the curved path. Keep [the depth guards](../medium.md#why-these-approximations) and attenuate screen displacement where the lens already defocuses the background. Test with and without bending at fixed exposure. The analytical ramp and shell controls are in [medium tests](../../engine/render/medium-tests.cpp).

## Starting point

At [a510d67](https://github.com/georgevibing/raysynapse/tree/a510d67f2e2a4826af8792f587e7facd86384a49), [the existing API](https://github.com/georgevibing/raysynapse/blob/a510d67f2e2a4826af8792f587e7facd86384a49/docs/fx.md) can generate seeded CPU particles and sort billboards within an emitter. At that revision, particles competed with skinned motion. [The current viewer](../fx-runtime.md#repeat-the-range-check) separates their ranges. [P2.2](https://github.com/georgevibing/raysynapse/blob/a510d67f2e2a4826af8792f587e7facd86384a49/docs/roadmap.md) is Experimental. It covers reusable particles, wind, trails, depth fades and transparency. Interactive combustion and luminous volumes require additional work. Track them separately so one attractive shot cannot qualify the entire system.

## 1. The developer experience

**Make the first effect simple, the second effect editable and a bad frame reproducible.** A developer should be able to copy a small example, change a physical parameter and understand what the renderer did. An agent should be able to do the same from files and structured diagnostics without opening an editor.

### The first minute

Start with [caller-defined particle emitters](../fx-runtime.md). Provide a position, velocity, lifetime and particle count. Use the same state across cameras and supply your own drawing code. For larger sets, [GPU simulation and sorting](../gpu-particles.md) accept a host shader. [Grid transport](../flow.md) works independently of any particle source.

[The Last Coal](../../examples/last-coal/README.md) is one application of those tools. It owns the geometry, three fuel sources, reaction model, light extraction, sparks, ash, sound and artistic choices. The table below describes the wider research goals. It includes future work.

| What someone wants | Contract to provide |
|---|---|
| A spark or a thousand impacts | One-shot and batched emission from a span. Batch nearby compatible events. Retain independent culling and stable event IDs. |
| A moving torch | A persistent handle that can detect stale references. Attach to a transform or animated surface. Support pause, resume, restart, drain, immediate removal and a defined teleport policy. |
| A specific look | A versioned, text-based recipe describing sources, initialization, updates, events and outputs. Store units, coordinate spaces, defaults and valid ranges. Preserve unknown-version errors and the last working effect after a failed reload. |
| A custom effect | Compose typed modules. Declare reads, writes, bounds, dependencies, capacity and supported devices. Keep a documented extension point for shared shaders and host-provided fields. |
| A predictable result | Choose strict mode or an explicit fallback policy. Report the requested and actual implementation, lost features, memory and reason. A missing required input produces a useful error. |

Use one set of definitions for C++ parameter keys, recipe validation, editor controls, CLI schema and reference docs. Compile recipes into immutable plans that list live attributes, memory, bounds, batch breaks and required inputs. Keep changing values out of the pipeline configuration that controls temporal history. Never reset unrelated history because the wind changed.

### The agent workflow

1. **Discover** available modules, units, examples, schema version and device limits in JSON. Distinguish an unsupported feature from an unmeasured one.
2. **Validate** a small recipe offline. A failure identifies the path, received value, legal range and repair. Report worst-case memory before allocating it.
3. **Run and inspect** with a chosen seed, tick and camera. Save a replay containing the exact recipe, asset hashes, input events, renderer revision, device settings and state checkpoints. Provide deterministic replay from tick zero if no checkpoint exists.
4. **Diagnose** with views for particle age, contacts, field slices, emission, transmittance, light contribution, invalid history, overdraw and bounds. Export live and reserved counts, dropped events, uploads, timings and unavailable counters.
5. **Compare and ship** through headless capture and benchmark commands with stable exit codes and structured output. Compile every published snippet, run the tutorials, regenerate the command reference and check links in CI. Update docs, roadmap and evidence with each feature.

**Usability test proposed for release.** After a clean host build, two independent agents and a developer unfamiliar with the API should each be able to add smoke in ten lines or fewer, attach it, change wind, diagnose a deliberate capacity error and reproduce one captured tick. Target five minutes to the first effect. Record time, wrong turns and outside help. Keep any untested audience marked open.

[Niagara's Lyra example](https://dev.epicgames.com/documentation/en-us/unreal-engine/niagara-systems-as-a-service) motivates shared batches. [Unity's attribute model](https://docs.unity3d.com/Packages/com.unity.visualeffectgraph@17.0/manual/Attributes.html) motivates dropping unused state. [Effekseer's API](https://github.com/effekseer/Effekseer/blob/master/Dev/Cpp/Effekseer/Effekseer.Manager.h#L460-L529) illustrates why stopping emission and killing an instance need different controls.

## 2. The library

Keep recipes, deterministic math and CPU controls in the portable render layer. Put scheduling, storage, rendering and shared Slang kernels in the device layer. Leave scene construction, art choices, cameras and gameplay with the host. Integrate with the renderer's existing pass ownership and future render graph.

| Layer | Deliverable and decisive test |
|---|---|
| Time and identity | Fixed simulation ticks, input events stamped by tick, stable seeds per source and spawn ID. Interpolate presentation at 30, 60 and 120 Hz. Exercise pause, reversal via replay, duplicate views, seek, device loss and recovery. |
| Lightweight particles | Keep analytical motion for simple dust and ballistics. Compare with fixed steps. Guarantee a documented bounded CPU path for supported recipes. Preserve the existing low-level API. |
| Stateful GPU particles | Bounded live and free lists, stable prefix compaction, indirect draws and separately compacted visible lists. Compare dense and compact updates at low and high occupancy. Independent buffers must let a skinned model and particles move together. |
| Events and interaction | Capped child events, explicit overflow counters and deterministic priorities. Start with planes and signed-distance obstacles, then swept hits, moving surfaces, wind and shared velocity grids. Screen-depth collision is optional and view dependent. Gameplay cannot depend on GPU readback. |
| Drawing | Sprites, animated atlases, velocity streaks, ribbons, trails, mesh fragments and beams. Use stable depth order across emitters, soft depth contacts and correct linear blending. Break trails on teleports. Attenuate particles behind smoke and test interleaving within the volume. |
| Volumes and light | A shared representation for density, emission, velocity and optical properties. Accept live fields and cached volumes. Support depth termination, in-scattering, shadows, light on nearby surfaces, reflections and bounded distortion. |
| Scale and budgets | Cull conservatively including shader displacement. Bound per-view work, events, grid memory and transient resources. Offer visible quality tiers and stable transitions. Compare spatial batches with one instance per event. Disabled effects release their resources after in-flight work retires. |
| Authoring and delivery | Hot reload, inspectable presets, timeline controls, replay, generated documentation, effect packs and a minimal C++ host. Keep authoring tools and debug fixtures out of release builds. |

Study [Wicked Engine](https://github.com/turanszkij/WickedEngine/blob/master/WickedEngine/wiEmittedParticle.cpp#L76-L96) and [Hanabi](https://github.com/djeedai/bevy_hanabi/blob/main/src/render/mod.rs#L127-L139) for GPU pool management. Derive randomness from identity and tick so varying allocation order cannot change a replay. Compare stable sorting against [layered weighted transparency](https://graphicsinterface.org/proceedings/gi2021/gi2021-22/) on dense overlapping plumes, including reversing cameras. Reject ordering changes that visibly alter the result.

For portability, split dependent work into dispatches. Respect [WebGPU resource usage](https://www.w3.org/TR/webgpu/#resource-usages) and [indirect draw restrictions](https://www.w3.org/TR/webgpu/#dom-gpurendercommandsmixin-drawindirect). Use explicit [D3D12 barriers](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12). Start with FP32 arithmetic and separate sampled and writable volumes. Treat optional features as measured optimizations.

**Reuse after the fire.** First prove dust, rain, drifting smoke and sparks for P2.2. Then demonstrate a moving torch, a welded seam with hot metal and a steam jet striking a moving obstacle. Later add weather, spray, surface wetness, impact marks, explosions, magical trails and large sparse volumes only as their workloads justify them. Coordinate decals, weather, lighting and render graph work with their existing owners.

## 3. The first scene

**The Last Coal** is a close-up study of a low forged-iron brazier on rain-dark stone at blue hour. Keep the environment small. Cool backlight reveals thin smoke. A bright sky behind one camera angle exposes halos. A brass fastener, a matte stone and a wet patch give three different readings of the same moving light.

### What the viewer can do

Open on an ember through a crack in the log. Pull back until the individual flame roots merge overhead. A brief side gust exposes the coals and lifts a flake of ash. Orbit past the iron rim to see the smoke backlit. Let the viewer take control at any point, reverse the wind, stop fuel, pause, step and replay. Use the existing free-flight and return convention. Keep an independent rear route and an unseen sequence of inputs for final review.

### How to build it

**01 · Establish a real reference.** Gather rights-cleared wood-only footage at known scale, normal speed, fixed exposure and white balance. Record fuel, airflow, camera distance and lens where known. Hold one view and one motion sequence back. Compare flame occupancy, tip motion, smoke contrast, ember arcs and reflected-light changes. The [Fire Actioncam dataset](https://huggingface.co/datasets/jna-358/fire_actioncam) can help study motion after correcting capture and playback rates. Mixed-fuel shots cannot establish a wood-only colour or burn rate. [NIST's time-lapse](https://www.nist.gov/el/fcd/wildland-urban-interface-fire-smoke-characterization/fewc109) is useful for slow progression. Register sources, licences and hashes before use.

**02 · Build the fuel and its supports.** Model three split logs with irregular ends, lifted bark, real gaps, chips and blackened recesses. Include the ash lip, layered charcoal, grate joints, hammered rim, fasteners, feet and their contact with the stone. Inspect from 10 cm, underneath and behind. Detail that changes silhouette, parallax or cast shadow needs geometry. Build a matching low-cost obstacle representation and check narrow gaps survive voxelization.

**03 · Make the wood change more slowly than the gas.** Use surface patches for available fuel, heat, moisture proxy, char depth and glow. Feed gas from exposed heated patches. Let char insulate the interior, ash break away and embers cool after the flame vanishes. [FlameForge](https://jonathank.de/research/paper/flameforge/index.html) informs the solid phases. Full structural combustion remains outside this first real-time model. [Wood-crib experiments](https://link.springer.com/article/10.1007/s10973-024-13453-5) support flame roots between sticks as well as over the bed.

**04 · Give the plume a cause.** Start with a bounded 3D grid and a fixed 60 Hz simulation. Transport velocity, fuel, heat, reaction progress and soot. Approximate air mixing, buoyancy, expansion and cooling. Solve pressure against the intended expansion, enforce solid boundaries and let the plume escape through open faces. Substep fast motion and track leakage through the grate. Compare first-order transport with limited MacCormack correction. Track pressure residual, wall flux, negative values and field decay. See [Nguyen, Fedkiw and Jensen](https://www-graphics.stanford.edu/papers/fire-sg02/), [Houdini Pyro](https://www.sidefx.com/docs/houdini/pyro/flames.html) and [GPU Gems](https://developer.nvidia.com/gpugems/gpugems3/part-v-physics-simulation/chapter-30-real-time-simulation-and-rendering-3d-fluids).

**05 · Shape the moving edges.** Flames should fold, join, neck down and shed tips. Let vortices develop at the scale of the source. [Research on buoyant flames](https://www.cambridge.org/core/journals/journal-of-fluid-mechanics/article/abs/vortexdynamical-scaling-theory-for-flickering-buoyant-diffusion-flames/EE22B627BA8D03DF81720571E4B2CDCA) explains why one global flicker frequency is a poor control. Compare a denser simulation with [flow-advected turbulence](https://www.cs.cornell.edu/~tedkim/WTURB/). Watch slow playback for texture sliding, stretching, repeating patterns and resets.

**06 · Render transparent heat and incandescent soot.** Integrate along the camera ray in linear HDR up to the nearest opaque surface. Build a spectral reference for hot soot, then fit a small lookup using temperature and optical thickness. Keep reaction emission independent. Introduce a faint blue reaction zone only where the reference supports it. Test for featureless white cores, orange outlines and colour shifts with exposure. See [Pegoraro and Parker](https://www.sci.utah.edu/~vpegorar/research/2006_EGWNP.pdf).

The [current scattering shader](https://github.com/georgevibing/raysynapse/blob/a510d67f2e2a4826af8792f587e7facd86384a49/engine/device/shaders/volumes.slang#L135-L175) skips zero extinction and zero density. That is a limitation for a future luminous medium. The first test should be a transparent slab that still emits. For constant extinction σ, step length d and per-length emission plus in-scattering q, use the [transfer equation](https://www.pbr-book.org/4ed/Light_Transport_II_Volume_Rendering/The_Equation_of_Transfer).

~~~text
Segment transmittance    T = exp(−σd)
Segment radiance         L = q (1 − T) / σ
Limit as σ approaches 0  L = q d
~~~

Use a numerically stable small-depth branch. Skip a region only when conservative bounds include emission, extinction and added detail. Test clean emission, pure absorption, mixed media, step refinement and accelerated versus exhaustive traversal against double precision.

**07 · Give smoke its own lifetime.** Form soot in fuel-rich pockets and reduce it where mixing and heat permit oxidation. Let the moving plume persist after fuel cutoff. Vary absorption and scattering with burn phase. Start with directional single scattering, fire and skylight self-shadowing. Compare an approximate multiple-scattering term against a high-sample reference. [Biomass smoke measurements](https://agupubs.onlinelibrary.wiley.com/doi/full/10.1029/2005GL024838) and [NIST angular measurements](https://tsapps.nist.gov/publication/get_pdf.cfm?pub_id=861092) motivate the controls. Avoid treating one species' measurements as universal.

**08 · Light the whole scene from the flame.** Accumulate emitted energy into stable spatial regions. Compare shadowed regional lights with a denser integration at the rim, under the grate, across the stone and in reflection. A flame moving behind wood must immediately change the lit side. Test against a simple single-light control for leaks, lag, energy jumps and false highlights. Keep fast direct light current. Filter slower ambient terms separately, following the [Naughty Dog production study](https://history.siggraph.org/wp-content/uploads/2022/08/2020-Talks-Kovalovs_Volumetric-Effects-of-The-Last-of-Us-Part-Two.pdf).

**09 · Finish with embers, ash and refraction.** Couple sparks and curled flakes to the same velocity field. Give them different mass, drag, cooling, spin, collision, rebound and settling. Let settled flakes glow briefly and leave a mark only where supported. Apply heat distortion only to background rays that cross hot gas. Reject distortion across foreground silhouettes. Verify the shot with glow, distortion, grading and motion blur switched off separately.

**10 · Preserve detail in motion.** Compare full-resolution small steps with depth-aware half-resolution integration and full-resolution repair at edges. Inspect 4× MSAA coverage around the grate. Reproject slowly changing smoke with velocity and reject history on disocclusion, cuts and large changes. Keep fast flame fronts current. Check camera entry, the edge of the simulation domain and smoke crossing bright and dark backgrounds.

### What to watch in the live comparison

- **Flame and wind.** [Wētā FX](https://www.wetafx.co.nz/assets/Uploads/PDFs/siggraph2023_fire.pdf#page=2) compared the brightness of captured and simulated flames over time. Their torch is a different fuel source. Inspect separate jets in the gaps, rather than imposing a single flicker frequency on the whole bed. Compare how smoke and flame split around the windward log. [Wind experiments](https://www.fs.usda.gov/rm/pubs_journals/2015/rmrs_2015_mcallister_s001.pdf#page=9) illustrate why fuel arrangement matters.
- **Reflected light.** The campfire lighting in [There Will Be Blood](https://theasc.com/article/there-will-be-blood-cinematography-robert-elswit/) used spatially distributed light. Here the simulation itself drives the light regions. At 5 seconds check the reflected tip in the foreground pool, then the shadow at the opposite rim during the gust. Compare receiver brightness at a fixed exposure.
- **Ash and extinction.** [Firebrand measurements](https://research.fs.usda.gov/download/treesearch/63043.pdf#page=5) and the [EPA Ireland wood-burn photographs](https://www.epa.ie/publications/research/reports/Research_Report_324.pdf#page=90) help separate changes in projected flake area from changes in radiance. Check that hot seams, grey ash and dead carbon remain distinguishable after the flame goes out. The short take compresses the cooling period for inspection.
- **Fuel.** A scan of [a charred log](https://www.blendkit.com/asset-gallery-detail/17587d63-20b3-4bb4-a490-caa5725dbb68/) was intended for the background. The close view instead uses original splits and fractures and [two registered surface scans](../../examples/last-coal/surfaces/README.md). No reference footage or third-party models ship with the example.

Test the first sample along each camera ray at the centre, over a narrow range and over the full step. [Ray Marching Fog With Blue Noise](https://blog.demofox.org/2020/05/10/ray-marching-fog-with-blue-noise/) illustrates how the sample pattern trades visible bands for grain. Compare the same detached curl at 8.27 seconds at source resolution. Inspect motion separately for flicker. Keep the sequence fixed while paused.

## 4. Which implementation wins

Use the same geometry, camera, inputs, exposure and display transform for all candidates. Build one offline high-resolution pyro sequence and a slow numerical rendering control to separate simulation quality from image quality. Only actual RaySynapse output counts as the live demo.

| Candidate | Why test it | Reason to reject it |
|---|---|---|
| A · Live dense 3D flow | Direct input response, arbitrary views, small distribution size. Start here. | Gas leaks, excessive diffusion, insufficient detail or failed frame budget. |
| B · Authored sparse volume | High-detail control for a fixed performance. Test [sparse tiles and streaming](https://dev.epicgames.com/documentation/en-us/unreal-engine/sparse-volume-textures-in-unreal-engine) and [temporal reconstruction](https://history.siggraph.org/wp-content/uploads/2022/09/2019-Talks-Museth_Retiming-of-Fluid-Simulations-for-VFX.pdf). | Fetch stalls, visible loops, double fronts or high transfer cost. A fixed take cannot qualify as interactive. |
| C · Live flow with transported detail | Recover fine structure while keeping the main plume responsive. Compare procedural detail with authored near-source fields. | Disconnected motion, repeating edges, visible seams or delayed reaction to inputs. |
| D · Animated cards and sprites | Low-cost comparison for distant effects and an explicitly labelled reduced tier. | Flat silhouettes, failed orbit or missing contact light disqualify it for the close-up. |

[Three.js's WebGPU fire example](https://raw.githubusercontent.com/mrdoob/three.js/dev/examples/webgpu_volume_fire.html) is useful for browser feasibility. [NVIDIA Flow](https://nvidia-omniverse.github.io/PhysX/flow/index.html) informs sparse block limits. [Housemarque's Saros account](https://blog.playstation.com/2026/06/17/the-vfx-tech-behind-saros-from-ngp-to-graphite/) informs combining authored and interactive effects. If pressure dominates, compare a conventional solver with [Ubisoft's compact Poisson filters](https://github.com/ubisoft/ubisoft-laforge-Poisson-Filters) using the same solid boundaries.

### What the numbers say before profiling

Two velocity and two scalar RGBA16F grids, two R32F pressure grids and divergence total 44 bytes per cell. At 64 × 128 × 64 that is 22 MiB. At 96 × 192 × 96 it is 74.25 MiB. Obstacles, light, scratch, events, uploads, depth and history add to both. At the larger size 16 simple pressure sweeps imply 864 MiB of logical reads and writes per tick before caching. Profile bandwidth early.

A 128 × 256 × 128 cached sequence with just two 8-bit channels costs 8 MiB per dense frame, or 192 MiB/s at 24 frames per second before compression. Measure real occupancy, decode time, bandwidth, startup and random access before adopting it for the web.

**Proposed internal targets** for the incremental effect are at most 4 ms added GPU p95, 0.5 ms added CPU submission p95 and 160 MiB of peak additional GPU allocations. Confirm available headroom in the baseline first. The whole-frame limits below always apply. These are engineering targets and arithmetic estimates. See [the test log](../progress.md) for measured runs and explicit resource sizes.

### Water and the reflected fire

The old study traced the plume over simplified bowl shapes. A dark mass could occupy a real opening and the feet had no matching reflection. [Jensen, Legakis and Dorsey](https://graphics.stanford.edu/~henrik/papers/egwr99/egwr99.pdf) separate water inside a porous surface from a layer on top. Keep dark, rough damp stone outside the pool. Let one interface above the submerged stone handle the sharp reflection. [Dielectric Fresnel](https://pbr-book.org/4ed/Reflection_Models/Specular_Reflection_and_Transmission) provides the angle dependence. At normal incidence with indices 1 and 1.333 the reflected fraction is about 2%. At a grazing angle it approaches one.

[Vlachos, Isidoro and Oat](https://chrisoat.com/papers/Vlachos-Isidoro-Oat_Rippling_Refractive_And_Reflective_Water.pdf) describe perturbing reflected and transmitted lookups. Compare the virtual camera and plane clipping in [Three.js Water](https://github.com/mrdoob/three.js/blob/dev/examples/jsm/objects/Water.js) and the extra scene cost and off-screen visibility in [Unreal's planar reflection guide](https://dev.epicgames.com/documentation/en-us/unreal-engine/planar-reflections-in-unreal-engine). The example reflects vertices, clips below the interface and reuses depth storage. It integrates current flame radiance along reflected rays up to solid surfaces. Partial samples use a separate clear ray. The bed lookup rejects foreground samples. At an edge it falls back to the original bed. Small ripples approximate parallax. Overlapping mirrors, fully hidden transmitted surfaces, reflected sprite sparks and caustics are outside this model.

[Replay the comparison](../../examples/last-coal/review/README.md#compare-the-water). Reject secondary sharp highlights on submerged stones, gaps behind the smoke, floating feet, a solid silhouette across an opening or a lost image at the screen edge. Compare the original with both optics enabled. Allow at most 4 ms added GPU p95 and 0.5 ms added submission p95, in addition to the whole-frame limits. See the [water review](../progress.md#water-and-moving-surfaces).

## 5. What counts as convincing

### Proposed visual review

Before tuning, lock a neutral baseline, camera paths, exposure, seed and reference ranges. Compare like-for-like footage at real speed, then inspect slow motion, stills and magnified crops. Real fires differ from take to take. Compare their observable behaviour rather than subtracting unrelated pixels.

| Review | Measure or inspect | Reject immediately |
|---|---|---|
| Flame | Height occupied half the time, tip-height distribution, upward speed, temporal spectrum, root attachment and fine folds | Hovering roots, flat cards, rhythmic pumping, uniform orange mass |
| Smoke | Backlit transmittance, curl motion, shadow, delay after cutoff, continuity across the volume edge | Grey blobs, repeated noise, instant disappearance, box-shaped cutoffs |
| Contact and light | Time-aligned radiance and colour on stone, brass, wet reflection and surfaces occluded by logs | Light through solid wood, delayed shadows, drifting highlights |
| Motion and integration | Gust, reversal, moving obstacle, ember landing, camera entry, orbit, cut, replay and rear view | Ghosting, popping, edge halos, boiling detail, visible loops or changed state after replay |

Use independent normal-speed reviews with randomized labels and identical display settings. Each reviewer records timestamps and the most visible flaw before seeing the technique. Proposed threshold for the online showcase is a median of **9/10 or higher in each category** from at least three independent reviewers on each player, with no unresolved critical defect. Include human feedback before making a claim about human perception. Keep visual scores, engineering qualification and owner approval separate.

After a failure, isolate the first wrong signal in fuel, flow, emission, transmittance, light, history or display. Change one variable, replay the identical inputs and preserve both outcomes. After two failed variations on the same error, return to primary research or a shipped implementation and change the method. Reserve fresh unseen motion for the final candidate. If the bar is missed, record the failure, cost and next experiment.

### Existing RaySynapse qualification

Follow the [project qualification guide](https://georgevibing.github.io/raysynapse/docs/qualification/). The RTX 4090 is the production target. Integrated graphics can inform future reduced tiers.

- Test D3D12 raster and Chromium hardware WebGPU at 1672 × 941 with 4× MSAA. Verify the active effect, sample count, camera and tick through the timing entry point. Keep readbacks out of timing.
- Interleave at least three trials per variant on each backend. Each trial has at least 60 warmup and 360 measured frames. Every trial must pass GPU p95 ≤16.67 ms and p99 <20 ms, CPU submission p95 ≤4 ms and p99 ≤8 ms, and total explicit GPU payload below 1 GiB.
- Include simulation, list building, transfers, fallback, light, shadow and composition. Report unsupported timestamps, cold start, display pacing, pressure, device, driver and every stall above 33 ms separately.
- Exercise 0, 1, 1,024 and 65,536 particles at 30, 60 and 120 Hz, depth ordering, interruption, capacity overflow, culling and simultaneous rig motion. Check exact repeats and restored disabled output on each API. Investigate every visible cross-API difference.
- Require a public example, a clean independent host and a separate real consumer on the same tested revision. Verify documentation, release packaging and extracted players. Leave unsupported combinations open.

## 6. Order of work

Each row needs reproducible evidence, limitations and a next check. Keep P2.2 and the new luminous-volume work independently reviewable.

- [x] **V0 · Coordinate.** Recheck the live revision and active edits. Agree on file ownership, shared interfaces, GPU windows and test routes. Preserve other sessions' work.
- [x] **V1 · Establish truth.** Register references, record the off baseline and freeze review criteria. Prove the clear emitting slab, absorption, mixed media and occlusion on both players. Publish expected and observed values.
- [x] **V2 · First visible proof.** Run the same small fire between two pieces of wood on both players. Show a continuous orbit, gust and cutoff with fixed exposure and bloom off. Deliver synchronized motion, a pass breakdown and the first visible defect. Keep this ahead of a full editor or broad preset catalogue.
- [x] **V3 · Develop in parallel.** One worker owns recipes and deterministic GPU particles. A second owns flow and volume transport. A third owns the detailed brazier and matched reference. The integrator owns shared boundaries, player integration, timing and review. Serialize hardware timings.

- [x] **V4 · Shallow water study.** The [reflection pass](#water-and-the-reflected-fire) shares the current simulation. Inspect [the evidence](../progress.md#water-and-moving-surfaces) for the controls and costs.
- [x] **V5 · Replay the camera.** Windows and WebGPU replay all 540 scripted frames, including a gust, fuel cutoff and three cuts. The [stereo film](../../examples/last-coal/README.md#record-the-film) uses the Windows 4K capture.
- [x] **V6 · Particle primitives.** [Moving receivers](../particle-batch.md#move-a-receiver), [sampled CPU paths](../fx-events.md#catch-a-rotating-tip) and [lifetime curves](../particle-batch.md#change-size-and-colour-over-life) have public examples and hardware checks. A second application's measured use remains open.

**V4–V6 checkpoint · 18 December.** [The optics comparison](../progress.md#particle-lab) now includes two independent controls for scattered light and heat distortion. [Particle Lab](../../examples/particle-lab/README.md) exercises the reusable CPU and GPU primitives on two other inputs. Compare the hot plume with a measured reference and a higher-sample offline render. Keep the two switches off while the motion, peak memory and second application checks remain open.

- [ ] **V4 · Choose the method.** Compare live, authored and hybrid approaches. Record rejected variants and performance. Integrate the winner with shadowed scene light, smoke, embers, ash, reflections and heat distortion.
- [ ] **V5 · Review and repeat.** Run the independent critique loop, held-out motion, stress cases and performance gates. Verify the simplest API in a clean host. Close only passing rows.
- [ ] **V6 · Prove reuse.** Complete P2.2 controls and the independent application. Coordinate the real consumer check, opt-in and disabled paths, public renderer first, then the private consumer pin and release checks. Keep private assets and evidence private.
- [x] **V7 · Prepare the web demo.** Ship the same effect through the public WebGPU player. Offer a lightweight poster, user-initiated live mode, visible quality and performance settings, controls for wind and fuel, replay, reduced motion and a clearly labelled video for unsupported devices. Measure cold load and repeated entry. Verify the final encode, then link the recipe, tutorial, evidence and known limits.

**Rendering alternatives tested.** The live solver now transports a tracer for subcell detail. The [Horizon cloud study](https://media.gdcvault.com/GDC%2B2022/Speaker%2BSlides/TheReal-timeVolumetricSuperstormsOfHorizonForbiddenWest_Schneider_Andrew.pdf#page=26) motivates coarse occupancy checks before expensive samples. Conservative expanded 8³ blocks reproduced the reference high frame exactly on Windows, but the web overhead still exceeded the 4 ms incremental target. The next comparison moves shadow integration into a shared field, following the separation of lighting from integration in [Frostbite](https://advances.realtimerendering.com/s2015/index.html). Authored sparse volumes, cards and an offline reference remain open.

**First review deliverable** — A matched, unedited clip from each player showing a gust, changing shadows, flame extinction and continuing smoke. Include the exact replay inputs, the simplest working C++ call, frame cost and a candid comparison with the real reference. This is the earliest useful point to judge the approach before spending time on a polished trailer.
