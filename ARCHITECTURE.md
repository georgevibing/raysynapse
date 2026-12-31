# RaySynapse architecture

RaySynapse draws scenes that a game owns, with Direct3D 12, Vulkan or WebGPU. This page says what the renderer is made of, how a frame is made and where a change belongs.

**Shared code decides what a frame does and in which order. An adapter for each graphics API turns that into commands.** So a new effect is written once, not three times.

New here? Read [the layers](#the-layers), [a frame](#how-a-frame-is-drawn), [the scene](#how-the-scene-is-drawn) and [the adapters](#what-an-adapter-does) once. For a change, start at [the table of tasks](#find-the-place-for-a-change). The [rules](#rules-for-every-change) hold for all of them.

## The layers

A game stands above this table. It owns the window, the loop, the content and the look, and it calls the public headers.

| Layer | Folder | What it does | May use |
|---|---|---|---|
| Preparation | [engine/render](engine/render), [engine/world](engine/world) | The scene, cameras, culling and lists of draws. It runs on the processor and needs GLM alone | Itself |
| Public calls and policy | The files directly in [engine/device](engine/device), and [upscaling](engine/device/upscaling) | [`Device`](engine/device/device.hpp), [`Pipeline`](engine/device/pipeline.hpp), their settings and limits, and what draws where a device cannot run a setting | Preparation and [materials](engine/materials). A `.cpp` file also the three layers below, a header never |
| Shared passes | [engine/device/passes](engine/device/passes) | The order of a frame, its steps, and every effect | Preparation, policy, graph and hardware interface |
| Render graph | [engine/device/graph](engine/device/graph) | Checks the order in which passes use images and buffers | Hardware interface |
| Hardware interface | [engine/device/rhi](engine/device/rhi) | The words for images, buffers, programs, draws and order. It knows no scene and no setting | Itself |
| Adapters | [d3d12](engine/device/d3d12), [vulkan](engine/device/vulkan), [webgpu](engine/device/webgpu) | The commands, memory, queue and window of one graphics API | Every layer above, never another adapter |

Shared passes are templates over an adapter. They never include one, and a call through the interface costs nothing extra in a frame. One build has one adapter.

The programs of the graphics card are in [shaders](engine/device/shaders), one Slang source for all three APIs. [CMakeLists.txt](engine/device/CMakeLists.txt) lists them, [compile.cmake](engine/device/compile.cmake) builds them, and [stage.cmake](engine/device/stage.cmake) copies the ones that a game asks for. The other folders of `engine/` are [optional modules](engine/README.md#choose-modules), such as sound and physics. They never call a graphics API.

**Whose file is it?** The list at the top of [architecture.mjs](tools/architecture.mjs) names an owner for each file in `passes`. The [native groups](tools/architecture-groups.json) say for each file of an adapter why it is there, which shared code decides for it and what tests it.

## Find the place for a change

| I want to | Start here |
|---|---|
| Add an effect on the scene, such as fog or a new kind of shadow | [An effect on the scene](#an-effect-on-the-scene) |
| Add an effect on the finished picture, such as a blur or lines on top | [An effect on the finished picture](#an-effect-on-the-finished-picture) |
| Draw surfaces in a new way or into new images | [A look, a place or a step that draws](#a-look-a-place-or-a-step-that-draws) |
| Give a material a new value, or surface shaders a new image or buffer | [A material input or a resource](#a-material-input-or-a-resource) |
| Add or change an image of the view, such as depth or history | [An image of a view](#an-image-of-a-view) |
| Add a setting, and say what draws where it cannot run | [A setting with its fallback](#a-setting-with-its-fallback) |
| Add a public call | [A public call](#a-public-call) |
| Use something that only one graphics API has | [Something that only one API can do](#something-that-only-one-api-can-do) |
| Support another graphics API | [Another graphics API](#another-graphics-api) |
| Test a change | [A test](#a-test) |

Some wishes need no change here. A game can bring [a shader for its own surfaces](docs/shaders.md) and draw [a panel over the picture](docs/own-panels.md).

## How a frame is drawn

A game calls `Pipeline::draw` for the window or for a render target. That is one view, and `run` in [pipeline.hpp](engine/device/pipeline.hpp) takes it through four stages:

1. **Prepare.** `prepareView` in [view.cpp](engine/device/view.cpp) checks the request and settles its size, history and light. The renderer in [engine/render](engine/render/renderer.hpp) then chooses the draws. The result is a packet, which holds all that the view shows.
2. **Plan.** `encodeView` of the adapter hands its facts to `view::prepare` in [view-plan.hpp](engine/device/passes/view-plan.hpp). That function decides once what the view needs and finishes its constants, before the first command.
3. **Record.** `frame::record` in [frame-steps.hpp](engine/device/passes/frame-steps.hpp) walks the steps from the sky to the finished scene. `output::picture` in [picture-steps.hpp](engine/device/passes/picture-steps.hpp) makes the picture from it. Then the adapter sends the commands to the queue.
4. **Accept.** `submit` in [transport.cpp](engine/device/transport.cpp) publishes which techniques drew. `acceptView` in [view.cpp](engine/device/view.cpp) makes this view the past of the next one. A view that was not submitted changes neither.

`encodeView` stands in the transport of [Direct3D 12](engine/device/d3d12/transport.cpp), [Vulkan](engine/device/vulkan/transport.cpp) and [WebGPU](engine/device/webgpu/transport.cpp). On Vulkan it goes on in [transport-passes.cpp](engine/device/vulkan/transport-passes.cpp).

**A step is a place in the order of a frame. An effect is what a step runs**, with programs, images and tables of its own. The order is one list in [frame-order.hpp](engine/device/passes/frame-order.hpp), with a reason for each rule that binds it. An order that breaks a rule does not compile. In the table, a `-steps.hpp` file says what a step reads and what it draws or starts. The other files are the effects.

| Steps, in their order | What they make | Where they are written |
|---|---|---|
| `sky` | The light of the sky and its clouds | [world-steps.hpp](engine/device/passes/world-steps.hpp), [open-sky.hpp](engine/device/passes/open-sky.hpp) |
| `lights`, `smoke` | The list of lamps, and fire that moves on and sets its lamps | [effect-steps.hpp](engine/device/passes/effect-steps.hpp), [light-buffer.hpp](engine/device/passes/light-buffer.hpp), [smoke.hpp](engine/device/passes/smoke.hpp) |
| `pose`, `trees` | Skinned and bent vertices, and the trees for rays over them | `world-steps.hpp`, [skinning.hpp](engine/device/passes/skinning.hpp), [bend.hpp](engine/device/passes/bend.hpp), [ray-trees.hpp](engine/device/passes/ray-trees.hpp) |
| `bounce` | Light that comes off surfaces | `effect-steps.hpp`, [diffuse-light.hpp](engine/device/passes/diffuse-light.hpp) |
| `pages`, `sun` | Shadow maps, and what the sun sees with the light that leaves from there | [page-steps.hpp](engine/device/passes/page-steps.hpp), [scene-steps.hpp](engine/device/passes/scene-steps.hpp) |
| `air` | Mist, wet ground and what keeps rain away | `world-steps.hpp`, [air-volume.hpp](engine/device/passes/air-volume.hpp), [falling.hpp](engine/device/passes/falling.hpp) |
| `fog`, `smokeLight` | Fog, and the light on smoke | `effect-steps.hpp`, [fog-volume.hpp](engine/device/passes/fog-volume.hpp), `smoke.hpp` |
| `clusters` | The pieces of virtual geometry that the camera needs | `effect-steps.hpp`, [clusters.hpp](engine/device/passes/clusters.hpp) |
| `visibility` | A first depth, and what it hides | [depth-steps.hpp](engine/device/passes/depth-steps.hpp), [depth-pyramid.hpp](engine/device/passes/depth-pyramid.hpp), [hidden-objects.hpp](engine/device/passes/hidden-objects.hpp) |
| `surfaces`, `reflections` | The mirrored view and the surfaces that reflect, then the trace from them | [capture-steps.hpp](engine/device/passes/capture-steps.hpp), [reflection-trace.hpp](engine/device/passes/reflection-trace.hpp) |
| `depth` | The depth of the camera, where no step has left a whole one | `scene-steps.hpp` |
| `contacts`, `rays`, `points`, `ambient` | Contact shadows, traced shadows, light at fewer points than pixels, and occlusion | `depth-steps.hpp`, [contact-shadows.hpp](engine/device/passes/contact-shadows.hpp), [rays.hpp](engine/device/passes/rays.hpp), [light-points.hpp](engine/device/passes/light-points.hpp), [ambient-occlusion.hpp](engine/device/passes/ambient-occlusion.hpp) |
| `opaque`, `skin` | The solid surfaces and the sky behind them, then the light that spreads in skin | `scene-steps.hpp`, [scatter.hpp](engine/device/passes/scatter.hpp) |
| `snapshot`, `masks` | Before and after the next two, what an upscaler has to know about them | [upscale-view.hpp](engine/device/passes/upscale-view.hpp) |
| `clouds`, `front` | Clouds, then glass, blended surfaces and smoke from far to near | [front-steps.hpp](engine/device/passes/front-steps.hpp), `open-sky.hpp`, [transparency.hpp](engine/device/passes/transparency.hpp), [smoke-layer.hpp](engine/device/passes/smoke-layer.hpp) |
| `nextAmbient` | Occlusion for the next view, where this one could not have its own | `depth-steps.hpp`, `ambient-occlusion.hpp` |

A step without work records nothing. What a game has edited is copied before the first step. Vulkan usually runs `surfaces` and `reflections` before `visibility`, and the comments in the order say why.

**The finished scene becomes a picture** in the order that [output.hpp](engine/device/passes/output.hpp) sets:

1. The [resolve](engine/device/passes/resolve.hpp), the [resolve of a game](engine/device/passes/host-resolve.hpp) or an [upscaler](engine/device/passes/upscale-view.hpp) joins the scene with the frames before it.
2. Thin parts, [drops of rain](engine/device/passes/falling.hpp) and the [blur of a lens](engine/device/passes/focus.hpp) follow.
3. The [display](engine/device/passes/display.hpp) step sets the exposure, adds [bloom](engine/device/passes/bloom.hpp) and maps the colours.
4. [Outlines](engine/device/passes/outline.hpp), [debug shapes](engine/device/passes/debug-draw.hpp), the [HUD](engine/device/passes/hud.hpp) and the [last pass](engine/device/last-pass.hpp) of the game go on top.

A `Device`, the simpler public call without this pipeline, has [a frame of its own](engine/device/passes/forward-device.hpp): checks, culling, one pass and the HUD.

## How the scene is drawn

Several steps draw surfaces of the scene. They share the parts below. Each part answers one question, and an adapter adds only what its API needs.

| Question | Where it is answered | What an adapter adds |
|---|---|---|
| What draws where? | [scene-steps.hpp](engine/device/passes/scene-steps.hpp) for solid surfaces, [capture-steps.hpp](engine/device/passes/capture-steps.hpp) for reflections, [front-steps.hpp](engine/device/passes/front-steps.hpp) for glass, blended surfaces and thin parts, [page-steps.hpp](engine/device/passes/page-steps.hpp) for shadow pages and outlined shapes | A [scene view](engine/device/passes/scene-view.hpp), which opens a pass, finds the programs and lends the images |
| Which draws become one command? | [scene-draws.hpp](engine/device/passes/scene-draws.hpp) | A `SceneRecorder`, which writes the commands |
| Which programs are there, and with which fixed state? | [scene-programs.hpp](engine/device/passes/scene-programs.hpp), with the rules in [scene-programs.cpp](engine/device/scene-programs.cpp) | One object of its API for each entry |
| What do these programs read? | [scene-table.hpp](engine/device/passes/scene-table.hpp) | A layout made from the list, and a resource bound to each name |
| Which images does the view draw into? | [view-images.hpp](engine/device/passes/view-images.hpp) | The images, and how much memory is free |

Three words connect them. They are defined in [scene.hpp](engine/device/rhi/scene.hpp).

- A **look** is what a step wants of a surface: its depth alone, its light, or its shape in a shadow page. Each look has programs of its own for every shader.
- A **place** is where a step draws: the camera, the mirrored view, a layer of the shadow pages. An adapter knows the images and constants of a place by its name.
- An **opening** says how a pass at a place starts and ends: what it clears, what it keeps and what a later step still reads.

A step opens a place, splits its draws into runs of one shader where an API needs that, and draws each run with a look. The scene view hands it the program and the table of each material. When a program is missing, for example while a browser compiles it, the step leaves its draws out. A look can have several versions, such as a shorter program for a frame without reflections. The view picks one, and the step does not know.

**A difference between the APIs has a name.** `Traits` in the list of programs says, for example, that an API draws the depth inside the pass of the camera. `Early`, `Capture` and `Blending` say the same kind of thing for a step. Shared code asks for the name and never for the API.

## What an adapter does

Shared code asks an adapter for four things:

- **Facts.** Its limits, its free memory and the programs that are ready.
- **Objects.** Images, buffers, programs and their layouts, made from the shared lists.
- **Order on the graphics card.** Barriers, the queue, frames in flight, a lost device and the window.
- **What only it does.** The adapter fills a `Body` for `frame::record` and a `Screen` for `output::picture`. A `Body` has four parts. `content` is what the camera shows, `effects` the effects with the work planned for them, `hooks` what every API does in its own way, and `own` what only some of them do. The table above `Own` in [frame-steps.hpp](engine/device/passes/frame-steps.hpp) says which API needs which part of it, and why.

Three types carry most of it. Each has to fit a C++ concept, so the compiler names what is missing.

| In the folder of each adapter | What it is for | Its shape |
|---|---|---|
| `EffectContext` in `effects.hpp` | All shared effects run on it | `EffectDevice` in [effects.hpp](engine/device/rhi/effects.hpp) |
| `SceneRecorder` in `draws.hpp` | It writes the draws of the scene | `DrawRecorder` in [draws.hpp](engine/device/rhi/draws.hpp) |
| `SceneView` in `scene-view.hpp` | The steps of a view draw and run effects through it | `SceneView` and `RunsEffects` in [scene-view.hpp](engine/device/passes/scene-view.hpp) |

The technique, the order and the fallback belong in shared code. An adapter says that something is possible, never that it should happen.

### What an adapter still records

- **Clouds over the scene.** The march through them is shared. Each adapter lays the result over its camera.
- **Ray tracing.** Direct3D 12 and Vulkan build and trace their own trees. [rays.hpp](engine/device/passes/rays.hpp) decides technique, quality and order. [ray-trees.hpp](engine/device/passes/ray-trees.hpp) decides which trees a view builds, updates or drops. A browser has none and draws the shared fallback.
- **Upscalers of NVIDIA and AMD.** Their libraries take native objects of Direct3D 12. The [steps around an upscaler](engine/device/passes/upscale.hpp), its [images and changes of size](engine/device/passes/upscale-view.hpp) and [FSR 3.1](engine/device/passes/fsr31.hpp) are shared.
- **Shadow pages on Vulkan.** They can record on a thread of their own. Their steps are the shared ones.
- **Memory and presenting.** Buffers and pictures on the graphics card, the copies of an edit, reading back, and the images of a window.
- **Culling of instances for a game.** [visibility.hpp](engine/device/d3d12/visibility.hpp) is a public helper with one copy in C++ and [one in JavaScript](engine/device/webgpu/visibility.mjs). Vulkan has none.

## Add to a frame

Each list below ends with its tests. [A test](#a-test) says how to write and run them. Every task also needs [the setting](#a-setting-with-its-fallback) that turns it on.

### An effect on the scene

[Contact shadows](engine/device/passes/contact-shadows.hpp) are a good one to copy. They read the depth of the camera, run two programs and leave their result for the surfaces.

1. **Write the effect** as a new header in [passes](engine/device/passes), over the [effect interface](engine/device/rhi/effects.hpp). It makes its own programs, images and tables. It borrows the images of the camera, records its own commands and says which writes a later one reads. Add the file to the owners at the top of [architecture.mjs](tools/architecture.mjs).
2. **Add its shaders** to [CMakeLists.txt](engine/device/CMakeLists.txt) with `engine_shader`, and a function to [stage.cmake](engine/device/stage.cmake) that copies them.
3. **Hold it.** Add one line to the [set of effects](engine/device/passes/effect-set.hpp). If more than its own setting decides whether it exists, say so in [effect-plan.cpp](engine/device/effect-plan.cpp).
4. **Create it in each adapter**, beside the others in its transport. On Vulkan an effect of a view is created in [transport-passes.cpp](engine/device/vulkan/transport-passes.cpp). If it keeps anything between views, add it in each adapter to the lists of `passes::submitted`, `passes::lost` and `passes::released`, which [submission.hpp](engine/device/passes/submission.hpp) explains, and count its memory in `chargeViewStorage`.
5. **Decide when a view needs it** in [view-plan.hpp](engine/device/passes/view-plan.hpp).
6. **Give it a step.** In [frame-order.hpp](engine/device/passes/frame-order.hpp) add its name, its rules with their reasons, and its place in the list. If not every view has it, add it to `Has`. Then add its case to [frame-steps.hpp](engine/device/passes/frame-steps.hpp). The case calls a function in the `-steps.hpp` file that fits, which borrows the images and starts the effect.
7. **Lend what it reads.** The effect asks the view for an image by a name of `Image` in [scene-view.hpp](engine/device/passes/scene-view.hpp). If the name is new, each adapter says which image it is.

No adapter records a command for the effect. If the interface lacks an operation, add it to [effects.hpp](engine/device/rhi/effects.hpp), to all three adapters and to the [stand-in](engine/device/tests/passes/recorded.hpp) that the tests use.

**Tests.** One of its own in [tests/passes](engine/device/tests/passes), its case in [frame-steps-tests.cpp](engine/device/tests/passes/frame-steps-tests.cpp) and [frame-order-tests.cpp](engine/device/tests/passes/frame-order-tests.cpp), its tables in [tables-tests.cpp](engine/device/tests/passes/tables-tests.cpp), and a picture test.

### An effect on the finished picture

[Focus blur](engine/device/passes/focus.hpp) changes the picture, and [outlines](engine/device/passes/outline.hpp) lie over it.

1. Write, hold and create the effect as in steps 1 to 4 above. It needs no step in `frame-order.hpp`.
2. Decide its place in [output.hpp](engine/device/passes/output.hpp). `Composition` holds what the lens and the meter of the exposure see, before the colours are mapped. `Overlays` holds what lies on top. Nothing there changes the next frame.
3. Record it in the same place of `output::picture` in [picture-steps.hpp](engine/device/passes/picture-steps.hpp). If it needs something new from an adapter, add a field to `Screen`.

**Tests.** [output-tests.cpp](engine/device/tests/passes/output-tests.cpp) for the order, [picture-steps-tests.cpp](engine/device/tests/passes/picture-steps-tests.cpp) for what is recorded, one of its own and a picture test.

### A look, a place or a step that draws

- **A look.** Name it in [scene.hpp](engine/device/rhi/scene.hpp). Give it files and state in [scene-programs.cpp](engine/device/scene-programs.cpp), from which every adapter makes the programs, and add new files to the build as for an effect. If one API needs another file or state, add a trait with a name and a reason.
- **A place.** Name it in [scene.hpp](engine/device/rhi/scene.hpp). The scene view of each adapter says which images and constants belong to it.
- **A step that draws.** Write a function over a `SceneView` in the `-steps.hpp` file that fits. Then give it its order and its case, as in step 6 of an effect.

**Tests.** [scene-programs-tests.cpp](engine/device/tests/passes/scene-programs-tests.cpp) for a look. For a step, the test beside its file, on the [stand-in for a scene](engine/device/tests/passes/recorded-scene.hpp).

### A material input or a resource

- **A value of a material**, such as a second roughness. Add it to [material.hpp](engine/render/material.hpp), or to [lobes.hpp](engine/render/lobes.hpp) if it belongs to coat, sheen, glass or hair. [renderer.hpp](engine/render/renderer.hpp) packs it into the `Instance` of a draw. That struct stands in [frame.hpp](engine/render/frame.hpp) and again in [types.slang](engine/device/shaders/types.slang), and both must agree. No adapter changes. The [pack](engine/assets/pack.cpp) and the [material files](engine/materials) need the value too if it can come from a file.
- **A map of a material.** Add its place in [bindings.hpp](engine/render/bindings.hpp) and in the shader. Each adapter binds it in its table of materials.
- **A value that all surfaces read.** Add it to `Constants` in [transport.hpp](engine/device/transport.hpp) and in [constants.slang](engine/device/shaders/constants.slang).
- **An image or a buffer that all surfaces read.** Add a row to [scene-table.hpp](engine/device/passes/scene-table.hpp), declare it in the shader under the same name and bind it by that name in each adapter.

**Tests.** [scene-table.test.mjs](tools/scene-table.test.mjs) compares the list with the shaders and with what each adapter binds. [frame-tests.cpp](engine/render/frame-tests.cpp) covers what a draw carries.

### An image of a view

An effect makes the images that it alone uses. This is about those that the view shares, such as colour, motion, depth and history.

1. Name it in [view-images.hpp](engine/device/passes/view-images.hpp) and describe it in [view-images.cpp](engine/device/view-images.cpp). There it also counts for the memory budget of render targets.
2. Make it with the others in each adapter, and bind it to the place that draws into it.
3. If an effect reads it, name it in `Image` in [scene-view.hpp](engine/device/passes/scene-view.hpp) and lend it.

Targets that exceed the budget are refused before anything is made. When the device refuses a new set of images, the view keeps the old one. A browser learns that only later, so it has [steps of its own](docs/engineering/how-it-works.md#images-of-a-view).

**Tests.** [view-images-tests.cpp](engine/device/tests/passes/view-images-tests.cpp) for the budget and for a change that a device refuses.

### A setting with its fallback

A game reserves a feature once in `Quality` and controls it for each draw in `Effects`. Both are in [pipeline.hpp](engine/device/pipeline.hpp).

1. Add the field, off by default, with a comment on its unit, cost and needs. That comment becomes the [API page](docs/api/pipeline.md).
2. Add its row to [raster-options.def](engine/device/raster-options.def), with what it needs and what it excludes. `validateQuality` in [transport.cpp](engine/device/transport.cpp) refuses wrong values of `Quality`, and `checkProfile` those of `Effects`. The message names the setting and says what to do.
3. Choose the technique in shared code, from what the adapter says it can do: [effect-plan.cpp](engine/device/effect-plan.cpp) when the pipeline is made, [view-plan.hpp](engine/device/passes/view-plan.hpp) for each view. Never ask which API runs.
4. Where the device cannot run it, the nearest technique that runs everywhere draws. Report what drew, and why, in a state that the game can read. `Submission::Picture` in [submission.hpp](engine/device/passes/submission.hpp) carries it from the adapter to `submit`, which publishes it. [`rayShadows()`](engine/device/pipeline.hpp) is an example.
5. If it has shaders of its own, add their group for the npm package to [shader-groups.cmake](packages/raysynapse/native/shader-groups.cmake) and [shaders.ts](packages/raysynapse/src/shaders.ts).
6. Write its guide with a row in the [feature matrix](tools/features.mjs) and one in the [map](docs/map.mjs), then refresh the generated files:

   ```sh
   node tools/raster-options.mjs --write
   node tools/features.mjs --write
   node tools/digest.mjs
   node packages/raysynapse/generate.mjs
   node packages/raysynapse/build.mjs --api
   ```

**Tests.** [raster-options-tests.cpp](engine/device/raster-options-tests.cpp) for the pairs, [effect-plan-tests.cpp](engine/device/tests/passes/effect-plan-tests.cpp) for each ability that is missing, and a picture test with the setting off, on and off again. Force the fallback on a device that could do better.

### A public call

Extend an existing call before you add one. A new one is declared in [pipeline.hpp](engine/device/pipeline.hpp) with its units, its defaults, how long it borrows and what it throws.

- **It asks nothing of the graphics card.** Its body goes into [transport.cpp](engine/device/transport.cpp) or [view.cpp](engine/device/view.cpp).
- **It asks the graphics card.** Its body goes into [pipeline-calls.hpp](engine/device/pipeline-calls.hpp), once for all APIs. The top of that file lists what the `Pipeline::Impl` of each adapter answers. Add to that list if you must.

Then run `node tools/digest.mjs`, and decide in [bindings.mjs](packages/raysynapse/bindings.mjs) what TypeScript does with the call.

**Tests.** The [architecture test](tools/architecture.test.mjs) refuses a second body of the same call. `node --test "packages/raysynapse/*.test.mjs"` names a call without a decision.

### Something that only one API can do

1. **Name the ability**, not the API. The adapter reports it as a fact, such as a field of `Abilities` in [effect-plan.hpp](engine/device/passes/effect-plan.hpp) or a trait. Shared code decides when to use it and what draws without it.
2. **Record it in the adapter.** In a frame it goes into a hook of `Own` in [frame-steps.hpp](engine/device/passes/frame-steps.hpp), or of `Screen` in [picture-steps.hpp](engine/device/passes/picture-steps.hpp). Give the hook a default that does nothing, so the other adapters stay as they are.
3. **Register it.** The [native register](tools/architecture-native.json) lists the calls of a graphics API by file and function. The architecture test prints what is missing. If it prints `-Dispatch +Dispatch*2`, there are two such calls now, so ask first whether the second belongs in shared code. `ref.` marks a function taken by its name, `pfn.` a call through a pointer and `@file` code outside a function. A new file also needs a place in the [native groups](tools/architecture-groups.json).

**Tests.** The ability present, missing and forced off. Then the picture against that of the fallback.

### Another graphics API

Work in this order. A `Device` draws after the third step. Compare the [picture tests](#a-test) with the other APIs before you add anything that is only for this one.

1. **Its own ground.** A folder in [engine/device](engine/device) with the device, memory, queue, frames in flight and window. Name it in `backends` in [architecture.mjs](tools/architecture.mjs), and give each file a place in the [native groups](tools/architecture-groups.json).
2. **An `EffectContext`.** All shared effects then work.
3. **A `SceneRecorder`**, and the answers that [forward-device.hpp](engine/device/passes/forward-device.hpp) asks for at its top.
4. **Objects from the lists.** The [programs of the scene](engine/device/passes/scene-programs.hpp) with the `Traits` of this API from a header like [scene-traits.hpp](engine/device/vulkan/scene-traits.hpp), so that a test lists its programs too, their [layouts](engine/device/passes/scene-table.hpp) and the [images of a view](engine/device/passes/view-images.hpp).
5. **A `SceneView`**, and one for shadows in the shape `DrawsPages` of [page-steps.hpp](engine/device/passes/page-steps.hpp).
6. **A name in the [order of the steps](engine/device/passes/frame-order.hpp).** Add it to the rules that hold for some APIs alone.
7. **`encodeView`.** Plan the view. Fill the four parts of a `Body` and call `frame::record`, then fill a `Screen` and call `output::picture`, and send the commands. Start without `own`.
8. **The public calls.** Answer what [pipeline-calls.hpp](engine/device/pipeline-calls.hpp) lists at its top.

### A test

| What it shows | Where it goes | What it needs |
|---|---|---|
| The order and content of what is recorded | `<name>-tests.cpp` in [tests/passes](engine/device/tests/passes). Name it in both lists of [engine/CMakeLists.txt](engine/CMakeLists.txt): the one that makes `engine-<name>-schedule-tests` and the one that runs them | A processor |
| The picture on each API | `engine/device/tests/<name>/main.cpp`. Register it with `_engine_compare_program` and its `engine_stage_*` calls in [CMakeLists.txt](engine/device/CMakeLists.txt), its name in [vulkan-run.mjs](tests/vulkan-run.mjs) and its check in [vulkan-images.mjs](tests/vulkan-images.mjs) | A graphics card |
| A rule about the source | [tools](tools), as `<name>.test.mjs` | Node |

The first kind runs on stand-ins. The [one for the graphics card](engine/device/tests/passes/recorded.hpp) refuses what a real card shows only as a wrong picture: a missing order, a read of something unwritten, or a resource that goes away too early. The ones for [a scene](engine/device/tests/passes/recorded-scene.hpp) and [a view](engine/device/tests/passes/recorded-view.hpp) keep every pass and every draw.

```sh
cmake -S . -B out/core -G Ninja -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build out/core --target engine-frame-steps-schedule-tests
ctest --test-dir out/core -R engine-frame-steps --output-on-failure
node --test tools/architecture.test.mjs tools/boundary.test.mjs
```

A picture test builds for all three APIs from one source, also the older ones in `engine/device/vulkan`. [Compare the pictures](CONTRIBUTING.md#compare-pictures-between-the-apis) has the commands. Before you hand in a change, run `pnpm lint` and `make check`.

## Rules for every change

The **architecture test** is [architecture.test.mjs](tools/architecture.test.mjs). It reads the source, needs no graphics card and runs in CI.

### ARC-01 · Dependencies and API

A layer uses only what [the table](#the-layers) allows, and a public header includes nothing that the SDK leaves out.

**Why.** A game can use the processor part alone or an installed SDK. Neither may ask for a graphics API, a shader compiler, Node or files of ours that the game never chose.

- Include a private header from a source file, never from an installed one. [install.cmake](engine/cmake/install.cmake) lists what the SDK leaves out.
- Optional modules stay optional. Game assets, tools and test files stay outside what a game links.

**Checked by** the architecture test, which follows the includes, the [boundary test](tools/boundary.test.mjs) and the [installed SDK](packaging/test.cmake), which is moved and then used by a fresh project.

### ARC-02 · One decision per feature

When a feature runs, in which order, what it binds, how often it dispatches and what replaces it is written once, in shared code.

**Why.** Three copies of a decision drift apart, and a repair reaches one of them.

- An effect that uses existing operations needs no new command in an adapter. A missing operation becomes one entry of the interface with a test, for all adapters.
- Shared code asks for an ability. It never asks which API or platform is built, for the name of a game or for a preferred graphics card.
- Only the common path in [transport.cpp](engine/device/transport.cpp) and [view.cpp](engine/device/view.cpp) publishes the results of a view.
- A browser module that runs without the engine takes its table of dispatches from the C++ schedule. The [particle and visibility check](tools/particle-batch/schedules.cpp) compares both.

**Checked by** the architecture test. It finds a file without an owner, a second copy, a build switch such as `ENGINE_VULKAN` in shared code, and results published elsewhere. It does not see a comparison like `if (api == vulkan)`, so a reviewer has to refuse that. The way out is a [trait or a hook](#something-that-only-one-api-can-do).

### ARC-03 · Declare what a pass does

Before a pass records, it says which parts of which images and buffers it reads and writes, and what a later pass still needs.

**Why.** A missing order shows on some graphics cards only, and often in some frames only.

- Say so for history, readback, presenting and the callback of a game too, even if no later pass reads the result.
- Two names can stand for the same memory. Check the memory, not the name. After a write, the content is another version.
- Refuse a cycle, a stale or missing input and a read of something unwritten before any work reaches the queue.
- The declaration says what must hold. The adapter chooses the barriers and encoder scopes for it.
- Keep repeated work that reads different data. Glass, for example, can need a second copy of the scene.

**Checked by** the [order of the steps](engine/device/passes/frame-order.hpp), which does not compile when it breaks a rule, the [stand-in](engine/device/tests/passes/recorded.hpp) and the [graph tests](engine/device/tests/graph/tests.cpp).

### ARC-04 · Own every lifetime

Every image, buffer and handle has one owner, and it stays until the last frame that reads it is done.

**Why.** The graphics card works frames behind the processor. A resource that goes too early crashes or shows the wrong picture, and only sometimes.

- Refuse a handle that is stale or belongs to another device. Borrow only for the time that the comment of the call states.
- Four events are different: the queue accepts the commands, the view counts, the window shows it, the card finishes. Only the last one frees memory. A frame that shows no picture can still have sent work.
- Where it is unknown whether the queue took the work, keep all that it reads and refuse new work until the device or the pipeline is made again.
- What an effect prepared for the next view counts after `passes::submitted`. After `passes::lost` it is given up and recorded again.
- A simulation keeps its time and its state apart from the camera. When the queue takes only a part of the work, only the state of that part counts. Test it paused, hidden and resumed.
- An edit of the scene makes everything that can be refused before it changes what a frame reads. A refused edit leaves the last scene. [scene-data.hpp](engine/device/passes/scene-data.hpp) has the three steps.
- A thread or a callback owns what it reads later. Join a thread on every way out, and let no late callback reach something that is gone.

**Checked by** the [stand-in](engine/device/tests/passes/recorded.hpp), the [storage tests](engine/device/tests/rhi/storage-tests.cpp) and the [fault tests](engine/device/tests/faults/faults.cpp), which refuse, delay or lose one native call at a time.

### ARC-05 · Portable operations and exceptions

A feature works on all three APIs where it applies. Native code and the libraries of a vendor stay in the adapters.

**Why.** One build of a game runs everywhere, and a player must never meet a black frame or a silent downgrade.

- Ask the device for its limits, formats and sample counts, and keep the lowest device that works today. When a choice falls back, report the technique and the reason. When a game requires what is missing, refuse with a message that says what to do.
- A browser uses WebGPU only. Check for it before the game downloads.
- A game can borrow native handles for one declared operation, as [`LastPass`](engine/device/last-pass.hpp) does. The contract states what is borrowed, for how long, which calls are allowed and in which state it comes back. Do not widen it in passing.
- The [native register](tools/architecture-native.json) and [groups](tools/architecture-groups.json) list what an adapter calls and why. Entries for calls that are gone go too.

**Checked by** the architecture test. A change that adds a call also writes its own line, so CI lists every new one for the reviewer. The check counts places in the source, not commands on a device.

### ARC-06 · Program and data contracts

What a shader reads and what the engine binds agree in place, type, size and format.

**Why.** Neither compiler sees the other side. A wrong image of the right kind draws without a complaint.

- When a shared shader changes, check DXIL, SPIR-V and WGSL, with every optional program that includes it.
- Keep the layout of shaders and assets that games already have. A change needs a version and a way to move over.
- Cover a cold start, a program that fails to compile and the frame after it. Base an optimization on the compiled program and on a measurement in a player.

**Checked by** the [scene table](tools/scene-table.test.mjs), [staging](tools/staging.test.mjs) and [binding](tools/transport-bindings.test.mjs) tests, and by size checks beside the C++ structs.

### ARC-07 · Test the behaviour

Every change shows an ordinary case, a refusal or failure, and the recovery from it.

**Why.** Most faults of a renderer appear at the edges: the first frame, a resize, an empty scene, the frame after an error.

- Use two inputs that really differ, and an empty or disabled case. A test states the order and the counts that it expects. It never takes them from the code that it tests.
- Compare each changed path with a matching run without the change, on hardware. Record the graphics card, the settings and what was not tested. A skipped check stays open.
- Limits for picture, time and memory stay fixed while you work. Explain every change in the number of passes.

**Checked by** the tests that come with the change, [pictures compared between the APIs](CONTRIBUTING.md#compare-pictures-between-the-apis) and [qualification](docs/qualification.md).

### ARC-08 · Change the contract openly

Whoever changes a rule or a boundary writes down why, and changes the documents and checks with it.

**Why.** A rule that code and checks no longer follow misleads everybody after you.

- Record the old limit, the problem, the alternatives, the effect on games, the proof and the way back in a short engineering decision under `docs/engineering`.
- Change this page, the guide, the example, the tests and the exported headers in the same change. Ask somebody else to review it. Decisions of the owner stay until the owner changes them.
- An exception goes into the [exception register](tools/architecture-exceptions.json) by exact file, symbol and operation, with owner, reason, safety, test and a date or event to look again. Never exempt a folder or widen an old entry. Remove it when its reason is gone.

**Checked by** the architecture test and by CI, which compares the exceptions with the accepted ones.

### What a source check cannot see

A command that moves into a loop, a second call of a registered helper, a shared step that asks for an API by its name, or an adapter that makes a decision again in its own words passes every check above. Look for these in review:

| Rules | Look at |
|---|---|
| ARC-01, ARC-08 | The libraries that a target really links, and a fresh project on an installed and moved SDK |
| ARC-02, ARC-03 | The commands that a device received. The [hardware checks](tools/staging/hardware/README.md) show how to print them beside a plan |
| ARC-04, ARC-05 | A panel of a game that fails, and the frame after it, on [D3D12](examples/kit-check/refusals.cpp), [Vulkan](engine/device/vulkan/output-tests.cpp) and [WebGPU](examples/kit-check/main.cpp) |
| ARC-06, ARC-07 | The compiled programs, and the change in a moving game |

A reviewer should be able to answer: Where does the decision live? What is borrowed, and for how long? What survives a skipped frame? What draws on a weaker device? Which test fails if somebody makes this decision a second time?

## Special paths

[How the features work](docs/engineering/how-it-works.md#resource-lifetime-and-command-order) explains each of these further.

- **Fields.** A game can keep records on the graphics card and step them with [programs of its own](engine/device/README.md#program-a-field). Start at [field-simulation.hpp](engine/device/passes/field-simulation.hpp). [field-order.hpp](engine/device/passes/field-order.hpp) refuses an order that the game has not declared in full, and the [field tests](engine/device/tests/passes/field-tests.cpp) cover pause, reset and lost work.
- **The render graph.** [plan.hpp](engine/device/graph/plan.hpp) checks a batch of passes as a whole. Fields go through it. An effect orders its own steps, and a test can compare them with a plan, as [the one for focus blur](engine/device/tests/graph/focus.cpp) does.
- **A draw without the renderer.** The [hardware checks](tools/staging/hardware/README.md) draw a triangle through the effect interface alone. Use them to see whether a fault lies in an adapter or above it.
- **Time markers.** [pass-markers.hpp](engine/device/pass-markers.hpp) numbers the measured parts of a frame. A label is for people and never identifies a measurement.
