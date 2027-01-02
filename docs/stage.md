# Load, spawn and remove models while the game runs

Load a model once, spawn as many copies as you like, and move, recolour, animate or remove each copy through a small handle while the game runs. Nothing is sized ahead. Storage grows as models arrive, and what a removed model used goes to the next one.

## Use it

`raysynapse::stage::Stage`, in [raysynapse/stage/stage.hpp](../raysynapse/stage/stage.hpp), fills a `render::Scene` and tells the renderer what changed. You can [do the same by hand](../raysynapse/device/README.md#edit-a-scene-under-its-pipeline) where you need other rules.

Try it: `./dev new ../my-game`, then `./dev` in it. [The starter](../examples/starter/README.md) is built on the stage. Press Space to put a copy of the player behind it. The ninth copy removes the oldest. Save another `.glb` into `models/` while it runs and the model appears. Replacing the source of a copy retires that copy.

### Put a mesh on the stage

Your host provides `gpu::Config config`, a `render::ViewInput view`, `gpu::Lighting light`, elapsed `seconds` and a height in metres, as in [the complete starter](../examples/starter/template/main.cpp). The stage takes any static `render::Scene`, for example one from [MeshBuilder](meshes.md).

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>

using namespace raysynapse;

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

Link `RaySynapse::stage`. It brings the pack reader and the animation runtime.

```cmake
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
add_subdirectory(path/to/raysynapse/raysynapse raysynapse)
target_link_libraries(my-game PRIVATE RaySynapse::device RaySynapse::stage)
raysynapse_stage_pipeline(my-game)
raysynapse_stage_photometric(my-game)
```

Create the pipeline with `Tracing::raster`, `Quality::computeBend = false` and `Quality::materialMaps = false`. [GPU skinning](#pose-crowds-on-the-gpu), shadow pages and [surface shaders](shaders.md) work, and either offscreen targets or a [second raster profile](../raysynapse/device/README.md#prepare-a-second-raster-profile). Packed motion uses the vertex alpha channel, so keep authored vertex alpha opaque or use a [different skinning path](playback.md).

### Load a model file

Compile a `.glb` at build time with the [shared import](../raysynapse/animation/README.md#import-a-model-for-play) and hand the output's bytes to the stage. A skeleton or shape keys make it an animated model. The starter imports every file in `models/`.

```sh
node raysynapse/animation/model.mjs robot.glb out/robot    # Writes out/robot.rig, or out/robot.pack for a still model.
```

```cpp
const stage::Model robot = stage.load(readFile("out/robot.rig"), "robot"); // Your file reader, as std::byte.
const stage::Object hero = stage.spawn(robot);
(void)stage.play(hero, "Walk");                 // By clip name, or by number.
(void)stage.play(hero, "Idle", true, .3f);      // Loop, and blend over 0.3 s.
```

The bytes are not kept. Copies of a static model share one mesh and draw in one call. Every animated copy has its own pose, vertices and clip.

### Change a copy

| Call | What it does |
|---|---|
| `spawn(model, at)` | Adds a copy. `at` is its transform in the world. A mirrored transform (negative determinant) is drawn facing the right way, with its normal maps turned |
| `move(object, at)` | Places it. The renderer sees continuous motion from the last place |
| `move(object, at, stage::Motion::teleport)` | Places it without motion blur or reprojection across the jump |
| `tint(object, {r, g, b})` | Multiplies the colour of every material by 0 to 1. `{1, 1, 1}` is the model as made |
| `glow(object, {r, g, b})` | Adds light, in the units of `Material::emissive` |
| `layers(object, mask)` | Which lamps reach it, one bit for each of 16 [light layers](many-lights.md#light-only-chosen-objects). 1 by default |
| `outline(object, number)` | Which [outline](outlines.md) it shows, 1 to 7. 0 is none |
| `cutaway(object, opens)` | Whether it opens where it [hides a character](cutaways.md) from the camera. False by default |
| `opacity(object, value)` | 1 is solid and 0 is hidden. Between them the copy is blended and casts no shadow |
| `parameters(object, numbers)` | The four numbers that a [surface shader of yours](shaders.md) reads, for this copy alone. `std::nullopt` goes back to those of its material |
| `show(object, visible)` | Hides or shows it and keeps everything else |
| `show(object, part, visible)` | Hides or shows one of the model's draws, in load order. False for a stale handle or a part past the end |
| `detail(pixels)` | How far a simpler version may move the surface of a [distant model](lod.md#models-on-a-stage) on screen. 0.5 by default. 0 draws every triangle |
| `reshape(model, first, vertices)` | Rewrites vertices of a static model in place, from vertex `first`, and refits the bounds of the parts they touch. Every copy changes. Throws for an animated model, a range past the end or a vertex that is not finite. [Terrain](terrain.md) uses it |
| `play(object, clip, loop, fadeSeconds)` | Starts a clip on an animated copy |
| `shareClips(model, library, travelScale)` | Lets a model play the clips of another one [with the same skeleton](playback.md#one-library-of-clips-for-many-characters) |
| `fitBodyShade(model, most)`, `bodyShade(eye, distance)` | Wraps a model in capsules, then gives those of its visible copies for [shade under characters](body-shade.md) |
| `player(object)` | The copy's `animation::Player`, for [layers, aiming and reaching](../raysynapse/animation/README.md#control-playback) |
| `face(object)` | The copy's [face](faces.md): expressions, blinks, gaze and speech. Null without joints |
| `swing(object, parts)` | Lets [hair, ears and straps](swinging-parts.md) of the copy swing |
| `finish(object, work)` | Your own `animation::Finish`, which changes the pose after the clips and before the face and what swings. `nullptr` takes it away |
| `visible(object)` | Whether the copy is shown (`show` is true and `opacity > 0`). False for stale or foreign handles |
| `modelOf(object)`, `modelName(model)`, `clipName(model, clip)` | A copy's model handle, a loaded model's name or a clip name. Empty on stale or foreign handles |
| `objects()` | A snapshot of every live object (`Stage::ObjectInfo`: handles, model name, transform, visibility, clip and driven state) in slot order |
| `remove(object)` | Takes the copy away |
| `unload(model)` | Removes the model, every copy of it and its textures |
| `pick(ray)` | The nearest shown copy that a ray meets, with the part, distance, point, normal and texture place. Tested against the triangles in the pose of the last `update` |
| `materials(model)`, `material(model, "Name")` | The model's materials, shared by all its copies. Change colours, roughness, `shader` and `parameters` freely. Keep the three map numbers |
| `bounds(model, low, high)` | The model's size in its own units, to scale and stand it. With a clip and a time it gives the bounds of that pose |

- **Handles.** Keep the handle and look up the object or material when needed. It belongs to the stage that issued it. Use your own IDs for saved games. Rebuild consumers after updating from the original two-field handles.
- **Borrowed views.** Names from `modelName`, `clipName` and `objects()` stay valid until the owning model is unloaded or the stage is destroyed. Material pointers and spans borrow the scene's storage, so reacquire them after loading. Discard a player pointer when its copy is removed.

### Change a texture while the game runs

Give one material another image, for example a change of clothes. Every copy shows it after the next `sync`. `image` holds your pixels, with every mip level packed one after another.

```cpp
render::Texture image{"Red coat", 256, 256, 1, render::Format::srgb8, std::move(pixels)};
if (!stage.retexture(robot, "Jacket", std::move(image)))
    std::cout << "This model has no material called Jacket\n";
// stage::Map::normal and stage::Map::surface replace the normal map and the
// occlusion, roughness and metal map. Those take linear images such as Format::rgba8.
```

It works with CPU and GPU animation, render targets and shadow pages. Another material that shared the old image keeps it. For two groups in different clothes, load the model twice.

### Pose crowds on the GPU

By default the stage poses animated vertices on the CPU and sends them each frame. Pose a handful of characters on the CPU and a crowd on the GPU.

```cpp
stage::Stage stage({}, stage::Skin::gpu);
gpu::Quality quality{.photometric = true};
quality.skinning = stage.skinning(); // The stage owns it. Create the stage first and destroy it last.
gpu::Pipeline pipeline(stage.scene(), config, quality);
```

```cmake
raysynapse_stage_skinning(my-game) # The compute shader, next to the other shaders.
```

The other calls and the picture stay the same, and shape keys work. Give `stage.skinning()` to every pipeline that draws this stage.

### Share one GPU pose across cameras

With the [GPU Stage setup](#pose-crowds-on-the-gpu), check the [animation result](stage-recovery.md) each tick, then sync once. Use packed motion. Draw all [views](display.md), such as a monitor and the main view, with that pose before presenting. Load new parts between frames. [Signal Crossing](../examples/stage-check/README.md#signal-crossing) works this way. For the CPU control, use `Skin::cpu` and a fresh pipeline with the resulting null skinning pointer.

### Budgets

A stage has upper bounds, so a bug that spawns for ever stops with a clear message before it fills the graphics memory. Pass your own to the constructor or change them later with `stage.budget(next)`.

| `Budget` member | Default | Counts |
|---|---|---|
| `vertexBytes` | 256 MiB | 64 bytes a vertex. Every animated copy has its own |
| `indexBytes` | 128 MiB | 4 bytes an index, with the simpler versions of each model where they fit. Every animated copy has its own |
| `textureBytes` | 512 MiB | Texture data as stored in the models, mip levels included. An image that several models bring counts once. Images that [stream](virtual-geometry.md#read-the-detail-while-you-play) use what the others leave |
| `draws` | 65,536 | One for each material of each copy |
| `materials` | 4,096 | Across loaded models |
| `gpuVertices` | `Skinning::MAX_VERTICES` | Growth of the GPU animation range including holes |
| `editBytes` | Unlimited | [Bulk changes per sync](stage-recovery.md#limit-bulk-edits) including rest data for GPU spawns |

`stage.stats()` reports models, copies, draws and bytes in use. Past a bound, `stage::Full` names it:

```cpp
try {
    enemies.push_back(stage.spawn(robot, place));
} catch (const stage::Full& full) {
    // full.budget == "vertexBytes"
    // "The vertex budget of 256 MiB is full: 250 MiB in use and 9 MiB more needed. Remove something or raise Budget::vertexBytes"
}
```

### Keep room for what comes later

When a static model arrives and no room is spare, the stage moves every animated vertex up, a long frame with a crowd. Reserve the most vertex bytes and parts your static models hold at one time before the crowd comes:

```cpp
stage::Stage stage({}, stage::Skin::gpu);
stage.reserve(1 << 20, 256); // A mebibyte of vertices and 256 parts for scenery that loads later.
```

`stage.stats().moves` stays at zero when the room was enough. The room counts against no budget until used.

### Add large things over several frames

One `sync` sends everything since the last, so add one piece a frame:

```cpp
// Each frame: at most one decoded block joins the scene.
if (loads.poll() == assets::LoadStatus::ready)
    if (auto block = loads.take()) {
        const auto model = stage.load(std::move(*block));
        (void)stage.spawn(model, where);
        loads.submit(assets::Source::file(nextFile), assets::sceneDecoder()); // The next one decodes meanwhile.
    }
```

`loads` is an [`assets::Stream<render::Scene>`](loading.md), which decodes on a worker thread on Windows. Spawn a crowd a few characters a frame.

## Cost

- **Moving copies.** Thousands of moving copies cost about a millisecond of main-thread time a frame.
- **Small changes.** Native Vulkan can queue 4 MiB of edits in order across views. See the [device edit contract](../raysynapse/device/README.md#edit-a-scene-under-its-pipeline).
- **Growing and replacements.** Old buffers stay alive until GPU work finishes. Vulkan waits on growth and binding changes. Large vertex buffers can use device-local memory with 16 MiB transfers.
- **One sync per batch.** Many blocks in one frame take longer.
- **GPU posing.** Each joint uses 48 bytes, or 96 with packed motion. GPU skinning lowers crowd CPU work and reserves GPU memory. Check `skinning` bytes after edits.
- **Mirrored copies.** The first mirrored copy of a static model adds one reversed set of indices to `indexBytes`, shared by all mirrored copies.
- **Textures.** Models that bring the same image, or get it with `retexture`, share one until the last of them is unloaded.
- **`objects()`** allocates only when called.

[Measured frame times](progress.md#spawn-and-remove-models-without-a-pause).

## Limits

- **One stage serves one pipeline at a time.** A pipeline created later uploads the whole scene itself.
- **Raster only.** Bends, ray tracing and `Quality::materialMaps` exclude scene edits.
- **A single very large model** still arrives in one frame.
- **A model keeps the shape of its file.** Parts move separately only if the file animates them.
- **GPU posing** poses at most 8,388,480 vertices at once. `stage.scene().vertices` keeps the rest pose. Use `stage.pick(ray)` for hit tests, or `stage.pick(ray, among)` to skip copies. [GPU skinning](skinning.md) is experimental and has not passed [qualification](qualification.md).
- **Device buffers.** All vertices share one buffer. `pipeline.limits()` gives its largest size, 4 GB on Direct3D 12. In a browser the starter's [support.js](../examples/starter/template/host/web/support.js) asks for the largest that the adapter has. A page that asks for nothing gets 256 MB, about 4 million vertices.
- **HUD textures.** On D3D12 a HUD sprite shows a scene texture present at first HUD use. WebGPU and native Vulkan bind current textures on the next frame.
- **No lights, cameras, sound or physics.** A [level](levels.md) brings lights and cameras.
- **`pick` reads every triangle** of a copy whose box the ray crosses. Call it for a click or a shot, not hundreds of times a frame.
- **Release the scene only after device work has retired.**

## When it fails

- **`stage::Full`.** Loading, spawning or reserving past a bound throws and changes nothing. Remove something or raise the bound it names. For `gpuVertices`, remove a copy or use a CPU stage.
- **`Scene vertices need 296 MB. This device allows 256 MB in one buffer`.** A `std::length_error`. The scene on the device stays as it was. Load less, or read `pipeline.limits()` first.
- **`sync` throws.** The device rejected the edit. The pending changes are kept for retry. Resolve it before drawing.
- **`load` throws.** The file cannot be read. The stage stays as it was.
- **A call returns false, null or empty.** The handle is stale or from another stage. `alive` and `loaded` report false after `remove` or `unload`, even when the slot is reused. `where` returns the identity transform on a miss, so check `alive` if identity is a valid placement. Spawning from an unloaded model throws.
- **`retexture` fails.** False for an unknown material or a model that is gone. `std::invalid_argument` for bytes that do not match the size an sRGB image where a linear one belongs, or `Map::scatter` on a material that is not [skin](skin.md). `stage::Full` for a full `textureBytes`. Nothing changes.
- **A pipeline throws `std::invalid_argument` about skinning.** A `Skin::gpu` stage needs `quality.skinning = stage.skinning()`, or its characters would stand still.
- **`Pipeline::edit` throws and names a setting.** Turn off bends, ray tracing or `Quality::materialMaps`.
- **A long frame when scenery arrives.** `stage.stats().moves` is above zero. Reserve more room.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#load-and-spawn-models)
