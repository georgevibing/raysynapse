# Virtual geometry for moving bodies

25 December 2026 · [Dense scenes plan](dense-scenes.md) · [Virtual geometry](../virtual-geometry.md) · [Skinning on the graphics card](../skinning.md) · [Release gate](../qualification.md)

[Virtual geometry](../virtual-geometry.md) draws static models and plants from small clusters. Bodies that follow joints still draw every triangle. This page says how other renderers solve that, what we should build, in which order, and what "done" means. A limit here never moves to fit a result.

**State.** The first step is done. The importer code can cut a skinned mesh into clusters that keep their joints. No file uses it yet and no renderer reads it. Lines in our code are those of `ea0f3220`.

**The short answer**

- Pose the corners of a cluster when it draws, from one shared copy of the model and one small list of matrices for each body. Do not store posed vertices for each body.
- Bound a cluster by what its own joints do to its sphere. That is safe for any matrices.
- Judge the detail error as it is in the file, times the largest stretch of the joints. Count joint weights when the importer simplifies.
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
- **Few are needed.** In the two skinned models of this repository a cluster follows 1 or 2 joints in the middle, 4 at the 99th percentile and 12 at most.
- **At most 32 for a cluster.** The importer splits a cluster that would need more. A group or node with more follows all joints of the body. Unreal's limit is 16.
- **How tight.** On the driver the box is 1.6 times as long as the tightest one, 2.1 times at the 90th percentile. A test body with eight soft weights on every corner has 2.7. A sphere for each joint would be tighter. Build it only if the hidden-object test turns out weak.
- **No cones.** Our clusters have none. The index pass tests every triangle by its posed corners, so back faces go exactly as they do today (`clusterIndices` in `engine/device/shaders/clusters.slang`).
- **The last frame.** The first round tests against last frame's depth. It needs the box from last frame's matrices.

**Left aside.** One reach for the whole body, as plants use, is safe but far too loose for a hand that is far from its rest.

## The detail error of a bent body

Both sides of a border between groups must decide alike, or a crack opens. So the test may only use numbers that both share, and it may never call a coarser group better than a finer one.

**The rule.** Take the error in the file times the largest stretch of the joints, seen at the nearest of the moved spheres. A coarser group has a larger sphere, a larger error and all the joints of the finer ones. So its result is never smaller. A depth is a plain sum of coordinates, so no posed point of the shape before simplifying is nearer than the nearest moved sphere. A distance to the eye would not give that.

This sphere holds the shape before simplifying. A corner that simplifying moved can lie a little outside it, by 4 cm in one cluster of the static test cables too. So it only judges detail. What is hidden goes by another sphere, around the corners that draw, and that one holds them all.

**What a pose adds.** Simplifying also moves weight from one joint to another. At rest nobody sees it. In a bend it shows. Two answers were tried on the whale and the driver, with every joint turned by up to 40 degrees and one pixel allowed.

| | Result |
|---|---|
| Store how much weight moved and add a proven limit for it to the error | **Dropped.** The whale at 20 times its size takes 69,600 triangles instead of 15,300, and 0.15 instead of 0.32 pixels is no gain that anyone sees. Measured with an earlier version of this code |
| Count weights when simplifying, as a move across the group | **Kept.** See below |

The largest stray of a posed surface in pixels, at 3, 8, 20 and 60 times the size of the model:

| Part | Weights ignored | Weights counted | Triangles |
|---|---|---|---|
| Whale, body | 1.23, 1.49, 0.98, 0.83 | 0.68, 0.53, 0.37, 0.29 | 21%, 42%, 27% and 15% more |
| Driver, eyelids | 2.61, 2.15, 1.31, 0.69 | 0.97, 0.41, 0.24, 0.17 | 12% more, then the same |
| Driver, face | 0.09, 0.58, 0.23, 0.18 | 0.09, 0.20, 0.20, 0.14 | The same or fewer |

Unreal does not count them. That says nothing yet about its picture, which nobody here has compared.

**This is an estimate, not a proof.** Our error is an estimate for static models too. These are the test meshes in 1,600 random poses, half bent by up to 20 degrees a joint and half by up to 40, from 1.6 to 25 m. One pixel is allowed. "Missed" means that more than 1 of 100 points strayed further.

| Mesh | Poses that missed | Largest stray of one point |
|---|---|---:|
| Body, both bends | 0 of 544 | 0.44 |
| Cables, up to 20 degrees | 0 of 528 | 2.0, and 2.2 in a further run |
| Cables, up to 40 degrees | 35 of 528, all within 3 m | 4.0 |

