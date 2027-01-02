# Tidal Relay

Pilot a wind-up tug through a coral lagoon. Collect stranded lantern buoys, tow them to the lighthouse in the middle and clear five tides before the clock or the hull runs out.

[Play in a WebGPU browser](https://raysynapse.com/tidal-relay/) · [See the source](main.cpp)

## Build and play

From the repository root, run `./dev orbit` or `./dev.cmd orbit` in PowerShell. Add `--web` for Chromium WebGPU on Windows. The [launcher](../../docs/dev.md) serves the browser version on other hosts. Follow the [build guide](../../docs/build.md#build-from-source) for the compiler and shader tools. The models are in the repository, so no build needs Blender. Node compiles them, so run `pnpm install --frozen-lockfile` once in the repository root.

- **Windows D3D12** · In an x64 developer prompt, `make orbit` builds and tests. Launch `out/orbit/player/orbit.exe`.
- **Chromium WebGPU** · With Emscripten active, run `make orbit-web` then `make orbit-serve`. Open the printed address, usually `http://127.0.0.1:8080/`. Use `make orbit-serve PORT=8081` if busy. Opening the HTML file directly does not work.

| Input | Result |
|---|---|
| WASD or arrows | Steer |
| Hold the left button or a finger | Steer toward that place |
| Space, or a second finger on the web | Dash. Costs half of the spring |
| Enter, Space or click | Start, or sail again after a result |
| P | Pause or resume. Losing focus also pauses. On a phone a tap resumes |
| R | Restart from the first tide |
| Backtick | Enter free flight or return to the overhead view. Play waits. WASD moves, Q and E change height, dragging looks |
| Escape | Quit on Windows |

## Bend the wings

Try `./dev.cmd orbit -- --flex` or [play with it in a browser](https://raysynapse.com/tidal-relay/?flex). Start the game and watch for the mantas crossing the tow line. The turquoise sweep and cream spot on one fin follow its curve as the school banks. The opposite wing is unmarked. The surrounding reef continues to replace meshes.

- **Flex** adds a travelling bend to the existing flaps. The school shares one deforming pair of fins, with individual flaps and steering. The [wing geometry](manta.hpp) uses [surface bindings](../../docs/fx.md#print-on-a-bending-mesh). The [pattern](reef.hpp) comes from an original 128 × 128 mask generated at startup. [Gardens](gardens.hpp) submits poses and page replacements through [one stream](../../docs/streaming.md#animate-vertices-while-pages-change).
- **MSAA** uses four coverage samples to smooth edges and is on by default. It does not accumulate history or stabilize highlights within a triangle. Use `--msaa1` or the `msaa1` query flag for one sample on a slow device. The count stays the same until the next start.
- Drop `--flex` or the `flex` query flag to keep only rigid flapping. If the projection misses a replacement fin, the game keeps the rigid version. The smoke report shows the active `game.flex` and `game.samples`. The two options are independent.

For the same delivery on Windows, run `out/orbit/player/orbit.exe --flex --size 1672x941 --smoke 900 --capture out/tow.png`. On the web use `?flex&smoke=900`. Compare with the same seed and size without `flex`. Points and hull should agree. A long tow adds up to one number over the lighthouse.

## Stay smooth in the browser

The browser player measures its frames and changes how many pixels it draws. Full size is every pixel of the window. The steps are 100, 75, 56 and 42 percent of those pixels, further ones down to 1.6 million pixels on a large display, and never fewer than 960 × 540. The page stretches the picture, so the view, the controls and the place of every word stay the same.

- **Down** · It aims at 60 frames per second. When more than a fifth of the frames come late, it goes one step down within about a second. Loading, one long frame and a hidden tab do not count.
- **Up** · After six seconds with room to spare it goes one step up. A step that then misses is not tried again until the window changes size, so the picture does not swing.
- **Slow displays** · If fewer pixels change nothing, the display, a power saver or the processor sets the pace. The player then returns to the size it had.
- **Start** · A device that shares memory with its processor starts at a middle size in a large window. The measurement decides from there.

Read the active step in `window.tidalRelay.quality`. It holds `mode`, `step`, `steps`, `scale`, `width`, `height` and the `reason` for the last change. Add `?scale=1` to keep full size, or a number down to 0.25 for a fixed share of each side. Scripted runs always use full size unless `scale` is set. [pace.mjs](pace.mjs) has the sizes, and the [automatic quality](../../docs/reach.md#what-auto-does-during-play) of the starter chooses between them. `node --test examples/orbit/pace.test.mjs` tries both with simulated displays. The Windows player always draws at the window's size.

## Rules worth knowing

- Each buoy unloaded in one visit pays 50 points more than the one before. A long line earns more and is easier to cut.
- Mantas damage the tug and cut the line where they cross it. Cut buoys drift and can be collected again.
- Violet waves come from the mines. A mine glows, shakes and rises before it goes off. Dash through a wave for 50 points, or put a reef between the tug and the mine.
- A delivery winds the spring. A cleared tide repairs one hull segment.
- The drift arrow shows the current. It moves the tug and loose buoys and reverses every 12 seconds.

## Stream the reef

Watch the anemones around the four outer reefs. As one folds into the sand, [Gardens](gardens.hpp) replaces its geometry, material and striped albedo before it reopens. Twelve of 24 sites stay active. One spare mesh page keeps a partially uploaded crown hidden. Every page holds up to 144 triangles. Gardens limits uploads to 64 KiB of vertex and packed texture data per frame. See [live mesh streaming](../../docs/streaming.md) for handles, eviction and device limits.

## Draw an overhead game

The camera is an ordinary `Perspective` with a positive `orthoHeight`. The value is the full visible height in world units. This is the pattern in [tidal.hpp](tidal.hpp). It needs the `raysynapse_stage_pipeline`, `raysynapse_stage_photometric` and `raysynapse_stage_hud` calls from the [build file](CMakeLists.txt).

```cpp
// Reserve the stream after building static art and before creating the world.
tidal::Gardens gardens(scene);
raysynapse::render::game::World world(scene);
raysynapse::gpu::Pipeline pipeline(scene, config,
    {.shadowResolution = 2048, .sceneSamples = 4, .photometric = true, .materialMaps = true});

// Each frame
const auto forward = glm::normalize(glm::vec3(0, -1, -.70f));
const raysynapse::render::Perspective camera{
    -forward * 45.f, forward, glm::radians(40.f), float(width) / float(height), .1f, 110.f, {0, 1, 0}, 18.6f};
gardens.tick(dt, false, pipeline);
world.update();
pipeline.setHud(hud);
pipeline.draw({.camera = camera, .width = width, .height = height, .jitter = false},
              lighting, effects, gardens.policy(world.policy(1u)));
```

[rules.hpp](rules.hpp) needs only GLM and can run without a window. [reef.hpp](reef.hpp) builds the scene and the pool slots. [gardens.hpp](gardens.hpp) grows and replaces the anemones around the reefs while the game runs. Tune quotas, speeds and spawn times in the rules. Change the colours of lights, drops and rings in `Palette` and the colours of the models in [lagoon.py](author/lagoon.py).

## Move the water

The lagoon has no fluid solver and no engine change. It is a grid, a ribbon and five [host surface shaders](../../docs/shaders.md).

- **[water.hpp](water.hpp)** keeps a grid of 160 by 110 cells with wave height and foam. Hulls push it, splashes and shock waves ring it and rock holds it. The game publishes the grid each frame behind the [stream prefix](../../docs/streaming.md#animate-vertices-while-pages-change).
- **[wake.hpp](wake.hpp)** draws the two arms behind the tug as a ribbon along its track. The arm inside a tight turn fades, and so does foam near a buoy or a mine.
- **[water.slang](shaders/water.slang)** adds what is finer than a cell: ripples, caustic lines, broken foam at the rocks and depth. At start the scene builder looks down on the sand and rock and stores the distance to the shore and the depth in one map.
- **[solid.slang](shaders/solid.slang)** gives rock, sand and hulls their look below the surface. Red light goes first and the caustics move over them.
- **[collar.slang](shaders/collar.slang)** draws shade, ripples and lamp light where something floats.

## Change the models

[lagoon.py](author/lagoon.py) builds every model in Blender 5.1 and [compact.mjs](author/compact.mjs) packs them with their maps into `lagoon.glb`. [textures.py](author/textures.py) makes the maps with NumPy, SciPy and Pillow. [sources.json](sources.json) lists where the scans and the font come from.

```sh
python examples/orbit/author/textures.py out/lagoon-maps
blender -b --factory-startup -P examples/orbit/author/lagoon.py -- out/lagoon-raw.glb
node examples/orbit/author/compact.mjs out/lagoon-raw.glb out/lagoon-maps examples/orbit/lagoon.glb
```

The game finds a model by its node name and a finish by its material name. For the web, [compress.mjs](compress.mjs) stores the maps as WebP and regroups the vertices, and the page puts the file together again. That turns 55 MB into about 6 MB.

## Repeat a run

Try `./dev.cmd orbit -- --smoke 600` on Windows or `./dev orbit --web -- smoke=600` in a browser. Use 900 frames or more to check actual deliveries across restarts in `game.totalRescued`. Riding a wave alone earns points but fails this check.

`orbit.exe --smoke 900 --size 1280x720 --capture out/tidal.png` plays a scripted run at 1/60 second and prints one JSON object. From 900 frames on it exits with 1 if no buoy was delivered. Add `--seed N` for another tide.

In the browser use `?smoke=900` and optionally `&seed=N`. Wait for `window.tidalRelay.state` to become `smoke-done` or `failed`. The same object holds `adapter`, `error`, `frames`, `game` and the final `smoke` result.

The CPU checks need no GPU. They include the frame-time test of the browser player.

```sh
cmake -S examples/orbit -B out/orbit -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/orbit --target orbit-tests --config Release
ctest --test-dir out/orbit -C Release --output-on-failure
```

After `make orbit-web`, use the [Playwright setup](../game/review.md#run-it) and run `node examples/orbit/review.mjs --adapter 4090 --out out/reef-check`. Supply the expected adapter and a new folder. The check saves the stock route and the marked school at tick 900, runs a four-second soak and tests free flight, a portrait resize, return and restart with both options active. It also intercepts a missing `orbit.data` file and checks that **Reload** recovers. It rejects software rendering and records the browser and adapter in `report.json`.

## Run the streaming soak

Try eight seconds first. For the half-hour run choose one player and keep other GPU work idle.

```sh
./dev.cmd orbit -- --soak 8 --size 1920x1080
./dev.cmd orbit -- --soak 1800 --size 1920x1080
./dev orbit --web -- soak=1800
```

The pilot plays in real time. Gardens moves through sectors at four times normal speed. The [clock](soak.hpp) warms up for 60 frames and then targets 60 Hz for 1 to 1800 seconds, skipping missed slots. Run separately from smoke tests or captures. Windows runs offscreen, prints the adapter and timer type on stderr and emits a JSON report on stdout. In the browser use `?soak=1800` and keep the tab visible at the desired size. Wait for `window.tidalRelay.state` to become `soak-done` or `failed`. Inspect `window.tidalRelay.soak` on success or `window.tidalRelay.error` on failure. Repeat with a visible tab if `hidden` is true.

- **Pacing** · Compare `frames` and `skippedSlots` with `targetSeconds × capHz`. Read mean, p95, p99 and worst milliseconds for synchronous simulation and submission (`frameWork`), time between calls including scheduler waits (`betweenFrames`) and total start-to-start time (`frameIntervals`). A slightly late wake can exceed 16.67 ms without missing a slot. Queue waits can contribute to frame work. These are host clocks.
- **Memory** · `memory` gives readings at the start, each minute and the end. `peakSampleBytes` samples roughly once a second. Windows measures private committed bytes, WebGPU reports WebAssembly heap capacity. Neither counter measures GPU allocations.
- **Progress** · `game` includes the warmup. Check that `streamAdds`, `streamRemoves`, `streamReplacements` and `streamMapBatches` advance, `streamPeakLive` stays at most 12 and `streamPeakBytes` stays within `streamBudget`. Persistent pending updates or repeated retries warrant checking map pressure.

## When something fails

- **Missing shaders or assets folder** · Rebuild the `orbit` target and keep `shaders` and `assets` beside `orbit.exe`.
- **The model compiler is not installed** · Run `pnpm install --frozen-lockfile` once in the repository root and configure again.
- **lagoon.pack has no model or map named so** · `lagoon.glb` and the code differ. Restore the file from git or export it again.
- **Pipeline requires a perspective camera** · The raysynapse checkout predates orthographic support in `Pipeline`. Update `raysynapse/` and rebuild.
- **Build with RAYSYNAPSE_MATERIAL_MAPS** · Configure from this folder. Its build file enables the option.
- **Graphics device lost** · Interactive Windows play retries up to two device rebuilds and restarts the run. In the browser choose **Reload**.
- **Invalid scale** · Use a number from 0.25 to 1 in `?scale=`.
- **WebGPU is unavailable** · Use a current desktop Chrome or Edge with hardware acceleration, or the Windows build.

## Limits

- No setting uses temporal filtering, so thin edges can shimmer a little.
- The sun shadow map covers the arena. Parts of the shore outside it receive no shadow.
- A towed buoy is drawn up to two units further back than the rules have it, so that the line shows behind the larger hull. Hits and deliveries follow the rules.
- Reflections come from a fixed sky. The water does not mirror the lighthouse.
- Actor pools are fixed. A full particle pool drops decoration and never gameplay.
- The best score lasts until the game closes. There is no sound or gamepad input.
- The Windows picture pauses while the window is being dragged or resized.
- The same seed draws coral placement and particle parameters in a fixed order on both platforms. Floating-point differences can still accumulate during play.
