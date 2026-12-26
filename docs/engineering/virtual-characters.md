# Virtual geometry for moving bodies

25 December 2026 · [Dense scenes plan](dense-scenes.md) · [Virtual geometry](../virtual-geometry.md) · [Skinning on the graphics card](../skinning.md) · [Release gate](../qualification.md)

[Virtual geometry](../virtual-geometry.md) draws static models and plants from small clusters. Bodies that follow joints began without them. This page says how other renderers solve that, what we should build, in which order, and what "done" means. A limit here never moves to fit a result.

**State.** Three of eight stages are done. The importer gives every skinned model simpler versions and clusters that keep their joints. On Direct3D 12 the renderer draws a body from clusters [where that is usually faster](#clusters-or-simpler-versions), and from the [simpler versions](../lod.md#animated-models-on-a-stage) elsewhere. In the browser clusters work too, but bodies do not use them by default yet. How fast they are there is [not known](#browser-times). Shadows always come from the simpler versions. Hidden bodies, shadows from clusters and the scene beside Unreal are still to come. Lines in our code are those of `ea0f3220`.

### Browser times

**The browser times on this page prove nothing, in either direction.** They came from a clock that also [counted waits of the browser](../progress.md#time-a-browser-without-its-waits). They stay here as a record of what was run, and they are being measured again. That goes for N in the browser as well, and for both limits that were judged by them. The times on Direct3D 12 are right.

**The short answer**

- Pose the corners of a cluster when it draws, from one shared copy of the model and one small list of matrices for each body. Do not store posed vertices for each body.
- Bound a cluster by what its own joints do to its sphere. That is safe for any matrices.
- Judge the detail error as it is in the file, times the largest stretch of the joints. The importer simplifies with bent joints in view.
- Faces with blend shapes, hair and cloth stay on today's path at first. One body mixes both, draw by draw.

## What a game brings

These needs are common to games with many animated bodies. The plan has to answer each one.

| Need | Answer |
|---|---|
| About 30 bodies of 50,000 to 60,000 triangles near the camera, and a hero of 150,000 to 500,000 | One shared copy of each model, detail for each cluster. [Memory and work](#where-vertices-are-posed). One test scene has exactly this |
| Finished matrices each frame, from clips, a simulation or physics | Nothing is computed ahead for a clip. Bounds come from the matrices of the frame. `Skinning::setPalette` takes any finite matrices today (`engine/render/skinning.hpp:321`) |
| Bodies come apart. Any part may show, and parts of one body move in different poses | Every draw has its own clusters and names its own list of matrices. [Parts](#bodies-that-come-apart) |
| 40 or more bodies that rest | The renderer compares matrices, so the caller does nothing. [Rest](#bodies-that-rest) |
| Host shaders with numbers for each draw, vertex colours, two-sided surfaces, light layers, shadows of several lamps, motion vectors | All of these but motion come with the static path today. [What stays the same](#what-stays-the-same) |
| Cables one or two pixels wide | They must not break or thicken. The import test has twelve of them |
| A failure of one body | That body alone draws its detail levels. [Fallbacks](#fallbacks) |

## What others do

Only pages, papers and code that were read are listed. Ideas from Unreal's source are in our own words, and none of its code is here.

### Unreal Engine 5.9

Read in the installed source, version 5.9.0. Paths are below `Engine/`.

**It covers skinned meshes, and it is on by default.** `r.Nanite.AllowSkinnedMeshes` and `r.SkinnedMesh.RenderNanite` are both 1 (`Source/Runtime/Engine/Private/Rendering/NaniteResources.cpp:109`, `Private/Components/SkinnedMeshComponent.cpp:176`). Each mesh has its own switch.

| Question | What it does | Where |
|---|---|---|
| Posing | On demand, for each vertex of a cluster that draws, with the joints of this frame and the last | `Shaders/Private/Nanite/NaniteVertexDeformation.ush:107` |
| Bounds | A box from the bind pose, moved by every joint of the cluster and joined. Tree nodes have a joint list too | `NaniteVertexDeformation.ush:269`, `NaniteClusterCulling.usf:154` |
| Many joints | At most 16 for a cluster or a node. With more it uses the bounds of the whole body | `Shaders/Shared/NaniteDefinitions.h:34`, `NaniteEncodeSkinning.cpp:98` |
| Detail error | Judged on the sphere of the bind pose. The pose does not change it | `NaniteClusterCulling.usf:240` |
| Weights when simplifying | They do not count. A new vertex takes all the joints of one original vertex | `Source/Developer/NaniteBuilder/Private/Cluster.cpp:1053`, `:1435` |

**It does not cover these.**

- **Blend shapes.** Epic's page for 5.9 says that deformation with morph targets [is not supported](https://dev.epicgames.com/documentation/en-us/unreal-engine/nanite-virtualized-geometry-in-unreal-engine). The word does not occur in its cluster builder, renderer or shaders either.
- **Cloth simulation.** The builder, renderer and shaders have no input for it. This follows from the source. The documentation does not say it.
- **Hair bound to such a mesh**, on the path that follows its detail levels (`Plugins/Runtime/HairStrands/Source/HairStrandsCore/Private/GroomManager.cpp:685`).
- **Blended materials.** [Opaque and masked](https://dev.epicgames.com/documentation/en-us/unreal-engine/working-with-naniteenabled-content) only.

### Other work

| Source | What it does | What we take |
|---|---|---|
| [Conservative Meshlet Bounds for Robust Culling of Skinned Meshes](https://doi.org/10.1111/cgf.14401), Unterguggenberger and others, 2021 | Computes tight bounds for each clip ahead of time, for minutes. Poses in the mesh shader. Two crowds of about 400,000 meshlets each, one moving and one still, take 5.69 instead of 7.23 ms on an RTX 3070. No detail levels | Culling pays. The method needs every clip in advance, so it cannot serve physics. Cones save at most 11% and cost 3% where nothing is hidden |
| Large Scale GPU-Based Skinning for Vegetation in Alan Wake 2, Kandar, GDC 2024 | Poses every object into vertex buffers first. 4,700 meshes, 6.9 million vertices, 80 MB, 1.45 ms on a PS5. Meshes that share a pose halve the memory | Posing itself is cheap, about 0.14 ns a vertex there. Storing it is not |
| [vk_animated_clusters](https://github.com/nvpro-samples/vk_animated_clusters), NVIDIA | A vertex buffer for each instance, posed by compute, for ray tracing | The same choice, for the reason that rays need it |
| [Inside Anvil](https://news.ubisoft.com/en-au/article/6u0kflsdY20YlnZks7rUeG/inside-anvil-the-technology-powering-assassins-creed-shadows), Ubisoft | Virtual geometry in Assassin's Creed Shadows | It does not say whether bodies use it. Open |

## Bounds that follow the joints

**Why it is safe.** The weights of a corner are not negative and sum to one. So a posed corner lies between the places to which each of its joints would take it. A cluster lies in the box around its sphere as moved by each of its joints. This holds for every matrix. `Skinning::bounds` uses the same argument for a whole body today (`engine/render/skinning.hpp:346`).

- **Each cluster names its joints.** Each group and each tree node names those of everything below it. The compute pass reads those matrices and joins the moved spheres to a box.
- **Few are needed.** In the two skinned models of this repository a cluster follows 1 or 2 joints in the middle, 5 at the 99th percentile and 13 at most.
- **At most 32 for a cluster.** The importer splits a cluster that would need more. A group or node with more follows all joints of the body. Unreal's limit is 16.
- **How tight.** On the driver the box is 1.6 times as long as the tightest one, 2.1 times at the 90th percentile. A test body with eight soft weights on every corner has 2.7. A sphere for each joint would be tighter. Build it only if the hidden-object test turns out weak.
- **No cones.** Our clusters have none. The index pass tests every triangle by its posed corners, so back faces go exactly as they do today (`clusterIndices` in `engine/device/shaders/clusters.slang`).
- **The last frame.** The first round tests against last frame's depth. It needs the box from last frame's matrices.

**Left aside.** One reach for the whole body, as plants use, is safe but far too loose for a hand that is far from its rest.

## The detail error of a bent body

Both sides of a border between groups must decide alike, or a crack opens. So the test may only use numbers that both share, and it may never call a coarser group better than a finer one.

**The rule.** Take the error in the file times the largest stretch of the joints, seen at the nearest of the moved spheres. A coarser group has a larger sphere, a larger error and all the joints of the finer ones. So its result is never smaller. A depth is a plain sum of coordinates, so no posed point of the shape before simplifying is nearer than the nearest moved sphere. A distance to the eye would not give that.

This sphere holds the shape before simplifying. A corner that simplifying moved can lie a little outside it, by 4 cm in one cluster of the static test cables too. So it only judges detail. What is hidden goes by another sphere, around the corners that draw, and that one holds them all.

**What a pose adds.** Simplifying also moves weight from one joint to another, and an edge that now crosses a joint cuts its corner when the joint bends. At rest nobody sees either. Four answers were tried, with every joint turned by up to 40 degrees and one pixel allowed.

| Answer | Result |
|---|---|
| Store how much weight moved and add a proven limit for it to the error | **Dropped.** The whale at 20 times its size takes 69,600 triangles instead of 15,300, and 0.15 instead of 0.32 pixels is no gain that anyone sees. Measured with an earlier version of this code |
| Count weights when simplifying, as a move across the group | **Replaced.** Enough for bodies. Bent cables near the camera missed the pixel in 35 of 528 poses, by up to 4 pixels |
| Let the error grow with how far the joints of a cluster turn against each other, from the matrices of the frame | **Dropped.** It never missed, up to 70 degrees. But bent cables take 38,600 triangles instead of 11,600 at 1.6 m and 18,500 instead of 1,200 at 25 m, and a body at 25 m 27,900 instead of 6,500 |
| Show the simplifier each group in seven bent poses, beside its rest | **Kept.** No number more in the file and no work for the graphics card |

The last one follows [Pose-independent Simplification of Articulated Meshes](https://pixl.cs.princeton.edu/pubs/DeCoro_2005_PSO/skeleton.pdf) by DeCoro and Rusinkiewicz, 2005. They use 16 poses and find that 8 or even 4 give good results. Ours turn each joint by up to about 45 degrees around each axis. They are the same on every machine.

The largest stray of a posed surface in pixels, at 3, 8, 20 and 60 times the size of the model:

| Part | Joints ignored | Seven poses | Triangles |
|---|---|---|---|
| Whale, body | 1.23, 1.49, 0.98, 0.83 | 0.64, 0.64, 0.46, 0.26 | 18%, 7%, 21% and 17% more |
| Driver, eyelids | 2.61, 2.15, 1.31, 0.69 | 1.00, 0.54, 0.29, 0.56 | 12% more, then the same |
| Driver, face | 0.09, 0.58, 0.23, 0.18 | 0.09, 0.20, 0.14, 0.09 | The same or fewer |

Unreal does not count them. That says nothing yet about its picture, which nobody here has compared.

**This is an estimate, not a proof.** Our error is an estimate for static models too. These are the test meshes in random poses that were not used to choose anything, from 1.6 to 25 m. One pixel is allowed. "Missed" means that more than 1 of 100 points strayed further. No pose showed a gap.

| Mesh, largest bend of a joint | Poses that missed | 99 of 100 points, worst pose | Largest stray of one point |
|---|---|---:|---:|
| Body, 40 degrees | 0 of 72 | 0.18 | 0.35 |
| Body, 69 degrees | 0 of 72 | 0.28 | 0.65 |
| Cables, 40 degrees | 0 of 288 | 0.83 | 1.34 |
| Cables, 69 degrees | 11 of 288 | 1.24 | 2.09 |

So a cable that bends by 40 degrees at every joint now holds the pixel. It costs triangles only near the camera: 12,810 instead of 11,630 at 1.6 m, about 2% more at 3 m and none from 8 m on. **Beyond 45 degrees a joint it can still miss**, by a quarter of a pixel in 4% of the poses. Eyelashes strayed 3 to 5 pixels far away in this measure, because some lashes go and others grow in their place, as leaves do. The frozen limits below decide on pictures.

## Where vertices are posed

Three ways, for a body of 55,360 triangles and 27,855 vertices with 150 joints. The model takes 3.8 MB as clusters with joints, shared by all copies. That is measured. 150 joints are an assumption.

| Graphics memory | 1 body | 50 | 500 |
|---|---:|---:|---:|
| Today: every vertex of every body, 192 bytes each | 5.3 MB | 267 MB | 2.7 GB. Refused, over 8.4 million vertices |
| Once for each body, all versions of its detail, 32 bytes a corner | 6.2 MB | 125 MB | 1.2 GB |
| **On demand, 96 bytes a joint for this frame and the last** | **3.8 MB** | **4.5 MB** | **11 MB** |

30 different bodies of this size with a hero of 210,000 triangles take 128 MB on demand and 189 MB today. When the 30 share one model it is 18 MB. A hero of 500,000 triangles takes about 34 MB.

| Corners posed for one view, nothing hidden | 1 body at 2 m | 50 at 8 m | 500 at 30 m |
|---|---:|---:|---:|
| Today | 28,000 | 1.4 million | 13.9 million |
| Once for each body, all versions | 76,000 | 3.8 million | 38 million |
| Corners that draw on demand | 37,000 | 0.8 million | 1.4 million |
| Posed on demand, about 2.5 times each | 93,000 | 1.9 million | 3.5 million |

On demand, the index pass poses a corner once and the vertex shader once or twice. 2.5 is an assumption. Each shadow page is one more view.

**Recommendation: on demand.** Memory follows the joints and no longer the vertices. Work follows the picture. Hidden and distant bodies cost next to nothing. It is also what Unreal ships. The weak spot is one body close to the camera, which is posed more often than today. At the speed that Alan Wake 2 reports that is about 0.01 ms, and it has its own limit below.

If a small device needs it, a buffer for the posed corners of the clusters that draw is a later step. It has to be capped: 16,384 clusters take 64 MB.

## How a frame uses it

### On both backends

- **Matrices** go into the buffer with the tree and the list of objects, 96 bytes a joint: this frame, then the last. The part that changes each frame lies at the start of that buffer already.
- **The walk** (`replaced` and `gone` in `clusters.slang`) reads the joints of a record or a cluster and tests the box and the rule above.
- **The index pass** poses each corner before it tests its triangles.
- **The vertex shader** poses the corner again, with the arithmetic of `skin.slang`, so both paths give one picture. The normal follows the matrix and not only its turn.
- **A drawn cluster stays at 48 bytes.** The joints of its corners lie right behind its triangles, and their list right behind those. The free last word takes the place of the matrices.

### Hidden objects

The two rounds stay. The first uses last frame's box, last frame's camera and last frame's depth. The second uses this frame's. A limb that comes out from behind a wall is found in the second round of the same frame. A body that was just made has no last pose. It skips the first test.

### Motion vectors

The vertex shader poses the corner a second time with last frame's matrices and takes last frame's place of the body. A cluster keeps its motion when its detail changes, because motion belongs to the corner that draws. The last place no longer sits in the vertex colour, so **colours stay whole**. Today packed motion overwrites them (`engine/render/skinning.hpp:379`).

### Shadows

- The walk serves every changed shadow page already, the sun's and those of each lamp. The bodies join the list of what moves in a page. What stands still keeps its depth (`engine/render/shadow-pages.hpp:178`).
- A page takes the box of a body from the pose of this frame. So a shadow never lags.
- Shadows may take twice the error of the picture, as for static models.
- **A body at rest still redraws its pages today.** Every skinned caster counts as changed in each frame (`shadow-pages.hpp:586` and `:614`). That has to follow the pose instead.

### What stays the same

A draw keeps its record with colours, light layers and the numbers of a host shader. Clusters read it by its number. Two-sided surfaces, vertex colours and every opaque material work on the static path today and need nothing new. A host shader that also moves vertices needs its reach added to the box. All copies of one material draw in one call.

### Bodies that come apart

- A segment is a draw. It has its own clusters, material and joints, and a hidden one costs nothing.
- A draw names a list of matrices. Today all draws of a body share one. A piece that comes off gets a list of its own, 14 kB for 150 joints. The clusters stay shared.
- The new list starts with the last pose of the body, or the piece would show a false motion for one frame.
- Where segments meet, the importer holds the corners in place in every version. They keep their joints too, so a whole body has no seam. The test checks that.

### Bodies that rest

**The renderer finds out by comparing.** `Skinning::writePalette` compares the bytes of a pose today and does nothing for an equal one (`engine/render/skinning.hpp:315`). A caller that hands over nothing for a resting body saves even that. A simulation that still trembles is not at rest. The caller has to stop it, because a tolerance would show as a jump.

| Work | At rest |
|---|---|
| Upload | None |
| Bounds of the body, on the processor | Kept |
| Motion | None after one more frame |
| Shadows | None, once the body counts as standing. The switch redraws its pages once, so it waits for 30 still frames |
| Bounds of clusters and posing, for the camera | Still there for what draws |

The last row is not nothing. A **settled copy** makes it so: a compute pass writes the posed corners and spheres once, and the body then is a static model. It costs up to 3.8 MB for a body of this size, so 40 different ones take 152 MB of a 256 MB budget. Build it only if 40 resting bodies cost more than their limit below. Without room for a copy, a body draws as before.

## WebGPU

Limits that every device promises, from the [specification](https://www.w3.org/TR/webgpu/):

| Limit | Promise | What this needs |
|---|---|---|
| Storage buffers for one compute shader | 8 | The walk uses all 8 (`engine/device/webgpu/clusters.hpp:45`). So matrices cannot have a buffer of their own. They share the one with the tree. The index pass goes from 6 to 7 |
| Storage buffers for a vertex shader | 8, and 0 in compatibility mode | 3 today, 4 with the matrices |
| Size of one binding | 128 MB | The largest list is 6.3 MB for 65,536 joints |
| Groups in one direction | 65,535 | Unchanged |

500 bodies of 150 joints are 75,000 joints. Today's limit is 65,536 for all bodies (`engine/render/skinning.hpp:69`). It has to grow for this path.

## Fallbacks

Everything the game asks for stays the same. Each case below draws a complete picture, and `Pipeline::virtualGeometry()` says how many bodies fell back and why the first one did.

| Case | What draws |
|---|---|
| A setting of the pipeline is in the way, or a browser in compatibility mode | All bodies on today's path |
| The file has no clusters, or the mesh is small | That model on today's path |
| Blended, wireframe or outlined surface, active blend shapes, cloth, hair | That draw on today's path, with the same matrices |
| No room for the simplest pages of a model, or for more matrices | Those bodies on their detail levels |
| A page cannot be read | The coarser clusters of that body |
| Matrices that are not finite | The last good pose of that body |

**Detail levels for skinned bodies** exist since stage 2. They use the vertices of the model, so today's path draws them with nothing new, as `DrawStyle::levels`. The cluster tree could give them too, but its corners are new vertices that every copy would have to pose.

Today's path reserves its memory when a body is added. A body with clusters must not do that, or nothing is saved. It reserves on its first fallback and keeps its last technique for that frame.

### One body on both paths

Clusters are chosen draw by draw. The trunk, limbs and clothes of a person take clusters. A face with blend shapes, hair and simulated cloth stay in the skinned tail. All use one pose, so they move together. Three things keep the seam at the neck closed: the importer holds the corners where draws meet, both paths use the same arithmetic, and both read the same rounded weights. So the importer writes the rounded weights for today's path as well.

## The scene

**The square.** Made by scripts from content that is free to publish. Both engines read the same files.

- **People** from the [MakeHuman](https://github.com/makehumancommunity/makehuman) body and clothes, CC0 1.0, as the driver of [Salt Flats](../../examples/worlds/flats.md) is made. One hero of about 210,000 triangles and six people of about 55,000, with 120 to 150 joints. No blend shapes in the first round.
- **Cables**, 8 mm thick, that hang from some of them and swing.
- **Poses** from a script, not from a clip library: walk, turn, reach, fall. Unreal gets the same matrices baked as a clip.
- **The place** is a corner of the town of the [dense scenes](dense-scenes.md#the-scene). One sun and four spot lamps with shadows. No textures.

| Part | What it shows |
|---|---|
| One | The hero alone, 2 m away |
| Near | The hero and 30 people within 10 m |
| Fifty | 50 people from 2 to 30 m |
| Five hundred | 500 people from 2 to 100 m |
| Apart | Bodies in six segments. Pieces leave with poses of their own |
| Rest | 40 bodies that lie still, some with a limb on top of another |

## Done means

One build, one set of settings, all six parts. The shipped reference is Unreal Engine 5.9 with Nanite skinned meshes and virtual shadow maps, on the same files and the same card, an RTX 4090 at 1920 × 1080. Unreal has not been measured on this scene. **A number marked "proposal" is not measured either.** The owner has not confirmed these yet. The owner confirms or changes them before stage 3 begins. After that they stay.

| Row | Direct3D 12 | WebGPU in Chromium |
|---|---|---|
| Picture: share of blocks of 8 × 8 pixels that differ by more than 2 of 255 from every triangle | No more than Unreal's own share, in each part | Within 3 of 255 of Direct3D 12 |
| Jumps: largest change of a block between two frames that every triangle does not make | No more than Unreal's | No more than on Direct3D 12 (proposal) |
| Cracks: pixels that show a bright plane behind a closed body | None, in every pose of the six parts | None |
| Shadows: frames in which a shadow has the pose of an earlier frame | None | None |
| Cables one and two pixels wide | No gap that every triangle does not have. Mean width within 15% (proposal) | The same |
| Time of a frame in Near, Fifty and Five hundred | No more than Unreal's, and less than today's path | Less than today's path |
| Time for One | No more than Unreal's, and at most 0.05 ms over today's path (proposal) | At most 0.1 ms over today's path (proposal) |
| Time for Rest beside 40 static models of the same shape | At most 0.05 ms more, and no upload (proposal) | At most 0.1 ms more (proposal) |
| Processor time in Five hundred | No more than today's path | No more than today's path |
| Graphics memory in Near | No more than Unreal's, and less than today's path | Less than today's path |
| Another body of the same model | At most 96 bytes a joint and 1 kB (proposal) | The same |
| One body that is made to fail, for each case above | The others keep their clusters. The state names the case | The same |
| Off: `virtualGeometry = 0`, and any scene without skinned clusters | The same bytes in every frame as before, and the same files from the importer | The same |

- **A small device.** Near at Medium on a MacBook Air M5 takes no more time than today's path (proposal).
- **Someone watches it.** An independent review of real footage at normal speed, beside Unreal, finds nothing a player would notice. The owner has the last word.
- **Each limit has a control that fails**: clusters bounded by one joint, last frame's matrices in a shadow, weights ignored.

## Order of work

Each stage leaves every player working. The feature was to stay off until stage 7. On 25 December 2026 the owner decided to turn it on after stage 3, with a rule that takes the faster path.

| Stage | Delivers | Ends when |
|---|---|---|
| 1 | Clusters that keep their joints, and their form in a file | **Done, on this branch.** [What was built](#what-was-built) |
| 2 | The rig importer writes them, with detail levels for skinned bodies. The C++ reader checks them. A stage draws the detail levels | **Done, on this branch, on the processor alone.** Old readers skip the new chunk. A damaged file is refused. A distant body draws a simpler level. [How](#the-importer-the-reader-and-the-detail-levels) |
| 3 | The camera draws posed clusters on both backends, without the hidden-object test | **Drawn on both backends. One limit is missed:** up to 40 single pixels of 518,400 stray more than 3 of 255. [Results](#bodies-in-the-camera) |
| 4 | Last frame's box and both rounds. Motion in the first frame of a body that comes into view. Motion of the others came with stage 3 | No trail behind a hand and nothing missing for a frame |
| 5 | Shadows of the sun and the lamps | The shadow rows hold |
| 6 | A list of matrices for each draw, pieces, fallback of one body, resting shadows, the state | Apart, Rest and each forced failure hold |
| 7 | The scene in both engines, all rows | The table above holds, or the misses are written down for the owner |
| 8 | Only if a limit needs it: settled copies, a buffer of posed corners, a sphere for each joint | Its own row |

Later work: blend shapes on clusters. Unreal has none, so this would go past the bar.

### Risks

| Risk | How we would see it | What then |
|---|---|---|
| Reading many matrices slows the walk. A near body reads about 3,000 to 5,600 for one view | Stage 3, time of the walk | A sphere and a box for each body first. Fewer joints for nodes |
| One close body gets slower | One, in stage 3 | Keep today's path for a body that fills the view |
| A cable that bends by more than 45 degrees at a joint strays by up to 2 pixels near the camera | Cables in Near, in stage 3 | A smaller error for that draw, with `DrawStyle::clusterError`. Else such cables keep today's path near the camera |
| Loose boxes hide little | Clusters drawn beside those truly seen, in stage 4 | A sphere for each joint |
| Weights in 11 bits show on a large hero | Not on the driver, up to 0.7 m. Still open for a hero of 500,000 triangles | Two words for a corner more |
| Hair and lashes hardly simplify. 75,000 triangles of the driver's hair stay whole up to 20 m | Five hundred | They stay on today's path with levels of their own |
| A detailed animated model takes two to three times as long to import | [Measured](#the-importer-the-reader-and-the-detail-levels) | Make the parts of a model at the same time |

## What was built

### Clusters that keep their joints

[cluster-skin.mjs](../../engine/assets/cluster-skin.mjs) holds everything about joints. [clusters.mjs](../../engine/assets/clusters.mjs) takes it as an optional last argument, and [cluster-pack.mjs](../../engine/assets/cluster-pack.mjs) stores the result.

- **Weights** are rounded once, to 11 bits that sum to exactly one. What the test measures is what the file holds. A corner takes 16 bits for each joint.
- **When a corner moves**, it takes the weights of the nearest point on the triangles before. They depend on its place alone, so corners at one place never part. Corners on a border keep theirs.
- **When simplifying**, a group shows itself at rest and in seven poses, in which every joint turns and shifts at random.
- **A cluster** has the list of its own joints and that of its error. **A record** of the tree has one list for all below it.
- **The file** is version 3 of the `CLUS` chunk. A reader from before this branch knows 1 and 2 and skips others.
- **A group has at most 20 clusters** instead of 24, so that eight joints a corner always fit a page.

| Model | Triangles | Clusters without joints | With joints | Joints of a cluster: middle, 99%, most |
|---|---:|---:|---:|---|
| [Whale](../../examples/worlds/README.md) | 150,860 | 7.7 MB | 8.7 MB | 2, 5, 13 |
| [Driver](../../examples/worlds/flats.md) | 210,279 | 12.6 MB | 14.3 MB | 1, 4, 9 |

This counts every part of the models. A file holds less, because small parts and surfaces that are seen through get no clusters. Without joints, old and new code gave the same bytes for all 14 parts.

```sh
node --test tools/skinned-clusters.test.mjs tools/clusters.test.mjs
```

The [test](../../tools/skinned-clusters.test.mjs) has a body with a head and four limbs on 21 joints with eight weights a corner, and twelve cables of 8 mm on 132 joints with two. It bends them, pulls them apart with random matrices and checks that

- a mesh without joints gives the bytes it gave before, against sums taken from the code before this change
- weights sum to one, corners at one place agree, and a coarser group knows every joint of a finer one
- every posed corner lies in the box of its cluster and of its record, and that one joint would not be enough
- picked clusters have no gap, bent or with random matrices, 99 of 100 points stray less than allowed, and ignoring weights is worse
- cables near the camera that bend by up to 40 degrees at every joint stay within a pixel in 24 of 24 poses, and that a simplifier without the seven poses misses
- cables one and two pixels wide stay in one piece from end to end, between 0.85 and 1.1 of their thickness
- loose lashes cover as much from far away, held corners keep their joints and the stored form gives everything back

### The importer, the reader and the detail levels

There is no option to turn it on. `--no-virtual-geometry` leaves the clusters out, as for static models. `--no-detail-levels`, or `detail: false` in a script, writes the triangles alone. [skinned.mjs](../../engine/assets/skinned.mjs) gives each part of a model

- **clusters**, from 10,000 triangles on, or 1,000 for loose leaves and strips, as for static models. A part with blend shapes gets none.
- **up to six simpler versions** over the vertices that are there. Every vertex that a blend shape moves stays, and so does every corner where two parts meet. A surface that is seen through keeps its triangles.
- **rounded weights**, the same for the clusters, the versions and today's path. A model too small for either keeps its exact weights
- **a new order of its vertices**: those of the simplest version first, then what each finer one adds. The triangles keep their order. A version then reads one short run at the start of its part. Parts with blend shapes keep the old order.

**The error of a version is measured in bent poses.** The simplifier sees every vertex at rest and in seven poses of the whole skeleton, where straying counts eight times as much. Then the importer measures 2,000 points in those poses and stores what 99 of 100 stay within. Other poses, with 40 degrees a joint, stray by 0.3 to 1.1 times that on the whale and at most 0.5 times on the driver. Versions that were made and judged at rest strayed by up to 9 times their error. A version that strays by more than 5% of the size of the part is left out.

**The stage** judges a version by the posed box of the body and by the largest stretch of its joints. Every copy has its own indices, so it pays for its own versions. Without room for them in `Budget::indexBytes` the copy spawns without. [Posing](#only-the-vertices-that-a-frame-reads) covers what draws.

**The reader** hands both to `animation::ReadOptions::detail`. It refuses a joint that the body does not have, weights that do not add up, a record that does not know a joint of what lies below it, and everything that it refused before. The message names the model.

| Model | Triangles alone | With detail | Simpler versions | Clusters | Import |
|---|---:|---:|---:|---:|---|
| [Driver](../../examples/worlds/flats.md), 210,279 triangles, 176 joints, CC0 | 78.8 MB | 93.3 MB | 2.2 MB | 12.4 MB | 2.6 s, then 11.7 s. Later 3 s, then 6 to 9 s |
| [Whale](../../examples/worlds/README.md), 150,860 triangles, 19 joints | 32.7 MB | 42.9 MB | 1.8 MB | 8.4 MB | 1.5 s, then 7.9 s |

The first times are the shortest of three on a computer that did other work too. Under load the driver once took 69 s. Most of it went into looking for the nearest point on the mesh before, 5.5 of 9.7 s. That search now walks a tree of boxes. The detail of the driver takes 4.1 s, with the same file to the last byte. The parts of a model could be made at the same time. That is not done.

```sh
node --test engine/animation/body-tests.mjs # Runs the C++ part when RAYSYNAPSE_BODY_TESTS names engine-body-tests. CTest does.
```

The [importer test](../../engine/animation/body-tests.mjs) and the [reader test](../../engine/stage/body-tests.cpp) check that

- a file without its detail is the same to the last byte as from the importer before this branch, for two test models and for both models above
- an older reader opens a file with detail. The reader of `ea0f3220` was built once for this. It skipped the clusters and gave the same triangles and vertices for the driver, the whale and both test models. A test keeps a part of this: a `CLUS` chunk of an unknown version is skipped and counted
- a file that is cut off at any of 400 lengths is refused by name, and so are 20 kinds of damage. 600 files with one random wrong byte either load or are refused by name
- a stage draws a simpler version for a distant copy and all triangles for `detail(0)`, on the paths for processor and graphics card. This looks at the list of draws, not at a picture
- mirrored copies, joints that scale, a full index budget and draws that move to another place keep the right versions

### Bodies in the camera

The corners are posed on demand, as [planned](#where-vertices-are-posed). `DrawStyle::joints` names the matrices of a draw, and a stage sets it. `Lists::pose` in [clusters.hpp](../../engine/device/clusters.hpp) puts them behind the objects of the frame, once for all draws of a body, with those of the last frame that this view drew. [cluster-pose.slang](../../engine/device/shaders/cluster-pose.slang) poses a corner for the index pass and for the vertex program.

```sh
cmake --build out/kit-check --target kit-check-bodies
out/kit-check/bodies-player/kit-check-bodies.exe out/bodies-win --debug
node examples/kit-check/bodies.mjs out/bodies-win
node examples/kit-check/bodies.mjs --web out/kit-check-web/bodies-player out/bodies-web
```

The [player](../../examples/kit-check/bodies.cpp) draws a trunk of 8 joints with cut-out leaves, 81,000 triangles, and a star of 16 joints with up to eight weights a corner, 82,000. Every picture is compared with the same frame from every triangle. Measured on an RTX 4090 at 960 × 540 on 25 December 2026, on Windows with the debug layer and in Chromium. The limits were written down before the first run.

| Limit | Direct3D 12 | Chromium |
|---|---|---|
| At .001 pixels of error no pixel differs by more than 3 of 255, at rest, in motion, posed by the processor or the graphics card | **Missed.** 0 to 34 of 518,400 pixels | **Missed.** 0 to 40 |
| The same for the mean of blocks of 8 × 8 pixels. Added after the miss, to catch a regression | Largest 1.4 | Largest 1.4 |
| At one pixel of error at most 1% of the blocks differ by more than 2, none by more than 16, near, far and for 12 bodies | 0%, up to 1.5 | 0%, up to 1.5 |
| No more blocks differ than with the simpler versions, along the edge of a low sun and on a walk from 1.2 to 8 m | Holds. Largest share 2.95%, with the simpler versions 2.96% | Holds. 2.85% and 2.86% |
| With room for 1 MiB nothing is left out | Covers 100% | Covers 100% |
| Control: with the joints of the frame before, the first limit fails | 81,200 pixels | 81,265 pixels |

- **The missed limit.** The pixels are single ones on edges of leaves and holes, up to 88 of 255 without temporal antialiasing and up to 24 with it. The clusters keep positions on a grid of about a micrometre, so an edge that passes that close to the middle of a pixel falls on its other side. Today's path has the same effect: a body that the processor posed and the same one from the graphics card differ in 4 pixels, up to 20 of 255. A finer grid would not end it.
- **The two backends** differ from each other as much as they do with every triangle.
- **The body and its shadow.** The body comes from clusters and its shadow from the simpler versions. Close up, in a low sun and where both change their detail no stripes appeared. What differs from every triangle is the border of the shadow on the body, by up to 16 of 255, and it differs as much today, because the shadow is the same one.
- **The driver**, from `--rig`, with cut-out hair and lashes. Whole and from 3 m it looks the same from clusters, from the simpler versions and from every triangle. With the face 0.7 m away and no antialiasing the clusters stray more than the simpler versions: 16 blocks of 8,040 against 11, 0.20% against 0.14%. All five are at the eyes, where one pixel of error thins the lashes. At .001 pixels none differs. With temporal antialiasing both have 8. The body of this test has no such lashes, so the check does not catch it. [What was decided](#eyelashes).
- **Rounded weights.** The same character with every triangle, imported with and without detail, differs by at most 2 of 255, and by 8 in one pixel of the close face.
- **Scenes without such a body.** The cluster check of static models was drawn on Direct3D 12 7 times before this change and 10 times after it, in Chromium 5 and 4 times. Pictures that never change before it, 28 of 48 on Direct3D 12 and 25 of 48 in Chromium, are the same bytes after it. The others change from run to run before it as well. One run in ten after it, the first, ended the shot `disk` with four pieces still on their way from the disk, so it failed. The shot had a fixed 120 frames. [The cause](#pieces-that-came-late) is known now. All 20 pictures of `--vectors`, with a skinned model, are the same bytes on both backends.
- **What falls back** draws its triangles, and `virtualGeometry().reason` says how many and why: shape keys, a see-through or outlined draw, a wireframe, a shader that moves vertices, no matrices, too many joints for the lists, no room for the simplest pieces. A device with too few bindings names that in `reason`.

Not done in this stage: the cables of the plan in a picture, a graphics card with few bindings, and a person who watches it.

### Eyelashes

The lashes of the driver are 14,280 opaque triangles. Only her hair is cut out by a picture, and that draws whole in any case. So half the error for cut-out materials, or today's path for them, changes nothing at the eyes. Face 0.7 m away, one pixel of error, still and in a turn of 20 degrees a second over 95 frames, on Direct3D 12 with temporal antialiasing:

| Blocks around the eyes that differ by more than 2 of 255 from every triangle, mean and worst frame | Clusters | Simpler versions |
|---|---|---|
| 960 × 540, still | 0 | 0 |
| 960 × 540, turning | 0.61, 3 | 0.02, 2 |
| 1920 × 1080, turning | 0.40, 8 | 0.28, 8 |

**The limit is missed and stays missed.** Without antialiasing 0.20% of the blocks differ and with the simpler versions 0.14%. A slack of 0.05 was allowed. Single pixels of a lash differ by up to 111 of 255 there. With antialiasing at most 3 pixels in a frame differ by more than 24. Two readers of the crops at one and three times the size, both of them programs, found nothing that a player would see. **A person should watch that turn once.** It was not drawn in the browser.

### The first times

Before posing changed and before the renderer chose. RTX 4090, 1920 × 1080, whole frame on the graphics card, median in ms. Every row was measured twice in turns.

**The driver alone**, 210,000 triangles, 1 at 2 m or 12 and 24 at 3 m, and all at 20 m.

| Bodies | Direct3D 12, every triangle | Simpler versions | Clusters | Browser, every triangle | Simpler versions | Clusters |
|---|---|---|---|---|---|---|
| 1 near | 0.53 | 0.53 | 0.65 | 0.75 | 0.80 | 1.06 |
| 12 near | 1.73 | 1.58 | 1.60 | 2.13 | 2.01 | 2.27 |
| 24 near | 2.96 | 2.65 | 2.57 | 5.5 | 3.1 | 3.2 |
| 1 far | 0.40 | 0.39 | 0.51 | 0.61 | 0.60 | 0.93 |
| 12 far | 1.49 | 1.29 | 1.36 | 1.99 | 1.79 | 2.02 |
| 24 far | 2.63 | 2.23 | 2.28 | 4.4 | 2.8 | 3.0 |

**Clusters were no faster than simpler versions.** They won one row of twelve, by 3%, and lost up to 0.33 ms with one body.

**Where it went.** The passes that find, sort and write clusters take 0.07 ms on Direct3D 12 and 0.12 ms in the browser for one body, and the first depth with its pyramid 0.05 and 0.04 ms. The browser loses another 0.15 to 0.2 ms between its passes. **That part may be the wait that [the old clock](#browser-times) counted.** With 24 bodies near the camera posing took 1.41 of 2.98 ms on Direct3D 12 and about 0.9 ms in the browser, the same for all three ways.

**In a town** of still models from clusters most of those passes run anyway.

| Drivers in the town | Direct3D 12, every triangle | Simpler versions | Clusters | Browser, every triangle | Simpler versions | Clusters |
|---|---|---|---|---|---|---|
| None | 0.89 | 0.89 | 0.89 | 1.70 | 1.72 | 1.74 |
| 1 near | 1.08 | 1.07 | 1.09 | 1.93 | 1.84 | 1.89 |
| 12 near | 2.27 | 2.10 | 2.03 | 3.23 | 3.06 | 3.14 |
| 24 near | 3.61 | 3.21 | 2.98 | 4.48 | 4.07 | 3.88 |
| 24 far | 3.67 | 3.10 | 2.97 | 5.12, 4.88 | 4.68, 4.09 | 4.58, 3.81 |

The halves of 12 near, 24 near and 24 far in the browser, and of 24 near and 24 far on Direct3D 12, were more than 5% apart. [The later table](#clusters-or-simpler-versions) repeats them.

**With finer bodies** clusters gain. The star of `kit-check-bodies` without a world:

| Triangles of one body | Direct3D 12, 12 near: every triangle | Simpler versions | Clusters | Browser, 12 near: every triangle | Simpler versions | Clusters |
|---|---|---|---|---|---|---|
| 20,000 | 0.57 | 0.56 | 0.65 | 0.75 | 0.75 | 1.03 |
| 82,000 | 0.87 | 0.78 | 0.85 | 1.34 | 1.24 | 1.62 |
| 328,000 | 2.10 | 1.60 | 1.52 | 2.84 | 2.27 | 2.56 |
| 1,311,000 | 6.98 | 4.28 | 4.19 | The page ran out of memory | | |

### Only the vertices that a frame reads

The passes above showed that posing was the largest part of a frame with many bodies: every vertex, even when the picture came from clusters and the shadow from a version with a tenth of them. `Pipeline::preparePose` in [transport.cpp](../../engine/device/transport.cpp) now lists what a frame reads, and the kernel poses that.

| Reader | What it asks for |
|---|---|
| Draws of the view that do not come from clusters, see-through draws, mirrors, outlines | The version that they draw |
| Shadow map, changed shadow pages | The versions of the casters |
| Rays, live light that traces them, `Scene::thin`, `Finish::layers`, render targets, an actor whose shape changed | Every vertex of every body |
| [Ray-traced shadows](../ray-traced-shadows.md) | Every vertex of each body that casts, in view or not |
| Contact shadows, light points, fog, body shade, the blur of skin | Nothing. They read depth or joints |
| Picking and bounce light on the processor | Nothing. They have their own pose |

A version asks for one run, from its lowest to its highest vertex. That is why the importer puts the vertices of the simplest version first. An older file draws the same and saves less. A vertex that the last frame left out gets its motion from the last joints.

- **The pictures did not change.** With every triangle and with simpler versions they are the same bytes as before, on both backends, at rest, in motion and over 96 frames of a turn. With clusters they differ by a few single values, as two runs of the old program do.
- **Nobody reads the rest.** A copy of the engine moved every vertex that was left out to one point. 17 cases on Direct3D 12 and in Chromium stayed the same but for that noise: outlines, a mirror, three kinds of bounce light, a lamp, ambient occlusion, contact shadows, reflections, four samples, a render target, a camera that looks away and back, detail that changes, bodies that appear, hide and turn see-through. One value differs by 1 of 255, where a vertex comes back into use. The control leaves out the shadow pages and fails: 28,000 values and more, up to 82 of 255.
- **One browser run of eight stopped after 20 of 34 pictures.** Its message was lost. Three repeats went through, and Windows logged no driver error. An import and another player ran beside it, with little memory free. The cause is open.

### Pieces that came late

In a check of static models the shot `disk` once ended with four pieces still on their way. Two causes were found.

- The check took its picture after a fixed 120 frames, however slow the disk was. It now waits until nothing is missing. With reads slowed by 4 ms it passes.
- `virtualGeometry().waiting` said 0 too early in three cases: before the first answer of a view, in a browser frame without an answer, and when a second view had all it needed.

### Contact shadows on a body from clusters

[Contact shadows](../contact-shadows.md) march over the depth of the picture, and that depth comes from the clusters while the shadow maps come from the simpler versions. So a thin gap between the two could turn into a false shadow. The driver was drawn with contact shadows in a low sun and beside a lamp, whole from 2.4 m and the face from 0.8 m. The table counts the pixels that contact shadows darken.

| | Direct3D 12: clusters | Simpler versions | Every triangle | Browser: clusters | Simpler versions | Every triangle |
|---|---|---|---|---|---|---|
| Sun | 885 | 885 | 872 | 893 | 888 | 878 |
| Sun, close | 3362 | 3362 | 3336 | 3424 | 3423 | 3398 |
| Lamp | 87 | 86 | 90 | 87 | 86 | 90 |
| Lamp, close | 905 | 904 | 905 | 906 | 904 | 906 |

No false shadow appeared. The largest difference of a block of 8 × 8 pixels to every triangle is 6.1 of 255, as with the simpler versions.

### The frames in which a body changes its path

`begin-0` to `begin-3` of [bodies.mjs](../../examples/kit-check/bodies.mjs) are the four frames after the rule changes to clusters. They are compared with the same frames of a body that stays with the simpler versions, on Direct3D 12 at 960 × 540. In the first three the picture is the same byte for byte. Two bring the pieces and the memory, and in the third the simpler versions draw once more. In the fourth 24 of 1.5 million values differ by more than 3 of 255, by up to 24. After the change back it is 33, by up to 11. After a cut the wait is one frame shorter, and 10 values differ, by up to 8. An earlier version without the frame before the first clusters had 60 values in the third frame and not 33, because those clusters did not know how the body moved.

### A crowd that comes into view

The camera turns to thirty drivers, 4 m away, from one frame to the next. RTX 4090, Direct3D 12, 1920 × 1080, the worst frame in ms, median of six runs in turns:

| | On the processor | On the graphics card | Clusters draw from frame |
|---|---|---|---|
| Simpler versions | 4.3 | 3.7 | |
| Clusters, before the change | 8.3 | 2.5 | 8 |
| Clusters, as the triangles of a version are looked through over several frames | 7.6 | 3.1 | 10 |
| Clusters, now | 5.7 | 3.5 | 10 |

To pose only what a frame reads, the renderer looks through the triangles of each version once. Now it looks through a million triangle corners a frame at most, and a body beyond that is posed whole until its turn comes. That takes work from the processor and gives some to the card, which stays below what the simpler versions take. Clusters also wait until their pieces are on the card and the last pose is known, so they come two frames later.

**Where the 7.6 ms went.** The first frame that wanted clusters made seven buffers, 3.7 to 4.0 ms together. The list of triangles alone, 71 MiB, took 1.9, the pool of 12 MiB 0.5, and the others 0.2 to 0.45 each. The buffer that uploads the first 8 MB took 0.9 more. Poses and lists took little. Now the frames that wait for the pieces share this: the first makes the tree and the pool, the second the list of triangles and the third the rest. Clusters come in the same frame as before.

The six runs after that, with simpler versions between them: 5.5, 5.5, 5.6, 5.8, 6.4 and 12.1 ms. The 12.1 came at frame 221, long after the crowd. Simpler versions took 3.6, 3.8, 3.9, 4.5, 7.7 and 8.6, so 4.2 in the median. **What is left** is mostly the list of triangles, 2.1 ms in a frame of its own. That is 1.5 ms more than with simpler versions in the worst frame. A slower processor takes several times as long, and none has been measured.

- **After a cut nothing is spread,** so no view waits longer there than before. The same goes for a scene in which still models come from clusters.
- **Where one of these buffers finds no memory,** the tree and the pool stay for the next try, the list of triangles goes, and simpler versions draw.

### The change, filmed

A walk along a street of the town with 24 moving drivers, 10 s at 60 frames a second, 1920 × 1080, Direct3D 12, RTX 4090. The camera passes two drivers, then a crowd of 21, then one driver, about 3 m away. Clusters begin when the crowd comes into view and end 60 frames after it has left. The same walk was drawn by the rule, from simpler versions and from every triangle.

What counts as visible was written down before the first picture. Take the difference to every triangle, in means of 8 × 8 pixels, and look how much it changes from one frame to the next. In one of the three frames at the change it must be over 4 of 255 and over one and a half times the most of the ten frames before. Or more than 0.05% of the blocks must change by over 2, and more than twice as many as in any of those ten frames.

| Change | Ten frames before, up to | At the change | Simpler versions alone, same frames |
|---|---|---|---|
| Frame 52, to clusters | 6.14 | 5.14, 7.20, 4.58 | 5.14, 7.20, 4.58 |
| Frame 503, back | 1.39 | 1.12, 1.19, 1.56 | 2.62, 2.47, 2.77 |

**A review without names.** A reviewer got the three films as A, B and C and did not know which was which. Nothing pops, jumps, is missing or doubled in any of them, and no shadow jumps. The film by the rule and the one from simpler versions could not be told apart. Every triangle won "by a hair", because of small dark dashes on the trousers in the other two: 3 to 8 pixels long, 8 to 14 of 255 darker than the cloth and fixed to it. They are at the lower leg in frames 170 to 296 and at the thigh in 276 and 336. Both films have them, so clusters are not the cause. [The shadow is](#dark-dashes-on-cloth). The reviewer looked at single frames and strips and not at a film at real speed, and the bodies hardly move. So neither of these is judged.

**Neither change is visible by the measure either.** The 5 to 7 codes at frame 52 lie at the left edge and are there without clusters too. The film does not show a change with bodies far away, because it does not happen with this crowd: at 56 m the simpler versions of 24 drivers still have 798,000 triangles.

### Dark dashes on cloth

26 December 2026 · RTX 4090, Direct3D 12 · 1920 × 1080 · The film and the group in the town

**Cause.** The shadow in the sun's pages comes from a simpler version of the body. A page takes the simplest version that is at most one texel wrong. The receiver steps half a texel towards the sun before it looks the shadow up. So where a version bulges by more than half a texel, the body shades its own cloth. The picture of the camera plays no part: with every triangle in the picture the dashes stay, and with every triangle in the shadow they go.

Pixels more than 6 of 255 darker than with every triangle, in a square of 40 pixels around the place:

| Shadow from | Frame 212 | 258 | 276 | 336 | Triangles of the bodies in the pages |
|---|---|---|---|---|---|
| Versions up to 1 texel wrong, as today | 15 | 12 | 16 | 38 | 2.46 M |
| Up to half a texel | 0 | 0 | 0 | 0 | 3.94 M |
| Up to a quarter | 0 | 0 | 0 | 0 | 5.39 M |
| Every triangle | 0 | 0 | 0 | 0 | |

**Half a texel is not the default, because it costs too much.** The limit was 1% of the frame. Medians in ms, two to four runs in turns, today against half:

| Row | Shadows, today | Half | Whole frame, today | Half |
|---|---|---|---|---|
| 24 bodies near, from clusters | 0.22 | 0.34 | 2.12 | 2.64 |
| 24 bodies near, from versions | 0.21 | 0.33 | 2.96 to 3.28 | 3.08 to 3.09 |
| The town, versions: street | 0.46 | 0.64 | 1.36 | 1.53 |
| Roofs | 0.44 | 0.60 | 2.05 | 2.22 |
| Close | 0.24 | 0.31 | 1.05 | 1.21 |
| The town, clusters, 2 texels against 1: street | 0.38 | 0.54 | 1.30 | 1.45 |
| Roofs | 0.36 | 0.51 | 1.66 | 1.82 |
| Close | 0.24 | 0.32 | 1.08 | 1.23 |

With bodies from clusters most of the added time lies outside the shadow pass. Only the shadow still needs posed vertices there, and a finer version has more of them. That is the likely reason. It was not measured alone.

A larger step of the receiver was not tried. It lifts shadows off their contact, which people see more easily. The entry is [parked](../roadmap.md#parked-issues) until bodies cast from clusters.

### Traced shadows of a crowd

[Rays](../ray-traced-shadows.md) meet the whole mesh of a body, whatever draws it. So `Pipeline::preparePose` asks for every vertex of each body that casts, as soon as rays draw in a view. [Thirty drivers](../progress.md#draw-animated-models-from-clusters) then take 5.2 ms more with clusters and 4.6 more with simpler versions than with the shadow maps. About 4 ms of that lie where the scene draws, with the trees and the rays. The rest is the pose of every vertex. A frame with `Effects::rayShadows.enabled` off looks at no body and refits no tree. `Quality::movingShadows` spares only the maps and changes nothing here.

**The shadow follows in the same frame.** In `rays-leap` and `rays-shadow` of [bodies.mjs](../../examples/kit-check/bodies.mjs) a body takes another pose in the last frame alone. Where only its shadow is in view the picture is that of every triangle, byte for byte. Without the line in `preparePose` the shadow keeps the old pose there: 2.06% of the blocks differ, by up to 24 of 255, with clusters and with simpler versions. With the body in view it is 6.39%, by up to 55.

### Short graphics memory

A build that refuses named buffers played the shots `near`, `stream` and one with 400 still models beside the body, with the debug layer. A buffer was refused from the start, for a while, or once the scene had grown.

- **The picture is there in every case.** With a buffer refused for good it is the picture of the simpler versions, byte for byte. If the memory comes back, clusters draw again after the pause.
- **The state says why.** `reason` is "The graphics card has too little free memory for clusters", and `occlusionCulling().reason` says the same for culling.
- **More objects than the first list takes**, without memory for a longer one, now draw from their simpler versions. The first version of this work threw there, as it did when only shadow pages drew clusters. No log of that throw was kept. What is shown is that this path is gone.
- **Without upload memory a frame fails.** That is main memory and not the card's. `draw` throws before the frame opens its list, the last picture stays, and the next frame draws the simpler versions.
- **Pieces that stream** stay coarse while the pool cannot grow.

The memory of the first clusters now comes over three frames, so one of them can be refused after the others were made. That ran again with the debug layer, without a message. What had to come out was written down before.

| No memory for | First frame | Second | Third and fourth |
|---|---|---|---|
| Nothing refused | On their way | On their way | The last pose, then clusters |
| The pool | Too little memory | Too little memory | Too little memory |
| The list of triangles | On their way | Too little memory | Too little memory |
| The queues | On their way | On their way | Too little memory |

Each refused frame is the picture of the simpler versions, byte for byte. Thirty drivers whose list may not pass 20 MB get a shorter one, and clusters in the same frame as before. Where memory comes back they draw after the pause, which the test build cut from 300 frames to 30. **Without the code that handles a refusal the run fails.** The body then waits for its clusters forever, or the player crashes.

### A picture beside another

`kit-check --views` found that a render target changed the picture of the window, by up to 204 of 255 in some hundred pixels at the edge of a character. A stage remembers which version of a model it drew last, so that it does not switch back and forth, and all pictures shared that memory. A character that a target showed from far away kept its coarse version in the window. Static models had the same fault before this work. Now every target has a memory of its own.

### A hang while timing

The first browser run with 24 bodies near the camera hung once and the page lost its device. Three repeats and every later run went through. Another program on the card was stopped by force at about that time, twice, which is the **likely** cause. It is not proven. A joint count that the shader reads from memory now has an upper limit, so a wrong word there cannot make an endless loop.

**A second one is open.** `kit-check --clusters` stood still in Chromium on 26 December 2026, after `air-full` and before `cuts`, for more than three minutes until it was stopped. Seen once beside `--views`, two passes alone. The cause is not known.

### Clusters or simpler versions

The owner decided on 25 December 2026 that animated models get clusters by default, like static ones. [The first times](#the-first-times) show that they do not pay for a few bodies. So the renderer chooses, once a frame for each view, and there is no setting.

**The rule.** Bodies come from clusters

- where a still model in view comes from clusters too. The passes that pick them then run anyway
- where a body streams its pieces. They come when a view asks for them, so a later change would show coarse ones first
- from N triangles of bodies in view, counted as their simpler versions would draw them.

Else the simpler versions draw, and `reason` says so. Clusters end after 60 frames below seven tenths of N, or at once with a cut. In the first frame with clusters the simpler versions draw once more and the matrices of that frame are kept, or the motion of the next one would be wrong.

**How N is found.** Written down before the times were taken, so that it does not follow the tables that judge it.

1. Take groups of 1 to 24 stars, the test body of `kit-check-bodies`, with 82,000 and 328,000 triangles each, 3 m from the camera, without a world. The driver, whose tables judge the rule, takes no part.
2. For each group measure what clusters take more than simpler versions, and the triangles of the simpler versions.
3. Draw the straight line of least squares through these points. It crosses zero at the number of triangles from which clusters pay.
4. N is that number and a quarter more, rounded up to the next 50,000, on each backend for itself. If the line does not cross zero within the groups, N is out of reach, and bodies come from clusters only for the first two reasons.

**N, fixed before the tables were measured.** RTX 4090 at 1920 × 1080, whole frame on the graphics card, median in ms, mean of two halves. Only this card was measured.

| Stars | Triangles in view | Direct3D 12, simpler versions | Clusters | Browser, simpler versions | Clusters |
|---|---|---|---|---|---|
| 1 of 82,000 | 81,920 | 0.44 | 0.53 | 0.65 | 1.02 |
| 2 | 163,840 | 0.49 | 0.55 | 0.71 | 1.04 |
| 4 | 327,680 | 0.57 | 0.60 | 0.78 | 1.07 |
| 8 | 655,360 | 0.70 | 0.66 | 0.90 | 1.16 |
| 16 | 1,310,720 | 0.96 | 0.72 | 1.17 | 1.24 |
| 24 | 1,966,080 | 1.14 | 0.78 | 1.66 | 1.34 |
| 1 of 328,000 | 327,680 | 0.54 | 0.53 | 0.78 | 1.03 |
| 2 | 655,360 | 0.70 | 0.56 | 0.93 | 1.07 |
| 4 | 1,310,720 | 1.04 | 0.61 | 1.46 | 1.07 |
| 8 | 2,293,758 | 1.28 | 0.67 | 1.99 | 1.16 |
| 16 | 3,112,944 | 1.55 | 0.74 | 2.41 | 1.25 |

| | Clusters cost | and save for each million triangles | Zero at | N |
|---|---|---|---|---|
| Direct3D 12 | 0.100 ms | 0.292 ms | 343,000 | **450,000** |
| Browser | 0.471 ms | 0.504 ms | 935,000 | **1,200,000** |

- The browser rows with 1 and 2 stars of 328,000 are from a second run, because the halves of the first were more than 5% apart. That the second would replace them was settled before it ran. The first run gave 1,150,000. The halves of the row with 1 star are 6% apart in the second run too.
- **The points do not lie on one line.** In the browser 16 stars of 82,000 are 0.08 ms slower from clusters and 4 of 328,000 are 0.39 ms faster, with the same triangles in view. So near N the rule picks the slower path for some groups.

**Limits**, proposals of 25 December 2026, written down before the times as well. The owner has the last word.

| Limit | |
|---|---|
| No row of the driver alone or of the town is more than 3% slower with the rule than with simpler versions | Direct3D 12: met. No row is slower. Browser: **missed** in three of eleven rows, by up to 4.9%, with [the old clock](#browser-times) |
| 24 drivers near the camera in the town are at least 25% faster than with every triangle, on both backends | Direct3D 12: met, 41%. Browser: **missed**, 17%, with the old clock |

### The rule against the simpler versions

RTX 4090, 1920 × 1080, whole frame on the graphics card, median in ms of both halves. "Rule" is what the renderer chooses with N as above. The last column says what it chose and how the mean differs from the simpler versions.

| Direct3D 12 | Every triangle | Simpler versions | Clusters | Rule | |
|---|---|---|---|---|---|
| 1 near | .54 / .54 | .53 / .53 | .61 / .61 | .53 / .53 | Simpler, 0% |
| 12 near | 1.84 / 1.84 | 1.50 / 1.50 | 1.15 / 1.15 | 1.15 / 1.15 | Clusters, −23% |
| 24 near | 3.13 / 3.14 | 2.41 / 2.41 | 1.71 / 1.70 | 1.71 / 1.71 | Clusters, −29% |
| 1 far | .41 / .41 | .37 / .37 | .47 / .47 | .37 / .37 | Simpler, 0% |
| 12 far | 1.59 / 1.58 | 1.08 / 1.08 | .89 / .89 | .89 / .90 | Clusters, −17% |
| 24 far | 2.78 / 2.78 | 1.78 / 1.79 | 1.38 / 1.38 | 1.38 / 1.38 | Clusters, −23% |
| Town, none | .89 / .89 | .89 / .89 | | .89 / .89 | 0% |
| Town, 1 near | 1.08 / 1.08 | 1.08 / 1.08 | | 1.05 / 1.06 | Clusters, −2% |
| Town, 12 near | 2.27 / 2.27 | 2.00 / 2.00 | | 1.59 / 1.59 | Clusters, −21% |
| Town, 24 near | 3.60 / 3.61 | 2.95 / 3.30 | | 2.11 / 2.15 | Clusters, −32%, not firm |
| Town, 24 far | 3.65 / 3.65 | 2.68 / 2.68 | | 2.07 / 2.07 | Clusters, −23% |

| Browser | Every triangle | Simpler versions | Clusters | Rule | |
|---|---|---|---|---|---|
| 1 near | .80 / .82 | .80 / .82 | 1.17 / 1.18 | .84 / .84 | Simpler, **+3.7%** |
| 12 near | 2.38 / 2.32 | 2.31 / 2.16 | 2.34 / 2.20 | 2.21 / 2.21 | Clusters, −1%, not firm |
| 24 near | 5.56 / 5.66 | 3.40 / 3.47 | 3.07 / 3.07 | 3.06 / 3.06 | Clusters, −11% |
| 1 far | .60 / .61 | .59 / .58 | .89 / .93 | .60 / .60 | Simpler, +2.6% |
| 12 far | 2.12 / 2.19 | 1.88 / 1.86 | 1.95 / 1.97 | 1.93 / 1.97 | Clusters, **+4.3%** |
| 24 far | 4.46 / 4.49 | 2.99 / 3.01 | 2.88 / 2.86 | 2.88 / 2.84 | Clusters, −5% |
| Town, none | 1.69 / 1.66 | 1.69 / 1.68 | | 1.69 / 1.64 | −1% |
| Town, 1 near | 1.96 / 1.93 | 1.95 / 1.95 | | 2.01 / 2.08 | Clusters, **+4.9%** |
| Town, 12 near | 3.55 / 3.47 | 3.20 / 3.10 | | 3.32 / 2.86 | Clusters, −2%, not firm |
| Town, 24 near | 4.67 / 4.61 | 4.42 / 5.00 | | 3.85 / 3.83 | Clusters, −18%, not firm |
| Town, 24 far | 4.62 / 4.61 | 4.33 | | 3.95 | Clusters, one half only |

- **The browser table came from [the old clock](#browser-times).**
- "Not firm" stands where two halves are more than 5% apart.
- **Two rows were measured again** on 26 December 2026, on Direct3D 12 with the final posing. Town, 24 near: 3.61 / 3.61 with every triangle, 2.95 / 2.96 with simpler versions and 2.11 / 2.11 with the rule, so −29%, and 42% less than with every triangle. Town, 12 near: 2.27 / 2.28, 2.00 / 2.00 and 1.59 / 1.59.
- **In the browser rows 9 to 20 GB of the card were in use**, and 1.6 GB before them. That was the page itself, see [below](#a-page-that-kept-its-memory). So the browser rows are not beyond doubt.
- In the last browser row the page ran out of main memory (`std::bad_alloc`) after one half.
- A wallpaper that moves ran on the card all the time, at 3 to 4% before most runs and 20% before the browser town. There were no driver errors.

**What follows.** Bodies come from clusters by default on Direct3D 12 and not in the browser. There they wait for the cause of that crash, and for a repeat without a row more than 3% slower. Neither N nor a limit moves for it. This was settled within the work on 25 December 2026. The owner has not confirmed the limits or a split between the backends.

### A page that kept its memory

The browser rows above ran while the page held far more memory than it used. This has nothing to do with animated models. It showed here because each way to draw opens a new pipeline.

- **On the graphics card.** Every scene of 24 drivers left about 1.39 GB behind when it closed, in 35 buffers and some images. The browser collected them only at about the ninth, at 11 GB. A player from before this work does the same, with 70 MB for each of its smaller shots. The pipeline let go of its buffers and images and did not destroy them. A browser counts its own small objects and not the memory behind them, so it waits. Now a pipeline [destroys what it made](how-it-works.md#the-list-of-what-fills-the-memory) when it closes and what it replaces while it lives. Ten turns of opening and closing the page for static virtual geometry leave 99 MB instead of 2184. The page for blur grew by 128 MB in every turn before, and stays at the same byte now. One earlier run of it kept 8 bytes from the third turn on. Eight runs of ten turns since then did not, and the cause is not known.
- **In main memory** nothing is left behind. After each close the program's heap is empty again. But one scene of 24 drivers holds 1152 MB of it, about **48 MB for each body of 210,000 triangles**, the same with every triangle, with simpler versions and with clusters. In the town it is 1174 to 1251 MB, and the heap has grown to 1874 of the 2048 MB that a page gets. A phone or a small laptop feels that. It is not part of this step.

**The crash is open.** The page ended once with `std::bad_alloc`, in the second half of the last group in the town, with 1.6 to 2 GB of main memory free on the computer. The same order went through each time it was played again in one page: once with a forced collection after each scene, once as it was with 13.8 GB free, and once with the memory fix and 12.4 GB free. The card then held 3.3 GB at the end instead of 10.7. Because the order also passes without the fix, that says nothing about the cause. The page was 174 MB from its limit, so a full page is a guess and not a finding. The timing now gives every group a page of its own.

## Changes that wait

Files that later stages change.

| File | Stage | Change |
|---|---|---|
| `engine/device/shaders/shadow-pages.slang:13` | 5 | `vsPage` unpacks the colour of a posed vertex. A posed cluster keeps its own colour, so skip that for one |
| `engine/device/clusters.hpp` | 5 | `Lists::add` keeps bodies out of every view but the camera's, and `Lists::weight` out of the guess for the shadow pages |
| `packages/raysynapse` | 7 | The new shaders and the number of bodies that fell back, in `renderer.stats.geometry` |

`constants.slang`, `raster-options.def`, `engine/CMakeLists.txt`, `engine/device/CMakeLists.txt`, `stage.cmake` and `NOTICES.md` need nothing up to stage 6: no new setting, no new program, no new content. The scene of stage 7 needs its credits in `NOTICES.md`.

## Not known yet

- How fast or how close to every triangle Unreal is on this scene. It has not been drawn there.
- What this does to a real game. Before this work 24 posed bodies near the camera took 7.7 ms a frame in the median and 9.1 at the 95th percentile, on an RTX 4090 at 1920 × 1080, High, Direct3D 12. A body had 76,500 triangles near and 17,500 and 6,000 farther away.
- How the simpler versions of a body look when they switch, to somebody who watches. The change between them and clusters is [filmed, measured and reviewed](#the-change-filmed) near the camera, frame by frame and not at real speed.
- Whether cloth simulation reaches a Nanite mesh in some way that its source did not show.
- Whether other shipped engines draw bodies from clusters. Ubisoft's article does not say.
