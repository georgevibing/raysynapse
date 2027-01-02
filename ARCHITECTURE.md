# RaySynapse architecture

RaySynapse draws scenes that a game owns, with Direct3D 12, Vulkan or WebGPU. This page says what the renderer is made of, how a frame is made and where a change belongs.

**Shared code decides what a frame does and in which order. An adapter for each graphics API turns that into commands.** So a new effect is written once, not three times.

New here? Read once down to [Add to a frame](#add-to-a-frame). For a change, start at [the table of tasks](#find-the-place-for-a-change). The [rules](#rules-for-every-change) hold for every change.

## The layers

A game stands above this table. It owns the window, the loop, the content and the look, and it calls the public headers.

| Layer | Folder | What it does | May use |
|---|---|---|---|
| Preparation | [raysynapse/render](raysynapse/render), [raysynapse/world](raysynapse/world) | The scene, cameras, culling and lists of draws. It runs on the processor and needs GLM alone | Itself |
| Public calls and policy | The files directly in [raysynapse/device](raysynapse/device), and [upscaling](raysynapse/device/upscaling) | [`Device`](raysynapse/device/device.hpp), [`Pipeline`](raysynapse/device/pipeline.hpp), their settings and limits, and what draws where a device cannot run a setting | Preparation and [materials](raysynapse/materials). A `.cpp` file may also use `passes`, `graph` and `rhi`. A header may not |
| Shared passes | [raysynapse/device/passes](raysynapse/device/passes) | The order of a frame, its steps, and every effect | Preparation, policy, graph and hardware interface |
| Render graph | [raysynapse/device/graph](raysynapse/device/graph) | Checks a batch of passes, such as those of a field. An effect orders its own steps | Hardware interface |
| Hardware interface | [raysynapse/device/rhi](raysynapse/device/rhi) | The words for images, buffers, programs, draws and order. It knows no scene and no setting | Itself |
| Adapters | [d3d12](raysynapse/device/d3d12), [vulkan](raysynapse/device/vulkan), [webgpu](raysynapse/device/webgpu) | The commands, memory, queue and window of one graphics API | Every layer above, never another adapter |

Shared passes are templates over an adapter. They never include one, and a call through the interface costs nothing extra in a frame.

The programs of the graphics card are in [shaders](raysynapse/device/shaders), one Slang source for all three APIs. [CMakeLists.txt](raysynapse/device/CMakeLists.txt) lists them, [compile.cmake](raysynapse/device/compile.cmake) builds them, and [stage.cmake](raysynapse/device/stage.cmake) copies the ones that a game asks for. The other folders of `raysynapse/` are [optional modules](raysynapse/README.md#choose-modules), such as sound and physics. They never call a graphics API.

**Whose file is it?** The list at the top of [architecture.mjs](tools/architecture.mjs) names an owner for each file in `passes`. The [native groups](tools/architecture-groups.json) say for each file of an adapter why it is there, which shared code decides for it and what tests it.

## What a build needs

The renderer and the work around it have five kinds of dependencies. A project needs only the rows that it uses, and no other row may depend on the last one.

| Kind | Examples | Who needs it |
|---|---|---|
| The renderer and its SDK | A C++23 compiler, CMake and GLM | Every game. [raysynapse/render](raysynapse/render) needs nothing else |
| A graphics API and its shaders | The Windows SDK, Vulkan or Emscripten, and Slang. A browser build also takes Node | A game that draws. The finished game and the SDK hold compiled programs |
| Optional modules for play | Jolt in [physics](docs/physics.md), the sound readers, the upscalers of vendors. Also a small network that runs in a game, such as the [reader of mouth shapes](docs/speech.md) | A game that links the module |
| Tools of the starter, the examples and contributors | Node, pnpm, Blender, Python for Conan and for the assets of an example | Anyone who builds the starter or an example, or changes the renderer |
| Offline authoring | PyTorch, CUDA, motion models, data sets, training and evaluation | No build, test, package or player. It has [a repository of its own](https://github.com/georgevibing/raysynapse-authoring/blob/f52516240edf0ded955fde2ea7125e116af61d77/ARCHITECTURE.md) |

**Only finished data comes from offline authoring.** It is checked in as source, such as [mouth-weights.inc](raysynapse/sound/mouth-weights.inc) or the [clips of a character](examples/game/clerk-motion.md), and the code that reads it stays here. No build, test or script fetches that repository, and there is no submodule.

- Bring new data in by hand, with the tests of the code that reads it. Name the commit of the authoring repository in the message. The [record](https://github.com/georgevibing/raysynapse-authoring/blob/f52516240edf0ded955fde2ea7125e116af61d77/ARCHITECTURE.md#records) there names the commit here.
- Credit what it was trained on in [NOTICES.md](NOTICES.md), and in a file that every package with the data carries, as [speech.txt](raysynapse/sound/third-party/speech.txt) does.
- A script that builds the assets of an example stays beside the example. So does a Blender script that fits movement to a rig.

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
| Train a network, or make data with a model | [What a build needs](#what-a-build-needs) |
| Test a change | [A test](#a-test) |
| Find out why a frame crashes, looks wrong or stops the graphics card | [Find a fault](#find-a-fault) |

## How a frame is drawn

A game draws the window or a render target. Each such picture is a **view**. The window is **slot** 0, render target `i` is slot `1 + i`, and an effect keeps its images and tables by slot. `run` in [pipeline.hpp](raysynapse/device/pipeline.hpp) takes a view through four stages:

1. **Prepare.** `prepareView` in [view.cpp](raysynapse/device/view.cpp) checks the request and settles its size, its light and its **history**, which is what it may take from the frames before. The renderer in [raysynapse/render](raysynapse/render/renderer.hpp) then chooses the draws. The result is a **packet**: the camera, the draws, the lights and all else that this one view shows.
2. **Plan.** `submitView` calls `submit`, and that calls `encodeView` of the adapter. It hands the facts of its API to `view::prepare` in [view-plan.hpp](raysynapse/device/passes/view-plan.hpp), which decides once what the view needs and finishes its constants, before the first command.
3. **Record.** `encodeView` goes on with `frame::record` in [frame-steps.hpp](raysynapse/device/passes/frame-steps.hpp), which walks the steps from the sky to the finished scene. `output::picture` in [picture-steps.hpp](raysynapse/device/passes/picture-steps.hpp) makes the picture from it. Then the adapter sends the commands to the queue.
4. **Accept.** `submit` in [transport.cpp](raysynapse/device/transport.cpp) then publishes which techniques drew, and `acceptView` in `view.cpp` makes this view the past of the next one. A view that was not submitted changes neither.

`encodeView` stands in the transport of [Direct3D 12](raysynapse/device/d3d12/transport.cpp), [Vulkan](raysynapse/device/vulkan/transport.cpp) and [WebGPU](raysynapse/device/webgpu/transport.cpp). On Vulkan it goes on in [transport-passes.cpp](raysynapse/device/vulkan/transport-passes.cpp).

**A step is a place in the order of a frame. An effect is what a step runs**, with programs, images and tables of its own. A **table** is a set of images and buffers that a program gets together. The adapter owns the images of the view and **lends** them: an effect uses one during its step and then gives it back.

The order is one list in [frame-order.hpp](raysynapse/device/passes/frame-order.hpp), with a reason for each rule that binds it. An order that breaks a rule does not compile. In the table, a `-steps.hpp` file says what a step reads and what it draws or starts. The other files are the effects.

| Steps, in their order | What they make | Where they are written |
|---|---|---|
| `sky` | The light of the sky and its clouds | [world-steps.hpp](raysynapse/device/passes/world-steps.hpp), [open-sky.hpp](raysynapse/device/passes/open-sky.hpp) |
| `lights`, `smoke` | The list of lamps, and the simulation of fire and smoke, which also sets the lamps of its fires | [effect-steps.hpp](raysynapse/device/passes/effect-steps.hpp), [light-buffer.hpp](raysynapse/device/passes/light-buffer.hpp), [smoke.hpp](raysynapse/device/passes/smoke.hpp) |
| `pose`, `trees` | Skinned and bent vertices, and the search trees that rays need | `world-steps.hpp`, [skinning.hpp](raysynapse/device/passes/skinning.hpp), [bend.hpp](raysynapse/device/passes/bend.hpp), [ray-trees.hpp](raysynapse/device/passes/ray-trees.hpp) |
| `bounce` | Light that comes off surfaces | `effect-steps.hpp`, [diffuse-light.hpp](raysynapse/device/passes/diffuse-light.hpp) |
| `pages`, `sun` | Shadow maps, kept in **pages**, and the **sun map**: what the sun hits, as a source of bounce light | [page-steps.hpp](raysynapse/device/passes/page-steps.hpp), [scene-steps.hpp](raysynapse/device/passes/scene-steps.hpp) |
| `air` | Mist, wet ground and what keeps rain away | `world-steps.hpp`, [air-volume.hpp](raysynapse/device/passes/air-volume.hpp), [falling.hpp](raysynapse/device/passes/falling.hpp) |
| `fog`, `smokeLight` | Fog, and the light on smoke | `effect-steps.hpp`, [fog-volume.hpp](raysynapse/device/passes/fog-volume.hpp), `smoke.hpp` |
| `clusters` | The pieces of virtual geometry that the camera needs | `effect-steps.hpp`, [clusters.hpp](raysynapse/device/passes/clusters.hpp) |
| `visibility` | A first depth, and what it hides | [depth-steps.hpp](raysynapse/device/passes/depth-steps.hpp), [depth-pyramid.hpp](raysynapse/device/passes/depth-pyramid.hpp), [hidden-objects.hpp](raysynapse/device/passes/hidden-objects.hpp) |
| `surfaces`, `reflections` | The mirrored view, and a **capture**: the surfaces that reflect, without their light. Then the trace that starts there | [capture-steps.hpp](raysynapse/device/passes/capture-steps.hpp), [reflection-trace.hpp](raysynapse/device/passes/reflection-trace.hpp) |
| `depth` | The depth of the camera, unless an earlier step has already drawn all of it | `scene-steps.hpp` |
| `contacts`, `rays`, `points`, `ambient` | Contact shadows, traced shadows, light at fewer points than pixels, and occlusion | `depth-steps.hpp`, [contact-shadows.hpp](raysynapse/device/passes/contact-shadows.hpp), [rays.hpp](raysynapse/device/passes/rays.hpp), [light-points.hpp](raysynapse/device/passes/light-points.hpp), [ambient-occlusion.hpp](raysynapse/device/passes/ambient-occlusion.hpp) |
| `opaque`, `skin` | The solid surfaces and the sky behind them, then the light that spreads in skin | `scene-steps.hpp`, [scatter.hpp](raysynapse/device/passes/scatter.hpp) |
| `snapshot` | For an upscaler: a copy of the picture before clouds and glass | [upscale-view.hpp](raysynapse/device/passes/upscale-view.hpp) |
| `clouds`, `front` | Clouds, then glass, blended surfaces and smoke from far to near | [front-steps.hpp](raysynapse/device/passes/front-steps.hpp), `open-sky.hpp`, [transparency.hpp](raysynapse/device/passes/transparency.hpp), [smoke-layer.hpp](raysynapse/device/passes/smoke-layer.hpp) |
| `masks` | For an upscaler: what the last two steps have covered | `upscale-view.hpp` |
| `nextAmbient` | Occlusion for the next view, where this one could not have its own | `depth-steps.hpp`, `ambient-occlusion.hpp` |

A step without work records nothing. What a game has edited is copied before the first step. Vulkan usually runs `surfaces` and `reflections` before `visibility`, and the comments in the order say why.

**What a step can read depends on its place.** These are the names of `Image` in [scene-view.hpp](raysynapse/device/passes/scene-view.hpp):

| After | There is |
|---|---|
| The start | `history`, the last picture of this view |
| `sky` | `sky`, `clouds` and `clearSky`, in a game with an open sky |
| `lights` | `light`, a buffer that starts with the lamps. Later steps, such as bounce light and contact shadows, write behind them |
| `pages`, `sun` | `pages`, `pageTable` and `sunNormals` |
| `air`, `fog` | `air`, a volume with the fog. There is no picture yet |
| `visibility` or `depth` | `depth`, but only in a view where something reads it before `opaque` |
| `opaque` | `colour`, `motion` and `depth` of the solid surfaces. After `front` the clouds, glass and smoke are in the colour too |

**The finished scene becomes a picture** in the order that [output.hpp](raysynapse/device/passes/output.hpp) sets:

1. The [resolve](raysynapse/device/passes/resolve.hpp), the [resolve of a game](raysynapse/device/passes/host-resolve.hpp) or an upscaler joins the scene with the frames before it.
2. Strips thinner than a pixel, such as wires, drops of rain and the [blur of a lens](raysynapse/device/passes/focus.hpp) follow.
3. The [display](raysynapse/device/passes/display.hpp) step sets the exposure, adds [bloom](raysynapse/device/passes/bloom.hpp) and maps the colours. Where nothing needs the picture before that, the **linear picture**, the resolve does this itself.
4. [Outlines](raysynapse/device/passes/outline.hpp), [debug shapes](raysynapse/device/passes/debug-draw.hpp), the [HUD](raysynapse/device/passes/hud.hpp) and the [last pass](raysynapse/device/last-pass.hpp) of the game go on top.

A `Device`, the simpler public call without this pipeline, has [a frame of its own](raysynapse/device/passes/forward-device.hpp): checks, culling, one pass and the HUD.

## How the scene is drawn

Several steps draw surfaces of the scene. Four words connect them, the first three from [scene.hpp](raysynapse/device/rhi/scene.hpp):

- A **look** is what a step wants of a surface: its depth alone, its light, or its shape in a shadow page. Each look has programs of its own for every shader.
- A **place** is where a step draws: the camera, the mirrored view, a layer of the shadow pages. An adapter knows the images and constants of a place by its name.
- An **opening** says how a pass at a place starts and ends: what it clears, what it keeps and what a later step still reads.
- A **scene view** is how a step reaches the adapter. It opens a place, finds the programs and lends the images.

The steps share these parts of [passes](raysynapse/device/passes), and an adapter adds only what its API needs.

| Question | Where it is answered | What an adapter adds |
|---|---|---|
| What draws where? | `scene-steps.hpp` for solid surfaces, `capture-steps.hpp` for reflections, `front-steps.hpp` for glass, blended surfaces and thin parts, `page-steps.hpp` for shadow pages and outlined shapes | A scene view |
| Which draws become one command? | [scene-draws.hpp](raysynapse/device/passes/scene-draws.hpp) | A `SceneRecorder`, which writes the commands |
| Which programs are there, and with which fixed state? | [scene-programs.hpp](raysynapse/device/passes/scene-programs.hpp), with the rules in [scene-programs.cpp](raysynapse/device/scene-programs.cpp) | One object of its API for each entry |
| What do these programs read? | [scene-table.hpp](raysynapse/device/passes/scene-table.hpp) | A layout made from the list, and a resource bound to each name |
| Which images does the view draw into? | [view-images.hpp](raysynapse/device/passes/view-images.hpp) | The images, and how much memory is free |

A step opens a place, splits its draws into runs of one shader where an API needs that, and draws each run with a look. The scene view hands it the program and the table of each material. While a browser compiles a program, another look draws these surfaces or the page waits for it. If a driver refuses a program, a fuller one draws. Where there is none, `record` of `scene-draws.hpp` leaves the surface out. `programState()` counts all three.

**A difference between the APIs has a name.** That is a **trait**. `Traits` in `scene-programs.hpp` says, for example, that an API draws the depth inside the pass of the camera. `Early` in `scene-steps.hpp`, `Capture` in `capture-steps.hpp` and `Blending` in `front-steps.hpp` do the same for a step.

## What an adapter does

Shared code asks an adapter for four things:

- **Facts**: its limits, its free memory and the programs that are ready.
- **Objects** from the shared lists: images, buffers, programs and their layouts.
- **Order on the graphics card**: barriers, the queue, frames in flight, a lost device and the window.
- **What only it does.** It fills a `Body` for `frame::record` and a `Screen` for `output::picture`. Both hold hooks. A **hook** is a function of the adapter that shared code calls at a fixed point.

A `Body` has four parts:

- `content` is what the camera shows, such as the packet and the plan of the view.
- `effects` are the effects with the work planned for them, such as the fires that burn.
- `hooks` are the functions that every API gives, such as the one for the sky behind the surfaces.
- `own` are those that only some give, such as the one for rays. The table above `Own` in `frame-steps.hpp` says which API needs what, and why.

Three types carry most of it. Each has to fit a C++ concept, so the compiler names what is missing.

| In the folder of each adapter | What it is for | Its shape |
|---|---|---|
| `EffectContext` in `effects.hpp` | All shared effects run on it | `EffectDevice` in [effects.hpp](raysynapse/device/rhi/effects.hpp) |
| `SceneRecorder` in `draws.hpp` | It writes the draws of the scene | `DrawRecorder` in [draws.hpp](raysynapse/device/rhi/draws.hpp) |
| `SceneView` in `scene-view.hpp` | The steps of a view draw and run effects through it | `SceneView` and `RunsEffects` in the shared `scene-view.hpp` |

The technique, the order and the fallback belong in shared code. An adapter says that something is possible, never that it should happen.

### Where an adapter answers

The scene view knows no image by its name. Its answers are short functions that the adapter writes where it records a view: in `record` of the transport of Direct3D 12 and of WebGPU, and in `render` of `transport-passes.cpp` on Vulkan.

| Shared code asks | The answer in these files |
|---|---|
| Which image is this name of `Image`? | `lend`, just above the scene view |
| Which images and constants has this place? | The first function that `sceneView` gets. For shadow pages it is `pageView`, on Vulkan `Pages::Layers` in [pages.cpp](raysynapse/device/vulkan/pages.cpp) |
| Which program draws this look? | The second function that `sceneView` gets. On Vulkan `State::place` also names the render pass of each look |
| What does this material bind? | `surface` in `scene-view.hpp` of the adapter, on Direct3D 12 through `fill` in the transport |
| Has this view lamps, bounce light, shadow pages, a sun map? | `Has` in `frame-order.hpp` lists the steps that a view can lack. The adapter fills these four where it makes the `Body`. Shared code fills the rest from the plan and the camera |
| The commands are sent. What counts now? | `passes::submitted`. Direct3D 12 and WebGPU call it twice. Name an effect that prepares the scene in the first call, because that work counts even without a picture, and any other in the second. One that has to know more than the number of the submission gets a call of its own beside these, as `occlusion.submitted` is |
| They were not sent. What is given up? | `passes::lost`, for effects that change what they keep while they record. Direct3D 12 calls it in `giveUp`, Vulkan in the next view. On WebGPU name your effect among the arguments of `weatherRecording`, which calls it when the view ends unsent. An abandoned list changes no image, so an effect only puts back what it noted, as `lost` in `open-sky.hpp` does |
| A view gets other images. What is let go? | `passes::releaseView` in `effect-set.hpp`. Each adapter calls it for a target and adds what it keeps beside the set. For the window Vulkan calls it too, Direct3D 12 calls `passes::released` in `resize` and `unbindWindow` with names of its own, and WebGPU calls nothing. So an effect with images of the size of the view compares the size itself, as `reserve` in the shared `scatter.hpp` does |
| The game has edited the scene. Who kept something of the old one? | The function that calls `skins.edited`: `edit` on Direct3D 12 and Vulkan, `replaceScene` on WebGPU. `levelsOnly` means that streaming replaced images and nothing else. An effect with a table on an image of the scene has to hear of that too, so its call stands outside that condition, as the one of the HUD does |
| The light buffer has grown. Who holds the old one? | `reserveLight` on Direct3D 12 names each effect with a table on it. The others notice by themselves |
| How much memory do the effects of a view take? | `chargeViewStorage`. `rasterStorage` in the shared `transport.cpp` calls it only for the settings in its last condition, so add yours there. It counts the images of a view by hand |

[submission.hpp](raysynapse/device/passes/submission.hpp) explains the three calls in `passes`.

### What an adapter still records

- **Clouds over the scene.** The march through them is shared. Each adapter lays the result over its camera.
- **Ray tracing.** Direct3D 12 and Vulkan build and trace their own trees. `rays.hpp` decides technique, quality, order and the memory for new trees, and `ray-trees.hpp` which trees a view builds, updates or drops. A browser has none and draws the shared fallback.
- **Upscalers of NVIDIA and AMD.** Their libraries take native objects of Direct3D 12. The [steps around an upscaler](raysynapse/device/passes/upscale.hpp), its images and [FSR 3.1](raysynapse/device/passes/fsr31.hpp) are shared.
- **Memory and presenting**, with the copies of an edit and reading back.
- **Culling of instances for a game**, a public helper for [Direct3D 12](raysynapse/device/d3d12/visibility.hpp) and [JavaScript](raysynapse/device/webgpu/visibility.mjs).

## Add to a frame

Each list below ends with its tests. Those without a link are in [tests/passes](raysynapse/device/tests/passes), and [A test](#a-test) says how to write and run them. Every task also needs [the setting](#a-setting-with-its-fallback) that turns it on. To change an effect that is there, edit its header in `passes` and its shader. No adapter changes.

### An effect on the scene

Contact shadows, in `contact-shadows.hpp`, are a good one to copy. They read the depth of the camera, run two programs and leave their result for the surfaces.

1. **Write the effect** as a new header in [passes](raysynapse/device/passes), over the [effect interface](raysynapse/device/rhi/effects.hpp). It makes its own programs, images, tables and commands. Three calls of its recorder declare the order: `borrow` takes a lent image, `give` returns it, and `order` says which of its own writes a later program reads. Add the file to the owners at the top of `architecture.mjs`.
2. **Add its shaders** to `CMakeLists.txt` with `raysynapse_shader`, and a function `raysynapse_stage_<name>` to `stage.cmake` that copies them. The [check of an installed SDK](raysynapse/device/tests/installed/CMakeLists.txt) calls that function too.
3. **Hold it.** Add one line to the [set of effects](raysynapse/device/passes/effect-set.hpp): to `SceneEffects` if it has to stay when a game changes the `RasterProfile`, as skinning and culling do, otherwise to `ViewEffects`, even if all views share its result, as with bounce light. If more than its own setting decides whether it exists, say so in [effect-plan.cpp](raysynapse/device/effect-plan.cpp).
4. **Create it in each adapter**, beside the others of its group in the transport. On Vulkan `ViewEffects` are created in `transport-passes.cpp`, and the display and the blur of a lens in [output.cpp](raysynapse/device/vulkan/output.cpp).
5. **Say what it keeps.** If something in it lasts from one view to the next, each adapter has to tell it when a view was sent, lost or changed, and when the scene was edited. If it holds memory for each view, that has to be counted. [Where an adapter answers](#where-an-adapter-answers) names the places.
6. **Decide when a view needs it** in `view-plan.hpp`.
7. **Give it a step.** In `frame-order.hpp` add its name, its rules with their reasons, and its place in the list. If not every view has it, add it to `Has` and fill that. Then add its case to `frame-steps.hpp`. The case calls a function in the `-steps.hpp` file that fits, which borrows the images and starts the effect. Three things need care:
   - **Before `opaque`, with the depth.** The depth exists only if `prepass` in [mixed.hpp](raysynapse/device/passes/mixed.hpp) counts your effect. Give it a `Reader` there and record it through `sample`, as light points do. That throws when the depth is not there yet.
   - **After `opaque`, with the picture.** Glass draws on in the same pass unless `split` in `frame-steps.hpp` counts your effect. Its step stands after `skin` and before `snapshot`.
   - **Both need images and passes that the constructor of an adapter makes.** Say in `effect-plan.cpp` when your effect needs them: `depthBefore` for the depth before `opaque`, `depthAfter` for the depth after it, and `resumes` if you count in `split`. Direct3D 12 and Vulkan make them from these fields. Only a missing `resumes` throws, on Vulkan. WebGPU needs nothing.
8. **Lend what it reads.** The effect asks the view for an image by its name in `Image`. If the name is new, `lend` of each adapter says which image it is. No program can read an image that it draws into. To change the colour, draw on `effects.picture` of the `Body`, as the light in skin does. An effect that also reads the colour first copies it into an image of its own. The [copy for glass](raysynapse/device/passes/scene-copy.hpp) is there only in a view that needs it, and later.

No adapter records a command for the effect. If the interface lacks an operation, add it there, to all three adapters and to the [stand-in](raysynapse/device/tests/passes/recorded.hpp), which plays the graphics card in tests.

**Nothing complains if you forget** a rule in `frame-order.hpp`, a field of `Has`, `split`, a depth that you borrow without `sample`, these fields of the plan, the size of an image of your own, or its memory. The picture is then wrong in some views only, or on one API. The architecture test does name an effect of the set that an adapter leaves out of `submitted` or `lost`. An effect that changes the view without a field of `Effects` or `Lighting`, such as one that moves with time, also counts in `unchangedSurfaces` in `view.cpp`, or a still picture blurs it. So draw the effect alone, and then beside glass, skin, smoke and an upscaler.

**Tests.** One of its own, its case in `frame-steps-tests.cpp`, `frame-order-tests.cpp` and `effect-plan-tests.cpp`, its tables in `tables-tests.cpp`, and a picture test.

### An effect on the finished picture

**First ask whether it needs a pass of its own.** What changes each pixel after the exposure, such as a tint or a darker edge, does not. Write it into `psOutput` of the display step, in [output.slang](raysynapse/device/shaders/output.slang):

1. Add a field to `Finish`. `validateFinish` in `transport.cpp` refuses wrong values.
2. Take the value to the shader in `OutputFrame`. The comment in [output.hpp](raysynapse/device/output.hpp) says what is free there and what else a larger struct changes.
3. Count it in `linear` of `Mapping`, in `output.hpp` of `passes`. Otherwise the resolve makes the picture and the display step does not run.
4. In [output.cpp](raysynapse/device/output.cpp), `finishEnabled` counts it if it sets the colours, and `revealLayer` clears it, or it stains the debug layers.

No adapter changes. Anything else is an effect with programs and images of its own. Two to copy: `focus.hpp` changes the picture, and `outline.hpp` lies over it.

1. Write, hold and create it as in steps 1 to 5 of [an effect on the scene](#an-effect-on-the-scene). It needs no step in `frame-order.hpp`. If a field of `Finish` controls it, points 1 and 4 above hold too.
2. Decide its place in `output.hpp` of `passes`. `Composition` holds what happens before the exposure is measured and the colours are mapped. An effect there needs the linear picture, so count it in `linear` of `Mapping`. A new member of `Stages` that is not counted throws. `Overlays` holds what lies on top and never changes the next frame.
3. Each adapter constructs its `Composition` and its `Overlays` and says there which effects run. Change these calls.
4. Record it in the same place of `output::picture` in `picture-steps.hpp`. If it needs something new from an adapter, add a field to `Screen`.

**Tests.** `output-tests.cpp` for the order, `picture-steps-tests.cpp` for what is recorded, one of its own and a picture test.

### A look, a place or a step that draws

- **A look.** Name it in `scene.hpp`. In `scene-programs.cpp` give it files and state, and add it to `list` inside the condition of its setting. Every adapter makes its programs from that list. Add new files to the build as for an effect. If one API needs another file or state, add a trait with a reason. The camera and the mirrored view take their looks from `Shading` in `scene-steps.hpp`. A surface whose shader has no program for the look leaves a hole, so say which look draws it instead. A program knows the draw and its `Instance`, not the number of its material.
- **A place.** A look that draws into other images needs one. Name it in `scene.hpp` too, and let each adapter [answer](#where-an-adapter-answers) for its images and constants. A place without an answer throws. An image of a new format needs an entry in `Colour` of `scene-programs.hpp` and its format in the `scene-programs` files of Direct3D 12 and WebGPU. On Vulkan the render pass has it. An effect that only draws chosen objects into an image of its own needs no place. It opens the image with `recorder.mark`, and a hook draws them, as [outline.hpp](raysynapse/device/passes/outline.hpp) shows. A place with another camera also needs its own draws. For the mirrored view `prepareMirror` in `transport.cpp` chooses them, and `view-plan.hpp` makes the constants.
- **A step that draws.** Write a function over a `SceneView` in the `-steps.hpp` file that fits. Its order and its case are as in step 7 of an effect.

**Tests.** `scene-programs-tests.cpp` for a look. For a step, the test beside its file, on the [stand-in for a scene](#a-test).

### A material input or a resource

Look at the [limits](#limits-that-are-nearly-reached) first. There is no room for another texture, and little for a value.

- **A value of a material**, such as a second roughness. Add it to [material.hpp](raysynapse/render/material.hpp), or to [lobes.hpp](raysynapse/render/lobes.hpp) if it belongs to a **lobe**, an extra layer of light such as clear coat, sheen, glass or hair. `renderer.hpp` packs it into the `Instance` of a draw. That struct stands in [frame.hpp](raysynapse/render/frame.hpp) and again in [types.slang](raysynapse/device/shaders/types.slang), and both must agree. It is full. Free are the first three of `inverseTranspose[3]` for a draw without lobes or a shader of the game, and two bits in `packLayers`, 2^21 and 2^22, for every draw. `detail` only looks free. Compare your value beside `unchangedSurfaces` in `renderer.hpp`, or a still picture keeps the old one. For a shader of a game the lobes travel behind the lamps instead, see `appendLobes` in [transport.hpp](raysynapse/device/transport.hpp). No adapter changes. The [pack](raysynapse/assets/pack.cpp) and the [material files](raysynapse/materials) need the value too if it can come from a file.
- **A map of a material.** Add its place in [bindings.hpp](raysynapse/render/bindings.hpp) and in the shader. Each adapter binds it in its table of materials.
- **A value that all surfaces read.** Add it to `Constants` in `transport.hpp` and in [constants.slang](raysynapse/device/shaders/constants.slang). Programs of a shadow page do not get it. They read the few values of the page.
- **An image or a buffer that all surfaces read.** Add a row to `scene-table.hpp`, with `corners` if vertex programs read it. A row reaches the programs of the camera only. If shadows read it, add it to `depthTable` and `sunTable` at the end of that file as well. Declare it in the shader under the same name. Make and fill it in shared code, as `light-buffer.hpp` does, and bind it by its name in each adapter. On Direct3D 12 it also needs an argument in `SceneRoot`. If its content changes by itself, count that in `unchangedSurfaces`, as [an effect](#an-effect-on-the-scene) does.
- **Something that moves vertices.** Ask first whether `pose` can write them once, as `bend.hpp` does. The camera, the shadows and the rays then follow. If the vertex programs move them, also give the last position for the motion, wider bounds, and a new revision for shadow pages that are kept, as [vertex-motion.hpp](raysynapse/device/vertex-motion.hpp) does.

**Tests.** [scene-table.test.mjs](tools/scene-table.test.mjs) compares the list with the shaders and with what each adapter binds. Tell it the new binding in `given` for Vulkan and WebGPU, in `root` and `fills` for Direct3D 12. `scene-table-tests.cpp` refuses one more image or buffer until you have looked at the limits. [frame-tests.cpp](raysynapse/render/frame-tests.cpp) covers what a draw carries.

### An image of a view

This is about images that several steps share. An effect makes those that it alone uses.

1. Name it in `view-images.hpp` and describe it in [view-images.cpp](raysynapse/device/view-images.cpp). There it also counts for the memory budget of render targets.
2. Make it with the others in each adapter, and bind it to the place that draws into it.
3. If an effect reads it, name it in `Image` in `scene-view.hpp` and lend it.

Targets beyond the budget are refused before anything is made. When the device refuses a new set of images, the view keeps the old one. A browser [learns that later](docs/engineering/how-it-works.md#images-of-a-view).

**Tests.** `view-images-tests.cpp` for the budget and for a change that a device refuses.

### Limits that are nearly reached

| Limit | What is left | What to do |
|---|---|---|
| A browser gives a program 16 textures | None in the programs of the camera, because a surface with lobes uses all. The [binding test](tools/sky-bindings.test.mjs) counts them | Use a buffer, or a part of an image that is there |
| `Instance` has 256 bytes for each draw | No field, and few components | See [a value of a material](#a-material-input-or-a-resource), or write behind the lamps in the light buffer |
| `Constants` has 1,024 bytes for each view | Two `vec4`, `spare[1]` and `spare[2]`. The first belongs to the upscaler | Take one and name it in the shader |
| `OutputFrame` has 112 bytes for the display step | Bits 1 to 31 of `frame.w` | Mask bit 0 where `output.slang` compares the whole word, or enlarge the struct with the copies that its comment names |
| A view has one mirrored view | None. The packet, the plan and the images hold one | Let the trace show other reflections |
| On Direct3D 12 one heap holds the images in all tables of the effects | A fifth. `tables-tests.cpp` adds them up | Raise `heapPlaces` in `rhi/effects.hpp` |

### A setting with its fallback

**Search first.** The setting may exist under another name: mist on the ground is `layerExtinction` of `Effects::fog`. Look at the [feature matrix](docs/features.md) and the [public options](docs/api/index.md). If something close is there, extend it.

A game reserves a feature once in `Quality` and controls it for each draw in `Effects`. Both are in `pipeline.hpp`.

1. Add the field, off by default, with a comment on its unit, cost and needs. That comment becomes the [API page](docs/api/pipeline.md).
2. Add its row to [raster-options.def](raysynapse/device/raster-options.def), with what it needs and what it excludes. `validateQuality` in `transport.cpp` refuses wrong values of `Quality`, and `checkProfile` those of `Effects`. A field of `Finish` needs no row. The message names the setting and says what to do. A field of `Effects` that changes from frame to frame restarts the history of the picture, unless `sharesHistory` in `pipeline.hpp` leaves it out.
3. Choose the technique in shared code, from what the adapter can do: `effect-plan.cpp` when the pipeline is made, `view-plan.hpp` for each view, and `charge` and `divide` in `view-images.cpp` where memory decides. An effect asks with `request` for memory that it can do without, and with `buffer` or `image` for the rest, which throws. After a refusal it rests: `MemoryWait`, or `ViewWaits` for each view, in [visibility.hpp](raysynapse/device/passes/visibility.hpp).
4. Where the device cannot run it, the nearest technique that runs everywhere draws. Report what drew, and why, in [a call](#a-public-call) that the game can read, such as `rayShadows()`.
5. Write its [guide](docs/engineering/documentation.md#guides), with a row in the [feature matrix](tools/features.mjs) and the [map](docs/map.mjs), and the lines that turn it on in [choose](docs/choose.md). If it has shaders of its own, add their group for the npm package to [shader-groups.cmake](packages/raysynapse/native/shader-groups.cmake) and [shaders.ts](packages/raysynapse/src/shaders.ts). Then [update the generated files](CONTRIBUTING.md#update-the-generated-files).

**Tests.** [raster-options-tests.cpp](raysynapse/device/raster-options-tests.cpp) for the pairs, `effect-plan-tests.cpp` for each ability that is missing, and a picture test with the setting off, on and off again. Force the fallback on a device that could do better, as `ReflectionTechnique::screen` in `Quality` does for reflections.

### A public call

Extend an existing call before you add one. A new one is declared in `pipeline.hpp` with its units, its defaults, how long it borrows, what makes a handle invalid, which call comes first, what it throws, and whether it allocates, uploads, compiles or waits.

- **It only reads a value.** Its body stays in the header. If it says what the last view drew, as `contactLamps()` does, add a field to `Submission::Picture` in [submission.hpp](raysynapse/device/passes/submission.hpp). `encodeView` of each adapter fills it, and `submit` publishes it. If the packet holds the value already, `acceptView` in `view.cpp` takes it from there, as `activeDebug` shows.
- **It decides something without the graphics card.** Its body goes into `transport.cpp` or `view.cpp`.
- **It asks the graphics card.** Its body goes into [pipeline-calls.hpp](raysynapse/device/pipeline-calls.hpp), once for all APIs. The top of that file lists what the `Pipeline::Impl` of each adapter answers. Add to that list if you must.

Then [update the generated files](CONTRIBUTING.md#update-the-generated-files), and decide in [bindings.mjs](packages/raysynapse/bindings.mjs) what TypeScript does with the call. The package has no renderer feature that C++ lacks. If TypeScript offers the call, write its two sides in [bridge.cpp](packages/raysynapse/native/bridge.cpp) and [src](packages/raysynapse/src).

**Tests.** The [architecture test](tools/architecture.test.mjs) refuses a second body of a call that stands in `pipeline-calls.hpp`. It does not see a new call that every adapter writes for itself. `node --test "packages/raysynapse/*.test.mjs"` names a call without a decision.

### Something that only one API can do

1. **Name the ability**, not the API. The adapter reports it as a fact, such as a field of `Abilities` in [effect-plan.hpp](raysynapse/device/passes/effect-plan.hpp) or a trait. Shared code decides when to use it and what draws without it.
2. **Record it in the adapter.** In a frame it goes into a hook of `Own` in `frame-steps.hpp`, or of `Screen` in `picture-steps.hpp`. Give the hook a default that does nothing, so the other adapters stay as they are.
3. **Register it.** The [native register](tools/architecture-native.json) lists the calls of a graphics API by file and function. The architecture test prints the line that is missing. A program with a newer profile needs a branch in `raysynapse_shader` of [compile.cmake](raysynapse/device/compile.cmake). A new file also needs a place in the native groups.

**Tests.** The ability present, missing and forced off. Then the picture against that of the fallback.

### Another graphics API

Work in this order. A `Device` draws after the third step. Pass the [picture tests](#a-test) before you add anything that only this API has.

1. **Its own ground**: the device, memory, queue, frames in flight and window, in a folder of `raysynapse/device`. Name it in `backends` in `architecture.mjs` and its files in the native groups. Choose it in `CMakeLists.txt`, and give `compile.cmake` and `transport.hpp` the format of its programs.
2. **An `EffectContext`.** All shared effects then work.
3. **A `SceneRecorder`**, and the answers that `forward-device.hpp` asks for at its top.
4. **Objects from the lists**: programs with the `Traits` of this API in a header like `scene-traits.hpp` of Vulkan, their layouts and the images of a view.
5. **A `SceneView`**, one for shadows in the shape `DrawsPages`, and a name in `frame-order.hpp`, with the rules that hold for some APIs alone.
6. **`encodeView`.** Plan the view, record a `Body` and a `Screen`, and send the commands. Start without `own`.
7. **The public calls.** Answer what the top of `pipeline-calls.hpp` lists. About twenty members of `Pipeline`, such as `resize`, are still written by each adapter at the end of its transport. The linker names those that are missing.

### A test

| What it shows | Where it goes | What it needs |
|---|---|---|
| The order and content of what is recorded | `<name>-tests.cpp` in `tests/passes`. Name it in two lists of [raysynapse/CMakeLists.txt](raysynapse/CMakeLists.txt): `foreach(family …)`, which makes `raysynapse-<name>-schedule-tests`, and `foreach(test …)` further down, which runs them. A test of a `.cpp` file also needs a line of `target_sources` | A processor |
| The picture on each API | `<name>-tests.cpp` in [tests/pictures](raysynapse/device/tests/pictures), one source for all APIs. Register it with `_raysynapse_compare_pipeline` and the `raysynapse_stage_*` calls of its effects in `CMakeLists.txt`, its name in [vulkan-run.mjs](tests/vulkan-run.mjs) and its check in [vulkan-images.mjs](tests/vulkan-images.mjs) | A graphics card |
| What happens when a call fails | [Find a fault](#find-a-fault) names the tests | Windows |
| A rule about the source | [tools](tools), as `<name>.test.mjs` | Node |

The first kind runs on **stand-ins**, which note what they are asked to do. The one for the graphics card, `recorded.hpp`, also refuses what a real card shows only as a wrong picture: a missing order, a read of something unwritten, or a resource that goes away too early. `recorded-scene.hpp` and `recorded-view.hpp` keep every pass and every draw.

```sh
cmake -S . -B out/core -G Ninja -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build out/core --target raysynapse-frame-steps-schedule-tests
ctest --test-dir out/core -R raysynapse-frame-steps --output-on-failure
node --test tools/architecture.test.mjs tools/boundary.test.mjs
```

These commands build Release, where `assert` does nothing. So run your test in Debug too: the first three commands again, with the folder `out/debug` and `-DCMAKE_BUILD_TYPE=Debug`.

[Compare the pictures](CONTRIBUTING.md#compare-pictures-between-the-apis) has the commands for a picture test. At the end run `pnpm lint` and `make check`, and `make portable` for an optional module.

## Find a fault

**First make sure that both APIs draw the same technique.** At High the sun can use tiles on Direct3D 12 and cascades in a browser, and then two right pictures differ. Read what drew, for example in `shadowStats()`, and choose the same technique on both, here with `Quality::sunCache` off.

**Then find the side.** Draw the same scene on two APIs. A fault on all of them is in shared code or in a shader. A fault on one is in its adapter, or in what the compiler made of a shader. The [hardware checks](tools/staging/hardware/README.md) draw a triangle through the effect interface alone. If that fails too, the fault is below every effect.

- **A wrong picture.** If only one view is wrong, compare what the adapter does for slot 0 and for the others: `lend`, `sceneView` and the calls of `released`. If not, turn the effects off one by one. `Finish::layer` shows a part of the picture alone, such as motion or depth. `config.debug` lets the driver check each call, and you can [record a frame](docs/frame-capture.md). If the fault comes and goes, look for a missing [order](#arc-03--declare-what-a-pass-does) or a resource that [went too early](#arc-04--own-every-lifetime). Hold the repair with a test on the stand-in that fails without it, or with a picture test.
- **A lost graphics card.** [The guide](docs/graphics-failures.md) shows how to get the name of the step, from the report in `lost-device.hpp`. Direct3D 12 notices the loss in `lost` of its `context.cpp`, Vulkan in `device-watch.hpp`, WebGPU in `watch.hpp`. A browser can also refuse commands after the call has returned, which `submission-check.hpp` hears.
- **An old picture after a resize, or a crash after a refused call.** See who hears [`released` and `lost`](#where-an-adapter-answers). In a browser some frames after a resize show the earlier size on purpose.

**Tests.** [failure-tests.cpp](raysynapse/device/d3d12/failure-tests.cpp) covers a lost card and runs on the software adapter. `raysynapse-fault-tests` from [faults.cpp](raysynapse/device/tests/faults/faults.cpp) refuses, delays or loses one native call at a time on Direct3D 12 and Vulkan. [Run it](CONTRIBUTING.md#check-refused-calls). A browser has no such test. Programs that are missing or exchanged have a [test for every API](raysynapse/device/tests/programs/check.mjs).

## Rules for every change

The **architecture test** is [architecture.test.mjs](tools/architecture.test.mjs). It reads the source and runs in CI.

### ARC-01 · Dependencies and API

A layer uses only what [the table](#the-layers) allows, and a public header includes nothing that the SDK leaves out.

**Why.** A game can use the processor part alone or an installed SDK. Neither may ask for a graphics API, a shader compiler, Node or files of ours that the game never chose.

- `raysynapse/` knows no game. The caller brings every scene, asset, palette, count and object ID. What only one game or example can use stays with it. A flag or a neutral name does not change that.
- A playable example uses only what a game can use. What is missing there is a gap of the renderer.
- Include a private header from a source file, never from an installed one. [install.cmake](raysynapse/cmake/install.cmake) lists what the SDK leaves out.
- An optional module costs nothing until a game links it: no download, no build time and no work in a frame. Game assets, tools and test files stay outside what a game links.
- No build, test or package needs a training framework, a checkpoint or a data set. [What a build needs](#what-a-build-needs) says where they belong.

**Checked by** the architecture test, which follows the includes and finds training frameworks and checkpoints in what the repository imports, declares, installs or fetches. It does not know what an ordinary download is for, so look at new ones in review. Also by the [boundary test](tools/boundary.test.mjs) and the [installed SDK](packaging/test.cmake), which is moved and then used by a fresh project.

### ARC-02 · One decision per feature

When a feature runs, in which order, what it binds, how often it dispatches and what replaces it is written once, in shared code.

**Why.** Three copies of a decision drift apart, and a repair reaches one of them.

- An effect that uses existing operations needs no new command in an adapter. A missing operation becomes one entry of the interface with a test for all adapters.
- Shared code asks for an ability, never for the name of a game or a preferred graphics card. Outside `passes`, `graph` and `rhi` a few [listed places](tools/architecture.mjs) ask for the built API or platform: for a file name, a browser limit, a native type or a measured cost.
- Only the common path in `transport.cpp` and `view.cpp` publishes the results of a view.

**Checked by** the architecture test. It finds a file without an owner, an adapter that names an engine program, results published elsewhere, and a new place that asks for an API or platform. Use a [trait or a hook](#something-that-only-one-api-can-do).

### ARC-03 · Declare what a pass does

Before a pass records, it says which parts of which images and buffers it reads and writes, and what a later pass still needs.

**Why.** A missing order shows on some graphics cards only, and often in some frames only.

- An effect declares it with `borrow`, `give` and `order` of its recorder, a field with the [dispatches](raysynapse/device/passes/field-order.hpp) that the game lists. Declare history, readback, presenting and the callback of a game too, even if no later pass reads the result.
- Two names can stand for the same memory. After a write, the content is another version.
- Refuse a cycle, a stale or missing input and a read of something unwritten before any work reaches the queue.
- The declaration says what must hold. The adapter chooses the barriers and encoder scopes for it.
- Keep repeated work that reads other data, such as a second copy for glass.

**Checked by** the order of the steps, where a mistake does not compile, the [stand-in](#a-test) and the [graph tests](raysynapse/device/tests/graph/tests.cpp).

### ARC-04 · Own every lifetime

Every image, buffer and handle has one owner, and it stays until the last frame that reads it is done.

**Why.** The graphics card works frames behind the processor. A resource that goes too early crashes or shows the wrong picture, and only sometimes.

- Refuse a handle that is stale or belongs to another device. Borrow only for the time that the comment of the call states.
- Four events are different: the queue accepts the commands, the view counts, the window shows it, the card finishes. Only the last one frees memory.
- A frame without a picture can still have sent work. Where nobody knows whether the queue took it, keep all that it reads and refuse new work until the device or the pipeline is made again.
- What an effect prepared for the next view counts after `passes::submitted`. After `passes::lost` it is given up and recorded again.
- A simulation keeps its time and its state apart from the camera. When the queue takes only a part of the work, only the state of that part counts. Test it paused, hidden and resumed.
- An edit of the scene makes everything that can be refused before it changes what a frame reads. A refused edit leaves the last scene. [scene-data.hpp](raysynapse/device/passes/scene-data.hpp) has the three steps.
- A thread or a callback owns what it reads later. Join a thread on every way out, and let no late callback reach something that is gone.

**Checked by** the [stand-in](#a-test), the [storage tests](raysynapse/device/tests/rhi/storage-tests.cpp) and the [fault tests](#find-a-fault).

### ARC-05 · Portable operations and exceptions

A feature works on all three APIs where it applies. Native code and the libraries of a vendor stay in the adapters.

**Why.** The same game source runs everywhere, and a player must never meet a black frame or a silent downgrade.

- Every game is playable and looks finished with techniques that run on all three. They cover the defaults of the starter and all that a player needs to read the game: silhouettes, contact and the direction of light. One that needs more, such as ray tracing, is a tier above them. Prefer a technique that runs everywhere when it looks as good, and never weaken the better one to match its fallback.
- Ask the device for its limits, formats and sample counts, and keep the lowest device that works today. When a choice falls back, report the technique and the reason. When a game requires what is missing, refuse with a message that says what to do.
- A browser uses WebGPU only, also for a fallback. Check for it before the game downloads.
- A game can borrow native handles for one declared operation, as `LastPass` does. The contract states what is borrowed, for how long, which calls are allowed and in which state it comes back. Do not widen it.
- The native register and the native groups list what an adapter calls and why. An entry without a call fails.

**Checked by** the architecture test. A change that adds a call also writes its own line, so CI lists every new one for the reviewer.

### ARC-06 · Program and data contracts

What a shader reads and what the engine binds agree in place, type, size and format.

**Why.** Neither compiler sees the other side. A wrong image of the right kind draws without a complaint.

- When a shared shader changes, check DXIL, SPIR-V and WGSL, with every optional program that includes it.
- Keep the layout of shaders and assets that games already have. A change needs a version and a way to move over.
- Cover a cold start, a program that fails to compile and the frame after it. Base an optimization on the compiled program and on a measurement in a player.

**Checked by** the [scene table](tools/scene-table.test.mjs), [staging](tools/staging.test.mjs) and [binding](tools/transport-bindings.test.mjs) tests, and by size checks beside the C++ structs.

### ARC-07 · Test the behaviour

Every change shows an ordinary case, a refusal or failure, and the recovery.

- Use two inputs that really differ, and an empty or disabled case. A test states what it expects and never takes it from the code that it tests.
- Compare each changed path on hardware with a run without the change. Name the graphics card, the settings and what could not run. A reviewer runs that before the merge. It stays open only if no contributor has the hardware.
- Limits for picture, time and memory stay fixed while you tune. A limit that is wrong [is corrected openly](docs/qualification.md#what-a-limit-asks-for). Explain every change in the number of passes.

**Checked by** the tests that come with the change, [pictures compared between the APIs](#a-test) and [qualification](docs/qualification.md).

### ARC-08 · Change the contract openly

Whoever changes a rule or a boundary writes down why, and changes the documents and checks with it.

- Write a short decision under `docs/engineering`: the old limit, the problem, the alternatives, the effect on games, the proof and the way back.
- Change this page, the guide, the example, the tests and the exported headers with it, and let somebody else review it. Only the maintainers change a [project decision](docs/engineering/decisions.md).
- An exception goes into the [exception register](tools/architecture-exceptions.json) by exact file, symbol and operation, with owner, reason, safety, test and a date or event to look again. Never exempt a folder or widen an old entry. Remove it when its reason is gone.

**Checked by** the architecture test and by CI, which compares the exceptions with the accepted ones. It refuses every changed entry, even one whose test only moved, until somebody else has read it.

### What a source check cannot see

A command that moves into a loop, a second call of a registered helper, or an adapter that makes a decision again in its own words passes every check above. Look for these in review:

| Rules | Look at |
|---|---|
| ARC-02, ARC-03 | The commands that a device received. The [hardware checks](#find-a-fault) show how to print them beside a plan |
| ARC-04, ARC-05 | A panel of a game that fails, and the frame after it, on [D3D12](examples/kit-check/refusals.cpp), [Vulkan](raysynapse/device/tests/pictures/output-tests.cpp) and [WebGPU](examples/kit-check/main.cpp) |

## Special paths

- **Fields.** A game can keep records on the graphics card and step them with [programs of its own](raysynapse/device/README.md#program-a-field). Start at [field-simulation.hpp](raysynapse/device/passes/field-simulation.hpp).
- **The render graph.** Start at [plan.hpp](raysynapse/device/graph/plan.hpp).
