# RaySynapse architecture

RaySynapse renders caller-owned scenes through a portable C++23 interface. A stock effect has one owner for its rendering decisions. Each backend translates those decisions to its graphics API. A developer adding another instance of an existing technique should be able to change the effect and its tests without rewriting three command sequences.

## How a frame is drawn

A game calls `Pipeline::draw`. The call passes four places:

1. **Prepare.** [view.cpp](engine/device/view.cpp) checks the request, picks the techniques that the device can run, and makes a packet with the draws and lights of the view.
2. **Plan.** [One function](engine/device/passes/view-plan.hpp) decides what the view needs and finishes its constants, before the first command.
3. **Record.** The view goes through its steps, from the sky to the finished scene and on to the picture that it shows.
4. **Accept.** [transport.cpp](engine/device/transport.cpp) hands the commands to the queue. Only a view that was submitted becomes the past of the next one.

Recording is written once for Direct3D 12, Vulkan and WebGPU. Four places answer most questions about it:

| Question | Where to look |
|---|---|
| In which order do the steps run, and why? | [frame-order.hpp](engine/device/passes/frame-order.hpp). It gives a reason for each rule, and an order that breaks one does not compile |
| What does a step do? | [frame-steps.hpp](engine/device/passes/frame-steps.hpp). It has one case for each step, which calls the function in the table below |
| What happens to the finished scene? | [output.hpp](engine/device/passes/output.hpp) has the order, and [picture-steps.hpp](engine/device/passes/picture-steps.hpp) records it |
| What does one API do in its own way? | The `Body` and the `Screen` that it fills for these two, in the transport of [Direct3D 12](engine/device/d3d12/transport.cpp), [Vulkan](engine/device/vulkan/transport-passes.cpp) and [WebGPU](engine/device/webgpu/transport.cpp) |

These are the steps. The first file says what a step reads and what it draws or starts. The others are the effects that it runs.

| Steps, in their order | What they make | Where they are written |
|---|---|---|
| `sky` | The light of the sky and its clouds | [world-steps.hpp](engine/device/passes/world-steps.hpp), [open-sky.hpp](engine/device/passes/open-sky.hpp) |
| `lights`, `smoke` | The list of lamps, and fire that moves on and sets its lamps | [effect-steps.hpp](engine/device/passes/effect-steps.hpp), [light-buffer.hpp](engine/device/passes/light-buffer.hpp), [smoke.hpp](engine/device/passes/smoke.hpp) |
| `pose`, `trees` | Skinned and bent vertices, and the trees for rays over them | [world-steps.hpp](engine/device/passes/world-steps.hpp), [skinning.hpp](engine/device/passes/skinning.hpp), [bend.hpp](engine/device/passes/bend.hpp), [ray-trees.hpp](engine/device/passes/ray-trees.hpp) |
| `bounce` | Light that comes off surfaces | [effect-steps.hpp](engine/device/passes/effect-steps.hpp), [diffuse-light.hpp](engine/device/passes/diffuse-light.hpp) |
| `pages`, `sun` | Shadow maps, and what the sun sees with the light that leaves from there | [page-steps.hpp](engine/device/passes/page-steps.hpp), [scene-steps.hpp](engine/device/passes/scene-steps.hpp) |
| `air` | Mist, wet ground and what keeps rain away | [world-steps.hpp](engine/device/passes/world-steps.hpp), [air-volume.hpp](engine/device/passes/air-volume.hpp), [falling.hpp](engine/device/passes/falling.hpp) |
| `fog`, `smokeLight` | Fog, and the light on smoke | [effect-steps.hpp](engine/device/passes/effect-steps.hpp), [fog-volume.hpp](engine/device/passes/fog-volume.hpp), [smoke.hpp](engine/device/passes/smoke.hpp) |
| `clusters` | The pieces of virtual geometry that the camera needs | [effect-steps.hpp](engine/device/passes/effect-steps.hpp), [clusters.hpp](engine/device/passes/clusters.hpp) |
| `visibility` | A first depth, and what it hides | [depth-steps.hpp](engine/device/passes/depth-steps.hpp), [visibility.hpp](engine/device/passes/visibility.hpp), [depth-pyramid.hpp](engine/device/passes/depth-pyramid.hpp), [hidden-objects.hpp](engine/device/passes/hidden-objects.hpp) |
| `surfaces`, `reflections` | The mirrored view and the surfaces that reflect, then the trace from them | [capture-steps.hpp](engine/device/passes/capture-steps.hpp), [reflection-trace.hpp](engine/device/passes/reflection-trace.hpp) |
| `depth` | The depth of the camera, where no step has left a whole one | [scene-steps.hpp](engine/device/passes/scene-steps.hpp) |
| `contacts`, `rays`, `points`, `ambient` | Contact shadows, traced shadows, light at fewer points than pixels, and occlusion | [depth-steps.hpp](engine/device/passes/depth-steps.hpp), [contact-shadows.hpp](engine/device/passes/contact-shadows.hpp), [rays.hpp](engine/device/passes/rays.hpp), [light-points.hpp](engine/device/passes/light-points.hpp), [ambient-occlusion.hpp](engine/device/passes/ambient-occlusion.hpp) |
| `opaque`, `skin` | The solid surfaces and the sky behind them, then the light that spreads in skin | [scene-steps.hpp](engine/device/passes/scene-steps.hpp), [material.hpp](engine/device/passes/material.hpp), [scatter.hpp](engine/device/passes/scatter.hpp) |
| `snapshot`, `masks` | Before and after the next two, what an upscaler has to know about them | [upscale-view.hpp](engine/device/passes/upscale-view.hpp), [upscale.hpp](engine/device/passes/upscale.hpp) |
| `clouds`, `front` | Clouds, then glass, blended surfaces and smoke from far to near | [open-sky.hpp](engine/device/passes/open-sky.hpp), [front-steps.hpp](engine/device/passes/front-steps.hpp), [transparency.hpp](engine/device/passes/transparency.hpp), [smoke-layer.hpp](engine/device/passes/smoke-layer.hpp) |
| `nextAmbient` | Occlusion for the next view, where this one could not have its own | [depth-steps.hpp](engine/device/passes/depth-steps.hpp), [ambient-occlusion.hpp](engine/device/passes/ambient-occlusion.hpp) |

