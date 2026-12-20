# Load, spawn and remove models while the game runs

`engine::stage::Stage` puts models on screen and changes them during play. You load a model once, spawn as many copies as you like, and move, recolour, animate or remove each copy through a small handle. Nothing is sized ahead. Storage grows when models arrive, and what a removed model used goes to the next one.

The stage is optional and lives in one header, [engine/stage/stage.hpp](../engine/stage/stage.hpp). It only fills a `render::Scene` and tells the renderer what changed. The calls it builds on stay public, so you can [do the same by hand](../engine/device/README.md#edit-a-scene-under-its-pipeline) where you need other rules.

## Try it

Create a game with `./dev new ../my-game` and run `./dev` in it. [The starter](../examples/starter/README.md) is built on the stage. Press Space to put a copy of the player behind it. The ninth copy removes the oldest. Save another `.glb` into `models/` while it runs and the model appears. The starter keeps existing copies when an unrelated model changes. Replacing the source of a copy retires that copy.

## Put a mesh on the stage

The following excerpt assumes your host provides a window or canvas and its `gpu::Config config`, a `render::ViewInput view`, `gpu::Lighting light`, elapsed `seconds` and a height in metres. See [the complete starter](../examples/starter/template/main.cpp). Start with a mesh you build yourself. The stage takes any static `render::Scene`, for example one made with [MeshBuilder](meshes.md).

```cpp
#include <engine/device/pipeline.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <engine/stage/stage.hpp>

using namespace engine;

stage::Stage stage;
gpu::Pipeline pipeline(stage.scene(), config, {.photometric = true}); // An empty stage is enough to start.

render::MeshBuilder builder;
const auto shape = builder.geometry(render::box(1, 1, 1)); // Or your own triangles.
(void)builder.mesh(shape, builder.material({.name = "Crate", .base = {.8f, .5f, .2f, 1}}));
const stage::Model crate = stage.load(builder.finish(), "crate");

const stage::Object first = stage.spawn(crate, glm::translate(glm::mat4(1), glm::vec3(2, .5f, 0)));
const stage::Object second = stage.spawn(crate, glm::translate(glm::mat4(1), glm::vec3(-2, .5f, 0)));
(void)stage.tint(second, {.4f, .7f, 1});

// Every frame:
(void)stage.move(first, glm::translate(glm::mat4(1), glm::vec3(2, .5f + height, 0)));
stage.update(seconds);                                 // Advances animated copies.
(void)stage.sync(pipeline);                            // Sends what was loaded, spawned or removed.
gpu::Effects effects;
// Stage reports which vertices carry previous positions. Leave packedMotion unset.
pipeline.draw(view, light, effects, stage.policy());   // The policy places and colours every copy.
```

Link `engine::stage` in CMake. It brings the pack reader and the animation runtime with it.

```cmake
set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_ASSETS ON)
set(ENGINE_BUILD_ANIMATION ON)
add_subdirectory(path/to/raysynapse/engine engine)
target_link_libraries(my-game PRIVATE engine::device engine::stage)
engine_stage_pipeline(my-game)
engine_stage_photometric(my-game)
```

Create the pipeline with ordinary raster settings. Scene edits need `Tracing::raster`, `Quality::computeBend = false` and `Quality::materialMaps = false`. You can add [GPU skinning](#pose-crowds-on-the-gpu), shadow pages and [surface shaders](shaders.md). Choose either offscreen targets or a [second raster profile](../engine/device/README.md#prepare-a-second-raster-profile) on a given pipeline. The pipeline infers `effects.packedMotion` from Stage. Setting it to false explicitly overrides that choice. Packed motion uses the vertex alpha channel, so keep authored vertex alpha opaque or use a [different skinning path](playback.md).

## Load a model file

Compile a `.glb` at build time with the [shared import](../engine/animation/README.md#import-a-model-for-play) and hand the bytes of its output to the stage. A model with a skeleton or shape keys becomes an animated model. Any other becomes a static one. A starter project does the import for every file in `models/`.

```sh
node engine/animation/model.mjs robot.glb out/robot    # Writes out/robot.rig, or out/robot.pack for a still model.
```

```cpp
const stage::Model robot = stage.load(readFile("out/robot.rig"), "robot"); // Your file reader, as std::byte.
const stage::Object hero = stage.spawn(robot);
(void)stage.play(hero, "Walk");                 // By clip name, or by number.
(void)stage.play(hero, "Idle", true, .3f);      // Loop, and blend over 0.3 s.
```

The bytes are not kept. A file that cannot be read throws and leaves the stage as it was.

Copies of a static model share one mesh. The stage keeps them next to each other in the scene, so the renderer draws a run of copies in one call. Every animated copy has its own skeleton pose and its own vertices, and plays its own clip.

## Change a copy

| Call | What it does |
|---|---|
| `spawn(model, at)` | Adds a copy. `at` is its transform in the world. A transform with a negative determinant (a mirror) is drawn facing the right way, and its normal maps turn with it: the first mirrored copy of a static model adds one reversed set of its indices to `indexBytes`, shared by all its mirrored copies, and `unload` returns it |
| `move(object, at)` | Places it. The renderer sees continuous motion from the last place |
| `move(object, at, stage::Motion::teleport)` | Places it without motion blur or reprojection across the jump |
| `tint(object, {r, g, b})` | Multiplies the colour of every material. `{1, 1, 1}` is the model as made |
| `glow(object, {r, g, b})` | Adds light, in the units of `Material::emissive` |
| `opacity(object, value)` | 1 is solid and 0 is hidden. Between them the copy is blended and casts no shadow |
| `show(object, visible)` | Hides or shows it and keeps everything else |
| `show(object, part, visible)` | Hides or shows one part of a copy: one of the model's draws, in load order. False for a stale handle or a part past the end |
| `reshape(model, first, vertices)` | Rewrites vertices of a static model in place, from vertex `first`, and refits the bounds of the parts they touch. Every copy changes. Throws for an animated model, a range past the end or a vertex that is not finite. [Terrain](terrain.md) uses it |
| `play(object, clip, loop, fadeSeconds)` | Starts a clip on an animated copy |
| `player(object)` | The copy's `animation::Player`, for [layers, aiming and reaching](../engine/animation/README.md#control-playback) |
| `visible(object)` | Whether the copy is shown (`show` is true and `opacity > 0`). False for stale or foreign handles |
| `modelOf(object)`, `modelName(model)`, `clipName(model, clip)` | Read back a copy's model handle, loaded model name or clip name. Borrowed `std::string_view`s stay valid across other `load()`, `spawn()` and `remove()` calls until the owning model is unloaded or the stage is destroyed. Empty on stale or foreign handles |
| `objects()` | Snapshot every live object (`Stage::ObjectInfo`: handles, model name, transform, visibility, clip and driven state) in slot order. Allocates only when called; borrowed `std::string_view`s stay valid until each owning model is unloaded or the stage is destroyed |
| `remove(object)` | Takes the copy away |
| `unload(model)` | Removes the model, every copy of it and its textures |
| `materials(model)`, `material(model, "Name")` | The model's materials, shared by all its copies. Change colours, roughness, `shader` and `parameters` freely. Keep the three map numbers |
| `bounds(model, low, high)` | The model's size in its own units, to scale and stand it. With a clip and a time it gives the bounds of that pose |

Keep the handle, then look up the object or material when needed. A model or object belongs to the stage that issued it. A different stage rejects it even if the slot matches or a new stage uses the old address. Rebuild consumers after updating from the original two-field handles. Keep the whole value in memory and use your own IDs for saved games. After `remove` or `unload`, `alive` and `loaded` report false, even when the slot is reused. Mutations with a stale handle return false. Spawning from an unloaded model throws.

- `player` and `material` can return null. `materials` can return an empty span. `where` returns the identity transform on a miss. Check `alive` if identity is also a valid placement.
- A material pointer or span borrows the scene’s storage. Loading another model can reallocate it. Reacquire after edits and discard player pointers when their copy is removed.
- `sync` returns an empty optional if there are no edits. A device rejection throws and retains the pending changes for retry. Resolve it before drawing.

## Share one GPU pose across cameras

[Signal Crossing](../examples/stage-check/README.md#signal-crossing) replaces a runner's costume and streams short sections of track. Use the [GPU Stage setup](#pose-crowds-on-the-gpu) below. The Stage owns the skinning data for the pipeline's whole lifetime. Load and spawn the rig as usual. On each tick, check the [animation result](stage-recovery.md), then sync the Stage once. Use packed motion. Draw all [views](display.md) with the same pose before presenting. Load new parts between frames. Edits can grow rest, joint and output buffers. Check the returned storage report's `skinning` count separately from scene bytes. Device poses do not update CPU picking vertices.

For the CPU control, use `Skin::cpu` and construct a fresh pipeline with the resulting null skinning pointer. Keep tracing, live map replacements and compute bends disabled in either configuration. The example recolours a model and changes its surface properties. It does not replace a texture binding in flight.

## Budgets

A stage has upper bounds, so a bug that spawns for ever stops with a clear message before it fills the graphics memory. Pass your own to the constructor or change them later with `stage.budget(next)`.

| `Budget` member | Default | Counts |
|---|---|---|
| `vertexBytes` | 256 MiB | 64 bytes a vertex. Every animated copy has its own |
| `indexBytes` | 128 MiB | 4 bytes an index |
| `textureBytes` | 512 MiB | Texture data as stored in the models, mip levels included |
| `draws` | 65,536 | One for each material of each copy |
| `materials` | 4,096 | Across loaded models |
| `gpuVertices` | `Skinning::MAX_VERTICES` | Growth of the GPU animation range including holes |
| `editBytes` | Unlimited | [Bulk changes per sync](stage-recovery.md#limit-bulk-edits) including rest data for GPU spawns |

Loading or spawning past a bound throws `stage::Full` and changes nothing. Its `budget` member is the name of the bound, and the message says how much is in use.

```cpp
try {
    enemies.push_back(stage.spawn(robot, place));
} catch (const stage::Full& full) {
    // full.budget == "vertexBytes"
    // "The vertex budget of 256 MiB is full: 250 MiB in use and 9 MiB more needed. Remove something or raise Budget::vertexBytes"
}
```

`stage.stats()` reports models, copies, draws and the bytes in use. The device has its own limits. D3D12 allows 4 GiB in one buffer and a WebGPU device reports its own in `maxBufferSize`. An edit past one throws `std::length_error` that names the limit, and the scene on the device stays as it was.

## What it costs

Measured on one RTX 4090 workstation with Windows D3D12 and Chromium WebGPU. See the [test log](progress.md#spawn-and-remove-models-without-a-pause) for the full tables.

- **Moving many copies.** 5,000 separately moving copies of 16 models cost 0.8 ms of main-thread time a frame in Chromium.
- **Growing.** Loading three models never seen before and spawning fifteen copies, in a scene that had to grow every time, took one frame of at most 11 ms while the scene held up to 20 MiB and at most 21 ms up to 100 MiB on D3D12. Chromium took at most 8 ms and 16 ms. A usual frame was 6.9 ms.
- **Memory while growing.** Vertex and index storage doubles when it runs out. The old buffers stay until the GPU has finished the frames that read them, so for a frame or two both are held.

## Keep room for what comes later

Animated copies live after everything else in the scene. When a model without a skeleton arrives and no room is spare, the stage first moves every animated vertex up. With a few characters nobody notices. With a crowd it is a long frame: in the [District](../examples/district/README.md) level a city block that arrived beside 114 robots took 56 ms on the test computer.

```cpp
stage::Stage stage({}, stage::Skin::gpu);
stage.reserve(1 << 20, 256); // A mebibyte of vertices and 256 parts for scenery that loads later.
```

Call `reserve` before the crowd comes, with the most vertex bytes and parts your static models hold at one time. `stage.stats().moves` counts the moves. It stays at zero when the room was enough. The room counts against no budget until a model uses it. Asking for more than a budget allows throws `stage::Full` and changes nothing.

## Add large things over several frames

Everything loaded or spawned since the last `sync` reaches the GPU in that one call, so a large batch is a long frame. Add one piece a frame instead. The stage and the renderer need nothing special for it.

```cpp
// Each frame: at most one decoded block joins the scene.
if (loads.poll() == assets::LoadStatus::ready)
    if (auto block = loads.take()) {
        const auto model = stage.load(std::move(*block));
        (void)stage.spawn(model, where);
        loads.submit(assets::Source::file(nextFile), assets::sceneDecoder()); // The next one decodes meanwhile.
    }
```

`loads` is an [`assets::Stream<render::Scene>`](loading.md), which decodes on a worker thread on Windows. Measured in the District level on the test computer, with 26 blocks of 1.3 MiB each:

| | Windows D3D12 | Chromium WebGPU |
|---|---:|---:|
| Longest frame, one block a frame | 4.5 ms | 7.1 ms |
| Longest frame, all 26 in one frame | 49.5 ms | 30.8 ms |

The same holds for a crowd. Six robots a frame stayed under one frame of a 60 Hz display on both players. A single model that is itself very large still arrives in one frame.

## Change a texture while the game runs

Give one material of a model another image, for example a change of clothes. Every copy of the model shows it after the next `sync`. `image` is yours: pixels you made or decoded, with every mip level packed one after another.

```cpp
render::Texture image{"Red coat", 256, 256, 1, render::Format::srgb8, std::move(pixels)};
if (!stage.retexture(robot, "Jacket", std::move(image)))
    std::cout << "This model has no material called Jacket\n";
// stage::Map::normal and stage::Map::surface replace the normal map and the
// occlusion, roughness and metal map. Those take linear images such as Format::rgba8.
```

- It works while copies are animated on the CPU or the GPU, with render targets and with shadow pages. Shadows cut out by the old image are drawn again.
- The material gets its own texture the first time, so another material that shared the old image keeps it. Later calls reuse that texture. The model keeps the image until it is unloaded.
- An image whose bytes do not match its size, or an sRGB image where a linear one belongs, throws `std::invalid_argument`. A full `textureBytes` budget throws `stage::Full`. Neither changes anything. An unknown material or a model that is gone returns false.
- All copies of one model share its materials. For two groups in different clothes, load the model twice.

## Pose crowds on the GPU

By default the stage computes every animated vertex on the CPU and sends it each frame. That is the simplest setup and fine for a few characters. For a crowd, the GPU can pose them from each skeleton. Each joint needs 48 bytes or 96 with packed motion.

```cpp
stage::Stage stage({}, stage::Skin::gpu);
gpu::Quality quality{.photometric = true};
quality.skinning = stage.skinning(); // The stage owns it. Create the stage first and destroy it last.
gpu::Pipeline pipeline(stage.scene(), config, quality);
```

```cmake
engine_stage_skinning(my-game) # The compute shader, next to the other shaders.
```

You can keep the same calls to `load`, `spawn`, `play`, `player`, `remove`, `update` and `sync`. Expect the same picture. On the test computer the [stage check](../examples/stage-check/README.md) drew frames posed on the GPU and on the CPU without one differing pixel, on D3D12 and in Chromium, through the window, a render target and the second raster profile.

- Shape keys work. When a copy's weights change the stage sends that copy's vertices again in their new shape. The change of shape itself leaves no motion blur.
- A copy that was hidden appears in its new pose without a streak, as on the CPU.
- At most 8,388,480 animated vertices are posed at once. A spawn past that throws `stage::Full` naming `gpuVertices`.
- The posed vertices exist only on the GPU. `stage.scene().vertices` holds the rest pose, so use `stage.player(object)` for hit tests.
- **Which to pick.** In the [District](../examples/district/README.md#measured) level 127 robots of about 6,400 vertices each took 1.2 ms of program time a frame posed on the GPU and 11.6 ms posed on the CPU, on Windows with an RTX 4090. In Chromium it was 2.0 ms and 12.9 ms. GPU posing reserved 192 MiB for them and CPU posing nothing. Pose a handful of characters on the CPU and a crowd on the GPU.
- Two views drawn in one frame, such as a monitor and the main view, use one pose. Each matched the same view drawn alone, pixel for pixel, on both players.
- Give `stage.skinning()` to every pipeline that draws this stage. Creating a pipeline without it throws `std::invalid_argument` and says so, because it would draw the characters standing still.
- [GPU skinning](skinning.md) is experimental. It has not passed [qualification](qualification.md).

## Check it

`engine-stage-tests` covers handles, budgets, reuse and 4,000 random operations without a GPU. `make portable` runs it. [stage-check](../examples/stage-check/README.md) grows a scene on a GPU and compares the frames with a scene uploaded at once, on D3D12 and WebGPU.

## Cost

Batch edits between synchronisations to avoid repeated uploads.

## Limits

Check handles after removal and release the scene only after device work has retired.

- One stage serves one pipeline at a time. A pipeline created later uploads the whole scene itself.
- Everything loaded or spawned since the last `sync` is sent in that one call. [Add large things over several frames](#add-large-things-over-several-frames). A single very large model still arrives in one frame.
- Bends, ray tracing and `Quality::materialMaps` cannot be combined with scene edits yet. `Pipeline::edit` throws and names them.
- A model keeps the shape of its file. Parts cannot be moved separately unless the file animates them.
- On D3D12 a HUD sprite can show a scene texture only if the scene had it when the HUD was first used.
- The stage does not manage lights, cameras, sound or physics. A [level](levels.md) brings lights and cameras for your Pipeline and a camera of your own.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md)