So a sharply bent cable close to the camera **misses the pixel** in about one of eight such poses. It has a row under [Risks](#risks). Eyelashes strayed 3 to 5 pixels far away in this measure, because some lashes go and others grow in their place, as leaves do. The frozen limits below decide on pictures.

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
| Corners that draw on demand | 37,000 | 0.7 million | 1.3 million |
| Posed on demand, about 2.5 times each | 93,000 | 1.8 million | 3.4 million |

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

**Detail levels for skinned bodies do not exist yet.** A [stage](../lod.md#limits) simplifies static models only. The cluster tree can give them: one error for the whole mesh is a closed mesh with its joints. The game's own three levels keep working as `DrawStyle::levels`.

Today's path reserves its memory when a body is added. A body with clusters must not do that, or nothing is saved. It reserves on its first fallback and keeps its last technique for that frame.

### One body on both paths

Clusters are chosen draw by draw. The trunk, limbs and clothes of a person take clusters. A face with blend shapes, hair and simulated cloth stay in the skinned tail. All use one pose, so they move together. Three things keep the seam at the neck closed: the importer holds the corners where draws meet, both paths use the same arithmetic, and both read the same rounded weights. So the importer has to write the rounded weights for today's path as well.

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

One build, one set of settings, all six parts. The shipped reference is Unreal Engine 5.9 with Nanite skinned meshes and virtual shadow maps, on the same files and the same card, an RTX 4090 at 1920 × 1080. Unreal has not been measured on this scene. **A number marked "proposal" is not measured either.** The owner confirms or changes it before stage 2 begins. After that it stays.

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

Each stage leaves every player working, with the feature off until stage 7.

| Stage | Delivers | Ends when |
|---|---|---|
| 1 | Clusters that keep their joints, and their form in a file | **Done, on this branch.** [What was built](#what-was-built) |
| 2 | The rig importer writes them on request, with detail levels for skinned bodies. The C++ reader checks them. A stage draws the detail levels | Old readers skip the new chunk. A damaged file is refused. A distant body draws a simpler level |
| 3 | The camera draws posed clusters on both backends, without the hidden-object test, for one body | The picture is that of today's path within 3 of 255, in still and moving poses |
| 4 | Motion vectors, last frame's box and both rounds | No trail behind a hand and nothing missing for a frame |
| 5 | Shadows of the sun and the lamps | The shadow rows hold |
| 6 | A list of matrices for each draw, pieces, fallback of one body, resting shadows, the state | Apart, Rest and each forced failure hold |
| 7 | The scene in both engines, all rows. Then the guide, the feature matrix and on by default | The table above holds, or the misses are written down for the owner |
| 8 | Only if a limit needs it: settled copies, a buffer of posed corners, a sphere for each joint | Its own row |

Later work: blend shapes on clusters. Unreal has none, so this would go past the bar.

### Risks

| Risk | How we would see it | What then |
|---|---|---|
| Reading many matrices slows the walk. A near body reads about 4,000 to 5,600 for one view | Stage 3, time of the walk | A sphere and a box for each body first. Fewer joints for nodes |
| One close body gets slower | One, in stage 3 | Keep today's path for a body that fills the view |
| A sharply bent cable near the camera strays by up to 4 pixels and could be seen to change | Cables in Near, in stage 3 | A smaller error for that draw, with `DrawStyle::clusterError`. Then weights that count more in thin groups. Else such cables keep today's path near the camera |
| Loose boxes hide little | Clusters drawn beside those truly seen, in stage 4 | A sphere for each joint |
| Weights in 11 bits show on a large hero | Hero against full weights, in stage 3 | Two words for a corner more |
| Hair and lashes hardly simplify. 75,000 triangles of the driver's hair stay whole up to 20 m | Five hundred | They stay on today's path with levels of their own |
| Import time doubles again. The driver takes 7 seconds instead of 4 | Stage 2 | Search the nearest triangle through a grid |
| Two changes meet in the same shader files | Always | Wait for the shadow work to land before stage 3 |

## What was built

[cluster-skin.mjs](../../engine/assets/cluster-skin.mjs) holds everything about joints. [clusters.mjs](../../engine/assets/clusters.mjs) takes it as an optional last argument, and [cluster-pack.mjs](../../engine/assets/cluster-pack.mjs) stores the result. Nothing calls it with joints yet, so every file comes out as before.

- **Weights** are rounded once, to 11 bits that sum to exactly one. What the test measures is what the file holds. A corner takes 16 bits for each joint.
- **When a corner moves**, it takes the weights of the nearest point on the triangles before. They depend on its place alone, so corners at one place never part. Corners on a border keep theirs.
- **When simplifying**, the weights of the 23 strongest joints of a group count, and weaker joints share those numbers.
- **A cluster** has the list of its own joints and that of its error. **A record** of the tree has one list for all below it.
- **The file** is version 3 of the `CLUS` chunk. Today's reader knows 1 and 2 and skips others, so such a file still draws the old way (`engine/assets/pack.cpp:364`).
- **A group has at most 20 clusters** instead of 24, so that eight joints a corner always fit a page.

| Model | Triangles | Clusters without joints | With joints | Joints of a cluster: middle, 99%, most |
|---|---:|---:|---:|---|
| [Whale](../../examples/worlds/README.md) | 150,860 | 7.7 MB | 8.7 MB | 2, 4, 12 |
| [Driver](../../examples/worlds/flats.md) | 210,279 | 12.6 MB | 14.2 MB | 1, 4, 9 |

Without joints, old and new code gave the same bytes for all 14 parts of these two models.

```sh
node --test tools/skinned-clusters.test.mjs tools/clusters.test.mjs
```

The [test](../../tools/skinned-clusters.test.mjs) has a body with a head and four limbs on 21 joints with eight weights a corner, and twelve cables of 8 mm on 132 joints with two. It bends them, pulls them apart with random matrices and checks that

- a mesh without joints gives the bytes it gave before, against sums taken from the code before this change
- weights sum to one, corners at one place agree, and a coarser group knows every joint of a finer one
- every posed corner lies in the box of its cluster and of its record, and that one joint would not be enough
- picked clusters have no gap, bent or with random matrices, 99 of 100 points stray less than allowed, and ignoring weights is worse. Its cables bend by up to 20 degrees a joint, because sharper ones miss, as above
- cables one and two pixels wide stay in one piece from end to end, between 0.85 and 1.1 of their thickness
- loose lashes cover as much from far away, held corners keep their joints and the stored form gives everything back

## Changes that wait

These files were being changed by other work, so this branch leaves them alone.

| File | Stage | Change |
|---|---|---|
| `engine/device/pipeline.hpp:1042` | 3 | `id < firstDynamic` keeps every skinned draw away from clusters. Let one with a list of matrices pass, and add that list to its `clusters::Choice` |
| `engine/device/pipeline.hpp:606` | 6 | `GeometryState`: how many bodies fell back, and why the first one did |
| `engine/device/transport.cpp:423` | 3 | `prepareGeometry`: hand the changed matrices to the cluster store before it lists the draws. `prepareGeometryPages` needs nothing more |
| `engine/device/shaders/transport.slang:425` | 3, 4 | `vsScene`: take last frame's corner from `clusterCorner` and use it for `previous` |
| `engine/device/shaders/shadow-pages.slang:13` | 5 | `vsPage`: the same call, without the last corner |
| `engine/device/d3d12/transport.cpp:201` and `:2430` | 3 | A third buffer for the vertex shader, the tree with the matrices |
| `engine/device/webgpu/transport.cpp` | 3 | Nothing in the layouts it owns. The third buffer goes into `cornerLayout` (`webgpu/scene-pass.cpp:310`) |
| `examples/kit-check/CMakeLists.txt:145` | 2 | Add `cluster-skin.mjs` to the files that its models depend on |
| `packages/raysynapse` | 7 | The new shaders and the number of bodies that fell back, in `renderer.stats.geometry` |

`constants.slang`, `raster-options.def`, `engine/CMakeLists.txt`, `engine/device/CMakeLists.txt`, `stage.cmake` and `NOTICES.md` need nothing up to stage 6: no new setting, no new program, no new content. The scene of stage 7 needs its credits in `NOTICES.md`.

Files outside that list which later stages change: `engine/stage/stage.hpp:1067` (drops the clusters of animated models), `engine/assets/pack.cpp:364`, `engine/render/clusters.hpp`, `engine/render/shadow-pages.hpp:586`, `engine/animation/gltf.mjs`, `engine/device/clusters.hpp`, both `clusters.hpp` of the backends, `clusters.slang`, `mesh.slang` and the file list in `examples/starter/template/CMakeLists.txt:162`.

## Not known yet

- How fast or how close to every triangle Unreal is on this scene. Nothing was drawn for this plan.
- Any time on a graphics card. All numbers here come from the importer and from counting.
- Whether cloth simulation reaches a Nanite mesh in some way that its source did not show.
- Whether other shipped engines draw bodies from clusters. Ubisoft's article does not say.
