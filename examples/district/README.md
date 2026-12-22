# District

`levels` in `main.cpp` holds one row for Low, Medium and High: the size of the main view, its indirect grid, pyramid bloom strength and how frames build up detail. Low draws two thirds of each side and enlarges it. Medium and High draw every pixel and [rebuild fine detail](../../docs/lighting-motion.md) from earlier frames. High adds bloom, a finer indirect grid and the larger history where it fits. Write `gpu::TemporalScale::off` in a row to turn the rebuilding off. Enter or the quality box chooses a row. Only the chosen row's images and history are in memory. The pipeline reserves six shadow pages and fits three per active view at setup.

A small level that uses the features a game combines, all at once: city blocks that load and unload around you, a crowd of robots posed on the GPU, a change of clothes, a screen over the street that shows another camera, and a quality switch. It runs on Windows and in the browser from the same [main.cpp](main.cpp), and a script plays it the same way every time as a test.

The window, keyboard and web page are the [starter](../starter/README.md)'s host. Everything about the level is in `main.cpp`. The blocks come from [blocks.mjs](blocks.mjs) and the robot is the starter's, with texture coordinates added by [dress.mjs](dress.mjs).

For the [indirect light](../../docs/indirect-light.md) comparison, set `DISTRICT=manual,dusk,lamp` and walk to the screen. Repeat with `DISTRICT=manual,dusk,bounce`. In the browser use `?district=manual,dusk,bounce`. The lamp, its position and its radiance are the same in both runs. Look for an amber pool on the pavement and light on the first row of moving characters. Low and Medium use 2 × 2 samples on the lamp, High uses 4 × 4. For the same test with reflections, compare `manual,dusk,lamp,wet` with `manual,dusk,bounce,wet`. The robots reflect in the street in both runs. Leave `fog` off with `bounce`. Use `lamp` if you need volumetric fog. Clear the variable or remove the query for the usual street.

## Play it