A step without work records nothing. What a game has edited is copied before the first step. Vulkan usually runs `surfaces` and `reflections` before `visibility`, and the comments in the order say why.

The finished scene becomes a picture in this order:

1. The [resolve](engine/device/passes/resolve.hpp), the [resolve of a host](engine/device/passes/host-resolve.hpp) or an [upscaler](engine/device/passes/upscale-view.hpp) joins the scene with the frames before it.
2. Thin parts, [drops of rain](engine/device/passes/falling.hpp) and the [blur of a lens](engine/device/passes/focus.hpp) follow.
3. The [display](engine/device/passes/display.hpp) step sets the exposure, adds [bloom](engine/device/passes/bloom.hpp) and maps the colours.
4. [Outlines](engine/device/passes/outline.hpp), [debug shapes](engine/device/passes/debug-draw.hpp), the [HUD](engine/device/passes/hud.hpp) and the [last pass](engine/device/last-pass.hpp) of the game go on top.

**What an adapter gives.** Only the order of the steps knows an API by its name. All other shared code asks the adapter for four things:

- **Facts.** Its limits, its free memory and the programs that are ready.
- **Objects.** Images, buffers, programs and the layouts that bind them, made from shared lists.
- **What only it does.** The `Body` and the `Screen` name each place where an API may do something of its own, such as its ray trees or the window. A place that it leaves empty does nothing.
- **Order on the graphics card.** Barriers, the queue, frames in flight, a lost device and the window.

