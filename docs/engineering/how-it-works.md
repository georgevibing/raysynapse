# How the features work

The feature guides say what you get, how to turn it on, what it costs and where it stops. This page keeps the rest: how each technique works, why it was chosen and what its settings do inside. Measured results are in [the feature measurements](measurements.md) and [the test log](../progress.md).

## Resource lifetime and command order

[The architecture](../../ARCHITECTURE.md) says where each part of a frame lives and how to add to it. This section explains how some of these parts work inside.

### Handles and their storage

A [handle](../../raysynapse/device/rhi/storage.hpp) names a device, its epoch, a slot and a generation. A slot can take a new resource while an older submission still holds the previous one. Releasing a handle ends it at once. The storage stays until the frames that read it are complete, or until the queue is known to be idle.

A completion ticket belongs to one device and epoch. Asking about another device or another submission never releases a pending readback. All inputs of a recording are resolved and checked before the first command. If a submission may have reached the queue, the batch keeps everything it reads and refuses new work.

Recording a view, queueing a display and showing it are separate events. A picture that is on the screen does not mean that its resources can be used again. The [forward display](../../raysynapse/device/passes/forward.hpp) borrows each camera packet for one recording, and a target that is replaced gets a new identity.

The [standalone hardware check](../../tools/staging/hardware/README.md) tests this alone. Can each API upload an indexed triangle, draw it and copy it back with the same orientation, rows and alpha, even if the caller releases its handles right after it submits? In a browser it also waits for device loss and error scopes before it accepts the bytes.

### The order of a view

The [step order](../../raysynapse/device/passes/frame-order.hpp) is one list from the light of the sky to the finished scene, with the rules that bind the steps and the reason for each. A [shared recording](../../raysynapse/device/passes/frame-steps.hpp) walks the list and leaves out what a view does not have.

One difference is left. Vulkan captures reflecting surfaces and traces them before the first depth, the others after it. The Vulkan capture clears the camera depth. On the others it starts from the first depth. Where clusters look again, Vulkan captures after that depth too, because the capture needs the clusters that it finds.

What a game has edited is copied before the first step on every API. Vulkan also records a field there, and the others record it after the last step.

The [order test](../../raysynapse/device/tests/passes/frame-order-tests.cpp) records every combination of what a view can have without a graphics card, and checks that wrong orders fail.

### Images of a view

[Shared code](../../raysynapse/device/passes/view-images.hpp) describes each image, and the adapter makes it. Before anything is made, `charge` refuses render targets whose required images need more than 768 MiB and also more than the free GPU memory, where the driver reports it.

One plan then divides the memory for all that a view can draw without. `GpuMemory` in [hud.hpp](../../raysynapse/device/hud.hpp) holds what the driver reports, what a change gives back and what is promised to later use. The optional parts of all views together may take up to three quarters of what is free without them. `divide` serves small histories first, then mirrors, then finer histories, and last the images that a mirror shares with the front surfaces. In each round the window comes before the render targets, and these follow in their order. All histories together take at most a sixteenth of the memory budget. Only small ones may exceed that. `windowShare` is the same plan for the window alone.

Upscaling, the blur of skin in a render target, fire and smoke, and ray-traced shadows take from the same three quarters when they start. A history or a mirror that was refused returns after the plan has had room for it for 300 views, with a quarter of its size to spare. Where the driver reports nothing, fixed budgets apply. [The guide](../memory.md#keep-memory-for-your-own-work) lists them and has an example.

On Direct3D 12 and Vulkan `replace` changes the images in one order. It makes the full new set, waits for the frames in flight, lets the passes forget the old set and takes the new one. A device that refuses a part leaves the view as it was. Both sets exist for a moment, so where the driver tells how much memory is free, what the old set gives back counts as free. A browser learns only later whether it had the memory, so it keeps its own steps.

### What the programs of the scene bind

Every adapter builds its layout from [one list](../../raysynapse/device/passes/scene-table.hpp). Direct3D 12 keeps an order of its own for the arguments of its root signature. Vulkan and the browser follow the numbers of the list.

On Vulkan and in a browser a program has room for six maps of a material with clear coat, sheen or another lobe. [lobe-maps.hpp](../../raysynapse/device/lobe-maps.hpp) plans which two maps of a material share an image. It never resamples a map. When a pair cannot share, the whole scene draws its lobes with other programs, which have no place for the maps of a coat.

### Draws that follow each other

A pass that keeps only the nearest depth can draw its objects in any order. The shadow pages, the roof against rain and the depth ahead of the light therefore [group their draws](../../raysynapse/device/passes/draw-order.hpp) by program and material, and draws of one material keep their order. The depth ahead does so only in a scene with `instanceRuns`, as every `Stage` has. Elsewhere its nearest surfaces come first, which spares the graphics card hidden ones. On Vulkan the [recorder](../../raysynapse/device/rhi/draws.hpp) writes eight or more draws that follow each other without a change of state into the memory of the frame and sends them with one indirect call. Fewer draws, a Vulkan device that cannot do that, full memory, a browser and Direct3D 12 take a call for each draw. On Direct3D 12 joined draws saved processor time but took the graphics card longer. There the programs of the scene read the number of an object from a vertex stream, and those of clusters from the cluster, so a draw is one call without a constant of its own. The passes that write colour keep their order.

### The render graph

The [graph compiler](../../raysynapse/device/graph/plan.cpp) checks a whole batch before the encoder sees any of it. A version says which contents a pass expects, and a range says which part of a buffer or texture it uses. Two views of overlapping storage can conflict even when their names differ. A pass that loads an attachment reads its previous version before it writes the new one. A discarded attachment cannot feed a later reader.

The plan holds the order, the dependencies, and the first and last use of each resource. Three cases are easy to miss:

- A layout change waits for all stages that contribute to it, in a single barrier for the transition.
- A handoff between two reader stages can need synchronization even when the layout stays the same.
- A dependency between two outside boundaries still counts when the batch leaves a part of the import untouched.

The graph never frees storage. Its owner keeps the resources until the graphics card reports completion.

### Persistent fields

A field keeps records on the graphics card from frame to frame. The game states which [dispatches](../../raysynapse/device/passes/field-order.hpp) depend on which, at most 64 in a frame, and every overlapping pair with a write needs a declared path between its two sides. The [recording](../../raysynapse/device/passes/field.cpp) goes through the graph compiler and keeps that order.

[field-simulation.hpp](../../raysynapse/device/passes/field-simulation.hpp) refuses a wrong frame before anything is written. Its result becomes the start of the next frame as soon as the queue has the list, and a picture that fails later takes nothing back. A list that never reached the queue changed nothing, so the game can ask for the same step again.

A browser can drop a list after it took it. Each snapshot therefore carries a receipt of its frame, because a staging map alone does not prove that the graphics card wrote the data. After a wrong receipt the state is unknown, and the field has to be made again. The [field tests](../../raysynapse/device/tests/passes/field-tests.cpp) cover order, pause, reset, stale plans and reuse.

### Time markers

The [marker recorder](../../raysynapse/device/pass-markers.hpp) identifies a measurement by the ticket of the profiler and its number within the frame. The label is for people. Direct3D 12 and WebGPU give each measurement a start and an end of its own, and keep the first 256. On Vulkan neighbours share a timestamp, so more than 256 make the whole measurement invalid. [Its tests](../../raysynapse/device/tests/marker-tests.cpp) cover overflow and late completion.

## Native installation

The [native consumer](../../packaging/README.md#check-the-windows-native-consumers) selects one device per installation. The producer compiles the stock programs with Slang. The installed staging helpers resolve them relative to the moved prefix and copy the requested groups beside the application. This keeps the compiler out of a consumer that uses the supplied programs. Changing the shader source or defining a custom program needs a compiler again. The CPU render target needs neither a device nor shader staging.

## Upscaling

Guide: [Upscaling](../upscaling.md). Reach, Windows runtime files and outstanding measurements are in [the technical record](upscaling.md).

`Quality::upscale` is an optional copied request. Absence leaves the existing path untouched. Presence prepares a view state and support table, including an Off request for later menu edits. Selection consults queried capabilities, dimensions and allocation results. Automatic tries DLSS, AMD's runtime, built-in FSR, existing temporal reconstruction and spatial enlargement in order. A named technique starts at its place in that order; explicit FSR and Temporal requests never evaluate a vendor program. Both backends run the same Slang programs for built-in FSR; neither DLSS nor AMD's runtime has been drawn or measured on a graphics card yet.

Built-in FSR ports AMD's 3.1.6 algorithm to Slang. It uses jittered scene colour, depth, geometric motion and history to reconstruct linear HDR before the display finish and HUD. Its active path replaces the stock colour history instead of adding another temporal resolve. Per-view state keeps exposure, reset, extents and completed-frame metadata together. A failed replacement retains the last completed image and reports the current refusal separately. Target replacement invalidates the removed generation.

**Around the upscaler.** The [shared steps](../../raysynapse/device/passes/upscale.hpp) mark what has no motion of its own, compose the picture that an upscaler reads and turn its result into the display or into the linear picture of the output pass. Built-in FSR on all three APIs and both vendor libraries take the same ones. One kept picture holds three things in a frame. First it has the reflected light of the last frame, which the mask compares with. Then the high clouds of the last frame go into it under this frame's light, and at last a copy of the scene before its blended surfaces. After those the new reflected light takes its place. A [graph test](../../raysynapse/device/tests/graph/upscale.cpp) derives this order from what each step reads and writes. The spatial filter is the last step alone. It needs none of these images and reads the scene directly.

**One policy for each view.** The [upscaling policy](../../raysynapse/device/passes/temporal.hpp) decides for all three backends what is offered, what is tried in which order, which memory counts and what draws after a refusal. Each backend answers it with allocations, fences and byte counts. A refused technique stays refused in steady play. A change of the mode, technique, size or kind of picture forgets every refusal, and so does Off and on. A refused history of the stock resolve is asked for again after 300 views. A replacement takes its memory from [the plan for all optional parts](#images-of-a-view), and can always use what the view gives up for it. Where the driver does not report free memory, one view gets at most 768 MiB and what the other views leave of 1,024 MiB. The scene pictures do not count there. The restored history has the tier of the view profile where it fits. In the browser the old technique draws until the answer arrives. Where both do not fit together, FSR goes first and the last picture stays. A camera with four scene samples changes to one for upscaling. When that is refused, the last picture stays and no frame tries it again. Another request, size, set of render targets or view profile does, and so does Off and on. The first render targets fix the samples on Direct3D 12 and Vulkan, so `setTargets` waits for the last window frame before that change.

WebGPU enables `texture-formats-tier1` only when offered, and chooses storage from the features of the actual created device. Narrow formats reduce memory; the core-format wide path preserves the same algorithm. Both are WebGPU. Neither format choice adds a scene combination: the [remaining ones](../upscaling.md#limits) select existing reconstruction.

Four-sample preparation retains a legal alternate profile without overwriting a caller's spare one. Active upscaling uses one sample. Where no legal pair exists, preparation uses one sample even Off and reports the requested count separately. Size and technique changes may allocate or compile on first use; settled draws reuse resources. The TypeScript generator carries the same optional request and owned state into one renderer Wasm. When preparation is present, the loader fetches the common FSR group and the biased versions of the camera groups already in use. Each biased group stores its changed declaration and refers to shared declarations in the base and its ordinary parent group; [download measurements](upscaling.md#shader-download-size) distinguish this npm path from the current C++ package.

## Sun shadows

Guide: [Sun shadows over a whole level](../sun-shadows.md). See also the [technical notes](measurements.md#sun-shadows-95).

**What stays fixed on High.** A tile is one depth layer. Its address contains the view, the level and two signed grid coordinates in the plane perpendicular to the sun. Camera motion changes the list of addresses. It leaves the sampling grid in place. The five near levels start at 1/256 m per texel in the large pool and double in pitch. Two wide levels use one and two metres. Each 512² layer has a four-texel guard on each edge. The shader chooses the level from the projected pixel size, blends at the boundary and tries a coarser tile when needed. It follows the receiver plane under the filter.

The CPU projects the corners of each depth slice into the grid. It reserves the roots of lamps and cascades before spending the rest on detail. A tile keeps its depth range until a caster outgrows it. Edits invalidate the affected cells. The renderer tracks moving casters and the arrival of finer geometry. Both use the same update list as other shadow pages.

**When the cache can take over.** The first four frames after a cold start or large cut use fitted maps. During filling, each reused cascade frees work for one new tile, up to three in a frame. Large central regions come first. Once the grid is ready the receiver blends to it over eight frames. A change of sun direction returns to cascades through three more quiet frames. More than two moving draws per cascade keeps them for twelve quiet frames. A view also keeps them when coordinate error reaches half a fine texel.

**What happens on a small card.** The game supplies an ordinary pool and an optional depth budget. The renderer checks local headroom with the ordinary pool still live. The replacement needs 192 MiB, twice that with a separate still layer. Direct3D 12 creates every required depth array before draining the queue and changing the views. On refusal the old dimensions still work. WebGPU has no local budget reading and keeps the ordinary pool. Read [the two camera paths and remaining limits](../progress.md#sun-tiles-on-high).

**Where the cascades end.** The first cascade ends near `near × (D / near)^(1/N)` blended with `D / N`. With N = 3, D = 80, near = 0.1 and the default split it covers the first 7 m, so the ground around the player gets the finest texels. A texel of cascade *i* is about `2 × radius / pageSize` metres, where the radius bounds that slice of the view. Doubling `pageSize` halves it. Halving D shrinks the far cascades most.

**When a cascade is redrawn.**

- **A still camera with still casters** draws none.
- **An animated caster** (skinned, or marked dynamic) redraws every cascade that holds it and that its bounds reach, padded by its own size. A coarser cascade also covers the ground near the camera, but nobody reads it there, so after a few frames it [leaves a nearby character out](#casters-nobody-needs) and keeps its page. One 100 m away redraws only the last. Each redraw is one depth pass over the casters in that cascade's box. This relies on the draw bounds following the deformed mesh: update them from `Skinning::bounds` after posing, as the [skinning bounds contract](../skinning.md#behavior-and-compatibility) says (Stage does this for you). A host that moves vertices without updating the bounds loses the shadow in cascades the stale box does not reach. Where bounds cannot follow, pad them with `DrawStyle::padding` (or `shadows::State::padding`) by the furthest a vertex can move.
- **Turning or walking** usually redraws all of them.
- **With `Quality::movingShadows`** a page that only moving draws changed keeps the rest. See [what stands still](#what-stands-still).
- **Each view keeps its own.** With `cascades` pages per view, a still second view keeps its cascades while another view moves. With fewer, the views take turns and redraw every frame.

- **Fits the view.** Each cascade is a sphere around its slice of the camera's view, for perspective and orthographic cameras. Its size does not change when the camera turns.
- **Holds still.** The box moves in whole texels of its own page, so edges do not crawl as the camera turns or walks.
- **Reaches behind.** A tower behind the camera or above the view still casts into it. The box extends toward the sun over every caster in its column.
- **Covers its depth.** The depth range spans the receivers in the column away from the sun as well as the casters toward it, with a quarter to spare on each side, so ground seen from eye height in any direction stays inside its cascade. Of an object wider than the cascade only the piece in the column counts. Land out to the horizon would otherwise stretch the range to hundreds of kilometres, and with it the least offset of a shadow, which is 2 millionths of the range. An object with a triangle longer than 6.25 km counts with its whole box, because such a triangle draws stripes in a short range under a low sun. So does one wider than that whose triangles are not known: it deforms, or it has detail levels or clusters. The triangles of a large object are read once, when a map first asks.
- **Blends.** Near the edge of a cascade, sideways or in depth, a receiver mixes it with the next. Past `sunDistance` the shadow fades out over the last tenth, or into the wide maps.
- **Goes on beyond the cascades.** `Options::sunReach` adds two wide maps, centred on the camera and not on its view, so turning never draws them. The second covers the reach. The first covers `sqrt(sunDistance × sunReach)`, so each step coarsens by the same factor. Each moves in steps of a sixteenth of its width, which are whole texels, and stays while the camera is within three quarters of a step. The same view drawn with differently placed maps differs by at most 2 codes of 255. They hold only draws that rest, and their depth range spans everything that rests, in view or not. The cascades fade into the first one over the last tenth of `sunDistance`, the first blends into the second at its border, and the second fades to lit past nine tenths of its half width.
- **Biases by texel.** Each cascade's depth bias is at least half its own texel size, so far cascades do not stripe flat lit ground. With the soft filter, a shadow that has left its caster by two to six texels gets a cone 1.6 texels in radius, so its steps are hidden. The cone also needs enough blocked samples, so one stray sample does not darken a pixel alone. At contact the edge stays one texel wide, which keeps small casters grounded and leaves teeth where a part shades the body it touches.
- **Softens contact on bodies, skin and cloth.** What touches a body is its own chin or arm, a strap or a collar, whose edge shows every step of the map and crawls as the body turns. A draw in `Scene::deform`, which holds everything with a skeleton, and a material with `lobes.scatter` or `lobes.sheen` therefore start with a cone 2.5 texels in radius where the caster touches it. A small caster on such a surface loses some of its shadow. Every other material keeps the narrow edge. [The strap in kit-check](../progress.md#a-face-in-motion-beside-unreal) holds both.
- **Ends that trust 32 texels up.** A surface that lies almost along the light has no end to its plane's rise, so light came through any roof above it. A blocker more than 32 texels of the page above the receiver now always counts. Up to 5 degrees off the light the widest sample needs less than that.
- **Trusts the receiver's plane only toward the light.** Each filter sample is compared with the plane of the receiver's own triangle, extended to the sample. Where that plane falls away from the light, the sample is compared with the receiver's own depth instead, so a lit slope that rises out of a concave crease next to the pixel no longer shadows it. Where the plane comes toward the light, the sample allows twice that rise. This applies to every page filter, for cascades and nested sun pages, and costs one `abs` and one multiply-add per sample. The comparison at the pixel itself is unchanged, so contact shadows stay attached. The price is at the edge of very low casters. A blocker beside the pixel and less than about a texel above the receiver's plane is ignored on the side facing the sun, so the penumbra of such a caster narrows by less than a texel.
- **Two bias settings, one for each path.** `shadows::Options::bias`, in metres (default 0.0005), is the least depth offset of every shadow page: sun cascades, nested sun pages and local lights. Fitted cascades add half their own texel on top of it. `Effects::bias` (default 0.002) moves only the single sun map, which Low uses and which the bounce light reads. Neither one changes the other path.
- **Every view fits its own.** A monitor drawn with `renderTo` and the main view each get cascades for their own camera from the same pool. With pages for both, each keeps its own while still. Draw the monitor less often if its camera moves and that costs too much.

Surface shaders that cut out or dissolve change the shadow in every cascade. GPU and CPU skinning, `Pipeline::edit`, Stage spawns and removes, render targets, four samples and spot and point pages in the same pool all work with it. [Kit check](../../examples/kit-check/README.md) and [Stage check](../../examples/stage-check/README.md) test each on both backends.

`setSunCascades` keeps the rest of the current `shadows::Options`. It is the same as `setShadowPages(shadows::Options::sun(3, 80))` when there are no shadowed lights. A fitted cascade is one whole page unless you set `directionalDivisions`. `Effects::center` and `extent` keep placing only the sun map that feeds the bounce light. While cascades hold the sun and no bounce reads that map, it is not drawn.

### Casters nobody needs

A fitted cascade covers more than the camera sees: a sphere around its slice, and the whole column toward the sun. `shadows::Set::build` takes `Readers`, which says who looks the sun up before the next build. With `Readers::surfaces` or `Readers::view` a cascade leaves a caster out in two cases:

- **A finer cascade is read instead.** A point takes the first cascade that holds it and blends with the next only in the outer 15% of the half width. A caster that lies wholly inside the inner 85% of a finer cascade, in the sun's plane, shades only points that never read the coarser one.
- **Its shadow misses the view.** The caster's box slides away from the sun. If it never meets the camera's view out to `sunDistance`, no visible point is behind it. For surfaces the view also ends at the lowest visible draw. Fog reads the air below that as well, so `Readers::view` leaves this limit out.

Do not end the view at the cascade's own split. Cascades are chosen by which map holds the point, so a fine map also serves points beyond its slice.

Both tests grow the box by eight texels of the cascade, twice the reach of the filter, and animated boxes by their own size.

**The cache decides when.** What is needed changes with every turn of the camera, even while a cascade stays on the same texels. So a page is drawn whole the first time and after a rest. Only a page that was already redrawn within its last four uses leaves casters out, with a view 20% wider and twice the margin. A page remembers which casters it holds. If a missing one is needed while the page is otherwise current, it is drawn whole again. An edit to a caster that a page does not hold leaves that page alone.

The pipeline picks the readers: `anywhere` while a planar mirror is drawn, because its virtual eye shades points outside the view, `view` with volumetric fog and `surfaces` otherwise. The default of `build` is `anywhere`, which draws every caster. `Stats::skipped` counts what was left out.

`raysynapse-shadow-pages-tests` compares the pages with whole ones at random points along a moving camera, using the shader's choice of cascade.

**The overhead sun.** The light's axes come from the sun direction. When the sun passes within about 2.6° of straight up the axes turn by 90° and every cascade is drawn again once. Any continuous choice of axes has such a point somewhere.

**Four samples.** A pixel at the edge of a triangle is shaded once, for its middle, though the triangle may cover only a corner of it. There the plane of the triangle has already run under or over the ground that is really in the middle. So a pixel that is not covered whole asks for the sun at the middle of the samples that it does cover, on the same plane. Pictures with one sample skip that. Materials with [lobes](../surfaces.md) and the shadows of lamps still ask at the middle of the pixel.

**Counts.** With the soft filter 6 specks remain against zero, and 11 with the others. With four samples it is 3, 6, 6, 3 for soft, compact, hard and soft with contact shadows.

### What stands still

With `Quality::movingShadows` the pool has a second depth array of the same size. A draw counts as moving when its style has `moves`, when it is skinned or when its shader moves vertices. `shadows::Update::still` tells the backend what to do with a page:

| Step | When | Work |
|---|---|---|
| `none` | The page is new, its projection changed or something that stands still changed | Clear, draw everything, as without the setting |
| `draw` | Only movers changed since then | Clear, draw what stands still, copy it to the second layer, draw the movers |
| `save` | A mover comes into a page that had none | Copy the page to the second layer, draw the movers |
| `load` | Only movers changed, and the second layer is there | Copy the second layer to the page, draw the movers |

So a page never takes more draws than without the setting. A cascade that follows a walking camera gets a new projection nearly every frame and stays with `none`. The second layer is made one frame later, when the projection has held.

- **The shaders do not change.** They read the same pages, so the picture is the same to the bit.
- **Each backend copies once a frame.** All pages that clear are drawn first, then every copy runs, then the movers are drawn. The GPU changes between drawing and copying only twice, however many pages take part.
- **Movers are left out where they do not reach.** Without the setting an animated draw goes into every page of a lamp. With it the test of the fitted cascades applies to lamps too: the box of the draw, at twice its size. Its bounds have to follow the pose.
- **Views that take turns.** A page of another view is marked when a mover passes through it and keeps its second layer. Without the setting it is given up.
- **A change of `moves`** counts as a change of what stands still.

`Stats::kept` counts the `save` and `load` steps. `raysynapse-shadow-pages-tests` plays all steps with random movement and compares each page with one that was drawn new.

## Ray-traced shadows

Guide: [Ray-traced shadows](../ray-traced-shadows.md). Plan, sources and limits: [Shadows plan](shadows.md).

The passes run between the depth of a view and its colour, where contact shadows would, and leave the shade in the same words. The colour pass then reads one number and skips the 36 samples of the soft filter.

- **One ray first.** Every pixel sends one ray to a point on each light. Sixteen neighbours aim at sixteen different points that cover the light evenly.
- **More where they disagree.** Where five by five pixels around a pixel do not agree, it lies at an edge. Only there eight more rays go out, from different places inside the pixel to different points on the light. Everywhere else the first ray is the answer.
- **A small filter.** What is left of the pattern is smoothed over at most five by five pixels of the same surface. The hits say how soft the edge is there, and a hard edge is not smoothed at all.
- **No history.** The pattern is the same in every frame. A still camera draws the same bytes, nothing trails, and a cut is right at once.
- **Where a ray starts.** About a pixel above the surface, plus what the depth buffer rounds away. The camera may show a simpler version of a mesh than rays do, and that version strays by less than a pixel. More than 1,048 m from the origin the start rises with the rounding of positions, to 3 cm at 32 km. There the lines through the pixels also come from two points each. The matrix of the camera is rounded, so they no longer meet exactly in the eye. [What went wrong before](../progress.md#ground-that-turned-dark-with-ray-traced-shadows).
- **Round bodies made of flat triangles.** Near the edge of light a triangle can be turned away from a lamp that the round shape still sees. A ray from its surface would hit the body at once, and the triangle would show as a hard dark patch. Such a pixel sends its ray from just inside the body, and the ray may pass the back of a face as long as it is less than a pixel deep. The colour pass then fades the light where the smooth normal turns away too. The limit in pixels fits small and large bodies alike and keeps light from coming through walls. This is the [shadow terminator problem](https://doi.org/10.1145/3306307.3328172).
- **One tree for each mesh.** All copies of a wall share it. The card builds the trees from the vertices it already has, up to half a million triangles a frame, and packs each one as soon as its final size is known. A tree over all objects is built again only when something moved.
- **Bodies** have a tree each, which follows the pose. A tree that only follows gets slower with time, so one of them is built afresh each frame.
- **Simpler trees further away.** The tree of a body holds the simplest of its [versions](../lod.md#animated-models-on-a-stage) that is off by at most a pixel, on the body and wherever its shadow falls in the view. A low sun can lay the shadow of a distant body at the feet of the camera. So the choice follows the light for as long as it stays in the picture, and behind a lamp the error grows on the way.
- **Every triangle close by.** Light that nearly runs along a surface shows an error of a pixel as a line many pixels long. So a body keeps all its triangles where a metre covers more than 215 pixels. That is 4.1 m from a camera with a field of view of 63 degrees at 1080p, and further out in a narrower or finer picture. [How that number was found](shadows.md#simpler-trees-for-bodies).
- **When a tree changes.** It takes a simpler version only at three quarters of either limit, so a small step back and forth changes nothing. The new tree is built in the frame that chose it, in the memory of the old one, which has room for the whole mesh from the start. A frame builds at most half a million triangles that way. The trees that are off by the most come first, and simpler ones wait for all finer ones. A tree that waits still follows the pose. After a cut, or a jump of the camera that the renderer takes for one, every body has a tree that is fine enough at once.
- **Two sets of camera programs.** The code that reads rays costs time in every pixel even when no ray was sent, because a graphics card plans its registers for the longest way through a program. So on Windows it is only in programs whose names start with `rays-`. `raysynapse_stage_ray_shadows` builds one for each camera with shadow pages, also for those with probe light, baked light, occlusion or a shader of the game. A pipeline loads them only when it reserves rays on a card that can trace. [What that saves](../progress.md#ray-traced-shadows-cost-only-the-games-that-have-them).
- **Whose shade it is.** A pixel of the colour pass takes the answer of the rays when its own depth is the one they looked from. Two pixels of the slope and one part in 10,000 of the depth value may lie between. So glass that lies on a table takes the shade of the table. Calculated, not measured: with a near plane of 0.1 m the second part alone reaches 5 cm in front of a surface at 7 m from the camera and 90 cm at 30 m. With `Quality::reversedDepth` it stays below a centimetre at both. Contact shadows follow the same rule.
- **Holes.** Only objects with a cutoff stop a ray to read their texture. A scene without them uses programs that never ask.
- **Memory before the frame.** Everything a frame needs is taken before its commands are recorded. When the card has none left, the maps draw and nothing else fails.
- **The maps stay.** They shade what the depth does not hold: glass, thin lines, what a mirror shows, the surfaces of shaders that look behind them, and the other surface of a pixel with four samples. Where a host shader moves a caster or can cut holes in it, or its finest pieces stream, the triangles in the scene are not those on screen. Such a caster is in the maps alone, and the darker of both wins.

## Contact shadows of the sun and of lamps

Guide: [Contact shadows](../contact-shadows.md). Plan, sources and limits: [Shadows plan](shadows.md).

The pass runs between the depth of a view and its colour. It follows [Screen Space Shadows by Bend Studio](https://www.bendstudio.com/blog/inside-bend-screen-space-shadows/), with their published settings except for the length.

- **A line, not a pixel.** All pixels on one line toward the sun look at the same depths. A group of 64 pixels lies along such a line. It reads the depths of its own stretch and of the stretches ahead once, 64 at a time, and all its pixels share them. The picture falls into up to eight fans of lines around the place of the sun.
- **A plain slope.** Depth as the card stores it changes evenly along a straight line. So a way to the sun is one number for each pixel, and each depth on the way needs one division and one comparison.
- **The length follows the height of the view.** A shadow reaches `ContactShadows::length` of that height, 6% by default, so it covers the same part of the picture at every resolution. There is one sample for each pixel on the way, in multiples of four: 64 at 1080 rows, 88 at 1440 and 128 at 2160, at least 12 and at most 256. The first four darken alone, so that a foot is firm on the ground. The others are averaged in fours, against jagged edges. The last eight fade.
- **Edges cast nothing.** A line passes up to half a pixel beside the middle of its pixels. On one surface the caster moves away by as much as the surface may fall there. Where two objects meet nobody knows what is between them, so such a pixel shades nothing. When these pixels did, the crests of hills drew dots on the ground behind them, 669 where 22 are allowed. Now there are 6.
- **The shade carries its depth.** One word for each pixel holds the shade in its low byte and the depth of its surface above. A pixel uses the shade only if the depth is its own, so glass does not take the shade of what stands behind it.
- **The darker of the two wins.** The colour pass takes the smaller of the map's light and this one. What both see darkens once.
- **No noise and no history.** Nothing trails, and a cut shows the shade at once.

The words lie in the light buffer behind the light points, so the colour pass needs no other binding on either backend.

**Lamps** run the same pass, once for each. Five differences:

- **Which ones.** Of the lamps with a shadow map, the up to four that light the view most: their brightness, over the squared distance to the camera, times the share of their range that the view can hold. A lamp loses its strength as the next one comes close to it, so two lamps never swap at once.
- **Where.** Only the lines that cross the box around the range of the lamp. A lamp far off costs a part of the full price.
- **A second word** behind those of the whole view has a byte for each lamp. It holds one to eight ones, from no light to all of it. Where two lines cross a pixel the lighter one must win, and with this code that is a single `or`, so four lamps share a word without waiting for each other. The depth is written once, by the sun or by the pass that clears.
- **Its own shade.** Nothing within 25 cm of a lamp counts as a caster. Otherwise a thin lampshade in the picture would darken half a room that the shadow map lights.
- **Not too thick.** A surface counts as half a percent of its distance thick, but for a lamp never as more than 5 cm. Without that end a ledge 40 m away drew a smudge on the wall behind it.

Where the pass leaves no light at all, the colour pass skips the shadow map of that lamp.

## Many lights

Guide: [Many lights in one frame](../many-lights.md).

**What passed and what failed.** In a development scene with opaque and transparent surfaces, the tested selection paths matched their exhaustive reference on each backend. A separate analytical check still found errors above 1% for some dim contributions, including values rounding to zero.

With 512 lights, the typical clustered path stayed under the 16.67 ms GPU target in this test. Exhaustive evaluation and forced overflow exceeded the target on both backends. Some CPU list builds also exceeded 0.5 ms.

| GPU time, p95 | D3D12 raster | Chromium WebGPU |
| --- | ---: | ---: |
| Clustered | 11.58 ms | 15.89 ms |
| Exhaustive | 29.95 ms | 45.41 ms |
| Clustered with forced overflow | 29.42 ms | 41.96 ms |

Measured on an RTX 4090 at 1672 × 941 with four samples. Each number is the median of three trial p95s, with 60 warmup frames and 360 measured frames per trial. Browser GPU times exclude queue writes. These results describe one development workload outside the release. They aren't measurements of the viewer, the CPU example or the browser flights.

**Still open.** Independent inspection of a new camera route, broader device testing and worst-case frame pacing remain open.

**Status.** Experimental in 0.1.0-alpha.2 (roadmap item L03).

### Light layers

**Sources.** [Lights](../../raysynapse/render/lights.hpp) · [Draws](../../raysynapse/render/renderer.hpp) · [Shaders](../../raysynapse/device/shaders/types.slang) · [Hardware check](../../examples/kit-check/marks.hpp)

Unreal Engine calls these [lighting channels](https://dev.epicgames.com/documentation/en-us/unreal-engine/using-lighting-channels-in-unreal-engine) and has three of them. The lights of Unity's HDRP use 16 of its [rendering layers](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Rendering-Layers.html). This version has 16 too, on lamps and on the sun.

**Where the bits are.** The record of a lamp had 24 free bits beside its baked channel. The upper 16 hold the layers that it leaves out, so a lamp for every layer stores the same words as before. The instance of a draw keeps its layers as a whole number in the unused fourth value beside its emission. The sign of that value already said that a draw never shows in a mirror. No buffer grows and no program is added.

**What an unmasked frame pays.** One word of the frame says whether any lamp or the sun leaves a layer out. While it is zero, the shaders skip the comparison with a uniform branch.

**What stays out.** Masked shadows would need a shadow map for each set of layers, so every object casts for every lamp. Light that arrives from the surroundings has no lamp to ask. Fog holds one value for all the air at a place, so it takes the light of the first layer.

## A picture as the sky

[Guide](../sky.md) · [Test log](../progress.md#put-a-picture-behind-the-scene)

One triangle covers the screen on the far plane, after the opaque draws. Its depth test takes only samples where nothing has written depth, so it costs nothing behind a wall and it is right at every one of four samples along an edge. The pixel program turns its place on the screen into a direction. It takes that from the rows of the projection that leave out the position of the camera, so the sky stays put a kilometre from the origin as it does at zero.

**One level.** The texture coordinate jumps by a whole turn where the left edge of the panorama meets the right one. A sampler that compares neighbouring pixels would read the smallest level there and draw a grey line. The program picks the level from the angle that a pixel covers, which has no jump.

**A surface very far away.** The sky writes a colour, full coverage, a motion and a depth of 60 km. Bloom, fog, glass, a mirrored floor and history then handle it like any distant wall, without a case for the background. The motion comes from the turn of the camera alone.

**Storage.** Texels share one exponent between three colours, nine bits each, in four bytes. That holds the sun and the night in one picture. A picture of 4096 × 2048 with all its levels takes 43 MiB.

## A sky with weather

[Guide](../open-sky.md) · [Test log](../progress.md)

**Everything follows from numbers.** The sky, its light, its shadows and its lightning are functions of `render::OpenSky`, a seed and the time. A replay and a network game agree without saved state.

**Nothing that draws surfaces gets a new input.** Every photometric program already reads the fog buffer, the environment atlas and the four light values of the probes. The open sky writes into those three: the air between the camera and surfaces out to 200 km, a map of the shadow of clouds, and the light of the sky with its clouds. Glass, hair, terrain and your own shaders follow by themselves.

**Clouds over bounced light.** The rays of the probes, of traced occlusion and of the surface grid ask the same map of cloud shadow where they end, so a room under a closed deck gets darker with the street outside. They read the map itself and not the copy in the fog buffer, because they run before the view has one. The bounce from the sun map and that of `setIndirectSurfaces` take the shade at the surface that receives them. A texel of the sun map holds sunlight and glow in one number. A white surface can send only so much of the sun, so whatever is above that counts as glow and stays. While clouds drift, neither the probes nor the surface grid rest. They do again a second after the time of the sky and its settings have stopped. The first clouds come some frames after the first picture, so the probes hurry when they do.

**Programs for a game with a sky.** The cameras, fog, fire, smoke and the rays of bounced light are compiled without any code of the sky and the weather. `raysynapse_stage_open_sky` and `raysynapse_stage_weather` compile them once more with it, when the target has staged everything else. On Windows these variants have names of their own, beginning with `sky-` or `weather-`, because unused code slows the pixels of a camera even behind a branch that is never taken, and the Pipeline picks by its settings. In the browser one variant with both takes the name of the plain program, so a page downloads one of the two. There a pipeline constant leaves out what a frame does not use. The C++ of both passes is in files of its own, which the linker takes only for a target that stages them, see [parts.hpp](../../raysynapse/device/webgpu/parts.hpp). The [TypeScript package](../typescript.md) keeps the variants in groups of their own and loads them when the settings ask for a sky or weather. `node examples/kit-check/same-programs.mjs` compares the programs of a game without either with those of another revision.

**Room behind the constants.** On Direct3D 12 the passes of the sky and the weather get their blocks of constants by address alone, so the driver does not know where a block ends. The Windows software renderer reads the last register that a block could have, 64 KB behind its start, whenever a program works out the index of a row, and the device was lost where no memory lay there. So 64 KB stay free behind the last block of each buffer (`CONSTANT_REACH`), and the shaders keep every such index inside its array ([rows.slang](../../raysynapse/device/shaders/rows.slang)), because a read outside is undefined on every card.

**Air.** Light is worked out at 610, 540 and 450 nm and turned into the colours of the scene once, at the end, as a camera set to daylight would. The matrix also takes out a small steady lack of green that three wavelengths leave, so sunlit clouds and snow are white. One small table holds how much of a beam reaches a height, a second one light that the air scatters more than once, and a third one the whole sky from the camera. The first two are made again only when the air changes. Haze is set by how far one can see. Its droplets have many sizes: most of them scatter the light widely, and a few large ones make the glow within some degrees of the sun. The two lobes follow Mie's theory for the sizes over land.

**Scaled pictures.** The sky moves as the camera turns, so the [temporal resolve](../../raysynapse/device/shaders/temporal.slang) follows it like a surface. That costs most where nothing can be gained. Where all nine pixels around one are sky and differ by 1% at most, it takes the picture of this frame and reads no history. A wire thinner than a pixel is the exception: where history still holds one, it is read as before. Games without an open sky get programs without this test.

**Even skies on 8 bits.** A clear sky changes by less than one step of an 8-bit display from pixel to pixel, so the steps would show as bands. The last program that writes the codes of the display adds half a step of a [fixed pattern](../../raysynapse/device/shaders/steps.slang). That is the output pass where a game has one, the resolve elsewhere. The history never sees the pattern, and HDR output does not get it. Games without an open sky use the programs without it.

**Low clouds.** Maps around the camera say how far the next cloud is, so a ray crosses empty air in a few steps. Inside a cloud it takes short ones. Each cloud grows and dissolves by itself. Heaps cover at most a third of the ground. What more cover asks for starts as single small clouds between them and grows together into a layer above them. A thick layer with gaps and without heaps is a field of broad domes, wider than high. While it has gaps no layer is thicker than 1,200 metres, whatever `thickness` asks for. Its parts would otherwise be pillars with straight walls, which a change from fair weather to a downpour showed for some seconds. It grows deep over the last tenth of its cover, and thins out before it opens. A volume around the camera holds how much light reaches each place in the clouds. The picture is traced at a part of the pixels and completed from the frames before, moved by the drift. After a cut nothing came before. Until its own ray comes, a place then shows the rays around it, mixed by how near they pass. So the first tenth of a second is soft and shows no raster. On `medium`, about half of the rays rest in each frame, where the picture already knows what is there. On `high` every ray runs.

**Light in clouds.** Light that has turned once to three times in a cloud still knows where it came from, so rims shine around the sun. Light that has turned many times comes back evenly, and a thick cloud that faces the sun is as bright as a white wall. How much cloud lies before and behind a place says how much of each it sends. For a storm that is several kilometres of cloud, or its towers would be grey. The light of the sky comes from above and from below at eight heights. Under a low sun more of it comes from the sun's side. A closed layer hides the sky: what falls out of it is grey and darker toward the horizon than overhead, and land and layer throw it back and forth. These rules were fitted to light traced along millions of paths through the same clouds. The air before a cloud lies partly in the shade of others. Under a low sun this shade lies in level sheets, and the disc of the sun blurs their edges. So each ray looks at the shade in many places, spread over the height of that blur.

**Weather that changes.** All maps of the low clouds in one picture are of one weather. When the clouds of the game move away from it, a second set is made beside the first for the clouds of that moment, a small part in each frame for about two seconds: maps, boxes, storms, the light in them and their shadow. The picture still shows the first. When all of it is there, the picture goes over, and only then the next set begins. So weather that goes on changing is shown as one whole set after the other. The shade on the ground, the light from the sky and the picture of the whole sky are mixed as the picture is. A sky from `render::blend` says in `OpenSky::change` where its clouds go. The second set is then made for the end of a short change, or for a moment about seven seconds ahead in a long one, and the picture arrives there with the game. How long a change lasts follows from its first quarter of a second, also when it begins gently. A game that turns back takes the picture back with it. One that stops leaves it between both sets, and after fifteen seconds it gets a set for just that weather. Without `change` a set shows the weather in which it was begun, and the picture takes four seconds. Slow changes, as over an hour, need no second set. Tiles follow them in place, as long as no two of them differ by more than a player can see. A cut makes one set at once. The first clouds of a sky are a cut too, in the frame in which their programs are there, so the meter and the history of the picture begin with them.

On the way each set has its own light, its own shadow and its own rays, which last from frame to frame as in steady weather, and the view shows a mix of both pictures. No ray of one weather is ever kept for the other, and none sees its light change because the other one comes. The mix goes in even steps of brightness, not of light. Below rain clouds it is many times darker than beside a storm in the sun, and an even mix of light would look like the storm until its very end. The shade on the ground and the picture of the whole sky take the same steps. The depth of the clouds in the map of shadow is mixed by the light that it lets through, because a few hundredths of a deep layer are still a closed one. While the light changes, a kept ray stays close to what the rays around it see now. That does not count as a place without a ray, or every edge would ask for new rays in every frame. Rays that wait for their turn follow the exposure. Each of the two traces half as many rays in a frame, so the rays cost a third to two thirds more than in steady weather and not twice as much. Two other ways were tried and dropped. Clouds that fade within one march are opaque at a hundredth of their density, so most of a change happened in half a second, and rays through thin clouds never end early and took three times as long. A surface that moves from one weather to the next made large clouds jump, because the boxes know only the last 250 metres. The picture of the whole sky, which lakes mirror and which lights the land, takes some time to make. It is made for the moment in which it will be seen.

**Storms.** A storm is a crowd of about a hundred rising bubbles: heaps that carry a flat base, a shelf ahead of it, a core up to the anvil, turrets around the core, a line of younger ones on the side the wind comes from and low ones around the rest of the foot. Place, size and age of each follow from the seed, the time and `age`, so a storm grows, stands and dissolves without saved state. Smaller bubbles ride on the large ones, and heads sit on those. All are joined by a smooth union of their distances, which leaves creases and never holes. The result is a volume of distances for each storm and a map of the thickness of its anvil. The volume is renewed in small parts and is all new after 288 frames. A storm that lives faster than that goes over from one whole volume to the next, as the maps do. The map of the anvil is renewed as a whole, and only when the storm or the wind has changed, because an anvil grows too fast for parts. The march adds the smallest heads from noise and only ever pushes the surface outward.

Its proportions are those of real storms and stand in one place, `STORM_STEM` and the lines after it. A core is about as wide as it is deep. The ice that a tower lifts spreads against the wind until both are equally fast, so the anvil stands out little against the wind, more beside the tower and far behind it. In still air it is a round plate. Its underside climbs outward from the tower to a blunt lip of 900 metres, and downwind it is level and thins out into a veil of fibres. The rates follow from the published mass flux of a severe storm, and twelve photographs were measured for the angles and the lip. A storm that ends dissolves from its base upward, each bubble in its own time, and its anvil stays longest.

The volumes are apart from the boxes of the other clouds, so a storm that comes leaves those as they are, and they take memory only for the storms that are there.

**Memory of clouds.** What a map holds decides its size. The volume of light takes a byte a value: the steps of a depth grow with the depth, because 50 and 51 look alike and 1 and 2 do not. A mix of two neighbours stays close to the mix of their depths, or the edges of clouds would turn brighter. The two wide maps have columns of 64 and 256 metres on every tier, and only their reach differs: a ray of the low tier ends after 60 km. The low tier also leaves out the finest level of the noise, which its wide rays can hardly show. Two more cuts were tried and dropped. With fewer texels in the volume of light, storms lost the form of their dark side. With half the reach of the map of cloud shadow, a storm 20 km away threw no shadow into its own air and turned pale.

**High clouds.** Ice and small lumps are thin, so each layer is one sheet with a map of its thickness. Two maps that slide over each other change its form. The map of the ice follows each place up the wind to the head that its ice fell from. Bundles of all widths, from kilometres to tens of metres, have gaps between them, and each has a length of its own. They bend, and spread away from their head. Light passes through a sheet with the phase function of what it is made of. One table holds those of ice, of droplets of several sizes and of rain, computed ahead from the optics of spheres and prisms. Rings, bows and the glory come from it.

**Rain below clouds.** The map of clouds also says how much falls from each: from thick parts of a layer, from storms and from single clouds more than about a kilometre wide, the more the wider they are. A ray asks for the cloud that a drop left on its way down, so curtains lean with the wind. Strong rain falls faster than weak rain. Broad shafts and thin veins make it uneven, drawn out along the fall. Drops dry up on the way, those of weak veins first, which gives the ragged ends of rain that never lands. The air pushes veins together in one place and apart in another, more so on the way down, so they are of many widths, some meet, and the edge of a shaft is not straight. Each distance shows veins of its own width, from most of a kilometre far away to 80 metres close by. So the eye sees streaks everywhere and never one pillar, and their mean stays what falls. Drops pass on what comes from behind them, half of it from within 26 degrees. So the light of rain is that of the land behind it, of the sky above the horizon and of the dark base of its own cloud, each by its share of that view, and rain looks darker than the sky. The sun makes it bright only around itself and in the bows. Light of the sun spreads before it arrives there, so shade in rain has soft edges. The steps of a ray grow with the distance, because who stands in rain sees the light of the nearest kilometres, and each looks for the sun in three places. They begin at the same distances for all rays, so rays side by side find the same veins and there is no grain. Seen from above, a small cloud behind a curtain looks as if it hung in front of it.

**Where rain ends a ray.** The open sky above a thick deck is many times as bright as rain below it. So a ray of which rain leaves less than a hundredth is closed, or that last share of the sky would draw pale shapes. The ray of a cloud keeps one mean place, which cannot say how much rain hangs before a tree and how much behind it. Where it rains, a ray therefore ends at the land that its pixel shows. Closer than 250 metres it ends at what stands there only if all pixels around do too, and no later frame takes over such a ray, or a tree that moves through the picture would leave a strip of open sky behind. What rain hides before surfaces that near comes from one number a frame: the rain at the eye, read from the same places of the map of clouds as the rays read.

**Lightning.** Time is cut into cells of two seconds with two places, one second apart, where a flash can start. All storms of a sky share these places in proportion to their rates, together at most 60 flashes a minute. The places do not depend on the rates. A change of a rate therefore adds or removes flashes and moves none, and two flashes never start less than a second apart. This limits flicker for people who are sensitive to light. A flash stays in the cloud, strikes the ground or runs along the underside. One in the cloud starts where the towers of the storm stand and has no line, only its light. The line showed through thin places like a scratch. Its path is broken in the middle again and again, with branches that lose their light on the way. Each channel draws its own numbers, so a change of one setting leaves the others where they are. The path is drawn as lines two pixels wide or more whose light stays the same at every distance. Rain in front spreads a part of it into a wide glow.

A flash lights its surroundings as a line and not as a point: four straight stretches of the channel, each with a closed sum. In a cloud, a few steps toward the nearest stretch say how much lies between, so folds in front stay dark. No light is lost in a cloud, only delayed, so a deep flash is faint and broad and never black. The march writes this answer apart from the rest, and the picture multiplies it by the strength of this very frame. So clouds light up in time and nothing of it stays in the history. Beside that light stands how much of it lies in one kilometre of the ray. Near things take only what glows between them and the eye, so their outlines stay clean in heavy rain. The colour is that of 10,000 kelvin at the source. The air takes its blue on the way, so a storm 40 km away flashes orange.

Most of what a flash brings to a street does not come from its channel. It comes from the rain and haze between the houses, which glow, and from the underside of the cloud. This is light from the whole sky, so it goes where that light is: into the atlas that surfaces, probes, fog and drops read anyway. The light of the sky gathers over many frames and leaves flashes out, or they would smear. So the flash is added behind that slow mix, in each frame that it burns, and the frame after it mixes once more without it. For each direction there is a closed sum over the four stretches: along the way through rain, on the underside, and in the mirrored tiles of the channel itself. The underside of a far cloud is a strip thinner than a texel of the atlas. So its sum is a mean over the three degrees of height around a direction, or calm water would show it as a row of spots. A flash that lights matte faces needs only a mean and three slopes, which the processor sums over 192 directions. While a flash rises, the picture keeps less of the frames before it, as it does while the sun turns fast. Otherwise mirrors on wet ground show dark specks from before the strike for some frames.

The light of the channel on a surface depends on the place, so it is the one part in the camera programs. The stretch below the cloud is a straight line from the head of the map of cloud shadow, and what it brings to a face is one closed sum. Where [Weather](../weather.md) keeps a map of what holds the rain off, one compute step works out the shade with the first frame of a bolt, and again when the camera has moved a metre. Its map of 192 texels a side is turned toward the strike. Each row is walked once from that side, and takes along the highest line of sight over all that it has passed, for three heights of the channel. A surface then reads two elements and knows which part of the channel it sees. A search of the heights from every pixel took 39 milliseconds of a frame at 1080p on an Apple GPU, also without a flash: code that stands in a large program takes registers from every pixel, whether it runs or not. For the same reason the light of the channel is a part of its own in the browser. A sky with a storm has that version compiled ahead, and only the frames of a bolt draw with it.

**Dusk.** Layers above the camera are lit by a sun that has set there later. With the bend of light in the air, a layer 6.5 km above the camera loses the direct sun when it stands about 3.6 degrees below the horizon, and one at 8 km at about 3.9. Haze near the ground takes it sooner. After that, red light still comes from the arch over the horizon. Half of the rays that gather light from all sides go to that arch.


**Night and taste.** `SkyLook` changes the parts before the light of the sky is gathered, so the picture, the light on the scene, reflections, fog and distance agree. With every number neutral the picture is the real sky. A real night without a moon is grey in a long exposure, and the sky under a full moon is as blue as by day. It is also a million times darker than a day, and any lamp of a game would blind the camera beside it. So the skies of the starter make their nights 3000 times brighter, more and more while the sun goes from 4 to 14 degrees below the horizon.

**Stars.** Their number grows three times with each magnitude, as in the real sky. The brightest 12,000, or 30,000 at the highest quality, are drawn one by one as small spots that keep their sum of light while they move over the pixels. Fainter ones down to the tenth magnitude have no vertices: the picture of the sky finds the one or two that can touch a pixel in a grid around the earth, so their cost does not depend on their number. The low tier leaves them out. The milky way is drawn once, over several frames, when the first night begins. A list of 43 soft spots places its known star clouds, dark clouds and red nebulae, noise gives them their edges, and dust reddens what shines through it. Water and mirrors read a small cube of the sky, so it carries the milky way and the 64 brightest stars as wide spots.

**When clouds load.** The renderer asks for cloud resources when the sky needs them, including while the previous cover fades out. Readiness is checked before advancing the sky. Each view retains its own history. Releasing a secondary view leaves the main camera's history intact.

## Distance fog and a flashlight

Guide: [Distance fog and a flashlight](../forward.md).

The forward `Device` cone and fog work on Direct3D 12 and WebGPU because both backends pack the same uniforms and run the same forward shader. Nothing here adds a light, a scene object or a preset. [Contract tests](../../raysynapse/device/tests.cpp) check the fields.

### Math reference

This section describes the forward `Device`. The `Pipeline` uses the same fog formula and its own spot and parallel view code.

Let `l` be the unit vector from the receiver to `pointPosition`, `a` the unit spot axis, `d` the distance to the source and `f(v, l)` the material response used for every light.

- **Cone.** `c = dot(-l, a)`, `t = saturate((c - outer) / (inner - outer))` and `w = t² (3 − 2t)`. The point term becomes `w · I · f(v, l) / max(0.001, d²)`. With the cone inactive the shader skips `w` and the point term is computed exactly as before.
- **Fog.** Transmittance is `T = exp(−σ s)` with density `σ`. The shaded colour becomes `C_fog + T (L − C_fog)` before exposure and display mapping. Alpha is unchanged. Unlit and emissive surfaces are fogged too. For a perspective view `s` is the distance from the eye. For a parallel view `s = max(0, dot(v, eye − p))`, the distance from the eye plane along the view ray. Over fogged opaque geometry, source-over blending of a fogged translucent fragment gives the same result as fogging the composite, because the medium is homogeneous.
- **Parallel view vector.** Clip `w` is the dot product of the matrix W row with `(p, 1)`. A parallel projection has a zero world part in that row, so `w` is constant. Points that land on one pixel then differ only along `n = r0 × r1`, the cross product of the world parts of the X and Y rows. The shader uses `v = ±n / |n|`, oriented toward the eye side of the receiver. Each row is scaled by its largest component before normalization so very small or very large orthographic extents do not overflow. A singular matrix falls back to the eye vector. A lens shift only moves the translation column, so detection and the vector are unaffected. A perspective matrix keeps `normalize(eye − p)` with unchanged arithmetic.

The parallel rule lives in [forward.slang](../../raysynapse/device/shaders/forward.slang). The CPU mirror in [tests.cpp](../../raysynapse/device/tests.cpp) checks it against rolled and tilted orthographic cameras, shifted lenses and extreme extents.

### What to check on hardware

- Point the cone at a floor and rotate the camera. The edge should stay soft and follow the axis with no ring at the outer angle.
- Walk away from a lit wall with fog on. It should approach the clear colour from `fogClear`.
- Switch the camera to `orthoHeight > 0` over a flat glossy floor under the sun. The highlight should be uniform across the floor instead of a spot that follows the screen centre.

## Baked static light

Guide: [Baked static light](../baked-light.md).

**Sources.** [Values](../../raysynapse/render/baked.hpp) · [Shader](../../raysynapse/device/shaders/baked.slang) · [Hardware check](../../examples/kit-check/baked.hpp) · [Grader](../../examples/kit-check/baked.mjs)

The caller splits light in two. What the renderer can draw every frame stays live: the sun, the lamps, the sky colour. What needs many rays is stored: the bounce as radiance, and the open share of the sky and of up to four lamp channels as factors. Factors let a game dim a lamp or change the sky without a new bake. Unity's [Shadowmask mode](https://docs.unity3d.com/Manual/LightMode-Mixed-Shadowmask.html) and Unreal's [stationary lights](https://dev.epicgames.com/documentation/en-us/unreal-engine/stationary-light-mobility-in-unreal-engine) give lamps the same four channels. They keep them in lightmap textures. This version keeps them per vertex, so it needs no second UV set or atlas.

### Storage

| Where | Layout |
|---|---|
| Vertex, 12 bytes | Bounce as R9G9B9E5, four 8-bit lamp shares, sky as a float |
| Draw | Three words of the instance's normal matrix that no direction uses, 31 bits in each. Bounce as R7G7B7E5, seven bits of sky, six for each lamp and 6 × 6 for the two directions. The exponent of every word stays between 1 and 128, so it is never zero, subnormal or NaN and passes through each backend unchanged |
| Light | The channel plus one in the last word of the 16-word record, zero before |

The CPU representation stays interleaved. At 65,536 vertices or more, [Direct3D 12](../../raysynapse/device/d3d12/geometry.cpp) checks whether all lamp shares are 255, including the implicit tail. In that case stream the original bounce bits and sky floats side by side. A zero-stride view reads the same four lamp bytes at every vertex. The threshold saves at least four 64 KiB pages before the extra buffer. An edit that closes any channel expands the lamp stream once. A repeated 64 KiB staging block initializes previously open values, then the listed edits overwrite their ranges. Pending CPU changes elsewhere stay unpublished. Subsequent growth preserves both streams and retires the old allocations behind their fence. Recreating the device chooses the layout again.

The vertex stream binds beside the ordinary one and only the camera programs read it. Shadow, depth and velocity programs and their layouts are unchanged. Lobed materials already use the three instance words, so they keep their vertices' values alone.

### Combining the two

For a vertex `v` and a draw `d` the shader uses `sky = v.sky · d.sky`, `lamp = v.lamp · d.lamp` and `bounce = v.bounce + v.sky · d.bounce`. The last term keeps light from the street out of a cupboard. Ambient light, the environment and room probes scale by `sky`. The bounce multiplies the diffuse colour and the reflection weight, so bare metal is not black. Contact shade multiplies the result as it does the live ambient term.

A light with a closed share returns from the light loop before it evaluates the material.

A surface shader can scale the sum of both bounces through `MaterialSurface::baked`. The stored bounce has no record of which lamp it came from, so the shader decides by place. The field exists in every host program and only the `baked-` variants read it.

### Which side it comes from

A vertex value already belongs to one surface normal. A draw has every normal, and one average made characters flat: at one place in a street under an overcast sky, a surface facing up receives 0.29 from the sky, one facing sideways 0.04 to 0.09 and one facing down nothing. `DrawStyle::bakedLean` therefore keeps a direction for the sky and one for the bounce. A surface with the normal `n` receives `value · max(0, 1 + dot(lean, n))`. This is the linear band of spherical harmonics, one colour with a direction each, as [Unity's light probes](https://docs.unity3d.com/Manual/LightProbes-TechnicalInformation.html) hold in their first two bands. The two directions matter apart: the sky comes from above and the shops from the side.

`bakeSides` fits it to six readings: the mean of all six and half the difference of each pair. At the same place the fit gives a share of 0.61 for up, 0.25 to 0.36 for the four sides and 0 for down. The readings were 0.61, 0.16 to 0.43 and 0. A single opening is sharper than the fit can follow, so its peak reads low.

One step of a direction is 0.048 of the mean, about two display codes in the middle greys. The lamps keep no direction, since they are drawn live.

### Off path

`Quality::bakedLight` selects `baked-` camera programs from its own staging call. Without it every stock D3D12 program is byte-identical to the build before the feature. The pipeline then refuses a scene with values. [Virtual geometry](#virtual-geometry) has variants of its own from the same call.

### Cost

RTX 4090, D3D12, 1920 × 1080, one sample, median of 480 frames in six alternating rounds. Run `kit-check --baked-cost` in a build with `-DKIT_CHECK_COST=ON`.

| Camera pass, ms | Stock | Every lamp open | Every lamp closed |
|---|---|---|---|
| Ten meshes of 100,489 vertices, no lamps | 0.099 | 0.110 | 0.110 |
| One wall under 32 lamps that all reach it | 0.513 | 0.613 | 0.354 |

## Shade under characters

Guide: [Shade under characters](../body-shade.md).

**Sources.** [Formulas and list](../../raysynapse/render/body-shade.hpp) · [Shader](../../raysynapse/device/shaders/body-shade.slang) · [Limbs](../../raysynapse/animation/limbs.cpp) · [Tests](../../raysynapse/render/body-shade-tests.cpp) · [Hardware check](../../examples/kit-check/shade.hpp) · [Grader](../../examples/kit-check/baked.mjs)

Simple shapes in place of a character are the usual answer in soft light. [The Last of Us](https://history.siggraph.org/learning/lighting-technology-of-the-last-of-us-by-iwanicki) worked them out against a main direction stored with its light maps, and Unreal Engine has [capsule shadows](https://dev.epicgames.com/documentation/en-us/unreal-engine/capsule-shadows-overview-in-unreal-engine). This version does not use the direction kept with baked light. It evaluates the whole hemisphere for the ambient part and every unshadowed lamp for the rest.

### The two formulas

- **Sky.** A long limb hides the cosine-weighted sky like a flat strip that faces the point. Its form factor has a closed form with one arctangent at each end, clipped at the horizon of the surface. The nearest ball on the limb covers the view onto its end. The larger of the two counts. Against rays traced on a 160 × 160 grid, the largest miss for a leg, a lying limb, a ball and a leaning trunk is 0.032.
- **Lamp.** The closest point between the limb and the line to the lamp gives a gap. The half shadow is `softness × distance` wide there. The covered part of that width goes through a smooth step.

Limbs multiply, as if they hid light independently. The same C++ functions draw the expected values of the hardware check.

- **Glowing surface.** [Probes](#probes) keep apart what comes straight from emitters. That part takes the lamp formula, once for each of the four nearest emitters, with `softness = sqrt(solid angle / π)`. The rest of the probe light takes the sky formula. Each emitter counts by the light it would send without a wall between, faded past the horizon like the light of the probes. Without that fade a line crossed the robot where its surface turned away from the panel. This part is as smooth as the light it dims, so [light points](#probes) work it out and keep the open share beside the colour of the lamps. At a foot or a wheel the shadow is sharper than the points are close. Where the points around a pixel differ by more than 0.06, the pixel works it out itself, and so does a surface that reads its probes at every pixel.

**On its own clothes.** A capsule is fitted around the cloth, so a loose sleeve makes the arm thicker than it is. At full strength the arm left a black stain on the coat below. The shader finds a body's own surface without a flag. The surface belongs to a limb when that limb lies right behind it, within a quarter of its radius, or when it hangs inside the capsule. There the sky part of that body goes toward open by `1 − self`. Floors, walls and other bodies meet neither condition and keep the whole shade. Lamps keep it too.

### Skipping work

- The CPU lays a map over the ground around the crowd and marks, in each square, the bodies within reach. Squares are 1 m wide, or larger where 64 of them do not span the crowd. A pixel reads the square it stands in. The map belongs to the world, so a mirrored eye uses it too. The 64-pixel screen tiles before it could not serve that eye, which walked through every body.
- One capsule around the whole body rejects most lamp rays before any limb is read.
- Past one and a half times its half length, one thicker capsule stands in for all the limbs in the sky term. Its radius is fitted on the CPU each frame from four sides. The largest miss against the limbs is 0.004 for a person and 0.017 for an animal on four legs.

The list sits behind the light words in the light buffer, so it adds no binding and no program. Its offset travels in a frame constant that was always zero.

### Fitting limbs

`fitLimbs` spreads points evenly over the surface in the rest pose and gives each to the joint that moves it most. Joints without children, such as twist and correction joints, go to the joint above while one capsule still fits both. Then neighbours in the skeleton join, cheapest first, until the count is met. The price is the added distance between the mesh and its capsule, plus what a bent joint would add, divided by the thinner radius. Without the bend term a straight leg became one stiff capsule. Without the division the feet went before a third piece of spine did.

### Cost

RTX 4090, D3D12, 1920 × 1080, one sample, bodies of 13 limbs, median of 320 frames in eight alternating rounds. Run `kit-check --shade-cost` in a build with `-DKIT_CHECK_COST=ON`.

| Camera pass, ms | No lamps | 32 lamps that all reach every pixel |
|---|---|---|
| Off | 0.080 | 0.453 |
| Eight bodies out of view | 0.082 | 0.455 |
| Eight bodies 6 m apart | 0.219 | 1.506 |
| 32 bodies 3 m apart | 0.512 | 4.024 |
| Eight bodies 0.8 m apart | 0.359 | 3.054 |

In a private street scene with 72 lamps, baked light, wet reflections and four people of 90,000 triangles in close-up, the camera passes went from 11.6 to 13.3 ms. About 0.8 ms of that fell on the people themselves, whose triangles are smaller than a pixel. A mesh of 20,000 triangles more than halved that part. With a cast of 65 at 2560 × 1440 and 67% scale, the map took the scene passes from 22.5 to 19.0 ms. Without body shade they take 12.9 ms.

What did not help: packing a limb into half the words, skipping lamps that add under one percent, a shorter reach in a close-up, and computing the sky term before the material. The last one cost a second time in the reflection pass and was slower.

## Baked room light

Guide: [Light a room with local probes](../local-probes.md).

**Sources.** [API](../../raysynapse/materials/probes.hpp) · [Shader](../../raysynapse/device/shaders/environment.slang) · [Tests](../../raysynapse/materials/probes-tests.cpp) · [Example](../../examples/game/probes.hpp)

An [environment atlas](../../raysynapse/materials/README.md#bake-an-environment-light) looks the same from every position. One box makes it belong to a room: diffuse light varies between eight baked positions, and reflections line up with the walls of the box.

### How it works

Each corner stores the mean incoming radiance and its first directional moment. The cosine response to these two terms follows [Ramamoorthi and Hanrahan](https://graphics.stanford.edu/papers/envmap/). The shader adds the moment along the surface normal and interpolates between corners.

For reflections, the shader follows each ray to the box and looks up that point from the capture position, as described by [Lagarde and Zanuttini](https://seblagarde.wordpress.com/2012/09/29/image-based-lighting-approaches-and-parallax-corrected-cubemap/). Near a wall it selects a sharper level of the atlas, using the distance-based roughness from [Lagarde and de Rousiers](https://seblagarde.files.wordpress.com/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf). Brushed metal corrects each of its samples separately.

### Check the bake without a GPU

```sh
cmake -S raysynapse -B out/materials -G Ninja -DBUILD_TESTING=ON -DRAYSYNAPSE_BUILD_MATERIALS=ON
cmake --build out/materials
ctest --test-dir out/materials -R probe --output-on-failure
```

The test uses two unrelated boxes. It compares uniform, directional and position-dependent light with exact answers, and checks reflected points with a separate intersection. It covers the C++ counterparts of the shader functions. Use a player to check the shader itself.

## Automatic exposure

Guide: [Automatic exposure](../exposure.md). See also [why a trimmed histogram and high-key scenes](measurements.md#exposure-55) and [the tests](measurements.md#exposure-91).

### How it works

1. The scene passes store colour multiplied by a pre-exposure gain, as Frostbite does. The pre-exposure of frame n is the GPU reading of frame n − 3, or `Lighting::exposure` before there is one. Three frames is how far the GPU may run behind on D3D12, so the readings have arrived and the same frames store the same values on every run. If a reading is late the newest earlier one is used. Temporal history is multiplied by the ratio of this frame's pre-exposure to the last one's, so adapting never resets history.
2. The resolve writes the exposed linear image and its luminance into a view-sized RGBA16F image. Only the output pass reads it. In the browser, a sharp picture without the local bloom, a sky integrated in the resolve, a custom resolve or an inspection view is the same as the new temporal history. The resolve then writes the history alone, the output pass reads that and works out the luminance itself, and the second image is never made. While the view adapts, bloom is extracted at the gain the view displayed in the previous frame rather than at the pre-exposure, because the bloom knee is not linear.
3. A compute pass builds a 128-bin histogram of log2 luminance from −14 to 18 (2^−14 to 2^18 cd/m²), one vote per 2×2 pixel block. Black below 2^−14 does not vote. Each bin also sums where its votes fall inside it, so the mean is not limited to the bin width.
4. One 128-thread group forms the mean of log2 luminance between the `low` and `high` percentiles: EV100 = mean + log2(100 / 12.5). It clamps that to `minimum` and `maximum`, subtracts `compensation` and steps the view's state with `ev += (target − ev) · (1 − e^(−seconds · rate))`. The step is exact for any frame time, so 30, 60 and 120 Hz adapt alike. A cut jumps straight to the target.
5. The display pass multiplies by gain / pre-exposure and applies the [display finish](../finish.md) or the default curve. A card that fills the view ends at 1 / 9.6 linear, which is code 87 without a finish.

The rates `brighter` and `darker` are rates in 1/s, not speeds in EV/s, so a bigger change moves faster. A change of `Exposure::mode` restarts temporal history because the manual path cannot rescale history stored at an automatic pre-exposure.

**Bloom while adapting.** Bloom follows the displayed gain one frame late. At the strongest bloom the halo differs from a fixed exposure at the same gain by 0.14 codes RMS and 2 codes at most in kit-check, where extracting at the pre-exposure differed by 0.53 and 8.

**Recording.** The [shared pass](../../raysynapse/device/passes/display.hpp) meters, adapts, runs the bloom pyramid and draws the display on all three devices. The camera resolves into the picture that the pass owns, or lends its new history, and lends the image to show it in. All views share the histogram, which the adaptation clears for the next view, and one buffer with a state for each. The reading comes back in a buffer of its own, which the pass takes when the graphics card is done with it. On Vulkan the HUD has a render pass of its own.

## Bloom and colour

Guide: [Grade a frame and inspect highlights](../finish.md). See also the [acceptance tests](../qualification.md#image-checks), [choosing the pyramid's strength](measurements.md#finish-89) and the [finish probe](finish-oracle.md#schema-3-the-bloom-pyramid).

### How the image is formed

The [resolve shader](../../raysynapse/device/shaders/resolve.slang) keeps the temporal buffer in linear units. Local bloom uses exposed scene values from the current frame before temporal filtering. It extracts bright energy per pixel with a soft knee from 0.5 to 1.5 and a smooth ceiling of 8. A 5×5 filter uses weights `[1, 4, 6, 4, 1] / 16` along each axis and mirrored edges. The filtered contribution is scaled by `0.25 × bloom` and added to the resolved colour. Setting bloom to zero skips the neighbour reads.

This is a two-pixel local glow. The separately integrated atmospheric sky contributes no bloom. The filter can still flicker on undersampled moving highlights. Four-sample rendering resolves each neighbour before extraction and can cost more. Wider glare and motion stability remain open checks.

**Albedo mip estimate.** The shader takes the longer of the two screen derivatives of UV in texels, computes its base-two logarithm and clamps to the bound mip range.

### The bloom pyramid

**What it does.** The output pass reads the exposed linear image (RGBA16F, before tone mapping and HDR encoding). A compute pass halves it with a 13-tap filter, five overlapping 4×4 boxes weighted ½ and ⅛ each, into up to six levels. The coarsest has a short side of 4 to 8 texels on small views and more on large ones: 12 at 1280×720, 15 at 1672×941. Each downsample tap is held below 65504/6, so the sum of six levels stays finite in RGBA16F; only pixels brighter than that, such as a sun disk, lose light to the bloom. A second pass walks back up, adding a 3×3 tent of each coarser level to the level below. A tent between texel centres covers 4×4 texels, which four filtered reads give exactly. The display pass reads the sum with one more tent and divides by the number of levels, so the blur has unit gain. It replaces `0.25 × bloom` of the pixel with the blur: `lerp(scene, blur, 0.25 × bloom)`. There is no threshold: everything glows in proportion to its light, as in a lens, the sky included. With the sun in view the sky around it brightens: in `kit-check --bloom` at `bloom = 0.5` the green channel rose by a mean of 7.4 codes over the frame. Edges are mirrored. This is the design of [Jimenez 2014, Next Generation Post Processing in Call of Duty: Advanced Warfare](https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare/), with the 13-tap downsample and 3×3 tent upsample that [Filament](https://github.com/google/filament/blob/main/filament/src/materials/bloom/bloomDownsample.mat) ships ([upsample](https://github.com/google/filament/blob/main/filament/src/materials/bloom/bloomUpsample.mat)).

**Exposure, HDR and history.** The blur runs on exposed light, so the halo scales with exposure. Automatic exposure meters the image before bloom, and the temporal history is written before bloom, so bloom never feeds back into either.

**Which sources stay steady.** The pyramid keeps whatever light the rasterizer gives it. A source at least one pixel across keeps its halo within 1% while it moves (1.4% for a 2 pixel square at 4×). A smaller source is missed by the samples at some positions and pulses however it is filtered: a 0.375 pixel square varies by 167% at 1× and 180% at 4×, a 0.5 pixel square by 100% and 108%, a 0.75 pixel square by 100% and 37%. A sphere 0.4 pixels across drawn with the [filtered emitter](../../raysynapse/render/emitter.hpp) kept its halo within 1.75% at 1× and 4×. Switching between the profiles of `Quality::alternateRaster` (1× and 4×) during a pan kept the halo within 0.61%.

**Cost.** In one indicative reading on the RTX 4090 at 1672×941 with 4× samples, grading with the pyramid added 0.06 ms GPU p95 over the plain resolve, including the switch to the output pass, against 0.21 ms for the local filter.

**Firefly suppression.** The Karis average of Jimenez 2014 on the first downsample is not applied: at full strength it made a moving point pulse by 13%.

**Tests.** `kit-check --bloom` and the [schema-3 probe](finish-oracle.md#schema-3-the-bloom-pyramid).

### Sharpening

`Finish::sharpen` runs in the output pass on the resolved scene, after exposure and before the pyramid, the tone curve and the HDR encoding. Temporal history never sees it. The filter and its bounds follow Robust Contrast-Adaptive Sharpening in AMD FidelityFX Super Resolution 1.

**Range.** Light c at the displayed gain becomes `sqrt(c / (1 + max(c)))`, which lies between 0 and 1 in steps close to even for the eye. The result is turned back the same way, so a lamp far above white passes through.

**Weight.** Each neighbour gets the same negative weight w and the sum is divided by `4w + 1`. For low and high over the pixel and its neighbours, w is the larger of `-low / (4 high)` and `(1 - high) / (4 low - 4)`, so no channel can leave 0 to 1. The mildest channel decides for all three, which keeps the hue. The weight stops at -0.1875 and scales with the strength. A pixel that stands out from the mean of its neighbours by their whole range is likely grain and gets half.

**Tests.** `raysynapse-output-tests` runs the shader's own functions on 200,000 random pixels. `kit-check --bloom` compares whole pictures with the formula.

## Outlines around objects

Guide: [Outlines around objects](../outlines.md).

**Sources.** [Settings and maths](../../raysynapse/device/outline.hpp) · [Shader](../../raysynapse/device/shaders/outline.slang) · [Passes on every API](../../raysynapse/device/passes/outline.hpp) · [Hardware check](../../examples/kit-check/marks.hpp) · [Grader](../../examples/kit-check/marks.mjs)

Three ways are common. A hull that is drawn larger costs no image but breaks at hard edges and changes its width with distance. An edge filter over depth finds every edge in the picture, not those of one object. A mask with a distance search draws a line of any width around chosen objects only, and Unreal Engine's [custom depth and stencil](https://dev.epicgames.com/documentation/en-us/unreal-engine/post-process-materials-in-unreal-engine) is used that way. This version is the third.

### The steps

1. **Draw the shapes.** The outlined draws go into a depth and stencil image of their own with the programs of a [shadow page](#sun-shadows). Those already follow skinning, vertex motion and cutouts. The stencil holds the number of the outline. The matrix has no temporal shift, so a line at rest does not shake, and it is cropped to the rectangle that the draws can cover.
2. **Find what is hidden.** Each pixel keeps the covered share and the number of the nearest sample. The resolved picture holds the distance of the visible surface beside its colour. The shape is hidden where that surface is nearer by more than the margin in all of 3 × 3 pixels. The scene keeps one distance for a pixel, and a sloped surface would hide parts of itself without the wider test.
3. **Spread along rows.** Each pixel finds the nearest covered pixel in its row.
4. **Spread along columns and draw.** The nearest of those in the column gives the distance to the shape, with a part of a pixel taken from its coverage. The colour goes over the finished picture and below the HUD, blended as the HUD is.

Two searches along lines read `4w` pixels where a search in a circle reads `πw²`. The result can differ from the exact distance only where a farther row has a nearer pixel, by less than the softness of the edge.

**Order.** The passes run after temporal reconstruction, exposure, bloom and the output pass. A line therefore keeps its colour and its width in pixels of the output at every render scale, and history never holds one.

**Memory.** The images fit the rectangle, not the screen. They grow in steps of a half, so a character that walks closer does not ask for new ones in each frame. All views share them.

## See under roofs

Guide: [See under roofs](../cutaways.md).

**Sources.** [Setting](../../raysynapse/device/cutaway.hpp) · [Maths](../../raysynapse/device/shaders/cutaway.slang) · [Camera program](../../raysynapse/device/shaders/transport.slang) · [Hardware check](../../examples/kit-check/marks.hpp) · [Grader](../../examples/kit-check/marks.mjs)

Games from above usually fade a whole roof, or cut a ball or a cone around the character. A fade needs a trigger and a time, and the switch shows. A ball around the character opens only what is close, so a high roof stays shut. This version cuts a cone from the eye to the place, so the hole has the same size in the picture whatever it opens.

**Shape.** For each pixel of a marked draw the program finds how far the surface lies in front of the place along the line of sight, and how far from that line, scaled to the distance of the place. The share that goes falls smoothly over the outer part of the radius. It also grows over one more `margin` behind the first, so a roof that slopes down to the character gets no hard line. No time enters, so the hole is as steady as the camera and the character are.

**Dots, not blending.** A blended roof would need sorting, another program and its own history. Here each pixel is cut or kept against an [interleaved gradient](https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare/) threshold. The threshold turns by the golden ratio in each temporal frame, so the history holds an even mix after a few frames. Surfaces that blend anyway lower their opacity by the same share.

**Every depth agrees.** The programs that write depth first cut the same dots. The colour program that follows is lenient by 1/512, so a difference in rounding never leaves a pixel whose depth is there and whose colour is not. While a hole is open, marked draws use the programs of cutouts, which already have this order.

**What stays whole.** Shadow pages, the sun map, probes, light points of other views and mirrored cameras never see the hole. The mark on a draw is constant, so a kept shadow page stays valid while the character walks.

## HDR screens

Guide: [HDR display output](../hdr-display.md). See also the [tests and sources](measurements.md#hdr-display-70).

### What the curve does

Without HDR nothing changes. With HDR the SDR curve s, with the [display finish](../finish.md) if any, is lifted toward the headroom W = peak / paper white: h = s · (1 + (W − 1) · s³), applied to the brightest channel so hue holds. W = 1 is the SDR curve. A metered mid-grey card moves by under 1% at a 1000-nit peak, highlights roll off to the peak and more headroom never makes a value darker. Contrast grading pivots in paper-white units and leaves values above paper white alone. The CPU tests in `raysynapse/device/output-tests.cpp` check these properties.

| Backend | Surface | Value written |
|---|---|---|
| D3D12 | `R16G16B16A16_FLOAT`, `DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709` | Linear scRGB: h · paperWhite / 80, as 1.0 is 80 nits |
| WebGPU | `rgba16float`, `toneMapping: {mode: "extended"}`, sRGB colour space | Extended sRGB-encoded h. 1.0 is the system's SDR white |

Chromium screenshots of an extended canvas show values up to 1 exactly; the check found code 125 for an expected 125.

### Moving between displays

On Windows, Direct3D 12 and Vulkan ask for the display that holds most of the window, or the nearest one when none does. DXGI then reports its mode, as in the [D3D12HDR sample](https://github.com/microsoft/DirectX-Graphics-Samples/tree/master/Samples/Desktop/D3D12HDR). The [shared rule](../../raysynapse/device/passes/output.hpp) turns that answer into HDR or SDR on every device. A failed query keeps the format in use and the next check asks again. The pipeline checks on `resize` and every 30 window frames while `Hdr::available` is set. Each direct draw and each `present` counts once, including a HUD-only loading screen. Drawing several targets with `renderTo` before that `present` does not advance the count. A check costs about 0.02 µs while the DXGI factory is current and the window is on the same monitor, which reuses the last answer. Otherwise it makes a new factory and lists every adapter and output, about 0.3 ms on the test machine (`IDXGIFactory::IsCurrent` turns false when displays or their HDR mode change).

## Camera settings

Guide: [Studio camera settings](../optics.md).

**Field of view precision.** The viewer evaluates the ratio and arctangent in double precision and rounds the result once. This keeps the recorded 31.26 mm lens matched across the tested Windows and browser players.

**History and the sun map.** A `Pipeline` also keeps history when only the sun map's footprint moves (`Effects::center` and `extent`, which follow a player or camera every frame).

**Stage takes and their sources.** The distinction between cuts and continuous motion follows [Sequencer camera cuts](https://dev.epicgames.com/documentation/en-us/unreal-engine/cinematic-camera-cut-track-in-unreal-engine). The [pbrt camera interface](https://www.pbr-book.org/4ed/Cameras_and_Film/Camera_Interface) separates pose at sample time from lens and shutter integration. This example samples one time per draw.

**Recording.** The [shared pass](../../raysynapse/device/passes/resolve.hpp) draws the resolve on all three devices. It lists what the program reads, picks the variant for the light, the samples, an open sky and finer detail, and draws into the display, into the linear picture of the output pass or, in the browser, into the history alone. Histories and detail stay with the camera, which counts their memory and lends them. Where a temporal scale or FSR 3.1 rebuilds the picture, the scene draws [thin features](../lighting-motion.md#keep-thin-detail-in-motion) after that, into the images that the resolve has read. A second program lays them over the picture where they are nearest. It tests the history of the same frame, or the result of FSR 3.1. A custom resolve and a field still draw with programs of their own.

**Jitter compensation inside.** The [resolve shader](../../raysynapse/device/shaders/resolve.slang) evaluates the current HDR colour at output pixel centres using a 16-tap separable Catmull–Rom filter clamped to the four enclosing samples. Depth stays unfiltered. Motion already compensates for jitter changes. The [comparison](../progress.md) keeps the uncorrected and bilinear controls. Background reading includes [Yang, Liu and Salvi](https://www.leiy.cc/publications/TAA/TemporalAA.pdf), [Playdead’s implementation](https://github.com/playdeadgames/temporal/blob/master/Assets/Shaders/TemporalReprojection.shader) and [FidelityFX reconstruction](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/super-resolution-temporal/).

**Verification.** Build and run [`examples/model-viewer/optics-tests.cpp`](../../examples/model-viewer/optics-tests.cpp) against `RaySynapse::render` (C++23 + GLM, CPU-only). Use the [capture guide](viewer-review.md) for device checks and consult the [test log](../progress.md) for open comparisons.

**When the renderer cuts history.** `raysynapse::render::Renderer` compares each step of the view with the step before it (`detail::jumped` in [renderer.hpp](../../raysynapse/render/renderer.hpp)). A step is the travel of the eye, the whole rotation with its roll, and the change of zoom. The view may rest, repeat its last step, or repeat it over the time that passed. What remains after the closest of these must stay within `CutPolicy`: `0.25` world units, a cosine of `0.94` and `0.02` of zoom. Anything else is a jump and resets history. The renderer also remembers the other pace of the last eight frames. So a camera change beside a fast car costs one reset, and a camera that moves with 60 Hz physics on a 144 Hz screen keeps its history. After a declared cut any pace is accepted once, because only the host knows it. A change of `nearClip`, `farClip`, aspect, size or sampling always resets. An equivalent `up` vector never does. The [camera tests](../../raysynapse/render/camera-tests.cpp) hold every case. The resolve still checks each pixel against its old depth, so kept history that does not fit is rejected there.

## Focus and motion blur

Guide: [Add depth of field and motion blur](../game-optics.md).

**Recording.** The [shared pass](../../raysynapse/device/passes/focus.hpp) lists the steps with their read and write slots and records them on all three devices. The camera lends it the resolved picture and its depth feedback. The picture returns as a colour attachment. Feedback stays readable. Each frame in flight has its own binding tables, so a new history never waits for the graphics card. Another size does, because it replaces the images of the view.

**The layers.** With `Quality::focusBlur` the passes of [focus.slang](../../raysynapse/device/shaders/focus.slang) run after the resolve and before bloom, on the finished linear picture. They work in half the pixels each way:

1. The picture with its signed radius, and three smaller copies. A texel takes the radius of the nearest surface around it, because antialiasing spreads a silhouette over a pixel. A texel that touches a sharp edge gives no colour.
2. The widest near and far radius of each 16 × 16 tile, and how far near surfaces reach into it.
3. A gather along rings of 8, 16, 24 and 32 samples, and 40 for the widest blurs. Every sample stands for the same area and gives its light over the area of its own disc. Nine pixels share nine turns of the pattern.
4. One draw over the picture. It averages each 3 × 3 block, which holds every turn once, so no noise is left to hide.

What is far takes only samples that lie as far or whose own disc reaches the pixel. What is near is drawn over it by the share of the lens that it covers. The pixels under it take the colour of what its surroundings show further back.

**A sharp outline before a blurred background.** Antialiasing shares a pixel at the outline between both surfaces, while its depth belongs to one of them. So the first pass compares the pixel with the colours on both sides of the edge and stores how much of it is the sharp surface, for the four pixels of a texel. The last draw leaves that part in the picture and swaps only the rest: the plain background beside the edge goes out and the blurred one comes in. This holds for a surface that blurs by less than half a pixel and fades out up to one. Beyond that its own blur makes the edge smooth.

**Where the compact blur runs.** Without the layers the [resolve shader](../../raysynapse/device/shaders/resolve.slang) writes the sharp linear history first. It then filters the displayed colour before local bloom is added and tone mapping runs, so blur never accumulates from frame to frame.

**How a pixel gathers.** Each pixel checks its own surface and 8 neighbours for a nearer blurred surface. If the radius and the half streak are both below half a pixel, the colour passes through unchanged. Otherwise 16 taps cover the lens and the shutter together. A nearer tap contributes when its own blur reaches the pixel. A farther tap contributes only as far as the surface at the pixel is blurred. Rejected taps return their weight to the centre. This limits background colour leaking onto a sharp foreground.

**From a lens to pixels.** `camera::State::blur` in [camera-rig.hpp](../../raysynapse/render/camera-rig.hpp) turns a lens into these fields. With the picture height `H` in pixels, the focal length `f`, the stop `N`, the sensor height `h` and the focus distance `D`, all in millimetres, the radius at an endless distance is `H f² / (2 N h (D − f))` pixels. The shutter is its opening time divided by the time of the frame, so a streak lasts as long at 30 frames a second as at 240.

**Jitter and samples.** Taps follow the stable pixel grid under temporal jitter. With four scene samples, each tap averages the colour and takes depth and motion from its nearest covered sample. An atmospheric sky adds at most one sky integration to a pixel that did not already need one.

## Cameras and projection

Guide: [Frame a scene with a camera](../cameras.md).

**Field order.** `Perspective{eye, forward, fovY, aspect, nearClip, farClip, up, orthoHeight}` keeps its earlier field order, so existing six and seven value initializers still select the perspective lens.

**Precision tested.** `project`, `ray` and the image share one view matrix in single precision. The test requires UV agreement within 1e-4 for an axis-aligned eye at the origin, at fields of view of 0.001 and 3.1 radians, parallel heights of 0.001 and 100,000 and a clip ratio of 10⁸.

**Verification.** Run `ctest --test-dir out/core -R "raysynapse-(camera|lights)-tests" -V`. The [camera tests](../../raysynapse/render/camera-tests.cpp) check projection, picking, culling, jitter, history and the parallel receiver calculation. The [light tests](../../raysynapse/render/lights-tests.cpp) check tile and depth boundaries, including oblique cameras and subpixel offsets.

**Parallel jitter.** The parallel lens shifts every depth by the same amount and reports it in `frame.view.jitter` like the perspective lens.

## Game cameras

Guide: [Game cameras](../game-cameras.md). Source: [camera-rig.hpp](../../raysynapse/render/camera-rig.hpp) and [camera-director.hpp](../../raysynapse/render/camera-director.hpp). GLM only.

**Following.** `Smooth` is a critically damped spring, solved exactly for the length of the frame while its goal moves in a straight line. Two half steps give the same place as one whole step, so an uneven frame rate does not show. It trails a steady goal by `2 / rate` seconds, with `rate = 6.63835 / settle`. Looking around turns the arm of the camera directly and never passes through the spring.

**Blending.** A blend does not mix two cameras. At its start the director takes the difference between the picture on screen and the new camera, with its speed, and lets that difference fade to nothing. The old camera may stop or disappear. An interrupted blend starts again from what is on screen, so there is no jump in place or speed. The fade is a fifth-degree curve with no speed and no acceleration at both ends. The leftover speed runs out within half a second. Both cameras are written as a pivot, an arm in the axes of the picture, yaw, pitch, roll and the logarithm of the zoom. With the same subject the arm swings around it, and the horizon stays level.

**Cuts.** Every shot has a number from one counter for the whole program. The renderer compares it with the last one and restarts all history together. The director also looks for leaps that nobody declared. It compares the travel of the live camera with the last two paces it had, so physics at a low rate is no leap. For a camera around a subject it takes the travel of the subject, because a fast look with the mouse swings the eye far and is no cut.

**Several in the picture.** A box around everybody gives a middle and a ball. From its radius and the angle of view follows how far back shows all of it. The way from the subject to the middle and the extra distance pass through one spring each. The value of such a spring is a weighted mean of its past goals. Every goal keeps the subject in the picture and the set of such goals is convex, so every value between them does too. When the ball does not fit, it shrinks towards the subject.

**Turning behind.** The yaw falls to the direction of travel with a speed that follows the sine of the angle between them. That has an exact solution, `tan(a / 2)` times an exponential, so the frame rate does not matter. A subject that walks towards the camera gives almost no turn.

**Walls.** Five rays go from the subject to the eye and to four points around it. The shortest free part decides. The camera comes closer in the same frame, waits, then eases back. Easing in would draw the inside of the wall.

**Shaking.** Blows add up to one strength that falls to zero in 0.9 seconds. Its square scales smooth noise in yaw, pitch and roll. The noise is a function of time and an axis number, so the same blow looks the same at every frame rate and in every run. It turns the view in `frame()` only.

## Film shots

Guide: [Film shots](../film-shots.md). Source: [camera-shots.hpp](../../raysynapse/render/camera-shots.hpp) and, for Blender, [shots.mjs](../../raysynapse/animation/shots.mjs).

**Between keys.** `sample` runs one cubic curve through the keys for the eye, the target, the roll, the logarithm of the focal length, one over the stop and the point in focus. The speed at a key is the mean of the two slopes beside it, weighted by their times, and at most twice the smaller one. So a camera never swings far past a key and two equal keys stand still. The picture is a function of the time alone, which makes seeking equal to playing. Between two keys that look opposite ways the target passes through the eye. The direction of the earlier key holds there.

**The film.** `Film` maps its clock to a shot and raises `State::jumps` when the shot changes. The director turns that into a new shot number. A frame that starts exactly on a cut belongs to the new shot.

**From Blender.** The importer follows each camera together with everything that carries it, and writes a key where the file has one and at least 24 a second. So a turn between two distant keys stays the turn of the file. The shots lie in the optional part `SHOT` of a `LEVEL001` file. An older reader skips it and a level without shots keeps its bytes. `Level::film` copies the keys, so a film goes on when the level is loaded again.

**The rail.** Its points become keys whose times are the square root of their distance. That keeps loops out of tight bends. The curve is cut into 32 pieces between two points and a table of lengths turns metres into places.

## Second views, HUD and vsync

Guide: [Draw several cameras and a HUD](../display.md).

**Why a monitor never shows itself.** A view into a target with a `material` uses the original scene materials, so a monitor seen by its own camera shows its original texture. This keeps a target from being sampled while it is drawn, which the [WebGPU usage rules](https://www.w3.org/TR/webgpu/#resource-usages) forbid within one pass. On Windows each view uses [resource barriers](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12) to switch its target between drawing and sampling.

**Clear hints in detail.** A matching hint lets Windows clear faster and avoids debug layer warning 820 for that clear. The first draw that sees an undrawn monitor clears that monitor to black, which may cause a one-time mismatch with a nonblack hint. To avoid that warning, draw monitors first with a matching `Lighting::clear`. The hint never changes a pixel. `Lighting::clear` still sets the colour. WebGPU and the HDR Pipeline validate the hint, then ignore it. Changing only the hint leaves the old targets unchanged, including their old hint. To apply a new one, call `setTargets({})` first, then draw every target again.

**Shapes in the HUD.** A turned, swept or rounded quad keeps its whole box in the record. The shader finds the distance from each pixel to the edge and works out how much of the pixel is covered, so no extra samples or triangles are needed. Such a quad is drawn one pixel larger on every side to leave room for that edge. Colours leave the shader multiplied by their alpha, and `add` lowers only the alpha that hides what is behind. One blend state therefore draws both kinds, and a glow can share a draw with the icons around it. Quads without a style skip all of this and are trimmed on the CPU as before.

**Loading screens on Windows.** The window is created with an opaque black clear hint: another colour clears more slowly and the debug layer reports warning 820, so draw a full-window HUD rectangle for a coloured screen. A loading screen restarts every target's history and needs the same photometric raster pipeline as render targets.

**Measured cost of spotlight shadow pages.** Reserving a pool selects a larger surface shader for every view, even with no light chosen. [Night Shift's measured cost](../progress.md#cast-spotlight-shadows-in-every-view) added 1.0 ms with hard edges and 2.5 ms with soft edges on an RTX 4090.

**Replacing a target set.** During replacement both sets may be alive. WebGPU can report a device error asynchronously. Leave headroom for the previous set and other GPU resources. A set has up to 16 targets. Their required images may take all of the free GPU memory, or 768 MiB where less is free or the driver does not report it. Histories and mirrors [share what is left](#images-of-a-view). On Direct3D 12 the pictures and the depth of a new set and of its mirrored cameras come without zeros. One command list clears all of them before any view draws, because a skipped view writes nothing and a scaled one only a part. The window does the same with a list of its own, unless `Quality::upscale` is set. Its mirrored camera, one that returns later and the images of the effects stay zeroed. The [image views of the materials](../../raysynapse/device/d3d12/material-table.hpp) are made once and copied into the table of each target. An edit that replaces an image, gives a material other maps or changes the number of materials drops them, and the next new set makes them again.

**Verification.** The [CPU checks](../../raysynapse/device/hud-tests.cpp) cover layout, styles, clipping, batching and validation. [`kit-check --hud`](../../examples/kit-check/README.md#hud-shapes) compares both backends with a drawing on the CPU. Compare a monitor in motion, a window resize and both backends on hardware before relying on a new setup.

**How views are submitted.** The forward Device records all views into one command list on Windows. A Pipeline, and the browser, submit each view separately. `renderTo` copies its packet, so one renderer can prepare every view. A target is therefore complete before the window's draw reads it.

**A target beside a window.** `renderTo` puts a bit into the batch of the frame. `present` or `draw` ends the batch and restarts the history of every target without one. The rest of a window frame is shared, and these rules keep a target from changing it:

- **Shadow pages.** The window and the targets each keep their own view of what casts and which pages they asked for. A page of the other side goes only when the pool is full. A view with `Effects::shadows` off asks for none. It does not look at the casters and keeps the pages of the others, and the next view with shadows finds what moved in between. On Direct3D 12 each target also keeps up to three page tables of about 0.3 MB.
- **Bounce light.** One store holds the probe field or the surface grid. The window leads while it uses it. A target beside it reads its probes. Without a window the last target that asked leads, as before.
- **Light lists.** Each view keeps the list it drew last. Two views that take turns with `setLights` do not cut each other's history.
- **Skinning.** The first view of a frame poses, and all others read that pose. A target that starts its history again does not erase the motion that the window reads. A window that starts again poses once more.
- **Outlines.** The views share one pair of images, as large as the largest view needs.
- **Smoke.** Volumes take the steps that the largest view of the frame needs.

**When the HUD is checked.** `setHud` refuses a target that is not declared. It accepts one without a picture, because the HUD often comes before `renderTo` in a frame, and stays for later ones. `draw` checks again before it records anything, so a refused frame costs nothing and can still be finished.

**Why a target has no transparent background.** The alpha of the HDR image holds coverage only until the resolve. History keeps depth there, and the tone-mapped picture keeps 1 or the metered light. Smooth edges would need one more history, one more output in every resolve program on both backends, and the background taken out before the tone curve and put back after it. Shipped engines pay this for the whole project. Unity's HDRP asks for [16-bit float colour in rendering and post-processing](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.1/manual/Alpha-Output.html), or the alpha jitters under temporal antialiasing. Unreal has [a project setting](https://dev.epicgames.com/documentation/en-us/unreal-engine/cinematic-render-passes-in-unreal-engine) that carries alpha through every post-process pass.

## Meshes and materials

Guide: [Give a mesh a material](../meshes.md). See also the [implementation notes](measurements.md#meshes-154).

**Building and copying geometry.** With indexed data, larger adjacent faces contribute more to shared normals. `recomputeFrames` gives missing or collapsed UVs a perpendicular tangent, which is why normal mapping needs real UVs. Scene node, material and texture indices remain valid in that scene after `finish()`. `scene.instanceRuns = true` preserves opaque submission order. Compare it against the default front-to-back path for your scene.

**What the mesh test measures.** Run `make core` and `ctest --test-dir out/core -R raysynapse-mesh-tests -V`. The [test](../../raysynapse/render/mesh-tests.cpp) places 4,096 quads in alternating trials. Shared geometry stores 280 bytes versus 1,146,880 bytes for independent copies. The timings cover CPU assembly through finish. Byte counts exclude capacity and node and draw records. Measure hardware frame cost separately.

**Picking in detail.** `camera.ray(u,v)` starts at the near plane and ends at the far plane. `raycast` returns the closest visible CPU triangle. Hits contain draw index, triangle within the draw, distance from the ray origin, world position, geometric normal facing the ray origin, barycentric weights and UV. Exact ties favour the first draw and triangle. Picking respects sidedness and parent visibility. It scans draw bounds, then the triangles in candidate draws.

**The library brush.** `materials::Surface::anisotropy` stays the stock brush. A material that only has the brush is not lobed and draws the same pixels with and without `Quality::lobes`. glTF `KHR_materials_anisotropy` is a lobe and uses the glTF roughness stretch.

**Why lobes are on only when a model uses them.** The model viewer turns lobes on at Cinematic and the starter at Medium and High, each only when a model in the scene uses them, because the Pipeline keeps a scene copy while `Quality::lobes` is on. When a saved model brings the first lobed material into a running starter game, the game starts its renderer again once, as it does for a saved shader, and the lobes draw from the next frame.

**How glass draws.** The Pipeline draws opaque surfaces and interleaves smoke behind the pane with more distant ordinary blends. It copies HDR colour into a mip chain and measures depth for materials that request it. Opaque background readers can cause a second copy before glass. The remaining smoke and blends draw back to front. A pane samples this shared background, so overlapping panes cannot refract each other. It refracts with one screen offset, as the [glTF sample viewer](https://github.com/KhronosGroup/glTF-Sample-Renderer) does, so the top of a thick sphere shows what is behind it, not what is beneath. The offset is at most an eighth of the shorter side of the view (`lobes::maxScreenOffset`). Where the lookup would leave the view or land on a surface nearer than the glass, the glass shows the scene directly behind it, unbent. Rougher glass reads a blurrier level.

**Why glass shadows are binary.** Clear glass casts none, glass with transmission 0.55 none, clear glass with metallic 0.55 a full shadow, and opaque and cloth surfaces a full shadow. A shadow of part strength was drawn by dropping that share of the caster in a pattern of shadow texels; on the page and cascade filters it showed as a hatch and a dot grid that moved with the camera, so it was removed. The picture in the guide compares the two. Without `Quality::lobes` glass casts a full shadow.

**Sheen terminator.** Sheen softens its light-side terminator as Estevez and Kulla do ([2017](https://blog.selfshadow.com/publications/s2017-shading-course/imageworks/s2017_pbs_imageworks_sheen.pdf), eq. 4), the one non-reciprocal step. glTF anisotropy and the brush keep the stock hard cut where the surface turns from the sun.

**The scene copy.** With `Quality::lobes` the Pipeline keeps a scene colour of `8 × width × height × 4/3` bytes, whether or not a surface is transmissive. On Direct3D 12 one copy serves every view and display target. It is sized to the largest view, never shrinks, and waits for the GPU to finish when a larger view first needs it to grow. On WebGPU each view and display target has its own copy, made again when that view is resized. At 1672 × 941 one copy is about 16 MiB. The copy runs only in frames that draw a transmissive surface. The copy and mips took about 0.03 ms on an RTX 4090 at 4× samples, measured on spheres. Sheen, specular and anisotropy cost no measurable time in the same test. These are indicative numbers from one machine.

**Combinations.** `Quality::lobes` throws, naming both settings, with ray tracing, the atmosphere, sample cutouts, directional refinement, joint filtering, differential motion, separate coverage, a second raster profile, compact or hard page filters, material maps and compute bends. Blended and alpha-cutout lobed materials, sun cascades and display targets work, and kit-check runs each of them. A material with a host surface shader draws that shader without its lobes, including a shader that moves vertices, in every pass and its shadow. See the [compatibility table](../game-api.md#which-features-work-together).

**Ambient occlusion.** With [ambient occlusion](../ambient-occlusion.md) (`Quality::ambientOcclusion`) the lobe programs scale ambient, environment, probe and bounce light as the stock programs do. One program serves both cases, so occlusion adds no variant and no download. Without occlusion its slot holds a small buffer that nothing reads. Hair uses its own colour in the multiple-bounce fit.

Lobed surfaces write their depth first with the stock depth programs, which read the same vertices and make the same alpha test. That lets [light points](#ambient-occlusion-on-visible-surfaces) hold their probe light and shade. Transmissive ones do not, because what stands behind them must show, so they take the shade of the surface just behind them, as blended ones do. Skin under `Quality::scatterBlur` draws in its later pass from the same points. Kit-check `--lobes` compares all of it with stock balls on both backends.

**Lobe map bindings.** With `Quality::lobes` Direct3D 12 keeps the six lobe maps and three clear coat maps separate, for 12 descriptors per material. WebGPU puts the scene copy at binding 18 in group 0. Group 1 holds the base maps and group 2 holds the lobes. WebGPU combines sheen roughness with sheen colour and specular strength with specular colour. The scalar goes into linear alpha at each mip. RGB keeps its original transfer function. That frees two places for the clear coat: one map with its strength in red and roughness in green, and its normal map. Map IDs and files stay unchanged.

**Map packing on WebGPU and Vulkan.** Both join lobe maps in pairs by one shared plan of what each material binds. One image that holds both maps of a pair binds as it is, compressed or not. Any other pair requires RGBA8 or sRGB8 maps with matching dimensions and mip counts. A missing channel gets white. Each distinct one costs one extra four-byte-per-texel upload with its mip chain, alongside the original maps. The renderer reuses it until either input is replaced. If a sheen or specular pair cannot be packed, the scene uses six independent lobe maps, preserving both footprints. No place is left for the coat maps there, so each coat draws evenly with its own factors. The same happens to one material when its two coat maps cannot share a texture. `Pipeline::coatMapsLimited()` reports both cases. Both shader layouts are prepared by `raysynapse_stage_lobes` on WebGPU. A scene edit can select either without recompilation. The lobed pass uses three bind groups. Both layouts take 16 sampled textures with shadow pages and 15 without, which is all that WebGPU guarantees. The pass also reads 4 storage buffers per stage with shadow pages and 3 without, one more of each with ambient occlusion (its field). Fog and GPU skinning add none: the fog's buffer is always in the layout, and skinning runs in a compute pass of its own. WebGPU guarantees 16 textures, 8 storage buffers and 4 bind groups. A device created below any of the three is refused naming `Quality::lobes` and the three limits. A missing map binds white, or for the direction a 1 × 1 half-float map that leaves the factors unchanged; the Pipeline adds both to the scene once. A scene edit that changes no lobe map keeps what the materials bind.

**Clear coat.** `Material::coat` is the strength of a dielectric layer with an index of 1.5 over the finished base. With `coatRoughness` at −1 it follows the base, as before. From 0 up the coat has its own GGX roughness and its own normal: the smooth surface, or `coatNormalMap` on top of it. The base below keeps its bumps and shows `0.96 × (1 − F)` of its light, with F the fitted Fresnel of the coat at the view, so a white coated ball in an even room stays below the room (0.996 on a GPU, 1.013 at most in double precision for a brushed or rough white metal). A rough metal under such a coat also gets back the light that its first bounce loses in the sun and the lamps, up to 70%, from a fit of the GGX albedo that is never more than 1.2% too bright. The environment always had that light. The coat is evaluated last, over sheen and transmission too. `render::lobes::brdf` mirrors it on the CPU.

**One reflection for each pixel.** A coated surface has two mirrors, the coat and the base. Screen and planar reflections trace one ray for each pixel. The ray follows the coat when its roughness is under three quarters of the base's, and is weighted with the coat's strength and reflectance. The base then takes its reflection from the environment. Otherwise the ray follows the base, and the coat shares its hit where it is about as glossy and both normals agree: fully within 2.5 degrees and not at all beyond 8. A smooth coat over a black, rough, bumpy base draws the same pixels as a polished black ball, with and without an environment.

**Coat and the single sun map.** The lookup moves along the normal to avoid acne. Over bumps that shift differs from pixel to pixel, and a smooth highlight on top would show the difference as hatching. A coat with its own roughness looks up at the real surface instead, and its sun fades out over a tenth of a cosine once that surface turns away. A coat weaker than a quarter fades the sun in proportion, so a faint coat leaves the base as it was. Shadow pages and cascades always used the real surface.

**Lobes in files.** glTF files carry these as `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` and `_anisotropy`. The [importers](import-report.md) read the factors and the transmission, sheen, specular and anisotropy maps. The engine scene compiler (`compileScene`) draws a map without a texture transform when it shares the UV set of the base colour, and refuses a transmission or direction map that shares an image with a colour map, naming the material and the map. The rig compiler (`compileRig`, which the starter uses) follows the same rule, so a skinned cloth character keeps its sheen colour and direction maps; it stores a map in sRGB for the sheen and specular colours and in linear for the others, a separate copy when one image serves both. The model viewer draws a map on the material's UV set and transform. Any other map and the thickness map are listed and not drawn: the factor draws across the material. A `Stage` and `render::append` move lobe maps with the model's textures, as they move the colour map. A scene pack or rig stores the lobes as the optional `LOBE` chunk of its `SCENE002` extension table ([layout](../../raysynapse/assets/README.md#material-lobes-the-lobe-chunk)). A reader without it skips the chunk and draws the base material; version 1 packs never carry lobes. `KHR_materials_clearcoat` goes into an optional `COAT` chunk ([layout](../../raysynapse/assets/README.md#clear-coat-the-coat-chunk)) with its three maps, so an older reader keeps the lobes and drops the coat.

**Glass in fog.** In [volumetric fog](../fog.md) and with `Lighting::fogDensity` the scene copy holds the fog in front of the opaque surfaces, and the glass surface adds the fog in front of itself, so the glass passes the copy minus that front fog: what is seen through clear glass matches the fogged scene without it. kit-check compares a fogged terrain through a clear pane (transmission 1, specular 0, roughness 0) with the frame without the pane: within 1 code on both backends, with volumetric fog at 1 and 4 samples, with the sun map, cascades and a point light's shadow pages, and with `fogDensity`. Adding the front fog twice missed by 27 codes with volumetric fog and by 28 with `fogDensity`. The distance fog is not added to the clear colour, so where clear glass is in front of the sky and the fog is brighter than the sky in a channel, that channel is darker through the glass.

**Glass on a GPU-skinned character.** With GPU skinning (a Stage with `Skin::gpu` and `Quality::skinning = stage.skinning()`) a posed character's own materials can be glass, cloth or brushed metal, and lobed models beside it draw as elsewhere. The skinning shader writes the posed vertices that every program reads, and the lobe factors travel with each draw's instance, so the colour, light and shadow programs see both. kit-check poses the starter robot on the GPU, gives its body transmission 1 and its trim sheen, and compares them with a static copy posed on the CPU at three poses: they match to the byte on both backends. The glass body casts no shadow and the sheen trim a full one, following the pose on the sun map, pages and cascades. The character beside a clear pane, a sheen sphere and an anisotropic sphere is unchanged by turning lobes on, at 1 and 4 samples with the sun map and cascades. [Hills](../../examples/hills/README.md) shows a glass pane beside its GPU-posed robot with `HILLS=glass`.

**Lobes on terrain.** On [textured terrain](../terrain.md#layers) lobed meshes and glass draw in the same pass as the layers. Lobes on a terrain layer are refused naming the layer and `Material::lobes`. On WebGPU each program binds its own group 2 before drawing. The copy stays in group 0. On D3D12 the Pipeline restores the copy in the `MAPS` table after a layered run. kit-check draws spheres with sheen and anisotropy on a layered terrain and glass in front of it, terrain first and lobed first, at 1 and 4 samples, with the sun map and with cascades.

**Exposure and bloom.** The scene stores colour at the view's pre-exposure (see [exposure](../exposure.md)), and the scene copy holds the same values, so glass adds what is behind it without exposing it again. Glass shows the scene behind it at the same brightness as the uncovered scene at every exposure, with automatic exposure and with HDR output; kit-check checks gains of 0.5, 1 and 2 against the CPU, and glass that skipped the gain misses by 25 to 32 codes. The [bloom pyramid](../finish.md#bloom-pyramid) reads the resolved image after the transmissive and blended surfaces. Glass and sheen add no light that is not in the scene or the sun: transmission passes at most the copied scene, and sheen peaks below the stock specular highlight. The pyramid has no firefly filter, so a bright refracted highlight spreads as the same highlight would without glass.

### Depth before colour in the browser

A tile-based GPU, such as the one in an Apple computer, can find the front surface of each pixel first and shade only that one. A `discard` anywhere in the pixel program turns this off, even in a branch that is never taken, and every hidden surface is shaded. The camera program has several.

A desktop GPU has the same trouble in a milder form: with a `discard` it tests depth only after the program. HLSL has an attribute against that, WGSL has none.

On Apple and NVIDIA GPUs the WebGPU Pipeline therefore draws opaque surfaces twice. The first draw writes their depth alone. The second shades with the usual program, tests against that depth and writes none. A surface with an alpha cutoff runs the same alpha test in the first draw, so overlapping leaves shade only the front one. With 4× samples, or with `Quality::sampleCutouts`, cut-outs draw once, because their edges then depend on coverage. Lobes and thin features draw once and are hidden by the depth in front of them. So does [your own surface shader](../shaders.md) if it or a file it includes says `discard`, and any material of yours with an alpha cutoff. Your other surfaces draw their depth through your own vertex function. The renderer marks the position of that function as `@invariant`, so both draws reach the same depth. The build leaves a small file, `material-<name>-solid.txt`, beside the programs of a shader that never discards. `FrameStats` does not count the first draw. The second pass over the triangles is not free. An Apple GPU always gains. On an NVIDIA GPU the Pipeline counts the triangles of the visible opaque draws each frame and draws once from two triangles a pixel on. Other GPUs draw once. They are not measured. With screen reflections the depth is there already, see [which draws the capture takes](#which-draws-the-capture-takes), so every GPU shades after it.

**Why not a program without `discard`.** It is faster still, but it changes the picture. The shadow lookup takes the direction of a triangle from the difference between neighbouring pixels. Without a `discard` those differences change at triangle edges when the scene has one sample, and kit-check's `--receiver` counts more dark specks: 126 instead of 5 with soft cascades. A WebGPU pipeline constant does not remove a `discard` either.

**Only what the frame uses.** Code behind a branch that is never taken still takes registers from every pixel. Two pipeline constants of the camera program, 13 for the shade behind characters and 14 for ten more parts, therefore leave out what a frame does not use:

- reflections
- shadows of lamps
- the short loop for spots without shadows
- the bounce map
- the general lookup of sun shadow pages, see below
- the general walk through the lamps, see below
- clear coat and brushed grain
- fog, ambient occlusion and the [reflection box of a room](../local-probes.md), together
- what the resolve reads to [rebuild fine detail](../lighting-motion.md), and the tint of a view with widened thin features
- the rare ones together: inspection views, the light meter, a parallel camera, filtered normals, widened thin features, the built-in point light, and a sun without shadow pages

`detail::cameraParts` picks them from the frame's constants. Coat and grain follow the materials: once a surface of the scene has had one, its view keeps that part, so an object that comes and goes does not ask for another version. The effects share one part because each version takes the browser a second or two to compile. The whole program is ready from the start. The browser compiles another version in the background when a frame first asks for it, and the whole program draws until then, so a first character or a first reflection causes no wait. The one-sided and the two-sided program of a version are made apart, each when a frame first draws such a surface. `compiling()` does not count these. A version can round the last bit of a colour differently.

**What the whole program holds.** Surfaces that blend, and cut-outs with several samples, have no shorter versions and always draw with the whole program. In a pipeline with an [open sky](../open-sky.md) or with [weather](../rain-and-snow.md) it also holds the air, the shade of the clouds and the wet ground: `detail::wholeAir` adds them to the constant. Without either, text and constant are those of a game that knows no sky. An earlier build left these parts out. In a test scene a white pane 5 km away then had 18 percent less blue than a solid one beside it, and a pane on the ground in the rain was more than twice as bright, because it stayed dry. Direct3D 12 stages its own set of programs for a sky and was right.

**No room for another texture.** A browser counts every texture that the layouts of a pipeline name, and gives a stage 16. With shadow pages the scene binds 7, a material 3 and its lobes ([coat, sheen, glass](../drawing.md)) 6. So a camera program is full. What the sky and the weather tell it comes through the buffer of the fog and through maps that were there already. [A test](../../tools/sky-bindings.test.mjs) counts the layouts.

**What compiles first.** A camera program of your own shader takes the browser about two seconds to compile, and each shader has an opaque and a blended one, both one-sided and two-sided. The Pipeline looks at the draws of the scene when it is made. The programs they use start at once, and `compiling()` counts them. The others wait in a queue and start one at a time when nothing counted is on its way. A draw of one triangle with its corners in one point shows nothing and does not count: a stage holds such draws for later models. If no draw shows anything, every program counts. The two-sided twin of a program waits for the one-sided one, because the browser then finds the shared part in its cache. The depth-first pair of your own surface starts when a frame first draws it. The surface draws once until both are ready, with the same picture. With `Quality::fixedMaterials` nothing waits in the queue: a program that no draw uses is not compiled at all. If a frame needs a program from the queue, it is made on the spot and the page stands still.

**A lookup for fitted sun cascades.** `pageVisibility` serves spots, point lights and the sun, and finds out for every pixel which one it has and whether a finer page exists. [Sun cascades fitted to the view](../sun-shadows.md) are one page each and their light is parallel, so `fittedSun` leaves all of that out and gives the same result. `detail::wholeSun` reads the page table and picks it. Nested cascades, and cascades that `directionalDivisions` refines, keep the general lookup. Direct3D 12 always uses the general one.

**A short walk through the lamps.** A pixel takes its [local lights](../many-lights.md) from the screen tile and the depth slice it is in. Most frames need no more. The code around that serves lists without tiles, tiles over `maxPerTile`, the second grid of `farBounds`, a mirrored eye, and a receiver that `reconstructSpots` moves into another slice. `render::lights::detail::general` reads the finished list and `detail::cameraParts` the frame. If neither asks for any of it, the program leaves it out and the picture stays the same. Direct3D 12 always has all of it.

**Late reads.** The camera program reads a draw's two matrices where it compares them, near its end. Copied at the start, they held 32 registers through all the lighting.

**Shadow pages.** A stock caster without an alpha cutoff has no pixel stage.

Direct3D 12 has [its own way](#depth-before-colour-on-direct3d-12). Measurements: [solid surfaces](../progress.md#shade-only-the-front-surface-in-the-browser), [cut-outs](../progress.md#shade-only-the-front-leaf-in-the-browser) and the parts a frame uses, [the first](../progress.md#leave-out-of-the-camera-program-what-a-frame-does-not-use) and [three more](../progress.md#leave-more-out-of-the-browsers-camera-program).

### Frames that overlap in the browser

A GPU can start the next frame while the last passes of this one still run, because their work is of different kinds. In WebGPU the queued writes to buffers happen before the passes of the submission that follows. A write to a buffer that the frame before still reads has to wait, and the whole new frame waits with it. One small write to the constants of the last pass is enough to keep two frames apart.

The browser player therefore never writes what the last passes of a frame read:

- The temporal resolve has its own copy of the frame's constants, one for each of the two histories.
- The output pass writes its constants only when they change, and then to the one of two sets that the last frame did not read.
- The HUD has two sets of rectangles that take turns.

A host that adds a pass at the end of a frame should give it two sets of buffers too. Direct3D 12 writes to upload memory of its own for each frame in flight, so it does not have this wait.

### Loops a browser can see the end of

A web page must not be able to hang the GPU. Chromium therefore adds a 64-bit countdown to every shader loop that it cannot prove will end, and tests it in every round. Slang writes a counted loop as `loop { if(i < n) { } else { break; } .. i = i + 1; }`, which Chromium cannot prove. A `for` with its own counter and a fixed limit needs no countdown.

[plain-loops.mjs](../../raysynapse/device/plain-loops.mjs) runs after Slang in every web build and writes counted loops as `for`, a game's own surface shaders included. It changes a loop only when the result must be the same: the counter goes up by a fixed step at the end of every round, nothing else writes it or takes its address, every `continue` takes the same step first and nobody reads its last value. Every other loop stays as Slang wrote it. The step also drops indents and empty lines, a fifth of the text of the shaders. [Its test](../../tools/plain-loops.test.mjs) runs programs before and after and compares what they compute.

A loop up to a value from a buffer keeps its countdown as a `for` too, and so does a loop over the bits of a word. Fixed limits for those gained nothing in the camera program.

A `for` with a `continue` can still be slow. The temporal resolve looks at nine neighbours of every pixel, and one `continue` in that loop cost over a quarter of the pass on an Apple GPU. In the browser that loop is written without one. Direct3D 12 keeps the `continue`, because [an RTX 4090 is slower without it](../progress.md#keep-the-resolves-old-loop-on-direct3d-12). [Measurements](../progress.md#rebuild-fine-detail-with-less-work-in-the-browser).

The form of a loop changes how a GPU compiler rounds the numbers around it, and WGSL has no `precise`. Where a tiny difference decides something, as in the depth test of the plain sun map, the browser's program compares whole numbers. [Measurements](../progress.md#write-loops-a-browser-can-see-the-end-of).

### Neighbours that four pixels share in the browser

At full size the temporal resolve bounds the history of a pixel by the nine pixels around it. A GPU shades pixels in squares of four, and those four look at 16 different pixels, not 36. In the browser each reads the four on its own side and takes the other five from the pixels next to it in the square, through fine derivatives: the value next door is its own value plus or minus the difference. A pixel then needs four reads in place of nine.

The [resolve shader](../../raysynapse/device/shaders/resolve.slang) does this in `neighbours`. The reads happen before the test of the history, because a derivative needs all four pixels to take the same path. Adding and subtracting rounds the last digit, so a picture can differ by one step of 255 in a few pixels. A resolve that [rebuilds fine detail](../lighting-motion.md) reads neighbours that depend on the pixel and does not share them. Direct3D 12 keeps the nine reads. [Measurements](../progress.md#share-the-neighbours-of-the-plain-resolve-in-the-browser).

### Depth before colour on Direct3D 12

This covers the stock camera program with shadow pages and [your own surface shaders](../shaders.md). Lobes, thin features and a shader that uses `discard` draw as before.

**Early depth.** HLSL has `[earlydepthstencil]`, which runs the depth test and the depth write before the pixel program even though it can `discard`. WGSL has no such attribute. The `discard` stays in the program, so the differences between neighbouring pixels stay the same and so does the picture.

**Cut-outs.** With early depth a pixel writes its depth before the alpha test. A cut-out therefore draws its depth first, with a short program that holds only the alpha test. It reads the vertex colour as the camera program does, which with 4× samples is inside the covered part of the pixel. Then it shades against that depth and writes none. The order of the colour draws does not change.

**Your own shaders.** The build reads the shader and every file it includes. Without a `discard` in them the shader gets early depth and a short depth program that runs `materialSurface` and the alpha test. A shader that does cut with `discard`, or that includes a file the build cannot find, keeps the late test. The colour draw then takes only pixels at the depth that was written and does not test alpha again. Two programs round differently, so a shader that cuts along noise would otherwise cut other pixels the second time and leave them empty.

**Mirrored views.** The view for a [reflection plane](../reflections.md) cuts what stands behind the plane with the same `discard`. Its depth therefore goes first for every draw, cut at the plane by the same short program.

**Solid surfaces** draw once, or depth first where that pays. Each frame the Pipeline counts the triangles of the visible opaque draws. Below three triangles for four pixels it draws their depth alone first. More pixels favour the extra draw and more triangles count against it. On an RTX 4090 the two were even at about one triangle a pixel. Both ways give the same picture, so the choice may change from frame to frame. With screen reflections the [capture](#which-draws-the-capture-takes) has left the depth, and the colour draw starts from it.

**The bare program.** Code behind a branch that is never taken still takes registers from every pixel. Direct3D 12 has no pipeline constants, so each of these camera programs has a second version with the prefix `bare-`. It has no body shade and no shadow lookup for lamps or the built-in point light. A frame uses it when no lamp and no point light has shadow pages and no body shades. Both versions are ready at the start. A player staged without the `bare-` file keeps the full program.

**The same picture.** District draws the same frames to the last bit with and without wet streets, fog, bounce light and body shade, and within 2 of 255 with light probes. A test that skipped the shadow filter on surfaces facing away from the sun was left out for this reason: the compiler rounded the rest of the program differently, and temporal reconstruction turned that into visible steps on a few hundred values.

[Measurements](../progress.md#shade-only-what-shows-on-direct3d-12).

## Skin, wax and marble

Guide: [Skin, wax and marble](../skin.md). Results: [Spread light under skin](../progress.md#spread-light-under-skin).

**The glow around a point of light.** Light that enters at a point leaves at distance `r` with the density `(exp(-r/d) + exp(-r/3d)) / (8 pi d r)` after [Christensen and Burley](https://graphics.pixar.com/library/ApproxBSSRDF/paper.pdf). `d` is `scatterDistance`, one for each colour. Half of the light leaves within about 1.6 `d` and 5% beyond 8 `d`. Measured mean free paths of skin are about three and a half times `d`.

**Two ways to draw it.** `Pipeline::scatterMode()` reports which one the last view used.

- **The blur** (`Quality::scatterBlur`). Scattering surfaces draw in a pass of their own after the other opaque ones. The pass writes the finished picture and, beside it, the diffuse light without the colour of the surface, that colour, and motion with depth. The light then goes through two one-dimensional passes of 13 taps. A last step adds the difference between the blurred and the plain light, times the colour. So the picture is whole without the blur, and an evenly lit surface does not change.
- **The softer edge.** The camera program replaces the cosine of the light with one that ends later, for each colour by as much as the surface bends within its scatter distance. The shadow lookup moves outward to where such a point of a round surface sees the light again. No image and no pass. A flat surface has no such edge, and the edge of a shadow that falls on it stays sharp.

**Taps that do not flicker.** Each tap stands for a stretch of the glow. It reads that stretch from a copy of the light that is about as coarse, so few taps leave no bands and no noise. A copy is half the size of the one before, to the texel, so the images are padded to a multiple of the smallest copy. A cell that would mix two surfaces further apart than six times the widest distance stays empty. No light crosses such a gap.

**Distance through depth.** A tap on a surface nearer or farther than the centre counts as far away as it really is. Its missing weight goes to the other taps, so the light adds up to one.

**Light through thin parts.** A share `0.25 exp(-t/d) + 0.75 exp(-t/3d)` of the light crosses `t` metres. The front keeps the rest. An ear is round, so light also arrives where the visible side stands edge on to the lamp: its cosine fades out over half a unit on both sides. This light has a shadow of its own. The lookup starts three thicknesses towards the lamp, clear of the folds of an ear, and always past the far side. It ignores the thickness map, so a map that is thinner than the mesh cannot shade itself.

**A baked thickness.** `render::thicknessMap` sends twelve rays below each texel, straight down and in two rings, to where they leave the body. It keeps the harmonic mean of their depths, because light leaves by the short ways. It measures all parts of a model where they stand and writes each in the units of its own mesh, which the shader scales again. The result spreads eight texels over the borders of the charts. `Stage::bakeThickness` runs it for one material on the resting pose.

**Recording.** The camera draws the surfaces by itself, with the programs of the scene. The [shared pass](../../raysynapse/device/passes/scatter.hpp) owns the images for the light and the colour, lists the steps after them and records them on all three devices. The camera lends it the motion to read and the picture to draw over. A step leaves out what does not scatter, so zeros fill each image first, also beyond the view. Images appear with the first surface of a view that needs them. Another size waits for the graphics card.

**Where the values go.** A material scatters or transmits. The share, the three distances and the thickness use the values and the map place of glass, so skin needs no new binding. Up to 16 different sets of distances have a kernel. A further material takes the nearest one.

**CPU copies.** `render::lobes::brdf`, `scatterThrough`, `scatterKept`, `scatterCosine` and `scatterKernel` mirror the shaders. `kit-check --scatter` compares both backends with them.

## Eyes

Guide: [Eyes](../eyes.md). Results: [An iris behind a cornea](../progress.md#an-iris-behind-a-cornea).

**One surface, two layers.** The mesh is the outer surface of the eye. Where its texture coordinates lie in the iris, the camera program follows the view ray through the cornea to a flat disc below it and reads the texture there. The highlight stays on the mesh.

**Finding the axis.** The bend needs to know which way the eye looks. Skinning keeps the normal and the tangent of a pixel and nothing of the resting mesh. But the texture coordinates say how far the pixel is from the middle of the iris, and `corneaShape` says how much the cornea leans there. Taking that lean away from the normal leaves the axis. So a posed, turned or mirrored eye needs no data of its own. The side of the texture's `v` comes from the triangle on the screen, because files disagree about the sign of a tangent.

**The shape.** At `r` radii from the middle the cornea lies `x r^2 + y r^4 + z r^6` below its top. `render::corneaShape` fits the positions of the mesh with a plane and these three terms by least squares. It joins triangles first, so a pair of eyes over one texture gives the shape of one.

**Light on the way in.** A cornea is a lens. Light from the side leaves a bright crescent on the far side of the iris. For each light the program looks for the point where a ray to this place of the iris came in: a first guess for a flat cornea, then two steps of Newton's method. How much closer together neighbouring rays have come says how bright the place is. A ray that would have come in outside the iris meets the white, so a dark crescent lies on the near side. The [Animal Logic paper on eye refraction](https://animallogic.com/wp-content/uploads/2024/08/Eye_Refraction_Siggraph_Submission_.pdf) studies the same problem for film. [Unreal's eye shading model](https://dev.epicgames.com/documentation/en-us/unreal-engine/shading-models-in-unreal-engine) and the [cornea nodes of Unity](https://docs.unity3d.com/Packages/com.unity.shadergraph@14.0/manual/Cornea-Refraction-Node.html) bend the view, and light the iris with a formula or a table.

**Two shadows.** The light on the iris takes its shadow at the point where it came in, so the bulge does not shade the iris behind it. The highlight on the cornea takes its shadow at the pixel. The second lookup is the one that skin uses for light from behind.

**Even light.** The sky and bounced light use one factor. It was fitted to rays traced out of the iris through five corneas from flat to steep.

**Colour.** The base colour is what the eye looks like from the front in light from the front. So the same texture works with and without the cornea.

**Where the values go.** An eye uses the places of the sheen, the tint of the reflection and the thickness in the lobe values, which is why a material cannot have both. It needs no new binding and no other program.

**CPU copies.** `render::lobes::irisSeen`, `irisLight` and `irisEven` mirror the shaders. `kit-check --eyes` compares both backends with them.

## Hair

Guide: [Hair and fur](../hair.md). Results: [Hair that lets light through](../progress.md#hair-that-lets-light-through).

**One strand.** A strand is a cylinder of tinted glass with tilted scales. Light leaves it in three ways: reflected at the outside, straight through, and back after a turn inside. The first makes the white highlight and the third the coloured one. The formulas follow [Chiang and others](https://benedikt-bitterli.me/pchfm/pchfm.pdf). Their integrals across the strand are replaced by closed forms, fitted to the full model.

**Many strands.** Light hair gets most of its colour from light that bounces from strand to strand. Three terms stand for it: light that bounces near the surface in a narrow and a wide highlight, light that travels through the hair, and an even glow. They are fitted to blocks and tresses of strands, traced with a separate simulator and with Cycles. The base colour is the colour such hair shows in daylight. The colour of one strand follows from it.

**How much hair lies in front.** Straight light falls by the same factor over every `hair` metres. The distance between a pixel and the first thing in the shadow map on the way to the light says how many times that happens. Sixteen texels give a smooth distance, and a texel beside the pixel counts from the plane of its own triangle, so a card does not shade itself. This works with the sun map, shadow pages and cascades. A light without a map guesses the distance from the way the surface faces. [Frostbite](https://www.advances.realtimerendering.com/s2019/hair_presentation_final.pdf) and [Unreal](https://blog.selfshadow.com/publications/s2016-shading-course/karis/s2016_pbs_epic_hair.pdf) describe the problem and other answers to it.

**Strands below the surface.** What shows at a pixel lies a little under the surface. Where hair bends round a head, those strands point another way. The shader reads the bend from the normals of the triangle and turns the strand by it. The occlusion map adds depth in the same units, because a map baked from the cards says how much hair covers a strand.

**Round an outline.** Where a head turns away, the way through the hair is short and even black hair lets light past. On a flat bed of hair it does not, however flat the view. The shader measures how fast the surface turns in the direction of the view, over the same `hair` metres, and lets that decide how much of the light behind comes through. This holds for the sun and for even light. The numbers come from bodies between 4 and 90 units of hair in radius, and from a flat bed, traced strand by strand.

**Which side of a card shows.** Hair cards often have normals bent to follow the head, and many are wound against them. The plane of the triangle says which side the viewer sees and the normal says which side is out, so the winding does not matter. Past the outline of a head one sees the inner side of the cards behind it. Light still reaches them from outside, so the sky, probes and bounced light are taken from the outward side on both sides of a card. A lamp without shadow pages guesses its depth from that side too.

**Where the values go.** Hair uses the places of the sheen, the tint of the reflection and the thickness in the lobe values, as an eye does. It needs no new binding and no other program. Without lobes the same material draws the stock brush across the strands.

**CPU copies.** `render::lobes::hairLight` and `hairEven` in `raysynapse/render/hair.hpp` mirror the shaders. `kit-check --hair` compares both backends with them.

## Your own shaders

Guide: [Write your own surface shader](../shaders.md).

**Trace a camera program.** Start at [transport.slang](../../raysynapse/device/shaders/transport.slang). Its entry points share the material defines and the resource layout for the selected camera. To change one material, use the hooks in the guide. To work on the renderer, follow the feature from the entry point.

| What you see | Where to look |
| --- | --- |
| A silhouette differs between the light and camera | [Light pass](../../raysynapse/device/shaders/transport-light.slang), [geometry](../../raysynapse/device/shaders/transport-geometry.slang) and [surface coverage](../../raysynapse/device/shaders/transport-surface.slang) |
| An object loses its shadow or indirect light | [Visibility and contact](../../raysynapse/device/shaders/transport-visibility.slang), [probe and light point selection](../../raysynapse/device/shaders/transport-lighting.slang), [occlusion history](../../raysynapse/device/shaders/transport-occlusion.slang) and [experimental panel integration](../../raysynapse/device/shaders/transport-panel.slang) |
| A reflection or a transparent edge leaves a trail | [Atmosphere and transmission](../../raysynapse/device/shaders/transport-air.slang) and [motion, coverage and reflection outputs](../../raysynapse/device/shaders/transport-output.slang) |

[compile.cmake](../../raysynapse/device/compile.cmake) names the camera families and their Slang defines. [Staging](../../raysynapse/device/stage.cmake) replays eligible recipes for the selected features. The SDK records the actual relative filenames, including any D3D12 companion for frames with only sun shadows. When `RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE` adds a D3D12 `points-` front shader, the installed package now stages it with the corresponding camera just as a source build does. If a selected installed program is missing, reinstall the matching device package with its data directory and reconfigure the player.

For a contributor check, put CMake, Ninja and Slang on the path and run the following from the source checkout. Set `SLANGC` to an absolute path to select a local compiler. DXIL also needs DXC on Windows.

```sh
node --test tools/transport-bindings.test.mjs
```

The test checks emitted camera bindings, rejects a program without the required field and exercises a failed panel edit and recovery with native Vulkan shader compilation. Inspect the skipped count for missing tools. These checks do not run a player or measure rendering time.

**In TypeScript.** The build of the npm package stages a small shader with `raysynapse_stage_material` for every mix of what one can do, and writes down how each program is compiled. The package carries that list and the shader sources of the engine. `npx raysynapse shaders` reads from the text of a shader what it does, compiles its programs side by side and packs them. They share their lines and short names with the base programs that every page has loaded, so a shader costs little. A fingerprint of the package lies in the file, and a page refuses a file of another version. Finished programs stay in `node_modules/.cache/raysynapse`.

**Units and scale.** The Pipeline grows the world bounds by the declared reach times the draw's largest stretch, so a non-uniform scale such as (0.5, 2, 1) is covered by its long axis.

**Why seams stay closed.** A hard edge, a UV seam or the join between two parts stores the same position twice, with a different normal or UV. Vertices that share a position must move the same way, so the offset is derived from `position`, `time` and `parameters` only. The starter's wobble pushes away from the model's vertical axis for this reason. Moving the normal and tangent with the shape needs the derivative of the offset. The [wobble](../../examples/starter/template/shaders/wobble.slang) shows the Jacobian and its cofactor, which turns the normal.

**Every pass sees the same shape.** The camera pass (`material-<name>-scene-vs`), the sun map (`-light-vs`) and the shadow pages (`-page-vs`) run the function, so the sun and local shadows follow the moved surface. The same programs serve 1 and 4 samples, display targets and the layer view. The forward `Device` draws the rest shape.

**Motion vectors.** The vertex program evaluates displacement twice using the current and previous position, time, parameters and mesh origin. Pipeline remembers each draw's parameters per view. With [temporal reconstruction](../lighting-motion.md), switching a vertex function, editing a draw or changing its history stamp rejects that draw's previous sample. Both evaluations use the current `normal`, `tangent`, `uv` and `color`. For accurate motion, derive displacement from position, time, parameters and origin.

**Bounds in detail.** Culling, the sun map's caster list and the choice of shadow pages use the world bounds grown by `Material::displacement` times the draw's largest stretch. It must be from 0 to 10000 mesh units. `MeshBuilder::material` and `prepare` reject anything else, or a reach that is not finite in world space, and name the material. Moving a vertex further than declared is a host error. To see the declared reach, draw the padded bounds with [debug lines](../draw-tools.md): `lines.box(draw.minimum - reach, draw.maximum + reach, node.world, colour, 2)`. The camera culls a draw that moves further when its rest bounds leave the view. The sun map loses its shadow when the rest bounds leave the sun box. A shadow page draws the surface only if the rest bounds reach the page, so the shadow vanishes under a page that does not hold them, and can remain from a coarse page that does. Which one you get changes as the camera moves.

**Order.** CPU skinning, morphs and GPU skinning come first. The function then moves the posed vertex.

**Keeping the lobes.** A material with its own shader has its four parameters where a stock one has its lobes. With `LOBES` those travel behind the lights and the body shade, seven words for each material, and the draw says where. The build makes camera programs with both and the Pipeline finds them by their file, so a shader without the word costs nothing. The program reads the surface, lets `materialSurface` change it, then stretches the roughness for brushed metal and lights it like a stock lobed one. What glass lets through joins `lit` before `materialColor`. Its copy has the fog before the scene in it, so the share in front of the glass comes out first and the usual fog goes on at the end. The sun map and the shadow pages use the shader's plain programs. The Pipeline leaves clear glass out of them. Glass whose shader also looks behind itself draws with the other glass.

**Looking behind.** [behind.slang](../../raysynapse/device/shaders/behind.slang) holds both calls. `raysynapse_stage_material` looks for them in the shader and the files it includes, builds the camera programs of such a shader with `BEHIND` and leaves a mark beside them. Any other shader keeps its programs byte for byte. A view that shows such a surface draws in this order: every other solid surface, the sky, the fires behind the nearest such surface, the copy of the colour that glass uses too, the distances, the solid surfaces that look behind themselves, a second copy where glass or a blended surface follows them, glass, then blended surfaces.

**Distances.** A pass reads the depth image while nothing writes it and stores metres along the view in two halves that add up, because one half is off by 3 cm at 50 metres. Four samples of one surface are averaged. Where they show two, the farther one counts. The colour copy holds a rougher distance in its alpha. A shader tests four of its texels to see that an offset does not pick up what stands in front. In front means nearer than the surface and on the side that it faces, because the ground under water can be nearer than the water beyond it.

**A bent ray.** `behindAlong` follows its ray in eight steps over the picture and halves the last one six times. Where the ray meets the scene the colour of that pixel answers. Where it passes behind an edge no pixel does. An offset by the depth at the pixel itself, the usual short cut, showed things under water twice.

**Behind a cover.** The hole is then filled from its rim. One over the distance is even over a plane in the picture, and so is how far a straight ray has sunk below that plane, so one step finds where they meet. The first step uses the plane beside the edge. At the pixel where that ends the shader goes left and right along the way that is level in the world, 3, 8, 18, 38, 78, 158 and 318 pixels at 1080 lines, until the ground shows, and halves back to its edge. Below the surface the ground is what does not stand out against the ray by half of what the cover does. What stands in front of the surface may go on under it, so there the ground must also not lie twice as deep one step further. The planes from the edge, the left and the right count by one over the third power of their distance in pixels, in depth and in colour, so the fill meets its open neighbours without a step. A second round starts at the better end. It looks to the sides again only if that end moved by more than an eighth of the pixels to the nearer side. If what shows beside the edge is steeper than 2 in 5 against the surface it is no ground but stands on it, as a second stone behind the first. The ground beside that takes its place, and the ray ends early if it reaches that thing first. Past the picture the last place inside it counts and the plane goes on from there. At most 206 distances and five colours are read, all with bounded loops.

**Fog.** The copy has the fog in it that lies before the scene. The shader takes out the share before its own surface, which gets that fog at the end like any other. A background darker than the fog cannot be recovered and ends at black.

**Direct3D 12 and WebGPU.** Both use one shader file. Direct3D 12 finds the distances in the table that holds the motion of mirrored views elsewhere, and WebGPU at that binding, so no program needs a slot more than before. Mirrored views and the pass that records surfaces for reflections have no copy, and the calls answer there that nothing is near.

**Measured cost.** kit-check measures the shadow-page cost of a moving surface: with the wave 24 m from the camera, 4 of 10 pages redraw when it moves and none when it stops. kit-check [compares a travelling wave](../../examples/kit-check/README.md#moving-surfaces) with the analytic curve on both GPU backends.

**Other engines.** The hook works in the same space as shipped engines: the Position block of Unity's [Shader Graph vertex context](https://docs.unity3d.com/Packages/com.unity.shadergraph@17.0/manual/Built-In-Blocks.html) is an object-space position, and Godot's [`VERTEX` in `vertex()`](https://docs.godotengine.org/en/stable/tutorials/shaders/shader_reference/spatial_shader.html) is in model space by default. Both pages leave culling bounds and motion vectors to other settings.

[kit-check](../../examples/kit-check/README.md) compares the surface shader paths on both GPU backends.

## Painted pictures

Guide: [Paint pictures that surfaces read](../painted-pictures.md).

**Sources.** [Checks and changed parts](../../raysynapse/device/pictures.hpp) · [Every graphics system](../../raysynapse/device/passes/pictures.hpp) · [Shader side](../../raysynapse/device/shaders/material.slang) · [Hardware check](../../examples/kit-check/painted.hpp)

**When a part arrives.** On Direct3D 12 and Vulkan `Pipeline::paint` writes into a copy in memory and notes the rectangle. The next view that is drawn records the copies into its own command list, before its first pass. The memory for them is used again as soon as a frame is over, so painting in every frame soon allocates nothing. Upload memory above 16 MB goes back when 68 submissions have not used it. Painting submits nothing of its own and waits for nothing. Small edits of the scene also submit nothing of their own. On Direct3D 12 a large one is submitted at once, without a wait. On Vulkan an edit waits for the graphics card first when more than 4 MiB of copies would be pending, when a buffer has to grow, or when images or materials change. In a browser the queue keeps the order of writes and frames, so the part of a picture goes there at once.

**However often a game paints.** Up to 16 rectangles are kept apart. A rectangle inside another is dropped. Past 16, the two that waste the least area together become one. The work of a frame therefore has a limit, and marks far apart do not send all that lies between them.

**Where shaders find them.** Direct3D 12 binds one table with two textures to the pixel programs of host shaders. WebGPU binds a third group. Neither exists on a pipeline without `Quality::hostPictures`. The build looks for `hostPicture0` and `hostPicture1` in the shader and in the files it includes, and leaves the count beside the compiled programs. A pipeline that has fewer pictures can then name the shader instead of failing to create a program.

**What games do.** Unreal Engine's [runtime virtual textures](https://dev.epicgames.com/documentation/en-us/unreal-engine/runtime-virtual-texturing-in-unreal-engine) and [render targets](https://dev.epicgames.com/documentation/en-us/unreal-engine/render-targets-in-unreal-engine), and Unity's [custom render textures](https://docs.unity3d.com/Manual/class-CustomRenderTexture.html), serve the same need by drawing on the graphics card. A rectangle from the game's own memory is simpler, works where a game keeps the same picture for its rules, such as who left tracks where, and costs little at the size of a brush.

## Built-in shapes

Guide: [Build a mesh from a shape](../primitives.md).

**What the tests check.** The [topology and material controls](../../raysynapse/render/primitives-tests.cpp) check winding, matching edge positions on closed shapes, tangent frames, UV orientation and the three cylinder sections of the drum example. They also time CPU construction of a 256 × 128 sphere, including allocation and validation. The 33,151 vertices and 195,072 indices occupy 2,901,952 bytes. Storing all triangle corners separately would take 12,484,608 bytes for vertex data alone. GPU upload, shading and frame time require separate measurements.

**Design references.** The angular controls follow familiar [Three.js sphere](https://threejs.org/docs/pages/SphereGeometry.html) and [cylinder](https://threejs.org/docs/pages/CylinderGeometry.html) concepts. Check axis, angle and UV conventions when porting. [Godot's primitive meshes](https://github.com/godotengine/godot/blob/master/scene/resources/3d/primitive_meshes.cpp) illustrate preallocation and cap separation. RaySynapse samples each angular column once and shares indices across smooth cells. See [PBRT on spherical parameterization](https://pbr-book.org/4ed/Shapes/Spheres) for the pole singularity, [triangle storage](https://pbr-book.org/4ed/Shapes/Triangle_Meshes) for the memory tradeoff and [Lengyel on tangent frames](https://www.terathon.com/lengyel/Lengyel-SelectedPapers.pdf#page=9) for the handedness used to recover the bitangent.

## Paths and outlines

Guide: [Draw paths and outlines](../paths.md).

**What the tests check.** The [CPU checks](../../raysynapse/render/paths-tests.cpp) prepare the brass-trimmed window from the guide. They compare the area of a 6 × 4 panel with two 1 × 2 holes against 20 square units. A concave footprint of area 4 extruded by 0.25 must enclose one cubic unit in either winding. The patch `(u, v, u*v)` needs exactly 24 samples on a 5 × 3 grid. Its unit normals must match normalized `(-v, -u, 1)` within 10⁻⁵. A closed knot must share positions, normals and tangents across its seam.

**How sweeps and tubes orient their section.** The frame follows [Hanson and Ma's parallel transport method](https://hdl.handle.net/2022/34260) to avoid a flip at zero curvature. Like [Three.js](https://github.com/mrdoob/three.js/blob/dev/src/extras/core/Curve.js), it corrects residual rotation on closed curves. Here the correction follows distance, including between uneven samples. Compare [VTK's sliding normals and length coordinates](https://github.com/Kitware/VTK/blob/master/Filters/Core/vtkTubeFilter.cxx).

**How polygons are triangulated.** For polygons see [Eberly's ear clipping analysis](https://www.geometrictools.com/Documentation/TriangulationByEarClipping.pdf) and [Mapbox Earcut](https://github.com/mapbox/earcut). Each proposed bridge to a hole is checked for visibility before clipping.

## Animation graph

Guide: [Drive a character with an animation graph](../animation-graph.md). See also the [technical notes on how it was chosen](measurements.md#animation-graph-172).

**In the starter.** Idle blends into Walk as the speed eases in and blends back when the key is released. When the robot turns on the spot it plays Turn with one wheel rolling forward and the other back, at a rate proportional to how fast it turns and backward for a right turn. The head and chest turn to look at the camera. Press backtick and fly around: the head follows the flying camera while it is in front of the robot.

**Triggers in detail.** In the update when a transition fires on a trigger, every layer that tests it sees it, whichever layer comes first. It clears at the end of that update. The update in which a trigger was set always tests it. `reset(index)` clears it at once, for example when the jump it asked for is no longer possible.

**States.** A one-shot that plays backward starts at its end, also as the entry state.

**Blend spaces.** In 1D the two samples either side of the value blend linearly. Below the first or above the last sample the nearest one plays alone. In 2D the samples are triangulated once when the graph is built (Delaunay). Inside a triangle the three corners blend with barycentric weights. Outside the samples the point moves to the nearest edge. Weights never go negative and sum to one.

**Phase.** All samples share one normalized time. A 0.8 s walk and a 1.2 s run blended half and half both take 1.0 s per cycle. Each update the phase advances by the time step divided by the weighted mean of the sample durations.

**Transitions.** Each update a layer advances its states, then tests transitions out of the current state and from any state, highest priority first. The source keeps playing during the blend. When a higher-priority transition interrupts a blend, the pose the blend shows at that moment is held and blended into the new destination. The held pose does not move, so a long blend from it looks briefly frozen. Its root motion keeps the velocity it had when it froze, so a character moved by root motion does not brake. Interruptions and reloads hold the shown pose rather than inertializing it.

**Blend.** Translations and scales are mixed linearly. Rotations take a normalized linear blend along the shorter arc. Morph weights are mixed linearly.

**Layers.** The base layer has weight 1. A joint's mask weight covers its subtree by default. Joints outside the mask keep the base pose bit for bit. An unmasked layer blends morph weights with its weight. A layer whose weight is zero keeps its clock, transitions and markers but is not sampled.

**Markers.** Markers fire in order, across loops and with any time step, including steps longer than the clip. One update fires the markers of at most five passes through a clip, so a longer step, such as resuming after a pause, skips the later loops' markers. `Animator::droppedEvents()` counts them. A marker exactly at the start fires when the state is entered. In a blend space markers fire from the shared phase, each once, from the samples that have weight. With `reverseEvents(true)` a backward state fires its markers in reverse order. Event names borrow from the graph. The event list is reserved for the most markers one update can fire. The rig format has no place for markers, so the importer does not read them from a file.

**Root motion.** The returned translation and turn are blended with the same weights as the pose. The root joint keeps its starting horizontal position and heading. A blend space blends its samples' travel with their weights, a transition blends both states' travel, and a step over several loops composes them. An interrupted blend and a reload keep the root velocity of the pose they froze. The in-place pose keeps the starting offset of the root. Unlike `sampleCues`, which refuses more than 4,096 hits, the graph keeps playing past 4,096 loops in one update.

**IK.** Goals are in the character's own space. Weight 0 leaves the pose untouched. In a look chain each joint takes an equal share of the remaining turn and the last one takes the rest. The twist already in the pose is kept.

**Stage.** A driven player keeps its pose through `advance`. Stage reports the driven layout to the pipeline, which is why `effects.packedMotion` stays unset.

**Reload.** When a new graph fails to build, the animator never saw it.

**Allocations.** A test counts allocations over 2,000 updates and in a 60 s step and finds none.

## Play an animation

Guide: [Play a skeletal animation](../playback.md).

**The ribbon** is a diagnostic fixture.

**Formats.** The [browser viewer](../../examples/model-viewer/README.md) shows a dropped GLB in its rest pose. The starter's loader reads the file signature, so its build directory can use `.pack` for both formats. When you copy an animated starter pack to a `.rig` name, keep the original in place. A standalone `.rig` still works in the viewer with a stage.

**Relay.** [Relay](../../examples/relay/README.md) builds a telegraph key from Blender and drives it with the same public animation API. Press **Space** to blend the actions while watching the contacts and **Tab** to replace the key.

**Viewer details.** In your own loop, resume after `clips.setPlaying(false)` with `clips.setPlaying(true)`. Use an inactive player for static scenes. Default skinning preserves vertex RGBA. Actor draw bounds follow each pose even when the viewer bounds leave space around the model. Remove the query string or open the example again to return to the static camera.

**Stage and take clocks.** During a camera take, **J/L** step whole camera frames. The take drives animation even if orbit was paused. **M/N** still change clips. Reversing time or switching clocks resamples the selected clip at the destination time.

**Keep the camera take, step by step.** Press **Shift+U** once before replacing the stage copy: the take stays paused at frame 38. Wait for Studio to settle, then replace the copy and press **Shift+U** again. Step back with **J** and forward with **L**. Resume with **P**. Press **backtick** to hold the take in free flight. **Backtick** returns to the take and resumes it if it was playing. **T** returns to the previous orbit clock.

**The compiler replaces the rig file in one step.**

**Rig checker limits** are inspection limits, not limits of the player.

**Held-pose reuse in Relay.** Press **C** in [Relay](../../examples/relay/README.md) to disable [held-pose reuse](../../raysynapse/animation/README.md#skip-a-held-pose). The image should stay the same.

**Compare edits across a reload.** Press **N** to select an action and **L** to pause and step. Check its name in the window title or browser inspector. Reorder the actions in Blender, export, recompile and press **Shift+U**. The clip number can change. The name, playback speed, play or pause state and fraction of the clip stay the same. Halfway through a two-second action becomes two seconds into a four-second edit. A zero-duration clip starts at zero. To test a transition, press **M** and then **Shift+U** during the fade. Try the same edit in Relay with **Space** and **Shift+U**. For another player path on Windows, change the compiler's output argument to match.

**The reload check.** The [reload check](viewer-review.md#check-a-live-replacement) exercises both refusal and recovery. For the Chromium check, put the original ticket in a fresh player copy at `out/ticket/web` and run the following. Inspect the changed image alongside the restored one. The check also tries a broken rig and a stage without a camera track.

```sh
node examples/model-viewer/review/reload.mjs --player out/ticket/web --stage examples/night-line/ticket-stamp.stage --rig out/ticket/arc/ticket.rig --shot 38 --out out/review-ticket
```

**What the rig checker computes.** The [checker](../../examples/model-viewer/pose-oracle.cpp) samples each clip at 60 Hz including its exact end, then blends into the next clip for a quarter second, wrapping from last to first. It uses the player's local transforms and morph weights. It independently computes joint matrices, normalized weighted skinning and inverse-transpose normals in double precision. This leaves track interpolation and the importer's interpretation of the source for a separate authoring-tool comparison. It checks positions within 0.1 mm, normals within 0.5°, exact packed previous positions, and containment by live and clip bounds.

**Several UV maps.** After selecting the intended map, check its colour and normal detail on both sides of a fold.

**Surface reconstruction** in the ticket runs on the CPU after skinning and before upload.

## Faces that live

Guide: [Faces that live](../faces.md).

**Where it stands in a frame.** A [Player](../../raysynapse/animation/animation.hpp) samples a clip or shows the pose of a graph. Then the last touches run in a fixed order: the game's own `Finish`, the face, and what swings. Each edits the local joints and shape weights through `Player::amend`, which works out the joints once at the end. So a face knows where the head ended up, and hair follows a head that turned to look.

**Finding the parts.** `findFace` compares names without case, spaces and separators, and reads a side from `left`, `right`, `.L` or `_R`. It knows the 52 names of ARKit, the 15 visemes, the names of VRM 0 and 1 and those of common character exporters. VRM notes in the rig come first, because the file is certain. The front of the face is square to the line between the two eyes, and snaps to an axis of the model when it is close to one.

**Expressions** are added to the weights that the clip has. While a value goes to another it follows a smooth curve from what shows now, so a change halfway does not jump. An expression can hold back blinks, gaze and speech in part, as in the VRM format.

**Gaze.** Eyes jump and heads glide. An eye reaches its target in 20 to 80 ms, longer for a wider angle, and rests there for about a third of a second to some seconds. It wanders by a few millimetres on the target, more so between two eyes and a mouth. The head takes the share of the angle that is beyond the reach of the eyes alone, through a critically damped spring that keeps its speed when the target moves. The eyes make up for what the head has not turned yet, so the look stays on the target. A target further round than `Gaze::lost` lets go.

**Blinks** fall fast and rise slowly, and come after random pauses around the average. A wide jump of the eyes is likely to bring one, as in people. Lids follow an eye that looks down where the model has shapes for that.

**The upload.** [`morphRuns`](../../raysynapse/animation/skinning.hpp) lists the stretches of vertices that any shape key can move, with gaps below 64 vertices joined. `Skinning::reshape` then sends those alone, and keeps the box around the others.

**Tests.** [living-tests.cpp](../../raysynapse/animation/living-tests.cpp) checks names, sides, limits, timing at several frame rates and that nothing is allocated. The stage tests run the same on both skinning paths.

## Speech

Guide: [Speech](../speech.md).

**Hearing.** [`MouthReader`](../../raysynapse/sound/mouth.cpp) turns any sample rate into 16 kHz and measures 100 times a second how loud 28 bands from 80 to 7,200 Hz are, spaced as the ear hears them. It compares them with the loudest the voice was lately, so the volume of a recording falls out.

**A small network.** Two layers look for patterns over a few neighbouring bands and moments, the same at every height, because a small head sounds like a big one, only higher. Five more layers look back, together over a little more than a second. The result is a share for each of the 15 usual mouth shapes, 50 times a second, blended with the ones beside it against flicker. A shape needs 114 ms of sound after its moment. The table has 29 kB, and 100 seconds of speech take 0.2 to 0.4 seconds on one core.

**Where the numbers come from.** The network learned from LibriSpeech and from Common Voice recordings in ten languages, whose sounds are marked in time by open alignments, with echo, music and the noise of real places mixed in. A phoneme in those marks says which shape the mouth has. No text goes in, so it hears sounds and not words. [The scripts and their sources](https://github.com/georgevibing/raysynapse-authoring/blob/f52516240edf0ded955fde2ea7125e116af61d77/speech/README.md) have a repository of their own and make a new table.

**Only where it is used.** The reader and its table are linked by [`speak.cpp`](../../raysynapse/sound/speak.cpp), which a program gets only when it calls `Mixer::mouth`. For the browser it holds a second small module, which the worker starts when the first file is listened to. In any other program speech is not listened to.

**Beside the game.** A sound in the speech group is read when it is loaded, in quarters of a second on the thread or worker that decodes files. That is some three hundred times faster than it plays, so a line can start at once. Any other sound is read once somebody asks for its mouth. Every voice can be followed. [`hear.hpp`](../../raysynapse/sound/hear.hpp) keeps one byte for each shape.

**In time.** `Mixer::mouth` knows which sample is at the speakers: the place of the voice in the mix, less the delay of the output times the pitch. It looks 50 ms ahead of that, because lips move before the sound and the face takes about 20 ms to follow. It blends between two steps.

**On the face.** [`Face::mouth`](../../raysynapse/animation/face.cpp) turns the 15 shapes into the ARKit keys, the five vowels of a VRM avatar, a single key for an open mouth or a jaw joint, whichever the model has. A shape comes in 22 ms and goes in 45 ms, so a closed lip between two vowels is not lost. An expression can take part of the mouth away from speech.

**Tests.** [mouth-tests.cpp](../../raysynapse/sound/mouth-tests.cpp) speaks with a synthetic throat: vowels at three pitches, closed lips, silence, hum, hiss, every sample rate, broken input and the exact shapes on every platform. [tests.cpp](../../raysynapse/sound/tests.cpp) checks the timing through pauses, changes of pitch and long files.

## Hair and straps that swing

Guide: [Hair and straps that swing](../swinging-parts.md).

**The model.** A part is a chain of links that keep their length. The state of a link is the place of its end in the world and its speed. Each step moves the ends by their speed, drag, wind, gravity and the pull toward the pose, then keeps the lengths and moves the ends out of the capsules. Afterwards each joint turns from the pose of its link to where the link points.

**All links at once.** The lengths are solved together as one tridiagonal system, twice for each step. Moving one link after the other would add speed with each correction, and hair would hang differently at 30 and at 144 pictures a second. The same motion at 30 to 480 pictures a second ends within a few millimetres.

**Rest is the modelled shape.** Gravity would pull a modelled curl straight. The chain therefore carries a support at each link, just what holds the modelled shape up against gravity when the character stands. It turns with the base, so hair that is swung aside still falls. VRM says that gravity bends the shape from the start, so its chains have no support.

**Stiff parts.** The forces of a link and of all links after it add up to the largest tension that it can have. A step is stable while `h² × tension` is no more than the length of the link, where `h` is the time of the step and the tension is an acceleration. If any link of a chain is above that, one factor reduces stiffness, gravity and support of the whole chain, so their ratio stays. Wind and drag are not reduced. A link of at most a tenth of the mean length does not count. It keeps the direction of its pose, because a step cannot hold it steady, so the strand does not bend at that joint and hangs less. At steps of 1/120 second a straight part of `n` links therefore has its largest stiffness at about `1500 × length of a link in metres ÷ n`, which is 18 for five links of 6 cm. A higher number has hardly any effect there. Fewer and longer links allow more.

**Bodies.** `fitLimbs` measures capsules from the triangles that no part moves. A link that is modelled closer to a capsule than its `radius`, or inside it, keeps only the distance or the depth it has there. Otherwise a ponytail would jump off the head at the start. Chains of a VRM avatar always keep their radius.

**VRM numbers.** That format gives forces in metres a frame. Stiffness becomes 60 × `stiffness` ÷ 9.81 times the weight, gravity 60 × `gravityPower` ÷ 9.81, and drag stays the same number for a 60th of a second.

**Air.** The air brings each link to the velocity of the wind, with the rate of `Swing::air()`, 1.6 per second by default. This limits a free fall to about 6 m/s. At 0 there is no drag of the air and no wind. The `drag` of a part is separate and slows its motion relative to the body.

**Long frames.** A frame is simulated in steps of at most 1/120 second, at most 12 of them. Of a frame longer than 0.1 seconds only the last 0.1 seconds are simulated. Before that the links move rigidly with the base, so the simulated part has the speed of the whole frame.

**Jumps.** Every change of position is motion, at any speed. Only `Frame::jumped` and `Swing::rest()` reset it. Stage sets `jumped` for a new copy, after `stage::Motion::teleport` and for a copy that was not shown for a while. The part then starts from its pose without speed, and one second is simulated at once, so that it hangs at rest in the first picture.

## Skinning

**Morph targets.** `writePose` refuses active morph targets, and `Skinning::reshape` sends them as new rest vertices. The change of shape counts as motion. For one frame only the joints count where the last frame posed nothing: when the tail outgrows its buffer, after a failed frame, or when a body's first change of shape comes as more of it is drawn.

Guide: [GPU skeletal skinning](../skinning.md).

**Fixed setup.** Fixed casts reserve the exact vertex and joint counts. Above 262,144 vertices the [skinning pass](../../raysynapse/device/passes/skinning.hpp) loads their buffers before the first frame, on all three APIs. All three weight formats use this threshold so packing never increases reserved capacity. Direct3D 12 and Vulkan copy each stream in batches through one upload buffer and wait for every batch. A browser writes them through its queue. A failed load releases the buffers, and its error names the stream and its size. A later abandoned frame only invalidates uploads made in that frame. Edits continue to record copies in their own frame.

**Repeated weights.** With `Weights::shared` or `Weights::compact`, a fixed cast can repeat a span of influences with different joint transforms. On Direct3D 12 and Vulkan only the first copy enters the weight buffer. Visible runs split at actor boundaries. The constants of each dispatch name its first row among the rest vertices and among the stored weights, and the distance from the joints that the weights name to those of the actor. The same shift selects the prior pose because both palettes have the same size. Unshared casts keep one dispatch per run. WebGPU expands the weights with each actor's joint offsets at upload.

**Growth.** A setup that takes actors later gets buffers twice as long when it outgrows them. The next frame copies the old rows on the graphics card, puts the new ones behind them and gives up the old buffers. If that frame is lost, the one after it sends every row. The results start as zeros and count as a last pose only after a frame with them was sent.

**Immutable rest vertices.** `Rest::fixedScene` refuses shape edits before detaching or changing the revision. Verify every repeated rest span against its first owner when the cast is built. One differing byte keeps the complete rest buffer. Otherwise Direct3D 12 and Vulkan use the same offsets for rest vertices and influences. Keep cumulative unique row counts in the per-actor table so a staging batch can start inside a body without scanning earlier ones. Resolve the borrowed tail again after reallocation. A fresh device and an abandoned first upload rebuild both streams from their first owners. The output, current and prior joint transforms and bounds remain independent. WebGPU uploads the full rest span.

**Direct output.** A fixed tail can hold its own last pose. The compute shader addresses that tail relative to the first actor. Each thread reads its previous position before replacing exactly one vertex. Direct3D 12 binds the aligned GPU address at that offset and [transitions the buffer](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12) from unordered access to vertex and shader reads. [WebGPU](https://www.w3.org/TR/webgpu/#dom-gpudevice-createbindgroup) binds only the tail as writable storage during the compute pass. A misaligned offset selects a separate output buffer. Prefix edits leave the last positions intact. Edits that touch the tail are rejected before submission. A new pipeline starts with no previous pose.

**Tests.** [skinning-tests.cpp](../../raysynapse/animation/skinning-tests.cpp) exercises the adapter in `animation/skinning.hpp`. The portable test compares a CPU reference of the GPU data layout with `Player::skin`. It does not run the shader. A [second one](../../raysynapse/device/tests/passes/skinning-tests.cpp) follows what the pass sends through growth, edits, lost frames and refused memory. The [skinning probe](../../examples/skin-probe/README.md) runs it on hardware with one fixed scene. The [stage check](../../examples/stage-check/README.md) runs a setup that grows, moves and shrinks, through the window, a render target and the second raster profile, and compares every frame with CPU skinning. Neither covers ray tracing. The [motion replay](../../examples/kit-check/README.md#reproject-the-previous-pose) checks two cameras with one crowd.

**Why linear blend skinning.** Each palette matrix is the joint transform times its inverse bind matrix, as in the [glTF skinning tutorial](https://github.khronos.org/glTF-Tutorials/gltfTutorial/gltfTutorial_020_Skins.html). Blending these matrices linearly follows the same method as `Player::skin`. It can lose volume under large rotations, as described in the [direct methods course notes](https://skinning.org/direct-methods.pdf). [Dual quaternions](https://dcgi.felk.cvut.cz/home/zara/papers/KavanEtAll-TOG08.pdf) avoid that loss for rigid joints but need two phases to support scale and shear (§4.2). Linear blending handles both in one pass.

**Same algorithm as the CPU path.** Weights are renormalized like the CPU path. Both blend affine matrices, use cofactor normals, orthogonalize the tangent and flip handedness on reflection.

**Rig tags.** Because `animation::skinActor` tags the actor with its `Rig` address, `writePose` returns `GpuPose::invalid` for any other rig, even one of the same size.

**Hidden actors.** `Skinning::show(actor, false)` takes an actor out of the list of runs. A run is a stretch of the tail that belongs to neighbouring shown actors. It gets one dispatch and, with separate output, one copy. With nobody hidden the whole tail is one run, as before. A hidden actor's last output goes stale, so when it is shown again it starts without motion. The others take their earlier position from the palettes in that frame, except those with another shape.

**Only what a frame reads.** Before a frame is submitted, the pipeline lists the triangles that its view, its mirror, its outlines and the changed pages of its shadows draw from the shared vertices ([pose-need.hpp](../../raysynapse/device/pose-need.hpp)). Each version of a draw uses the vertices between its lowest and its highest index. Runs with fewer than 256 vertices between them join. The importer puts the vertices of the simplest version first, so a version is a short run at the start of its part. Parts that come from clusters read none, because those pose their own corners.

Some frames pose every shown actor whole: with ray tracing, automatic tracing, `DiffuseLight::enhanced`, `Finish::layers` or `Scene::thin`, and when a render target is drawn, because the views of one window frame share the pose of the first. An actor that `reshape` changed is always posed whole, because its motion comes from its last positions.

Motion stays right for vertices that the last frame left out. Those take their earlier place from the last joints, the others from the last output. A frame that poses nothing still keeps its joints as the last ones. A pose that stays gets only the vertices that are missing.

**Following a moved tail.** Actors keep their place relative to the start of the tail.

**Palette uploads.** D3D12 writes the palette buffer of the current fenced frame slot. WebGPU uses ordered queue writes.

**Packed motion.** The prior pose is the last one successfully submitted. The first frame and a direct window reset use the current pose instead.

**Shape changes.** The joints of the last frame cannot tell where a vertex was that had another shape. So with packed motion each thread reads the previous position from its own output slot before replacing it, with no second position buffer. With temporal reconstruction every actor does, which needs 48 bytes per joint plus the profile. Without it only those do whose shape changed since the last submitted frame, and the others keep the arithmetic of the two palettes. An actor that is new, restarted or shown again has no earlier position. On buffer growth, or for a retry after an interrupted dispatch, the whole batch uses both palettes, and a change of shape then has no vector of its own.

**Ray tracing.** The D3D12 code refits the tail BLAS after a copy. This combination is unverified.

**GPU-only results.** Skinned vertices are not read back and are not authoritative for CPU collisions or picking. With packed motion COLOR holds the previous position and RGB8.

**Moving the tail.** A typical reason to move the tail is to make room below it for static meshes. `restart` makes the next frame draw the actor without motion. `scene.poser` makes a pipeline or forward Device without this setup throw `std::invalid_argument`. When a rig exceeds the reserved layout, rebuild or return to CPU poses.

## Skinned vertex ranges

Guide: [Incremental skinned vertex uploads](../skin-ranges.md).

**D3D12 uploads.** Each frame slot waits for its fence, then reserves upload memory before opening its command list. It packs disjoint source ranges together. Capacity grows to a power of two, capped at the complete tail.

**The history ring.** The compact history is a ring of 16 entries of 8 bytes (first vertex and count) plus one 64-bit `recorded` revision. It takes 136 bytes in every scene and never allocates. Entries hold no revision number, so they count only relative to `recorded`. Recording a new revision replaces one entry. Only a gap or rollback clears the ring. Aggregate initialization such as `scene.deform = {firstDraw, firstVertex, revision}` still compiles and starts with an empty history.

**Why a ring keyed by revision.** Three.js merges pending update ranges of one attribute in [`WebGLAttributes`](https://github.com/mrdoob/three.js/blob/dev/src/renderers/webgl/WebGLAttributes.js#L81-L109) and keeps the list until upload. RaySynapse instead keys a fixed ring by revision, so several devices can each catch up from their own last commit.

**Tests.**

- `raysynapse/device/tests.cpp` (`skinRanges`) covers the history footprint, multiple actors, adjacent and reversed ranges, lagging devices, retries, poisoned revisions in both orders, legacy revisions, rollback, history overflow, fragmentation and the topology guard.
- `raysynapse/animation/skin-range-tests.cpp` takes a rig pack path as its only argument. It appends two copies of that pack and checks real publication, rejected players, clearing after a legacy revision and the bounded history.
- `raysynapse/animation/import-tests.cpp` (`heldPose`) checks that `SkinCache` records the published actor range, that exact repeats leave the revision and history unchanged and that adjacent actors record consecutive ranges.

## Pick, pool and attach

Guide: [Spawn, style and pick actors](../gameplay.md).

**Motion history.** Each renderer remembers the last spawn or teleport it saw for every draw. On a change it sets `Instance::previous` to the current transform for one frame. Other actors keep their history.

**Handles.** An `Actor` carries a World identity, a slot and a generation.

**Visibility.** Node visibility applies to both the render policy and the picker.

**Tests.** The [tests](../../raysynapse/render/gameplay-tests.cpp) cover handles, rejected input, visibility, fades, shadow page updates, two-view history, indexed and linear picks, recovery and attachments. They link only `RaySynapse::render`. Use a C++23 toolchain.

```sh
cmake -S raysynapse -B out/gameplay -DCMAKE_BUILD_TYPE=Release
cmake --build out/gameplay --config Release --target raysynapse-gameplay-tests
ctest --test-dir out/gameplay -C Release -R raysynapse-gameplay-tests --output-on-failure
```

These checks run on the CPU. Inspect fades and motion on your target device before shipping.

## Levels from Blender

Guide: [Build a level in Blender](../levels.md).

**Copies and draws.** Linked duplicates share one mesh, so the game loads that mesh once and draws its copies together: one call per model while all its copies are on screen, a few more when some are out of view and culling splits the run. Each model's copies are spawned one after another, so the renderer draws them in one run while they are all on screen.

**Mirrored copies.** A mirrored copy (a negative scale) faces the right way and its normal map's bumps turn with it, so a mirrored linked duplicate stays a copy of the same model.

**Spot fade.** The fade from the inner to the outer cone is the squared ramp KHR_lights_punctual recommends.

**Blender 5 light node trees.** Every light in Blender 5 has a node tree, whether you add it from **Add > Light** or from a script, and the glTF exporter reads the light's colour from that tree's **Emission** node. For a sun it reads the strength from that node too. The node starts white with strength 1, so a light coloured only in the light's panel exports white, and every sun exports at 1 lux. [blender-level.py](../../examples/starter/review/blender-level.py) sets the nodes for its sun, lamp and spot, and [blender-level.mjs](../../examples/starter/review/blender-level.mjs) checks that the level holds their colours and the sun's 3 lux.

**Import cost of the yard.** The yard (5 meshes, 13 KB) takes about half a second on a desktop, and its `.level` is 17 KB. The next build after a live save, for example after a shader edit, imports the changed level once more, about half a second for the yard. `./dev` imports it live outside the build, as it does for models.

**Shared images.** Level tools give many meshes the same few materials. The importer encodes each different image once and the file holds one list of them, marked by feature bit 0. Every model names the images it uses, and its pack holds one texel in the place of each so the map numbers stay valid. An older player refuses such a file by name. A level without textures has no list and reads as before.

**Building a level.** A copy of the model data stays with the level so it can build again, about twice the packs in memory. A level that cannot be built is refused, and the old one stays.

**The report.** The import report lists the placements of every model. To see a refusal, export a file that cannot be used, for example one with a skinned character in it. The game keeps the last level and shows the reason with the object's name.

## Load and spawn models

Guide: [Load, spawn and remove models while the game runs](../stage.md).

**Static copies.** Copies of a static model share one mesh. The stage keeps them next to each other in the scene, so the renderer draws a run of copies in one call. A file that cannot be read throws and leaves the stage as it was.

**Shared images.** A load compares each image with those on the stage: a hash first, then every byte. Equal images share one texture and count once against the budget. The stage counts their users and frees the texture with the last one. `retexture` gives a material a texture of its own, so it never changes another model.

**Handles.** A model or object belongs to the stage that issued it. A different stage rejects it even if the slot matches or a new stage uses the old address.

**Shape keys on the GPU.** When a copy's weights change the stage sends that copy's vertices again in their new shape. The change of shape is part of its [motion](#skinning). A copy that was hidden appears in its new pose without a streak, as on the CPU.

**Signal Crossing.** [Signal Crossing](../../examples/stage-check/README.md#signal-crossing) loads and spawns the rig as usual. The example recolours a model and changes its surface properties. It does not replace a texture binding in flight.

### What it costs, measured

Measured on one RTX 4090 workstation with Windows D3D12 and Chromium WebGPU. See the [test log](../progress.md#spawn-and-remove-models-without-a-pause) for the full tables.

- **Moving many copies.** 5,000 separately moving copies of 16 models cost 0.8 ms of main-thread time a frame in Chromium.
- **Growing.** Loading three models never seen before and spawning fifteen copies, in a scene that had to grow every time, took one frame of at most 11 ms while the scene held up to 20 MiB and at most 21 ms up to 100 MiB on D3D12. Chromium took at most 8 ms and 16 ms. A usual frame was 6.9 ms.
- **Scenery beside a crowd.** In the [District](../../examples/district/README.md) level a city block that arrived beside 114 robots took 56 ms on the test computer, because every animated vertex had to move up.

**How a small change reaches the graphics card.** `Pipeline::edit` checks the whole scene once, copies the listed ranges into memory that stays mapped, and records their copies. On Direct3D 12 the list with these copies is submitted in the same call as the next frame, right before it, so the frame reads the new data and no edit pays for a submission of its own. After 64 edits or 1 MiB without a frame the list goes out alone. Memory and lists serve again once the graphics card has passed them, and at most 4 MiB of that memory stays for the next edits. Data that a frame on its way still reads is not overwritten: the copy runs after that frame on the same queue. A buffer that grows, a descriptor table or an image that is replaced lives on until the frames that use it are done. In a browser `writeBuffer` does the same work. A refused edit drops its list before anything in it ran, so the last good frame can still be drawn.

**What probe light keeps through an edit.** The rays of the probes need a tree of triangles for each mesh, built on the processor. Each tree notes the vertices and the triangles that it came from, from the first edit on. An edit drops the trees whose vertices or triangles it lists and leaves the rest. Characters are always built again. A tree from `Scene::levelIndices` also goes with every edit that lists vertices, triangles or draws, because no range names those lists.

**One block a frame.** Measured in the District level on the test computer, with 26 blocks of 1.3 MiB each:

| | Windows D3D12 | Chromium WebGPU |
|---|---:|---:|
| Longest frame, one block a frame | 4.5 ms | 7.1 ms |
| Longest frame, all 26 in one frame | 49.5 ms | 30.8 ms |

The same holds for a crowd. Six robots a frame stayed under one frame of a 60 Hz display on both players.

**GPU or CPU posing.** In the [District](../../examples/district/README.md#measured) level 127 robots of about 6,400 vertices each took 1.2 ms of program time a frame posed on the GPU and 11.6 ms posed on the CPU, on Windows with an RTX 4090. In Chromium it was 2.0 ms and 12.9 ms. GPU posing reserved 192 MiB for them and CPU posing nothing.

**Same picture.** On the test computer the [stage check](../../examples/stage-check/README.md) drew frames posed on the GPU and on the CPU without one differing pixel, on D3D12 and in Chromium, through the window, a render target and the second raster profile. Two views drawn in one frame, such as a monitor and the main view, use one pose. Each matched the same view drawn alone, pixel for pixel, on both players.

### Check it

`raysynapse-stage-tests` covers handles, budgets, reuse and 4,000 random operations without a GPU. `make portable` runs it. [stage-check](../../examples/stage-check/README.md) grows a scene on a GPU and compares the frames with a scene uploaded at once, on D3D12 and WebGPU.

### Detail cut from the guide's steps

- The starter keeps existing copies when an unrelated model changes.
- The pipeline infers `effects.packedMotion` from Stage. Setting it to false explicitly overrides that choice.
- `sync` returns an empty optional if there are no edits.
- Keep the whole handle value in memory. Borrowed `std::string_view`s stay valid across other `load()`, `spawn()` and `remove()` calls. Loading another model can reallocate the scene's material storage.
- After `retexture`, shadows cut out by the old image are drawn again. The material gets its own texture the first time and later calls reuse that texture.
- The reversed index set of mirrored copies is returned by `unload`.
- Animated copies live after everything else in the scene, which is why a static model that arrives without spare room moves every animated vertex up. `stage.stats().moves` counts those moves.
- The Stage owns the GPU skinning data for the pipeline's whole lifetime.

## Recover from a bad edit

Guide: [Recover animation and bound a Stage edit](../stage-recovery.md).

**How a pose is published.** The CPU path keeps a single reusable scratch buffer sized to the largest animated copy spawned so far. It checks each result and copies the complete pose to the scene. When a moving copy freezes, the stage publishes a range only if previous positions need clearing. The GPU path checks new joint matrices and shape changes together before publishing. It rejects extreme coordinates or transforms that could overflow the conservative bound. A device error still follows the renderer's own recovery path.

**What `editBytes` charges.** Each GPU spawn charges one complete set of rest vertices and skin influences, even when reusing space. The device reads these at draw time.

**Reproduce the checks.** From the checkout run `make portable`. The [Stage tests](../../raysynapse/stage/tests.cpp) exercise a finite input whose last morph overflows, an unbound player, a second healthy copy, motion after recovery and an over-budget edit retried at its exact byte count. Both CPU poses and GPU palette preparation run in this test without a graphics device. Use [the device checks](../../examples/stage-check/README.md) to verify actual rendering.

## Streaming

Guide: [Stream live meshes](../streaming.md).

**Partial replacement.** A partial replacement writes into a hidden page. The old version stays visible until the last triangle and its material and maps can all publish together. Unused triangles in a page collapse to a vertex inside the new bounds.

**Texture submission.** The stream submits the complete active map set whenever an image or mapped page changes. It reserves a flat normal binding at construction and applies normal scale only when that channel is populated.

**Motion history of the prefix.** The optional prefix uses ordinary vertex colour and carries no previous positions. See [the page replacement test](../../examples/kit-check/README.md#reproject-the-previous-pose).

**How a flush is charged.** `Stats::bytes` accounts for the device's whole-tail copy at 75% coverage. [D3D12 staging](../skin-ranges.md#fallback-limits) grows with changed ranges. A device that skips submissions can catch up with a larger copy.

**How maps are admitted.** The stream checks the format, size and mip levels of each map and counts its packed bytes against `Limits::textureBytes`, for each slot the larger of the resident and the queued set. [Shared code](../../raysynapse/render/map-charges.hpp) gives the padded size of an image in GPU memory: rows padded to 256 bytes, mips at 512-byte offsets, and each image rounded up to 64 KiB. In GPU memory a new set may take three quarters of what is free when it is made, and what a finished older set gives back. Where the driver does not report free memory, all sets in use share 512 MiB.

**What was tested.** The [CPU tests](../../raysynapse/render/stream-tests.cpp) exercise pressure, delayed completion, failed admission, visibility and 108,000 simulated ticks. Real-time pacing and adapter memory require a separate hardware run.

### Why pages stay allocated

[Three.js update ranges](https://threejs.org/docs/pages/BufferAttribute.html#updateRanges) and [Godot vertex regions](https://docs.godotengine.org/en/stable/classes/class_arraymesh.html#class-arraymesh-method-surface-update-vertex-region) illustrate partial buffer updates. RaySynapse records each range in the [scene revision history](../../raysynapse/render/scene.hpp). Each device reads its own [pending ranges](../../raysynapse/device/transport.cpp). The spare page protects the visible mesh during a multi-frame upload. It does not replace GPU synchronization.

Native [frame slots](../../raysynapse/device/d3d12/slot.hpp) wait on [D3D12 fences](https://learn.microsoft.com/en-us/windows/win32/direct3d12/fence-based-resource-management) before staging memory is reused. [Map resources](../../raysynapse/device/map-budget.hpp) remain held through the last referencing submission. [WebGPU writes](https://www.w3.org/TR/webgpu/#dom-gpuqueue-writebuffer) copy the source bytes and run in queue order. Its [map registry](../../raysynapse/device/webgpu/map-scene.hpp) waits for submitted GPU work before releasing the reservation. Return to the browser event loop between frames.

### Detail cut from the guide's steps

- A newly published page drops the old image even when it occupies the same depth. Other draws retain their motion. Streamed draws use the world's scene layers.
- For picking, `world.touch()` after stream changes also covers a texture-only publication that releases a waiting page without another vertex write.
- Multiple animated draws can share vertices. The stream appends its own mesh pages after the animated prefix. Omit the prefix entirely for a page-only stream. The source span of `publishVertices` can go out of scope after the call. Do not mix in a separate animation writer or packed previous positions on the same range.
- The device may copy the whole dynamic range if the recorded history cannot describe all pending edits.
- A visible small mesh still incurs the page's full index count. Split larger areas at authoring time.
- `textureBytes` counts the larger of the resident and the queued maps of a slot. `maps` throws `std::length_error` when a set exceeds what is left of it. The device checks the GPU memory in `flush`. The stream copies the pixels.
- Track elapsed time separately from the payload budget.
- After `stream.clearMaps(pipeline)` the next flush proceeds with flat bindings. A failed reset leaves the stream unchanged. Repeating a batch the device rejected with `std::invalid_argument` can stall every update behind it.

## Large worlds

Guide: [World coordinates, streaming and editing](../../raysynapse/world/README.md).

**Why a local frame keeps precision.** The `LocalFrame` path preserves the precision of the original root and avoids adding fine offsets at its larger magnitude. It cannot restore information already discarded by a source file. A split cannot recover detail the source already lost.

**Stale reads.** A stale completion releases its IO permit without publishing.

### Replay geometry and texture streaming independently

The [residency test](../../raysynapse/world/residency-tests.cpp) builds an instrument archive in a temporary directory, streams it and removes it. Reproduce the CPU comparison from the repository root in a C++23 developer shell. Use a fresh output filename for each export.

```sh
cmake -S raysynapse -B out/residency-control/native -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build out/residency-control/native --target raysynapse-residency-tests
ctest --test-dir out/residency-control/native -V -R "^raysynapse-residency-tests$" --no-tests=error
out/residency-control/native/raysynapse-residency-tests --packet out/residency-control/paired.bin
```

On Windows use the `.exe` suffix. For a Node repeat, configure with `emcmake cmake` under `out/residency-control/web`, then build and test in that directory. Export packets from native builds. A checksum failure means the publication order or data changed. Inspect the first divergent tick before changing the recorded checksum.

The 328 ticks cover 177 synthetic instruments in two sparse rows of 32 m cells, including negative coordinates. Each object has independent triangle and RGBA8 pages. The loader keeps a two-triangle profile and a single texel per object available until **both** pages arrive. Native reads run on workers. Node uses the Wasm virtual filesystem on one thread. The test delivers results after two to five fixed ticks by page ID, waiting at that boundary if needed. These are deterministic traffic counts. They cannot establish disk latency or frame pacing.

On 16 December 2026 the native MSVC Release, AddressSanitizer and Emscripten/Node runs agreed on all 673 visible object samples. The streaming cases allowed 18 slots, 32 KiB of selected payload and six pending reads. The permanent fallback adds 13,452 bytes. Counts exclude container overhead, the independent reference, the archive and replay recording.

| Selection | Reads | Bytes read | Peak selected bytes | Peak staging bytes | Fallback samples | Stale reads rejected |
|---|---:|---:|---:|---:|---:|---:|
| Load everything up front | 354 | 552,992 | 552,992 | 0 | 0 | 0 |
| Read every visible pair synchronously each tick | 1,346 | 2,042,056 | 0 | 12,824 | 0 | 0 |
| Request only visible pages | 213 | 334,296 | 12,824 | 11,584 | 475 | 8 |
| Eight-cell ring | 242 | 378,448 | 32,680 | 13,448 | 34 | 8 |
| Shift that ring by six ticks of velocity | 260 | 409,656 | 32,680 | 12,608 | 35 | 10 |

Both prefetch policies protect the visible cells first. Neither needed a fallback in the first 12 ticks of reversal or at the landing announced by a second source 16 ticks ahead. At tick 296 an unannounced cut also corrupts the central instrument's first texture read. All three streaming cases rejected it, retried and delivered full visible detail by tick 305. The ring used 31,208 fewer bytes than the velocity lead for one fewer fallback on this trace. Test other travel speeds and IO distributions before adopting a predictor. The test rejects omitted and duplicate submissions, stale textures and mixed detail. It checks every published page byte against the reference.

### RMS1 replay packet

Version 2 of the ring trace is 963,892 bytes, SHA-256 `170ff6f8cd4db0012032779e1aad4cf8191325e490da77c89dd0491498aff371`. All fields are little-endian 32-bit words. Only cell indices are signed. Each CRC is IEEE CRC-32 of the payload bytes alone.

1. Header `[0x31534D52, 2, 328 ticks, 18 dynamic slots, 177 objects, 6 upload limit]`.
2. Permanent pairs in object order. Each record contains `[slot, object, meshWords, mapSide, meshCRC, mapCRC]`, then the mesh and `mapSide²` RGBA8 texels. Slots start at 18. Meshes contain unindexed XYZ triangles in millimetres. Each coarse mesh has 18 words and one texel.
3. For each tick read `[tick, uploadCount, drawCount]`. Apply every `[slot, object, kind, words, CRC]` upload followed by its payload. Kind 0 is a mesh of up to 468 words. Kind 1 is a square texture with side 8, 16, 24 or 32. Each draw is `[object, meshSlot, mapSlot, cellX, cellZ]`. Object IDs start at zero. Expect 233 committed uploads, 639 fine draws and 34 fallback draws. Failed and stale requests never publish.
4. Full detail pairs in the same format as the permanent records start at slot 195. For an exact device control, render from these immutable pairs for the fine draws and from the permanent pairs for the fallback draws. A separate all-fine comparison measures the cost in detail during loading.

### Verify

Configure the engine with `BUILD_TESTING=ON` and `RAYSYNAPSE_BUILD_EDITOR=ON`, then build and run CTest. The [coordinate tests](../../raysynapse/world/coordinates-tests.cpp) and [document tests](../../raysynapse/editor/world-tests.cpp) accept `--benchmark` for warmed CPU measurements. [Residency tests](../../raysynapse/world/residency-tests.cpp) exercise request retirement and capacity. These tests run without a graphics device. Check each integration separately with stationary and moving views, boundaries in both directions, a teleport, pending reads, unload, redo, restart and malformed saves.

Save and import remain explicit operations. The writer emits the ordered version 1 records into a single output stream. The reader constructs an isolated candidate before publishing edits. Preserve the previous file until a complete temporary write and replacement succeed. Large files can exceed an interactive frame. Keep disk operations off frame-critical work, and do not read and mutate a live document concurrently. The large-document replay covers native and Wasm controls.

## Terrain

Guide: [Heightfield terrain](../terrain.md). See also the [technical notes](measurements.md#terrain-202).

**Measured cost.** Drawing the 1 km heightfield adds 0.07–0.27 ms at 1672 × 941 with four cascades on the RTX 4090 ([how this was measured](measurements.md#terrain-164)). A 64 × 64 edit of the 1 km test terrain marks 3 chunks: 0.22 MiB. In the CPU test a 6 × 5 edit marks the 4 chunks that change. A repeat `setTerrainLayers` upload took 11.7 ms on D3D12, most of a 60 Hz frame.

### Level of detail and its error limit

The grid is split into a quadtree of chunks. A chunk at level 0 has one vertex per sample. Each level up doubles the step, so every chunk has the same `(chunk + 1)²` vertices. `update` starts from the root and splits the chunk whose projected error is largest until every drawn chunk is within `pixelError` or the slots run out. A chunk's error is the largest vertical distance between its mesh and the finest surface under it, in metres. Its projected error is that distance times the view height over `2 tan(fovY / 2)`, divided by the distance from the eye to the chunk's box, in pixels. For a parallel lens it is the view height over `orthoHeight`.

The whole terrain is always covered, also behind the camera, so the sun still has casters there. If the slots run out first, `TerrainCost::limited` is true and the worst projected error is in `TerrainCost::worstError`.

Neighbouring chunks at different levels meet with a crack along their shared edge. Each chunk hangs a **skirt** below its edges, deep enough to reach the lowest level's surface there plus one of its cells. A skirt lies under the ground, inside the solid hill, so it fills the gap without changing the silhouette or the shadows. The skirt's triangles face both ways, so the material must be opaque and single-sided: a blended or double-sided material is refused by name. The skirts are a fifth of each chunk's triangles: 512 of 2,560 at the default chunk. Facing them one way only would save half of that, but draw order then decides more seam pixels: up to 12 in a frame instead of 1 in the kit-check flight.

Vertex normals come from the finest heights at every level, so two chunks of different levels give their shared vertices the same normal and the light does not step along their border. A coarse chunk's normals still interpolate across its large triangles.

A chunk changes level at once, without morphing. With the default 2 px limit a ridge's silhouette moves by at most about 2 px when the camera crosses a level border.

**One cut for every view.** `update` chooses the chunks for one camera. A second view drawn in the same frame, such as a render target with another camera, a mirror or a minimap, draws the chunks chosen for that camera. Far from it, the second view can show up to `pixelError` pixels of error times the ratio of the distances.

### Queries

- `height(x, z)` returns the drawn finest surface's height in metres at a world position, or nothing outside the grid. It interpolates on the same two triangles per cell as the mesh, split along the diagonal from (c, r) to (c + 1, r + 1), so a character stands exactly on what is drawn. Bilinear interpolation would differ by up to 3 cm on the test hills.
- `normal(x, z)` returns the drawn finest surface's unit normal, interpolated like the vertex normals.
- `raycast(ray)` walks the cells along the ray and returns the nearest hit on the finest surface within `Ray::distance`: distance in metres, position and normal.

The queries (`height`, `normal`, `raycast`) only read. `update`, `edit` and `paint` write.

### Edits

`edit` and `paint` recompute the chunk errors in the rectangle and mark every drawn chunk whose vertices change: vertices on the edited samples, normals one sample around, and skirts whose edge lies within a cell of an edited sample of each level. The next `sync` sends only those chunks.

### Memory and input

Slot geometry, `slots × (chunkVertices × 64 B + chunkIndices × 4 B)`, is capped at 128 MiB (`Terrain::maxSlotBytes`) so it fits a WebGPU storage binding beside the rest of the scene. The slots are the smaller of `chunks` and the number of chunks the grid has. The CPU side is bounded by the grid: at most 4 B a sample of heights, under 2 B a sample of chunk tables at `chunk = 8`, and 10.7 B a sample of weights when given, so the largest grid takes about 1.1 GiB with weights. Each rewritten chunk is 78,144 bytes at the default chunk of 32 quads.

Spans in `Heights` are read only during the constructor. Another input error: `Terrain Heights::weights has 16380 bytes; RGBA8 at one texel a sample needs 4 * columns * rows = 16384`. An empty grid is valid: it draws nothing and every query misses.

The terrain is placed by `Heights::origin` alone. A rotated or scaled terrain is refused: `TerrainScene::update` and `TerrainScene::sync` throw if a chunk node's transform is not the identity, and `TerrainModel::update` throws if its Stage copy was moved. Every bound the terrain reports, every query and every drawn vertex is in world metres.

**The material.** It must be opaque and single-sided. The constructors check it. A Stage caller who later edits the model's material through `stage.materials(model)` is not checked again. A host shader's `materialVertex` displacement moves the drawn ground away from what `height`, `normal` and `raycast` answer: do not displace terrain, or move your characters by the same function.

### Layers in detail

The engine's terrain program samples the weight map as a texture, so a 1 m path keeps its width and contrast however coarse the chunk under it is. [Kit-check](../../examples/kit-check/layers.hpp) has a courtyard set of paving, gravel, moss and sand.

- **Maps.** Each kind (base colour, normal, ORM) goes into one texture array of four layers, so every layer has a map of that kind or none does, and those maps share size, mip count and format. A mismatch is refused naming both layers, what each is and what to change. Sources go through the same format check and transcoder as scene textures: RGBA8 and the device's native block formats as they are, UASTC transcoded on upload with `RAYSYNAPSE_BASIS_TRANSCODER`. Without the transcoder a UASTC layer is refused before any texture is made, naming the option. The checks ran uncompressed layers only; no UASTC layer has been drawn yet. Normal and ORM maps must be linear. A kind no layer has draws white or flat.
- **Factors.** Base colour, roughness, metallic, normal scale and `Material::wetting` apply as on a mesh, and the ORM map is occlusion, roughness and metallic in red, green and blue. Blending, double sides, cutoff, emission, clear coat, `reflection`, `unlit`, `shader`, `displacement` and `lobes` are refused naming the layer and the field. The terrain material's own maps and factors are not used, and nor is the vertex colour.
- **Weights.** The four channels are normalized per pixel; where all are zero layer 0 shows. Weights are read with bilinear filtering between samples, a texel a sample. A terrain without weights is refused. The weight map may be at most 8,192 samples a side.
- **Coordinates.** Texture coordinates are metres from the terrain's corner over the layer's `tiling`, the same as `Vertex::uv` with `TerrainSettings::tiling`: the stock surface with the same maps and tiling draws the same ground. Maps are projected straight down, so on a slope of angle θ they stretch by 1 / cos θ along the fall line: 1.15 at 30°, 1.41 at 45°, 2 at 60°. Hills' rock bands show it on its steepest faces. Triplanar mapping would take three times the samples and is not provided.
- **Repetition.** Each layer repeats every `tiling` metres. Hiding the repeat (stochastic tiling, macro variation) is not provided; blend layers of different tilings or paint variation into the weights, and pick tilings and textures that hide it.
- **Depth.** Layers change no depth or coverage. Shadow pages and cascades draw the terrain's depth as it is, and the sun map and the camera pass read the layers for colour and normals.
- **Lifetime.** `setTerrainLayers` copies every map and the weights, then waits for the upload on D3D12. Calling it again replaces that material's layers. A new `Pipeline` starts without them. Until it is called the material draws white.
- **Other effects.** With ambient occlusion layered ground gets no contact shade; stock-material terrain does; terrain still occludes other objects. `Effects::filterNormals` softens fine layer normals as on the stock surface, but the extra pass that averages sun highlights inside a pixel runs on the stock surface only, as for any [host shader](../shaders.md).

On WebGPU the layered camera layout uses three groups, eleven sampled textures and four fragment storage buffers. Shadow pages add one texture and one storage buffer. Occlusion adds a storage buffer. The photometric raster camera also binds one reflection texture or a placeholder. If the device limit check fails, use a stock material.

**Vertex-colour fallback.** The automated test visualises weights with an unlit material. It does not compile the illustrative host shader in the guide. The weights are divided by 255 into each vertex's colour. A chunk at level L carries the weights filtered over 2^L samples: a 1 m path keeps only about half its contrast at 60 m in the kit-check flight and fades further away.

### What a new pass must do to draw layers

The program is a [host surface shader](../shaders.md) staged under the reserved name `terrain_layers`, so it runs wherever a host shader runs: the camera pass at 1 or 4 samples, the sun map and the shadow page and cascade casters. A pass that draws terrain with layers must:

1. Use the host shader's programs for draws whose material selects `terrain_layers`, split by `detail::splitShaders` as the existing passes are.
2. Before each run of one material, bind that material's layers: on WebGPU bind group 2 (`TerrainLayerSet::group(material)`) with a pipeline layout of its own group 0, the material layout and `TerrainLayerSet::layout`; on D3D12 point the `MAPS` root table (t10 to t14) at `TerrainLayerSet::first(material)` in the heap the pass uses.
3. On D3D12, if the pass uses its own descriptor heap, write the layer views into its reserved prefix with `TerrainLayerSet::views`, again after every `setTerrainLayers`.
4. Depth-only passes need nothing: the page program compiles without the layer resources.
5. After each run, give bind group 2 and the `MAPS` table back to the pass's own binding, or have each program bind its own before its draws. On WebGPU each lobed draw binds its maps in group 2. Binding 18 in group 0 holds the scene copy. On D3D12 the camera and transmissive passes restore the scene copy after layered runs. Run `kit-check --lobes` in both draw orders.

### What it does not do, and why

- **Holes.** Not supported. Cover an entrance with a mesh or lower the ground under it.
- **Streaming from disk.** For a world larger than memory, split it into regions and stream each region's heights yourself; give each region its own `Terrain` and `TerrainScene`, and place neighbouring regions so they share their border samples. Their skirts then also cover the seam between regions. [MeshStream](../streaming.md) suits replaceable meshes on top of the ground; the terrain does not write into its pages.
- **Ray tracing, `Quality::computeBend` and `Quality::materialMaps`.** The chunks change through scene edits, which a Pipeline with any of them does not take.
- **Forward Device.** `gpu::Device` has no `edit` and would keep the chunks of its first upload. `TerrainScene::sync` does not compile for it: `render::TerrainDevice<gpu::Device>` is false.
- **Sun cascades under a low sun.** The cascade receiver compares each sample with the receiver's own depth where the receiver's plane falls away from the light. Without this comparison, cascades draw dark specks along triangle creases on curved ground under a low sun, and the terrain's coarse chunks show about three times more than a fine mesh. Kit check's `--terrain` step finds 1, 0 and 1 of 27,933 deep-lit pixels dark in its fixed, 4× and Stage modes, and 63, 44 and 63 without the comparison, on D3D12 and WebGPU. A few specks remain on curved ground in general ([sun shadow limits](../sun-shadows.md#limits)). Hills uses cascades on Medium and High.

## Level of detail

Guide: [Draw distant meshes with fewer triangles](../lod.md).

**Generation.** Generation collapses edges in order of [quadric error](https://www.cs.cmu.edu/~garland/Papers/quadrics.pdf) and reuses existing vertices, so attributes are never averaged. Extra planes hold borders, seams and material boundaries in place. A collapse is rejected if it changes topology, turns a face too far, folds UVs or empties a section. Triangles with two corners at the same position appear only in level 0.

**Measuring the error.** After each level, the code measures the distance from every original position to nearby simplified faces. When at most one position in fifty strays past the limit, it restores the previous level, holds the faces around those positions still and tries again, so a few thin parts do not stop the rest of a mesh. When more stray, or holding them blocks the level, it retries up to twice with a tighter cost limit before giving up. The [tests](../../raysynapse/render/lod-tests.cpp) compare that error with an exhaustive search and cross the level boundaries in both directions.

**Models on a stage.** The importer simplifies each static mesh with [meshoptimizer](https://github.com/zeux/meshoptimizer), over the same vertices, and measures each version from the one before. Changes of normal, UV and colour count as distance, so creases and seams last longer. The versions travel in an optional `LODS` chunk of the model file, which older readers skip.

**Animated models.** The simplifier also sees each vertex in seven poses of the skeleton, and the stored error is measured in them. The stage multiplies it by the largest stretch of the joints. [More](virtual-characters.md#the-importer-the-reader-and-the-detail-levels).

Each frame the stage's policy turns the error into pixels at the nearest point of the copy's bounding sphere and names a triangle range in `DrawStyle`. `Renderer` collects these ranges in `FramePacket::ranges`, and only the raster passes read them. The scene keeps its draws, so probes and ray tracing never see a version change. A copy refines at once and coarsens when the error falls a quarter below the limit, so a small movement does not switch back and forth.

**Models in shadows.** The policy also hands `DrawStyle::levels` to the shadow pages. Each page measures the error in its own texels and draws the simplest version below the limit. A texel of a far cascade covers centimetres, so most casters there need few triangles. The choice depends on the page and the caster alone. A camera that switches a version therefore redraws no shadow.

[Measurements](../progress.md#draw-simpler-versions-of-distant-models) and [the dense scene](dense-scenes.md).

## Virtual geometry

Guide: [Draw scanned and sculpted models](../virtual-geometry.md).

**Clusters and groups.** The [importer](../../raysynapse/assets/clusters.mjs) cuts a mesh into clusters of at most 128 triangles. About 16 neighbours form a group. It simplifies the group to half its triangles, holds the border in place and cuts the result into new clusters, which join new groups, until little is left. An import makes them for a mesh from 10,000 triangles, where they begin to pay, and from 1,000 for one made of loose leaves. A cluster draws while its own error is small enough on screen and that of the simplified group is not. All clusters of a group share that second number, so a group changes over as a whole and always fits its neighbours.

**Normals.** A corner of a simplified cluster gets the mean of the normals it stands for. On a rough surface that mean is short. Stretched to length one it leans too far, and the joints of a distant brick wall gain half their contrast again. The importer instead keeps the lean and adds what is missing along the surface around the corner. The next step starts from the short mean.

**Leaves.** A mesh of many small loose pieces cannot get simpler edge by edge. A leaf shrinks to nothing and the crown goes bald. When the pieces of a group average fewer than 24 triangles, the importer drops whole pieces and grows the ones that stay, up to twice their size, until they cover the area that all of them did. A crowd of leaves hides what each of them loses, so their error counts half as much as that of a surface.

**In the file.** The clusters travel in an optional `CLUS` chunk that older readers skip, as a tree of records and [pages](../../raysynapse/render/clusters.hpp) of 128 KB. A cluster holds its own vertices in 28 bytes each. Positions are steps on one grid for the whole mesh, so a corner that two clusters share has the same place in both. A group lies in one page.

**One walk for every view.** [The passes](../../raysynapse/device/shaders/clusters.slang) start from a list of objects for the camera and for each shadow page that changes. Each step reads the records of the last one, leaves out what is outside the view, hidden or fine enough already, and adds their children. The number of steps is the depth of the deepest tree. Pages measure the error in their own texels. The walk runs in up to seven turns. Pages that need many triangles share up to six of them, each with the whole list to itself, and the picture has the last one.

**Hidden pieces.** The first round tests against the depth of the last frame, from where things stood then. What passes draws its depth. That depth becomes a pyramid in which every number is the farthest depth of a square, and the second round tests what the first left out. So something that comes into view is there in the same frame. After a cut the first round takes everything in view.

**When the second round rests.** A browser pays for every pass and every indirect draw, also for those with nothing to do. So it goes without the depth, the pyramid and the second round where hardly anything is hidden: where the last look held back less than one cluster for every 1,024 pixels. The first round then takes everything in view, as after a cut, so the picture is the same and nothing can be missing. Two of sixteen frames look all the same, because the first of them only leaves a depth for the other. Something hidden in that one brings the second round back. So does a cut, and a frame that draws more clusters than the last look left, by as many as would pay for a look. A quick turn from the open to a wall therefore does not draw what stands behind it until the next look. A look also draws the depth of everything without clusters first, so that the light runs only on what shows. Their triangles in view count in the same way. The processor knows them before it records the frame, so that frame looks already. While pieces stream, every frame looks. A frame without a look would ask for hidden pieces too, and where memory is short they would keep out what shows. A view of nothing but bodies always has one round, on both players, because nothing hides a body yet. Direct3D 12 otherwise always looks.

**Triangles that show nothing.** Before it writes a triangle, the pass moves its corners to the grid of 1/256 pixel that the card uses and leaves it out if it faces away, lies outside the view or passes between all samples. Over the roofs of the scan that takes 9.4 million triangles to 2.5 without changing a pixel.

**One draw for each material.** The passes write the corners of all chosen triangles into one index buffer, sorted by material and view, and fill in the arguments of the draws. An index holds the number of the cluster and of the corner. The vertex program reads the vertex from a buffer and then goes on as for any other mesh, so every opaque material, fog, probes and reflections work unchanged. The clusters of one material take one indirect draw, however many objects there are.

**Wind.** A shader with `materialVertex` gets a second pair of vertex programs that read clusters. `Material::displacement` widens every sphere that the walk tests, so nothing leaves the list because it moved, and such triangles skip the test above. The last position comes from the same function with the last time, which gives motion to the resolve.

**Baked light.** A corner of a cluster does not know which vertex it came from, so the cluster programs for the camera give every corner a neutral value. `raysynapse_stage_baked_light` builds those variants, `baked-cluster-scene-vs` and one for each host shader that moves vertices. What a draw adds, `DrawStyle::baked` and its lean, lies in the instance and reaches the pixels as ever. A draw with another value in `Scene::baked` keeps its triangles. [`BakedDraws`](../../raysynapse/device/baked-draws.hpp) finds those draws. It looks through the vertices of a mesh when the first of its copies draws, keeps the answer for all of them, and looks again after an edit that lists one of its vertices, its indices or the draw. Shadow pages read no baked light and need no variant.

**Bodies.** A cluster of an animated model keeps the joints and weights of its corners, and the tree keeps the joints of every record. Each frame sends the matrices of the bodies in view, those of this frame and of the last, behind the list of objects. Those of a body that only casts a shadow into view go with them. That is 96 bytes a joint. They have room for 262,144 joints there. The draws of a view fill it in their own order, so that the camera never decides who fits. A corner is posed where it is read: once for the index pass and again in the vertex program, with the same steps as [the skinning pass](#skinning). A corner that follows several joints lies between the places to which each of them would take it. So the walk moves a sphere by every joint it follows, and leaves it out only if all places lie behind one side of the view. Its error counts as much as the joint that stretches it most. Nothing hides a body yet. [The plan](virtual-characters.md).

**Shadows of bodies.** Where the bodies in view come from clusters, the shadow pages take bodies from clusters too. They allow a quarter of the error of a still model there, half a texel. A coarser caster bulges out of its own body and leaves [dark dashes on cloth](virtual-characters.md#dark-dashes-on-cloth). No vertex of such a body is posed at all, and [most of the time that this saves](virtual-characters.md#shadows-from-clusters) comes from there. `Pipeline::prepareGeometryPages` adds the matrices of every body in a page that changes to the list of the camera, before the one copy of the frame. So a body behind the camera casts the pose of this very frame. A part whose material has holes reads its mask there, as in the camera. Traced shadows, `DiffuseLight::enhanced`, the views of render targets, layer inspection and `Scene::thin` read the vertices of every body. They are there then, so the simpler versions cast. `virtualGeometry().reason` counts the shadows that come from triangles and names the first cause.

**When bodies come from clusters.** The passes that pick clusters cost about the same for one body as for many. So `Pipeline::prepareGeometry` decides once a frame for each view. It takes clusters where a still model in view needs those passes anyway, and for a body that streams its pieces. Else it counts the triangles that the simpler versions of the bodies in view would draw. From [a measured number](virtual-characters.md#clusters-or-simpler-versions) on, a smaller one in a browser, it takes clusters. It goes back after 60 frames below seven tenths of that. In the first frame with clusters the simpler versions draw once more, while the matrices of that frame are kept. The next frame then knows how every joint moved.

**Before they come from clusters.** While simpler versions draw, the pieces of a body stay in main memory. Once a view wants them they go to the card in portions of about 8 MB a frame, and the view changes over when all pieces of all bodies in it are there. On Direct3D 12 the memory for the lists comes over the same frames: the tree and the pool first, then the longest list, then the rest. After a cut nothing is spread. A body that joins later draws its simpler version until then. A browser starts the programs when a view first wants clusters and compiles them in the background. Until then nothing is on the card. `virtualGeometry().reason` names each of these cases.

**When memory is short.** On Direct3D 12 the buffers of the lists, the pieces, the depth pyramid and [occlusion culling](#culling) are made before the command list of a frame opens, since a list that cannot be closed ends the pipeline. If one does not fit, detail levels draw, or every object without a test, and the state says so. [One rule](../../raysynapse/device/passes/visibility.hpp) decides on every backend when to ask again: after 300 views, or at once when the scene is edited. Until then no view allocates or waits for the queue on its account. It holds for clusters, occlusion culling and the memory of traced shadows. Longer lists that do not fit are left out, and the picture gets coarser. But every object needs a place in the first queue of a view. If the lists cannot get long enough for the objects in view, detail levels draw the view. In shadow pages they draw the objects that are left over. The store asks before its pool grows for pieces that a view looked for. Without memory for that they stay away, as in a full pool, and coarser ones draw. A lost device is no lack of memory and is passed on.

**In a browser** a failed allocation still returns a buffer. Using it invalidates a frame. [Each buffer](../../raysynapse/device/rhi/asked.hpp) for clusters, the depth pyramid or occlusion culling waits for the browser to confirm that it has memory. The first requests go out while the shaders compile. Detail levels draw meanwhile. When a list grows, its old buffer stays in use until the replacement arrives. A model that cannot fit as a whole keeps its detail levels. The browser remembers a refusal. When the shared rule says so, the renderer forgets it and asks again.

The counters and the six readback buffers of each view start large enough for a full pool. Each takes 0.25 MB for a 256 MB pool. This keeps requests for finer pieces working when the pool grows. On resize the depth pyramid asks for half as much space again and keeps it when the window shrinks. Until it fits, the renderer skips the test for hidden objects.

**When a list is too short.** The round starts again with more error, up to twice in a frame, and up to three times for a picture and for shadows with finer detail than `stage.detail(1)`. Shadows take it first, up to three times what was asked, because a coarser one would darken the surface that casts it. Then the picture does, up to three times. Only a frame that needs still more, such as the first after a cut, draws coarser shadows, and the next frames replace them. So a walk through a scan, which redraws many shadows, does not cost the picture its detail. A second round that does not fit walks down from the whole models again, because the first one kept nothing coarser for what it found hidden. For that frame it also draws what is there already. The next frame starts with the error that fits.

**A picture without holes.** Before the frame the processor adds up the most that each model in view can need at its distance. From that it finds the error with which everything is sure to fit, mostly several times what is needed. The last try takes exactly this error, and no try takes more. The tries before it guess, so a picture that they can fit keeps its detail. If a picture begins with the sure error or a larger one, nothing can run over. Then it has no further tries, and a browser saves the empty passes. The second round of a picture is sure of only the quarter of the lists that the first one leaves, so its last try takes a larger error. Where the first round took at most a quarter, as behind a wall that has just gone, the error of the first round is enough.

Sometimes no error is known to fit: around an eye that stands inside a model, and for animated bodies, which joints may stretch to any size. There the last try takes the simplest version of everything, and each object claims the room for that in the lists before the frame. The lists grow for it. Objects that still find no room draw their detail levels, and `reason` says so in the same frame. One case is left: more objects than a quarter of the lists holds, and lists that cannot get longer. Something that was hidden the frame before can then be missing for a frame, and `full` says so when the count comes back three frames later.

The search for the sure error runs in every frame whose lists might be too short. Objects of one model that need the same with each error it tries count as one group. With more than 768 groups it would take the processor too long, so the last try is the simplest version there too.

A last try that guesses, with the square of what seems to be missing, can fail in both directions. With too small an error [whole models are missing](../progress.md#a-crowd-without-holes) in the first frames of a crowd. Where the first round has filled every list, the second one sees a shortage a thousand times too large, and with the square of that it draws shards.

**Shadow pages that run over.** With finer detail than `stage.detail(1)` the third try of shadows takes the square of what seems to be missing. Two were not always enough there, because the finest pieces stay the finest ones while the error grows. A shadow page drawn that way is noted and drawn again once there is room, because it would stay coarse for as long as nothing in it moves. The same happens when the count of a frame never comes back. What a page took tells how much error its next draw begins with. That is too little when the page was drawn again soon and [left casters out](#casters-nobody-needs). Its next whole draw then needs one of the tries. If even the last try is not enough, a part of the page is missing, and `full` stays true for as long as such a page is there. The page is drawn again and begins with twice the error that it ended with, until all of it fits. It has a turn of its own then, so that no other page gets coarser with it. Once it takes little of its list, or the lists have grown, it comes back to its detail in a few draws. No page begins with more than 65,536 times the error asked for. One with a hole even there is drawn again every 300 frames. When another page takes over its place, that one begins afresh. A browser makes its lists after the shadow pages of the first frame are planned, so that plan counts on the shortest lists there can be.

**Streaming.** The pages are in order from coarse to fine. Those with nothing coarser hold the simplest version of the whole model and stay in the pack, with the tree. The others lie in the [`.pages` file](../../raysynapse/assets/cluster-pack.mjs), and the pack has a checksum of each. The walk knows the whole tree. Where it wants a group whose page is away, it draws the coarser clusters and notes the error that shows without the page. The notes of a frame come back with its counts. The [store](../../raysynapse/device/clusters.hpp) then reads the pages with the largest error first, at most 64 at a time, and puts about 8 MB a frame on the card. A page goes in after all pages with its coarser versions and leaves before them, so there is always something to draw and a group still changes over as a whole. When the room is full, a page that no frame wanted for a while gives way first, and then the one with the smallest error. Pages with less error than the first one that found no room are not read at all. The same store feeds a model that is whole in memory but larger than the room on the card.

**Shadows of something that streams.** A shadow page is drawn once and kept. One that wanted a page and drew something coarser is noted and drawn again when no page has arrived for a few frames, or after 30 frames at the latest. Without that, the shadows of the first second would stay coarse.

**Reads that fail.** What arrives is checked against its checksum and its own numbers before it goes to the card, so a file from another import cannot lead a shader outside its page. A failed page is tried again after 60 frames, and after twice as many each time. Natively a [thread](../../raysynapse/assets/pages.cpp) reads the file. A browser asks the server for ranges of bytes. If the server only sends whole files, the first answer is kept and serves every later read.

**Memory.** The store starts small and grows by half as models arrive, up to `Quality::virtualGeometry`. The lists begin with room for a million triangles and grow with the detail in the scene, up to 16 million.

**Cluster selection.** [One class](../../raysynapse/device/passes/clusters.hpp) runs the same programs over the same lists on every backend. A browser turns the read of an atomic number into a write on Direct3D. With thousands of threads reading one counter, picking took five times longer there. The threads now read a plain copy. D3D12 makes the programs with the pipeline, which takes 35 ms. Vulkan makes them for the first view that has a model with clusters. A browser needs up to half a second, so a scene that starts without clusters does not wait. The first model that has some starts the compiler in the background, and detail levels draw until it is done. The shadow pages they filled are then drawn once more.

**The fallback.** The stage names a cluster mesh and a detail level for every part. A pipeline without the feature draws the level. A pipeline with it takes a draw out of the ordinary list only if its mesh is on the graphics card and nothing about the draw is in the way.

### Images that stream

**What stays.** The importer keeps the mip levels of an image from 128 texels down in the pack and puts the larger ones into the same `.pages` file, one read for each level. A required [`MIPS` chunk](../../raysynapse/assets/mips.mjs) says where they are. A lobe map stays whole, because a browser joins several of them into one texture.

**What a view needs.** A sampler takes the level with about one texel for a pixel. The stage works that out on the processor, as Unreal does. At import time of a model it measures how densely each part wears its images: texels of a unit image for each unit of length, along the direction in which the surface stretches the image most. A quarter of the area may be denser than the value it keeps. For each draw it then takes the nearest point of the box to the eye, projects one unit of length there and divides. Every draw gets its turn once in eight frames. The largest demand of a round counts, and the finer level at once but the coarser one only after a quarter more distance.

**What fits.** Levels stay until something else needs their room. When the demand is larger than the room, images that nobody asks for give up levels first, then those out of view, then the largest in view, one level at a time. An image drops levels only in the frame that needs the bytes, so a cut to another place does not send dozens of images at once.

**How they get there.** The [stage](../../raysynapse/stage/images.hpp) asks for up to 64 MiB of reads, the coarsest missing level of each image first. A frame puts 8 MiB on the graphics card, or one larger image. The texture is made again with its new first level, so no sampler needs a limit. It goes into the memory of one that was replaced before, because new memory can take Windows 40 ms and a browser 100. The shadows of cut-out leaves are drawn once more. Nothing else restarts: the edit has a [flag of its own](../../raysynapse/render/scene.hpp), `SceneEdit::levelsOnly`.

**When something is too large.** No image grows past what the device takes along a side or past `Budget::editBytes`. If the device still refuses an edit, the images go back to their small levels, the last picture stays, and the level is asked for again after 60 frames, then after twice as many. A level that fails to load holds up only its own image.

**Universal blocks.** `--textures compressed` stores UASTC, which every device can convert. That takes 10 ms for each MiB, too long for a frame. The file therefore has the same levels as BC7 blocks too, and a desktop card reads those. Other devices convert 128 KiB a frame.

[Measurements](../progress.md#draw-scanned-models-and-forests-from-clusters), [streaming](../progress.md#read-the-detail-of-a-model-while-you-play) and [the comparison with Unreal](dense-scenes.md).

## Culling

Guide: [Skip what the camera cannot see](../culling.md).

**Hidden objects.** The processor first draws the depth of what showed in the last frame that the graphics card has finished. That depth becomes a [pyramid](../../raysynapse/device/shaders/depth-pyramid.slang) in which every number is the farthest depth of a square. A [compute pass](../../raysynapse/device/shaders/hidden.slang) tests the box of every object against it. The second depth pass draws the objects that show and were not in the first. Everything after that takes both. Something that comes into view is therefore there in the same frame, and a wrong guess about the last frame costs time and never changes the picture.

**The draws keep their order.** The renderer joins copies of a mesh that follow each other into one draw. An object number for each copy comes from a vertex buffer, so a draw can leave out some copies and keep the rest in order. Two surfaces at the same depth then come out as they do without the test. A run in which everything showed last time is an ordinary draw. Of the others the processor lists the copies for the first round, because it knows what showed. Only the draws after the test take their number of copies from the graphics card. In a browser every such draw has a cost of its own, even for no copies.

**A view that gains nothing rests.** On Direct3D 12 the pyramid and the test cost about as much as a triangle for every two pixels. In a browser they cost at least as much as two for each pixel, because it pays for every indirect draw of the second round, even for an empty one. Where the last test found fewer triangles to leave out, the next seven frames draw without it. That is safe because the picture is the same either way. Beside virtual geometry the pyramid is there already. So on Direct3D 12 such a view tests in every frame, and in a browser it follows the same rule as any other.

**On Direct3D 12** the barriers that hand the lists to the draws come last. With a copy between them and the draws, a GeForce RTX 4090 with driver 616.92 drew the lists of the frame before.

**The box test.** Shears, mirrors, moving nodes and orthographic cameras use the exact box corners. The test uses the zero-to-one clip depth of D3D12 and WebGPU. It culls a box that lies wholly between the camera and the near plane, for perspective and orthographic views. A box within a small rounding margin of any clip plane is kept.

**What the cull probe covers.** [Cull probe](../../examples/cull-probe/probe.hpp) alternates a dense view with a nearly empty one and covers moving, sheared, merged and transparent draws. The probe works out the path from the same capability check and planner as the device. The browser page also compares it with the fallback message from the device. The kept counts are calculated on the CPU, not read from the GPU.

**CPU tests.** The [CPU tests](../../raysynapse/device/cull-tests.cpp) cover the shared test, command layout and fallback without a GPU.

## Rain, snow and wet ground

Guide: [Rain, snow and wet ground](../rain-and-snow.md).

**A function of time.** Nothing falls from frame to frame. The space around the camera is filled with boxes that repeat, and each drop has its place in its box from a hash. Its fall and the way that the wind has carried the air since the start are added to it, in double precision and wrapped at the size of the box before they go to the graphics card. So nothing has to be stored, a pause stops every drop where it is, and wind that changes never makes one jump. A schedule knows the integral of its wind exactly.

**Two ways to see the same rain.** Up to about four metres a drop is a streak of its own. From there to 50 metres shells of cells around the camera draw one streak for many drops. Beyond them rain is an extinction in the air. Each way fades out as the next one comes in, and what the drops hide is taken out of the air near by, so the sum stays what the amount of rain asks for. Extinction follows from the rain by the measured law for the sizes of drops, and that of snow, haze, fog and dust is added to it. That is why visibility in metres means what it says.

**Rain that falls out of clouds is there once.** Rays through the clouds of an open sky also find what falls below them, from the eye to the clouds or to the surface in front. For a view with such rays the air leaves out as much rain and snow as the clouds carry, and keeps what they do not. The low tier has no such rays in front of land. There the air holds the rain, and the picture of a closed sky leaves it out. The light on the ground and `visibility` in the state are worked out from the full amount in both cases.

**How bright a streak is.** A drop is a small lens that shows nearly the whole half of the world behind it upside down. By the law of refraction, half of its face looks more than 25 degrees past what is right behind it, and only 6 per cent looks within 7 degrees. So its light is a mean over the picture around it with these shares, and over the sky for what lies outside the picture. In front of the sky it hides about what it adds and is hardly seen. In front of a dark wall it is as bright as the street around, and shows. The sun and the lamps come from the same lists as for surfaces, with a phase function that is strong toward the light. Thinner than a pixel, a streak keeps its light and loses its opacity in place of its width. Longer exposure makes it longer and fainter by the same factor.

**No history for drops.** They are drawn over the picture after the temporal filter and before exposure and tone. A drop is never where it was a frame ago, so a history would only smear it.

**Shelter.** A map of the heights of roofs and trees around the camera is drawn from above, tilted along the way that rain falls, 12.5 centimetres a texel. A drop below the height in its texel is not there. Only draws that cast shadows and have stood still for a while are in it, so it is drawn when the scene changes near the camera and not each frame. Squares of a metre hold the lowest and highest height for a quick answer over open ground, and a mask holds the soft edge on level ground, so that a pixel of the street reads it once. Below a roof and in the lee of a house that edge is up to two metres wide. Things lower than about two metres have an edge of their own. Rain wets the ground right up to the foot of a box, and a dry line there would make the box look as if it floated. So the middle of that edge lies 9 centimetres below what shelters, with any wind. Walls search for their edge.

**The ground.** Wetness, puddles and snow follow the weather by equations with a solution in closed form, so any length of time is one step. In the material water first fills the pores of a surface and darkens it, since light inside it is swallowed on more turns. Then a film closes over the pits and shines. Its roughness follows how far stones stand out of it, which breaks what it mirrors.

**What takes water.** `Material::wetting` says how many pores a surface has: none for `sealed` and the most for `porous`, at any roughness. With `automatic` roughness decides, from none at 0.5 to the most at 0.9. Metal has none. Water sinks in between leaves and blades of grass, so `foliage` gets only a little darker and carries neither film nor puddle. The colour of a surface is not used. Two bits of each draw carry the value. A terrain has one for each layer and mixes them by the layer weights, and a surface shader can set a mix.

**Hollows.** A puddle fills from a height. Most of it is smooth noise in world space over a few metres, with finer noise for ragged edges. The height within the material adds a little. A surface shader sets it as `s.height`, from 0 to 1. Without one it is 0.5, the middle. No brightness of a map counts as a height. Water runs off slopes: a puddle thins from a slope of two in a hundred and is gone at seven. Below a shelter there is less of it. Far away a pixel holds slopes and waves that look every way, and their spread is added to the roughness. Rings start where a hash of place and time says so.

**Snow** lies by the direction of the face, by shelter and by how much has fallen there. It ends in a line at the edge of a top. No snow hangs over the side. The map of shelter cannot place it: a texel of 12.5 centimetres is too coarse to tell a top from a lintel or a roof beside it, and the snow would come in blocks. Drifts of some centimetres over one to three metres come from smooth noise with an exact slope. They read nothing from memory. Their hollows get a little less light, since under a grey sky a slope alone hardly shows. Single crystals flash in the sun, at a density that follows the size of a pixel so that they do not shimmer far away.

**The light of a rainy day.** `weatherSky` closes the clouds and makes the layer thicker by 255 metres times the rain to the power of 0.83, on top of 1000, up to 15 kilometres. That curve was chosen from measured layers so that a white card in the open gets the light of real days: about 13,000 lux at half a millimetre an hour, 3,700 at ten and 1,300 at forty, with the sun 60 degrees high. Rain also takes light out of the beam of the sun and spreads it to all sides. That share is scaled by what the clouds let through, or the air in front of a dark layer would glow in the colour of a sun that nobody sees. The [check of the weather](../../examples/kit-check/weather.mjs) holds these numbers to a third of a stop.

**What the reflections of wet ground cost.** Whole streets mirror something once they are wet, so one pixel in each block of 2x2 traces a ray, another one with each frame. The others take what the nearest four blocks found, weighted by distance, by the angle between the two faces against the width of the cone, and by roughness. A pixel on another surface than the one that was chosen traces its own ray, and so does a puddle, which is too smooth to borrow. The rays of an 8x8 group are packed into its first threads. Four threads that shared one ray, each a quarter of its way, were slower. At `ReflectionQuality::high` every pixel traces, and only smooth water far away shares a ray between four. Without reconstruction over time the chosen pixel stays the same. In dry weather nothing of this changes.

**How deep an object is that a ray passes behind.** The depth of the picture has only the front of an object. A ray from the road below a car goes up behind that front. If it may not end there, it goes on to the bright road beyond, and a pale strip shines below the car. If it may always end there, each lamp post casts a wide dark band.

The trace therefore estimates the depth of each object that a ray passes behind, on dry and on wet ground alike. From the pixel it looks left, right, up and down in growing steps as long as the depth goes on, and takes the smaller of the width and the height. A narrow object such as a post counts as deep as it is wide. One that is large both ways counts as deep as `ScreenReflections::maxThickness`, with a smooth change between the two. A wide, thin sign therefore counts as too deep, and a lower value corrects it.

A ray that passes farther behind than the estimate goes on. One that finds nothing takes the room or the sky. At a flat angle a ray has to pass a surface by a small margin before it counts as a hit, because the stored depth belongs to one point of a whole pixel.

## Weather

Guide: [Add rain, snow, dust, fog and fire](../weather.md).

**What `make weather` checks.** The CPU [Renderer](../../raysynapse/render/README.md) builds every frame and the program checks that switches, fog, storage reuse and replay behave as expected.

## GPU particles

Guide: [GPU particles](../gpu-particles.md).

**The point source in detail.** In the example particles rise, drift and bounce. To reverse the wind, call `setMotion` with the same acceleration and restitution and a wind velocity of `{-1, 0, 0}`. The point integrator applies linear drag relative to the flow or wind velocity. The slot number, seed and tick determine random choices. Lowering the active slot limit never reduces the dispatched slot count either. The indirect arguments use zero first vertex and first instance.

**Migration from the earlier experiment.** Recompile host and kernels together. Remove the flake argument from `configure`, omit the wood flag and replace `variationHeat` with `velocityVariation` and your own `style`. Multiply the former emission multiplier by 7.5 to get the point rate. Set acceleration, wind, bounce and launch explicitly.

**The plan records.** Each generation uses five float4 records. The first carries the trigger, count, seed and next generation's first band. The next three hold launch velocity and radius, velocity variation and lifetime, then draw style. The fifth holds the current half-open band range and minimum incoming speed. The final leaf band has no outgoing rule. Triangle vertices start at record 45.

**Who owns a slot.** One invocation owns every slot in a family. Slot `band × roots + root` can only be written by that root. Visiting leaves first lets a child that expires this tick release its slot before another birth. Newly emitted children enter the same frame's sort at age zero. There is no global append race. A full branch drops the new birth even if another branch is empty.

**The tree.** For 129–32,768 triangles the host appends a preorder bounding volume hierarchy to the plan. Each node uses two float4 records. XYZ bound all descendant vertices. Low W points to the first node beyond this subtree. High W stores zero for an interior node or `8 × first + count` for a leaf of up to four triangles. Test the box swept by the centre expanded by the radius. A disjoint box skips its subtree. Equal contact times prefer the floor and then the original triangle ID stored in the first vertex's W component. The direct path through 128 triangles needs no tree. Both paths allow up to three contacts per tick.

**Pose pairs in the plan.** The CPU writes the end pose in the existing triangle slots and appends the start pose after the tree in the same sorted order. Each pose has three float4 records per triangle. For trees, refit leaf bounds over both poses, then merge internal bounds in reverse order. A fixed tree avoids repeated sorting but large deformations can make the bounds overlap. The managed batch retains a CPU copy. D3D12 also reuses up to three fenced upload buffers.

### Design checks · 18 December 2026

Translation uses the static sphere test in the receiver's frame. For unequal vertex motion the kernel finds the closest point on the moving triangle. Divide the gap between the sphere and the triangle by the largest closing speed of any vertex relative to the particle, projected onto the separating normal. Every point on the triangle has a weighted average of those velocities. This bounds how far the solver can advance while that separating plane remains clear, following [Tang, Kim and Manocha, §V](https://gamma-web.iacs.umd.edu/papers/documents/articles/2010/tang10.pdf#page=4). The same weights at impact give the local velocity for friction and restitution. The [C-IPC additive method](https://ipc-sim.github.io/C-IPC/file/paper.pdf#page=11) instead uses a displacement norm bound and thickness. It provides a useful comparison when motion is mostly tangential.

[Bullet](https://github.com/bulletphysics/bullet3/blob/master/src/BulletCollision/NarrowPhaseCollision/btContinuousConvexCollision.cpp#L131-L195) bounds projected velocity for rotating rigid bodies and checks for stalled progress. [Box2D 3.1.1](https://github.com/erincatto/box2d/blob/v3.1.1/src/distance.c#L1061-L1155) limits separating-axis iterations and distinguishes initial overlap. Here each deforming triangle gets at most 48 advances per sweep. A missing normal, exhaustion or loss of progress outside the contact tolerance stops this particle for the remaining tick and reports −2. The shader never generates a child for that unresolved event. The contact tolerance in metres is the greater of 5 × 10⁻⁸ and 0.000005 times the radius. At floating-point stagnation it rises to the greater of 2 × 10⁻⁷ and 0.001 times the radius. Treat grazing, nearly collapsed and initially overlapping poses as experimental. No mesh receives forces.

The tree uses [subtree skip connections](https://arxiv.org/pdf/2402.00665#page=2) and the overlap traversal used in [Bullet](https://github.com/bulletphysics/bullet3/blob/master/src/BulletCollision/BroadphaseCollision/btQuantizedBvh.cpp). The CPU median split bounds the depth, with strict leaf sizes as in [three-mesh-bvh](https://github.com/gkjohnson/three-mesh-bvh/blob/master/src/core/build/buildTree.js). Absolute jumps keep the shader free of traversal stacks. [Multi-BVH traversal](https://afra.dev/publications/Afra2013Stackless.pdf) supports alternative child orders with skip codes. A near-first order may reduce work for elongated sweeps. This implementation keeps input-order ties and checks every overlapping leaf.

The face, bounded edge and vertex tests follow [Fauerby's swept sphere](https://www.peroxide.dk/papers/collision/collision.pdf) and [Eberly's moving sphere and triangle](https://www.geometrictools.com/Documentation/IntersectionMovingSphereTriangle.pdf). The incoming quadratic root uses `c / (sqrt(b² − ac) − b)` for the polynomial `at² + 2bt + c` with negative b. This avoids subtracting two close values at the beginning of a sweep. Compare the finite edge checks in [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Collisions/collider.ts) and the [Jolt sphere cast](https://github.com/jrouwe/JoltPhysics/blob/master/Jolt/Physics/Collision/CastSphereVsTriangles.cpp). Jolt can use adjacency to suppress internal edges. This bounded triangle list has no adjacency. Inspect sliding across seams and near-tangent paths. Float rounding can still choose the wrong feature.

[Reeves's particle hierarchies](https://graphics.cs.cmu.edu/courses/15-869-F07/Papers/Reeves-1983-PSA.pdf#page=7) motivate a parent tree. [Unity GPU Events](https://docs.unity3d.com/Packages/com.unity.visualeffectgraph@17.0/manual/Events.html#gpu-events) connect triggers to a child's initialization. [Godot's particle shader](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/particles.glsl) claims a destination atomically. Fixed bands here give reproducible ownership under pressure. A dynamic alternative is [Blelloch's segmented allocation](https://www.cs.cmu.edu/~guyb/papers/Ble93.pdf#page=20) using a prefix scan of birth requests. Compare that approach when unused family slots and drops dominate. Preserve the same seeded replay and live-child protection controls.

### Lifetime curve layout

Pack each curve as 33 aligned float4 values, 528 bytes. Header X holds the key count as a float, followed by up to 16 pairs of float4 values. The first vector holds time and scale in XY. The second holds straight RGBA. Zero unused fields with the packer. A standalone D3D12 constant buffer occupies 768 bytes after rounding to 256-byte alignment.

The shader visits at most 16 keys in order. With a vertex shader the search repeats for every vertex. Compare a texture ramp when operating on many vertices or many curves. [Godot](https://github.com/godotengine/godot/blob/master/scene/resources/particle_process_material.cpp#L639-L647) samples colour and alpha textures over lifetime. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Particles/gpuParticleSystem.pure.ts#L753-L799) updates gradient textures in place for compatible edits. Direct keys avoid resampling narrow transitions into a fixed texture grid. Profile both options on your workload.

[Reeves](https://cgvr.cs.uni-bremen.de/teaching/vr_literatur/Reeves%20-%20Particle%20Systems.pdf#page=5) varies size, colour and transparency over time. [Krajcevski and Reppy](https://people.cs.uchicago.edu/~jhr/papers/2011/padl-particles.pdf#page=2) separate particle creation, evolution and rendering. The [Lab vertex stage](../../examples/particle-lab/sprite.slang) keeps these appearance changes in the draw. Test the same keys at the same age before comparing full images. The example's blend and display conversion are separate material choices.

### The Last Coal hooks

The example alone defines its launch strips, wood contact, flakes, sparks and cooling. It reads a scalar grid at binding 2. Its simplified cylinders omit split edges, grate and bowl, so fast particles can cross thin geometry.

### The sort

1. `particleStep` integrates slots and writes depth keys, or `particleKeys` computes keys alone. Both use 128 threads per group. Reject inactive slots and centres outside the depth interval. No horizontal or vertical frustum test is performed.
2. Run eight stable four-bit radix passes, least significant digit first. For each digit dispatch `particleHistogram` with B groups, `particlePrefix` with one, then `particleScatter` with B. Each group uses one invocation. A block owns up to 128 consecutive keys. The prefix kernel scans bucket counts in digit and block order. The scatter kernel preserves original order inside the block. Equal positive depths keep increasing slot IDs.
3. `particleIndirect` uses one invocation to locate the first invalid key. The first draw-count pairs at binding 4 now hold far-to-near keys and slot IDs.

The prefix is serial and the sorted path costs 26 dispatches including the step. Compare it against the dense path on hardware. No speedup is assumed.

### Verify the kernels

In an x64 Visual Studio developer PowerShell with Slang 2026.24 on PATH, run the following from the repository root. The [test](../../examples/last-coal/review/particles-tests.cpp) runs the CPU translation and depends on generated type names. Keep the header local.

```powershell
foreach ($kind in 'pool','motes') {
    $out = "out/particle-check/$kind"
    New-Item -ItemType Directory -Force $out | Out-Null
    $source = 'raysynapse/device/shaders/particles.slang'
    $defines = @()
    if ($kind -eq 'motes') {
        $source = 'examples/last-coal/motes.slang'
        $defines = @('/DTEST_MOTES=1')
    }
    $entries = @()
    foreach ($pass in 'particleStep','particleKeys','particleHistogram','particlePrefix','particleScatter','particleIndirect') {
        $entries += @('-entry', $pass, '-stage', 'compute')
        slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target dxil -profile sm_6_5 -o "$out/$pass.dxil"
        if ($LASTEXITCODE) { throw 'DXIL build failed' }
        slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target wgsl -DWEB=1 -o "$out/$pass.wgsl"
        if ($LASTEXITCODE) { throw 'WGSL build failed' }
    }
    slangc $source @entries -I . -matrix-layout-column-major -O2 -target cpp -o "$out/particles-cpu.hpp"
    if ($LASTEXITCODE) { throw 'CPU translation failed' }
    cl.exe /nologo /O2 /std:c++20 /EHsc @defines "/I$out" examples/last-coal/review/particles-tests.cpp "/Fo:$out/particles-tests.obj" "/Fe:$out/particles-tests.exe"
    if ($LASTEXITCODE) { throw 'Test build failed' }
    & "$out/particles-tests.exe"
    if ($LASTEXITCODE) { throw 'Particle tests failed' }
}
```

On 18 December 2026 both variants compiled to DXIL and WGSL. The generated CPU kernels matched a stable C++ reference at 0, 1, 127, 128, 129, 1,024 and 65,536 slots, including ties and reversed cameras. The point tests check an idle pool, arbitrary acceleration, custom vertex counts, unchanged style data and drain. Both variants test floor contact, reversed wind and flow drag. The example also checks wood contact, restart and cutoff. Its synthetic 2³ grid with 0.8 m/s upward velocity and 0.5 heat averaged 27.01 live sparks and 10.53 live flakes over ticks 61–240 across two runs.

Test the sorted path on each backend before depending on its timing, draw counts or visual result. Include interrupted emission, paused camera changes, transparent layers crossing smoke, overflow, depth contacts and matched disabled recovery. Compare native and browser motion against the [qualification guide](../qualification.md).

## Managed particles

Guide: [Draw GPU particles](../particle-batch.md).

**Queue order.** `run` submits to the device queue and queue order protects the shared state, so a draw submitted before the next `run` reads a consistent pool. Loading replaces the first tick. After `reset` the first step overwrites stale slots. On D3D12 steady playback waits for each slot's previous submission before reusing its command allocator and uniform buffer.

**Curves in Particle Lab.** [Particle Lab](../../examples/particle-lab/sprite.slang) puts the curve after its camera constants in the same binding. Storage and cost of the curve are in [GPU particles](../gpu-particles.md#lifetime-curves).

**Receivers.** Meshes of up to 128 triangles go through a direct scan, even in a batch with a larger budget. Budget for the [receiver storage](../gpu-particles.md#add-mesh-contact-and-child-emission).

**Contact and child details.**

- The swept sphere tests both sides of each triangle, including edges and corners. Far from the origin, float precision can lose tiny features or grazing hits. After three contacts in a tick the solver stops at the last contact. Reduce the step if fast particles get stuck in tight corners.
- With a floor, the centre of a new or loaded particle starts at least one radius above it. Correcting a low starting position by itself does not trigger an impact.
- Children share the batch acceleration, drag, wind, flow, floor and contact response. A request for an occupied or disabled slot is dropped and existing children keep running.
- Counters stay unchanged when the camera moves during pause. When interactions are disabled, the counter accessor returns null.

**Moving receivers.**

- **In Particle Lab.** After raising **Travel**, return it to zero to compare.
- **Playback.** A new pair replaces any pending pair and preserves live particles, child rules and counters. A paused view keeps the pair pending. The next simulation tick consumes it. Reset discards pending motion and holds the last submitted end pose.
- **Response.** The impact child follows the contact point to its end pose, offset by one child radius along the impact normal. The child's launch velocity stays in world space.
- **Diagnostics.** With motion enabled, the [event buffer](../gpu-particles.md#pose-pairs) also stores four floats per slot after the counters. After a step, read byte offset `16 * (capacity + slot)`. The first float is the first impact time as a fraction of the latest tick, −1 for no contact or −2 for an unresolved sweep. The other three give the receiver velocity in m/s for a resolved hit. Only the latest tick survives a multi-step call.
- **Sampling.** See [the rotating tip](../fx-events.md#catch-a-rotating-tip) for a case where sampling only at the two ends of the original tick misses an impact. For a separate CPU implementation see [moving collision meshes](../fx-events.md#move-a-collision-mesh).

### Check both paths

Run `node --test tools/particle-batch.test.mjs` for the CPU command checks. To run the optional WebGPU readback test, start `make particle-lab`, install a Playwright Chromium browser and set `PARTICLE_LAB_URL` to the served directory URL ending in a slash. Run the same command. Set `PARTICLE_REQUIRE_4090=1` for the production adapter checks in Chromium. If Playwright lives outside the checkout set `VIEWER_PLAYWRIGHT` to its module path.

For the native probe use a Visual Studio x64 developer shell with Slang, CMake, Ninja and Windows Graphics Tools installed. The probe uses the renderer's pinned GLM for CPU curve keys. For an offline build add `-DFETCHCONTENT_SOURCE_DIR_GLM=path/to/glm` to the configure command.

```sh
cmake -S tools/particle-batch -B out/particle-batch -G Ninja -DCMAKE_BUILD_TYPE=Release -DTEST_SLANG_CPU=ON
cmake --build out/particle-batch
ctest --test-dir out/particle-batch -V
```

Both hardware probes check an indirect pixel, velocity sampling, floor contact and active cutoff. Expect 130,383 sorted slot comparisons across 0, 1, 129, 1,024 and 65,536 slots at 30, 60 and 120 Hz. The tests include depth ties, camera reversal, paused state, repeat and drain. A separate 11-slot probe checks mesh hits, misses, edge and corner contact at radii down to 0.0001, floor recovery, impact and death generations, bounded drops, paused counters, replay and disabled recovery. Readbacks make these correctness checks unsuitable for timing.

To check the lifetime shader without a GPU, run `ctest --test-dir out/particle-batch -R particle-curve-cpu -V`. It compares 4,369 samples to the CPU curve. The D3D12 pixel test checks an empty curve and an interpolated radius and tint. The WebGPU test uses the real Lab vertex shader to compare coverage and colour at fixed age. It changes keys without advancing the clock, then verifies empty-curve recovery and the original particle record.

The moving tests check a lifting surface against a stationary particle, the child's launch point, a bending face, a fast edge and corner, a close miss and two bounces in a moving corridor. A shuffled 257-triangle mesh catches incorrect pairing or bounds that cover only the end pose. The CPU translation also constructs 128 known impacts on a shearing face and checks time and velocity independently. A particle centred exactly on the deforming face must report −2 without adding a contact.

The [dense receiver](../../tools/particle-batch/receiver.hpp) checks 257 drops against 32,768 triangles, replacement with two triangles and the winner of an equal-time corner contact. Both hardware probes use analytical expected heights. For just the CPU translation use `ctest --test-dir out/particle-batch -R particle-cpu -V`. This optional probe depends on Slang 2026.24 generated names. It checks 13,107 families in 65,536 slots, the dense drops against an independent double-precision search and 4,096 oblique sweeps against the linear version of the same kernel. Omit `-DTEST_SLANG_CPU=ON` when building only the native probe in a fresh directory.

### Why this schedule

The D3D12 path uses UAV barriers between dependent dispatches and [buffer promotion and decay](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12#state-decay-to-common) between submissions. [Indirect drawing](https://learn.microsoft.com/en-us/windows/win32/direct3d12/indirect-drawing) consumes a 16-byte draw record. Combining lists in one submission would change the resource transition requirements.

The [six kernels](../gpu-particles.md) use the stable split principle from [Blelloch's prefix sums](https://www.cs.cmu.edu/~guyb/papers/Ble93.pdf) and per-block histograms as in [Satish, Harris and Garland](https://www.cs.umd.edu/class/spring2021/cmsc714/readings/Satish-sorting.pdf). Equal depth retains slot order. Eight four-bit passes match the digit width in [FidelityFX Parallel Sort](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/parallel-sort/). Here one invocation scans offsets serially. Benchmark this cost before increasing capacity.

[WebGPU's sample](https://github.com/webgpu/webgpu-samples/blob/main/sample/particles/main.ts) shares storage with a vertex stream. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Particles/computeShaderParticleSystem.pure.ts) alternates two particle buffers. Independent slots let this integrator update in place. Only key and index pairs alternate. Each dispatch sees a distinct aligned uniform offset for its tick or digit. The [WebGPU indirect draw](https://gpuweb.github.io/gpuweb/#dom-gpurendercommandsmixin-drawindirect) uses first instance zero. A one-step sorted view uses 26 dispatches and no CPU readback. Centre sorting can still misorder intersecting translucent geometry.

**Sorting and retry.** A zero-step call sorts existing particles for a new camera. At tick zero with no loaded records it does no GPU work. A refused submission leaves the clock and pending collider motion available for retry. Once the queue accepts a simulation step, the batch consumes that motion exactly once.

## Emitters

Guide: [Simulate particles in C++](../fx-runtime.md).

**The emitter test.** The [CPU test](../../raysynapse/render/fx-runtime-tests.cpp) run with `--inspect 60` reports GPU time as null.

**Migrate from runtime version 1.** Replace the old fire preset with an `fx::Emitter` and explicit sources. Set the particle parameters and emission rate in your application. Replace the old wind and fuel setters with `setWind` and `setEnabled`. Rename the effect capacity to `limits.emitters`. The version 2 inspection record reports `enabled`. Derive any colour or brightness curve from age and lifetime in your host.

[The Last Coal](../../examples/last-coal/README.md) owns its burn and cooling curves, meshes and GPU simulation. Its [scene code](../../examples/last-coal/scene.hpp) shows how a host supplies those controls. It runs its particles on the GPU and does not create a CPU particle world.

### Repeat the range check

Use this separate viewer test to check that animated vertices and particle vertices do not overwrite each other.

Build the [model viewer](../../examples/model-viewer/README.md) with its clip tests to obtain `tests/ribbon.rig`. On Windows use `model-viewer.exe night-line.pack --stage night-line.stage --rig tests/ribbon.rig --studio`. On WebGPU put the files beside the player as `demo.pack`, `demo.stage` and `demo.rig`, then open `?stage&rig`. Add `&still` to hold the start. In a copy of the stage add the line `rig-origin -0.28 2.4 1.65` to place the diagnostic green strip among the motes. This optional world translation defaults to zero. The server receives fixed filenames only.

Press P to pause or resume the stage and clip. During an active camera take, its controls take precedence. Backtick enters and leaves free flight. To restore the original stage, omit `--rig` or open `?stage`. No attachment setting persists. A failed stage or rig load leaves the previous viewer scene available.

The [mixed tests](../../examples/model-viewer/clip-tests.cpp) check both update orders, frozen topology, replay, pause, cuts and detach. The [metrics runner](../../examples/model-viewer/metrics/runner.mjs) accepts `--rig` with `--stage`. Check the 1,024 dust vertices, 256 live motes and a packed start one draw after the motes in Studio. Both producers still upload the entire dynamic tail when either changes. GPU particle simulation, depth fades and independent per-range transfers remain open.

This is a diagnostic ribbon, separate from the fire. Use the original [Night Line stage](../../examples/night-line/night-line.stage) with its lighting and emitter. Replace the camera track in a copy named `crossing.stage` and add the translation as follows.

```text
rig-origin -0.28 2.4 1.65
cut 0 -0.28 2.6 4.65 0 2.4 1.95
move 30 0.85 2.25 4.35 0 2.4 1.95
cut 31 -0.95 2.25 4.35 0 2.4 1.95
move 60 -0.28 2.6 4.65 0 2.4 1.95
move 240 0.75 2.47 4.70 0 2.4 1.95
```

Build the [measurement players](../../examples/model-viewer/metrics/CMakeLists.txt) for Windows and WebGPU with `VIEWER_METRICS=ON` and `RAYSYNAPSE_ROOT` pointing to the checkout. Use fresh output directories for each run. With `VIEWER_PLAYWRIGHT` pointing to the installed Playwright module, run the following from the checkout.

```sh
node examples/model-viewer/metrics/runner.mjs --native out/coal-contract/metrics/player --web out/coal-contract/metrics-web/player --pack out/night-line/night-line.pack --stage out/coal-contract/crossing.stage --variants studio --api both --rig out/coal-contract/viewer/tests/ribbon.rig --mode capture --route take --frames 121 --capture-at 0,15,30,45,59,60,61,62,75,90,105,120 --out out/coal-contract/mixed
```

Omit `--rig` and its path for the dust control. For timing, replace everything from `--mode` onward with `--mode timing --route take --warm 60 --frames 360 --trials 3` and a fresh `--out` path. Compare the hinge at tick 60, the camera cut at 62 and the restored pose at 120. Keep exposure, lights and emitter position fixed.

### Measurements on 18 December 2026

The RTX 4090 ran the same 1672 × 941, four-sample Studio take on D3D12 and Chromium 160.0.8195.19 WebGPU with driver 32.0.16.1692. The input SHA-256 prefixes were `985a05579f25` for the station, `5596ab01657f` for the ribbon and `73fd3aa5a7dc` for the diagnostic stage. Each variant ran three trials on each API with 60 warmup and 360 measured frames per trial. Timings are for the entire player. The three variants ran in separate batches. Small differences between batches need an interleaved retest.

| Variant | API | GPU p95 in each trial (ms) | CPU submission p95 in each trial (ms) |
|---|---|---|---|
| Dust and rig | D3D12 | 7.291, 7.223, 6.925 | 1.223, 1.218, 1.153 |
| Dust and rig | WebGPU | 8.061, 8.126, 7.995 | 2.175, 2.230, 2.225 |
| Dust alone | D3D12 | 4.696, 4.840, 4.758 | 0.411, 0.431, 0.471 |
| Dust alone | WebGPU | 5.833, 5.833, 5.833 | 0.655, 0.680, 0.640 |
| Rig without the stage `fx` line | D3D12 | 6.845, 7.007, 6.878 | 1.026, 1.104, 1.148 |
| Rig without the stage `fx` line | WebGPU | 8.126, 7.995, 7.995 | 2.035, 2.065, 2.050 |

With both producers active, the worst GPU p99 was 7.887 ms on D3D12 and 8.389 ms on WebGPU. CPU submission p99 reached 1.382 and 2.485 ms. Explicit payload reached 403,234,816 and 358,867,612 bytes respectively. Setup took 389–437 ms and 1,034–1,462 ms. No measured wall interval exceeded 33 ms. The second WebGPU dust-only trial had one 38.775 ms interval at warmup tick 1. Submission measurements exclude presentation pacing.

The lighting pass accounts for most of the extra time. Its p95 stayed under 0.79 ms for dust alone and reached 3.65 ms with the rig. The [shadow-page cache](../../raysynapse/render/shadow-pages.hpp) conservatively treats a moving opaque caster as touching every page. The actor-only control retained this cost. The next comparison should measure tighter caster bounds, including off-camera shadow contacts, before changing that policy.

In the 121-frame capture, dust occupied draw 93 and the six-vertex rig began at draw 94. Both APIs retained 256 motes through the cut. The twelve sampled frames repeated exactly on each API. Across APIs the largest frame mean absolute difference was 0.00432 in 8-bit RGB codes. Of 319 pixels with any channel differing by more than ten codes across the twelve pairs, 313 also differed by more than ten in the dust-only control. At tick 90, pixel (926, 428) differed by 118 codes and by 117 with the actor removed. The isolated differences remain unresolved. These checks cover one diagnostic actor and emitter. Full particle qualification and independent visual inspection remain open.

## Contacts and events

Guide: [Bounce particles and trigger bursts](../fx-events.md).

**Edits in detail.** `restart(h)` keeps particle IDs advancing. Each child rule consumes events at its own depth and creates particles at the next depth. The pool frees expired particles, accepts child requests, then handles continuous emission. Earlier arrivals take priority.

**Moving meshes in detail.** Only the application needs the animation module. Pausing the whole world and calling `advance()` leaves the interval pending, and one paused emitter freezes its particles while the rest of the world advances. Restarting one emitter leaves the shared mesh alone. `tickFraction` runs from 0 to 1 across the whole tick, including repeat bounces. `surfaceVelocity` is interpolated from the three vertices. The event preserves the actual impact position. A child born at tick end follows the contact point to the end pose and offsets along the impact normal. In the two-joint example both endpoint poses clear the stationary particle.

**Sampled poses in detail.** In the rotating tip test the hit lands within 7 µs of the exact circular path. The event reports the velocity during the segment that hit. At a shared boundary the incoming hit wins. Child particles follow the contacted material point to the last pose, even if the surface changes direction. Their offset uses the normal at impact. The world copies the input during the call. Rejected counts, invalid vertices and degenerate faces leave the last good submission active.

**The rig probe.** It places a stationary 0.35 mm radius particle half a radius beyond the vertex that bends farthest from its chord at the midpoint. It excludes triangles collapsed at any of 65 sampled poses. It compares first contact across 1, 2, 4, 8, 16 and 32 intervals, checks exact event replay and compares 32 joined intervals to 32 separate sweeps. The 64-sweep reference measures convergence on the same solver. Use the circular tip test for an independent timing check. Limit input to 65,536 triangles and use a native build for this offline study.

**Events in detail.** An impact records the integrated velocity before response. The event seed depends on the spawn seed, ordinal, particle tick and contact number. Child rules mix in their own seed. In `world.stats()`, `impacts` and `deaths` count simulation results and `events` still counts spawn batches. `droppedEvents` includes events that could have spawned children.

**The approximation.** The response redirects unused displacement and velocity. After four contacts, a fifth would freeze that particle at its last resolved point with zero velocity and increment `contactClamps`.

### Design and checks

The [CPU tests](../../raysynapse/render/fx-runtime-tests.cpp) compare 1,600 high-speed sweeps with independent 2D distances, including duplicate faces, then test parallel motion, repeated hits, capacity, replay and live edits. Run `ctest --test-dir build -R raysynapse-fx-runtime-tests --output-on-failure` after building the engine tests in `build`.

Motion tests include 256 stretching-face crossings at 780 m/s, 128 known contacts on a turning face, 16 narrow translated edge hits, a moving corner, a close miss and two bounces in a moving corridor. Early versions missed a one-micrometre moving face contact and a smaller translated edge contact. The solver now evaluates the distance directly during refinement and uses perpendicular distance for translated edge tests.

The [Unity sweep guide](https://docs.unity3d.com/6000.0/Documentation/Manual/sweep-based-ccd.html) illustrates why a rotating tip can evade a linear test. [Ferguson et al., section 4.3](https://cims.nyu.edu/gcl/papers/2021-RigidIPC.pdf#page=6) bound rigid trajectory error and subdivide adaptively. Our caller can supply arbitrary deformation, so the renderer only knows the sampled positions. One tree encloses every pose. The search walks equal intervals in time order and stops at the first contact. The CPU controls check boundary hits, late invalid inputs, response across a speed change, motion reversal before birth and a known contact inside each of 32 intervals.

Translation uses the surface frame. For [deforming faces](../../raysynapse/render/fx-moving.hpp), vertex, edge and face contacts give equations of degree 2, 4 and 6. The solver separates roots at stationary points and bisects each bracket at most 56 times. It checks the nearest finite feature and accepts inward motion. [Wang et al.](https://cims.nyu.edu/gcl/papers/2021-CCD.pdf) describe the higher-order equations and their numerical limits. [Li et al.](https://ipc-sim.github.io/C-IPC/file/paper.pdf) describe a conservative alternative based on distance and displacement bounds. The current solver has no formal guarantee against missed contacts. [Bullet](https://github.com/bulletphysics/bullet3/blob/master/src/BulletCollision/NarrowPhaseCollision/btContinuousConvexCollision.cpp) illustrates relative motion for rigid shapes. [Blender](https://github.com/blender/blender/blob/main/source/blender/blenkernel/intern/collision.cc) interpolates contact velocity over a moving triangle.

- [Fauerby's swept sphere study](https://peroxide.dk/papers/collision/collision.pdf) and [Eberly's moving sphere and triangle analysis](https://www.geometrictools.com/Documentation/IntersectionMovingSphereTriangle.pdf) motivate separate face, segment and corner tests. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Collisions/collider.ts) uses quadratic feature tests. [PhysX 4.1](https://github.com/NVIDIAGameWorks/PhysX/blob/4.1/physx/source/geomutils/src/sweep/GuSweepSphereTriangle.cpp) considers alignment for nearly equal hits. Here exact ties prefer the earlier input triangle.
- [Reeves on particle hierarchies](https://graphics.cs.cmu.edu/courses/15-869-F07/Papers/Reeves-1983-PSA.pdf) and [Krajcevski and Reppy on particle rules](https://people.cs.uchicago.edu/~jhr/papers/2011/padl-particles.pdf) inform the separation of birth, simulation and presentation. [Unity](https://docs.unity3d.com/6000.0/Documentation/Manual/PartSysSubEmitModule.html) and [Godot](https://docs.godotengine.org/en/stable/classes/class_particleprocessmaterial.html) both expose collision and death triggers. RaySynapse limits automatic links to a chain so storage and replay order stay predictable.

## Trails and ribbons

Guide: [Turn any path into a ribbon](../trails.md).

**Why this frame.** [Hanson and Ma](https://hdl.handle.net/2022/34260) transport a frame along a curve, which remains useful on straight runs where the Frenet normal is undefined. [Wang et al.](https://www.microsoft.com/en-us/research/wp-content/uploads/2016/12/Computation-of-rotation-minimizing-frames.pdf) use two reflections to reduce transport error. Both are appropriate when following an authored orientation. Here the strip must face the viewer. We cross the eye vector with the tangent, preserve the side sign and project the previous side into the normal plane near alignment. The first aligned sample uses an orthogonal basis. A perfect reversal uses the outgoing tangent.

**Compared with other engines.** [Unity's trail API](https://docs.unity3d.com/ja/current/ScriptReference/TrailRenderer.html) exposes spacing and lifetime. [Godot's ribbon mesh](https://docs.godotengine.org/en/stable/classes/class_ribbontrailmesh.html) exposes sections and subdivisions. This API keeps sampling with the caller, bounds history independently and splits on discontinuities.

**Tests.** The [tests](../../raysynapse/render/trail-tests.cpp) cover expiry, ring wraps, reversals, near-duplicate drift, texture coordinates and cuts.

## Decals and dust

Guide: [A panel label and drifting sparks](../fx.md).

**How the projector clips.** Corners are clipped against six planes and winding accounts for mirrored source transforms. In the [parcel builder](../../examples/game/props.hpp) the narrow projector depth and facing test exclude the sides and bottom of the parcel.

**How the roughness mask fills the mips.** The helper averages coverage separately over each mip footprint and preserves other channels.

**The bending print in the examples.** The binding only visits attached triangles. The [viewer implementation](../../examples/model-viewer/rig-stamp.hpp) packs the previous position into each opaque vertex and includes the mark in the actor upload. This example uses one solid material. In [Tidal Relay](../../examples/orbit/README.md#bend-the-wings) the markings' [finite vertex range](../streaming.md#animate-vertices-while-pages-change) uses ordinary colours and a camera without temporal history.

**The model viewer effect.** Both textures and their mip chains come from the example itself. The example reserves its own dynamic span. The two spans, dust and skinned model, share a single upload and revision while preserving particle alpha. The [example tests](../../examples/model-viewer/scene-fx-tests.cpp) check projection, texture bindings, sort order, bounds, unchanged indices and exact replay through the CPU frame builder.

**Tests.** [CPU tests](../../raysynapse/render/fx-tests.cpp) cover the projection, reversal, lifetime, drag, bounds, 65,536 particles, renderer submission and rollback. The [receiver check](../progress.md#check-the-panel-receiver) compares each clipped face and its UVs to an independent construction. If it fails, inspect the reported transform and the source winding before changing the offset. The printed timings measure one CPU workload. Check actual GPU blending and motion in your player separately.

**Checking the examples by hand.** In [Night Shift](../../examples/game/README.md), press **N**, look down, then hold **Z**. Press **X**, turn and press **N** again. The old ticket should disappear with its box. In the [model viewer example](../../examples/model-viewer/scene-fx.hpp) the motes drift through a 4 × 2.6 × 1.5 m volume, and the plate needs one visible opaque draw that covers a flat 17 × 9 cm patch facing +Z within 4 mm of the specified centre. Pass both centres to `effects.prepare` in world metres. Move through the motes, reverse the view, then return to the same time and pose. The plate should stay on its receiver and the motes should reproduce their earlier positions. The [enamel case](../../examples/model-viewer/scene-fx.hpp) uses subpixel coverage around curved letters. [Measure the game](../../examples/game/measure/README.md#compare-printed-finishes) or [inspect the case](../../examples/night-line/README.md#play-the-ten-second-take).

**After a projector change.** To check an edge, run `ctest --test-dir out/core -R raysynapse-fx-tests --output-on-failure` after the core build.

## Scattering and refraction

Guide: [Light and bend a volume](../medium.md).

**The Last Coal switches.** The direct link in the tutorial opens with **B**, **L** and **T** on. The unparameterized example starts with all three off. Run `make coal` for the [analytic controls](../../raysynapse/render/medium-tests.cpp) and [switch checks](../../examples/last-coal/optics-tests.cpp). Follow the [hardware comparison](../../examples/last-coal/review/README.md#compare-optics) for pixel and timing tests. Check silhouettes and moving detail in the original frames.

**The second bounce.** `indirectIncident` returns the radiance arriving at a second scattering site from one homogeneous interval of diffuse source. The result includes scattering into the return path and extinction along it. This is an isotropic approximation for indirect light. Use [the analytic shell test](../../raysynapse/render/medium-tests.cpp) to check weights and units.

**The curved ray.** `advanceRay` takes one symmetric drift, kick and drift step along arc length. It integrates the perpendicular component of the gradient with an implicit midpoint rotation, so the ray speed stays one. The [fire example](../../examples/last-coal/coal.slang) follows its 24 steps through a normalized heat field. It approximates the logarithm of air index by its small departure from one. The example cannot reveal hidden geometry or recover light outside the frame.

**The projected refraction.** `refractiveStep` is a first-order image displacement in tangent space. All distances use the same unbent eye ray in metres. The [example shader](../../examples/last-coal/coal.slang) projects central differences onto the two perspective axes and smoothly bounds the shift below one pixel. Spending rejected bilinear weights on the unwarped colour avoids edge halos.

**The dielectric surface.** Equal indices give zero reflection. The [Fresnel equations](https://www.pbr-book.org/4ed/Reflection_Models/Specular_Reflection_and_Transmission) here assume unpolarized light and a smooth, lossless boundary. The CPU check below compares 42,069 samples with an independent double-precision angle calculation. It also checks the signed distance, tangent coordinates and round trip of mirrored points. Expect absolute errors up to 0.00003 in reflected fraction and 0.000005 in the plane checks on these inputs.

Three extra samples test the critical angle for total internal reflection. Rounding the cosine to a float can move a ray across the boundary. The check brackets each result with the values at the two adjacent representable cosines. At a ratio of 1.333 the translated shader returned 1 versus 0.999191 in double precision. Avoid using equality to 1 as a precise geometric test near that limit.

### Check the shader math without a GPU

After `make coal`, run these commands from a Visual Studio Developer PowerShell with Slang on PATH. The [test shader](../../examples/last-coal/review/medium-oracle.slang) runs on the CPU. The [comparison](../../examples/last-coal/review/medium-oracle.cpp) sweeps 50,652 combinations of optical depth, angle, asymmetry and sample position.

```powershell
New-Item -ItemType Directory -Force out/medium | Out-Null
slangc examples/last-coal/review/medium-oracle.slang -entry measureMedium -stage compute -I . -matrix-layout-column-major -O2 -target cpp -o out/medium/medium-cpu.hpp
if ($LASTEXITCODE -ne 0) { throw 'Shader translation failed' }
cl /nologo /O2 /std:c++latest /EHsc /I. /Iout/medium /Iout/coal-native/_deps/glm-src examples/last-coal/review/medium-oracle.cpp /Fo:out/medium/check.obj /Fe:out/medium/check.exe
if ($LASTEXITCODE -ne 0) { throw 'Reference build failed' }
out/medium/check.exe
```

Expect finite results. The maximum scattering error divided by the greater of 1 and the reference magnitude must be at most 0.00002. Absolute displacement and depth weight errors must stay within 1e−10 and 0.000005 respectively. The absolute tolerance for the additional indirect and curved-ray samples is 5e−7. Use the actual players to check shader compilation, displayed motion and cost on each GPU backend.

### Why these approximations

Research reviewed 18 December 2026. These references informed the implementation. No external shader code or assets are bundled.

- [PBRT on phase functions](https://pbr-book.org/4ed/Volume_Scattering/Phase_Functions) and [light transport](https://www.pbr-book.org/4ed/Light_Transport_II_Volume_Rendering/The_Equation_of_Transfer) separate camera transmission from the incoming light. The sign of our cosine follows propagation directions. The tests integrate the normalized Henyey–Greenstein function over the sphere and recover its first moment.
- [Sun et al.](https://cseweb.ucsd.edu/~ravir/papers/singlescat/scattering.pdf) derive a fast homogeneous point-light solution. The example's heterogeneous flow needs local density and shadow samples. [Godot](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/environment/volumetric_fog_process.glsl) evaluates the phase per light. [Unity HDRP](https://github.com/Unity-Technologies/Graphics/blob/master/Packages/com.unity.render-pipelines.high-definition/Runtime/Lighting/VolumetricLighting/VolumetricLighting.compute) separates direction-dependent shading from temporal history. This example evaluates the current field without history.
- [Teh et al., equation 2](https://imaging.cs.cmu.edu/adjoint_nonlinear_tracing/assets/AdjointNonlinearRayTracingAuthorCopy.pdf) describe the curved path in a varying index. Linearizing about the straight ray gives the remaining distance factor `1 − t/D`. Strong gradients need a curved-ray solver.
- [GPU Gems 2](https://developer.nvidia.com/gpugems/gpugems2/part-ii-shading-lighting-and-shadows/chapter-19-generic-refraction-simulation) checks a displaced sample against a mask. [Unreal](https://dev.epicgames.com/documentation/en-us/unreal-engine/using-refraction-in-unreal-engine) uses a depth bias to suppress foreground bleed. Our tap weights use the available multisample depths and require no mask pass.

## Fluid grids

Guide: [Move a field through a grid](../flow.md).

**Storage.** `flow::layout` stores `cells × (16 + 16 + 8) × 2` bytes: two sets of a float4 velocity, a float4 of scalars and a float2 of pressure and divergence. The cell count stays at or under 2²⁸ so the byte offset of the last float4 fits 32-bit addressing. A thread group covers 8 × 4 × 4 cells.

**Check the kernels.** `make check` checks the layout, rejected inputs and dispatch order. To run the translation test for both interpolation modes, use a Visual Studio developer PowerShell with Slang 2026.24 on PATH. The following commands assume a fresh `make coal` has fetched GLM into its default directory. Substitute your own GLM include path if needed.

```powershell
New-Item -ItemType Directory -Force out/flow | Out-Null
$source = 'raysynapse/device/shaders/flow.slang'
$entries = @()
foreach ($pass in 'advectMain','divergenceMain','pressureMain','projectMain') {
    $entries += @('-entry', $pass, '-stage', 'compute')
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target dxil -profile sm_6_5 -o "out/flow/$pass.dxil"
    if ($LASTEXITCODE) { throw 'DXIL build failed' }
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target wgsl -DWEB=1 -o "out/flow/$pass.wgsl"
    if ($LASTEXITCODE) { throw 'WGSL build failed' }
}
slangc $source @entries -I . -matrix-layout-column-major -O2 -target cpp -o out/flow/flow-cpu.hpp
if ($LASTEXITCODE) { throw 'CPU translation failed' }
cl /nologo /O2 /std:c++latest /EHsc /I. /Iout/flow /Iout/coal-native/_deps/glm-src examples/last-coal/review/flow-tests.cpp /Fo:out/flow/flow.obj /Fe:out/flow/check.exe
if ($LASTEXITCODE){throw 'Build failed'}
& out/flow/check.exe
if ($LASTEXITCODE){throw 'Flow test failed'}
```

The [translation test](../../examples/last-coal/review/flow-tests.cpp) runs the translated kernels on the CPU. It checks all four components and a padded dispatch. It does not measure optical quality or device cost.

## Live fire and smoke

Guide: [Live fire and smoke](../volumes.md).

**One plan for three backends.** [volume.hpp](../../raysynapse/device/volume.hpp) holds everything that needs no graphics object: it checks the list, picks the cells, counts the steps, keeps a place for each fire, works out which pixels its box covers and in which order fires and blended surfaces draw. [One pass](../../raysynapse/device/passes/smoke.hpp) for all three APIs makes the cells, steps them, lights them and draws them over the scene with [its layer](../../raysynapse/device/passes/smoke-layer.hpp). [volume-tests.cpp](../../raysynapse/device/volume-tests.cpp) checks the plan and [smoke-tests.cpp](../../raysynapse/device/tests/passes/smoke-tests.cpp) the pass, both without a graphics card.

**The gas.** [volume-step.slang](../../raysynapse/device/shaders/volume-step.slang) is the solver of [The Last Coal](#fire-and-smoke) with the content taken out: sources, solids, movers and the pattern of the skin come from the caller. Fields are 3D textures, so the filtering unit does the interpolation. A step carries the gas along the velocity with a clamped second-order correction, lets new gas in, burns fuel into heat, soot and glowing products, lifts and stirs, then takes the pressure off with eight sweeps. At most 16 movers drag the gas: those with the largest side inside the box times their speed. `VolumeState::moversSkipped` counts the others. The start of the sweeps is 35% of the last pressure. Cells near the open sides lose their gas, so nothing is seen to hit the box.

**Size.** The rates hold for a fire in a box 0.8 m wide. A fire of another size is solved as if it were that size, with times divided by the square root of the scale. This is Froude scaling: a fire four times as large flickers half as often. The box snaps to its own cells when it moves, and the noise is tied to the world, so gas and folds stay where they are.

**Steps.** A volume takes 60 steps a second by default, whatever the frame rate, four at most in one frame. Between steps the ray looks a little ahead along the velocity. A box under 140 pixels on screen takes half of them and one under 40 pixels or out of sight a quarter, with longer steps.

**The flame.** Light comes from heat and glowing products together, where fuel has thinned out. Its colour goes from `edge` over `body` to `core`. The base burns blue where there is heat and no soot yet.

**Light on the smoke.** One pass at half the cells on each axis gathers the sun, four lamps with their shadows, the surroundings and the flame. Each is dimmed by the smoke on its way in five growing steps. A second exponential stands for light that was scattered more than once. The mean direction goes into a second texture, for the brightness ahead of a light. Where that pass found no gas the ray takes long steps.

**The picture.** Each ray starts and ends at its box, cut by the depth of the scene, with steps from 0.15 of a cell in a flame to 0.48 in smoke. The reduced version draws at half the pixels on each axis. Its layer keeps the near and the far depth in turns, and each sample of the scene then takes the pixels whose depth fits, as in [Opacity Mapping](https://developer.download.nvidia.com/assets/gamedev/files/sdk/11/OpacityMappingSDKWhitePaper.pdf). Fires that overlap draw farthest first into one layer. Blended surfaces between two fires split it. The start of a ray moves with a pattern that temporal accumulation averages out. A pixel that fire covers keeps less history the denser the fire is.

**Hot air.** The slope of the heat along the ray moves the picture behind, by the index of real air. The join adds the difference between the moved and the plain picture, so nothing behind is drawn twice.

**Lamps.** A compute pass adds up the light of the flame, each part for the nearest lamp of the list. Another writes the sum over the brightness of that lamp, before anything reads the list. The processor never waits for it. Shadow pages stay valid, because no lamp moves.

**Sparks.** A buffer of 1,024 holds them. One pass moves them once a frame with the drag of their size, so ash follows the gas and embers fly out of it. They draw after the join as streaks as long as they fly in a moment, at least a pixel wide with the light of what they are.

**No memory.** Every backend asks for the memory of a new volume and hears if there is none. A browser answers after that frame was sent. Until then the volume takes no part in a frame, and its first steps stay to do, because a use of memory that was refused is an error. The other volumes go on. A picture of vents with another size waits as well, while the solids keep the one before it. The images of a view follow the same rule: fires in sight wait for the first ones, and heat haze waits for its copy of the scene. Larger ones are in use before the answer, or a fire would go out while a window grows. A test draws its first frame again until `volumeState().waiting` is zero, so no picture depends on when the answer comes. The plan then goes down to the reduced version, and from there to nothing, and `volumeState()` keeps the reason.

## Fire and smoke

Guide: [Fire and smoke in The Last Coal](../pyro.md).

**Connect the fuel and the visible grain.** [Water](../../examples/last-coal/water.slang) is a separate example pass. The host mirrors the geometry about a level plane, clips submerged fragments and integrates the current flame and smoke up to the nearest reflected surface. The ripple normal steers the lookup. A second ray samples the bed through the water. Where a stone sticks out, its own depth keeps it dry. The [dielectric helpers](../../raysynapse/device/shaders/dielectric.slang) only need vectors, distances and an index ratio. Your scene supplies the meshes, targets, materials and lighting.

The host projects each sample onto the nearest log in [billet.slang](../../examples/last-coal/billet.slang). A broad field controls where the gas escapes. A finer pattern breaks up the glowing seams on the surface. Both use stationary coordinates, so a moving camera cannot drag the grain through the wood. The volume uses the current gas, heat, soot and reaction fields.

**The host boundary.** In The Last Coal, the [host boundary](../../examples/last-coal/bed.slang) closes the iron wall and models a few last pockets of gas in the wood. It reads residual heat from the host frame immediately after the standard simulation block. The core solver also builds without this extension.

**Transport and pressure.** The first pass traces upstream through the previous velocity, advects the fields, mixes fuel into hot seams and exposed surfaces, and adds buoyancy and stirring. The higher-order option subtracts a local estimate of the interpolation error from the scalar sample. It uses centered second differences and clamps each component to the eight departure-cell donors. The velocity uses trilinear transport in all modes. Fine motion comes from several transverse waves with a phase perturbed by the transported tracer.

The second pass computes the flux imbalance minus the intended expansion in hot fuel. Pressure sweeps solve a six-neighbor Poisson stencil. The final pass subtracts the forward pressure gradient and closes faces at the cylinder obstacles. Negative exterior faces prescribe inflow. Positive exterior faces have zero exterior pressure. A four-cell absorbing layer reduces recirculation of clamped samples near the grid edge.

**The rolling plume.** In modes 4 to 7 the first velocity estimate averages the opposing faces. A second sample midway along that trace guides the departure point. Two larger rotating flows and a horizontal swirl act on the heated and smoky regions. Lateral motion in this plume relaxes more slowly toward the prescribed wind.

### Reproduce the numerical check

Use an x64 Visual Studio developer PowerShell with Slang 2026.24 on PATH. The [test](../../examples/last-coal/review/pyro-tests.cpp) runs the CPU translation of the four kernels. Its generated type names depend on the Slang version. Keep the generated header with the local toolchain. The GPU builds use the [device compiler flags](../../raysynapse/device/compile.cmake).

```powershell
New-Item -ItemType Directory -Force out/coal-solver | Out-Null
$source = 'examples/last-coal/combustion.slang'
$entries = @()
foreach ($pass in 'advectMain','divergenceMain','pressureMain','projectMain') {
    $entries += @('-entry', $pass, '-stage', 'compute')
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target dxil -profile sm_6_5 -o "out/coal-solver/$pass.dxil"
    if ($LASTEXITCODE) { throw 'DXIL build failed' }
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target wgsl -DWEB=1 -o "out/coal-solver/$pass.wgsl"
    if ($LASTEXITCODE) { throw 'WGSL build failed' }
}
slangc $source @entries -I . -matrix-layout-column-major -O2 -target cpp -o out/coal-solver/pyro-cpu.hpp
if ($LASTEXITCODE) { throw 'CPU translation failed' }
cl.exe /nologo /O2 /openmp /std:c++20 /EHsc /Iout/coal-solver examples/last-coal/review/pyro-tests.cpp /Fo:out/coal-solver/check.obj /Fe:out/coal-solver/check.exe
if ($LASTEXITCODE) { throw 'Test build failed' }
& out/coal-solver/check.exe
if ($LASTEXITCODE) { throw 'Compact test failed' }
& out/coal-solver/check.exe --full
```

The compact run uses 32 × 64 × 32 and the full run uses 64 × 128 × 64. Both include an odd-width padding case, NaN-initialized buffers, deterministic restart through mode changes, seed sensitivity, a cold restart and a quadratic interpolation control. Each mode burns for 60 ticks in still air, 30 ticks at +0.8 m/s and 30 ticks at −0.8 m/s. Fuel and wind then stop for 60 ticks. The check rejects nonfinite fields, out-of-range scalars, flux through marked solid faces and a pressure solve that increases the sum of squared divergence errors by more than 0.1% plus a 10⁻⁷ numerical floor.

The reported RMS ratio is the square root of the total squared divergence error after projection divided by the total before projection, accounting for expansion. A smaller value means closer agreement with the expansion target. Tip height is the highest cell centre in world metres with heat above 0.38 and glowing products above 0.05. Drift is soot-weighted X velocity. Review actual rendered brightness and motion separately.

### Results on 18 December 2026

The CPU translation passed 180 ticks in each of eight modes on each grid, 2,880 ticks in all. These controls use the library multipliers of 1, seed 42 and eight pressure sweeps. The figures below use the full grid.

| Mode | RMS ratio | Drift at tick 90 (m/s) | Drift at tick 120 (m/s) | Peak heat one second after cutoff | Peak soot one second after cutoff |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0 | 0.625 | 0.639 | −0.606 | 0.075 | 0.462 |
| 1 | 0.607 | 0.637 | −0.603 | 0.075 | 0.462 |
| 2 | 0.593 | 0.643 | −0.613 | 0.075 | 0.462 |
| 3 | 0.575 | 0.640 | −0.611 | 0.075 | 0.462 |
| 4 | 0.649 | 0.556 | −0.560 | 0.039 | 0.181 |
| 5 | 0.626 | 0.547 | −0.566 | 0.056 | 0.275 |
| 6 | 0.616 | 0.565 | −0.570 | 0.037 | 0.166 |
| 7 | 0.594 | 0.554 | −0.577 | 0.055 | 0.269 |

A trial reusing 75% of the penultimate pressure passed the compact run and failed at full resolution. At tick 80 the squared divergence error grew from 798.226 to 979.257. The reduced 35% factor passed that check. This leaves an appreciable residual. Keep the zero-pressure control and test new wind and obstacle layouts before drawing conclusions about reuse.

In a separate still-air CPU comparison with the example multipliers, full grid and seed 42, mode 1 produced a mean tip of 0.764 m over ticks 80 through 144. Mode 5 gave 0.771 m. For cells above 0.76 m the soot-weighted RMS horizontal speed rose from 0.171 to 0.285 m/s, while the mean vertical speed fell from 0.662 to 0.638 m/s. The sum of the soot field in those upper cells rose by 59%. Check both the movement and the additional optical thickness in motion.

The CPU check cannot establish visual quality, GPU execution, cross-device agreement or frame cost.

## Text and fonts

Guide: [Draw text with your own fonts](../text.md).

**Placement.** Glyphs up to 48 pixels are placed on quarter pixels.

**Damaged fonts.** Damaged files are rejected with `std::invalid_argument`. The parser was run against thousands of damaged fonts, but it is not a sandbox for files from players.

**Scripts.** `Fonts` asks a [`Shaper`](../../raysynapse/text/shaper.hpp) for everything that depends on a script. `RaySynapse::shaping` implements it with HarfBuzz for the letters and SheenBidi for the directions, and no header of ours names either. A paragraph is split where the font, the script or the direction changes. A letter and its accents always come from one font. HarfBuzz shapes each piece in the units of the font, so one result serves every size, and the last 500 to 1000 paragraphs are kept.

**Wrapping shaped text.** Widths are added in the order of reading, then each line is put in the order of display. Where a line cuts a joined word, its pieces are shaped again with the text around them, so the letters at the cut keep their joining forms. Joined letters are placed on quarter pixels at every size and never spaced apart.

**Words without spaces.** The starts of Thai, Lao, Khmer and Burmese words come from ICU in Windows and `Intl.Segmenter` in the browser, which use the same dictionaries. On other systems, which only run tests, such a line breaks between letters.

**Line breaks.** Closing marks stay with the previous character. `missing` characters draw as a box or the font's own replacement mark.

## Sound

Guide: [Play sounds](../sound.md).

**Three parts.** `Mixer` runs in the game and keeps a ledger of every voice: its file, age, loop, volume and group. The [core](../../raysynapse/sound/core.hpp) does the mixing and knows nothing of files or devices. A backend carries commands one way and a snapshot of what ended the other way. Tests use the backend that mixes into a buffer.

**The same mix everywhere.** The core works at 48 kHz in blocks of 128 samples, 2.7 ms. Windows, the browser and the tests run the same C++ with fused multiplies turned off, so a mix differs only by rounding. Commands take effect at a sample position, not at the frame that sent them, so the frame rate is not audible.

**The audio thread.** It never allocates, locks or reads a file. Commands arrive through a ring of 32-bit words. Samples are handed over by pointer once a worker has decoded them, and memory goes back to the game to be freed.

**Groups.** A group is a factor, not a mix of its own. The core multiplies the volumes from the root down once a block and each voice takes the product, so a group costs nothing while it plays.

**Pitch.** A windowed sinc of 8 taps and 256 phases, with five cutoffs, reads between samples. A sound at its own pitch that starts on a sample skips the filter and is copied exactly.

**The limiter.** It holds the peaks of the whole mix at `Config::ceiling`, −1 dBFS by default. It delays the mix by 95 samples, 2 ms, so the gain can fall before a peak arrives. A mix below the ceiling passes bit for bit. At 0 the limiter and its delay are off. That is for an offline mix that is processed further, because speakers clip a mix above 1.

**Windows.** WASAPI in shared mode, driven by its event, at 48 kHz in floats, with the two, six or eight speakers that are set up in Windows. Windows converts to the rate of the device. A notification says when the default device changes and the output moves over. Without a device the mix goes on at the pace of the clock, so timing in the game stays the same, and the output looks for a device every two seconds.

**The browser.** Shared memory needs server headers that a plain web host does not send, so the page and the audio thread exchange messages. The core is compiled a second time as a small module for an `AudioWorklet`, and a worker with the same module decodes files. Both are embedded in the game and start from a blob address, so there is no other file to serve. One buffer per frame carries the commands and comes back with the snapshot. Samples go in pieces of 128 kB, each acknowledged, so that a large file never holds up the audio thread. The output accepts any device rate and converts from 48 kHz.

**Blocked, interrupted and stuck.** The page listens for keys, clicks and taps for as long as it lives, because a phone can stop the sound again after a call. When the clock of the browser stands still for two seconds the page suspends and resumes it, and then builds the output again. `Backend::live()` numbers each mixer that runs. When the number changes, the ledger starts every loop and long sound again where it would be, and drops short ones that are over.

**Files.** Our own reader takes WAV. [stb_vorbis](https://github.com/nothings/stb) and [dr_mp3](https://github.com/mackron/dr_libs) read the other two formats and are included unchanged, so a file sounds the same everywhere. Every file becomes 16-bit samples at 48 kHz. Loops are converted as a circle, so the end meets the start at any source rate. Loudness is measured by ITU-R BS.1770-5.

**TypeScript.** `raysynapse/sound` is the same `Mixer` in a WebAssembly module of its own, which all mixers of a page share. The generator that reads the renderer's options reads `sound.hpp` too and proves where each field lies. A call writes its options into one struct that waits in the module, and what it leaves out is set by C++, so no default is written twice.

## Mixing

Guide: [Mix music, speech and effects](../sound-mix.md).

**No buses, but for a few groups.** Usual mixers add the sounds of a group into a buffer and work on that. Here a group is a volume and a cutoff. The core works out both for the whole tree once in each block of 2.7 ms and each voice applies the result to itself. A group costs nothing, and a voice is filtered once, at the lowest cutoff of its place, its group and the mixes. Only `hold` and a duck with `from` need the sum. Such a group gets a lane of its own: a buffer for each speaker, one for the echo and filters for headphones. There is room for eight lanes at first. When a game needs more, its thread makes larger tables and the audio thread swaps them in. Lanes go into those of the groups above, the innermost first.

**Saved mixes.** The core holds a table of each mix and group, and one amount for each mix. The volume of a group is multiplied by a line from 1 to the volume of the mix. Cutoffs move in octaves. Amounts glide in the core, so mixes that overlap in time do not disturb each other and the frame rate plays no part.

**Ducking.** The core adds up the power of the voices in the group that is listened for, after all volumes and distances. So it reacts to what players hear and not to what the game started. Above the threshold it starts the timer of the pause. The gain moves evenly in decibels, eased at both ends. Of several rules for one group the strongest counts.

**Holding a group.** It is the limiter of the sum with a ceiling that can move. The ceiling is the level times the volumes above the group, so the settings of a player do not change the mix. Peaks between two samples are read from the resampling filter at a quarter, half and three quarters. The lane comes out 99 samples later. When it begins under a sound that plays already, one block fills the look-ahead and the next fades over. It ends the same way, after the gain is back at 1.

**Ducking high tones.** A shelf of fourth order: its poles are those of a Butterworth filter and stay where they are, and its zeros lie at the fourth root of the gain. The output is what came in, plus a share of the part above the edge and a share of the part at it. With a gain of 1 both shares are 0, so a rule that waits passes every bit. The edge lies 1.3 times above `from`, where the loss at `from` itself is under half a decibel for every volume.

**The muffling filter.** It is a state-variable filter of second order. Its memory holds the sound and not a mix of sound and settings, so a cutoff that moves makes no tick. A common biquad ticks when the cutoff moves near 20 kHz, 1.6 times as steep as the tone itself.

**Loudness.** The [meter](../../raysynapse/sound/core.hpp) follows ITU-R BS.1770-5 and is checked with the first six signals of EBU Tech 3341. It keeps a table of 1,000 loudness steps in place of the whole history, so it never grows. The same measure is taken of each file when it is read. `level` uses it, and turns a file up only until its peak reaches the ceiling of the limiter.

## Many sounds

Guide: [Play many sounds at once](../sound-voices.md).

**Who is mixed.** In every block of 2.7 ms the core works out the volume of each voice with everything that affects it. Voices with peaks under -60 dBFS drop out. The rest are ranked by priority, then by volume times the loudness of the file, and the first `Config::heard` are mixed, 64 by default. One that is heard already counts half as much again, so two that are equally loud do not take turns.

**Going on in silence.** A silent voice only moves its position, with the same whole numbers as the reader uses. So it comes back at the very sample where it would be. It reads no memory of the file. It takes about 36 cycles for a block and fades for 5 ms each way.

**Limits.** `play` checks them in the game's thread, before anything is sent. It estimates loudness from the volume, the groups, the distance and the file. A copy that makes room fades for 8 ms. The core keeps 32 more places than the game may use, for voices that fade out.

## Echo and walls

Guide: [Echo and walls](../sound-rooms.md).

**One echo for all.** Each voice adds a part of itself to one line, and [one network](../../raysynapse/sound/echo.cpp) makes the echo of it. So the cost does not grow with the number of sounds. The part falls with the root of the volume over distance, because an echo fills a room and a sound does not.

**The network.** Four filters turn one sound into many. Then 16 delays of different lengths feed each other through a matrix that loses nothing. A loss in each delay sets how long the echo lasts, and a filter lets high tones die sooner. The losses follow Jot's formulas for the time and the frequency that were asked for. Every speaker hears the delays with other signs, so the echo is a different one in each ear. The first four walls are heard on their own before that.

**Zones blend settings.** The game's side works out one room from all zones around the listener and the core glides to it. The volume moves evenly, times and frequencies in ratios. A zone without a volume has no say in how the echo sounds. When the size changes, the delays fade over to new lengths in steps of 4%. Sliding them would change the pitch of the tail.

**Walls.** The mixer keeps a queue of sounds within reach and asks about those that waited longest. Answers glide with a time constant of 0.1 seconds. A sound that starts has its answer before its first sample. A way through a door moves the sound to the door and adds the metres behind it.

**Not chosen.** Recorded rooms sound more real, but each costs a long convolution, and the browser has one audio thread for everything. Finding ways around corners belongs to the game, which has the level and its navigation.

## Music that follows the game

Guide: [Music that follows the game](../music.md).

**A long file in pieces.** The first 16384 frames of a long file stay in memory, so it starts at once. The rest comes in pieces of 8192 frames. The core asks for four of them ahead, about 0.6 seconds, and a thread or a worker reads them into memory that was set aside before, 128 kB for each of the `Config::streams` files that can be heard at once, 16 by default. Pieces count on when a file loops, so the seam is no special case. What comes out is the same as from memory, to the last bit.

**One reader, in slices.** Loading and reading ahead share one thread, or one worker in the browser. A file is loaded in parts of a third of a second of sound, and requests are answered in between. Loading a level therefore never holds up the music.

**When a piece is late.** The core looks two blocks further than it mixes. If they are not there it fades the voice out, lets its position go on in silence and fades it in again when the piece arrives. The state counts it.

**The beat is found in the core.** The game cannot know where the music is to the sample. So it only sends what should happen and at which kind of line. In each block the core compares the position of the piece that plays with the next beat, bar or end, and starts the new layers at that sample. Pauses and pitch need no special care, and the frame rate has no influence.

**Layers.** All layers of a piece wait until each one has its samples and then start together. They share no clock, but take the same integer steps, so they cannot drift. Layers below −60 dB are not read.

**Changing one's mind.** Each request has a new number. A piece that has not begun when the next request arrives ends without a sound. When the game returns to a piece that is still fading out, that piece comes back.

## See and fix sounds

Guide: [See and fix sounds](../sound-tools.md).

**Who is heard** is decided in the mixer, so the mixer says it: each report has one bit for each voice that was mixed in the last block. Everything else about a silent voice is known on the side of the game, which goes through the reasons in a fixed order, from the speakers to the crowd, and gives the first one.

The device can finish opening between drawing a list of voices and writing a state capture. The game thread takes one device report at construction and refreshes it during `Mixer::update`. The list, JSON, automatic headphone choice and timing use that report. A device failure therefore appears on the next update, even if the device changes in the middle of drawing a frame.

**What did not start** leaves no voice behind. The last 16 of them are kept with a fixed text and a time, which costs no memory request in a busy moment.

**Saved files.** `./dev` copies the file beside the running game, or the page fetches it, and one word in the command file calls `reload()`. The new samples are read like any other and take the place of the old ones once they are known to be good. The old ones go when the last copy that plays them has ended.

## Sounds that feel alive

Guide: [Sounds that feel alive](../sound-feel.md).

**A name for several files** is an entry like a file, without samples of its own. Starting it picks one of its files that are ready and starts that one. Of four files or more the last two stay out, and of three the last one, because otherwise they would come in a fixed order. A start that a limit turns away does not count. Limits count both the file and the name.

**Choices repeat.** They come from one small generator with a seed, whose results the C++ standard fixes. So a test, a replay and both platforms hear the same order.

**A value drives several voices.** Each loop is a voice of its own that knows its curves. The first one is what the game holds, and it knows the others. What the mixer gets for each is the product of what the game asked for, the variation and the curve at the present value. The mixer glides to it in 0.05 seconds, which hides the steps between frames.

## Sounds in space

Guide: [Place sounds in the world](../sound-space.md).

**Who does what.** The game's side knows metres. Once a frame `Mixer` works out for each voice a direction, a volume, a cutoff for high tones and a change of pitch, and sends them when they changed. The core knows no positions. It glides to the new values over the length of the frame, so the same ride at 30 and at 240 frames a second differs by 0.05 dB.

**A direction with a length.** The direction is a vector to the right, up and to the front of the head. Its length is 1 for a point and falls to 0 when the listener stands inside the source. Then the sound comes from everywhere. So a sound passes through the head without jumping from ear to ear.

**Headphones.** A head changes a sound in two ways: it arrives at one ear later, and each ear hears another colour. The colours of all directions are close to weighted sums of a few filters. [The table](../../raysynapse/sound/headphones.inc) has 8 filters of 64 samples and, every 10 degrees, their weights and the delay. Each voice is delayed and added to 8 lines for each ear with its weights. Then the 16 lines are filtered once, for any number of voices. A direct filter pair for each voice takes 128 multiplies a sample and this takes 16, and no sound has to be singled out as important. The usual way to share the work, a sphere of virtual speakers of third order, blurs the time difference between the ears, on which direction depends most. Here it stays exact.

**The table.** [A script](../../raysynapse/sound/headphones.py) makes it from the [SADIE II](https://www.york.ac.uk/sadie-project/database.html) measurements of a dummy head, 8,802 directions. It makes the head symmetric, takes out the colour that all directions share, splits each response into a delay and the shortest filter with the same loudness, and fits filters and weights in turn. Errors count relative to the loudness of each tone and evenly over the bands of hearing. A fit that counts plain energy favours high tones, and at 220 Hz the far ear comes out louder.

**Between the samples.** The delay to an ear uses the filter of 8 taps that also changes pitch. While the direction moves, a block fades from the old delay to the new one. That is a small fraction of a sample, so nothing is heard of it.

**Speakers.** Two speakers share a sound by equal power from its side alone. With 5.1 and 7.1 the two speakers next to the direction share it. What has no direction, because it is above or all around, goes to all of them. Nothing is sent to the low effects channel.

**Distance.** `curves::natural` is `close / metres`, lowered a little so that it is exactly 0 at `reach`. Air takes 3 dB at 4 kHz after 100 metres and at 8 kHz after 30 metres, near ISO 9613-1 for a mild day, as one low-pass filter of 12 dB for each octave. The cone uses the same filter.

**Doppler.** The speed comes from how far a place moved in a frame, smoothed over 50 ms. A step faster than sound is a jump and leaves the speed as it was. The pitch follows the physical formula up to 15/16 of the speed of sound. There it reaches 16 times the recorded speed, the most that the core resamples, also together with `Play::pitch`. The number of the shot marks jumps of the listener.

**Four at a time.** The loops that take the time use [four numbers at once](../../raysynapse/sound/four.hpp) with the instructions of each processor, in the same order everywhere. Native and WebAssembly mixes stay within −144 dB of each other.

## Input

Guide: [Keyboard, mouse, gamepads and touch](../input.md).

**One list of events.** Every device posts what happened, with its time, into `Devices`. `poll` hands the list to all `Actions`. A press and a release between two frames are two events, so `presses` counts both and `down` stays true for that frame. Nothing is read as "is it down now", because a slow frame would lose what happened in between.

**Two clocks, one list.** `update` and `step` keep a `State` each and read the same events. A step takes the events up to its own time. The game can turn the camera at the frame rate and jump in fixed steps without counting a press twice.

**A press belongs to someone.** The set that was turned on last is asked first. The action that takes a button keeps it until it is let go, also when sets change meanwhile. A chord wins over its last key alone. A button that was down when a set was turned on starts nothing there.

**Let go or taken away.** `released` means that a player let go. When the window loses the focus, a gamepad is unplugged or a set is turned off, the action is `cancelled`. What was held elsewhere starts nothing when the player comes back, until it has been let go. Sticks go on at once.

**How far and how fast.** A mouse says how far it moved. A stick says how fast to turn. `look` adds the first as it is and multiplies the second by the time, so a frame rate changes neither. Sticks have a round dead zone of 0.12 inside and 0.08 at the rim, stretched so that the strength starts at 0 behind it.

**Which button to show.** A press or a clear movement of another device changes the prompt. After that it stays for a quarter of a second at least, so two devices in use do not make it flicker.

**The sets of a moment.** A step runs a little behind the frame, so each has its own list of sets. An event carries the sets that were on when it happened. A button that closed a menu still belongs to the menu when a step hears of it later. When a game takes no steps for a quarter of a second, it is paused, and what waits is used up without pressing anything.

**Choosing a control.** While `listen` waits, events go to it and not to the actions. A trigger or a stick counts when it moved 0.6 of its way, so a pedal that rests at one end is not taken for a press. What was held before is cancelled, and the release of the chosen key is ignored.

**Saved controls.** One line for each action, toggle or setting that differs from what the game made, by name. Loading starts from what the game made, takes the lines that fit and keeps those it does not know for the next save. So an older version of the game does not lose the choices of a newer one.

**Recordings.** Each event is a line with its time, device, control and value, in the shortest digits that give the same number back. A line `frame` ends what one frame heard. Playback hands over whole frames, so an event on the border of two frames lands in the right one.

**PlayStation and Switch gamepads on Windows.** XInput does not know them. [A thread](../../raysynapse/input/hid-windows.hpp) looks for the few models it can read when Windows says that a device came or went, and opens nothing else. [A part without any system call](../../raysynapse/input/hid.cpp) turns their bytes into buttons and sticks, so its tests run everywhere. Some rules keep the peace with others:

- Steam lists the gamepads that it passes on itself, and these are left alone.
- By Bluetooth a PlayStation gamepad speaks briefly until a game first wants it to shake. Asking for more can disturb other programs until the gamepad is switched off.
- One that hangs on a cable and on Bluetooth is one gamepad. Its address tells, and the cable wins.
- A Switch gamepad is asked for the rest and the ends of its sticks. Empty or damaged answers are not used.
- Only a change of buttons gets an entry of its own. The sticks of one frame share the last value.

Through Steam every gamepad looks like one for Xbox. Steam writes a file that says which one the player holds, so a PlayStation gamepad still gets its own names in prompts.

**TypeScript.** `raysynapse/input` is the same `Devices` and `Actions` in a WebAssembly module of its own. [A bridge](../../packages/raysynapse/native/input.cpp) counts actions and sets, and the script keeps their names. [The generator](../../packages/raysynapse/generate.mjs) takes the settings from the headers and the names of controls from the tables that saved controls use.

**In the browser.** [A script](../../raysynapse/input/input-web.cpp) listens to the page and writes rows of seven numbers. The game drains them once a frame in one call. Gamepads have no events, so they are compared with their last state each frame. The page corrects what browsers get wrong: the DualShock 4 without the standard order, the hat of a joystick as one axis, keys that macOS never lets go while Cmd is held, and the Escape press that ends the mouse lock without a key event.

**On Windows.** [The backend](../../raysynapse/input/input-windows.cpp) hooks the window procedure of the game's window, takes keys by scan code and passes every message on. Raw mouse movement is read in batches on a thread of its own with a hidden window, so a mouse with 8000 reports a second does not fill the queue of the game. The same thread looks for gamepads in empty XInput slots, which can take milliseconds each, and ends a rumble on time also when the game hangs. Gamepads in use are read in `poll`, as late as possible.

**Without a window.** With no window and no canvas there is no backend. Tests, replays and games with a window library post their own events. The scripted runs of the starter do that, so they cannot hear a real key.

## Find the way

Guide: [Find the way](../navigation.md).

**From triangles to ground.** The level is cut into square tiles. For each one, [the builder](../../raysynapse/navigation/build.cpp) turns the triangles into columns of small cells, takes out what is too low, too steep or too near to a wall for the body, and draws polygons around the rest. This part is [Recast with our corrections](../../raysynapse/navigation/recast/README.md). The columns are kept, packed, so an obstacle that comes later is cut out of them and the triangles of the level are not read again.

**The same steps everywhere.** A thread on Windows, or a slice of `update` in the browser, builds the tiles. When they count does not depend on how fast that was: each batch gets the number of a step from the size of its work, and `update` waits for the thread if it is late. So a run and its replay see the new ground in the same step. Sine, cosine, sorting and the order of tables are our own where platforms differ, and fused multiplications are off. Tests pin the sums of the ground and of whole crowds, and both builds have the same.

**The shortest way.** Most games search from polygon to polygon and pull the way straight afterwards, which can leave it on the wrong side of a building. [The search](../../raysynapse/navigation/search.cpp) follows [Polyanya](https://www.ijcai.org/proceedings/2017/0070.pdf): each step is what one can see of an edge from the last corner. So the first way that arrives is the shortest one. Points nearer than a millimetre are one point to it, and a line that is moved to such a point may still turn there. A corner in which two pieces of ground only touch, or could be shut off from each other by a door, is not one place, so nothing that is known about one side of it counts on the other. The ends of blind alleys are marked when ground is built, and the search does not enter them. Where the price of the ground changes, it tries a few places along the border, which is why such ways can be a little longer than the best one. A link is one more step, with its seconds and with the time of the queue in front of it.

**What hangs together** is known before anybody searches, so a goal without a way costs next to nothing. Each tile falls into pieces, and pieces that touch or have a link between them carry the same label. After a change only the pieces around it are looked at. If they may have come apart, [a search from each side](../../raysynapse/navigation/joined.cpp) goes on in turns until the sides meet or one of them has seen everything, and that one gets a new label. So a wall costs what the smaller part has, not the whole world. Blind alleys and corners are kept up to date the same way.

**Long ways in short steps.** `update` goes through a number of polygons and then stops. A search that is not done keeps its state and goes on in the next step with half of the work, while new questions share the other half. If the ground changes meanwhile it starts again with twice the work in each step, so it always ends. An agent sets out straight for its goal until its way is there.

**Hundreds with one goal.** When many requests wait and their goals are within a few metres of each other, `update` takes them out of the queue and answers them with one search. It starts at the goal and spreads in all directions, over links against their direction, until nothing that is left could be shorter for anybody. So each still gets a shortest way and not a direction from a grid. From about 150 people on that is less work than one search each, which the distances tell beforehand. Whoever has a place of its own beside the common goal gets the last metres from a small search there. If its place lies around a corner it is answered alone, since another way may be better for it.

**Bodies of several sizes.** Ground is what one body can stand on, so each body has tiles of its own, built from the same triangles with the same cells. They stand in the same table, far apart, like the platforms below. A wall, a door or a zone marks the tiles of all bodies, and a link has an end on the ground of each body that fits there. So a search for a giant is the same search on other tiles, and it costs what a map with the giant alone would cost. The tests compare the two, to the last bit. In a crowd bodies differ only in their radius and height, and the neighbours are sorted by the gap to them and not by the distance to their middle, or a dog would see a giant too late.

**Jumps.** When the polygons of a tile are done, [the builder](../../raysynapse/navigation/build.cpp) goes along every edge that is not a border of the tile and looks away from it, every half radius. Ground that is within reach is a goal. The body goes there on the curve of something thrown, tried from low to high, and all cells that it sweeps have to be free of the columns. Neighbouring places with the same curve become one stretch, so a ledge of ten metres is one jump and not sixty. A stretch is left out if a search over the cells finds that walking takes no longer. Each tile keeps its jumps in its file and has looked far enough around itself to find them without the others. When tiles appear, both ends are matched with the polygons that lie there and cut where those end. To the search a jump is one more step in one direction. It tries up to six places on the stretch, and the way is pulled straight along it afterwards. If an obstacle is so far away that only the curves of a tile can meet it, that tile is built after the others, a few at a time, so the ground changes first. Until then an agent also tests its curve against everything that is new. An agent runs up without slowing down before the edge and compares the places along the stretch by who else wants to jump there and who stands where it would land. As soon as it is off, the others see it where it will land.

**Low ceilings.** For a body that can crouch, the ground is made with its low height. A second pass takes out what is too low to stand under and keeps the distance to that which it keeps to a wall. Whatever only the first pass has is low ground, and gets a kind of its own beside the one it has. Whoever stands upright therefore has the same ground as in a map where nobody crouches. The search sees low ground as ground with another price. An agent looks 0.3 seconds ahead, or at least one radius, so that it bends down before its head arrives.

**Ground that moves.** Each platform is a space of its own beside the world. Its tiles stand in the same table, four million places further on, so tiles of two spaces are never neighbours and nothing else treats them in a special way. All numbers on deck are those of the ship at rest, which is why a crowd on a ship that turns does the same as on one that lies still, to the last bit. Only questions, answers and agents are turned into the world and back. A search takes the poses as they were when it began, and sees its goal and all short cuts from the space it is in. A link leads from one space to another. The search goes over it at any time, and an agent waits in its queue until the two ends are near each other in the world.

**A world that is not all there.** [The overview](../../raysynapse/navigation/overview.cpp) cuts the world into square regions. A room is ground of one region that hangs together inside of it, and gates lead from room to room: stretches of a border, and links. It keeps the metres between the gates of each room and an outline of every room in cells of a metre. When the ground that is loaded has no way, a search from gate to gate says whether the whole world has one. The path then ends at the last gate that can be reached, or where the loaded ground ends beside a tile that is missing. If all of the next room is there, a door or an obstacle is the reason, and the answer is that there is no way. Without an overview the map remembers which tiles it has had. `stream` and `unload` do three tiles in each step and more when many wait. They hold back for up to ten steps while a long search is on, since that starts again when the ground changes.

**A crowd in one step.** Each agent looks at the next corner of its way and at up to a few neighbours. [The step](../../raysynapse/navigation/walkers.hpp) tries speeds in directions around the wish and takes the one with the least cost: away from the wish, towards a bump, towards a wall. Both sides of a meeting take half of the way around, and both choose the same side. Then bodies that still touch are pushed apart, and the ground has the last word, so nobody is pushed through a wall. All of them decide from the same picture of the last step.

**Who gets stuck.** Somebody who comes no nearer for a while asks for a new way. The ground knows nothing of people, so whoever is held up for two seconds also looks for a way between those who stand near, within four metres for bodies with a radius of 0.3 metres and farther for larger ones, over places beside each of them and the corners of walls. It may lead back first, which avoidance alone never does. If there is none, it walks on slowly and those who are not much heavier make way and return to their place. People who arrive at a taken place stop beside it, one after the other, and a crowd at a goal comes to rest. After a door opens or an obstacle goes, a few agents in each step look whether there is a better way now, so that a thousand do not ask at once.

**Links** have tickets. `room` of them are out at once, and the next one waits at the entrance without blocking those who pass. A link that shuts lets those on it finish.

**Files and saved games.** `bake` writes the tiles as they lie in memory, with a sum of the settings and the version. `load` checks sizes, numbers and neighbours before it takes any. A saved game holds only what changed since: obstacles, doors, zones and links, and for a crowd every agent with its way.

## Fly and swim

Guide: [Fly and swim](../flying.md).

**Cells in a tree.** The rooms are cut into cubes of 64 cells on a side. [A cube](../../raysynapse/navigation/volume.cpp) has 64 blocks of 16 cells, each of those has 64 blocks of 4, and a block of 4 is one number with a bit for each cell. What is free or solid as a whole has no children, so open air costs a few bytes and only the skin of the level has cells. A cell is free if a ball with the radius of the body touches nothing from anywhere in it. So whoever stays in free cells never has to look at a triangle again. Where that would shut a gap of two radii and two cells along an axis, single cells are tested against the triangles once more. At any other angle a gap takes two radii and four cells. Hollow places smaller than 64 cells are filled.

**What changes.** A cube keeps its cells without obstacles. A block or a shut door is cut out of those, and only new triangles make it read the level again. The work is done in slices of up to a millisecond or on the threads of the map, and it counts in a step that follows from its size, as with the ground. If something newer comes while a cube is made, the newer one wins.

**What hangs together** is known for each cube and across its sides. Every connected part has a number, so a goal without a way costs nothing.

**The way.** [The search](../../raysynapse/navigation/fly.cpp) goes from free cube to free cube, the largest there are, and from both ends at the same time. Each step remembers the last corner from which one sees the place where it enters, in the manner of Lazy Theta*, so ways do not follow the grid. What is left of a way counts 1.1 times as much as what is behind. That looks at a fifth of the places and makes ways 0.15% longer. Then the way is pulled tight: each corner moves along the edges beside it as long as that makes it shorter, and goes if both of its neighbours see each other. Every leg is tested in the direction in which it is flown.

**Long searches in short steps.** Up to eight are under way. Half of the work of a step goes to the oldest, and the rest to whoever had least. A search starts again when the air changes. If more than four flyers wait, each of them first gets a stretch: a search that ends after 32 places, and the way to where it would have gone on. The question then goes on from the end of the stretch. Whoever stands is served before those that fly already. A new goal keeps its turn in the queue, so a game can give one in every step.

**A flock in one step.** [Each flyer](../../raysynapse/navigation/flock.cpp) looks at the next corner, eight neighbours and the walls beside it. It tries 14 directions around its wish, then smaller steps around the best one, and takes the speed with the least cost, as people in a crowd do on the ground. Others count only until it turns anyway. Both sides of a meeting take half of the way around, on the same side. Bodies that touch are pushed apart, and the cells have the last word. If it loses sight of its corner it goes back to the line that it left, which is free.

**A group at a goal** gets places like balls in a heap, three radii apart. Two that would both be nearer with each other's place swap them. Who is held up for three seconds pushes aside those that rest, and they come back.

**Out of a wall.** Whoever something is put on flies to the nearest free place that it could see if nothing had been put there, so it stays on its side of a wall. Only if there is none it goes through. Where nothing is loaded it waits.

**Files** hold the cells without obstacles, a sum for each cube and for the rooms around it, and the radius and the size of a cell. `load` checks every number before it takes any.

## Save games and settings

Guide: [Save games and settings](../saving.md).

**One function for both ways.** `fields(Fields&, T&)` names each member once. A `Fields` either writes or reads, so nothing can be saved and then forgotten when it is loaded. Templates turn each type into one of eleven kinds of value, and [the code for those](../../raysynapse/save/fields.cpp) is compiled once.

**The bytes describe themselves.** Each value starts with its kind, objects and lists with their length, and names stand once in a table at the end. So a field that is unknown is skipped, one that is missing keeps its start value, and a tool can show a save as JSON without the game. Rows of numbers stay as they are in memory. Reading checks every length first and stops at 200 levels, so damaged bytes give an error and nothing else.

**Parts.** `Parts::put` packs at once, which is the only work on the thread of the game. A part is then cut into blocks of 256 kB in [the LZ4 format](https://github.com/lz4/lz4/blob/dev/doc/lz4_Block_format.md), each with an XXH64 fingerprint. A copy of `Parts` shares them. A part with the same fingerprint as before keeps its blocks, so a second save compresses only what changed.

**A turn in place of a lock.** Each save has a number that grows, about the time in milliseconds. The store remembers the one it last saw in a slot and writes only over that one. Another tab, another copy of the game or a cloud service leaves a different number, and the answer is `changed`. A lock would stay when a tab crashes.

**On Windows** [one thread](../../raysynapse/save/files.cpp) writes a new file, asks the disk to keep it, and renames it over the old one after moving that aside. A test ends the program after each of these steps in turn. The next start finds a whole file each time, and finishes an exchange that was interrupted.

**In the browser** [a script](../../raysynapse/save/web.cpp) writes to IndexedDB: the head of each save in one table, so that a list reads nothing else, and the blocks in another. One save is one transaction with strict durability. It goes in pieces of a megabyte, one after the other, so that no frame copies all of it. Everything stored is a list in a fixed order, because the release build shortens names, and the next version would shorten them differently.

**When the page goes away** there is no time for an answer. The store then gives everything to the browser in one go and ends the transaction itself. Safari still cancels it when a tab closes, and a save that waits for another one never begins in any browser. So each waiting save up to 2 MB also goes into `localStorage` as text, which needs no answer. The next start puts it in place if the slot still has the turn that it had then, and drops it otherwise.

**Settings** are JSON in one file or one entry of `localStorage`. Before writing, the text is read again and only the names that this run changed are replaced, so two tabs keep each other's choices. In Chromium a tab can still read the old text for up to about 0.4 seconds after another tab has written, so of two changes within that time the first can be lost. A line that a person broke costs only itself where possible, and the text before is kept beside it on Windows.

**TypeScript.** `raysynapse/save` has the store and the settings in a WebAssembly module. [The script](../../packages/raysynapse/src/values.ts) writes and reads the same bytes itself, which is faster than handing over one member after another, and a test sends every kind of value through C++ and back.

## Physics

Guides: [Bodies that fall and collide](../physics.md), [A character that walks](../walking.md), [A character that falls](../ragdolls.md) and [Cars, bikes and tanks](../vehicles.md).

**Jolt behind our own interface.** [jolt.cmake](../../raysynapse/physics/jolt.cmake) fetches one release by its hash and compiles its files into `RaySynapse::physics`. No public header names a type of it, so a game sees neither its headers nor its flags, and a later version changes nothing for a game.

**The same result everywhere.** Jolt is built for equal results: no fused multiply and add, its own sine and square root, and one order of work whatever the number of threads. Our own code follows the same rules. A test runs 400 bodies, joints and a character for five seconds and compares one number, made of the bits of every place and speed, on ARM, x86 and WebAssembly, with one thread and with several. The authors of Jolt put the cost at 8% of the time of a step.

**Equal steps, smooth places.** `update` counts the time and takes whole steps. Each body keeps its place before and after the last step, and `where` blends the two. So what is drawn is up to one step old. A body that `place` moved does not blend.

**Handles.** A body is a slot, a version and a number of its world. A call with a body that is gone, or that belongs to another world, finds a different version and returns false. The slot is the number of the body in Jolt too, so no table stands between them.

**Fast bodies.** Jolt sweeps a fast body along its way, but only its shape as it is turned at the start, and not when it spins. So after each step a ray goes from the old to the new centre of each body that moved. If it crosses something that stands still, the body goes back to where the ray hit. 9,000 random bodies at up to 400 m/s all stayed above a floor 1 cm thick.

**Edges inside a floor.** A box that slides over a mesh can catch on the edge between two triangles. Jolt can remove those contacts at the cost of memory and time, so this is only on for meshes, heights and compounds, and not for the pile of boxes on top of them.

**Contacts as news.** Jolt calls back from several threads and for each pair of parts. The world collects this, merges it by pair of bodies and sorts it. A game hears `began` once when two bodies touch and `ended` once when they part. In between it hears `hit` in each step in which parts of the two meet faster than `Settings::hitSpeed`, 1 m/s by default. The part with the largest impulse gives the place, the speed and the materials.

**Characters.** The character is not a body that is pushed. It is a capsule that is swept along its wish and slides along what it meets. Some rules keep it calm:

- It moves in the frame of the ground below it. After the step it is carried by the way that this ground really went, so it stands still on a lift to the last digit.
- The slope of the ground before it sets the vertical speed, so 4 m/s are 4 m/s uphill, downhill and on stairs.
- On its round lower end a steep contact can be the edge of a flat step. Then it counts as ground.
- When the ground falls away by less than `stair`, it is put down on it. After a jump it is not.
- `where` lags behind a stair and catches up within `smooth` seconds.

**Large pieces.** Jolt tells less exactly where something touches a piece that is kilometres long. On one box of 4 km a wheel at rest jumped by several centimetres. So triangles with an edge above 250 metres are cut in half until none is left, and a box above 500 metres becomes such a mesh.

**Memory.** Jolt needs scratch memory in each step. One block grows to the most that was ever needed and is used again, because asking the system in every step made eight threads slower than one.

**Levels.** `LevelBodies` splits the work: reading the nodes, making the shapes and adding the bodies. Shapes take the time, belong to no world and can be made on any thread. Bodies are added in batches that are sorted into the search tree at once.

### Saves of the physics

**Two halves.** A save has a list of what there is (bodies, their settings, joints) and a list of how it moves. The first half changes only when a body or a joint does, so saves share it.

**All that a step reads.** Jolt can write its state, but leaves out what a game sets: springs and limits of motors, gravity of a body, the order of joints, the free places in its list of bodies and the friction that a tyre had in the last step. The world keeps these and puts them back in the same order, because the order of work changes the last digits.

**Joints from one description.** A joint that is built from places in the world rounds differently after its bodies moved. So each joint is made from places inside its two bodies from the start, and is built again from the same numbers.

**Names.** A body is a slot and a version. The world hands out the slots itself, so a body that comes back has its old handle, and one that came later has none.

**Read first, change later.** `load` checks a sum over all bytes, reads the whole list and finds a shape for every body before it touches the world. A shape is compared by a short number made from its geometry.

### Things that float

**What is under water.** Each step finds the bodies in the box of the water, and works out how much of each shape is below the surface and where the middle of that part is. The water pushes there with the weight of what it lost, so a ship with a low weight rights itself. For a capsule or a cylinder Jolt uses the box around it. That box stays level while the shape rolls around its axis, so its corners do not hold a log or a wheel.

**Waves.** The height of a wave is known only where it is asked for. So every body over the area of the water is looked at, however high it is, and a wave can have any height. For a body that is awake, five heights at its middle and its four sides give one plane that fits the water there. A body that is long against the wave rides on the average. For a body that sleeps, one height at its middle tells whether the water has changed.

**Lift and drag.** The drag of a body is the area that it shows to the passing water, times the square of the speed. What turns is slowed by the area that its sides sweep. The water surface acts as a spring: the deeper a body lies, the harder the water pushes, by the area that the surface cuts from the body.

Forces taken from the start of a step are unstable for light bodies and long steps. So lift and drag are solved together for the end of the step. For the length of the step the stiffness of the surface and the drag count as mass and inertia of the body. This is stable for every mass, size and step, and every body comes to rest at the draught of its weight. The water acts after characters and vehicles, so it knows the forces that they and the game apply, whichever was created first.

**The stiffness of the surface** follows from the area in which it cuts the body. That area is at most the one that the bounding box shows from above. For a convex shape it is also at most three times the volume under water divided by the depth, as for a cone, and the smaller bound counts. Other shapes use only the first, because a plate with a keel cuts the surface with far more than its depth suggests. A body that is wholly under water has no such area. Its lift is spread over the way up, so a light body comes close to the surface in one step and does not jump out.

**Sideways** the surface does not hold a body, but Jolt has one mass for all directions. So the step gives back what the larger mass takes from `World::force()` and from the drag, and both have the same effect at every length of a step. Contacts and joints act on the larger mass. That is why a light thing gives way slowly to the side.

**Turns** are solved along the principal axes of the inertia. Locked axes are those of the world, so a body that has one is solved along the axes of the world. All its turns then share one factor, the sum of what each axis needs. That is stable for each of them, and a turn around one free axis still moves the other as the inertia demands.

Bobbing, rolling and pitching end by themselves with a damping ratio of 0.2. This stands for the waves that a moving body sends out.

**Rest.** Things sleep on calm water. Each remembers how high the water was, and wakes up when it is 1 cm different, or gone.

### Moving the world

`World::shift` adds the same to the place of every body, to what a joint on the world hangs on, and to what characters, water, ragdolls and pieces remember. Speeds, sleep and contacts stay, because contacts are kept from the bodies' own point of view. Places are rounded to what the new distance can hold, at 1 km by less than a tenth of a millimetre. Waves are asked for the old places, so they do not jump.

### Things that break

**One body until it is hit.** All pieces are one compound, so a wall costs as much as a box. The part that keeps its hold, or the largest one, keeps the body with its handle and its joints. Others become bodies of their own, with the speed that their place in the old one had.

**Joints from faces.** Two pieces hold each other where their faces lie against each other. The area of the common part is the strength of the joint, by the average of all. Contact with an edge or a corner counts only for a piece that has nothing better.

**A blow.** It counts fully within the size of a piece and falls with the square of the distance beyond, so four times the blow makes a hole twice as wide. Each joint remembers what it took. A part up to `BreakSettings::tap` of its strength, 15% by default, leaves no trace, so nothing breaks because somebody leans on it. At 0 the damage of every blow adds up.

**Who goes on.** The step that finds the contact treats a wall as if nothing could move it, and the ball loses all its speed. Once the wall gave way, what is left of the blow after the joints took theirs is shared between the two by weight. So a car keeps nearly all of it and a ball little. A piece leaves at most at the speed of the body that struck it. `Breakables::hit()` has no such body, and the pieces near the blow take all of what is left, without a largest speed.

**Weight.** With `carries`, the weight of each piece flows through the joints to where the wall is held, as current flows through wires. A joint that has to carry too much breaks, one round in each update, so a roof comes down in steps. It counts weight and no leverage.

### Ragdolls

**Two sources of a pose.** The clips play on a player that belongs to the ragdoll. While they lead, each limb is a driven body that follows its bone. When it lets go, the limbs fall, and the bones follow them. Bones take only the rotation of their limb, and the hips also its place, so an arm never gets longer when a joint gives way under a hard blow.

**Limits from clips.** All clips are read 15 times a second. For each joint this gives the middle of its turns, the direction in which it swings most and how far. The name of the bone adds what a joint of that kind can do at least: a knee bends one way and hardly across, a shoulder nearly everywhere. A knee that the clips bend a little gets the rest of its range on the same side.

**Muscles.** A motor in each joint pulls to the pose of the clip. Its strength is a multiple of what holds the limb up against gravity, so one number suits a finger and a leg. The muscles of a limp character tire.

**A blow.** The branch below the hips that holds the limb, the upper body or one leg, becomes free bodies with strong muscles. The rest stays driven. A hit on the hips goes to the heaviest branch. The limb takes the whole impulse of `hit()`, and the joints pass it on, so a bullet in the hand moves the arm. No largest speed applies to the limb. The muscles start at half of their strength, and in the last quarter of a second the branch blends back into the clip.

**Getting up.** The character is turned so that the line from hips to head in the first pose of the clip lies along the body on the floor, and it stands on the ground below. From there the pose blends into the clip.

**Steady joints.** A ragdoll asks for 20 rounds of the solver in place of 10, and its limbs have four times their moment of inertia. Together that keeps its joints within 2 cm in a fall.

### Vehicles

**One body and rays that are as thick as wheels.** Jolt moves the body, and each wheel is a round tyre that is swept down along its spring. The wheels are not bodies.

**What we changed in Jolt's tyres.** Three things, all in our own file:

- On flat ground Jolt takes any point along the width of the wheel. That pulls the car to one side. We compute the point from the slope of the ground.
- The edge of a curb pushes a wheel back along its tilted normal, and the damper took the speed of the car for that of a bump: 165,000 newtons on a wheel that carries 3,400. On an edge the direction is now mostly up. The worst is 12,600.
- Its curve gives no grip without slip, but the solver removes all slip in one step. So a tyre held in every other step only. Our curve holds from the start.

**Grip.** It is that of the tyre times the friction of the ground over 0.6, the default friction. Neither this product nor the friction of the ground has an upper limit. A tyre that locks or spins holds against the way it slides and has little left for the side. That is what makes the handbrake work.

**Help.** Each step knows what every tyre holds now. The brake of each wheel and the engine stay just below that. The wheels turn only as far as the tyres can follow at this speed on the ground below them.

**Fitted defaults.** The springs, brakes and engine follow from the weight, so a cart and a truck both drive with the same few lines.

## Quality tiers and touch

Guide: [Choose quality and use touch controls](../reach.md).

**What the checks cover.** `node --test examples/starter/starter.test.mjs examples/starter/reach.test.mjs` covers the first preset, the measurement before play, the size of the picture, automatic quality, the note about a start that ended the page, the wait for shaders, manual overrides, eight stick directions, simultaneous presses and loss of focus. No browser or GPU starts.

On a device, `controls.mjs` checks 120 frames, three unavailable-device cases, two fingers at the C++ input boundary, cancellation, rotation and saved choices. `reach.mjs` checks that every preset keeps the pixels of the display, that a lower one draws a smaller scene, and that the character moves.

**How the first preset is chosen.** The [browser policy](../../examples/starter/template/host/web/support.js) starts at Low for software graphics, two or fewer cores, or 4 GB of memory or less. Otherwise it reads the adapter's texture and buffer limits. Below 8192 pixels on a side it starts at Low. From 16,384 pixels and 1 GiB per buffer it allows High, and everything in between starts at Medium. Where the texture limit is missing it allows High for reported NVIDIA or AMD graphics and Medium otherwise. The limits do not say how fast a device is. A phone or a tablet therefore gets Medium at most, and graphics that share the memory of the processor start at Medium even where High is allowed. Windows reads the free graphics memory once after setup: Low below 1 GiB, Medium below 4 GiB or without a reading, and High above.

**How the browser measures before play.** In Auto the page draws single frames behind the loading cover and waits for the graphics card after each, up to 28 in at most 0.4 seconds. The first four do not count. Other programs can delay some of the rest, so the lower quartile counts. A browser can report the end of the work late, so the page first waits a few times without any work and subtracts that time. Where such a wait is longer than a frame at 60, the measurement says nothing and the first guess stays. Where the result would lead to a lower step, the page measures again and the shorter time counts.

From the estimated work of each step the page takes the best allowed one that fits the time between two frames at its target rate. The measured step and the lower ones may take 90% of that time, and a higher one 72%. This can lead from Medium up to High on a laptop. A step better than the first guess is measured too, and can then only stay or go lower. Windows does not measure before play.

**The picture and the scene.** Every preset draws a picture with all pixels of the window, so text stays sharp. What changes is the size of the scene in it: 100% of each side at High, 67% at Medium and 50% at Low, [rebuilt to the full size](../lighting-motion.md) over several frames. `host::sceneScale` has the value for a pipeline of your own. A window beyond the largest side keeps its shape and is enlarged. That side is 8192 pixels, or the texture limit of the browser's device where that is smaller. `largeLimits` asks the browser for the largest buffers of the adapter and for images up to 16,384 pixels on a side, because its defaults are 256 MB and 8192 pixels.

The picture has to fit the memory too. The images of a view take 54 bytes a pixel, whatever the size of the scene. `mostPixels` in [resolution.hpp](../../examples/starter/template/host/resolution.hpp) keeps 8 MiB of the free graphics memory for small render targets and divides the rest by that. It assumes 768 MiB where less is free or nothing is reported, as in a browser. That is enough for every pixel of a 5K display. With those 768 MiB a 6K display gets 85% of each side, enlarged, at every preset.

**The steps of Auto.** `steps` in [resolution.hpp](../../examples/starter/template/host/resolution.hpp) is the one table for both players, best first. Its six steps are estimated to take 1, 0.6, 0.47, 0.35, 0.25 and 0.11 of the time of the first. The scene gets smaller before the preset changes, because that needs no other programs and removes no effect. Only the last step draws a smaller picture, 67% of each side. The first step aims at the rate of the display up to 120 frames a second, and the others at 60.

**How Auto moves.** `Pace` on Windows and `pacer` in the browser follow the same rules. They judge frames in groups of 20, and a frame is late when it misses its target by a third of a refresh. Late groups lead to the first lower step that fits the measured time. A lower preset follows only after a smaller scene of the same preset, where there is one, made the frames shorter. After six seconds on time the step above is tried, but only within the same preset, so just the scene gets its size back. A higher preset changes what the player sees and can stop the game for a moment, so it waits for the next start. The browser also knows the time of the graphics card, and waits 30 seconds if that says the step above does not fit. A step that fails is not tried again before the window changes.

Less work does not always help. If the frames are not 15% shorter at the smallest scene of a preset, at the last step or at less than half of the work, the display, the processor or the browser sets their pace. The earlier step returns, and the next try needs four times as many late groups. A frame then counts as late only if it is clearly longer than that pace. This ends when the frames have been on time for a while. Otherwise it ends after one minute, and after 4 and 16 minutes the next times, because the graphics card can be the limit by then. Where the browser reports that the card has time left, nothing is tried again. Without this rule the quality would fall to the last step on a computer whose graphics card is idle.

An upscaler sets the size of the scene itself, so a smaller one from the table would change nothing, and this rule would keep a slow card at High. While one draws, `autoSteps` joins the rows that differ only in that size. High, Medium, Low and the smaller picture remain, at an estimated 1, 0.78, 0.56 and 0.25 of the time, all for 60 frames a second. High and Medium have one step then and no smaller scene to compare with. Auto tries the lower ones first, and goes back to the preset it came from if even the smaller picture does not help. A preset does not come back once it has helped, so a few heavy seconds must not cost it: the first try needs three times as many late groups, or five seconds of them in a slow game. Heavy scenes that are shorter and come back again and again can therefore stay at the higher preset.

## Devices and browsers

Guide: [Devices and browsers](../devices.md).

**What was run.** Earlier checks on one Windows 11 computer with a GeForce RTX 4090 are recorded below. See [the merged player checks](../progress.md#integrate-the-two-game-workflows) for the current starter.

| Browser | Starter | District |
|---|---|---|
| Chromium 160 | Plays. Starts at high | Plays. Its [check](../../examples/district/README.md#check-it) passes |
| Edge 159 | Plays. Starts at high | Not run |
| Firefox 162, the build Playwright installs, in a window | Plays. Starts at medium, because Firefox does not name the graphics card | Not run |
| The same Firefox without a window | Stops before the download with "no graphics adapter is available" | Not run |
| WebKit 27.2, the build Playwright installs | Stops before the download with "cannot show 3D graphics with WebGPU" | Not run |

These checks did not cover Mac, phone, tablet, Linux or laptop graphics. [The guide](../devices.md) lists what has been verified since, such as a MacBook Air. Touch was tried with emulated fingers in Chromium and Edge on the desktop. No real touch screen was used. The Windows player was run on the same computer only.

**When the page starts to draw.** The browser compiles the shaders in the background. The page waits while the number of unfinished ones changes and for ten seconds after the last change. Then it draws, and the rest compile on the way. A slow computer that still makes progress therefore does not start with long stops, and a shader that never finishes does not keep the game away.

**How the page checks its guess.** It takes the rate of the display from the frames while it loads, and [measures the graphics card](#quality-tiers-and-touch) behind the cover. The first second of play does not count. From then on Auto changes the size of the scene, and lowers the preset where that is not enough. The page tells the player when it lowers the preset. The next visit chooses its start anew.

**A start that ends the page.** A browser can close a page that takes too much memory, and the page cannot report that itself. So it leaves a note in the storage of the browser before the game starts: the key `quality.start:` with the path of the page, and the preset with a question mark and the day. A choice in the menu writes the note again. It ends after five seconds of play, when the player leaves, or on an error that does not come from the graphics device. A hidden page has no note, because it can wait for hours while another page of the game reads it.

A note that is still there on the next visit means that the start failed. Auto then goes no higher than the preset below the one that failed, and Low stays Low. If the player had saved the preset that failed, that choice is removed and the page says so. The same key keeps the limit without the question mark, with the day of the failed start. It holds until the player chooses a quality, and for at most 30 days, because a page can also end for another reason than its quality. The guide lists [what the browser stores](../reach.md#what-the-browser-stores).

**A start that fails.** The page shows the error and does not try another quality by itself. If the error came from the graphics device before the note ended, the note stays and the next visit starts lower. On Windows, Auto sets the game up at High, and once more at Medium when the graphics memory is not enough.

**What the repeat check does.** [reach.mjs](../../examples/starter/review/reach.mjs) reports the starting quality, changes it in the box, compares the size of the scene at each preset, removes WebGPU to read the message and moves the character with emulated touch, checking that the floor moves past. The `JSON.stringify(game)` line from each device holds what decides the next step.

**Touch on the page.** Use the stick to hold W, A, S and D. Press the Space button with a second finger. You can also drag from the left half to move, drag on the right to look around or tap on the right for Space.

## Loading

Guide: [Load packs from memory or in the background](../loading.md).

**Decoder ownership.** `sceneDecoder` copies `magic` before it returns. You can change or free your string straight away and copy or move the decoder.

**Deferred mip chains.** The [file reader](../../raysynapse/assets/pack.cpp) checks the range at load time and keeps the absolute path, file size, modification time and byte range. It opens a fresh handle per read and checks the timestamp on both sides of the read. Keep the pack immutable. Matching length and timestamp alone cannot establish equal content. The [upload](../../raysynapse/device/transcode.cpp) materializes a temporary copy. Universal textures also need the resolved image. The read-ahead queue charges for both, with a 256 MiB budget and room to handle a single larger image. The image being consumed, temporary transcoder storage and device uploads have separate lifetimes.

**Large scene buffers.** [Direct3D 12](../../raysynapse/device/d3d12/geometry.cpp) copies an oversized vertex or index buffer into its final allocation in pieces. It waits for the copy fence before refilling the same 96 MiB staging buffer. Smaller buffers still share submissions. Baked light goes directly into staging with a neutral value for vertices past the supplied range. Texture footprints and in-flight edits use their own staging rules.

**Scopes and readers.** `CancelScope` applies to every read on its thread while it is alive, including reads from a `Reader` opened earlier. A `Reader` that leaves the scope no longer observes the flag.

**Transcoding cost.** Transcoding allocates a temporary buffer of the resolved GPU format size per mip. Measured in Release on one desktop CPU (`raysynapse-transcode-tests`, varied multi-mode UASTC 4×4 blocks covering modes 12, 19, 27, 28, 31): **16.79 ms** on first use (includes one-time `basisu_transcoder_init` lookup table setup), then steady-state **11.25 ms/MP** (BC7), **5.17 ms/MP** (ASTC 4×4) and **6.56 ms/MP** (RGBA8) single-threaded. See [Compressed textures for every WebGPU device](../../raysynapse/assets/README.md#compressed-textures-for-every-webgpu-device) for the design rationale, byte budgets and limits.

**What the tests cover.** The [stream test](../../raysynapse/assets/stream-tests.cpp) compares byte and file loads, rejects truncated and trailing data, checks bounded cooperative steps, stale replacement, scoped cancellation, decoder ownership, byte limits and failed loads that keep the running scene, and runs the worker cases when threads exist. The [actor byte test](../../raysynapse/animation/byte-tests.cpp) does the same for `appendActor`.

**One parser.** Both forms of `loadScene` and `appendActor` share one parser with the same format, validation, limits and error messages. Byte and file loads throw `std::runtime_error` with matching messages on identical options.

**Replacing a job.** A new `submit` returns at once and never waits for the old decode. Results from replaced tickets are discarded and never reach `poll()`. The decode runs on the worker or inside `poll()`.

**Deferred views.** Capturing a pointer, span or `string_view` by value copies the view and leaves its target behind. The innermost `CancelScope` applies.

**Browser fetch.** The fetch runs during gameplay and the stream decodes on a later frame.

## Frame statistics

Guide: [Count frame work on the CPU](../frame-stats.md).

**What the Pipeline snapshot observes.** The instrumented encoder observes the actual opaque and transparent camera draws on D3D12 and WebGPU, including material splits and repeated transparency draws. Each call overwrites the destination and releases the pointer before returning.

**Night Shift target bytes.** In [Night Shift](../night-shift.md) the monitor is charged once. **G** shows active and idle MiB rounded individually. Narrow views omit the total.

**How the forward prediction works.** `FrameStats` reads your scene and the prepared packet. It never touches the GPU, allocates or adds a pass. It depends only on the `raysynapse/render` headers, GLM and the standard library. The pass counts come from running `render::encodeInstances` with `scene.instanceRuns` on `packet.opaque` and then `packet.transparent`, the same call the D3D12 and WebGPU devices make for a direct packet. The totals predict that direct CPU encoding, including culling holes that split a run and back-to-front transparency that prevents merging. The prediction holds for a successful, unmodified direct submission. Night Shift uses direct offscreen targets on both D3D12 and WebGPU.

**GPU-driven packets.** When `packet.gpuDriven` is set, `record` returns `Status::gpuDriven` and leaves the totals unchanged, whatever the value of `Config::gpuCulling`. That option only lets `Device::render` draw such packets. `Device::renderTo` always refuses them. Before counting, `record` also rejects the packets both calls refuse on sampling, wireframe and instance count. Temporal and progressive sampling are rejected, and `packet.instances.size()` must equal `scene.draws.size()` exactly, so a packet with extra entries is rejected too.

**Overhead.** `record` scans every `packet.wireframe` flag, validates every opaque and transparent ID once, then makes one `encodeInstances` scan with counting callbacks. The cost is linear in the material count plus the visible draws, with no allocation, locks or GPU work.

**HUD counts.** `displayStats` values describe one frame and do not accumulate, so keep them apart from the `FrameStats` totals.

**Early timestamps.** Counting a timestamp up to 1 ms early, or a quarter period if shorter, as on time absorbs callback jitter and does not move the grid. 50 at 120 Hz alternates between two and three refreshes.

**What the tests cover.** The [standalone tests](../../raysynapse/device/frame-stats-tests.cpp) use a real `Renderer` on empty, repeated and nonrepeated placements, hidden copies and disabled batching. They also cover every rejection with unchanged totals, the 2^53 bound, timing with an exception, and reset. The rejection controls include temporal and progressive sampling and instance buffers shorter or longer than the scene. A passing run prints `frame-stats: all checks passed`. The [pacing tests](../../raysynapse/device/pacing-tests.cpp) use synthetic timestamps. They do not measure a real display or sleep. A passing run prints `pacing: all checks passed`.

**Counting rules.** Duplicate IDs are counted as submitted, as the device would draw them. A range whose index count is not a multiple of three contributes the whole triangles only, matching a triangle list. `binds` counts the material-run callbacks. Each device sets one material table or bind group per callback.

**What `FrameStats` does not count.** GPU execution time, completion time and frame pacing. Shaded fragments, overdraw, vertex invocations and depth rejection: `pixels` is only the target size. Shadow maps, shadow pages, light, bounce, resolve, display finish, particle and custom passes. Pipeline state and index buffer changes, uploads, skinning, descriptor writes and memory. Draws culled before the packet: only submitted IDs count. HUD quads and batches: read `device.displayStats()` for those. GPU-driven packets, and frames that `Device::render` or `Device::renderTo` drops or rejects.

**View size.** `Device::render` also requires the view at the current device size, and `Device::renderTo` at the size of its target. The collector cannot see either.

**Timing on D3D12.** `Device::render` can wait for a frame slot and for presentation, so the figure can include display pacing. `Device::present` submits what `renderTo` recorded. Neither backend reports when the GPU completed the work.

**Sleep overshoot.** An overshooting Windows sleep delays or skips frames.

## Shapes and words in the world

Guide: [Draw shapes and words in the world](../debug-draw.md).

**Sources.** [Shapes](../../raysynapse/render/debug-draw.hpp) · [Constants](../../raysynapse/device/debug-draw.hpp) · [Shader](../../raysynapse/device/shaders/debug-draw.slang) · [Drawing](../../raysynapse/device/passes/debug-draw.hpp) · [Tests](../../raysynapse/render/debug-draw-tests.cpp)

**One list.** Every shape becomes lines and triangles of 48 bytes. Faces come first, then lines, then letters. The vertex program reads the list by number, six corners for each entry, so all shapes are one draw without a vertex buffer.

**Lines.** The program cuts a line at the near plane and lays a rectangle around it on the screen. Each pixel measures its distance to the line, which gives round ends and smooth edges at every width.

**Depth.** The shapes come after the output pass, below the HUD, at the size of the output. The resolved picture holds the distance of the visible surface beside its colour, so a pixel knows whether something stands in front. A line counts as hidden only if that is so at the pixel and at its four corners, because a line on a slope is wider than the place it stands for. The room between shape and surface is one centimetre and a 256th of the distance.

**Time.** There are three lists: of this frame, of the last fixed step and of shapes with a duration. `step()` empties the second one. A shape from a step therefore stays through frames without a step, and two steps in one frame do not draw it twice.

**Letters** are strokes on a grid of 4 by 6, drawn for this file. They become lines in the plane of the camera, sized by their distance.

## Picture layers

Guide: [See the layers of a picture](../picture-layers.md).

**Sources.** [Names](../../raysynapse/device/picture-layers.hpp) · [Shader](../../raysynapse/device/shaders/picture-layers.slang) · [Programs of the browser](../../raysynapse/device/webgpu/scene-pass.cpp) · [Tests](../../raysynapse/device/tests.cpp)

**Where a layer is taken.** The camera programs work out the surface of a pixel first: its maps, its host shader and the way it faces. A layer of the surfaces ends the program there and writes display colours. The resolve passes them on without tone mapping, history or sky. `light` replaces colour and metal by grey and goes on. `faults` goes on too and tests the bits of the result, because a compiler may assume that every number is finite. Layers 1 to 5 are colours of the resolve.

**What is turned off.** `revealLayer` runs before anything else in a view. It takes out averages over frames and footprints for layers that show values, and sharpening, bloom and lens blur for all of them.

**Programs in a browser.** The largest camera program is close to what Apple's compiler accepts: with the layers in it, one with a surface shader made that compiler stop. So no usual program has them. Every program remembers how it was made. When a view shows a layer, the draw loop asks for the same program with other parts: only the surface and the layer, or the light as well. The view shows the finished picture until every program it drew with has its other version. On D3D12 the other layers sit in all programs behind a branch; `clusters` swaps in `cluster-layer-vs.dxil` in pipelines built on first view.

## The report of a stopped graphics card

Guide: [Know why the graphics card failed](../graphics-failures.md).

**Sources.** [Report](../../raysynapse/device/lost-device.hpp) · [Windows](../../raysynapse/device/d3d12/context.cpp) · [Browser](../../raysynapse/device/webgpu/watch.hpp) · [Tests](../../raysynapse/device/lost-device-tests.cpp) · [Tests on Windows](../../raysynapse/device/d3d12/failure-tests.cpp)

**Marks.** A buffer of a lost device cannot be read any more, unless its memory belongs to the program. So the marks lie in memory from `VirtualAlloc`, which the device opens as a heap. Each step writes the number of its submission twice with `WriteBufferImmediate`: once when it begins and once when all its work has ended. Eight submissions take turns. A place that has the number is done, one that has an older number is not, so nothing needs to be cleared.

**The report.** After a failure, the oldest submission with a step that has not ended is the one. A step that began and did not end was running. Where every call may fail, one place asks: `check` sees the code of a stopped device, finds the context that has stopped and throws `DeviceLost`.

**No memory for one frame.** On Windows, whatever a frame can do without asks for its memory before the command list opens. The rest can be refused later, by a new body, a fire or a painted picture. `Unsent` in [transport.cpp](../../raysynapse/device/d3d12/transport.cpp) then closes the list, waits for the frames on their way and takes back what the passes had noted, because its commands never ran: the pose in the trees of the rays, uploaded glyphs, the light of the last exposure. The picture starts without a history. Ambient occlusion and fog write theirs down after the submission, so they go on from the last picture. An open sky works on its light and clouds over many frames, so on every graphics API it keeps a copy of its plan and goes on from the frame before. Images that the lost frame replaced come back. [The test](../../examples/kit-check/README.md#a-card-without-memory) refuses every piece of memory of a frame once.

**A new image or buffer on Windows.** Make it with `Context::create` or `buffer`, under a name that a game developer understands, because the error quotes it. If the frame can do without it, ask with `tryCreate` or `tryBuffer` before `slot.begin` in `record` instead, and say in the state what is missing. Whatever a pass keeps from frame to frame, such as a size, a history or "has been drawn", holds only once the frame is sent: write it down after the submission, or give the pass a `lost()` that takes it back and call that in `giveUp`. Make the images and buffers of a new size before you let go of the old ones, so that a refusal halfway leaves the view as it was. Then add a scene that needs the new memory to [refusals.cpp](../../examples/kit-check/refusals.cpp).

**In a browser only some parts go on without memory.** There `CreateBuffer` and `CreateTexture` always give an object, and a refusal is reported later. These parts wait for the answer: the images of the window and of render targets, the finer history, shadow pages, clusters, the depth pyramid, occlusion culling, gas, and changed images of materials. They keep what they had before or are left out. Any other pass keeps a refused buffer as if it were good, so what it draws can stay away until the buffer is made anew. A new pass there asks with an error scope for `OutOfMemory` around the calls, and forgets the size that it noted when the answer is no.

**Wrong addresses.** With the debug layer, Windows keeps the names of memory that lies, or lay, at an address that a shader used wrongly (DRED). Its own record of steps is not used, because ours has the names of the profiler and costs less.

**Messages.** The debug layer stores what it finds, and the renderer reads the store at the calls that already waited for it. The text of a message is its key. The first goes to the log and the rest are counted.

**Browser.** `uncapturederror` and `device.lost` fill a list on the page's side, and the next frame takes it. The page can listen to the same device. WebGPU tells nothing about how far the card came, so the names of the newest submission are all there is.

## Looking back

Guide: [Look back at what just happened](../look-back.md).

**Source.** [History](../../raysynapse/render/debug-history.hpp)

The list of shapes is cut into pieces of about 64, and a cut falls where the content of a shape says so. One more shape at the start of the list therefore leaves the other pieces as they were. A piece that the frame before also had is shared. A new one is written in runs of the same look, and a line that goes on from the last one stores one point. Nothing is rounded.

When the memory is full, the frame loses its shapes whose loss leaves the smallest gap for its age. So the last second stays complete, and the frames of ten seconds ago are farther apart. The method follows the [in-game scrubbing of Treyarch](http://www.gameaipro.com/GameAIPro3/GameAIPro3_Chapter06_Debugging_AI_with_Instant_In-Game_Scrubbing.pdf), which also keeps the primitives of a frame and not the game itself.

## Own panels

Guide: [Draw your own tools over the picture](../own-panels.md).

**Source.** [Interface](../../raysynapse/device/last-pass.hpp)

After the HUD all three backends open one more pass on the picture of the window, without clearing it, and call `LastPass::draw` with borrowed handles. On Vulkan the header includes the core Vulkan types. Record commands in the current subpass and leave the render pass and command buffer open. On Direct3D 12 your code may set its own descriptor heaps and root signature, because the renderer draws nothing into that command list afterwards. It only readies the picture for presentation. Like debug shapes, the object does not touch the history of the view.

## Frame capture

Guide: [Record a frame for RenderDoc or PIX](../frame-capture.md).

**Sources.** [Calls](../../raysynapse/device/capture-tool.hpp) · [Requests](../../raysynapse/device/capture-tool.cpp) · [PIX](../../raysynapse/device/d3d12/capture-tool.cpp)

Nothing is linked. The renderer uses RenderDoc only when the tool is already in the process (including an injected [Vulkan layer](../../raysynapse/device/vulkan/capture-tool.cpp)), through version 1.1.2 of its [in-application interface](https://renderdoc.org/docs/in_application_api.html), which later versions keep. PIX needs its library in the program before the first call to Direct3D 12, so `prepareCapture` loads the newest installed one, as [its makers describe](https://devblogs.microsoft.com/pix/programmatic-capture/). In a browser the same calls answer that no tool is there.

## Pause and inspect

Guide: [Pause the game and look at one thing](../pause-and-inspect.md).

**Sources.** [Time](../../raysynapse/render/time-control.hpp) · [Keys](../../raysynapse/input/time-keys.hpp) · [Inspector](../../raysynapse/stage/inspect.hpp)

`TimeControl` holds no clock. It turns the real seconds of a frame into those of the game, so a test can drive it too. A step gives the same seconds each time, whatever the frame took. `Stage::part` reads the level that the last camera chose for a copy, and does not choose one itself.

## The check for a slower build

Guide: [Check if a change made it slower](../measure.md).

**Sources.** [Comparison](../../examples/starter/measure.mjs) · [Recorder in the game](../../examples/starter/template/host/record.hpp) · [Browser runner](../../examples/starter/browser.mjs)

**Why it keeps a build and not its numbers.** Saved times are no fair comparison. In a test with the saved times of five runs, the same build, measured again a minute later on a laptop without a fan, came out as slower. The slow frames of the graphics card took longer in every run, 12% in the middle and up to 35%, because the computer had become warm. So the earlier build itself is kept, and both play in turns. Each run is compared with its neighbour only. In every second pair the order changes, so that the second place helps neither.

**The answer.** Each pair gives one ratio. The range between the smallest and the largest of six ratios holds the true middle in 97 of 100 cases, whatever the shape of the noise. With more pairs the outer ones are left out, as in a sign test, and the range becomes narrower. It is slower only when the whole range is above zero and the middle is above the tolerance.

**The runs.** The browser plays without waiting for the display, with at most two frames under way. The page is served isolated, which gives it a clock of 5 microseconds instead of 100, and Chromium's developer features do the same for the times of the graphics card.

## The list of what fills the memory

Guide: [See what fills the memory](../memory.md).

**Sources.** [Report](../../raysynapse/render/memory.hpp) · [Windows](../../raysynapse/device/d3d12/context.cpp) · [Browser](../../raysynapse/device/webgpu/watch.hpp)

**Lifetimes.** A name, kind and heap describe one group of concurrent allocations. Its peak starts at the first one and ends at the last release. On Windows the release callback holds a slot number. Removing an interior slot clears its label without renumbering later slots. New names reuse holes. In the browser explicit destruction unregisters the finalizer and the last release drops the map key. The total high water mark and the two transfer peaks survive. Plot samples to keep history across groups.

**Accounting.** Heap type comes from creation. Upload and readback use padded allocation sizes. The transfer counters measure storage, while copy timings and byte counts measure traffic. The same allocation can affect system commit, working set and adapter segment charges. Windows samples these views in succession. With tracking enabled it asks for extended process counters, falls back to the older layout if needed and asks for a summary of the default process heap. Other heaps, direct virtual allocations and driver attribution require an allocation trace. Compare runs with and without sampling to measure its cost.

**Windows.** Almost every resource comes from one function, which knows its label and asks the device for the size with its padding. To hear when it ends, the resource gets a small COM object as private data. The device releases that object together with the resource, on whatever thread, also after the pipeline is gone. Images that stream count by the heap they lie in, because that heap is used again.

**Browser.** The two functions of the device that make buffers and images are wrapped for this device only. The size of an image is worked out from its format, its levels and its samples. `destroy` takes an entry out at once. What the page itself just lets go of is heard by a `FinalizationRegistry` when the browser collects its garbage.

**A browser waits with that.** It counts its own small objects and not the memory behind them, so gigabytes of closed pipelines can stay on the card. So a pipeline keeps a [weak list](../../raysynapse/device/webgpu/own.hpp) of all buffers and images that it made and destroys them when it closes. What it replaces while it lives, for a larger window or a scene that grew, goes when the running call has returned. The new one is made first, so a call that fails leaves the old one in use. A buffer that still brings results back waits until they have arrived. [Test](../../examples/kit-check/memory.mjs).

## The console and the log

Guide: [Change the game while it runs](../console.md).

**Sources.** [Log and console](../../raysynapse/render/console.hpp) · [Panel](../../raysynapse/render/console-panel.hpp) · [Keyboard](../../raysynapse/input/console-keys.hpp) · [Tests](../../raysynapse/render/console-tests.cpp)

**Entries.** Each setting is two functions that close over your variable: one reads it as text, one takes words. The text of the first moment is kept, so `reset`, `changes` and the mark in `json()` need no more than a comparison. Numbers go through the shortest text that reads back as the same value, so `changes()` loses nothing.

**Lines.** One parser splits by spaces, quotes, `;`, `#` and new lines. The panel, a file and a script all end in `run`, so what works in one works in the others. Mistakes are answers and never exceptions. A wrong name is compared with all names by the letters that would have to change.

**The log.** Any thread writes under one lock. A line equal to the one before raises its count and is not passed on, so a warning in each frame does not fill a file. The panel remembers the number of the last line it has shown.

**Typing.** Keys are places on the keyboard and say nothing about letters. So `Devices::typed` takes text from the system: `WM_CHAR` on Windows, where two messages make one letter outside the first plane, and `KeyboardEvent.key` in a browser. It is heard only between `write(true)` and `write(false)`.

## The profiler

Guide: [Find what makes a frame slow](../profiler.md).

**Sources.** [Recorder](../../raysynapse/render/profile.hpp) · [Panel](../../raysynapse/render/profile-panel.hpp) · [D3D12 times](../../raysynapse/device/d3d12/timing.hpp) · [WebGPU times](../../raysynapse/device/webgpu/timing.hpp) · [Tests](../../raysynapse/render/profile-tests.cpp)

**Zones.** A zone reads the clock twice and writes 32 bytes into a ring of its own thread. No thread waits for another. `frame()` empties the rings into one ring for all, and the frame keeps the numbers of its first and last entry. The order in which zones end, and their depth, give the tree exactly. The start times would not, because a browser gives several zones the same one.

**Work and waiting.** The work of a frame ends with its last zone. What follows is the browser before its next callback, or a loop that sleeps. Zones of the kind `wait` inside are taken off too: the wait for the graphics card and for the screen.

**The graphics card.** Each pass writes the clock at its start and end into one query set that lives as long as the pipeline. On D3D12 the last command copies them to memory that the processor reads once the fence has passed. In a browser a submission of its own copies them, because some drivers write the last times only when the first one has ended, and four buffers take turns to be read. If none is free, the frame goes unmeasured. Nothing waits.

**Overlap.** A card starts the next pass while the last still runs, and tiled ones do so for most of a frame. So the raw times count the same moment several times. Sorted by their ends, each pass gets what lies between the end before it and its own. The sum is the time in which the card was busy.

**Two clocks.** D3D12 reads both clocks at one moment. WebGPU has no call for this, but no pass starts before it was sent. The smallest distance ever seen between the two is the offset.

**The limit.** Work of 80% of the frame or more counts as full, as clocks and drivers take a part. Both full, one, or none name the limit.

**Names in other tools.** On D3D12 each step is also an event in the layout that [PIX publishes](https://github.com/microsoft/PixEvents). In a browser the passes have labels.

## Play a page without a window

For [`npx raysynapse shot`](../agents.md). The command starts the page and an installed Chromium browser itself, with a profile that it throws away. It talks to the browser over its debugging port, so the package needs no browser library. `cli/page.js` goes into the page before any script of the game.

- **Time.** The script replaces `requestAnimationFrame` and `performance.now`. While the page loads they run as always. `setTimeout` and `Date.now` stay real, so a game that counts with them does not follow. Then the clock stops, and each frame moves it by a sixtieth of a second, as fast as the graphics card can follow. A run does not depend on how busy the computer is. `eval` lets frames play until the promise of its code is settled, because code may wait for a frame.
- **Frames that only play.** Between two pictures the game, the poses and the physics run in every frame. One frame in six is drawn, and the last 24 before a picture, which its history needs. Four seconds of walking draw 60 frames, not 240. A cut of the camera in a frame without a picture waits for the next one.
- **One level.** With `quality: 'auto'` a renderer lowers its resolution and its level on a busy computer. Here it stays at the level that the device was given at its start, or at `--quality`, with the resolution of that level.
- **What floats.** For each object near the camera a ray goes down from its middle, without the object itself. The nearest come first, for at most two seconds, and a note says how many were left out. A gap under 1 m is named with its place. Larger ones share a line, because lamps, signs and birds are meant to be there.
- **The picture in numbers.** `cli/judge.mjs` measures 320 pixels in width: the brightness that 5, 50 and 95% of the pixels stay below, how many are black or white, and how far the channels lie apart. `./dev check` and `./dev shot` use the same file.
- **Answers of `docs`.** The guides are cut at their headings. A piece counts for each word in its title, its text and in a short list of everyday words, such as neon for glowing signs. A plain word prefers a guide, and a name such as `Exposure` prefers the settings. An answer has at most 6,500 characters, which agents take without cutting it.

## Debug lines and transparency

Guide: [Draw debug lines and sort glass](../draw-tools.md).

**What the tests check.** The [tests](../../raysynapse/render/draw-tools-tests.cpp) compare lines with `Perspective::project`, check split meshes for open seams and cast rays through a concave mesh to verify the drawn order. They need no GPU.

**Pipeline preparation.** The Pipeline prepares each view internally.

**How `maxEdge` splits.** It halves longer edges until none remain. Neighbouring triangles split shared edges at the same point, so no cracks open.

## Native pipeline caches

[Enable the native cache](../pipeline-cache.md) for D3D12 or native Vulkan.

**Vulkan.** One logical device shares a [driver cache](../../raysynapse/device/vulkan/pipeline-cache.cpp) across its graphics and compute pipelines. Its key covers the GPU, driver and API versions, pipeline cache UUID, byte order and pointer size. The driver selects the matching pipelines within the file. The [CPU controls](../../raysynapse/device/vulkan/cache-tests.cpp) simulate changed drivers, wrong headers, partial data, device loss and clean retries. The [forward check](../../raysynapse/device/tests/pictures/forward-tests.cpp) reports actual pipeline requests, loads and writes.

**Direct3D 12.** Each pipeline has its own file.

**When an entry is reused.** The file name is a SHA-256 key over the following content.

- All shader bytes and the serialized root signature
- Every field of the pipeline description, including the input layout, blend, raster, depth, sample and target formats
- The GPU vendor, device, subsystem and revision
- The user-mode driver version

A change to any of these selects a different file, so a shader edit or driver update needs no manual cleanup. The Direct3D runtime and driver then check the blob again when it is loaded. If they refuse it, the entry is deleted and the pipeline compiles normally.

**How it is checked.** The [file tests](../../raysynapse/device/d3d12/cache-tests.cpp) cover hashing, replacement, corruption, limits and unusable paths without a GPU. A passing run prints `pipeline-cache: all checks passed`.

The [hardware proof](../../raysynapse/device/tests/d3d12/cache-proof.cpp) builds real graphics and compute pipelines and checks the counters for misses, hits, changed state, damaged files and refused blobs. Give it a directory that contains the forward and culling shaders. Add `--debug` to run it with the Direct3D debug layer. It uses its own temporary directory.

## Indirect lighting

[Indirect light guide](../indirect-light.md) · [Temporal contact comparisons](../progress.md#measure-temporal-detail)

### What changes when you move

1. **Find the surfaces that count.** Up to `Quality::diffuseDraws` enabled draws take part, 128 by default. Offscreen objects can contribute. If there are more, the renderer ranks them by the area of their box over the squared distance from the camera. The best third stands for the place around the camera. Then come the lamps, brightest from here first, up to 32, each with the blockers around it: all within 12 m that fill at least 0.02% of the sphere seen from the lamp, largest first. If more than 2% of that sphere would stay open, the lamp takes part as a surface and its light stays out, because light through a missing wall is worse than no light. The same holds when the triangles of a wall find no room. The four nearest local lights bring their walls too. The rest of the room goes to the next in rank. A draw with `DrawStyle::bounces` off takes no place in probe light, which any surface reads by its position. The surface grid keeps it as a receiver without light of its own, and rays pass it, with DXR too. The choice changes only when the camera has moved 1.5 m or something else half a metre, and what was in it counts 1.3 times, so a camera that sways does not make the light flicker. Distant geometry keeps its direct lighting but may lose bounce. [Comparison with 1,024 draws](../progress.md#light-a-place-full-of-detailed-models).
2. **Test visibility.** The shared compute shader traces a tree of instances, then a tree of indexed triangles in each mesh’s local coordinates. Rigid copies share mesh data. A mesh enters as its simplest version that strays at most 9.4 cm, an eighth of the distance between two probes. The error is the importer's own, which also counts normals and is larger than the distance alone. It never exceeds half of the thinnest side of the mesh, or both faces of a wall could fall together, or an eighth for a mesh that glows, whose area gives its light. Detail levels come first, then a cut of the clusters by the same error, then the mesh. The cut rounds the error down to a power of two in the mesh's units, so copies of about one size share a tree. Where a page of the clusters is still in its file, the error rises until the cut needs none, so the light of a streamed model never waits for a read and never changes with one. A verified closed box can use an exact intersection with its faces. A wall with an opening keeps its triangles. The renderer refreshes the instance tree when objects move. A geometry edit invalidates cached mesh data.
3. **Exchange diffuse light.** Surface grids hold up to 16,384 cells. The sun, built-in point, four [local lights](../many-lights.md) nearest the camera and up to four emissive draws nearest the camera feed them. Flat emitters shine from the authored side. A thick source is approximated by a two-sided rectangle. The solver transfers light four times and the camera interpolates the result at each receiver.
4. **Update while moving.** The first solve fills the links between cells. Compatible window draws can update a quarter of those links at a time while recomputing the current illumination. A cut, a new layout or a change of technique starts a fresh solve. A settled view can reuse the result. Moving blockers can take several frames to settle.

Use `fx.diffuseSamples` of 4, 8 or 16. The default 8 gives eight samples per area source and 32 hemisphere rays for each full cell update. Low uses its fixed counts. Above 64 active draws the renderer uses six directional samples per resident draw, each with a single site. On sparse meshes the sites come from actual triangles. A short ray through the centre of a railing or ring can miss every bar. Non-box mesh lights use two triangle samples weighted by area. The default then uses eight hemisphere rays per site. This can leave broad changes in brightness across a whole material. The older `fx.samples`, `fx.bounceRadius` and `fx.indirectGrid` settings do not control this grid.

### Probes

`DiffuseLight::probes` keeps four nested boxes of 16 × 8 × 16 probes centred on the camera, 0.75, 1.5, 3 and 6 m apart. One level updates per frame: the nearest every second frame, the farthest every eighth.

1. **Look.** A probe always looks in the same 256 directions, the texels of a 16 × 16 octahedral map, and renews 32 of them per update. Rays toward something that moved in the last 16 frames go on every update, for up to four such draws, or old rays would still see it at its old place and draw specks. The 32 lanes of a probe share these extra rays. It stores the plane each ray met and the light that came back. Fixed directions give a still picture in a still scene. The light at a hit includes the sun, the point light, four local lights and the field's own previous answer, which carries further bounces. Mesh lights are sampled directly, with 32 rays per update shared among up to four. A mesh light gets no rays from a probe where, with nothing in the way, it would add less than a thousandth to the light the probe already has: neither that light nor its shadow could be seen. The test compares light with light, so it holds at any exposure.
2. **Move away from trouble.** A new probe inside a solid or too close to a surface steps out, at most four times. It counts only after it has looked in every direction once.
3. **Shade.** A surface blends the eight probes around it. Four stored planes decide how much of the surface each probe sees, so light does not pass a thin wall. A place may lie a little behind such a plane, because a curved surface does too. Less depth hides it behind a wall, which shows when every ray that met something puts the place behind and the planes do not turn a little from ray to ray. Rays that passed beside that wall into the sky then count as hidden. An animated mesh is never such a wall, because it moves on before the probe looks again. Mean light and three slopes per colour then turn to the surface, as the next paragraph says. If a level sees too little, the next one fills in. A place that no probe of any level sees, as in a gap narrower than their spacing, gets a tenth of the light around it. The picture alone reads this. The rays of the probes do not, or light would creep into closed rooms.

   A mean and three slopes cannot tell an open sky from a lamp in a grey room, though the two light a wall differently. So each probe also measures with its 256 rays how narrow its light is around its main direction: the second moment along that axis, as [ZH3](https://www.activision.com/cdn/research/ZH3-Publication.pdf) stores it, here one number for all colours. The first three bands of light that is the same all around that axis then give the surface its light. Half a sky comes out exact. Where light comes from two opposite sides there is no main direction, and the number fades to zero. The share that comes straight from mesh lights takes a wider [nonlinear curve](https://grahamhazel.com/blog/2017/12/22/converting-sh-radiance-to-irradiance/) instead, because a lamp nearby shines at another angle on the probe than on the surface. The numbers for all light, for light without lamps and for the sky, and the share of the lamps, take one word per probe. [A test](../../tools/light-shape/main.cpp) runs the shader on the CPU against the sum over all directions.
4. **Keep pace and rest.** When the main lights jump by a quarter, every level updates each frame for 24 frames. After 400 updates without a change nearby, updates stop.
5. **Share the result.** Probe light changes slowly over a surface, so reading eight probes and their planes at every pixel repeats almost the same work. The depth of the view is drawn first. A compute pass then does step 3 at one *light point* for each block of 4 × 4 pixels. Where a block also holds a surface more than 3 cm off the plane of the first point, it gets a second one there. On a plane at a flat angle the two stand at its near and its far end. A point keeps the blended mean, three slopes and shape of the light, so the camera can turn the light to each pixel's own normal and a normal map stays sharp. The camera mixes up to eight points around a pixel by distance on the screen, distance from the pixel's plane and direction. If none fits, the least bad one decides, so no pixel is left without light. Each point is scaled to give its own surface exactly the light of step 3. The points hold no history, so nothing trails.
6. **Add contact.** `OcclusionQuality::traced` runs in place of the horizon search. Each probe also keeps the part of its light that comes straight from mesh lights. For each light point the pass takes that part away and traces one ray to a random point on each of up to four mesh lights instead. One more ray looks up to 1.1 m for a nearby surface, whose own light replaces what the probes saw in that direction. For that the pass also adds up a mean and three slopes of the bounce without lamps and of the open sky, and reads both along the ray. Their mean alone darkened a wall beside sunlit ground. The rays start on the mesh that the camera sees, and its [simpler version](../indirect-light.md#light-a-place-full-of-detailed-models) in the tree can lie in front of that point. So a mesh with a simpler version stops no ray from behind within four times the distance that this version strays. The light at the hit is read from no further back than nine tenths of the ray, or it would come from behind the wall that the ray left. The pass stores a quarter of the ratio between this light and the probes' light, from 0 to 2.5, where the [occlusion field](#ambient-occlusion-on-visible-surfaces) stores visibility. The camera darkens bounce and ambient light by it. It takes away light in the colour of the mesh lights first and then fades the rest, so a shadow keeps the tint of the surfaces around it. One step averages 5 × 5 blocks, as for [shade at light points](#shade-at-light-points), but no farther along a surface than three to six blocks seen face-on. Without that limit a contact shadow on a floor far off smears in depth. Then each pixel mixes the points around it, as in step 5, and blends the result with its history. A view of up to 640 × 360 pixels traces at every pixel instead, because points four pixels apart would blur its contact. In a still view the history grows to about 128 frames. It shrinks when the picture moves, when a lamp moves or when this frame's neighbours contradict it.

The design follows [dynamic probes with visibility](https://jcgt.org/published/0008/02/01/) and their [production study](https://jcgt.org/published/0010/02/01/). Storing planes instead of mean distances is our change: mean distances leaked at the foot of a 6 cm wall.

### The surface grid's cost

In the light room at 1920 × 1080 High with temporal scale off, the RTX 4090 used 17,039,360 working bytes on both players. With eight samples, the largest added GPU median across three trials was 0.39 ms still and 0.69 ms moving on Windows, 0.29 and 0.85 ms in Chromium. A fresh process took 1.51 s and 2.44 s respectively to complete the first shared frame. Keep the loading screen until that frame is ready.

Large levels can cost more even with reduced coverage. Windows DXR was faster on the GPU in Meridian, but added 118 MB of process memory against 96 MB in the room. Keep automatic on the shared path. See the [room and level results](../progress.md#indirect-light-at-level-scale) and [measurement plan](indirect-light-plan.md).

- **Check moving actors before shipping.** In both players the light can change abruptly on a character’s head or wheel. Large surfaces can show rectangular patches of light. Compare the same route with `fx.indirect = 0`. Keep the effect off for affected views and use direct lights or [baked probes](../local-probes.md). A true `diffuseLimited()` can help explain missing light, including from a mesh emitter too large for the triangle budget even when it casts no shadows.
- **Contact depends on geometry.** With one broad area emitter and up to 24 nearby draws, the camera can refine shadow edges and contact at each pixel for closed boxes and recognised rounded shapes. Low, multiple emitters and general mesh blockers use the surface estimate. Inspect feet, sill edges and curved surfaces in motion. Merging draws can change this approximation even when the opening stays clear.
- **Visibility and colour have different detail.** A ray can hit the correct triangle while the surface grid smooths a narrow strip or mixes details at a corner. Secondary lighting uses material factors. Fine texture patterns, cutouts, transmission and vertex shader displacement can disagree with the camera. Shared visibility uses the bind pose for GPU-skinned meshes, even when the visible pose changes. Check moving characters separately. Use finite transforms with nonzero scale and perpendicular axes.
- **Watch the working region.** The grid can reduce density, omit outlying surfaces or run out of mesh storage. Software rays stop at 256 tree visits in the room and 1,024 on the coarser path. An unresolved segment can lose light. Check `diffuseLimited()` as the camera travels and compare with strength zero. With more than four local lights, a different lamp can start contributing as you walk. Avoid relying on one distant emitter for the whole level.
- **Fallback has limits.** Enhanced uses shared when inline queries are unavailable, uploads are incomplete, indexed geometry exceeds 262,144 triangles or the hierarchy would exceed its 64 MiB reservation or available budget. Recreate the pipeline after an incomplete append to retry. Check `diffuseLight()` after the draw.
- **Keep the raster camera.** Set `Quality::tracing` to `Tracing::raster` and leave `Quality::indirectSurfaces` false. The [compatibility table](../game-api.md#which-features-work-together) covers other settings. [Local probes](../local-probes.md) and ambient light remain additive. Exclude the dynamic return from a bake to avoid double lighting.

### Where the light goes

1. A supplied reflector or emitter stays active behind the camera. There is no screen-edge switch or previous-frame source colour. This replaces the reflective sun-map gather for the entire view, including geometry with no rectangle. There is no leak-corrected sun gather in the fallback. The depth pass still runs for direct shadows.
2. As the patch contribution fades with distance, the [baked volume](../local-probes.md) and its environment remain. The volume blends toward the distant atlas at the edge of its own box. Without an atlas the ambient term remains. These are additive background terms throughout. Exclude the dynamic contribution from the bake. A bright ambient, direct light or an inappropriate probe can still light a closed room.
3. [Ambient occlusion](../ambient-occlusion.md) multiplies the diffuse return once alongside ambient light. The engine then applies receiver base colour, nonmetal fraction and exposure. Direct light and the visible emitter keep their existing treatment. Environment reflections still use the material and atlas. This path supplies no specular bounce.

### Supplied panel costs

Each view shades the rectangle cells on the CPU, checks the sun and lamps against the opaque rectangles and appends the lit cells to the local-light upload. The camera shader tests the open segment to each cell against the other rectangles. Contacts within 0.1 mm of the segment endpoints are ignored. The kernel uses the product of the two facing cosines times cell area divided by `π × distance² + area`. This disk approximation bounds a nearby sample. A large nearby panel can still show individual cells or miss a small spotlight. This is one diffuse bounce. It cannot infer blockers, holes, curves, transmission or moving silhouettes from the depth buffer.

**Keep `indirectGrid² × source rectangles × all rectangles ≤ 256` per active draw.** Count each rectangle with any albedo or emission once as a source, even in darkness. Include black dividers in the last count. Moving a light cannot push a valid list over the limit. At the default grid 4, four sources alone fit, as does one source with 15 dividers. A fifth source in the first case or one more divider in the second throws `std::invalid_argument` naming `Effects::indirectGrid` before shading or submission. Retry the same list at a lower grid, register a smaller group with its blockers, or set strength or radius to zero. Never drop a required divider to fit.

There are **zero extra passes and zero extra bytes per pixel** at 1080p. A draw needs 16 header bytes, 64 per rectangle and 32 per lit cell, at most 4,240 extra bytes (two sources at grid 8). The CPU reuses a vector containing a copy of the light list and this tail. The D3D12 upload can grow on first use. Both share the existing 4 MiB limit with light selection. On overflow increase tile size or reduce the list or grid. No new texture, descriptor, persistent history or readback is needed.

At grid 2 and eight source panels the RTX 4090 camera took 0.754 ms at 1672 × 941. Register opaque dividers to limit leakage. Avoid moving blockers unless you can keep every rectangle current.

[Meridian setup](../../examples/meridian/create.mjs) · [Panel example](../../examples/meridian/main.cpp) · [Panel measurements](measurements.md#indirect-light-68)

[Technical notes](measurements.md#indirect-light-80)

**When a surface cannot store depth.** A surface that cannot write matching depth keeps occlusion on the per-pixel path even when it leaves the picture. The window and the set of render targets remember that decision separately. A WebGPU depth program that is still compiling only postpones the point path. Check again after it completes.

## Temporal detail

[Stable detail in motion](../lighting-motion.md) · [Test log](../progress.md#measure-temporal-detail) · [Initial plan](temporal-plan.md) · [Reference and budgets](temporal-quality.md)

[One plan](#images-of-a-view) gives the window and the render targets their histories. On Direct3D 12 the window creates both buffers at once, and so does a target when upscaling is prepared. Any other target only reserves its share and creates the buffers with its first view that uses temporal detail, because it can draw without them for its whole life. The reported memory counts only what exists. If the device refuses the larger pair, the small one is tried. After that the stock resolve draws until the plan has had room for 300 views. A scene edit ends this wait. A pair stays through later frames without temporal detail, and a change of sampling restarts the history.

The scene viewport rounds each dimension up. Shadows, the final image and the HUD keep their output dimensions. A moving surface supplies its previous position without camera jitter. Each output pixel tests reprojected colour against positive axial depth. Mixed velocities, a cut or a replacement mesh can invalidate that history. Deforming meshes need previous poses.

### Sample wires before resolving motion

[Persson’s phone-wire example](https://www.humus.name/Articles/Persson_GraphicsGemsForGames.pdf#page=28) widens the raster support of a narrow cylinder and reduces its opacity. The chapter is listed as *Wire Antialiasing* in [GPU Pro 5](https://api.pageplace.de/preview/DT0400.9781482208641_A24097435/preview-9781482208641_A24097435.pdf#page=9). The [mesh input](../../raysynapse/render/README.md#supply-the-width-of-a-thin-mesh) gives each edge its signed outward direction and the full local span. Project both ends of that span with their own clip W. For projected width `w` below one pixel the vertex moves outward by `(1 − w) / 2` pixels. The lit contribution is multiplied by `w`. A tiny rectangular lamp has a second axis. This conserves the continuous strip integral in the front view. A phase with no covered endpoint, a crossing or shading that varies along the span can still change its sampled energy.

The scene partition leaves the original light, shadow and reflected geometry intact. Where features share one draw with broad surfaces, the camera groups the indices at upload. Both parts keep the same instance and material. A second instance of the same range reuses those indices. Broad triangles still write to the ordinary history. Widths affect only the marked triangles. The alpha of an opaque texture does not scale their geometric weight. The optional vertex stream feeds a second vertex buffer. It adds no sampled texture to a camera material. With reconstruction, the output-sized background history has already consumed scene colour and velocity. The foreground reuses those attachments with a fresh depth test, full viewport, no camera jitter and independent motion. The composite compares its samples to resolved background depth, blends in linear units and hands the displayed colour to the exposure meter or display transform. A partial pixel has only one background depth. Overlapping translucent layers and optical effects across the split remain limitations. The [measured comparison](../progress.md#replay-a-thin-edge) separates the raster observation from the history.

At one sample, a strip with parallel width axes covers every pixel centre within half a pixel diagonal of its edges. The vertex stage picks a consistent sign from the local width axis before projection. The fragment stage integrates the signed strip interval over each half-row. Projecting a uniform rectangle along an axis gives two uniform intervals convolved together, with quadratic tails and a linear middle. The two bands accumulate opacity independently in the colour and motion attachments. They share colour and depth, so overlapping differently coloured strips can take the wrong tint. Continuous lighting and four samples use the single-weight path. A closed rod has turning axes. With one sample and reconstruction, a rigid rod with widths on every vertex selects one weight for the foreground. An unmarked cap or a posed radial mesh keeps that draw together in the regular depth test.

### Reconstruct the camera

With the surface option and split strips, the camera uses the regular Halton period on the first frame and in motion. It uses the longer Sobol sequence for still views and for one cycle after an explicit cut. If every marked draw has to use opaque depth and no foreground is available, a single-sample 67% request falls back to stock at output size for the whole view. It would otherwise undersample narrow bright emitters. This choice at upload keeps the tier stable when the camera moves. Other opaque-only views retain Halton. Fully marked rigid rods use the long cycle during motion too. Neither a pan nor a stop resets history just to switch sequences. The first four observations of a stationary pixel blend into the displayed result without feeding that blend back into the surface means. A moving actor still prevents a view-wide hold.

The output-sized path filters a neighbourhood of current samples. An observed narrow ridge may retain colour up to that neighbourhood’s extrema. A separate pair of buffers tracks remaining lifetime, coverage, surrounding light and the depth behind a ridge. The output-size fallback can still lose a line on a jitter phase that sees only background.

**Outlines that move apart.** On a walk a person and the wall behind have different motion. The jittered samples of one output pixel land on both in turn. Following each sample's own motion throws the history away in every other frame and the edge steps. So the resolve looks for the nearest surface among the nine samples. If something behind it moves apart, by more than half a pixel or 1.5% in depth, both sides follow the nearer motion and accept any previous colour that did not stand in front of both. Clear sky and a mirrored floor count as something behind, although neither has motion of its own. Disagreement between the two sides no longer counts as a reveal. The colour that the rear surface takes this way is marked, so it is dropped once that surface is uncovered. Each finer position stores the depth it saw, negative for the rear side.

**Outlines of a body that turns.** The nearest sample there moves faster than the outline does, and that error adds up over the history. So both sides follow the sample of the front surface that lies next to the pixel. The outline of a round body is also no fixed line on it, so its motion is wrong by about as much as the motion varies among the front samples. With a variation of *v* pixels the history keeps at most `0.5 / (0.5 + v)` of its colour, which holds the sum of that error below half a pixel. Only pixels at an outline read their nine motions a second time for this.

A floor seen at a low angle, or an outline at rest, also spans more depth than the tolerance but moves as one. There any previous depth between the nearest and the farthest sample is accepted. At four samples this second rule is off, because it added error there.

Without the finer grid each linear read would blur an outline a little more. That path reads it with a Catmull-Rom cubic in five filtered samples, held to the range of the four nearest, and shortens its memory to 60%. The [comparison](../progress.md#keep-a-moving-outline-smooth) lists both paths beside FSR 2.2.1.

Blended draws and the analytic atmosphere have no motion or join after the history. Outlines against them keep the earlier rule.

**Outlines without reconstruction.** `TemporalScale::off` stores one colour and one depth per pixel. With one sample it follows the same rule at an outline: both sides take the motion of the nearer surface and any earlier colour that did not stand in front of both. Its colours are held to 1.5 standard deviations around the mean of the nine samples, clear sky included. A read between two pixels blurs a little in every frame, so an outline that moves keeps down to 60% of its history. While it moves, a pixel that touches the front surface at a corner alone is left out. The filter has nowhere to remember a line that a frame missed, so the rule asks for a front surface at least two pixels wide. Anything thinner is drawn as it was sampled, because blending washed it out. Only pixels with a depth step among their nine samples pay for this. The [comparison](../progress.md#smooth-the-outlines-at-low) has the numbers.

The finer path also tracks four positions per output pixel. Each position accumulates nearby jittered samples and follows the rear depth while motion agrees. It reads its history from the four nearest positions. Where those differ by more than 3% and the twelve around them saw the same surface, it reads a Catmull-Rom cubic over all sixteen, held to the range of the nearest four. Linear reads would blur moving detail a little more in every frame. The renderer averages the four results to display the pixel. A change in surrounding light, incompatible motion or depth, or eight frames without a new observation ends a lock. A moving card can still flash when coverage changes.

**A lock and parallax.** A lock follows what is behind the ridge, which is right only while the two move as one. After a rest they part as soon as the camera moves, and the lock would drag the colour of a hair across the sky. So a pixel that carries a lock also keeps the depth of the ridge. It places a point at that depth and one at the depth behind on its own ray and asks where the last camera saw them. If the rear point explains the motion of the pixel to a quarter of a pixel and the front one lies a quarter of a pixel or more beside it, the lock ends. An orthographic view skips this, because near and far part there only while it turns. A thin object that moves by itself is not covered, because nothing at the pixel tells its motion.

With `TemporalHistory::surface` a held view uses the same storage differently. It needs the finer history, the default jitter period, an unchanged camera, constant lighting and effects, a complete previous frame with unchanged surfaces and no custom, blended, skinned or extra-lobe draws. The gas of every volume has to rest too, also of one out of sight, because a flame can light what the view shows. The render packet checks poses and draw style before overwriting the previous frame. It stores visibility and caster flags in unused bits of the existing byte per draw. Entering or leaving the hold invalidates the other interpretation of history. Camera cuts and target changes restart it too.

During a hold the opaque pass puts a surface key into the unused alpha of each raster sample. Draw index and the primitive’s provoking vertex are available in both shader languages. The [WGSL vertex index](https://gpuweb.github.io/gpuweb/wgsl/#vertex-index-builtin-value) comes from the index buffer on indexed draws, so adjacent primitives can share a leading vertex. The packed key also has a finite range and can collide. It is local to this view and cannot identify an asset or replace a draw generation. Positive normal half values leave zero for the sky. The motion attachment keeps both depths. Custom material programs keep their prior interface.

For each output pixel the resolve finds the actual jittered samples within its half-open bounds. Four-sample views on the tested adapters use the standard rotated pattern. For `surface` with the default period, both sample counts use a digitally shifted, 256-phase Sobol sequence at full amplitude in motion and at rest. In a prefix of length `2^k`, each of the `2^k` equally sized dyadic strata gets one observation. The regular four-sample path still uses quarter-amplitude Halton jitter. For each of up to four observed keys the buffer stores mean linear radiance and a count. Each count divided by the total estimates area. A missed foreground sample therefore adds a background observation without erasing the foreground. An additional surface can replace the least observed key. The counts halve at 1024 observations to allow continued updates. A first observation can still arrive late on a reduced grid. [The stationary tests](../progress.md#hold-a-still-view) compare the result against a native spatial integration.

**A sun that turns.** With `Effects::continuousLighting` the history lives on while the sun moves, so a kept colour shows light from an earlier direction. The pipeline keeps at most `0.2 / (0.2 + turn)` of it, with the turn since the last frame in radians. The colour then lags at most 0.2 radians behind on average, about 11 degrees. At 60 frames a second a sun slower than 75 degrees a second keeps the whole history. A lamp that moves has no such limit.

**Blended surfaces.** A blended draw leaves the motion attachment alone, so the pixel keeps the motion and depth of the opaque surface behind it and its history goes on. The colour clip bounds what a moving pane can leave behind. The exceptions are [filtered emitters](../../raysynapse/render/emitter.hpp), whose light is already integrated over the pixel in each frame, and `Quality::separateCoverage`. Both clear the motion and keep the depth. The [step that draws what stands in front](../../raysynapse/device/passes/front-steps.hpp) cuts the ordered list where such an emitter starts or ends, so a view without one pays nothing.

At load, at a resize and after `Pipeline::selectViews` each camera chooses one of these paths from the storage and memory budget. `Quality` prepares the programs once. `selectViews` then releases the images of the old profile, allocates those of the new one at the current sizes and restarts every history, all between two frames. It compiles nothing, so a low tier holds neither the history nor the reflection images of a higher one. [Pipeline storage](../../raysynapse/device/README.md#reconstruct-a-temporal-view) describes the exact limits. See the [earlier measurements](measurements.md#lighting-motion-51) for the original filter.

## Volumetric fog and light shafts

Read the [fog guide](../fog.md) for setup. The earlier [method comparison](measurements.md#fog-103) and [fog tests](measurements.md#fog-157) give the sources and controls.

### Lighting and sampling the volume

All lengths are metres, all coefficients per metre. Extinction combines absorption and scattering. Light crossing `d` metres of it keeps `exp(-extinction * d)`.

- **The sun** uses the existing sun map, shadow pages, or [sun cascades](../sun-shadows.md). With cascades, fog beyond the last cascade's `sunDistance` is lit as if nothing shadowed it, which is how the cascades fade the surfaces there too. Outside the sun map's box it is lit. The fog adds no caster pass of its own.
- **Local lights** set with `setLights`, through the same clustered lists, with their shadow pages when the pipeline has them. The `Lighting::point` light too.
- The ambient term multiplies `Fog::ambientScale` by the sum of `Lighting::ambient` and the environment's mean radiance scaled by `Effects::environmentScale`. It reaches every froxel, including indoors. A closed room in an outdoor environment gets sky-lit fog. Lower `Fog::ambientScale` to reduce this light in the fog alone. Changing `environmentScale` also affects surfaces.
- Each light is scattered once with the Henyey-Greenstein phase and the albedo. Only the path to the eye receives attenuation.

A froxel far from any light, with no ambient, stays exactly black. Fog cannot lift the black level of an unlit room.

Each frame and view with fog, three compute passes run before the scene pass.

1. **Inject.** One thread per froxel takes a jittered point in it (a 16-step Halton sequence rotated per froxel), evaluates the medium there and the light scattered toward the eye. On a frame without history it averages the first 8 points of the sequence to approximate the settled mean. At the default grid a slice 10 m away is 0.66 m deep, deeper than the halo of a light beside the ray, and one point in it would miss or hit the peak.
2. **History.** Blends this frame's sample with last frame's, reprojected by world position to the froxel centre with trilinear filtering and limited to the range of this frame's 11 neighbouring samples. Weight 0.9.
3. **Integrate.** One thread per column walks the slices front to back with the closed forms of [render/emission.hpp](../../raysynapse/render/emission.hpp) and [render/medium.hpp](../../raysynapse/render/medium.hpp), and stores what reaches the eye and the transmittance at each slice.

### Reusing fog samples across views

Fog keeps its own history and reprojects by world position. Moving the shadow centre with `Effects::center` keeps that history. Each of these signals restarts it with the eight-sample frame.

| Signal | What causes it |
|---|---|
| Host | First frame, `Pipeline::reset`, `ViewInput::cut`, a change of exposure mode or a reset of shared temporal history |
| Size | The view's size in pixels changes |
| Jump | In one frame the eye moves more than a sixteenth of `Fog::distance` (4 m at 64 m), turns more than 45 degrees, or switches between perspective and orthographic |
| Settings | Any `Fog` field changes. Drawing one frame with empty fog discards that view’s fog history. Restoring even the same settings starts fresh. |
| Exposure | The pre-exposure gain changes by more than a factor of 2 in one frame. Smaller changes rescale the history |

With `TemporalScale::off`, changes in zoom and lighting keep fog history. The neighbourhood limit holds old light to this frame's neighbours. With shared reconstruction, a lens or lighting change large enough to reset scene colour resets fog too. Set `ViewInput::cut` for an abrupt scene change.

A target that a window frame leaves out starts its colour history again. With shared reconstruction its next fogged frame therefore starts fresh too. Draw it in every frame to maintain history.
Slices are spaced as `d(w) = k((1 + D/k)^w − 1)` with `k = D/32`. Slices are about `0.11 D/slices` thick near the eye and `3.5 D/slices` at the far end. For `D = 64` and 64 slices, the first slice is 11 cm and the last 3.5 m.

In the scene pass every photometric surface program reads the integrated volume at its pixel and depth, with trilinear interpolation, and applies `colour · T + S`. This happens before the temporal resolve, bloom, exposure and the output pass, so the fog is scene-linear radiance like everything else.

| Step | Fog |
|---|---|
| Shadow passes (sun map, pages, cascades) | Read later by the inject pass |
| Fog inject, history, integrate | Compute, once per view |
| Opaque surfaces | Fogged in their pixel shader |
| Background | A full-screen draw at the far plane adds the fog in front of the sky and writes its transmittance as alpha. The resolve adds the clear colour behind it |
| Transparent surfaces | Fogged in their pixel shader, so a pane is dimmed by the fog in front of it and keeps the fogged background behind it |
| Temporal resolve, bloom, exposure metering, output pass | See the fogged image |


### Fog and sky in a scaled view

[Shared temporal reconstruction](../lighting-motion.md) counts the tile size in scene pixels. For example, 1920 × 1080 at 67% draws at 1287 × 724. Tile 8 gives 161 × 91 cells per slice. The fog grid follows the unjittered camera. The renderer accounts for the scene's subpixel shift when selecting local lights and looking up the volume. WebGPU validates the full output size too, since a single frame can request that size.

For a planetary sky, use [atmospheric scattering](../../raysynapse/render/README.md#atmospheric-scattering) and clear `fogTile`. Stage `raysynapse_stage_atmosphere(game)` with the photometric pipeline. With a temporal scale enabled, surface scattering uses the jittered scene samples. The resolve integrates sky once along each uncovered output ray, weighting it by the missing coverage of the scene samples. The sky stays out of surface history. An atmosphere still excludes screen-space reflections and volumetric fog.

To check the combinations, configure a separate [kit-check](../../examples/kit-check/README.md) build with `-DKIT_CHECK_TEMPORAL_EFFECTS=ON`. Run `--options` for fog, occlusion and reflections in pairs and `--exposure` for one and four scene samples with the atmospheric sky. The checks expect a 644 × 362 scene in a 960 × 540 output and verify the submitted technique and its storage. The default build keeps the original fixtures.

### Fog storage and accuracy

On the RTX 4090 tile 16 adds about 0.05 ms at 1672 × 941 with 64 slices.

**Memory.** Each froxel is 8 bytes. The views share the integrated volume. Each view that keeps fog history adds two buffers on its first fogged frame that can reuse the previous view. A view drawn once, or cut every frame, holds no history. WebGPU keeps a separate shared sample buffer. At 1672 × 941 with tile 8 and 64 slices the grid is 209 × 118 × 64. One buffer takes 12.6 MB, so a steady window needs 50.5 MB on WebGPU and 37.9 MB on Direct3D 12. Each additional target of the same size with history adds 25.3 MB.

On Direct3D 12, [injection](../../raysynapse/device/passes/fog-volume.hpp) writes samples into the integrated volume after its 64-byte header and before the first sky table. Reading cloud shadows touches only the header and a table. The temporal pass reads the samples and their neighbours, writes the current history, then gives the volume back to integration. Without history storage, integration reads directly from a separate sample buffer shared by such views. A new history pair takes that buffer if its size matches. The [grid tests](../../raysynapse/device/fog-tests.cpp) check the boundaries with and without clouds.

**What reruns.** The three passes run every frame for every view with fog. A view without history buffers skips the history pass. Nothing is cached between frames apart from the history. Changing the medium starts the history again but compiles and allocates nothing. A new view size frees that view's history (D3D12 waits for the GPU first) and makes it again on the next frame that can keep it. `fogTile` builds three compute programs and the background program when the pipeline is created.

The kit-check fog controls on both backends covered 1 and 4 scene samples, the sun map, shadow pages and sun cascades, local lights with and without a shadow page, `Lighting::point` with and without its page, render targets including one that changes size, orthographic cameras, the bloom pyramid's off path, and `Effects::measurement` exposed readback (the illuminance measurement skips it). `Quality::outputPass` with automatic exposure is drawn but has no numeric check. Glass and cloth with [material lobes](../surfaces.md#glass-cloth-and-brushed-metal) (`Quality::lobes`) were checked at 1 and 4 samples with the sun map and with sun cascades, and at 1 sample with a point light's shadow pages. A clear pane over fogged terrain shows the fogged scene behind it within 1 code, because the glass takes the fog in front of it out of the scene copy, which already holds it.

The earlier fog trials did not exercise HDR output, animated shadow casters or a fogged image through the bloom pyramid beyond its off path. The scaled starter replay combines fog with occlusion, screen reflections, exposure adaptation and pyramid bloom. It checks active settings and compares final images. It does not isolate HDR or shadow accuracy.

- **Resolution.** A shaft edge is as wide as a froxel at that depth. A width of 1.5 froxels from 10% to 90% was measured, centred on the slit's edge within 1 pixel. Light leaks past a shadow by up to one froxel across and one slice deep. One froxel outside a shaft's edge the fog is below a millionth of the beam. In front of a wall that hides a paged light 2 m behind it, the fog is 6–7% of what it would be unshadowed, all of it gathered by the slice the wall cuts through, and within that slice's unshadowed in-scatter.
- **Accuracy near a light.** A light's halo is within 10% of single scattering at 0.5 m to 2 m from it, but only just at 2 m. The error was 9.7% with history and 10.0% on the first frame after a cut, against a 10% limit. Expect up to that much nearer the edge of a halo.
- **Motion.** While the camera pans, each frame's history is resampled, which softens beam edges. Three frames after a 5 cm/frame orthographic pan stopped, a beam edge was still 16.6 SDR codes from the settled image against a 2-code limit. Panning in whole froxels it is 1.5 codes, so this is the resampling. A sharper Catmull-Rom history filter reduced it to 12.5 and was not kept. The starter leaves fog off. Moving occluders without a cut leave light for up to the 11-neighbour limit. A cut clears it in one frame.
- **Distance.** Beyond `Fog::distance` the fog keeps its last value, so a long view needs a larger distance and the far slices get coarser.
- **No self-shadowing.** Light paths are not attenuated by the fog, so a very dense volume does not darken its own far side.
- **Ambient.** The environment is scattered as one mean colour, without occlusion.
- **Exposure.** Fog in front of the sky raises the meter, which changes automatic exposure as it should.

## Ambient occlusion on visible surfaces

The [occlusion pass](../../raysynapse/device/passes/occlusion.hpp) advances the field only when the queue accepts the camera. Retrying a rejected recording at the same size reads the previous field. A failed resize allocation retains the previous pair of buffers. A late WebGPU failure invalidates the pipeline because a later view may already have sampled the rejected result.

Read the [ambient occlusion guide](../ambient-occlusion.md) for setup, the [method comparison](measurements.md#ambient-occlusion-74) for the alternative filters and the [occlusion tests](measurements.md#ambient-occlusion-113) for controls.

### Shade at light points

A view works at light points where the depth pass holds every opaque surface. `Pipeline::lightPoints().occlusion` tells. The depth of the view is drawn before its colour, so the shade belongs to the frame on screen.

1. **Place.** Each block of 4 × 4 pixels gets a point on the surface at its middle, and a second one where the block holds a surface more than 3 cm off the plane of the first. A plane seen at a flat angle gets its second point at the far end of the block, once the block reaches further along it than 5% of the distance to the eye. [Probes](#probes) use the same points.
2. **Look.** Each point searches the horizon as described [below](#finding-and-filtering-the-horizon), in 4 directions with 9 steps on each side at `low`, 6 with 10 at `medium` and 8 with 20 at `high`. That is 8 to 10 depth reads per pixel at `medium`, against 36 at every pixel.
3. **Smooth.** A second compute step averages 5 × 5 blocks, both points of each, by distance from the point's own plane and by direction. The weights 1, 2, 2, 2, 1 give each cell of the 4 × 4 noise pattern the same total, so the pattern cancels.
4. **Mix.** The camera mixes up to eight points around a pixel, as for probes, and applies the multiple-bounce fit. A surface with no point near its own plane, such as glass in front of everything that the depth holds, stays unshaded.

There is no history. Nothing trails, a cut shows the shade at once and a newly revealed surface has it on its first frame. The noise pattern does not change from frame to frame.

A surface that cuts its own holes is missing from the depth pass. A view that has shown one looks at every pixel from then on, so that the picture does not change as such a surface comes and goes. That way follows.

### Finding and filtering the horizon

The pass follows ground-truth ambient occlusion (GTAO, [Jimenez et al. 2016](https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf)) as [Intel's XeGTAO](https://github.com/GameTechDev/XeGTAO) implements it.

1. The camera pass writes depth as before. With `Quality::ambientOcclusion` the depth buffer is created readable. D3D12 uses `R32_TYPELESS`. WebGPU stores depth after drawing. At 4× samples the pass reads sample 0 of depth and motion, producing one occlusion value per pixel.
2. After the camera pass, a compute pass finds, for each pixel and each of a few directions about the view vector, the highest horizon on either side within the radius. It integrates cosine-weighted visibility in closed form between the two horizons and divides by the same integral with nothing above the surface, so a flat open plane gives exactly 1 at every pixel and every angle. Depth is read bilinearly where the four pixels around a sample lie on one plane and from the nearest pixel at an edge, so samples stay on the surface. The normal comes from depth, from the side that predicts the centre better, so a crease or a silhouette does not bend it.
3. A second compute pass filters 5 × 5 pixels with weights that respect depth and normal edges and cancel the 4 × 4 noise pattern. With temporal sampling it blends the view's last field, found through the camera motion and depth, clipped to what this frame's neighbourhood allows. A surface whose depth does not match starts again. Up to 15 frames are blended. The pass also stores the camera that made the field.
4. The next frame's camera pass reads that field through the motion of each surface, tests its depth and scales the ambient, environment, probe and bounce light by the multiple-bounce fit of Jimenez et al. (equation 10) for the surface's base colour, so a white corner does not go grey. At 4× samples, where none of the four nearest field pixels has the surface's depth, the closest in depth of the nine around it is used, so no light outline appears between an object and its contact shadow.

At every pixel, and with `traced` in any view, occlusion is one frame late. The field computed after frame n lights frame n + 1. This avoids a second depth pass. Moving objects can leave a trail. Newly revealed surfaces without matching depth receive full light on that frame. Each window and render target keeps an independent field.

### Contact shade across frames

With [shared temporal reconstruction](../lighting-motion.md), the field matches the jittered viewport reported in `temporalState()`. The filter accounts for changes in jitter between frames. At 67% of 1920 × 1080 the field covers 1287 × 724 pixels, even if the colour history is larger. Resetting shared colour history also drops the field.

| On this frame | What it shows | Cost |
|---|---|---|
| Nothing changed but the camera and objects | Last frame's field through each surface's motion, blended with earlier fields under temporal sampling | Two dispatches |
| Motion restarted with `TemporalScale::off`, for example after a lens change | The camera stored in the previous field projects each surface's world position. The new field uses only the current frame and keeps its noise pattern still | Two dispatches without a history read |
| First frame, `ViewInput::cut`, `Pipeline::reset()`, a shared history reset, new size or occlusion settings, or a camera jump that the [renderer detects](#camera-settings) | No occlusion. The next frame has it again | Two dispatches |

Moving `Effects::center` with a walking player keeps history. The trail behind a moving occluder can persist while the field accumulates. In kit-check, a ball rolling past a camera with the centre following it measures the same as with a fixed centre.

### Ambient occlusion cost and compatibility checks

High takes 1.48–1.55 ms including the camera at 1672 × 941 on the RTX 4090.

- With `Quality::ambientOcclusion` false the stock programs, root signature and bind groups are unchanged, and kit-check, stage-check, the starter and District draw the same bytes as before. With it reserved but `Effects::ambientOcclusion.enabled` false a view records no extra pass and allocates nothing new.
- For a view with history the two fields use eight bytes per scene pixel plus 128 bytes each for the camera. Scratch needs four bytes per pixel for the per-pixel pass. When rays start at light points, each 4 × 4 block, including a partial block, needs two points with three words each. At 1920 × 1080 these totals are 24,883,456 and 19,699,456 requested bytes in steady use. Point data is separate. Scratch grows once if a path needs more, keeping the fields. Growth and size changes can drain the D3D12 queue. Both scratch buffers can briefly coexist. On WebGPU both compute bind groups must forget the old scratch. Releasing the view or replacing its buffers on resize resets capacity.
- Staging the occlusion programs adds to a browser player's preloaded `.data`, whether or not the player's quality uses them. The measured increases were 384 KB for District and 916,776 bytes for the starter in the earlier staging trial. The starter preloaded 14 programs including 4× and atmosphere variants it never drew. Stage only the variants a host uses. The staging command empties `<target>-shaders` when the target links, so a program the host stops staging is not preloaded.
- [Material lobes](../surfaces.md#glass-cloth-and-brushed-metal) (`Quality::lobes`) can share the scene. Lobed surfaces take the same term, at light points and at every pixel. Stock surfaces in the same frame are occluded as without lobes, within 1 code, and a blended surface drawn after glass is occluded as it is without the glass. Kit-check `--lobes` measures each on D3D12 and WebGPU. On WebGPU the lobed pass has one more storage buffer for the field, whether or not a pipeline reserves occlusion.

- The kit's [paired cases](../../examples/kit-check/options.hpp) exercise occlusion with supplied indirect light, fog and reflections. A control removes each contribution in turn. The crease uses ambient lighting without an environment atlas. The [starter replay](../../examples/starter/review/tier.mjs) provides the environment, fog and glossy paving.
- The combined reflection shader attenuates diffuse environment light, the specular fallback and the coat separately. It mixes the attenuated fallback with the previous screen hit by confidence. On a hit, the light already includes shading from its source. The hit receives no additional screen-space occlusion factor at the receiver.
- HDR output and the room-probe response with contact shade remain unverified. A fast nearby occluder can still leave a trail in the tested history variants.

## Screen-space reflections

The [guide](../reflections.md) covers setup. The earlier records compare [alternative methods](measurements.md#reflections-68), report [timing](measurements.md#reflections-80) and give the [checks](measurements.md#reflections-151).

### A second view in the floor

For a plane with unit normal `n` and centre `c`, reflect a point `p` by subtracting `2 n dot(n, p − c)`. Apply that transform to the eye and on the right of both world-to-clip matrices. Reversing clip X preserves winding, so the existing programs, lights, shadow pages and vertex deformation work in the other eye. Camera tiles cannot cull lights for that eye, which reads the complete light array. The mirror has its own motion attachment and inherits camera jitter. A fully answered plane discards receiver reflection history. When reconstruction is reserved the mirror has its own pair of colour and axial-depth images. Before reduction a compute dispatch reprojects with the virtual motion and the change in jitter. As in the main photometric history, it tests all four bilinear depth taps, clips previous light to a local luminance and chroma interval, adjusts exposure and reduces reuse with speed. The mirror keeps the current projection shift so the floor can read it before the main reconstruction. Empty samples carry no depth. A cut, plane switch or change of active extent restarts that history. The [matrix test](../../raysynapse/device/tests.cpp) checks that the current and previous reflected projections carry the respective main-view shifts. A smaller scene changes the mirror’s viewport too. The history size is chosen from the output dimensions. Read both technique reports after drawing the same view. A moving camera or an extra glass lobe keeps the stationary integrator off even when the larger history fits.

The [three.js r180 reflector](https://raw.githubusercontent.com/mrdoob/three.js/r180/examples/jsm/objects/Reflector.js) reflects the camera and applies an [oblique near plane](https://terathon.com/lengyel/Lengyel-Oblique.pdf). Here an ordinary depth projection keeps the axial distance used by fog, motion and roughness. The fragment program clips the negative half-space after taking texture gradients. The mirror does not recurse. It rasterizes the original mesh of a tiny emitter because the filtered footprint belongs to the primary camera. The front-surface capture does the same. As with [Unreal's planar reflections](https://dev.epicgames.com/documentation/unreal-engine/planar-reflections?application_version=4.27), draw distance and resolution both matter to the extra cost.

Each camera picks the nearest front-facing plane intersecting a potentially glossy draw. The draw test is conservative for textured roughness, custom shading, occlusion and padded bounds. Mirrored visibility starts with enabled draws before camera culling, so a moving light source can leave the window without leaving its reflection. Medium uses half the active dimensions and three quarters of the requested range. High uses three quarters of the active dimensions and the full range. The allocation fits the larger case before drawing. Low uses the screen.

A point on the plane projects to the same pixel with X reversed. The trace checks the shaded normal, the roughness, the rectangle and the signed distance within 2 mm. Its footprint grows as roughness squared times the fraction of virtual-eye depth beyond the receiver. The full-resolution mirrored depth sets the blur radius, starting at zero at contact. The reduced levels carry premultiplied colour, coverage, depth bounds and a covered depth moment. Each of four taps at a level contributes according to its own projected support, even over an empty centre. A tap shares its weight between the two adjacent levels around that support. For strides above four pixels, a wide cone returns four divided by stride of the mirrored contribution. A slope of 1/16 or less keeps the entire signal. A smooth transition spans the next doubling in width. The remaining coverage goes to the prefiltered probe or sky. A fully covered, opaque return very close to the receiver can attenuate an analytic light in the reflected direction. This is a local visibility estimate. It cannot replace a shadow map. Without temporal reconstruction, four samples use the mirrored samples directly. A current, covered region replaces a stale screen return even for a newly empty texel. At the rectangle edge and near the range limit the ordinary screen path takes over. Any remaining weight uses the room and sky.

A single-sample temporal camera can put a moving rigid object on the same sampling grid in both views. The pipeline checks the padded bounds against both frusta and excludes transparent draws, skinning, material programs and lobes. At native size the virtual camera crops empty margins to stay inside the existing allocation. A reduced view fits directly. A projection change invalidates mirror history. For a sharp reflection the current hit supplies velocity with X reversed. The next screen trace still needs the physical depth of the receiver. Other views keep the full field of view, so a moving source can leave the screen and still reflect. `movingMirror` describes this choice for the view. Occlusion can still hide an individual source.

At native size, a one-sample temporal camera with an available mirrored view and no lobe support or marked widths uses stock temporal sampling. The choice precedes camera jitter and visibility. This keeps the same cycle when the moving source stops or leaves the frame. It applies to the whole view, even when the pass later culls every plane. Enabling or disabling this fallback resets temporal history. The mirror stays independent of the primary history selection.

### Reflection source and ray tracing

Before lighting the camera captures the surface behind held glass. A compact view borrows the two camera attachments. Where memory and adapter dimensions permit, WebGPU draws the mirror and this capture into disjoint regions in one render pass. An even row offset preserves the derivative groups. The pass runs the same material and vertex functions, including normal maps and skinning. The trace needs the world position even for a parallel camera. It stores a leading half and a residual for each coordinate. A single half shifted the reflected silhouette as the source crossed the edge. Two more half lanes hold an octahedral normal and roughness. Classification finishes complete plane answers, matte surfaces and empty pixels immediately. Each unfinished 8 × 8 tile appends one origin to an indirect dispatch. A complete rough 2 × 2 group can share a trace if the estimated cone footprint covers the group and the quantised depth, normal and roughness agree. A ray can hit a matte object. The source pyramid therefore still includes matte donors. Opaque materials read the result at their fragment coordinates. With reconstruction active, the pane keeps local or distant specular light and transmits the opaque image with the floor already shaded. Without reconstruction a held transmissive draw uses its own surface normal and depth. Its perspective ray intersects the current copy of opaque colour and axial depth, interpolating reciprocal clip W. The copy already contains the floor reflection. The copy pass also preserves the opaque motion in the next history image until the main resolve overwrites it. Only the held draws rebind this motion at the reflection slot. A hit uses the depth and velocity at that hit, and a miss rejects the old return. A miss or parallel projection keeps the local or distant reflection. This cannot recover stacked panes or objects hidden from both views.

**Which layer owns the traced colour.** One image holds the traced reflection of the nearest layer, with the sign of its confidence telling glass from opaque. An opaque surface behind a pane therefore ignores it. Opacity counts as full down to 1.5 steps of 255 below one, because block compression stores 254 in many opaque blocks.

**Blended surfaces.** Both reflection passes keep one surface for each pixel. The packet writes −1 for the alpha cutoff of a blended draw, which cuts nothing and tells these passes that the draw blends. The mirrored view then drops its pixels below half opacity, so smoke does not hide what stands behind it as a solid sheet. The pass that finds the nearest layer drops a blended pixel at or above `maxRoughness`. Such a surface cannot take the traced colour, and an opaque floor behind it would ignore a colour marked for the layer in front. A host that packs its own instances and leaves the cutoff at zero keeps the earlier behaviour.

### Why test other methods

[McGuire and Mara](https://jcgt.org/published/0003/04/04/paper.pdf) intersect the interval between consecutive projected depths with a layer of finite thickness. Coarse strides skip narrow geometry. A minimum and maximum axial depth can exclude empty cells conservatively, but a depth discontinuity in a cell does not establish a back face. [FidelityFX SSSR](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/stochastic-screen-space-reflections/) builds depth levels, classifies tiles and resolves stochastic samples with history. Its environment input has no room transform. The [kit comparison](../../examples/kit-check/README.md#screen-space-reflections) keeps that distinction visible.

For rough surfaces, [Heitz](https://jcgt.org/published/0007/04/01/paper.pdf) stretches the view by the GGX slope scale, samples the projected disk with weight (1 + view.z) / 2 and transforms the normal back. Sampling visible normals avoids spending rays on hidden facets. [Frostbite](https://h3.gd/stochastic-ssr/) reuses nearby hits with weights proportional to the lobe divided by sampling density. Normalizing the sum reduces variance but can leak across object boundaries. For temporal reuse [NRD](https://github.com/NVIDIA-RTX/NRD/blob/master/README.md) distinguishes distance to the first relevant specular hit from total path length. A floor's velocity alone cannot track a reflected lamp. [Far Cry 6](https://gpuopen.com/download/GDC_Performant_Reflective_Beauty_Hybrid_Ray_Traced_Reflections_In_Far_Cry_6.pdf) pairs screen traversal with geometry queries. The second method can find missing objects but adds traversal, acceleration updates and hit shading. See the [experiment log](../progress.md#reflect-a-lamp-beyond-the-screen) for the comparison.

### History and filtering

Just before tracing, a view with usable history builds an RGBA16F pyramid of up to six levels, starting at half the output size. Each texel stores colour multiplied by its geometry coverage. Sky has zero coverage. The pass reads exposed colour and positive axial depth at the unjittered output resolution, even if [temporal reconstruction](../lighting-motion.md) draws a smaller scene or keeps a larger history. Each window and [render target](../display.md) keeps its own source camera, exposure and size. A cut, resize, shared history reset, illuminance measurement or surface inspection invalidates the source.

A second pyramid stores minimum and maximum axial depth. In a stable view a sharp ray visits cell boundaries in the previous camera. In each cell it compares the range of the ray segment with that of the stored depths. It descends on overlap and skips an empty cell. At a leaf it solves for the intersection using reciprocal clip W and depth divided by W. The projected coordinates work for parallel cameras too. A single cell is unreliable on a jittered silhouette. With temporal accumulation or roughness at least 0.2, a dithered march and bisection refine the first crossing instead. Where a ray passes behind a surface, both ways [estimate how deep the object is](#rain-snow-and-wet-ground) from its width and height in the picture, up to `ScreenReflections::maxThickness`. It reads the finest level of the range pyramid, at most seven times for each direction.

Rough surfaces retain the original four stratified directions over the reflection cone. Its radius scales with roughness squared. Each hit uses the colour level subtended at its image distance. Ordinary temporal reconstruction accumulates the whole shaded image. Explicit fractional level weights keep the screen and mirror filters consistent on both players. The diagonal pattern on the screen path remains.

The **withdrawn experiment** sampled one visible GGX normal per pixel and frame. The trace writes the direction and distance alongside colour and confidence. The resolve gathers up to 20 neighbours. It rejects different layers and inconsistent receiver planes. The ratio of GGX weights favours hits likely under the receiver's lobe. The first six samples estimate variance in confidence and set the radius of the remaining taps between two and six pixels. A confidence-weighted hit distance places a virtual point behind the mirror. The previous camera projects this point into a separate pair of reflection histories. Large changes reduce the weight of the previous image. Shared history resets invalidate both. The scene still used the normal [temporal resolve](../lighting-motion.md). In a turn the history repeated the head of a moving character on the wet street. The [comparison](../progress.md#reflect-a-lamp-beyond-the-screen) records both rejected corrections.

Confidence fades over `edgeFade` at each edge, over the last fifth of `maxDistance`, over the top quarter of the roughness range and where the pyramid is empty. It also falls with the depth of the ray behind the surface that it meets, from 1 at the surface to 0 at the estimated thickness. A hit replaces the environment or room probe's base reflection by that confidence. Clear coat keeps the environment. With contact shade the base reflection is `lerp(environment * visibility, traced, confidence)`. The hit already contains the lighting at its source. Without an environment, traced radiance is added with the base lobe's split-sum weight ([Karis 2014](https://www.unrealengine.com/en-US/blog/physically-based-shading-on-mobile)). The reflected contribution is bounded by the source times the Fresnel weight.

### Which draws the capture takes

The trace needs the position, normal and roughness of the surface in front at each pixel, before the camera pass lights it. The camera pass cannot record them for the same frame, because it reads the traced colour while it shades: host colour, fog and exposure all follow the reflection. The capture stays a pass of its own, and only what it draws is small.

1. **Depth of the solid surfaces that cannot reflect.** The programs with depth alone draw it, as before the camera pass [in the browser](#depth-before-colour-in-the-browser) and [on Direct3D 12](#depth-before-colour-on-direct3d-12).
2. **Surfaces that can reflect.** Below two triangles a pixel their depth goes first too, and a pixel runs a program only where such a surface is in front. Above that they write depth while they run it. A draw counts as unable to reflect when its material has no map, shader or lobes and is rougher than the limit, when it is unlit, when it is hair, and when its style has `reflects` off. The trace gives those pixels no confidence, so the picture is the same. The program ends with the surface and holds no light. In WebGPU it is a version made by a pipeline constant. On D3D12 it is a file of its own, `surface-ps` for the stock materials and `material-<name>-surface-ps` for a shader of yours. A player staged without these files, and lobed surfaces, use the ordinary program, which returns at the same place.
3. **Surfaces without a depth program,** such as those of a shader that says `discard`. They draw whole, also when they do not reflect, because they can hide a mirror.
4. **Blended surfaces that can reflect.** They stand in front of the solid ones, as before.

[`mr::Front`](../../raysynapse/device/passes/material.hpp) holds this choice for WebGPU and Direct3D 12. Vulkan shades every solid surface in its capture.

The camera pass then starts with this depth and does not draw it again. It draws its own when a blended surface can reflect, when thin features are drawn apart, or when a mirrored view shares the attachment.

`DrawStyle::reflects` travels as the sign of `Instance::emissive.w`. A surface that opts out writes an empty pixel where it is drawn whole, and the camera pass does not read the traced image for it. Two surfaces at exactly the same depth are the one case where the picture can differ from a capture in one pass: the last drawn one wins, as in every pass that follows its own depth.

### Reflection resources and bindings

One full-sized RGBA16F image holds the resolved radiance and confidence. Two half-size pyramids with up to six levels bring this to about 13.3 bytes per output pixel per view. The camera reuses its two attachments for the surface draw, including at four samples where the trace reads sample zero. Reflection constants occupy 256 bytes before device alignment. These images and buffers count in the memory check of the render targets. The trace uses twelve WebGPU bindings including the tile list. Classification writes a separate three-word indirect argument buffer. Unbind it before dispatching the trace. Unavailable inputs share existing read-only bindings. The scene program gets one texture at group 0 binding 14, or t9 in space1 on D3D12. Disabled pipelines bind an empty input. The scene cache is invalidated on field or buffer replacement.

| Camera layout | Sampled textures before → now, of 16 | Storage buffers of 8 | Groups of 4 |
|---|---|---|---|
| Photometric | 6 → 7 | 3 | 2 |
| Shadow pages | 7 → 8 | 4 | 2 |
| Terrain layers and pages | 11 → 12 | 5 | 3 |
| Packed lobe maps and pages | 12 → 13 | 4 | 3 |
| Independent lobe maps, pages and contact shade | 14 → 15 | 5 | 3 |

The last row counts 23 → 24 entries including three samplers and one uniform. The former reflecting program needed two sampled textures, constants and a sampler. It had no lobe variant. See [camera layouts](../../raysynapse/device/webgpu/transport.cpp). The front layer marks its confidence with a sign so a pane and the opaque copy behind it do not apply the same hit twice. A single front depth cannot trace through a stack of panes.

Two aligned prefiltered environment atlases can share the environment binding. In the lower atlas the reflected ray meets the room box. Interpolation between local GGX kernels uses their slope widths (tile index divided by nine, squared). The lookup uses that intersection seen from the probe centre. The upper atlas keeps the sky at infinity. Blend radiance with the box weight and then replace the fallback by the hit confidence. An older game providing only one atlas keeps its directional correction.

### Reflection accuracy and coverage

The [current test log](../progress.md#reflect-a-lamp-beyond-the-screen) records the combined camera, geometry trials and outstanding failures. The following measurements describe the earlier linear march and four-ray filter.

[Kit-check](../../examples/kit-check/README.md#screen-space-reflections) covered both players with controls at 1 and 4 scene samples, an environment, perspective and orthographic cameras including grazing views, batched render targets, cuts, absorbing fog, refused settings and recovery. Zero strength matched the unreserved path. With reflections reserved, changing strength from 1 to 0.8 left unaffected rows unchanged after one frame, against 183 codes of difference with a cut. Without a reservation, changing strength still resets history.

[District](../../examples/district/README.md) combined reflections with GPU skinning, sun cascades in shadow pages, the bloom pyramid and a display target over 501 frames on each player at fixed exposure (`DISTRICT=manual,wet`) with no D3D12 debug messages. The earlier runs did not measure automatic exposure in motion, HDR output, room probes, transparent surfaces, objects moved by a surface shader's vertex function, scattering fog or a moving glossy reflector. In Meridian's unlit mirror chamber 1.55% of pixels differed between players by more than two codes, over the 0.5% limit.

- **Motion.** The previous camera supplies the source without motion-vector reprojection. A ball rolling at 2.4 m/s over a mirror lagged the analytic image by 4.4 px at its reflection's centre, against 3.6 px of motion per frame. About 200 green pixels fell outside the exact ball, against 17 for the analytic ball under the same temporal resolve. The limit was 230 px, or 1.5 × 17 plus one frame of motion across the ball.
- **Fog.** [Volumetric fog](../fog.md) enters the source and applies again between the eye and the reflector. With absorbing fog at extinction 0.08 per metre, albedo 0 and a post 10 m away, the reflection was 23.5% darker than its true mirror image in the same fog. In light fog this error scales with the density along the view ray.
- **Thickness.** These numbers belong to the earlier trace, which took every object as 0.3 m deep by default. The present one [estimates the depth](#rain-snow-and-wet-ground) of each object. A single layer cannot distinguish an 8 cm post from a solid 0.3 m post. With a thickness of 0.3 m 26 red pixels fell outside the post's 592-pixel analytic reflection, 4.4% against a [0.5% limit](../roadmap.md#parked-issues). Before exact refinement it was 58%. A thickness of 0.1 m left none outside. In the 1 m block test the wall behind showed through 1.5% of the reflection at 0.3 m against a 5% limit. At 0.05 m thickness the leak grew to 6.2%.
- **Orthographic view.** The fixed camera sat 0.6 m high, pointed 3.4° down and covered 5 m vertically. Below the eye plane the floor fell behind the camera. The reference expected a mirror on those rows, so 108 of 168 rows were missing and colour at 50% and 75% of post height was 100% low. The test remains unmet. On the 59 rows where the floor appeared, edges matched within 0.00 px. A steeper parallel view matched within 0.15% in colour. A perspective camera at the same eye passed all checks.
- **Tip.** The grazing margin can discard hits within a pixel and a half of a silhouette. The last 4 of 117 rows of a 1.6 m post's reflection fell short or jagged by up to 8 px. The rest were within 1 px.
- **Roughness.** On a floor at 0.4 roughness the post's reflection widened from 18 px at contact to 28 px farther away (10–90% edge in a single frame). The largest rise after a fall was 7.5% of the peak, below 10%. A faint diagonal pattern and edge speckles remained after settling. Across 30 frames the 99th percentile of per-pixel deviation was 1.36 SDR codes on D3D12 and 1.32 on WebGPU, below 1.5. Before sampling the full disc the deviation was 0.67.

**Reused depth and history.** The camera can reuse reflection depth when it covers all the opaque receivers that need it. Otherwise it fills the missing depth before lighting. A rejected view cannot publish new reflection history. With FSR active, a reconstruction reset also restarts reflection history, even if the camera did not move.
