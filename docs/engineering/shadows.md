# Shadows plan

25 December 2026 · [Roadmap row 4](../roadmap.md#one-build-a-shared-baseline-more-on-capable-hardware) · [Release gate](../qualification.md)

This page fixes what "done" means for shadows, which techniques were chosen and why. Results go in the [test log](../progress.md). A limit here never moves to fit a result.

## What was wrong

[Sun shadows](../sun-shadows.md) come from maps fitted to the camera, with a soft filter of 36 samples that hardens at contact. Beside Unreal Engine 5.9 on our own scenes, and in play, these faults were left:

1. Shadows a few texels wide in the joints of a carved wall break into stripes.
2. A thin line of sunlight leaks onto a wall in full shade.
3. The shadow under a character's chin, belt and arm ends in teeth that crawl as it turns.
4. A few specks and dashes stay on curved ground and kerbs in low sun.
5. Nothing darkens the last centimetres where two things touch, except in bounce light.
6. Ray-traced shadows on Windows are an experiment for a few lamps.
7. The shadows of many lamps cost 1 to 2.5 ms.

## What others ship

| Source | What it does | What we take |
|---|---|---|
| [Bend Studio, Days Gone](https://www.bendstudio.com/blog/inside-bend-screen-space-shadows/) (SIGGRAPH 2023, Apache 2.0) | Walks the depth image from every pixel toward the sun. All pixels on one line share their reads. 60 samples, no noise, no history. 0.19 ms at 1440p on a PlayStation 5 | The technique of step 1, with its published settings |
| [Unreal Engine 5.9](https://dev.epicgames.com/documentation/en-us/unreal-engine/virtual-shadow-maps-in-unreal-engine) | Virtual maps of 16,384 texels, rays through the map, [contact shadows](https://dev.epicgames.com/documentation/en-us/unreal-engine/contact-shadows-in-unreal-engine) as an option | The reference picture |
| [Call of Duty: Black Ops Cold War](https://research.activision.com/publications/2021/10/shadows-of-cold-war--a-scalable-approach-to-shadowing) | Map size follows size on screen, a memory budget, a limit on map updates per frame, a cache of still casters | Checklist for lamp cost |
| [Call of Duty: Modern Warfare](https://www.activision.com/cdn/research/Raytraced_Shadows_in_Call_of_Duty_Modern_Warfare.pdf) | Rays for lamps at half size, cleaned up over time and space. Merged pieces cut 9.12 ms to 1.43. Cut-out textures cost three times as much | Rules for step 5 |
| [Shadow of the Tomb Raider](https://developer.download.nvidia.com/video/gputechconf/gtc/2019/presentation/s9984-shadows-of-the-tomb-raider-ray-tracing-deep-dive.pdf) | One ray a pixel, up to two more where they disagree | Step 5 |
| [AMD hybrid shadows](https://gpuopen.com/download/GPUOpen_Hybrid_Shadows.pdf) | The shadow map finds the pixels that are surely lit or shaded. Only the others trace | Step 5 |
| [Cyberpunk 2077](https://history.siggraph.org/wp-content/uploads/2022/06/2021-Talks-Dybisz_Shadows-Optimizations-in-Cyberpunk-2077.pdf) | Cascades drawn in turns, still and moving casters apart | We already keep still pages |
| [Neural Shadow Mapping](https://arxiv.org/pdf/2301.05262) | A small network cleans up a hard shadow, under 6 ms | Too slow for us |

A published answer to light on bumps that a surface has turned away from was also tried. See [what was left out](#tried-and-left-out).

## Steps

1. **Contact shadows from the sun**, for every device. The lighter technique of the pair is today's shadow map alone.
2. **A clean edge on a character's own body.** Everything with a skeleton gets the soft edge that skin and cloth have.
3. **Shadows into the distance.** Sun shadows end at `sunDistance`, 80 metres at High. Beyond it a street is lit that Unreal draws in shade. A reviewer named it as the strongest difference that is left.
4. **Contact shadows from lamps**, for the few that matter most in a view.
5. **Ray-traced shadows** for the sun and lamps on Windows cards that can trace. Steps 1 to 4 draw everywhere else.
6. **Lamp cost** on a laptop, with a default that fits.

Steps 1 to 5 are done. Step 3 was added on 25 December 2026, after the first review. It [missed two of its limits](../progress.md#sun-shadows-into-the-distance) and step 4 [missed one, and its time by one of two measures](../progress.md#contact-shadows-from-lamps). Step 5 [missed two of its times](../progress.md#ray-traced-shadows). None was changed.

The filter stays at 36 samples. The owner decided that on 23 December 2026.

## Done means

Frozen on 25 December 2026, after the first picture with the published settings and before any setting was changed.

| | Limit |
|---|---|
| Beside Unreal, `scan`, three paths, even frames 0 to 58 | Mean difference no larger than before in any path. Pixels lighter than Unreal by more than 12 codes: at least a quarter fewer in `close` and `street`. Pixels darker by more than 12: at most 0.1 points more |
| Curved ground, `kit-check --receiver` | At most 22 specks with cascades at 1×, as before. Cube, wall, post and panels pass |
| Terrain, `kit-check --terrain` | Passes |
| Time | At most 0.15 ms for the pass at 1920 × 1080 on an RTX 4090, on both backends |
| Off | The pass and its memory are gone |
| In motion | A reviewer who sees footage at normal speed finds nothing that crawls, flickers or trails and that Unreal does not show as strongly |
| Row 4 | A character sits on the ground, indoors and outdoors, with no specks |

A line is read where Unreal drew a surface. Its sky is black in these films. The median difference of a frame is taken off first, because the two light the shade a little differently.

### Shadows into the distance

Frozen on 25 December 2026, before the first picture of this step. The plan is one more sun map of the same size, wide and coarse, centred on the camera. It holds only what stands still. Turning never draws it again and walking seldom does.

| | Limit |
|---|---|
| Beside Unreal, `scan`, `roofs` | Pixels lighter than Unreal by more than 12 codes: at most 0.50%, from 1.004%. Darker ones at most 0.1 points more, mean difference no larger |
| `close` and `street` | No worse in any of the three numbers |
| Time at 1920 × 1080 on an RTX 4090 | At most 0.1 ms a frame in each path, on both backends. A frame that draws the wide map again: at most 1 ms more |
| How often it is drawn again | Never while the camera turns or a body moves. At most once every 5 s at 5 m/s |
| Memory | One page, 4 MiB at 1024 |
| Off | The same pictures, byte for byte |
| In motion | No line where the wide map takes over and no jump when it is drawn again |

Two limits were missed. The 0.50% was out of reach: 0.60% lies on the skyline and in the relief of the bricks, where a sun map changes nothing. And one map was not enough, so there are two.

### Contact shadows from lamps

Frozen on 25 December 2026, before the first picture of this step. The scene is `scan` at night: no sun, a dim even sky and six lamps, all with shadow maps in both engines. The plan is the pass of the sun, once for each of the four lamps that light the most of a view. A pixel keeps the shade of all four in one more word.

| | Limit |
|---|---|
| Beside Unreal, `scan --night`, three paths, even frames 0 to 58 | Pixels lighter than Unreal by more than 12 codes: at least a quarter fewer in `close` and `street`. Darker ones at most 0.1 points more, mean difference no larger in any path |
| Time at 1920 × 1080 on an RTX 4090 | At most 0.1 ms for a lamp whose light fills the view and 0.3 ms for four, on both backends. Nothing without a lamp |
| Memory | Four more bytes for each pixel of a view, only while a lamp uses them |
| Which lamps | No jump when one takes the place of another, or when a lamp comes into view |
| Off, and a view with only a sun | The same pictures, byte for byte |
| A lamp inside its own lampshade | No darker than its shadow map makes it |
| In motion | A reviewer who sees footage at normal speed finds nothing that crawls, flickers or trails and that Unreal does not show as strongly |

If the first films show that lamp maps already hold the contact as well as Unreal does, the step ends there and nothing is added.

They did not, so the pass went in. `street` missed its limit: 17% fewer pixels are too light, not 25%. What is left there lies on the skyline and in the relief of the bricks.

### Ray-traced shadows

Set on 25 December 2026 from what Unreal 5.9 measured with `r.RayTracing.Shadows` on the same paths. This was written down after the first picture of our own had been seen, which is later than it should have been. No number of ours was known and no setting had been changed.

| | Limit |
|---|---|
| Beside the same pass with 256 rays for every pixel and no filter, `scan` by day and at night, three paths | Pixels off by more than 12 codes: at most a quarter of what the shadow maps with contact shadows leave, in every path. Mean difference smaller |
| Time at 1920 × 1080 on an RTX 4090, with the tree over all objects | No more than Unreal takes for its shadows in the same path. By day `street` 0.58 ms, `roofs` 0.57, `close` 0.55. At night with lamps 0.52, 0.51 and 0.44 |
| Start and edits | The shadow maps draw until the trees are ready. No frame waits for them |
| Memory | At most 64 bytes for each triangle of the different meshes, and the state says how much |
| Still camera | Two frames in a row are the same, byte for byte |
| Characters and cut-out leaves | Their shadow has the shape they are drawn with |
| Off, a card that cannot trace, every browser | The pictures of steps 1 to 4, byte for byte. `Pipeline::shadowTechnique()` says which one drew |
| In motion | A reviewer who sees footage at normal speed finds nothing that crawls, flickers or trails and that Unreal does not show as strongly |

**The times in this table were measured wrong.** Unreal's camera for such pictures ignores ray tracing unless it has a switch of its own, and ours did not set it. So those runs drew shadow maps, and the profile was read without the time that the lamps spend on looking them up. Read right, on the same card and paths:

| Unreal 5.9, ms for all shadows | Day `street` | `roofs` | `close` | Night `street` | `roofs` | `close` |
|---|---|---|---|---|---|---|
| Shadow maps | 0.74 | 0.65 | 0.76 | 1.40 | 0.70 | 1.27 |
| Rays, with its filter | 0.79 | 0.71 | 0.72 | 2.63 | 0.76 | 2.80 |

At night Unreal traces all six lamps and ours four. The limits above stay as they were written, and [the result](../progress.md#ray-traced-shadows) is held against both. The reference now fails when no ray ran.

The reference picture of our own starts its rays in the same places as the pass, so it cannot show an error in where they start. Unreal's traced pictures are the check for that. The limits for memory and for edits are our own choice. Unreal was not measured there.

## Tried and left out

- **A shadowing term for bumps**, after [Chiang, Li and Burley](https://doi.org/10.1145/3306307.3328172) (2019). It removed the stripes in one close-up, and made every frame darker than Unreal. With that term and five simpler ones, pixels too dark rose from 0.54% to between 0.73 and 0.89% over eight frames.
- **Less room for faces almost along the light.** The filter lets a tap follow the plane of its surface toward the light. Ending that below 3 degrees brought specks back on curved ground, 11 to 76 with the hard filter. It now ends only for faces that have turned away.
- **A soft edge at contact everywhere, with contact shadows to hold small things.** It hid the teeth on a body. But a 5 cm cube on flat ground lost its shadow in a sun 11 degrees high, 6.75 cm from the cube on, because contact shadows end after 60 pixels. In the film beside Unreal the gain in `close` fell from 31% to 5%. So the soft edge now belongs to bodies alone.
- **One wide map for the distance.** Out to 320 m its texels are 0.8 m wide, and light came through the foot of the houses right behind the last cascade. Out to 160 m it was clean and ended too early. Two maps have both.
- **A thickness for lamps that grows with the distance**, as for the sun. A ledge 40 m away counted as 20 cm deep and drew a smudge on the wall behind it. For a lamp it ends at 5 cm.
- **A fixed way out of a body for rays.** A ray from a triangle turned away from a lamp may leave its own body again. Within 10 cm it came through the stone into the joints of a wall. Within 3 cm bars stayed on an arch. A fixed depth of 3 mm drew both right close up, but fits no large body seen from afar. Two pixels of depth still let light in at the thin lip of a joint, which [the second review](../progress.md#ray-traced-shadows) found. One pixel does not.
- **No more than 2 cm out of a body.** Far away a pixel is wider than a ledge, and dots of light on a distant wall looked like the sun through its ledges. With the limit the wall had the same 310 pixels a frame that are lit and that Unreal shades, so the light does not come that way. The limit was taken out again. The reference with 256 rays shows the same dots, and the shadow maps leave 100 such pixels.
- **A closer look at what lies beside a pixel.** The pass takes the direction of a surface from the closer neighbour on each side. On a rod as thin as a pixel both lie on the wall behind it, and one reading in the test came out 14% too dark. Asking whether two more pixels go on in the same line repaired that and drew dark specks on every cobblestone and wall seen at a flat angle. It also took 0.2 ms at night.
- **Its first ray first.** Looking for that way out before anything else took 2.5 ms in the street by day, because the ray had to pass every triangle on its way. Asking first what lies beyond takes 0.4 ms, since the body itself stops nearly every such ray.
- **Contact shadows from pixels at an edge.** The published code lets them cast unless a game asks otherwise. On hills their crests drew 669 dots. They cast nothing now, and the film beside Unreal kept its gain.
