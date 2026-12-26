# Draw scanned and sculpted models

Use a model with millions of triangles as it comes from the scanner or the sculpting tool, and trees with every leaf. Virtual geometry cuts them into small pieces. The graphics card picks the detail of each one and skips what is hidden. Where it cannot run, the [detail levels](lod.md) of the same file draw.

## Turn it on

**Virtual geometry is on by default.** The next build gives each model with 10,000 triangles or more the pieces it needs, and plants from 1,000. Put a detailed model in `models/` and walk around it. To compare, change `set(GAME_VIRTUAL_GEOMETRY ON)` to `OFF` in CMakeLists.txt and detail levels draw everything. In your own loop `q.virtualGeometry = 0;` does the same.

### In your own loop

Import your models again and create the pipeline with shadow pages. `engine_stage_photometric` already stages the shaders.

```cpp
engine::gpu::Quality q{.photometric = true};
q.shadowPages = 4;       // Virtual geometry needs shadow pages. The sun cascades use them.
q.virtualGeometry = 256; // The default: the most megabytes for the pieces of all models. 0 is off.
```

The [importer](import-support.md) decides for each mesh. `--virtual-geometry` makes pieces of every mesh and `--no-virtual-geometry` of none.

A [stage](stage.md) does the rest. `stage.detail(1)` allows an error of one pixel, as for detail levels. A smaller number draws more triangles.

Without a stage, put the model's pieces in `Scene::clusters` and set `style.clusters` and `style.clusterError` in the `configure` of your draw policy. Keep `style.firstIndex` and `style.indexCount` on an ordinary version. It draws where the pieces cannot.

### Read the detail while you play

A model can leave its small pieces and the large versions of its images on the disk or the server. The game starts sooner and holds only what the camera needs. In the starter, set `GAME_STREAM_MODELS` to `ON` in CMakeLists.txt. In your own loop, import with `--stream`. It writes `town.pages` beside `town.pack`.

```cpp
#include <engine/assets/pages.hpp> // Link engine::assets-stream.

auto town = stage.load(pack, "town", engine::assets::openPages("models/town.pages"));
```

A [level](levels.md) has one such file for all its models. Pass it to `readLevel`. In a browser the path is an address on your server. In [TypeScript](typescript.md), `load('town.pack')` finds the file by itself.

