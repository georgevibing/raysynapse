# Draw scanned and sculpted models

Use models with millions of triangles as they come from the scanner or the sculpting tool, and trees with every leaf. Virtual geometry cuts them into small pieces. The graphics card picks the detail of each one and skips what is hidden. Where it cannot run, the [detail levels](lod.md) of the same file draw.

## Turn it on

**Virtual geometry is on by default.** The next build gives each model with 10,000 triangles or more the pieces it needs, and plants from 1,000. Put a detailed model in `models/` and walk around it. To compare, change `set(GAME_VIRTUAL_GEOMETRY ON)` to `OFF` in CMakeLists.txt and detail levels draw everything. In your own loop `q.virtualGeometry = 0;` does the same.

### In your own loop

Import again and create the pipeline with shadow pages; `raysynapse_stage_photometric` stages the shaders.

```cpp
raysynapse::gpu::Quality q{.photometric = true};
q.shadowPages = 4;       // Virtual geometry needs shadow pages. The sun cascades use them.
q.virtualGeometry = 256; // The default: the most megabytes for the pieces of all models. 0 is off.
```

The [importer](import-support.md) decides for each mesh. `--virtual-geometry` makes pieces of every mesh and `--no-virtual-geometry` of none.

A [stage](stage.md) does the rest. `stage.detail(1)` allows an error of one pixel, as for detail levels. A smaller number draws more triangles.

Without a stage, put the model's pieces in `Scene::clusters` and set `style.clusters` and `style.clusterError` in the `configure` of your draw policy. Keep `style.firstIndex` and `style.indexCount` on an ordinary version. It draws where the pieces cannot.

### Read the detail while you play

A model can leave its small pieces and the large versions of its images on the disk or the server. The game starts sooner and holds only what the camera needs. In the starter, set `GAME_STREAM_MODELS` to `ON` in CMakeLists.txt. In your own loop, import with `--stream`. It writes `town.pages` beside `town.pack`.

```cpp
#include <raysynapse/assets/pages.hpp> // Link RaySynapse::assets-stream.

auto town = stage.load(pack, "town", raysynapse::assets::openPages("models/town.pages"));
```

A [level](levels.md) has one such file for all its models. Pass it to `readLevel`. In a browser the path is an address on your server. In [TypeScript](typescript.md), `load('town.pack')` finds the file by itself.

