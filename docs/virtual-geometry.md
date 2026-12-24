# Draw scanned and sculpted models

Use a model with millions of triangles as it comes from the scanner or the sculpting tool, and trees with every leaf. Virtual geometry cuts them into small pieces. The graphics card picks the detail of each one and skips what is hidden. Where it cannot run, the [detail levels](lod.md) of the same file draw.

## Turn it on

**Virtual geometry is on by default.** The next build gives each static model with 10,000 triangles or more the pieces it needs, and plants from 1,000. Put a detailed model in `models/` and walk around it. To compare, change `set(GAME_VIRTUAL_GEOMETRY ON)` to `OFF` in CMakeLists.txt and detail levels draw everything. In your own loop `q.virtualGeometry = 0;` does the same.

### In your own loop

Import your models again and create the pipeline with shadow pages. `engine_stage_photometric` already stages the shaders.

```cpp
engine::gpu::Quality q{.photometric = true};
q.shadowPages = 4;       // Virtual geometry needs shadow pages. The sun cascades use them.
q.virtualGeometry = 256; // The default: the most megabytes for the pieces of all models. 0 is off.
```

The [importer](import-support.md) decides for each mesh. `--virtual-geometry` makes pieces of every static mesh and `--no-virtual-geometry` of none.

A [stage](stage.md) does the rest. `stage.detail(1)` allows an error of one pixel, as for detail levels. A smaller number draws more triangles.

Without a stage, put the model's pieces in `Scene::clusters` and set `style.clusters` and `style.clusterError` in the `configure` of your draw policy. Keep `style.firstIndex` and `style.indexCount` on an ordinary version. It draws where the pieces cannot.

### Trees and grass in the wind

Give the leaves a [shader that moves vertices](shaders.md#move-the-surface) and say how far it moves them.

```cpp
material.shader = 0;          // The first of q.shaders, staged with VERTEX.
material.displacement = .3f;  // The farthest it moves a vertex, in mesh units.
```

Leaves, shadows and motion follow the wind at every distance. A crown far away draws fewer and larger leaves, so it stays as full as it is near the camera.

### See what draws

```cpp
const auto state = pipeline.virtualGeometry();
if (state.technique != engine::gpu::GeometryTechnique::clusters)
    std::cerr << "Detail levels draw. " << state.reason << '\n';
```

| Field | What it says |
|---|---|
| `technique` | `off`, `levels` or `clusters` |
| `reason` | The setting or the limit of the device in the way |
| `used`, `capacity` | Bytes of pieces on the graphics card, and the room for them |
| `working` | Bytes of the lists |
| `missing` | Models that found no room. They draw their detail levels |
| `clusters`, `triangles` | What a frame a moment ago drew, for the camera and the shadows |
| `coarser`, `coarserShadows` | Over 1 when a frame needed more triangles than fit. Shadows then take a larger error, and the picture after them |

The starter writes `technique` and `reason` to its [state](agents.md) as `rendering.geometry` and `rendering.geometryReason`. The [TypeScript package](typescript.md) has the option `virtualGeometry` and reports `renderer.stats.geometry`. It reads the pieces from a pack that you import ahead of time. A `.glb` that it loads directly has none.

## Cost

- **Time.** The cost follows the picture and hardly the model. A town of 1.6 billion triangles takes 1.4 to 1.9 ms on an RTX 4090 at 1920 × 1080. Detail levels take 1.9 to 3.8, even with [hidden objects](culling.md) skipped. [All times](engineering/dense-scenes.md#where-we-stand).
- **Graphics memory.** It follows the scene, and a game without such models pays nothing. A million triangles take about 27 MB. The lists take about 25 MB in a small scene and up to 232 MB in a forest.
- **Files.** The file of a model with pieces grows by about 85%, and its import takes about twice as long. The shaders add 10 KB to a compressed browser download.
- **Start.** A scene that has such models when the pipeline starts takes up to half a second longer in a browser. One that loads the first later does not wait. Detail levels draw until the browser is ready.
- **Processor.** Hidden pieces cost it nothing. It still visits every object once a frame.

## Limits

- **Only static models from a file.** Animated models, meshes made in code and models changed with `Stage::reshape` draw as before, in the same picture.
- **Some draws keep their detail levels.** These are see-through surfaces, wireframes, objects with an [outline](outlines.md) and moving vertices without a `displacement`.
- **Some settings turn it off for the whole pipeline.** `reason` then names the one: no photometric raster, no shadow pages, ray tracing, `directionalRefinement`, `jointFiltering`, `differentialMotion`, `sampleCutouts`, `materialMaps`, `bakedLight`, `atmosphere`, `computeBend` or `Scene::thin`.
- **A browser device needs compute shaders with eight storage buffers.** WebGPU promises them. A device in compatibility mode draws the detail levels.
- **At most 65,536 objects with pieces.** The rest draw their detail levels.
- **All pieces of a loaded model stay in memory.** They do not load from disk while you play yet.
- **At most 16 million triangles a frame.** A denser view, such as a forest from above, takes a little more error everywhere. `coarser` tells how much.
- **Fine relief of a scan can look a little crisper in the distance** than it is, for example the joints of a wall. Lower `stage.detail()` to 0.5 where you see it.

## When it fails

- **`technique` is `levels`.** Read `reason`. Change the setting it names, or leave it: the picture is complete either way.
- **`reason` says that its shaders are not staged.** Add `engine_stage_photometric` or `engine_stage_virtual_geometry` to CMakeLists.txt and build again.
- **`reason` says that no model has clusters.** Import a model again. A small one needs `--virtual-geometry`.
- **`reason` says that the browser is still compiling, or that no frame has drawn the models yet.** Wait a moment. It changes over by itself.
- **Leaves vanish at the edge of the picture or lose their shadow.** `displacement` is smaller than the movement. Raise it.
- **`missing` is not 0.** Raise `virtualGeometry`, or load fewer different models at once. Copies of one model share its pieces.
- **`coarser` stays above 1.** The view needs more than 16 million triangles. Raise `stage.detail()`.
- **`full` is true.** Even the largest error did not make the frame fit, and some pieces are missing in it. Raise `stage.detail()`.

[How it works](engineering/how-it-works.md#virtual-geometry) · [Measured beside Unreal](engineering/dense-scenes.md)