Pieces share `q.virtualGeometry`. Images share what `Budget::textureBytes` of the [stage](stage.md#budgets) leaves them, and `stage.images()` tells how many of them wait. This works for animated models too.

### Animated models

On Windows a [stage](stage.md) draws them from pieces that bend with the joints, in a view with a still model from pieces or with 450,000 triangles of animated models. We found that number on one graphics card. Shadows, other views and browsers use the file's [simpler versions](lod.md#animated-models-on-a-stage).

Without a stage, also set `style.joints` to the matrices that posed the draw's own triangles, and keep them until the frame is drawn.

### Trees and grass in the wind

Give the leaves a [shader that moves vertices](shaders.md#move-the-surface) and say how far it moves them.

```cpp
material.shader = 0;          // The first of q.shaders, staged with VERTEX.
material.displacement = .3f;  // The farthest it moves a vertex, in mesh units.
```

Leaves, shadows and motion follow the wind at every distance, and a crown far away stays as full as near the camera.

### See what draws

```cpp
const auto state = pipeline.virtualGeometry();
if (state.technique != engine::gpu::GeometryTechnique::clusters)
    std::cerr << "Detail levels draw. " << state.reason << '\n';
```

| Field | What it says |
|---|---|
| `technique` | `off`, `levels` or `clusters` |
| `reason` | The setting or the limit of the device in the way. With `clusters`: how many objects in view kept their triangles, and why the first one did, as in `1 draw from triangles: Shape keys move it` |
| `used`, `capacity` | Bytes of pieces on the graphics card, and the room for them |
| `working` | Bytes of the lists |
| `missing` | Models without room for even their simplest pieces. They draw their detail levels |
| `waiting` | Pieces that the view wants and that are not there yet. Coarser ones draw meanwhile. It follows the picture by up to three frames, so draw four after a cut before you read it |
| `stage.images().waiting` | Images that still draw blurred, and new ones until a view has drawn eight frames. Behind a loading screen, draw the scene for eight frames and open at 0. Without a view it is 0. After a cut draw eight frames before you read it |
| `failed`, `error` | Pieces that could not be read, and why |
| `clusters`, `triangles` | What a frame a moment ago drew, for the camera and the shadows |
| `coarser`, `coarserShadows` | Over 1 when a frame needed more triangles than fit. Shadows then take a larger error, and the picture after them |

The starter writes `technique` and `reason` to its [state](agents.md) as `rendering.geometry` and `rendering.geometryReason`. The [TypeScript package](typescript.md) has the option `virtualGeometry` and reports `renderer.stats.geometry`. It needs an imported pack, because a `.glb` that it loads directly has no pieces.

## Cost

- **Time.** The cost follows the picture and hardly the model. A town of 1.6 billion triangles takes 1.4 to 1.9 ms on an RTX 4090 at 1920 × 1080. Detail levels take 1.9 to 3.8, even with [hidden objects](culling.md) skipped. [All times](engineering/dense-scenes.md#where-we-stand). In a browser a frame of that town takes 6 to 33% less time than with detail levels. In an open field with little to skip it takes 3 to 20% more. `q.virtualGeometry = 0;` draws the detail levels for such a game. The graphics card itself can take longer than with detail levels, by up to 0.4 ms in a town and 0.6 in an open field. No slower card has been measured in a browser yet.
- **Graphics memory.** It follows the scene, and a game without such models pays nothing. A million triangles take about 27 MB. The lists take about 25 MB in a small scene and up to 232 MB in a forest.
- **Animated models.** Each copy of 210,000 triangles keeps about 48 MB in main memory, much for a phone. [Its file grows too](lod.md#cost). When a crowd comes into view, one frame [takes the processor 1.5 ms longer](engineering/virtual-characters.md#a-crowd-that-comes-into-view), and more on a slow one.
- **Streaming.** A pack shrinks to about a twentieth, and its detail lies beside it. A new view starts coarse and is sharp within half a second from a fast disk. Pieces and images each move at most 8 MB a frame, so no frame waits. Compressed images take twice their size on the disk.
- **Files.** The file of a model with pieces grows by about 85%, and its import takes about twice as long. The shaders add 10 KB to a compressed browser download.
- **Start.** A scene that has such models when the pipeline starts takes up to half a second longer in a browser.
- **Processor.** Hidden pieces cost it nothing. It still visits every object once a frame.

## Limits

- **Only models from a file.** Meshes made in code and models changed with `Stage::reshape` draw as before, in the same picture. So do files of an older importer.
- **Parts of an animated model that shape keys or a shader move keep their triangles.** The rest draws from pieces beside them. Nothing skips a hidden one yet.
- **Some draws keep their detail levels:** see-through surfaces, wireframes, [outlined](outlines.md) objects and moving vertices without a `displacement`.
- **Some settings turn it off for the whole pipeline.** `reason` then names the one: no photometric raster, no shadow pages, ray tracing, `directionalRefinement`, `jointFiltering`, `differentialMotion`, `sampleCutouts`, `materialMaps`, `bakedLight`, `atmosphere`, `computeBend` or `Scene::thin`.
- **A browser device needs compute shaders with eight storage buffers.** A device in compatibility mode draws the detail levels.
- **At most 65,536 objects with pieces, and 262,144 joints of animated models, in a view.** The rest draw their detail levels.
- **A model that streams has a coarser fallback.** Where virtual geometry cannot run, it draws about 5% of its triangles, and never fewer than 10,000. `--fallback 0.2` keeps 20%. Animated models keep every triangle.
- **Images stream from 512 texels**, as colour, normal and roughness maps. Smaller ones and the maps of coats, cloth and skin load with the model.
- **A pipeline that refuses scene edits keeps streamed images blurred.** Ray tracing, `materialMaps` and `computeBend` do. Import without `--stream` there.
- **At most 16 million triangles a frame.** A denser view takes a little more error everywhere. `coarser` tells how much.
- **Fine relief of a scan can look a little crisper in the distance** than it is. Set `stage.detail(0.5)` where you see it. A dense scene then takes about a quarter more time.

## When it fails

- **`technique` is `levels`.** Read `reason`. Change the setting it names, or leave it: the picture is complete either way.
- **`reason` says that its shaders are not staged.** Add `engine_stage_photometric` or `engine_stage_virtual_geometry` to CMakeLists.txt and build again.
- **`reason` says that no model has clusters.** Import a model again. A small one needs `--virtual-geometry`.
- **`reason` says that the browser is still compiling, or that no frame has drawn the models yet.** Wait a moment.
- **Leaves vanish at the edge of the picture or lose their shadow.** `displacement` is smaller than the movement. Raise it.
- **`reason` names too little free memory.** Detail levels draw. It tries again after 300 frames or a scene edit.
- **`missing` is not 0, or `waiting` stays above 0.** The pieces need more room. Raise `virtualGeometry`, or load fewer different models at once. Copies of one model share its pieces.
- **`technique` is `clusters` and `reason` is not empty.** Some objects drew their triangles, and it names what is in the way. The picture is complete either way.
- **`failed` is not 0.** `error` names the file. Put the `.pages` file of the same import beside the pack. The coarser pieces and images stay, and the renderer tries again.
- **An image stays blurred.** Read `stage.images()`. If `wanted` is over `room`, raise `textureBytes` or import with `--textures compressed`.
- **Loading says that the detail is in the `.pages` file.** Pass `openPages()` as above.
- **`coarser` stays above 1, or `full` is true.** The view needs more than 16 million triangles. With `full` some pieces are missing in the picture. Raise `stage.detail()`.

[How it works](engineering/how-it-works.md#virtual-geometry) · [Measured beside Unreal](engineering/dense-scenes.md)
