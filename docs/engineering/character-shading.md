# Character and car shading plan

23 December 2026 · [Roadmap row 5](../roadmap.md#one-build-a-shared-baseline-more-on-capable-hardware) · rendering P4.2 · [Release gate](../qualification.md)

This page fixes what "done" means for skin, hair, eyes and clear coat. It was written before the first change. Results go in the [test log](../progress.md). A limit here never moves to fit a result.

## Where we start

| Surface | Today | What a game has to write itself |
|---|---|---|
| Clear coat | One strength per material. Its roughness follows the base and it shares the base normal. The importer lists `KHR_materials_clearcoat` and does not draw it | Everything else |
| Skin | The stock surface | A tint on the finished light. A game shader gets the light as one sum, so it cannot blur the diffuse part, or tell one lamp from another |
| Hair | The stock surface or brushed metal | The direction of the strand, both highlights and the light from behind |
| Eyes | The stock surface | The depth of the iris behind the cornea |
| All lobed surfaces | No ambient occlusion | Nothing it can do |

## Done means

All of this holds on Direct3D 12 and in a WebGPU browser, from one build and one set of material settings.

### 1. A game can use it without a shader

- Skin, hair, eyes and clear coat are fields of `Material::lobes`. A default material draws the same bytes as before.
- A GLB with `KHR_materials_clearcoat`, its three textures included, draws its coat. What glTF has no standard for can be set in code and in the material library.
- One face can use skin, eyes and hair beside a coated car in the same frame. The four share one camera path, so sheen, coat and occlusion combine with them.
- They work with GPU skinning, sun cascades, lamp shadows, probes and an environment, fog, reflections, bloom, HDR output, one and four samples and the rebuilt picture at native size and 67%. Any pair that is refused throws and names both settings.
- Wrong values are refused with the name of the material and the field. The last good frame stays.

### 2. It is at least as good as what ships

Unreal Engine 5.9 is the shipped reference. It runs on the same machine with its own skin, hair, eye and clear coat models. Blender Cycles is the ground truth. All three draw the same meshes, textures, lights and camera.

| Surface | Measured on | Limit |
|---|---|---|
| Skin | A shadow edge on a slab, a lit sphere and a head, against Cycles | Error no larger than Unreal's on each. The blur neither adds nor loses more than 2% of the light. No light crosses from one object to another behind it |
| Thin skin | An ear lit from behind | Error no larger than Unreal's. No glow without a light behind it |
| Hair | A lit cylinder of strands from the side, the front and behind, against Cycles | Error no larger than Unreal's. The two highlights sit within 2° of the reference |
| Eyes | The edge of the iris at seven view angles, against a traced cornea | Within one pixel at 1080p. Error on the whole eye no larger than Unreal's |
| Clear coat | Spheres of every base and coat roughness and a car panel with flakes, against Cycles | Error no larger than Unreal's. A white coated sphere in white light returns at most 1.02 |
| All four | CPU copies of the shader math in double precision | Within 3 of 255 on both backends |

If the reference cannot draw a row, the row says so and uses the best published result.

The eye row in full, fixed on 23 December 2026 before the first line of its shader:

- **The eye.** A ball of 12 mm radius with a cornea of 7.8 mm radius over an iris of 5.9 mm radius, 3.6 mm below the top. The index is 1.336. One texture, seen from the front, holds the white, the iris and the pupil.
- **The edge.** The outer edge of the iris and the edge of the pupil at 0, 15, 30, 45, 60, 70 and 80 degrees from the axis. The eye is as tall as a 1080p view. The truth follows each view ray through the same mesh in double precision.
- **The whole eye.** Lit by a sun from the front, from the side and from low beside the camera, and by even light. The truth is Cycles, where light also bends on its way in. Unreal draws the refraction of its MetaHuman eye, `MF_refractedUVs`, with its eye shading model. Its iris colour is scaled to match the truth from the front, because it leaves out the light that a cornea keeps in.
- **The sun on the iris.** A path tracer hardly ever finds a small sun behind glass. So the truth takes the sun on the iris from a dense grid of rays through the same cornea. A second picture with Cycles’ own solver checks that map.

The hair row in full, fixed on 23 December 2026 before the first line of its shader:

- **The hair.** Two tresses 40 mm thick, one with its strands along it and one with its strands around it. A strand is 70 micrometres wide, and straight light falls to 1/e on 4 mm of hair. Brown and blonde, a roughness of 0.3 along and across the strand, and scales tilted by 2 degrees.
- **The light.** A sun from the front, from the side and from behind, and even light. That makes 16 pictures.
- **The truth.** Cycles draws the strands themselves with its Chiang model and lets light bounce until it is gone. Each picture is the mean of six tresses. A renderer for games draws the outside of the tress as a mesh. A tress looks the same all along, so the comparison takes the mean of each column. The error is the mean over the width of the tress, in steps of 255 after the tone curve.
- **The limit.** The mean error over the four pictures of each light is no larger than Unreal's with its best scatter value.
- **The highlights.** Hair that lets no blue through, lit from 0, 30 and 60 degrees. Blue shows the first highlight alone, and red less blue the light that went through the strand. Each lies within 2 degrees of the reference.
- **Depth.** Light that crosses hair fades with the hair in between and not at the first strand. The same tress in the sun map, shadow pages, cascades, a lamp and a spotlight agrees with the CPU copy within 3 of 255.

### 3. It holds in motion

A camera orbit, a turning head and a light that circles both, for 120 frames each. Compare with Unreal on the same frames. No trail, crawl or flicker that the reference does not show as strongly. Hair keeps its coverage when the camera backs away.

The row in full, fixed on 24 December 2026 before its first frame was drawn:

- **The subject.** The driver of [Salt Flats](../../examples/worlds/flats.md) from the chest up: textured skin, two thousand hair cards, eyes, lashes, brows and cloth. Both renderers draw the same meshes, textures, sun, even sky and camera at 1920 × 1080, 60 frames a second. Each uses its own way to build up a frame over time at full size, with its defaults for a new project.
- **The moves.** 120 frames each. The camera goes 60 degrees round the head. The head turns 30 degrees to each side and back. The sun goes once round. The camera backs away from 0.7 to 7 metres.
- **The truth is each renderer's own still.** Every pose is drawn a second time, held until it settles and averaged. That takes the different looks out of the comparison and leaves what movement adds.
- **The numbers.** In steps of 255 after the same tone curve, over the pixels of the subject. *Trail* is the mean distance of the moving frame from its still. *Flicker* is the mean change of that difference from one frame to the next. Both are also taken for the worst hundredth of the pixels. The first 20 frames of a move are left out.
- **The hair from afar.** The share of the hair's area that is covered in the moving frame, over the share in its still. It is taken with white hair in front of black at 0.7, 2, 4 and 7 metres.
- **Details added before the first number was taken.** The whole bust turns with the head. A rim of 8 pixels round the subject counts too, because a trail lies there. Each move starts from a pose that has settled. The background is black. Neither renderer draws bounce light, bloom or a filmic curve. Unreal draws twice, with the virtual shadow maps of a new project and with its older ones, and the smaller number of the two is the limit.
- **The limit.** Trail and flicker no larger than Unreal's in each of the four moves, for the mean and for the worst hundredth. Hair coverage within 3% of the still or closer than Unreal's.

### 4. It fits a frame

| Check | Limit |
|---|---|
| Skin blur with a face that fills a 1080p view, RTX 4090 | No more GPU time than Unreal's on the same view |
| A frame without skin | No extra pass, image or measurable time |
| Medium in the starter with one character, MacBook Air M5 | 60 frames a second, as before the change |

The MacBook Air row was [met on 24 December 2026](../progress.md#a-face-and-a-car-on-a-macbook-air) with a harder scene, Salt Flats, which adds a car.

### 5. Weaker settings still get a finished picture

Low, and any device that cannot hold the extra images, draws the same materials without the screen-space blur. The skin then softens its shadow edge in the camera program. The game does not change a setting. `Pipeline` reports which technique drew, and tools can read it.

### 6. Others can check it

- A public example shows a face and a car body in changing light. It uses the stock path, no shader of its own, and content whose licence allows it to be published.
- A second game with unrelated content uses the same settings.
- Each surface has a guide with cost, limits and errors, a row in the feature matrix, a recipe and tests. The glTF support table is current.
- `make check`, `pnpm lint`, the site tests and the GPU checks pass on both backends. Every new check has a control that fails.
- An independent review of real footage beside Unreal finds nothing a player would notice. The owner has the last word.

## Not part of this gap

- **Simulated strands.** Hair here means cards and thin meshes, which most shipped games use. Grooms made of curves need their own geometry path.
- **Facial expressions on GPU-skinned heads.** That is roadmap row 7.
- **Ray-traced translucency.** The roadmap names it as the enhanced tier. It lands only if it beats the shared technique on the ear in the same scene. If it does not, the row records that result.

## Order of work

Each stage lands on `main` by itself, with its fallback, tests and guide.

| Stage | Delivers | State |
|---|---|---|
| 1 | Clear coat with its own roughness, normal and maps, drawn from glTF | [Done](../progress.md#give-clear-coat-a-surface-of-its-own) on 23 December 2026. Motion, cost and the review come with stage 5 |
| 2 | Skin with a screen-space blur, two highlights and light through thin parts | [Done](../progress.md#spread-light-under-skin) on 23 December 2026. Motion, cost and the review come with stage 5 |
| 3 | Eyes with a refracting cornea | [Done](../progress.md#an-iris-behind-a-cornea) on 23 December 2026. Motion, cost and the review come with stage 5 |
| 4 | Hair with strand highlights and light from behind | [Done](../progress.md#hair-that-lets-light-through) on 24 December 2026. Motion, cost and the review come with stage 5 |
| 5 | Ambient occlusion on all of them, the example, the starter settings, motion and cost | [Done](../progress.md#a-face-and-a-car-on-a-macbook-air) on 24 December 2026, with the limit for motion missed. [Occlusion and light points](../progress.md#shade-on-skin-hair-eyes-and-paint) draw on all of them. A real head showed that [dark hair turned grey](../progress.md#dark-hair-stays-dark-along-its-strands), which is fixed. [A face and a car](../progress.md#a-face-and-a-car-in-changing-light) draw in a public example. [Motion beside Unreal and cost](../progress.md#a-face-in-motion-beside-unreal) are measured, and [Hills](../../examples/hills/README.md) uses the same surfaces with other content. Six of sixteen motion numbers miss the limit and are [parked](../roadmap.md#parked-issues). A blind reviewer preferred RaySynapse in all four moves and the owner approved the look. A MacBook Air holds 60 frames a second |

Stage 5 also had to give these surfaces light points. A lobed surface made the whole view look at every pixel for its [shade](how-it-works.md#shade-at-light-points), and it looked for probes itself. A character with such materials would have cost the starter about a third of what light points save. Now lobed surfaces [write their depth first](../progress.md#shade-on-skin-hair-eyes-and-paint) and use the points like any other.

## How it is built

- **One camera path.** The four surfaces extend the lobed camera program. A tag in the material picks the model, so an unused model costs a branch and no program change.
- **The blur adds a difference.** Skin draws complete, in a pass of its own after the other opaque surfaces. That pass has two more images: the diffuse light and the colour it falls on. No stock pipeline changes its targets, and a view without skin has no such pass. The blur then adds only what scattering changes, before glass copies the scene. Without the blur the picture is still whole.
- **Four images at most.** WebGPU guarantees 32 bytes of colour for each sample. The skin pass uses all of them.
- **Skin takes the place of glass.** A material lets light through or scatters it, never both. So the scatter share, its three distances and the thickness use the values and the map that glass uses. Skin needs no new binding.
- **An eye takes the place of sheen and thickness.** It reads the texture of the material at another point, so it needs no new binding, image or program. The shaders find the axis of the eye from the normal, the tangent and the shape of the cornea, which GPU skinning passes on anyway.
- **The coat is the second highlight.** Skin has a soft highlight and a sharper one from its oil. The second one is a weak coat with a roughness of its own.
- **A blur along two axes.** A processor study compared 17 samples in each direction with exact diffusion and with a disk of 64 samples. The two passes read about half as much, were closer on nearly every pattern and leave no noise to flicker.
- **The binding limit.** WebGPU allows a stage 16 sampled textures and the lobed program already uses up to 16 with independent maps. New maps are packed into images that are bound today, never added beside them.
