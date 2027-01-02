# How the game features were measured

These are historical trials and design notes. The linked guides give current settings. Keep the failed controls when you repeat the tests. In the early lighting notes, “4× games” refers to the test with four samples and temporal history. None of the included games ships that combination.

## ambient-occlusion 74

[Current guide](../ambient-occlusion.md)

#### Why GTAO

| Approach | Used by | Result here |
|---|---|---|
| The near-field obscurance kernel in `shaders/obscurance.slang` | Application passes in this repository | Point samples in a sphere, no cosine weight. It has no reference to match and darkens open planes at grazing angles |
| Scalable Ambient Obscurance ([McGuire et al. 2012](https://research.nvidia.com/publication/2012-06_scalable-ambient-obscurance)) | Many engines since 2012 | Cheaper per sample, but an obscurance estimate with a tuned falloff. The 90° crease would be matched by tuning, not by construction |
| GTAO (chosen) | Call of Duty, XeGTAO, Unreal Engine's GTAO option | Horizon integration has a closed-form cosine weight, so a double-precision reference with the same depth image decides the error. The crease is within 0.035 of it on both backends |

Differences from XeGTAO: slices turn about the view vector, not the screen normal, so wide views stay unbiased away from the centre; each pixel is divided by its open-plane integral (above); and the field is applied in the next frame's camera pass instead of a separate composite, so only ambient terms are touched. XeGTAO's bent normals and specular occlusion are not exported.

## ambient-occlusion 86

[Current guide](../ambient-occlusion.md)

Two compute dispatches per view and frame, after the camera pass. GPU time of the camera pass with the occlusion passes, from timestamps in a benchmark build at 1672 × 941 on an RTX 4090 under D3D12, a wall and floor filling the view, two runs. Indicative: the cost grows with the pixels covered and does not depend on the scene's triangles.

| Tier | Directions × steps | Added GPU time |
|---|---|---|
| Off, or not reserved | | 0 (camera pass 0.07–0.08 ms either way) |
| `low` | 2 × 4 | 0.45–0.46 ms |
| `medium` (default) | 3 × 6 | 0.82–0.85 ms |
| `high` | 4 × 10 | 1.48–1.55 ms |

Browser times were not measured. Re-measured on 20 December 2026 after the reset handling, two runs each: low 0.46–0.47 ms, medium 0.83–0.86 ms and high 1.47–1.52 ms with history; with motion restarted every frame, medium 0.83–0.87 ms and high 1.50–1.60 ms, the same within noise.

## ambient-occlusion 101

[Current guide](../ambient-occlusion.md)

- Moving objects: occlusion is one frame late, and with temporal blending the field keeps a moving occluder's shadow for up to 15 frames. In kit-check, over six checkpoints and outside a 135-pixel strip at each side, a pan with a 2 cm sideways move a frame leaves 423 pixels more than 2 codes darker than the same frame held still, at most 5; a ball rolling 1 cm a frame leaves 12,196, at most 26, and 11,895, at most 20, while the camera pans. Before 20 December 2026, when a moving `Effects::center` restarted motion every frame, the roll left 1,680, at most 20: the one-frame lag alone. A moving centre now keeps history, so a walking game measures as above. A still view keeps every pixel but one within 1 code over 120 frames. These fail the moving-object limits: the trail and the one-frame lag both block the claim. A field without history of its own shortened the trail but varied the still view by more than its bound, and was not kept (see the test log). See the [parked entries](../roadmap.md#parked-issues).

## ambient-occlusion 113

[Current guide](../ambient-occlusion.md)

### Tests

- `raysynapse-ambient-occlusion-tests` checks the settings, the history, reset and cut rules, the constants the devices upload, and the horizon kernel against a double-precision reference that marches cosine-weighted rays through the same depth image: an open plane from 90° down to 5°, also for each pixel on its own and beside the sky, a 90° crease, a thin post in front of a far wall and an orthographic view. The reference reads the same depth model as the kernel, so it checks the integration, not the depth reconstruction. It runs in `make check`.
- `kit-check <new folder> --occlusion --debug` then `node examples/kit-check/check.mjs --occlusion <folder>` checks the GPU on Windows. `node examples/kit-check/check.mjs --occlusion --web <player> <new folder>` checks Chromium. Both measure an open plane at four angles, a crease in perspective, orthographic and at 4× against the CPU reference, the halo beside a thin post, direct light alone at 1× and 4× and with a local light, a still view, a pan and a rolling ball against the same frames held still, each with a fixed and with a moving `Effects::center` (which must measure the same), each kind of cut, the contact under a ball at 1× and 4×, a surface moved by its vertex function and a bent stalk against the same shapes placed there, the atmosphere, sun cascades, volumetric fog, a render target, a surface shader, layered terrain (unchanged by occlusion while the wall and ball beside it darken), the low and high tiers and every refused combination. The still view, the pan and the rolls fail their frozen limits and are parked: the check prints each one with its recorded figure and its limit, and names a figure above its record as a regression. It exits with an error while any limit fails.
- `kit-check <new folder> --terrain --debug` (or `--web`) ends its Stage mode with a trench 3 m wide and a cliff 8 m high in a stock material, drawn with occlusion off and on: at least 1,000 pixels must be 3 codes darker and none lighter. 20,173 pixels on D3D12 and 20,172 in Chromium, at most 19 codes, in the trench and at the cliff's foot. The layered ground in `--occlusion` stays byte-identical with occlusion on.

## animation-graph 160

[Current guide](../animation-graph.md)

- **Measured** on one thread of the test PC: 1,000 characters with 48 joints, a three-state graph with a 1D space, root motion and one limb take about 5.8 ms per update in total, about 6 µs each. This was an indicative reading taken while other builds shared the computer. Run `raysynapse-graph-tests --bench` from a release build to repeat it.

## animation-graph 172

[Current guide](../animation-graph.md)

### How it was chosen

- **Blending** follows [ozz-animation's BlendingJob](https://github.com/guillaumeblanc/ozz-animation/blob/master/src/animation/runtime/blending_job.cc): weighted sums with rotations flipped onto one hemisphere and normalized, per-joint mask weights, and additive layers that scale the rotation from identity.
- **2D blend spaces** follow [Godot's AnimationNodeBlendSpace2D](https://github.com/godotengine/godot/blob/master/scene/animation/animation_blend_space_2d.cpp): a Delaunay triangulation, barycentric weights inside and the closest point on an edge outside. The alternative considered was gradient band interpolation (Johansen, *Automated Semi-Procedural Animation for Character Locomotion*, 2009, used by Unity's freeform blend trees). It needs no triangulation but costs O(n²) per evaluation and does not clamp outside the samples. The triangulation reproduces each sample exactly and is cheap with few samples.
- **Transitions** are cross-fades that sample both states, with a held pose for interruptions, the approach of Unity's Mecanim and Godot's state machine. The alternative was inertialization (David Bollo, [*Inertialization: High-Performance Animation Transitions in Gears of War*](https://www.gdcvault.com/play/1025165/Inertialization-High-Performance-Animation-Transitions), GDC 2018), which evaluates only the destination and decays the offset. It is cheaper during a blend and handles interruptions more naturally, but it needs per-joint velocities and a tuned decay. The cross-fade gives the exact blend the tests check and is the familiar behavior. Inertialization is a reasonable follow-up.
- **Two-bone IK** uses the law of cosines for the knee, then swings the limb onto the target and turns the bend plane toward the pole, as in Daniel Holden's [*Simple Two Joint IK*](https://theorangeduck.com/page/simple-two-joint) and ozz's [`IKTwoBoneJob`](https://github.com/guillaumeblanc/ozz-animation/blob/master/src/animation/runtime/ik_two_bone_job.cc). ozz also softens targets near full reach and blends the correction from identity by weight. RaySynapse clamps instead of softening and blends by weight the same way. CCD or FABRIK handle longer chains but iterate and do not give an exact, stable knee plane for a leg.
- **Look-at** spreads the turn over a chain, each joint taking an equal share of what remains, clamped by a per-joint limit. ozz's [`IKAimJob`](https://github.com/guillaumeblanc/ozz-animation/blob/master/src/animation/runtime/ik_aim_job.cc) aims a single joint with no limits. Its [look-at sample](https://github.com/guillaumeblanc/ozz-animation/blob/master/samples/look_at/sample_look_at.cc) runs it over a chain from the head down to the spine, with a fixed partial weight for each joint and full weight for the last so the target is reached. The graph distributes the turn root first in equal shares and adds per-joint limits instead.

The contracts are tested in [graph-tests.cpp](../../raysynapse/animation/graph-tests.cpp) with a synthetic walker. Stage on both skinning paths is tested in [the Stage tests](../../raysynapse/stage/tests.cpp).

## exposure 55

[Current guide](../exposure.md)

#### Why a trimmed histogram

| Approach | Used by | Result here |
|---|---|---|
| Plain mean of the brightest channel, blended by a fixed factor each frame | [Godot 4 `luminance_reduce.glsl`](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/effects/luminance_reduce.glsl) | A lamp in 0.5% of a dark frame drags the mean far brighter. The blend factor ties speed to frame rate |
| Log-average luminance | Reinhard et al. 2002 and many engines | Steadier, but the lamp still moves it. In the CPU test a 14 EV emitter on 0.5% of the pixels shifts the log-average by more than 1 EV |
| Histogram with percentile trim (chosen) | Unreal Engine eye adaptation, [Lagarde & de Rousiers 2014](https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf) §5.1 | The same emitter moves the card by 0.000 EV. Rates in 1/s keep the speed the same at any frame rate |

The 1.2 factor and K = 12.5 follow the saturation-based exposure in Lagarde & de Rousiers, section 5.1. The rates take Unreal Engine's default numbers (speed up 3, speed down 1) but as exponential rates in 1/s, where Unreal's are EV per second. The exponential step is exact at any frame rate and a large change closes faster than a small one. Unreal meters the bright end by default; here the trim is symmetric about the median, so a game that wants highlights to decide can raise `low` and `high`.

#### High-key scenes

Mean metering makes every scene average out to mid-grey. A scene lit bright on purpose, like the starter's sunlit pale ground, comes out darker than its author lit it, and a night scene comes out brighter. Positive compensation restores a high-key scene. Measured at compensation 0 on the High preset, against each project's own fixed `Lighting::exposure`:

| Scene | Fixed exposure, EV100 | Mean of 10–90% | Highlights, 50–95% |
|---|---|---|---|
| Starter, opening view | −0.26 | 1.57, 1.8 EV darker | 1.74, 2.0 EV darker |
| District street at frame 540 | −0.26 | 0.43, 0.7 EV darker | 1.01, 1.3 EV darker |
| Night Shift concourse at frame 180 | −0.43 | −2.02, 1.6 EV brighter | −1.22, 0.8 EV brighter |

Weighting the highlights helps the night scene and makes both daylight scenes darker, so the default stays the trimmed mean. The starter's +1.8 is its metered EV100 minus its fixed exposure, 1.57 − (−0.26): automatic exposure then opens at the brightness the starter had before, and still adapts from there. A game should choose its compensation the same way, from the exposure its art was lit for. Run once at compensation 0, read `pipeline.exposure()->metered`, and set compensation = metered − log2(1 / (1.2 · `Lighting::exposure`)). A positive result brightens a high-key scene and a negative one darkens a night scene.

## exposure 91

[Current guide](../exposure.md)

### Tests

- `raysynapse-output-tests` checks metering, adaptation at 30, 60 and 120 Hz, the tone curve and encoding against double-precision references. It runs in `make check`.
- `kit-check <new folder> --exposure --debug` then `node examples/kit-check/check.mjs --exposure <folder>` checks the GPU on Windows: metering, adaptation, jittered temporal history while adapting and after manual, automatic and HDR switches against fresh references, bloom while adapting, per-target readings and a target swap, 4× samples, the atmosphere and the refused ray-traced combination. `node examples/kit-check/check.mjs --exposure --web <player> <new folder>` checks Chromium. `--agree <folder> <folder>` compares the two backends' readings, which must be within 0.05 EV.

## finish 89

[Current guide](../finish.md)

#### Choose the pyramid's strength

The pyramid spreads a little of every light over the whole frame, as glare does in a lens. Near-black pixels rise even far from the brightest areas. Measured on D3D12 against the same frame without bloom, counting pixels whose brightest channel is below code 40:

| `bloom` | Starter High, frame 50 | District, frame 150 | Whole-frame mean change |
|---|---|---|---|
| 0.15 | +4.4 codes mean, 12 largest | +4.3 mean, 18 largest | +0.07 and +0.49 codes |
| 0.06 | +1.8 mean, 5 largest | +1.8 mean, 8 largest | +0.04 and +0.20 codes |

The starter's Medium and High and District ship 0.06. Coming from the local filter, start at 0.4 times its strength (0.15 becomes 0.06): the lift scales with strength. At either strength the cyan eyes and antennas of the starter and District show no ring of their own in zoomed captures. They are only a little brighter than their surroundings, so what bloom adds there is the veil. For a visible halo make the source brighter, not the bloom stronger. The halo grows with the source's excess over its surroundings: at 0.06 a 2 pixel source 10 times as bright as a mid-grey surface around it adds no code at all, and one 100 times as bright adds a faint ring of 1 to 2 codes. Raise the material's emissive strength until the source is about 100 times its surroundings for a faint ring at the shipped strength. A weaker pyramid has a smaller halo, and 8-bit rounding does not shrink with it, so its frame-to-frame change is a larger share: in the starter's first 60 frames the largest step of the whole-frame halo was 7.8% at 0.06 against 3.2% at 0.15, about the same size in display light (9.8 and 9.7 units). Around the emitters it was 15.2% against 9.5% (1.4 and 2.0 units).

The [display shader](../../raysynapse/device/shaders/display.slang) applies white balance, tone mapping, contrast, saturation and a single sRGB conversion for SDR. The filmic curve maps peak `p` to `p(p + 0.15) / (p² + 0.7p + 0.25)`. Above unity, it gradually removes up to half of the highlight chroma. Contrast preserves black, the grey pivot and white. A common chroma scale keeps all channels in gamut without clipping them individually.

## fog 103

[Current guide](../fog.md)

#### Choosing this method

The froxel volume follows [Wronski 2014](https://bartwronski.files.wordpress.com/2014/08/bwronski_volumetric_fog_siggraph2014.pdf) and [Hillaire 2015](https://www.ea.com/frostbite/news/physically-based-unified-volumetric-rendering-in-frostbite) (energy-conserving integration of each slice, `S·(1 − T)/σ`). The shipped [Godot volumetric fog](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/environment/volumetric_fog_process.glsl) uses the same structure: power-curve slices, a 16-entry jitter, one sun shadow tap per froxel, history mixed by a constant and front-to-back accumulation. This one adds a neighbourhood limit on the history.

The alternative compared was a per-pixel ray march in the style of [Bevy's volumetric fog](https://github.com/bevyengine/bevy/blob/main/crates/bevy_pbr/src/volumetric_fog/volumetric_fog.wgsl): sharper shafts, but its cost grows with pixels times steps for every light, and transparent surfaces need a second march. A froxel grid costs the same for any number of surfaces and transparent layers and runs at a fixed resolution, which keeps the frame cost predictable. Its price is resolution: lighting changes faster than a froxel are blurred.

## fog 111

[Current guide](../fog.md)

Indicative D3D12 GPU times on an RTX 4090 at 1672 × 941 from `kit-check --fog-cost` (median of 300 frames, sun only, a small room):

| Grid | Froxels | Frame GPU time | Added |
|---|---|---|---|
| No `fogTile` | – | 0.165 ms | – |
| Tile 16, fog empty | 105 × 59 × 64 | 0.165 ms | 0 |
| Tile 16 × 64 | 105 × 59 × 64 | 0.219 ms | 0.05 ms |
| Tile 8 × 64 | 209 × 118 × 64 | 0.270 ms | 0.11 ms |
| Tile 8 × 128 | 209 × 118 × 128 | 0.390 ms | 0.23 ms |
| Tile 4 × 64 | 418 × 236 × 64 | 0.650 ms | 0.49 ms |
| Tile 8 × 64 with three sun cascades | 209 × 118 × 64 | 0.338 ms | 0.11 ms |
| Tile 8 × 64, a cut every frame | 209 × 118 × 64 | 0.318 ms | 0.15 ms |

The last row is the frame after a cut, which takes 8 samples per froxel: 0.05 ms more than a frame with history. More local lights in a cluster add to the inject pass. The first frame with fog allocates the shared buffers, a few milliseconds on the CPU clock.

## fog 157

[Current guide](../fog.md)

### Check it

[kit-check](../../examples/kit-check/README.md#volumetric-fog) runs the measured checks on both backends: `kit-check <new folder> --fog --debug` then `node examples/kit-check/check.mjs --fog <folder>`, or `--fog --web <player folder> <new folder>` in Chromium. Add `--games` to both to move `Effects::center` 1 mm a frame, as a game that centres the sun map on its player does. With a still centre, the stability, render target and resize checks also fail with fog off, through a flicker of sun-map stripes in the scene's own history ([parked](../roadmap.md#parked-issues)); the run reports the fog's figures away from it beside them. The pan fails in both runs (see [Limits](../fog.md#limits)). The CPU tests in [fog-tests.cpp](../../raysynapse/device/fog-tests.cpp) check the slice spacing and the column integration against closed forms.

The grader reports the recorded value and the frozen limit for stability, pan, target and resize separately. A smaller error can still miss the limit. The command exits nonzero while any miss remains and calls out regressions separately. Use the same backend and `--games` setting for comparisons. Capture older browser runs again to include the backend tag.

See also [weather](../weather.md) for sprite and per-draw fog, [volume transport](../medium.md) for the reference math, and the [forward Device's fog](../forward.md).

## hdr-display 70

[Current guide](../hdr-display.md)

### Tests

On a real display run the starter with `playtest.exe --hdr-probe 300 [--debug]`. It plays the tour in a window, presses **5** at frames 100 and 200 and prints `output()` every 30 frames and after each press:

```
hdr-probe frame=90 hdr=1 format=R16G16B16A16_FLOAT scRGB (linear Rec.709, 1 = 80 nits) peak=445.761 displayPeak=445.761 paperWhite=203 reason=""
hdr-probe frame=102 hdr=0 format=R8G8B8A8_UNORM sRGB peak=0 displayPeak=0 paperWhite=0 reason=""
```

`kit-check <new folder> --exposure --debug` renders three HDR cards and a HUD panel offscreen with `Hdr::always`, saves `.pfm` and `.png` files, and `node examples/kit-check/check.mjs --exposure <folder>` compares each value with the CPU reference within one FP16 code. The browser run checks the canvas configuration and the screenshot codes. With no view, `pipeline.present(hud, {.25f, .5f, .75f, 1})` should show a coloured background and HUD at the same paper white. Set `Config::offscreenClear` to that colour before creating a D3D12 offscreen pipeline to match the resource clear hint. The check reads both regions separately on each backend. See [automatic exposure](../exposure.md#tests).

### Sources

- ITU-R [BT.2100](https://www.itu.int/rec/R-REC-BT.2100) for HDR signal levels and ITU-R [BT.2408](https://www.itu.int/pub/R-REP-BT.2408) for the 203-nit reference white.
- Microsoft, [Using DirectX with high dynamic range displays and Advanced Color](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/high-dynamic-range) for scRGB and display detection.
- W3C [WebGPU, GPUCanvasToneMapping](https://www.w3.org/TR/webgpu/#gpucanvastonemapping) and Chrome's [What's New in WebGPU (Chrome 129)](https://developer.chrome.com/blog/new-in-webgpu-129) for the extended canvas.
- Lagarde & de Rousiers, [Moving Frostbite to Physically Based Rendering 3.0](https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf), for the pre-exposed pipeline the output pass sits on.

## indirect-light 68

[Current guide](../indirect-light.md)

The **default-tier target remains 2.0 ms** at 1672 × 941, 1×. These indicative RTX 4090 D3D12 camera medians use 120 frames after 60 warmups. The off control took 0.054 ms and one wall took 0.119 ms at grid 4. A ceiling of 32 down-facing 0.30 m panels at 1 m missed the target badly before the cap.

| Grid per axis | 32 panels before the cap | At the cap today |
|---|---:|---:|
| 2 | 9.71 ms | 8 panels, 0.754 ms |
| 4 (default) | **38.4 ms** | 4 panels, 0.723 ms |
| 8 | 154.8 ms | 2 panels, 0.796 ms |

[Run the cost check](../../examples/kit-check/README.md#indirect-light) with `--indirect-cost`. The 32-panel rows now check for refusal. These timings exclude CPU work, shader setup and presentation. Browser timing and production pacing remain open. The cap bounds visibility tests, without a frame-time guarantee. Each view repeats CPU work proportional to potential cells × (2 + local lights) × rectangles per frame. Fragment work grows with lit cells × rectangles.

## indirect-light 80

[Current guide](../indirect-light.md)

At grid 4 on both backends, the sunlit red wall gave **21.8% mean RGB irradiance error within 1 m** (0.02–0.98 m, limit 30%). The mid strip alone (0.30–0.90 m) gave 7.33%. The first 0.02–0.29 m was 46.4% low. [Four bright scallops at contact, enlarged 4×](../indirect-sun-4x.png) show where the cells become visible. The [turn test](../progress.md#bound-indirect-light-work) also misses its 4-code limit at this edge. Avoid close contact shots with large sources.

### Why rectangles

A screen-space gather could reuse the horizon depth walk and recover fine on-screen detail. It loses both the emitter and blockers outside the image. A sun map keeps the emitter in light space but has no receiver-to-emitter visibility. On the [kit check](../../examples/kit-check/README.md#indirect-light) that gather returned 15.58% as much indirect light in the closed room as in the lit room. Explicit blockers brought that ratio to zero. The tradeoff is the extra geometry description.

The area approximation follows [Bunnell, GPU Gems 2, chapter 14](https://developer.nvidia.com/gpugems/gpugems2/part-ii-shading-lighting-and-shadows/chapter-14-dynamic-ambient-occlusion-and). [Laine et al., Incremental Instant Radiosity](https://research.nvidia.com/sites/default/files/pubs/2007-06_Incremental-Instant-Radiosity/laine2007egsr_paper.pdf) use shadowed virtual point lights with cached visibility. For a small number of surfaces we can instead trace the short segments analytically. [OGRE-Next](https://raw.githubusercontent.com/OGRECave/ogre-next/master/Components/Hlms/Pbs/src/InstantRadiosity/OgreInstantRadiosity.cpp) samples diffuse colour and merges nearby virtual lights. [Q3Map2](https://raw.githubusercontent.com/id-Software/GtkRadiant/master/tools/quake3/q3map2/light_bounce.c) subdivides diffuse emitters. Fixed cells avoid a change of sample pattern as the viewer turns. No code or assets were imported.

## lighting-motion 3

[Current guide](../lighting-motion.md)

**19 December 2026 · P1.1–P1.4 · Experimental.** A moving emitter can pulse when its light spreads across two pixels. A wire can flicker when history reuse changes abruptly at a depth edge. Try these controls independently on D3D12 raster and WebGPU.

## lighting-motion 7

[Current guide](../lighting-motion.md)

For bloom on moving lights, use [`BloomFilter::pyramid`](../finish.md#bloom-pyramid). It conserves light, so a moving source keeps its halo. In `kit-check --bloom`, a one-pixel emitter panned in 1/8 pixel steps kept its halo energy within 0.06% (1×) and 0.65% (4×) of the mean, where the local filter varied by 29% at 4×. In a 120-frame scripted run of District at `bloom = 0.15`, the largest frame-to-frame change in total halo was 4.5% with the pyramid and 226% with the local filter, and round the crowd's small cyan emitters 26% and 173% (peak to peak 78% and 229%), matched on D3D12 and WebGPU. In the starter's first 60 frames at `bloom = 0.15` the total halo's largest step fell from 13.8% to 3.2% and the emitters' from 14.7% to 9.5%, but the emitters' peak to peak did not fall (52.5% against 48.3%): it follows the robot turning. At the shipped `bloom = 0.06` the halo is smaller and 8-bit rounding a larger share of it: District's largest step was 8.8% over the frame and 22.2% round the emitters, the starter's 7.8% and 15.2%, with a peak to peak round the starter's emitters of 78.9%. See the [test log](../progress.md#bloom-that-holds-still-on-moving-lights). Sources smaller than a pixel still pulse because the raster misses them: draw them with the [filtered emitter](../../raysynapse/render/emitter.hpp). The starter uses the pyramid on Medium and High. The controls below compare the older approach.

## lighting-motion 11

[Current guide](../lighting-motion.md)

**20 December 2026 · rendering P1.4 · Not solved on the stock path.** With one jittered sample per pixel, a wire, a railing slat or a small lamp narrower than a pixel is hit in some frames and missed in others. The stock resolve then rejects history at the wire, because the stored depth belongs to whichever surface the last sample hit. In a pan the wire turns into dashes that crawl, and small lights flash. No setting fixes this today. An opt-in that held thin features was tried and removed: it failed the frozen gates, and it made the starter robot's edges noisier in a turn. The trials are in the [test log](../progress.md#keep-thin-detail-in-motion), and the work is [parked](../roadmap.md#parked-issues).

What did improve: colour history now survives a walk, because a sun map that follows the player no longer restarts it. Edges, shadow edges and District's monitor are antialiased in motion.

**Measure it.** `kit-check --temporal` measures the stock resolve against a converged reference:

```sh
kit-check <new folder> --temporal --debug
node examples/kit-check/check.mjs --temporal <folder>          # add --gates to fail on the frozen gates
node examples/kit-check/check.mjs --temporal --web <player folder> <new folder>
```

It pans an orthographic view at 0.375 pixel a frame over dark wires 0.35 to 1 pixel wide, twelve 0.5 pixel slats 2.3 pixels apart and four emitters of 0.5 and 1 pixel. The pan runs 120 frames out and back. It also runs an occluder, a turning sun, a 1 EV exposure jump (manual and automatic), a resize and a cut, each at one and four scene samples. The reference is the same scene drawn 16 times larger with one sample per pixel, box-filtered. The check prints one line per run and a `GATE NOT MET` line for each frozen gate the stock resolve misses. It ends with `temporal: cuts, render targets and the walk passed; 46 frozen gate results not met by the stock resolve`. It fails only on a regression: history crossing a cut, a second render target changing the first, or more than a quarter of the pixels losing history while the sun map follows the view. On the RTX 4090, D3D12 with the debug layer and Chromium WebGPU gave the same figures:

| Pan | Frame-difference RMS against the reference | Edge contrast of the reference | Tile-frames below half a line |
|---|---|---|---|
| Single sampling, one sample | 11.84 codes | 79.8% | 3,999 |
| Stock temporal, one sample | 16.32 (1.379 of single) | 80.2% | 4,137 |
| `recenter`, one sample | 11.48 (0.969) | 79.7% | 4,186 |
| Single sampling, four samples | 2.44 | 96.0% | 170 |
| Stock temporal, four samples | 8.18 (3.358 of four-sample single, 0.691 of one-sample single) | 92.6% | 776 |

The frozen gates are at most 0.70 of single sampling, at least 90% contrast and no lines below half. The stock resolve meets none of them at one sample. `guardHistory` gives the same numbers as stock here.

**Workaround: four scene samples.** Where a game can afford it, `Quality::sceneSamples = 4` holds lines best: 92.6% contrast and 776 tile-frames below half a line, against 80.2% and 4,137 at one sample. It still misses the gates. Its frame difference is more than three times that of four-sample single sampling. The turning sun keeps 69.2% contrast. An edge that lies on a pixel boundary flashes by up to 78 codes in some jitter phases, at the view's border and inside it alike, where one sample changes by 3. This flash is the "thin highlights can flash" limit of the 4× games.

## lighting-motion 51

[Current guide](../lighting-motion.md)

### What information survives the draw?

The [resolve](../../raysynapse/device/shaders/resolve.slang) normally averages samples before the nonlinear highlight threshold. A radiance of 8 covering half a pixel looks just like an opaque 4 after that average. The correct halo differs. At 4× MSAA the option applies the knee to each lane before averaging. At either sample count, a zero opaque depth and fractional alpha indicate a blend over the transparent black attachment clear.

For one source with coverage `a`, the stored exposed colour is `C = a L`. Extract `C × gain(max(C) / a)` and add the uncovered fraction of the separately extracted clear colour. Zero area gives no source contribution. The existing atmospheric sky stays outside bloom. The [filtered emitter](../../raysynapse/device/shaders/transport.slang) supplies weighted alpha through straight-alpha blending. The estimate treats opacity as effective coverage.

An opaque or surviving cutout sample counts fully even with fractional material alpha. Geometry for the sky, scenery behind a blend, multiple transparent layers and texture detail within a sample can hide the original source radiance. Only the combined lane is available there. A triangle missing every sample stays absent. Try the geometry control below before attributing a flash to the filter.

The temporal guard uses the existing velocity and depth samples. It preserves full weight through half the allowed mismatch, then fades with a smooth cubic. At 4× MSAA the limits remain 1/128 pixel and 1/1024 relative depth. Previous depth tap confidence is weighted by its bilinear contribution. Cuts and failed footprints still reject history. Watch for extra shimmer from insufficient reuse.

Neither path adds a target or pass. The mirrored 5×5 filter can evaluate up to 100 source gains at 4× instead of 25, with depth checks for fractional alpha. Measure the GPU cost before enabling it.

### Reproduce the filter check

From a clean revision, follow the [native](../../examples/model-viewer/finish-probe/native.md) and [browser](../../examples/model-viewer/finish-probe/README.md) prerequisites. Use fresh output filenames.

```sh
node --test examples/model-viewer/finish-probe/probe.test.mjs examples/model-viewer/finish-oracle.test.mjs
node examples/model-viewer/finish-probe/native.mjs --coverage-bloom --out out/covered-win.json --eval
node examples/model-viewer/finish-probe/capture.mjs --coverage-bloom --out out/covered-web.json --eval
```

Compare these runs with the same RGB and the unchanged [independent oracle](finish-oracle.md).

| Option | Input and expected result |
|---|---|
| None | Opaque input and stock extraction. Baseline failed 28 of 32 moving positions on energy. |
| `--coverage-input` | Supply the unit square's analytic area in alpha with stock extraction. Expect the same failure. |
| `--coverage-bloom` | Same area and RGB, candidate extraction. Require every phase within 3% energy and 0.5 pixel centroid error. |
| `--geometry nominal` | Real rasterized squares, both extraction paths. Expect unresolved misses. Repeat with `--geometry dense` to isolate sampling loss. |

The area comes from the source footprint before shading. The fixture emulates the resulting attachment contents. It does not exercise blending, application motion or history. Keep failing files. An exit code of 2 means the measurement failed.

Based on `64e6172`, CPU checks cover eight fractional steps, empty and opaque cases, history confidence, reset behaviour and packed controls. The device test and offline DXIL/WGSL compilation passed. On the [RTX 4090](../progress.md#play-through-a-changing-district), the known-area case passed both backends. Rasterized small geometry still failed 128 of 256 cases with per-sample extraction. This rules out a general fix from changing the bloom threshold alone. [Qualification](../qualification.md) still requires full motion and cost checks on both hardware paths with independent review and two workloads. Reject new trails, missing lines, less than 30% temporal error reduction, less than 90% reference contrast or added grading and bloom GPU p95 above 0.6 ms. Keep both switches opt-in until the complete matrix passes. Stop after two failed variations per defect. Resume on missing coverage only with new source information.

### Design references

Reviewed 19 December 2026. These are engineering references. No implementation or assets were imported.

- [Image reconstruction](https://pbr-book.org/4ed/Sampling_and_Reconstruction/Image_Reconstruction) explains sample loss. [Spencer et al.](https://www.froyok.fr/blog/2021-12-ue4-custom-bloom/resources/papers/physically-based_glare_effects_for_digital_images.pdf) model spatial glare. The existing local kernel is an artistic approximation. [Unity URP](https://github.com/Unity-Technologies/Graphics/blob/master/Packages/com.unity.render-pipelines.universal/Shaders/PostProcessing/Bloom.shader) uses a soft knee and blur. [Filament](https://github.com/google/filament/blob/main/filament/src/materials/bloom/bloomDownsample.mat) combines five weighted boxes during downsampling. A pyramid can widen the halo but cannot recover lost area.
- [Yang, Liu and Salvi](https://www.leiy.cc/publications/TAA/TemporalAA.pdf) distinguish history validation and accumulation. [Playdead](https://github.com/playdeadgames/temporal/blob/master/Assets/Shaders/TemporalReprojection.shader) varies feedback with luminance after neighbourhood clipping. [FSR2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2/blob/master/src/ffx-fsr2-api/shaders/ffx_fsr2_accumulate.h) also tracks reactivity. The smaller guard here uses the existing geometric evidence and retains the original clipping policy.

## meshes 154

[Current guide](../meshes.md)

### Implementation notes

Reviewed 18 December 2026. Like [Three.js BufferGeometry](https://threejs.org/docs/pages/BufferGeometry.html) and [Mesh](https://threejs.org/docs/pages/Mesh.html), the API separates geometry from placement. Section sizes avoid overlapping ranges. Compare the [Babylon.js normal calculation](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Meshes/mesh.vertexData.ts), which first normalizes each face. Here we retain the area weighting of [Three.js](https://github.com/mrdoob/three.js/blob/dev/src/core/BufferGeometry.js) by accumulating unnormalized cross products in double precision.

The UV derivatives and handedness follow [Lengyel's derivation](https://terathon.com/blog/tangent-space.html). Projecting a safe coordinate axis onto the tangent plane for degenerate UVs avoids the negative-Z precision issue discussed by [Duff et al.](https://jcgt.org/published/0006/01/01/). The picking test projects geometry into ray space using the dominant direction as in [Woop, Benthin and Wald](https://jcgt.org/published/0002/01/05/paper.pdf) and [pbrt](https://www.pbr-book.org/4ed/Shapes/Triangle_Meshes). This CPU implementation uses double precision and a per-draw box test. It makes no exactness guarantee at extreme scales.

## reflections 68

[Current guide](../reflections.md)

#### Choosing this method

| Method | Why not here |
|---|---|
| Stochastic ray reuse ([Stachowiak 2015](https://www.ea.com/frostbite/news/stochastic-screen-space-reflections)) | Best for rough surfaces, but needs a resolve pass and its own history to be stable. This pass uses the existing temporal resolve and one pyramid. |
| Hierarchical depth tracing ([Uludag 2014](https://www.crcpress.com/GPU-Pro-5-Advanced-Rendering-Techniques/Engel/p/book/9781482208634)) | Faster long rays, but needs a depth pyramid. The linear march fits the existing history, which already holds depth. The prefiltered colour pyramid from the same chapter is used for the cone. |
| Godot's screen-space reflections | Same ingredients: previous frame colour, a depth tolerance, an edge-margin fade and a roughness cutoff of 0.7. This pass uses a fade over the top of `maxRoughness` instead of a hard cut, and traces in the pixel shader rather than a separate pass. |
| Planar reflections | Exact for one plane, but redraws the scene. Out of scope. |
| Ray tracing | Available on Windows DXR through `Tracing`. Not available on WebGPU. |

**Scope change, 21 December 2026.** The owner accepted a second draw for opt-in flat reflectors. The original decision above still describes the screen-only experiment. See [the mirrored-view trials](../progress.md#keep-the-lamp-in-the-floor).

## reflections 80

[Current guide](../reflections.md)

Indicative D3D12 GPU times on an RTX 4090 at 1672 × 941 from `kit-check --reflections-cost` (a build with `-DKIT_CHECK_COST=ON`; median of 300 frames after 60). The mirror or rough floor fills the lower half of the view; the GPU was shared with other work, so read them as indicative. WebGPU has no timestamps in this build and was not timed.

| Setting | Frame GPU time | Added |
|---|---|---|
| Not reserved | 0.075 ms | – |
| Reserved, strength 0 | 0.078 ms | 0.003 ms |
| `low`, mirror floor | 0.177 ms | 0.10 ms |
| `medium`, mirror floor (default) | 0.217 ms | 0.14 ms |
| `high`, mirror floor | 0.299 ms | 0.22 ms |
| `low`, roughness 0.4 | 0.415 ms | 0.34 ms |
| `medium`, roughness 0.4 | 0.559 ms | 0.48 ms |
| `high`, roughness 0.4 | 0.877 ms | 0.80 ms |

Rough floors cost more because from roughness 0.2 each pixel traces four rays at half the steps. Making the pipeline took 230 to 300 ms on the CPU clock with the pass reserved. The first pipeline of the run, without it, took 393 ms including warm-up, so the setup cost of the reservation was not separated.

## reflections 151

[Current guide](../reflections.md)

### Check it

[kit-check](../../examples/kit-check/README.md#screen-space-reflections) runs the measured checks on both backends: `kit-check <new folder> --reflections --debug` then `node examples/kit-check/check.mjs --reflections <folder>`, or `node examples/kit-check/check.mjs --reflections --web <player folder> <new folder>` in Chromium. The CPU tests in [reflections-tests.cpp](../../raysynapse/device/reflections-tests.cpp) march a synthetic depth image: a wall hit within a pixel in perspective and orthographic views, misses, a ray behind a thin post, a ray 0.1 m behind a thin box that reaches the wall at a thickness of 0.05 m and stops on the box at 0.3 m, and no floor self-hits with jittered depth.

See also [room probes](../local-probes.md) for the environment reflection the trace blends with, and [the rendering paths](../game-api.md).

## sun-shadows 75

[Current guide](../sun-shadows.md)

- **Curved ground under a low sun still shows a few specks.** Rolling ground lit at a grazing angle used to show many dark specks on its lit slopes. They crawled as the camera moved, and nested pages showed the triangle wireframe. The comparison described above removed almost all of them. [Kit check](../../examples/kit-check/README.md#shadows-on-curved-ground) `--receiver` still finds some over its 88 views of a corrugated sheet and a saddle:

  | Shadow | Before | Now |
  |---|---|---|
  | Cascades, 1× | 10,567 | 11 |
  | Cascades, 4× | 6,420 | 3, since 27 December 2026. 154 before |
  | Nested pages, 1× | 818,150 | 19,225 |
  | Nested pages, 4× | 1,250,656 | 10,685, since 27 December 2026. 70,981 before |

  The specks that remain are of two kinds:
  - **Pixels that cross a triangle edge.** At 4×, a pixel was shaded with its triangle's plane beyond that triangle. Every one of the 154 specks with cascades was one of these, and [the sun is now read where the triangle is](../progress.md#fewer-specks-with-four-samples). On nested pages with the sun 60° up it was 1,266 of 1,562.
  - **Steep neighbours under a high sun.** A slope tilted past perpendicular to the light still rises toward it, so it still counts as a blocker. On steep ground this happens when the sun is high.

  With cascades the remainder is one-pixel darkenings of 6 to 9 codes. They sit next to the shadow line, and only in the camera steps after each view. Nested pages still show isolated single dark pixels on curved ground. They are visible at full size if you look for them, but no longer form a pattern. The frozen limit of 0 specks is not met, and kit check reports the count. The single sun map stripes the same ground in other places. The [test log](../progress.md#specks-on-curved-ground-under-a-low-sun) records the four trials.

## sun-shadows 95

[Current guide](../sun-shadows.md)

### Why this technique

Cascaded shadow maps split the view by depth and give each piece its own map. Zhang, Sun, Xu and Lun's [parallel-split shadow maps](https://doi.org/10.1145/1128923.1128975) (VRCIA 2006) introduced the practical split, a blend of even and ratio spacing. Engel's "Cascaded Shadow Maps" (ShaderX5, 2006) described choosing the cascade per pixel. Valient's "Stable Rendering of Cascaded Shadow Maps" (ShaderX6, 2008) showed that a bounding sphere of the slice and a texel-snapped origin stop edges from crawling.

[three.js CSM](https://github.com/mrdoob/three.js/blob/dev/examples/jsm/csm/CSM.js) is an open implementation that ships. It uses the practical split with a fixed blend of 0.5, a square box from the slice's diagonal, snaps only across the light and pushes the box a fixed 200 m toward the sun to catch casters. RaySynapse snaps in all three axes and sizes the push from the casters actually in the column, so depth precision does not depend on a guess about the scene.

The simplest alternative is one large map around the player, which is what the stock path does. To match the first cascade's detail out to 80 m it would need a map roughly ten times wider. Virtual shadow maps give more detail per texel but need GPU feedback and page allocation every frame. Cascades reuse the page pool, the filter and the bias the renderer already had.

## terrain 164

[Current guide](../terrain.md)

Measured on the 1 km test terrain: 1,025 × 1,025 samples at 1 m with detail from 512 m down to 4 m, default settings.

| | |
|---|---|
| Geometry on the GPU | Every slot is allocated at once: 256 slots × (1,221 vertices × 64 B + 7,680 indices × 4 B) = 19.1 MiB + 7.5 MiB = 26.6 MiB |
| Memory on the CPU | 4.1 MiB: heights at 4 B a sample, error tables and the tree. Weights add 8 B a sample and a third more for the coarser levels |
| Build | 17.5 ms in the release test, on the caller's thread. A `TerrainScene` or `TerrainModel` adds the slots' indices once |
| Draws and triangles | Eye 2 m above the ground: 142 draws, 363,520 triangles. 30 m: 151 draws, 386,560. 300 m: 76 draws, 194,560 |
| First view | Writes every shown chunk: 142 chunks, 10.6 MiB, 2.9 ms |
| Walking | A metre's walk rewrites 0 or 1 chunk of 78,144 B. A still camera rewrites nothing |
| Layer textures | Each layer's three maps go into three texture arrays that hold four layers, so one to four layers cost the same. 128 × 128 RGBA8 maps with mips: 1.0 MiB a material. The weight map is a texture of 4 B a sample, 1.0 MiB for Hills' 513 × 513. Plus 160 B of factors |
| Layer uploads | `setTerrainLayers` sends all of it: 2.0 MiB for Hills; on D3D12 it waits for the copy, 11 ms for four 128² layers in the kit-check (indicative). `paintTerrainLayers` sends 4 B a sample and does not wait: 36 B for a Hills track. A new terrain or a changed weight map without layers sends nothing |
| Layer program, GPU | Not measured. It samples the weight map once and each of up to four layers three times, 13 texture samples a pixel at most; a layer with no weight at a pixel is skipped |
| GPU, indicative | 0.07 to 0.27 ms added at 1672 × 941 with four cascades on an RTX 4090, from 300 m up to 2 m up. Measured with `kit-check --terrain-cost` on a shared machine |

## terrain 202

[Current guide](../terrain.md)

### How it was chosen

- **Geometry clipmaps** (Losasso and Hoppe, *Geometry clipmaps: terrain rendering using nested regular grids*, SIGGRAPH 2004) keep a fixed set of nested grids around the viewer and fetch heights in the vertex shader. Memory is fixed and updates are incremental, but the vertex shader must read a height texture, and draw bounds follow the camera rather than the ground.
- **CDLOD** (Strugar, *Continuous Distance-Dependent Level of Detail for Rendering Heightmaps*, Journal of Graphics, GPU, and Game Tools 14(4), 2009) selects quadtree nodes by distance and morphs vertices between levels in the vertex shader, which removes popping. It also displaces in the vertex shader from a height texture.
- **Chunked LOD with skirts** (Ulrich, *Rendering Massive Terrains using Chunked Level of Detail Control*, SIGGRAPH 2002 course) builds each chunk's mesh up front and hides the cracks between levels with skirts.
- **Shipped.** Godot's Terrain3D draws a clipmap mesh displaced by height textures in the vertex shader and blends layers from a control map. Unity's built-in terrain splits the heightmap into patches chosen by a pixel error and blends four layers per pass from RGBA splat maps.

RaySynapse uses a quadtree chosen by projected error, like Unity's patches and CDLOD's selection, with skirts from chunked LOD, and a fixed pool of chunk slots for clipmap-like fixed memory. Chunk vertices are written on the CPU when a slot takes a new chunk. That keeps the chunks ordinary static draws with true bounds: sun cascades and shadow pages cull casters per page without padding, the existing material path draws them on D3D12 and WebGPU without a new vertex stage, and the CPU queries match the drawn triangles exactly. The cost is CPU vertex writes on level changes, measured above, and popping bounded by the error limit instead of a morph. The weight map follows the four-channel splat map of Unity and the shipped engines.