[Play it in your browser](https://raysynapse.com/district/). The site sends about 1.2 MB compressed, which unpacks to 12 MB. Or build it.

```sh
./dev district          # Windows
./dev district --web    # Chromium, Edge or another browser with WebGPU
```

| Key | What happens |
|---|---|
| **W** **S** | Walk forwards and back |
| **A** **D** | Turn |
| **Space** | Every robot changes clothes |
| **1** | A crowd of 120 robots arrives, six a frame. Press again and it leaves |
| **2** | Thirty of the crowd leave and thirty others take their places |
| **Enter** | Step through High, Medium and Low quality |
| **`** | Fly the camera with WASD, Q, E and the mouse. Press it again to return |

In the browser the **Quality** box at the top right chooses the same three levels. On a touch screen a finger on the left half walks and turns, and a tap changes the clothes.

The line under the title shows how many blocks are loaded, how many robots are posed and the quality in use. A block that cannot be read is named in yellow and the level plays on without it.

## What each part uses

| Part | How it is done | Guide |
|---|---|---|
| Blocks that come and go | One block at a time is decoded by `assets::Stream`, on a worker thread on Windows. `stage.load` and `stage.spawn` add it in a frame of its own. `stage.unload` drops a block 42 m behind you | [Stage](../../docs/stage.md), [loading](../../docs/loading.md) |
| The crowd | `stage::Stage(budget, stage::Skin::gpu)` and `Quality::skinning = stage.skinning()`. `stage.reserve` keeps room for the blocks, so a block that arrives never moves the crowd | [Pose crowds on the GPU](../../docs/stage.md#pose-crowds-on-the-gpu) |
| Clothes | `stage.retexture(robot, "Shell", image)` with a pattern made in code | [Change a texture](../../docs/stage.md#change-a-texture-while-the-game-runs) |
| The screen | Render target 0 has the screen's material, so its picture appears there in the main view. The corner of the HUD shows the same target | [Display targets](../../docs/display.md) |
| Light | A cloud covers the sun for two seconds in every fifteen. `Effects::exposure` in automatic mode, with +0.7 EV compensation measured from the street's metering, opens up in the gloom and closes again after it. The street and the monitor adapt separately. `DISTRICT=manual` (or `?district=manual`) pins `Lighting::exposure` | [Automatic exposure](../../docs/exposure.md) |
| Wet streets | `DISTRICT=wet` (or `?district=wet`) sets asphalt roughness to 0.25 and turns on `Quality::screenReflections` at strength 1. Look for the robots and blocks in the street. Combine with `dusk,fog`. The asphalt can reflect a moving robot even after it leaves the image. The scripted walk prints the selected technique, plane index (−1 on the screen fallback) and local probe state for the feed and main views at startup and on quality changes. Off by default | [Reflections](../../docs/reflections.md) |
| Bounce light | `DISTRICT=probes` (or `?district=probes`) lights shaded streets from the sunlit walls and dims the sky under cover. Off by default | [Indirect light](../../docs/indirect-light.md#light-a-level-with-probes) |
| Contact in bounce light | `DISTRICT=traced` (or `?district=traced`) turns on everything `probes` does and adds soft shadows at the foot of buildings and other solid things. Robots cast none. The web build leaves its 1.2 MB of shaders out and draws probes alone. To add them, run `cmake -DDISTRICT_TRACED=ON out/district-web` and build again. `window.game.snapshot()` reports `game.tracedContact`. Off by default | [Contact shadows for probes](../../docs/ambient-occlusion.md#contact-shadows-for-probes) |
| Shade under robots | `DISTRICT=shade` (or `?district=shade`) darkens the ground under every robot, also where a building keeps the sun out. Look at the wheels about 1.5 seconds into the walk. Off by default | [Shade under characters](../../docs/body-shade.md) |
| Corners | Off. `Effects::ambientOcclusion` with a 1 m radius darkens the sky light at the foot of each building, along the kerbs and under the crowd; the guide shows the three lines that turn it on. With temporal history a moving occluder leaves a trail, so District leaves it off | [Ambient occlusion](../../docs/ambient-occlusion.md#turn-it-on) |
| Dusk and fog | `DISTRICT=dusk` (or `?district=dusk`) lowers an orange sun. `fog` adds `Effects::fog`: a haze of 0.006 /m and a street layer of 0.03 /m that thins by e every 6 m, in froxels of 8 pixels (`Quality::fogTile = 8`). Combine them as `dusk,fog`. Both are off by default. The sun cascades reach 90 m and the fog 96 m, so the last 6 m of fog are lit as if nothing shadowed them | [Volumetric fog](../../docs/fog.md) |
| Quality | Enter steps through the levels while you walk. The programs of every level are ready from the start. The new view and its history replace the old ones between two frames, so nothing goes black and a level the device cannot hold leaves the old one drawing | [Display targets](../../docs/display.md) |

Each frame draws the monitor first and the main view second, then presents both. The robots are posed once and both views use that pose.

The sun shadows the streets in three [cascades](../../docs/sun-shadows.md) of 1024 out to 90 m. The monitor and the main view each fit their own in a pool of six pages, 24 MiB. A still camera with still casters redraws none of its three. A walking robot redraws the cascades that show its shadow every frame. Near the camera that is the first one or two. While a camera moves its view redraws all three. So a frame redraws between 0 and 6 pages.

## Check it

```sh
make district district-web
node examples/district/check.mjs out/district/player out/district-check
node examples/district/check.mjs --web out/district-web/player out/district-web-check
```

Each folder must be new. The browser check needs [Playwright](https://playwright.dev/). Set `PLAYWRIGHT_PATH` if it is installed elsewhere. The check plays the scripted walk: once around four streets in 900 frames, with the crowd arriving at frame 30, other clothes at 90, 300 and 700, part of the crowd changing at 120, and the quality switched in the middle of two turns. It fails when

- the robot looks the same after a change of clothes, or the monitor is blank or still,
- the main view or the monitor differs by one pixel from the same view drawn alone in that frame,
- the wet walk fails to report an active reflection technique for either view at startup or after the change to Medium at frame 202. Look at `wet.png` for the street after the switch,
- more than 8 pixels of a frame, or 18 at Medium where one scene pixel covers 2.25 of the frame, differ between robots posed on the GPU and on the CPU, which covers their shadows and their motion,
- blocks stop loading or unloading, a block fails, or a step of the script does not happen,
- a frame after the first six takes more than 33 ms without the level naming what happened in it,
- the bytes the renderer holds for the scene, the posing or the views grow after the third lap, or the program's memory climbs by more than 5%,
- the exposure opens by less than 2.5 EV under the cloud (frames 600 to 719), closes by less than 2.5 EV after it or ends more than 0.5 EV from the metered scene, or the frames as the cloud falls, under it, as the sun returns and after it do not show the change. It saves them as `cloud-falls.png`, `cloud-adapted.png`, `sun-returns.png` and `sun-adapted.png`.

The pixel comparisons run with `manual`, so adaptation does not enter them.

Then it prints, without judging them, the cost of the crowd with GPU and with CPU posing and the longest frame while the city loads, all at once and one block a frame.

Run one part yourself with the same options the check uses.

```sh
out/district/player/district.exe --tour 900              # One lap in a window
out/district/player/district.exe --smoke 501 --capture frame.png
DISTRICT=cpu out/district/player/district.exe --tour 900 --no-vsync
```

`DISTRICT` takes `cpu` to pose on the CPU and `burst` to load every wanted block in one frame. In the browser add `?smoke=900&district=cpu` to the address. The level prints what happened in each frame, one line for each lap with the memory in use, and every frame over 33 ms with its cause.

## Measured

On an RTX 4090 at 1280 by 720, with 127 robots of about 6,400 vertices each and up to 35 blocks loaded. Both players drew at the display's 144 Hz. The times are from one run and move by about a tenth from run to run.

| | Windows D3D12 | Chromium WebGPU |
|---|---:|---:|
| Frames over 33 ms in five laps, after the first six frames | 0 | 0 |
| Main view and monitor against each drawn alone | 0 pixels differ | 0 pixels differ |
| GPU against CPU posing in three frames of 921,600 pixels | 0, 0 and 1 pixels | 0, 0 and 0 pixels |
| Scene, posing and view storage after each of five laps | 331.75 MiB | 327.72 MiB |
| Program time for a frame, crowd posed on the GPU | 1.2 ms | 2.0 ms |
| Program time for a frame, crowd posed on the CPU | 11.6 ms | 12.9 ms |
| Longest frame while 26 blocks load, one a frame | 4.5 ms | 7.1 ms |
| Longest frame while 26 blocks load in one frame | 49.5 ms | 30.8 ms |

- **Pose a crowd on the GPU.** It took a tenth of the time here. It costs storage: 192 MiB was reserved for these robots, and none with CPU posing. With CPU posing a frame took 37 ms in one Windows run, when a block arrived beside the full crowd, and two frames passed 33 ms in Chromium.
- **Add what is large over several frames.** A block a frame, six robots a frame. All 26 blocks in one frame sent 40 MiB and took 50 ms on Windows.
- **Reserve room for scenery before a crowd.** Without `stage.reserve` a block that arrived beside 114 robots took 56 ms on Windows, because the stage first moved every robot's vertices to make room.
- **Memory.** Twenty laps on Windows held the same 331.75 MiB and the program's own memory did not climb.
- **The start in a browser.** The browser compiles the renderer's programs when they are created. It used to do that one after another while the page stood still, for 0.65 s here. The renderer now asks for them [in the background](../../engine/device/webgpu/README.md#browser-startup-and-lifetime) and the page waits under its cover. The cover lifts 0.4 s after the renderer starts and the page never stands still for more than 56 ms.

## Limits

- Only this computer and Chromium were run. Other graphics cards and browsers are not measured. [Devices and browsers](../../docs/devices.md) has the steps to check another one.
- The quality switch changes the size of the main view, its bloom and how frames build up detail (`Pipeline::selectViews`). The prepared switch of antialiasing and shadow map size, `Pipeline::selectRaster`, cannot be combined with render targets yet, so this level does not use it. See the [parked issue](../../docs/roadmap.md#parked-issues).
- All copies of one model wear the same clothes. Load the model twice for two groups.
- The robots walk faster than their walking clip, so their feet slide.