Pieces share `q.virtualGeometry`. Images share what `Budget::textureBytes` of the [stage](stage.md#budgets) leaves them, and `stage.images()` tells how many of them wait. Animated models stream too.

### Animated models

A [stage](stage.md) draws them from pieces that bend with the joints. This starts when the view has a still model drawn from pieces or enough animated triangles (350,000 in a browser, 450,000 on Windows). Smaller crowds alone use the [simpler versions](lod.md#animated-models-on-a-stage).

At Medium their shadows come from pieces too, and at High on a card that cannot trace rays. That saves the most time. A card that [traces shadows](ray-traced-shadows.md) bends bodies for its rays and maps. Low has no shadow pages.

Without a stage, also set `style.joints` to the matrices that posed the draw's own triangles, and keep them until the frame is drawn.

### Trees and grass in the wind

Give the leaves a [shader that moves vertices](shaders.md#move-the-surface) and say how far it moves them.

```cpp
material.shader = 0;          // The first of q.shaders, staged with VERTEX.
material.displacement = .3f;  // The farthest it moves a vertex, in mesh units.
```

Leaves, shadows and motion follow the wind at every distance, and a far crown stays as full as a near one.

### See what draws

```cpp
const auto state = pipeline.virtualGeometry();
if (state.technique != raysynapse::gpu::GeometryTechnique::clusters)
    std::cerr << "Detail levels draw. " << state.reason << '\n';
```

| Field | What it says |
|---|---|
| `technique` | `off`, `levels` or `clusters` |
| `reason` | The setting or the limit of the device in the way. With `clusters`: how many objects in view kept their triangles, and why the first one did, as in `1 draw from triangles: Shape keys move it`. Then the same for shadows, as in `24 shadows from triangles: Effects::rayShadows poses triangles for its rays` |
| `used`, `capacity` | Bytes of pieces on the graphics card, and the room for them |
| `working` | Bytes of the lists |
| `missing` | Models without room for even their simplest pieces. They draw their detail levels |
| `waiting` | Pieces that the view wants and that are not there yet. Coarser ones draw meanwhile. It follows the picture by up to three frames, so draw four after a cut before you read it. In a browser also models whose memory has not come yet |
| `stage.images().waiting` | Images that still draw blurred, and new ones until a view has drawn eight frames. Behind a loading screen, draw the scene for eight frames and open at 0. Without a view it is 0. After a cut draw eight frames before you read it |
| `failed`, `error` | Pieces that could not be read, and why |
| `clusters`, `triangles` | What a frame a moment ago drew, for the camera and the shadows |
| `coarser`, `coarserShadows` | Over 1 when more triangles were needed than fit, for the picture or for a shadow in it. Shadows then take a larger error, and the picture after them. Three frames late, as `full` |

The starter writes `technique` and `reason` to its [state](agents.md) as `rendering.geometry` and `rendering.geometryReason`. [TypeScript](typescript.md) has `virtualGeometry` and reports `renderer.stats.geometry`; it needs an imported pack, not a direct `.glb`.

Set `effects.finish.layer = raysynapse::gpu::PictureLayer::clusters` to see each cluster in its own colour ([picture layers](picture-layers.md)).

## Cost

- **Time.** The cost follows the picture and hardly the model. A town of 1.6 billion triangles takes 1.4 to 1.9 ms on an RTX 4090 at 1920 × 1080. Detail levels take 1.9 to 3.8, even with [hidden objects](culling.md) skipped. [All times](engineering/dense-scenes.md#where-we-stand). In a browser that town takes up to 13% less time than with detail levels, and an open field up to 17% more. No slower card has been measured there yet.
- **Graphics memory.** It follows the scene, and a game without such models pays nothing. A million triangles take about 27 MB. The lists take about 25 MB in a small scene and up to 232 MB in a forest.
- **Animated models.** Each copy keeps its own data. Drawing a crowd for the first time costs extra work on the processor. A browser can keep drawing simpler versions while it prepares the pieces. [Crowd measurements](progress.md#the-browser-rule-for-animated-models).
- **Download.** Clusters make the [character file larger](lod.md#cost). For a game with a few characters and no still models drawn from pieces, consider importing with `--no-virtual-geometry`.
- **Streaming.** A pack shrinks to about a twentieth, and its detail lies beside it. A new view starts coarse and is sharp within half a second from a fast disk. Pieces and images each move at most 8 MB a frame, so no frame waits. Compressed images take twice the disk space.
- **Files.** A model with pieces has a file about 85% larger and takes twice as long to import. The shaders add 10 KB to a compressed browser download.
- **Start.** A browser starts such a scene up to half a second later. Placing a model takes 0.3 ms for each 100,000 triangles, there 0.5.
- **Processor.** Visits each object once a frame, skipping hidden pieces.

## Limits

- **Only models from a file.** Meshes made in code, models changed with `Stage::reshape` and files of an older importer draw as before.
- **Parts of an animated model that shape keys or a shader move keep their triangles.** The rest draws from pieces beside them. Nothing skips a hidden one yet.
- **Some draws keep their detail levels:** see-through surfaces, wireframes, [outlined](outlines.md) objects, moving vertices without a `displacement`, and models with [baked light](baked-light.md) for each vertex.
- **Some settings turn it off for the whole pipeline.** `reason` then names the one: no photometric raster, no shadow pages, ray tracing, `directionalRefinement`, `jointFiltering`, `differentialMotion`, `sampleCutouts`, `materialMaps`, `atmosphere`, `computeBend` or `Scene::thin`.
- **A browser needs compute shaders with eight storage buffers.** Compatibility mode draws the detail levels.
- **At most 65,536 objects with pieces, and 262,144 joints of animated models, in a view.** The rest draw their detail levels.
- **A model that streams has a coarser fallback.** Where virtual geometry cannot run, it draws about 5% of its triangles, and never fewer than 10,000. `--fallback 0.2` keeps 20%. Animated models keep every triangle.
- **Images stream from 512 texels**, as colour, normal and roughness maps. Smaller ones and the maps of coats, cloth and skin load with the model.
- **Ray tracing, `materialMaps` and `computeBend` keep streamed images blurred.** They refuse scene edits. Import without `--stream` there.
- **At most 16 million triangles a frame.** A denser view takes a little more error everywhere.
- **A crowd that comes into view at once can be coarser for some frames**, mostly with finer detail than `stage.detail(0.25)`. No model is missing, except in [one rare case](progress.md#a-crowd-without-holes).
- **Fine relief of a scan can look too crisp in the distance.** `stage.detail(0.5)` cures that and costs a dense scene a quarter more time.

## When it fails

- **`technique` is `levels`, or `reason` is not empty.** Change what `reason` names, or leave it: the picture is complete.
- **`reason` says that its shaders are not staged.** Add `raysynapse_stage_photometric` or `raysynapse_stage_virtual_geometry` to CMakeLists.txt and build again. `raysynapse_stage_baked_light` comes last.
- **`reason` says that no model has clusters.** Import a model again. A small one needs `--virtual-geometry`.
- **`reason` says that clusters are not in GPU memory yet, or that the browser is still compiling.** Wait a moment.
- **Leaves vanish at the edge of the picture or lose their shadow.** Raise `displacement` to the size of the movement.
- **`reason` names too little free memory.** Detail levels or coarser pieces draw. It tries again after 300 frames, a scene edit or in a new pipeline.
- **`missing` is not 0, or `waiting` stays above 0.** The pieces need more room. Raise `virtualGeometry`, or load fewer different models at once.
- **`failed` is not 0.** `error` names the file. Put the `.pages` file of the same import beside the pack. Coarser pieces and images stay until a new try.
- **An image stays blurred.** If `wanted` in `stage.images()` is over `room`, raise `textureBytes` or import with `--textures compressed`.
- **Loading says that the detail is in the `.pages` file.** Pass `openPages()` as above.
- **`coarser` stays above 1, or `full` stays true.** The view needs more than 16 million triangles. With `full`, pieces are missing. Raise `stage.detail()`.

[How it works](engineering/how-it-works.md#virtual-geometry) · [Measured beside Unreal](engineering/dense-scenes.md)
