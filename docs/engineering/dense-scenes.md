# Dense scenes plan

24 December 2026 · [Roadmap row 6](../roadmap.md#one-build-a-shared-baseline-more-on-capable-hardware) · P3.1, P4.5 · [Release gate](../qualification.md)

This page fixes what "done" means for scenes with very many triangles. It says how RaySynapse stands beside other engines, what to build first and how much each step can save. Results go in the [test log](../progress.md). A limit here never moves to fit a result.

## The scene

A generated stone town that every renderer draws from the same files: 6,303 objects made of eight meshes, one sun, no textures. It comes in two sizes. The placement, the light and the three camera paths are the same in both.

| | Triangles placed | Triangles in the street view | Largest mesh |
|---|---:|---:|---:|
| Town | 81 million | 52 million | 21,248 |
| Scan | 1.6 billion | 1.0 billion | 424,960 |

The town has more than a hundred times the triangles of Meridian. The scan stands for models from a scanner or a sculpting tool that nobody has reduced. The [scripts](../../examples/kit-check/reference/README.md#dense-scenes) make both.

- **Street.** A walk between two rows of houses. Most of the town is in view and hidden behind the first houses.
- **Roofs.** A flight above the town. Little is hidden.
- **Close.** A slow pass along a carved wall. Nearly everything is hidden.

A third size, the **grove**, puts trees, bushes and grass on the same streets, 87 million triangles that all move in the wind. It has no limits of its own yet and was not drawn in Unreal. [Its results](../progress.md#draw-scanned-models-and-forests-from-clusters) are in the log.

## Where we stand

Times on the graphics card in ms, median of the path at 1920 × 1080 on an RTX 4090 with Direct3D 12. Every renderer leaves out bounce light, reflections and ambient occlusion and rebuilds its picture over time at native size.

| | Street | Roofs | Close |
|---|---:|---:|---:|
| **Town** | | | |
| RaySynapse before this work | 3.40 | 3.74 | 2.75 |
| RaySynapse, detail levels, hidden objects skipped | 1.32 | 1.96 | 1.00 |
| RaySynapse, virtual geometry | **1.24** | **1.55** | **1.02** |
| Unreal Engine 5.9, Nanite and virtual shadow maps | 2.10 | 1.98 | 1.94 |
| Unreal Engine 5.9, its own detail levels and shadow cascades | 1.57 | 1.41 | 1.50 |
| **Scan** | | | |
| RaySynapse before this work | 10.73 | 8.89 | 8.67 |
| RaySynapse, detail levels, hidden objects skipped | 2.71 | 3.78 | 1.90 |
| RaySynapse, virtual geometry | **1.77** | **1.93** | **1.40** |
| Unreal Engine 5.9, Nanite and virtual shadow maps | 2.19 | 2.07 | 2.01 |

Unreal could not be timed with its own detail levels on the scan. Its importer had not finished the second mesh after twelve minutes.

All of these ran at 2,760 MHz or more. A card lowers its clock when a frame leaves it idle, so a fast technique looks slower than it is unless [something keeps the card busy](../progress.md#draw-scanned-models-and-forests-from-clusters) between two timed frames.

The same frames in Chromium with WebGPU, on the same card. No shipped engine draws this scene there.

| | Street | Roofs | Close |
|---|---:|---:|---:|
| Town, detail levels, hidden objects skipped | **1.34** | 2.15 | **1.01** |
| Town, virtual geometry | 1.71 | **2.05** | 1.23 |
| Scan, detail levels, hidden objects skipped | 2.87 | 3.87 | 2.08 |
| Scan, virtual geometry | **2.28** | **2.45** | **1.82** |

Both have the test for hidden objects, as in a new game. In the street and along the wall of the town virtual geometry takes 0.37 and 0.22 ms more, so it misses its limit on two of the six paths. A whole frame still takes less time with it on all six, by 4 to 33%, because the script and the browser have less to do. The rows that stood here until 26 December were too high, because [the clock counted waits of the browser](../progress.md#time-a-browser-without-its-waits). No slower card has been measured in a browser.

A fast picture is only worth something if it is the same picture. So the first 60 frames of each path are compared with the same frames drawn from every triangle, by the same renderer. The number is the share of blocks of 8 × 8 pixels whose mean differs by more than 2 of 255 in any colour.

| | Street | Roofs | Close |
|---|---:|---:|---:|
| **Town** | | | |
| RaySynapse, detail levels | 0.040% | 0.290% | 0.073% |
| RaySynapse, virtual geometry | **0.013%** | **0.055%** | **0.029%** |
| Unreal, Nanite | 0.143% | 0.292% | 0.046% |
| **Scan** | | | |
| RaySynapse, detail levels | 0.450% | 0.438% | 0.266% |
| RaySynapse, virtual geometry | 0.205% | 0.591% | 0.124% |
| RaySynapse, virtual geometry, `stage.detail(0.5)` | **0.104%** | **0.313%** | **0.033%** |
| Unreal, Nanite | 0.115% | 0.329% | 0.044% |

The largest jump of a block between two frames that every triangle does not make, in codes of 255. The numbers in brackets leave out blocks with sky, which is black in Unreal:

| | Street | Roofs | Close |
|---|---:|---:|---:|
| Town, virtual geometry | **7.9** | **5.1** | **8.9** |
| Town, Nanite | 62.2 (17.9) | 17.3 (17.4) | 19.7 (9.8) |
| Scan, virtual geometry | **22.2** | **10.5** | **14.1** |
| Scan, Nanite | 66.8 (24.0) | 13.9 (13.9) | 21.4 (14.2) |

**What it says.** Virtual geometry takes less time than Nanite on all six paths. On the town it is also closer to every triangle. On the scan it is not: Nanite changes about half as many blocks and makes fewer small jumps. With `stage.detail(0.5)` the scan is as close as with Nanite and takes 2.16, 2.32 and 1.72 ms, which is 12% more than Nanite over the roofs. So no single setting meets both limits on the scan. Unreal's own detail levels are the fastest on the town. They change 6% of the view over the roofs, so they are not the bar.

**Corrected twice on 25 December 2026.** The first version of this table compared Nanite with its own finest setting, which is not every triangle of the scan. The second one compared stills, gave the two engines different tone curves and let the noise of two Unreal runs count as detail. It said that the scan meets its limit. It does not. [How it is measured now](../progress.md#film-nanite-beside-virtual-geometry).

## Where the time can go

The study draws the town in software and counts what each step leaves for the camera to draw. Millions of triangles at half a pixel:

| | Town: street | roofs | close | Scan: street | roofs | close |
|---|---:|---:|---:|---:|---:|---:|
| In the view, every triangle | 52.6 | 65.0 | 35.8 | 1,052 | 1,301 | 717 |
| One detail level for each object, as today | 20.3 | 22.8 | 15.1 | 65.8 | 64.6 | 51.1 |
| Leave out objects that are hidden | 4.0 | 18.5 | 0.9 | 18.5 | 52.8 | 7.0 |
| Leave out clusters of 128 triangles that are hidden | 1.6 | 6.5 | 0.1 | 5.0 | 13.8 | 0.6 |

- **Skip what is hidden.** It takes away three quarters to nine tenths of what is left. No other step comes near.
- **Test small pieces.** Over the roofs few objects are hidden as a whole, but most of their triangles are.
- **Let every page of a shadow choose for itself.** It was half of the frame in the scan and is done.
- **Choose the detail for each piece.** It matters where an object reaches from the camera into the distance.

A cheaper triangle comes after that. A million triangles cost about 0.05 ms on this card.

## Done means

All of this holds from one build and one set of settings.

### 1. The camera and the shadows skip what is hidden

- On both backends an object behind a wall costs no triangles. A game does nothing for it.
- The picture is the same, byte for byte, as without the test. That holds through a walk, a fast turn, a cut, a teleport and a door that opens.
- A device that cannot do it draws as today and reports that.

### 2. A game has virtual geometry

It is on by default since the owner's decision of 24 December 2026, and one setting turns it off. The first version of this plan had it off. Models that gain nothing from it cost nothing.

- The importer cuts a model into clusters of at most 128 triangles and joins and simplifies them step by step. Every cluster knows the error it makes.
- The graphics card chooses the clusters for each view and each shadow page, by their own error and by what is hidden. One model can be fine near the camera and coarse at its far end. No crack opens between the two.
- Where the card allows it, very small triangles are drawn in a compute shader and the rest through mesh shaders. *[Left out](../progress.md#leave-very-small-triangles-to-the-ordinary-draw) on 25 December 2026. The time limits hold without it at the default error, but not over the roofs of the scan at half the error.*
- Clusters load from disk when a view needs them and leave when memory is short.
- Without the setting, or on a device that cannot do it, the [detail levels](../lod.md) of the same file draw. The state says which technique drew and why.
- Every opaque material works with it, with skin, paint, probes, fog and reflections.
- Plants that a shader moves in the wind draw from clusters too, with their shadows and their motion, and keep their leaves in the distance.

### 3. It is at least as good as what ships

Unreal Engine 5.9 with Nanite is the shipped reference, on the same files and the same card.

| On each of the three paths, in both sizes | Limit |
|---|---|
| Whole frame on the graphics card, Direct3D 12 | No more than Unreal's |
| Share of changed blocks against full detail | No more than Unreal's |
| Largest jump of a block between two frames that full detail does not make | No more than Unreal's |
| Processor time for a frame of the town | Less than the detail levels take today, 2.7 ms |
| Memory for travel through four times the budget of clusters | Stays inside the budget, with no hole and no wait above 33 ms |

No shipped engine draws this scene in a browser on this computer. There the limit is our own renderer: less time than its detail levels take on every path, with the same picture as Direct3D 12 within 3 of 255.

### 4. A small device gains too

The town at Medium takes less time on a MacBook Air M5 with hidden objects skipped than without. A scene in which nothing is hidden loses no more than 0.3 ms there.

### 5. Others can check it

- The scene, the scripts for every engine and the measuring player are public.
- Each part has a guide with cost, limits and errors, a row in the feature matrix and tests with a control that fails.
- An independent review of real footage beside Unreal finds nothing a player would notice. The owner has the last word.

## Closed with open points

The owner closed this work on 25 December 2026, with these limits missed or not measured. The limits above stay as they were.

| Limit | State |
|---|---|
| Changed blocks no more than Nanite, on the scan | [Missed](../progress.md#film-nanite-beside-virtual-geometry) at the default error, 0.205, 0.591 and 0.124% against 0.115, 0.329 and 0.044%. `stage.detail(0.5)` meets it and is 12% over the time limit above the roofs |
| Less time than detail levels in a browser | [Missed](../progress.md#time-a-browser-without-its-waits) on two of six paths, by 28% in the street and 22% along the wall of the town. This said five of six until 26 December, from a clock that was wrong |
| The town and an open scene at Medium on a MacBook Air M5 | Not measured |

An independent review found no pop, hole or jumping shadow. The faults it saw are those of [the sun's shadows](../roadmap.md#parked-issues) and are there with every triangle too.

## Order of work

Each stage lands on `main` by itself, with its fallback, tests and guide. The largest saving comes first.

| Stage | Delivers | State |
|---|---|---|
| 1 | Shadow pages that choose their own detail | [Done](../progress.md#let-every-shadow-page-choose-its-detail) on 24 December 2026 |
| 2 | Clusters from the importer | [Done](../progress.md#draw-scanned-models-and-forests-from-clusters) on 24 December 2026 |
| 3 | The graphics card picks clusters by error, view and what is hidden, for the camera and the shadows, on both backends | [Done](../progress.md#draw-scanned-models-and-forests-from-clusters) on 24 December 2026, on by default. [The picture](../progress.md#film-nanite-beside-virtual-geometry) meets its limit on the town and misses it on the scan. The jumps meet theirs on both. The processor time missed it then and [meets it](../progress.md#leave-very-small-triangles-to-the-ordinary-draw) since 25 December |
| 4 | Hidden objects skipped for every scene, without clusters | [Done](../progress.md#skip-objects-behind-others) on 24 December 2026, on by default. [It rests](../progress.md#rest-the-test-for-hidden-objects-beside-virtual-geometry) beside virtual geometry in a browser. The MacBook Air run is open |
| 5 | Mesh shaders and small triangles in compute, on cards that allow it. Half the error on the scan in the same time | [Left out](../progress.md#leave-very-small-triangles-to-the-ordinary-draw) on 25 December 2026. They would save about 0.2 of 1.9 ms on one of the two backends. Half the error is a setting, costs 0.34 to 0.40 ms and is [as close as Nanite](../progress.md#film-nanite-beside-virtual-geometry), but 12% slower over the roofs |
| 6 | Clusters and textures that stream from disk | [Done](../progress.md#read-the-detail-of-a-model-while-you-play) on 25 December 2026, for clusters and for images |

## How it is built

- **Groups are the unit.** The importer joins about 16 neighbouring clusters into a group, simplifies the group with its border held in place and cuts the result into new clusters. So a group is drawn fine or coarse as a whole and its border always fits. A group lies in one page of the file, which is also what streaming loads.
- **A tree finds them.** The groups of a model hang in a tree with 32 branches at each step. The graphics card walks it one step for each dispatch, for the camera and all shadow pages at once. It visits only what is in the view and fine enough to matter.
- **One formula for the error.** The test measures the error as the detail levels do, at the nearest point of a sphere. The sphere of a coarser group encloses those of the finer ones, so both sides of a border always decide alike.
- **One list, one draw for each material.** A compute pass writes the corners of the chosen triangles into one index buffer. The vertex shader reads the vertex from a buffer. The processor then encodes as many draws as there are materials, however many objects there are. That matters most in a browser, where every indirect draw has a cost of its own.
- **The programs that draw stay the same.** Only the first step of the vertex shader differs. So every opaque material works, and both backends share one design. Mesh shaders could read the same list of clusters.
- **Two rounds.** The first draws the depth of what last frame's depth does not hide. The second tests the rest against the depth of the first. Then the colour is drawn once for each pixel. Nothing that comes into view is missing for a frame.
- **A full list never leaves a hole.** If the triangles do not fit, the card walks the tree again with twice the error, in the same frame. That pass has no work otherwise.
- **Small vertices.** A cluster stores its own vertices in 28 bytes each instead of 64. All clusters of a model use one grid for positions, so shared corners stay exactly shared.