The technique, the order and the fallback belong in shared code. [What an adapter still records](#what-an-adapter-still-records) lists the commands that an adapter writes itself.

## How the scene is drawn

Several steps above draw the surfaces of the scene. They share the parts below. Each part answers one question, and an adapter adds only what its API has to say about it.

| Question | Where it is answered | What an adapter adds |
|---|---|---|
| Which images does the view draw into? | [view-images.hpp](engine/device/passes/view-images.hpp) | How large its driver makes an image, and how much memory is free |
| Which programs are there, and with which fixed state? | [scene-programs.hpp](engine/device/passes/scene-programs.hpp), with the rules in [scene-programs.cpp](engine/device/scene-programs.cpp) | One object of its API for each entry |
| What do these programs read? | [scene-table.hpp](engine/device/passes/scene-table.hpp) | A layout made from the list, and a resource bound to each name |
| What draws where? | [scene-steps.hpp](engine/device/passes/scene-steps.hpp) for the solid surfaces, [capture-steps.hpp](engine/device/passes/capture-steps.hpp) for reflections, [front-steps.hpp](engine/device/passes/front-steps.hpp) for glass, blended surfaces and thin parts, [page-steps.hpp](engine/device/passes/page-steps.hpp) for shadow pages and outlined shapes | A [scene view](engine/device/passes/scene-view.hpp) for [Direct3D 12](engine/device/d3d12/scene-view.hpp), [Vulkan](engine/device/vulkan/scene-view.hpp) or [WebGPU](engine/device/webgpu/scene-view.hpp), which opens a pass, finds the programs and lends the images |
| Which draws become one command? | [scene-draws.hpp](engine/device/passes/scene-draws.hpp) | A `SceneRecorder`, in the shape of [draws.hpp](engine/device/rhi/draws.hpp) |

Three words connect them. They are listed in [scene.hpp](engine/device/rhi/scene.hpp).

- A **look** is what a step wants of a surface: its depth alone, its light, its light behind a depth that is there already, or its shape in a shadow page. Each look has programs of its own for every shader.
- A **place** is where a step draws: the camera, the mirrored view, the reflective shadow map, a layer of the shadow pages. An adapter knows the images and constants of a place by its name.
- An **opening** says how a pass at a place starts and ends: what it clears, what it goes on with and what a later step still reads.

So a step opens a place, splits its draws by shader where an API needs that, and draws each run with a look. The view hands it the program and the table for each material. The table holds all that the material reads, also the layers of a terrain and the pictures of a game, so no step binds anything beside the recorder. When a program is missing, for example while a browser compiles it, the step leaves its draws out. A look can have several versions, such as a shorter program for a frame without reflections. The view picks one, and the step does not know.

**Where the APIs differ, the difference has a name.** `Traits` in the list of programs says, for example, that an API draws the depth inside the pass of the camera. `Capture` and `Early` say the same kind of thing for a step. Shared code asks for the name and never for the API. Direct3D 12 keeps an order of its own for the arguments of its root signature, because that order is chosen for speed. Vulkan and the browser follow the numbers of the list. A program there has room for six maps of a material with clear coat, sheen or another lobe, so [lobe-maps.hpp](engine/device/lobe-maps.hpp) plans which maps share an image.

**Images change in one order.** On Direct3D 12 and Vulkan `replace` makes the full new set, waits for the frames in flight, lets the passes forget the old set and takes the new one. A device that refuses a part leaves the view as it was. A browser learns only later whether it had the memory, so it keeps its own steps. Before anything is made, `charge` refuses render targets that need more than 768 MiB, and `divide` shares what is left among finer histories and mirrors. Where the driver tells how much memory is free, what the old set gives back counts as free.

A forward `Device` has a [body of its own](engine/device/passes/forward-device.hpp): checks, culling, the pass, the HUD and what counts as shown. Its draws go through the same loop. The public calls that every API answers alike stand in [pipeline-calls.hpp](engine/device/pipeline-calls.hpp).

## Add to a frame

### Add an effect

1. Write it in [passes](engine/device/passes) over the [effect interface](engine/device/rhi/effects.hpp). It makes its own programs, images and tables, and it records its own commands.
2. Add its line to the [set of effects](engine/device/passes/effect-set.hpp), and create it beside the others in each adapter. If more than its own setting decides whether it exists, the [plan of the set](engine/device/effect-plan.cpp) says so.
3. Decide in the [plan of a view](engine/device/passes/view-plan.hpp) when a view needs it.
4. Give its step a name, its rules and a place in [frame-order.hpp](engine/device/passes/frame-order.hpp), and a case in [frame-steps.hpp](engine/device/passes/frame-steps.hpp). An effect on the finished scene goes into [output.hpp](engine/device/passes/output.hpp) and [picture-steps.hpp](engine/device/passes/picture-steps.hpp) instead.
5. Test it with the [stand-in for a graphics card](engine/device/tests/passes/recorded.hpp), which refuses a missing order, a read of something unwritten and a resource that goes away too early.

If it reads an image of the view that no effect has asked for yet, name that image in [scene-view.hpp](engine/device/passes/scene-view.hpp) and lend it in each adapter. No adapter records anything for the effect.

### Add a kind of draw

- **A surface.** A game brings [shaders of its own](docs/shaders.md) and changes nothing here.
- **A look.** Name it in [scene.hpp](engine/device/rhi/scene.hpp), and give it files and state in [scene-programs.cpp](engine/device/scene-programs.cpp). Every adapter makes the programs from there. Add new shader files to the build. If one API needs another file or state, give that a trait with a name and a reason.
- **A step that draws.** Write it over a `SceneView`, then give it its order and its case as in an effect. The [stand-in for a scene](engine/device/tests/passes/recorded-scene.hpp) keeps every pass and refuses a program of another shader.
- **A place.** Name it in [scene.hpp](engine/device/rhi/scene.hpp), and let each adapter say which images and constants belong to it.
- **An image of a view.** Describe it in [view-images.cpp](engine/device/view-images.cpp), where it also counts for the budget. Each adapter then makes it with the others.
- **A resource for the shaders.** Add a row to [scene-table.hpp](engine/device/passes/scene-table.hpp), declare it in the shader under the same name and bind it by that name in each adapter. The [check](tools/scene-table.test.mjs) compares the list with the shaders and with what each adapter binds.

### Add a graphics API

The shapes that an adapter must have are concepts, so the compiler names what is missing. Work in this order. A forward `Device` draws after the third step.

1. **Its own ground.** A folder in [engine/device](engine/device) with the device, memory, queue, frames in flight and window. Give each file a place in the [native groups](tools/architecture-groups.json).
2. **An `EffectContext`** with the shape of `EffectDevice` in [effects.hpp](engine/device/rhi/effects.hpp). All shared effects run on it.
3. **A `SceneRecorder`** with the shape of `DrawRecorder` in [draws.hpp](engine/device/rhi/draws.hpp), and the answers that [forward-device.hpp](engine/device/passes/forward-device.hpp) asks for at its top.
4. **Objects from the lists.** The [programs of the scene](engine/device/passes/scene-programs.hpp) with the `Traits` of this API, the [layouts](engine/device/passes/scene-table.hpp) and the [images of a view](engine/device/passes/view-images.hpp).
5. **A scene view** with the shapes `SceneView` and `RunsEffects` in [scene-view.hpp](engine/device/passes/scene-view.hpp), and one with `DrawsPages` in [page-steps.hpp](engine/device/passes/page-steps.hpp).
6. **A name in the [order of the steps](engine/device/passes/frame-order.hpp).** Add it to the rules that hold for one API alone.
7. **`encodeView`.** Fill a `Body` and call `frame::record`, then fill a `Screen` and call `output::picture`. Start without the members that have a default.
8. **The public calls.** Answer what [pipeline-calls.hpp](engine/device/pipeline-calls.hpp) lists at its top.

The picture tests in [engine/device/tests](engine/device/tests) build for every API. Compare them with the others before you add anything that is only for this one.

## Find the owner

Start with the entry point the caller already uses. Follow the table from top to bottom. A lower layer cannot import a higher layer's policy. The rules below apply to all code. One exception is registered: `LastPass::Frame` lends native handles to the host. See the [device guide](engine/device/README.md) for the public API.

Every effect has one owner in [`engine/device/passes/`](engine/device/passes). To find it, look up the effect in the list at the top of [architecture.mjs](tools/architecture.mjs), which names the owner of each file. To find what an adapter file is for, look it up in the [native groups](tools/architecture-groups.json). Each group states why its files are native, which shared code decides for them, which tests cover them and when to look again.

| Responsibility | Code to inspect | Contract |
|---|---|---|
| Application | Game, examples or tool outside `engine/` | Owns loop, window, authored content, gameplay, art direction, custom passes and requested quality. |
| Frame preparation | `engine/render/`, especially `renderer.hpp`, `frame.hpp` and `encode.hpp` | The GLM-only `engine::render` target prepares validated draw data. No device, shader compiler, game or optional-module dependency. |
| Public device API | [Device](engine/device/device.hpp), [Pipeline](engine/device/pipeline.hpp) and [LastPass](engine/device/last-pass.hpp) in the `engine::gpu` namespace | `Device` accepts a prepared forward packet. `Pipeline` prepares a richer view. Preserve these entry points and the `engine::device` CMake target. |
| Rendering policy | [View preparation](engine/device/view.cpp), [shared transport](engine/device/transport.cpp), the [plan of a view](engine/device/passes/view-plan.hpp), the [order of its steps](engine/device/passes/frame-order.hpp) and [what they do](engine/device/passes/frame-steps.hpp), [upscaling choice](engine/device/upscaling/plan.hpp) and [policy](engine/device/upscaling/policy.cpp), and the [pass owners](engine/device/passes) | Own capability-based choice, fallback, pass count, ordering constraints, data layout and the feature's observable result. |
| Render graph | [Batch and plan](engine/device/graph/plan.hpp) and [compiler](engine/device/graph/plan.cpp) | Validates resource uses, dependencies, order, lifetime and declared external effects. Persistent fields compile through it, and the [camera](engine/device/passes/mixed.hpp) declares its depth and colour with the same types. An effect that is written once orders its own steps, and its test can compare them with a plan, as that of the [focus blur](engine/device/tests/graph/focus.cpp) does. Such an effect can say [what it takes from the frame](engine/device/passes/outside.hpp) in the types of the graph. A simple forward path can record directly with equivalent boundary validation. |
| Render hardware interface (RHI) | [Storage](engine/device/rhi/storage.hpp), [draws](engine/device/rhi/graphics.hpp), [dispatch](engine/device/rhi/compute.hpp), [imports](engine/device/rhi/imports.hpp) and [flight](engine/device/rhi/flight.hpp) | Resource access, bindings, commands and completion that the passes and the graph describe. No scene types, material policy or feature settings. The standalone draw below uses it as an effect does. The renderer keeps the device and allocators of each adapter. |
| Effect interface | [Effects](engine/device/rhi/effects.hpp) and one `EffectContext` for [D3D12](engine/device/d3d12/effects.hpp), [Vulkan](engine/device/vulkan/effects.hpp) and [WebGPU](engine/device/webgpu/effects.hpp) | Programs, images, buffers, binding tables, order and dispatches for effects that are written once. An effect is a template over it, so a call costs nothing extra in a frame. The effects are written this way, from [bloom](engine/device/passes/bloom.hpp) to [smoke](engine/device/passes/smoke.hpp). The [list below](#what-an-adapter-still-records) names what an adapter records itself. |
| Scene | The [steps](engine/device/passes/scene-steps.hpp) that draw it, its [programs](engine/device/passes/scene-programs.hpp), [what they read](engine/device/passes/scene-table.hpp), the [images of a view](engine/device/passes/view-images.hpp), and the [loop over the draws](engine/device/passes/scene-draws.hpp) with one `SceneRecorder` for [D3D12](engine/device/d3d12/draws.hpp), [Vulkan](engine/device/vulkan/draws.hpp) and [WebGPU](engine/device/webgpu/draws.hpp) | Each of these stands once. An adapter turns the lists into objects of its API and the draws into commands. [How the scene is drawn](#how-the-scene-is-drawn) follows them in order. |
| Hardware implementation | `engine/device/d3d12/`, `webgpu/` and `vulkan/` | Concrete native resources, descriptors, command encoders, synchronization, device loss, surface integration and bounded interop. |
| Shaders and packaging | `engine/device/shaders/`, `compile.cmake`, `stage.cmake` and `engine/cmake/install.cmake` | One authoritative recipe per program. Track selected programs and exported headers independently of tests, documentation and development tools. |

### What an adapter still records

- **The passes that shared steps ask for.** A step says which place opens, what it keeps and which look each list draws with. The adapter opens the pass and binds. On a device without `independentBlend` Vulkan draws blended surfaces and the motion behind small lamps in passes of their own. A browser picks the version of a program while it draws.
- **Shadow pages on Vulkan.** They can record on a thread of their own while the camera records. Their steps are the shared ones.
- **Clouds over the scene.** The march through them is shared. Each adapter lays the result over the depth of its camera.
- **Ray tracing.** Direct3D 12 and Vulkan build and trace their own trees, also for ray-traced shadows. Technique, quality and order are shared in [rays.hpp](engine/device/passes/rays.hpp), and which trees a view builds, updates or drops in [ray-trees.hpp](engine/device/passes/ray-trees.hpp).
- **Upscalers.** The libraries of NVIDIA and AMD take native objects of Direct3D 12. The rest is shared: the [steps around an upscaler](engine/device/passes/upscale.hpp), its [images, their budget and a change of size](engine/device/passes/upscale-view.hpp), and the [programs of FSR 3.1](engine/device/passes/fsr31.hpp).
- **Memory and presenting.** This covers buffers and pictures on the graphics card, the copies of an edit, reading back, and the images of a window. [picture-file.cpp](engine/device/picture-file.cpp) writes the files of a capture.
- **Culling of instances for a host.** [visibility.hpp](engine/device/d3d12/visibility.hpp) is a public helper with one copy in C++. A browser has [one in JavaScript](engine/device/webgpu/visibility.mjs), and Vulkan has none.

## Follow a recording

One frame of a `Pipeline`: `draw` → `run` in [pipeline.hpp](engine/device/pipeline.hpp) → `prepareView`, `submitView` and `preparePacket` in [view.cpp](engine/device/view.cpp) → `submit` in [transport.cpp](engine/device/transport.cpp) → `encodeView` of [D3D12](engine/device/d3d12/transport.cpp), [WebGPU](engine/device/webgpu/transport.cpp) or [Vulkan](engine/device/vulkan/transport.cpp), which goes on in [transport-passes.cpp](engine/device/vulkan/transport-passes.cpp) → `frame::record` in [frame-steps.hpp](engine/device/passes/frame-steps.hpp) → `output::picture` in [picture-steps.hpp](engine/device/passes/picture-steps.hpp) → `acceptView` when a picture was submitted.

The [independent draw](tools/staging/hardware/indexed.cpp) creates typed handles for a program, corners and their order, an RGBA8 target and a readback. [One owner](tools/staging/hardware/offscreen.cpp) records it through the [interface of the effects](engine/device/rhi/effects.hpp). The build picks the `EffectContext` of one API, which owns the native resources and synchronization. This path has one graphics queue, one recording in flight and one color pass. The [forward display](engine/device/passes/forward.hpp) owns target identity, per-view order, indirect arguments and presentation statistics. Its [implementation](engine/device/forward.cpp) separates recording a view from presenting a display. Keep borrowed packet data within the call. A dispatch and its indirect draw must use the same buffer, prefix and version. Protect the borrowed CPU culling list from a later selection too. An asynchronous WebGPU rejection invalidates the affected display or field until recreation. Native encoders retain submission and synchronization responsibilities.

Each handle identifies a device, epoch, slot and generation. Resolve all inputs and check the whole binding set before retaining it. Logical release invalidates the slot immediately. The recording holds the resolved objects until a matching completion or a safe queue teardown. Reject bad arguments before encoding. Discard a failed encoder. If submission may have reached the queue, retain the batch and refuse new work.

For a stock effect, trace [focus selection](engine/device/focus.hpp) to the [focus blur](engine/device/passes/focus.hpp). One table names its steps with the images that each one reads and writes, and the pass records them in that order. The camera owns the picture and feedback across this boundary and lends them. Extend the table and its [negative controls](engine/device/tests/graph/focus.cpp) together.

To see such an effect at work, follow [light points](engine/device/passes/light-points.hpp). It creates its programs, keeps its tables, borrows the depth image and the light buffer from the camera, records its dispatches and says which writes a later one reads. The adapter turns that into barriers where its API needs them. [Add an effect](#add-an-effect) has the steps for a new one.

For persistent work, follow [field ordering](engine/device/passes/field-order.hpp), [recording](engine/device/passes/field.cpp) and [ticket admission](engine/device/field.hpp). Validate the host dependency graph and copy request before writing. A recording alone cannot publish the next state. Use the actual queue acceptance and keep the result available across a later presentation failure. A WebGPU prefix submitted during a wait must exclude all persistent field writes. Observe errors from the full submission even without a snapshot. Invalidate uncertain state and require recreation. A staging map alone cannot prove that the GPU wrote the data. The [field controls](engine/device/tests/passes/field-tests.cpp) cover ordering, pause, reset, stale plans and reuse.

The [marker recorder](engine/device/pass-markers.hpp) identifies a GPU measurement by the profiler ticket and the ordinal within its recording. The label is for people. Query indices and reusable frame slots belong to the adapter. Keep the CPU tests for [overflow and delayed completion](engine/device/tests/marker-tests.cpp) when adding scopes. Several graph nodes can share a zone, and a queue submission can carry many zones.

The [graph compiler](engine/device/graph/plan.cpp) validates a batch against a snapshot supplied by the owner. Its output includes execution order, dependency edges and first and last uses. Keep all contributing stages when lowering a layout change. Combine edges for one transition into a single barrier covering those scopes. A handoff between reader stages can need synchronization even when the layout stays the same. A dependency between two external boundaries still matters when the batch leaves part of an import untouched. The owner pins the physical storage until native completion.

The [standalone checks](tools/staging/hardware/README.md) show how to reproduce both paths. Neither one changes the public rendering API or the CPU core.

## Rules for every change

### ARC-01 · Dependencies and API

Keep the native SDK and CPU core independently consumable. Public includes may depend only on their declared public dependencies. Source builds may use private implementation targets. The architecture check follows literal includes from installed adapter headers through the SDK exclusion rules in [install.cmake](engine/cmake/install.cmake). Move dependencies on private passes into the source file. Verify an installed consumer from a moved prefix to cover generated and conditional includes. Keep Node, Python, the website, training, game assets and test fixtures outside native consumption. Preserve optional modules and the actual tool prerequisites of the starter, authoring, tests and WebGPU build.

### ARC-02 · One decision per feature

Define feature conditions, pass order, logical bindings, fallback and counts once. When a standalone browser module must run without Wasm, derive its dispatch table from the native schedule. The [particle and visibility check](tools/particle-batch/schedules.cpp) compares both tables byte for byte. Preserve independent tests for expected order and workload sizes. Use concrete backend code for native operations. A stock effect using existing operations must require no new backend branches. If a hardware operation is missing, give it one capability contract and a focused test, then implement the supported lowerings. Keep optional device-specific acceleration behind a declared capability. Never dispatch on a game's name or assume a preferred adapter was selected. Browsers use WebGPU only.

### ARC-03 · Declare what a pass does

Name each pass and each occurrence. Describe input and output versions, ranges, aspects, levels, layers, layout intent, access stages, attachment load/store, resolves and side effects. Include history writes, presentation, external callbacks and readbacks even if no downstream pass samples them. Check aliases at the physical storage level. Reject cycles, stale imports, missing producers, uninitialized reads and unordered conflicts before queue-visible work for that batch. Retain the stronger ordering contract of a host field graph.

Pass declarations determine what must happen. The backend decides how legal encoder scopes and barriers implement it. A WebGPU render pass has one usage scope, while compute has one per dispatch. Preserve repeated work that consumes different data. For example, opaque readers can change the scene before glass samples a later copy. A second copy may then be required.

### ARC-04 · Own every lifetime

Distinguish a logical resource version, its physical device generation and every in-flight use. Reject stale, foreign and expired handles. Retain storage referenced by views, descriptors, dynamic tables, bindings, uploads and pipelines through the final reader. Borrow only for the documented interval. Own deferred inputs, join workers on every exit and prevent callbacks from reaching a destroyed session.

The [common submission path](engine/device/transport.cpp) selects the view slot and publishes camera results. Each adapter returns either a completed picture or the reason a picture is still pending through the [submission contract](engine/device/passes/submission.hpp). The same file has the calls that hand on, give up or release what the effects keep between views. Give each a list of the effects, so that a new one cannot miss a case. Keep warning delivery in the device adapter. Track queue acceptance, view acceptance, presentation and completion separately. A skipped picture can still submit useful work. A presentation failure cannot release submitted buffers early. Quarantine uncertain completions. Preserve per-view history, HUD retry and the active technique report. Require native completion evidence before recycling in-flight objects.

### ARC-05 · Portable operations and exceptions

Match D3D12, Vulkan and hardware WebGPU where a feature applies. Preserve the supported native minimums. Query enabled limits, format and sample support. For automatic choices report the active fallback and reason. A required unavailable feature returns an actionable error. Check browser support before downloading the game payload.

Existing custom-host APIs can lend native handles for a declared operation. Specify entry and return states, ownership, queue, permitted calls, lifetime and restoration. For example, `LastPass::draw` borrows the active target and recording until return. It must leave the required pass open. Verify the following draw. Keep provider code, SDK types and platform-only dependencies out of shared policy and portable headers.

The [native operation register](tools/architecture-native.json) identifies adapter work by source, enclosing symbol and operation. Enclose inline WebGPU scripts in braces, as in `EM_ASM({ encoder.finish(); });`, so their commands count against the enclosing C++ function. Adding a stock effect through existing commands needs no register edit. If the check reports `-Dispatch +Dispatch*2`, trace the extra dispatch to its shared owner. Remove duplicate scheduling. For a justified new primitive, review the capability, hazard and failure tests with its lowering. Update only the affected symbols, sorting the operations and deleting retired entries. The register cannot authorize a native call in shared code or replace an interop contract. A new adapter file also needs a place in the [native groups](tools/architecture-groups.json), with its reason, shared owner, tests and review trigger.

A change that adds a command also writes its line, so the register alone cannot protect itself. CI lists every new native operation against the accepted revision for the reviewer.

Counts describe source occurrences, including conditional paths. `ref.` marks a function reference, `PFN_` a Vulkan pointer type, `pfn.` an indirect slot and `@file` file scope. The check follows literal local includes and JS imports. It recognizes API spellings, C++ adapter methods and known pointer slots. Review new indirection, generated sources, compiler dependencies and actual command traces separately. Source counts cannot establish how many commands a device executes. The check also cannot see an existing command that moves into a loop, a second call of a registered helper, or a decision that an adapter makes again in its own words. Look for those in review and in a command trace.

### ARC-06 · Program and data contracts

Keep shader inputs and host layouts consistent. Validate compiled target bindings, offsets, workgroup sizes, formats, outputs, stage selection and required feature bits. Preserve shader and asset signatures unless a versioned migration explicitly replaces them. Check DXIL, SPIR-V and WGSL on applicable paths. Verify default and optional programs, cold start, failed compilation and recovery. Base optimization decisions on emitted work and player measurements.

### ARC-07 · Test the behavior

For each change provide an ordinary case, a relevant refusal or failure, and recovery. Include two materially different inputs and a disabled or empty case for a renderer primitive. Use a matched hardware control for every changed rendering path. Record active hardware, settings, inputs and limitations. Keep visual, timing and memory thresholds fixed. Every comparison must explain a changed pass count or changed resource version.

### ARC-08 · Evolve the contract openly

When an invariant changes, record the old constraint, problem, alternatives, new boundary, compatibility impact, proof and rollback in a short engineering decision. Update this document, the owning guide, example, tests, relevant checks and exported surface together. Obtain independent architecture review before integration. Keep rules, code and tests consistent. Preserve owner decisions and public compatibility unless explicitly superseded.

Use the [exception register](tools/architecture-exceptions.json). Register a necessary exception by exact operation, path and symbol with the rule, owner, reason, safety contract, test and expiry or review trigger. A supported interop contract is distinct from a temporary migration exception. Do not exempt a directory, silence a test or expand an old exception to accommodate new work. Remove each temporary exception when its operation moves. Unclassified boundaries fail review.

### Persistent simulation

Keep simulation time and the identity of the next writable image separate from camera sorting. See the [sky](engine/device/passes/sky.hpp) and [volume](engine/device/passes/volume.hpp) schedules. Preserve the active texture on abandonment. When a queue may accept only part of the work, publish only the state advanced by that part. Test paused, hidden and resumed work as well as a continuously visible view.

### Live scene edits

One [plan](engine/device/passes/scene-data.hpp) says which buffers grow, what they carry over and which rows are new, on top of the [shared edit planner](engine/device/passes/stream.hpp). A first load writes its rows through the same functions. An adapter makes everything that can be refused before it changes what a frame reads. Copy any bytes needed after the call. A native allocator may reserve spare capacity, but a growth copy reads only the used prefix. Apply updates after that copy, retain the previous allocation through its last use and advance deformation history only after submission. Preserve published resources on preparation failure. Report a late failure that requires recreation before another draw can reuse affected storage.

## Adding or changing a pass

1. Reproduce a player-visible need. Locate the shared owner and record expected outputs, controls and allowed cost.
2. Reuse an existing operation or justify the smallest new capability. Choose fallback and error behavior before preparing writes.
3. Declare uses, lifetimes and outputs once. Bind from the same description. Keep the effect's algorithm out of native adapters. [Add an effect](#add-an-effect) says where its parts go. If the [effect interface](engine/device/rhi/effects.hpp) lacks an operation, add the operation for all three adapters and the stand-in first.
4. Add a command trace and tests for missing inputs, disabled behavior and resource replacement. Check one API-specific hazard on each applicable device.
   A picture test for all three APIs goes in `engine/device/tests/<name>/main.cpp`, never in an adapter folder. Draw the pass off, on and off again. Register it with `_engine_compare_program` and its `engine_stage_*` calls in [CMakeLists.txt](engine/device/CMakeLists.txt). Add its name to [vulkan-run.mjs](tests/vulkan-run.mjs) and its check to [vulkan-images.mjs](tests/vulkan-images.mjs), then [compare the pictures](CONTRIBUTING.md#compare-pictures-between-the-apis). The older profiles are still in `engine/device/vulkan/`. They build for all three as well.
5. For a layered blur, for example, preserve seven logical compute dispatches and a composite. Check odd extents, resize, compact and off paths. Verify native state restoration and the next draw. Native encoder counts can differ.
6. Run `node --test tools/architecture.test.mjs tools/boundary.test.mjs` from the contributor checkout. Run `pnpm lint`, `make check` and affected hardware, consumer and packaging checks. The module guides and `CONTRIBUTING.md` own build details. Run real device checks separately from portable CI.

## Testing a boundary

| Rules | Fast feedback | Evidence beyond the source check |
|---|---|---|
| ARC-01, ARC-08 | [Architecture](tools/architecture.test.mjs) and [boundary](tools/boundary.test.mjs) checks, including invalid dependencies and exceptions | Inspect compiler includes and linked targets. Install and move the [SDK](packaging/test.cmake), then build a fresh consumer. |
| ARC-02, ARC-03 | Compare [focus](engine/device/focus-tests.cpp), [graph](engine/device/tests/graph/tests.cpp) and explicit schedules with the declared uses. | Compare actual traces and outputs. A source scan cannot establish effective bindings, ordering or alias safety. |
| ARC-04, ARC-05 | Exercise [recording failures](tools/staging/hardware/offscreen-tests.cpp). Inspect the [borrowed draw contract](engine/device/last-pass.hpp) and [host example](docs/own-panels.md). A panel that fails and the frame after it are tested on [D3D12](examples/kit-check/refusals.cpp), [Vulkan](engine/device/vulkan/output-tests.cpp) and [WebGPU](examples/kit-check/main.cpp). | Inject failure before and after submission, replace resources in flight and check the next draw on each device. |
| ARC-06, ARC-07 | Check [compilation](engine/device/compile.cmake), [staging](engine/device/stage.cmake) and [emitted bindings](tools/focus-bindings.test.mjs) together. | Inspect emitted programs, replay the [qualification controls](docs/qualification.md) and retain failed cases. |

To extend a native adapter, start from an operation callers can describe without API types. Specify its required limits, state on entry and exit, failure outcome and completion proof. Implement and test each lowering with the same small input. If the operation instead needs a borrowed API object, constrain it to an explicit interop callback and test restoration on failure too.

## What reviewers should be able to answer

Where does the decision live? Which inputs are borrowed? Which result survives a skipped frame? Who may retire each allocation? What happens on a device with fewer capabilities? Which test or trace would fail if this change made the same decision a second time? Where is the public example, and what measured evidence supports the change?

A change is ready when the applicable rules hold, negative controls fail for their intended reason, the correct paths pass on the reviewed revision, and all affected documentation is current. Explain any unverified capability in the test log. Never represent an unavailable or skipped required check as a pass.
