# Night Shift

A short first-person game at the Night Line ticket counter. The same [gameplay header](game.hpp) runs in a native Direct3D 12 window on Windows and in a WebGPU page. The [host](main.cpp) owns the window or canvas, input, frame pacing, smoke runs and captures. The station comes from the [Night Line pack](../night-line/README.md).

![The clerk greets you on Platform 7](salute.png)

[Keep both camera layouts ready](measure/README.md#keep-both-camera-layouts-ready) to try a faster Pipeline camera switch on Windows. The option uses more memory.

## Light the station

[Play the Pipeline version](https://raysynapse.com/night-shift/?pipeline) in desktop Chromium or [open the forward player](https://raysynapse.com/night-shift/). The games use the current source on `main`.

| Try this | Native player | Web query |
|---|---|---|
| Photometric lights, shadows, temporal AA and a baked room | `--pipeline` | `?pipeline` |
| Same direct lights with ambient fill | `--pipeline --no-probes` | `?pipeline&no-probes` |
| Focus on the key during inspection or the clerk with C, with shutter blur on the main camera | `--pipeline --lens` | `?pipeline&lens` |
| Shadows from the marquee, ticket grille and flashlight in every view | `--pipeline --local-shadows` | `?pipeline&local-shadows` |
| The same shadows with cheaper edges | `--pipeline --compact-shadows` or `--hard-shadows` | `?pipeline&compact-shadows` or `&hard-shadows` |
| Outline the counter, lever axes and lantern | `--pipeline --lines` | `?pipeline&lines` |
| Simple renderer, also the local default | `--forward` | `?forward` |

On Windows try `./dev.cmd game -- --pipeline`. For WebGPU use `./dev game --web -- pipeline`. Press **F** and move the beam across the bars. Press **V** to keep an eye on the clerk while the monitor carries a third live view. **T** adds dust and haze. The display stays sharp when **1**, **2**, **3** or **0** changes render scale. The [station finishes](surfaces.md) are shared by both players. The clerk keeps the same [motion clips](author/kimodo/README.md).

The new path is experimental. It requires the Pipeline and photometric shaders in addition to the forward and HUD programs. Rebuild both players after an update. A failed request reports the error. Remove `--pipeline` and the dependent options to recover. Try `--low-power` or `?pipeline&low-power` to prefer another adapter. Check the name printed by Windows or verify the actual device in the [hardware comparison](measure/README.md).

## Build and play

Use a Windows x64 developer prompt with GNU Make, CMake 3.28 or newer, Ninja, Node 24, `slangc` on PATH and the [Night Line prerequisites](../night-line/README.md#open-the-hall). The first build exports the station with Blender. Later builds reuse a matching pack. From the repository root run

```sh
./dev game
```

In PowerShell use `./dev.cmd game`. This models the clerk and the counter in Blender, builds the player, runs its play tests and opens the window. Put player options after `--`, for example `./dev game -- --limit 60 --scale 0.75`. See the [launcher guide](../../docs/dev.md) for previews and reusing a build.

For the browser activate Emscripten first. The command serves the page on 127.0.0.1 until you press Ctrl+C.

```sh
./dev game --web
```

Open the printed address in desktop Chrome or Edge and press **Start shift**. Add `?play` to skip the start panel or `?drag` to look by dragging without pointer lock. Join several with `&`, for example `?play&pipeline`.

The page picks its resolution by itself. It starts with a size that suits the device, draws fewer pixels when frames come late and returns to full size when there is room. Text and prompts stay readable at the smallest size. From the third step on it also draws [the lighter look](#the-lighter-look). In a small window that is the last step. Read the active step in `window.nightShift.quality`. It holds `mode`, `step`, `steps`, `scale`, `width`, `height`, the `reason` for the last change, `simple` for the lighter look, what the `floor` shows, whether contact `shade` is on, how edges are smoothed (`smoothing`) and the size of the drawn `scene`. Add `?scale=1` to keep full size and the full look, or another number from 0.25 to 2. Scripted runs always use full size. [pace.mjs](../orbit/pace.mjs) of Tidal Relay makes the decision with the frame check of the [starter](../../docs/reach.md). The Windows player always draws at the window's size.

The web build [prepares the station finishes](surfaces.md) and [rounds the numbers in its copies of the models](slim.mjs) before linking. Afterwards it [compresses the models and shaders](compress.mjs) and verifies the complete decoded body against the linked one before replacing `game.data`. The Windows player reads the unrounded models. Keep that file beside the scripts and serve it as binary. The [loader](station.mjs) accepts raw or gzip bytes, checks the expanded size and limits either representation to 256 MiB. A failed station transfer, 30 seconds without a new chunk of station data or a mismatched bundle shows an error. Check that the host published all the player files together, then use **Reload**.

If the player script or WebAssembly takes over 30 seconds after the station unpacks, the game keeps loading and offers **Reload**. Wait to keep the current download, or press **Tab** to focus **Reload** and **Enter** to start a fresh page. If loading finishes while the button has focus, focus moves to **Start shift**. [Check both routes](review.md).

### Load the hall with less memory

To try [deferred texture reads](../../docs/loading.md#leave-large-textures-in-the-pack), pass a threshold to [`loadHall`](scene.hpp) in the constructor in [game.hpp](game.hpp).

```cpp
    : Game(loadHall(stationPack, 64u << 10), loadCrew(models), varnish) {}
```

Rebuild and run `./dev.cmd game -- --pipeline`. On Windows the scene leaves mip chains of 64 KiB or more in the station pack. Keep that file in place. The hall should look the same. In the debugger, inspect `scene.textures` after assembly. Each deferred image has a `source` and empty `bytes`. Replacement finishes and browser builds keep the pixels in memory. Omit the threshold to restore the usual load.

### Use make directly

| Command | Result |
|---|---|
| `make game` | Builds `out/game/player/night-shift.exe` and runs the play tests. It does not open the game |
| `make game-web` | Builds the WebGPU page into `out/game-web/player` |
| `make game-serve` | Builds the page if needed and serves it on 127.0.0.1. Set `PORT=8081` to change the default 8080 |

Each player includes the station, the clerk with the counter props and both sets of shaders. The web player includes only the final colour maps. Rebuild after changing the pack. Pass `--pack PATH` to `night-shift.exe` to try another compiled station without rebuilding.

To configure with CMake yourself, pass the absolute path of a compiled pack.

```powershell
node examples/night-line/build.mjs --out out/night-line
$pack = (Resolve-Path out/night-line/night-line.pack).Path
cmake -S examples/game -B out/game -G Ninja -DCMAKE_BUILD_TYPE=Release "-DSTATION_PACK=$pack"
cmake --build out/game
```

## Controls

[Edit a colour grade](../../docs/night-shift.md#share-a-colour-grade) under **H** in web Pipeline, or supply `--exposure`, `--temperature`, `--contrast` and `--saturation` to `night-shift.exe --pipeline`. Press **J** to compare with the original after setting a grade.

| Input | Action |
|---|---|
| WASD | Move |
| Mouse or arrow keys | Look |
| Space and Q | Up and down while flying |
| E | Interact |
| F | Flashlight |
| Hold Z | Zoom the main view to 2×. Release to return |
| 1, 2, 3 | Set render scale to 0.75×, 1× or 1.5× |
| 0 | Restore the scale chosen at launch |
| N and X | Spawn and remove |
| C | Enter free flight facing the clerk, or return to your walking view |
| Backtick | Fly while the game runs, or return to the previous camera |
| P | Freeze the action and fly. Press P or backtick to resume |
| I | Toggle [layers before depth rejection](../../docs/night-shift.md#find-overlapping-geometry) when started with `--pipeline --layers` |
| G | Show camera counts and Pipeline target storage, or hide the panel |
| K | Keep both camera layouts ready or release the spare images in Pipeline |
| V | Follow the clerk in an overhead split view, or close the split |
| T | Evening dust on and off |
| R | Reset the shift |
| H | Show or hide Controls in the browser |
| Escape | Release the mouse. On Windows a second Escape quits |

Keys follow physical positions, so WASD works on other layouts too. Click the view to lock the pointer. Drag looks around without a lock, using the right button on Windows and any button in the browser. The Windows title bar shows the adapter, frame rate and CPU time per frame including present. In the browser press H to find them in **Controls**.

## Freeze a moment

Press **N** and tap **P** as the parcel falls. Fly around the suspended ticket with **WASD**, **Space** and **Q**. Look with the mouse or arrow keys and hold **Z** to zoom. The game ignores interactions while frozen. Press **P** or **backtick** to restore your previous camera and zoom and continue the drop. This also works from live free flight. **R** resets the shift.

With Pipeline, a fresh Windows build prepares both views up to 1080p pixel count by default, except with `--low-power`. Use `--pipeline --active-only` to save memory. Use `--pipeline --keep-split` on Windows or `?pipeline&keep-split` on the web to request both at startup. [Check available layouts and recover](../../docs/night-shift.md#switch-cameras-without-rebuilding-targets) if the status says **K ACTIVE ONLY**. Use **K** again to give back the extra memory.

Press **G** to see draws and target pixels for the main camera and the counter monitor. With Pipeline the target is [larger than the view](../../docs/night-shift.md#keep-outlines-smooth). During play, press **V** to add the overhead camera. Compare **2** at native resolution with **1** at 0.75×. The main and overhead pixel counts fall while the monitor stays at 320 × 240. **0** restores the starting scale. Pixel counts measure target area, so they cannot tell you how many times a pixel was shaded or how long a frame took. Press **G** again to stop counting.

## Inspect a parcel

Add `--varnish` or `?pipeline&varnish` for [glossier printing](../../docs/fx.md#paint-roughness-under-a-mask). Omit the option for matte ink. The eight slots share a single extra 524,284-byte linear texture when enabled.

Press **N** to drop a parcel. Look down and hold **Z** to see the red Track 7 panel on the left and the arrow pointing right. For a closer look, press **backtick** and descend with **Q**. Aim at the parcel and press **X**. Turn and press **N** again. The ticket turns with the next parcel and leaves no copy on the floor.

The parcel, its folds, string and stamp come from [props.py](author/props.py). The [dispatch ticket](parcel-label.hpp) is original MIT artwork drawn in code with the [Night Shift typeface](font.hpp) and a decorative barcode. [props.hpp](props.hpp) projects the print onto the paper once in local space. All eight slots share the mesh and textures, with each ticket attached to its own parcel.

## Meet the clerk

Press **C**. The clerk will put his right glove to the brim of his cap. Back away with **S** for a full-length view or circle him with **A** or **D** and the mouse. He notices a sustained look in free flight. Look away and come back after a few seconds for another salute. Press **C** or **backtick** to resume where you were walking.

Press **V** and walk to either end of the hall. The split camera tracks the clerk and cuts away a column when it blocks him. The little monitor on the counter stays fixed. Look at Tally on the desk for a wave, then take the key and unlock the red lever with **E**. Turn around as soon as the signal turns green. The Night Meridian leaves through the lit arches behind you.

His coat is one skinned mesh with 13 extra shapes. They hold wool that was simulated while the arm goes up and comes down, so folds run from the armpit to the buttons during the salute and settle afterwards. Both players skin it on the processor.

![Split view of the counter and the clerk](counter.png)

## Test without a player

`--smoke N` plays N frames at a fixed 1/60 s. The game's autopilot turns to the key, presses E, turns to the lever and presses E again through the same input as a person. A run of 180 frames or more must clear the shift.

```powershell
out/game/player/night-shift.exe --smoke 180
out/game/player/night-shift.exe --smoke 100 --capture out/game-split.png --size 1600x900
out/game/player/night-shift.exe --smoke 300 --visible --no-vsync
```

Frames count from 0 and follow the same schedule for every N, so choose N to stop at the view you want.

| Frame | Script |
|---|---|
| 0 | Untouched start view. This is all `--smoke 1` draws |
| 1–56 | Step back and look over the counter. `--smoke 55` is the view above |
| 8 and 24 | F on and off |
| 57 onward | Autopilot looks and presses E until the line is clear |
| 90 and 126 | V opens and closes the overhead camera. `--smoke 100` ends with it open |
| 130 and 154 | T turns evening dust on and off. The game shows a message if dust is unavailable |
| About 175 | Shift cleared. The clerk salutes and the express starts to move after a short pause |
| 180 and 282 | C frames the clerk and returns. Use `--pipeline --smoke 225` for the portrait above |
| 283–342 | Turn to the platform. Try `--smoke 360` for the dining car or `--smoke 600` for the end of the train |

`--capture FILE` renders offscreen and saves the last frame as PNG. Without `--smoke` it runs 120 frames, while the win panel is still fading in. Use `--smoke 180` for the finished panel.

Each run prints the adapter and one summary line with frames, size, win state and mean CPU time. The exit code is 1 if the window closes early, rendering fails or a run of 180 frames or more ends without a win. A capture is still saved in that last case. Shorter runs only report the win state.

In the browser `?smoke=N` plays the same script at the current canvas size. Run `./dev game --web -- smoke=180` to open with it. Read `window.nightShift` for `state`, `adapter`, `error`, `notes`, `won`, `frames`, `scale`, `viewWidth`, `viewHeight`, `zoom` and the `smoke` result. The state ends as `smoke-done`, or `failed` with a message when a run of 180 frames or more does not win.

In interactive play, `window.nightShift.frozen` and `window.nightShift.stats` report whether the action is paused for inspection and whether the per-camera counters are enabled. Both start as `false`. `window.nightShift.keepSplit` is the Pipeline request and `window.nightShift.splitReady` tells you whether both layouts are available.

`make game` also runs the native play tests. Run `node --test examples/game/input.test.mjs` for the browser key and mouse mapping. It needs no GPU.

[Check the browser player](review.md) with a scripted camera, interactive controls and a narrow viewport. [Compare the departing train](review.md#compare-the-departing-train) with `--smoke-scale 1` and `--smoke-scale 2` at a fixed frame.

## Options

| Option | Effect |
|---|---|
| `--pack PATH` | Station pack. Defaults to `night-line.pack` beside the executable |
| `--size WxH` | Initial client or smoke size, 16 to 8192 pixels per side. Defaults to 1280x720 |
| `--layers` | Start the camera coverage view with Pipeline. Use `?pipeline&layers` in Chromium. Press I to restore shading. Omit the option for regular play. |
| `--no-emitter-filter` | Compare the distant red or green route signal with its original mesh. Use `?pipeline&no-emitter-filter` in Chromium. Pipeline filters the tiny lamp by default in the main and split views. The monitor feed, layer inspection and forward renderer always use the mesh. |
| `--varnish` | Change roughness over printed ink only. Works with either renderer. |
| `--no-mirror` | Show the room bake in the polished floor instead of the live hall. It saves drawing the hall a second time. Requires `--pipeline`. Use `?pipeline&no-mirror` in the browser. |
| `--simple` | Draw [the lighter look](#the-lighter-look) that the browser page picks on a slow device. Requires `--pipeline`. Use `?pipeline&simple` in the browser. |
| `--ticket-run` | Start a smoke test with a [parcel inspection](measure/README.md#compare-printed-finishes). |
| `--scale S` | Render the 3D views at 0.25 to 2 times the window size, in play and smoke runs. Defaults to 1 |
| `--limit HZ` | Cap interactive play at a whole number from 1 to 1000 frames per second. Defaults to uncapped. Smoke runs print a warning and ignore it |
| `--no-vsync` | Present without waiting for vertical sync |
| `--fps` | Print frame rate and CPU time once per second |
| `--smoke N` | Play 1 to 100000 scripted frames, then exit. From 180 on the shift must be cleared |
| `--capture FILE` | Save the last offscreen frame as PNG |
| `--visible` | Show the window during a smoke run |
| `--debug` | Enable the D3D12 debug layer from Windows Graphics Tools |
| `--help` | List options and controls |

A value outside its range, text such as `nan` or a missing value stops the player with a message and exit code 1. The browser shows the same kind of message for a bad `?scale`.

### Render scale

Try **1**, **2** and **3** while looking at the ticket grille. Press **0** to restore the `--scale` or `?scale` setting (default 1). The last scale key pressed before a frame wins. **R** restarts the shift and keeps the selected scale.

The scale changes the pixel count for your view and the overhead camera. The window, HUD, captures and lens framing keep their size, and the monitor feed stays at 320 × 240. Try 0.75 when the GPU is the bottleneck and 1.5 or 2 for smoother edges. A scale of 1.5 draws 2.25 times as many pixels before limits.

Each view is limited to 8192 pixels per side. With the forward Device, Night Shift draws up to 33,554,432 pixels in all images together. Its Pipeline draws into images of up to 5,600,000 pixels in total, so that the mirrored floor and the smoothing history fit the [768 MiB that every device allows](../../docs/display.md#memory-and-speed). Both paths reserve the monitor first, then divide the remaining pixels equally in split view. A view over a limit shrinks to fit and keeps its proportions.

At 3840 × 2160 the forward renderer fits 2×. The Pipeline [draws an image larger than the view](../../docs/night-shift.md#keep-outlines-smooth) at scale 1 already. It fits 1.5× at 1280 × 720 and caps a 2× request at about 1.63×. At 1920 × 1080 it caps at about 1.09×. From 2560 × 1440 up a higher scale changes nothing, and 0.75× still saves time. Check the Windows title or press **H** in the browser for the main target and the effective scale when capped. In `window.nightShift`, `scale` is the request. After a draw, `effectiveScale` refers to the main viewport in the fitted canvas. A capped value uses the square root of the pixel area ratio. Ordinary nearest-pixel rounding keeps the requested value. `viewWidth` and `viewHeight` are zero until the first draw.

The browser fits the canvas uniformly inside the device side limit, 8192 per axis and 8,294,400 total pixels. Windows also fits oversized clients uniformly within 8192 per side. Resizing back restores the requested scale when it fits. The existing monitor and split-view budgets still apply.

Holding **Z** changes the player's field of view over 0.18 seconds. It leaves the overhead lens, monitor and interaction reach alone. Inspecting the key eases the lens back to 1×. If you keep holding **Z**, zoom returns when you stow the key.

### The lighter look

On a slow device the browser page leaves out what costs the most and keeps the lamps, the models, the train and the smooth outlines. Look at it with `--pipeline --simple` or `?pipeline&simple`.

| | Full look | Lighter look |
|---|---|---|
| Polished floor | The live hall | The room bake |
| Reflections on the counter, brass and wood | The live picture and the room bake | The room bake |
| Contact shade behind books and under props | On | Off. The painted patches under boots and furniture stay |
| Scene behind a 1920 × 1080 window | 1930 × 1086 | 1287 × 724, never more in a larger window |

Milliseconds of the graphics card per frame at 1920 × 1080, measured on an RTX 4090 with nothing else running on 23 December 2026. Each number is the best of three runs of [the scripted route](measure/README.md).

| | Counter | Split view | Salute |
|---|---:|---:|---:|
| Browser, full look | 6.09 | 7.66 | 5.87 |
| Browser, lighter look | 1.52 | 1.99 | 1.46 |
| Windows, full look | 6.65 | 7.12 | 5.22 |
| Windows, lighter look | 1.84 | 2.37 | 1.83 |

The Windows row of the lighter look was measured at 1905 × 1076. At 3840 × 2160 the full look takes 6.1 to 8.7 ms on Windows, because its scene stops at 2099 × 1182. In the browser contact shade and the tracing of screen reflections take more than half of the full look. The mirrored hall takes 0.4 to 0.6 ms and the monitor 0.1 on average. Opening or closing the split view at 3840 × 2160 creates the images again and holds the picture once for about 60 ms.

The change of look shows once, as a slightly brighter picture and a floor that turns from mirror to satin. In a very fast turn a bright line one pixel wide can break into dashes. The monitor on the counter takes a new picture every third frame in both looks.

### Frame cap

The player sleeps between frames and wakes for input, so a cap also lowers CPU and GPU use. A late frame skips the missed ones without a burst afterwards.

- With vsync on, the display rate is still the upper limit. Caps that divide it evenly, such as 60 at 120 Hz, look smoothest. A cap at or just below the display rate can drop an occasional frame, so leave `--limit` off there.
- Use `--no-vsync` with a cap above the display rate.
- Below 10 the shift runs slower than real time, because one frame advances the game by at most 0.1 s.
- While you drag or resize the window, Windows drives drawing at about 60 Hz or less and the cap can pace unevenly.
- The browser has no cap. It draws once per animation frame.

## Change the clerk, Tally and the counter

Blender 5.1 models them from scripts during the build, without a graphics card or a window. Building twice on one computer gives identical files.

| To change | Edit |
|---|---|
| Clerk's head, uniform, belt, boots and gloves | [clerk.py](author/clerk.py) |
| Cut of the coat and its folds | [coat.py](author/coat.py), with the [cloth solver](author/cloth.py) and the [sleeve round the elbow](author/sleeve.py). Then store the cloth as shown below |
| Tally, key, lever, signal, monitor, ticket, parcel and camera | [props.py](author/props.py) |
| Colours and materials | [finishes.py](author/finishes.py) |
| Textures in `art` | [textures.py](author/textures.py). [sources.json](art/sources.json) lists where each one comes from |

Change a number, build and look. To compile the models alone, run

```sh
node examples/game/author/build.mjs --out out/crew
```

It takes about a minute and writes `night-shift.pack` and `clerk.rig`. Pass the folder to CMake as `-DGAME_MODELS=PATH` to use it without another Blender run.

The folds of the coat come from a cloth simulation. Its result is stored in `author/cloth.bin`, so a build only reads it. After a change to `coat.py`, `cloth.py`, `sleeve.py`, `kit.py` or `salute.json`, simulate and store it again.

```sh
node examples/game/author/build.mjs --out out/crew --cloth
```

This takes two minutes more. It stops with an error if a sleeve of the coat cuts through itself in any shape or half-way between two. Without `--cloth` a build after such a change still works. It simulates each time and says so. `make check` fails until the stored file matches.

After a new salute or other pivots, write the arm motion that the cloth follows first.

```powershell
out/game/game-play-tests.exe --salute examples/game/author/salute.json
```

## Edit the clerk in Blender

The game uses the [baked pose samples](clerk-clips.hpp). To edit them, put Blender 5.1 on PATH and bind the models to a rig. The commands work from the checked-in clips without downloading a model.

```sh
node examples/game/author/build.mjs --out out/crew --keep
blender -b --factory-startup --python-exit-code 1 --python examples/game/author/rig.py -- out/crew examples/game/clerk-clips.hpp out/clerk.blend
```

Open `out/clerk.blend`. Select **Clerk** in the Outliner and pick **Idle**, **Walk** or **Salute** in the Action Editor. Try adjusting the head nod during Salute at frame 41. Key the bone's quaternion rotation and save. The exporter reads local quaternion keys and pelvis location at 30 Hz scene time, with fewer samples for slowly changing poses. Keep the names, pivots, object transform, FPS and action lengths intact. The rig shows the coat without its simulated folds. The game derives the fingers and the half-way joints of shoulders, elbows and knees.

```sh
blender -b --factory-startup --python-exit-code 1 --python examples/game/author/rig.py -- out/crew out/edited.hpp out/clerk.blend --rebake
```

Review `out/edited.hpp` before copying it over `examples/game/clerk-clips.hpp`. Rebuild both players and check a walk, a stop and the glove against the visor. If Blender cannot find an action, check its spelling and first slot, or regenerate the file from the original header. A round trip through Blender can change the last bit of a normalized quaternion.

For a new performance, [generate Kimodo takes](author/kimodo/README.md) first. From the repository root with the three selected JSON files in `out/clerk-takes`, run

```powershell
blender -b --factory-startup --python-exit-code 1 --python examples/game/author/rig.py -- out/crew out/new-clips.hpp out/new-clerk.blend --takes out/clerk-takes --contact 88
```

[rig.py](author/rig.py) maps world-space landmarks onto the shorter limbs, uses a two-link solve to hold the planted foot and guides the glove to the brim. [clerk.hpp](clerk.hpp) blends the 15 local rotations, advances a full walk cycle per 1.13 m of travel and seats the lower boot on the floor. [game.hpp](game.hpp) applies one pose to all cameras. No inference runs in the game.

## Troubleshooting

- **Configure stops at STATION_PACK.** Build the pack with `node examples/night-line/build.mjs --out out/night-line` and pass its absolute path.
- **The Windows window stops for several seconds right after it opens.** You may be running an older build called `game.exe`. Windows starts its Game Bar for that name and can hold up the window for about 12 s. Run `make game` and start `out/game/player/night-shift.exe`. See the [measurements](../../docs/progress.md#start-without-a-twelve-second-pause).
- **Missing station pack or shader folder at startup.** Rebuild the `game` target. It stages them beside the executable. Running a copied `night-shift.exe` needs the `shaders` folder, `night-shift.pack`, `clerk.rig` and the station pack next to it, or `--pack` for the station.
- **Blender could not build the Night Shift models.** Read the lines above the message. Set `BLENDER` to Blender 5.1 if another version is on PATH.
- **A Night Shift warning appears at startup.** The station loaded with a fallback, such as a clock hand that stays still. The game remains playable. Rebuild the Night Line pack if the warning is unexpected. The browser also lists these in `window.nightShift.notes`.
- **The scripted shift was not cleared.** Repeat with `--visible` to watch the run, or add `--capture` to save its last frame. A custom `--pack` can block the view of the key or lever.
- **Keys do nothing.** Click the view to give it focus. In the browser, focus leaves the game while a menu or button is selected.
- **The mouse does not turn the camera.** Click once to lock it. If the browser refuses pointer lock, drag instead or open the page with `?drag`. On Windows raw mouse input can be unavailable in remote sessions, where right-drag and arrow keys still work.
- **The cursor stays hidden on Windows.** Press Escape or switch windows to release it.
- **The browser reports WebGPU unavailable or a software adapter.** Use a current desktop Chrome or Edge, enable hardware acceleration and update the graphics driver. Serve from `127.0.0.1` or https, since WebGPU requires a secure page.
- **Graphics device lost or Rendering stopped.** The page stops drawing and shows the message. Reload to rebuild the station. On Windows the player rebuilds the device and restarts the shift up to two times, then exits with the error.
- **Low frame rate.** The browser caps the drawing buffer at 2× device pixels and 3840 × 2160 pixels in total. Within that size it lowers its resolution by itself. `window.nightShift.quality` shows the step and the reason. On Windows try `--simple`, press **1**, shrink the window, or compare `--no-vsync`. Check that no `--limit` is set. Report the adapter line with any timing.

## Limits

- The hall, train, walking bounds, boot shadows and column cutaway are authored for this station. Free flight allows passage through props. The contact patches are painted, and the express moves as one rigid object.
- Windows needs a Direct3D 12 adapter with Shader Model 6.5. Build with MSVC or clang-cl because the entry point is `wmain`.
- `--capture` uses an offscreen device, so it cannot record a visible window. The browser has no capture option. Use the browser's screenshot tools.
- A smoke run checks that frames render and that the shift can be won. It does not compare images or check that F, V and T look right.
- The Windows player draws during a window drag at about 60 Hz, or less under a lower cap. Minimizing pauses the game.
- Device loss in the browser needs a reload. Progress in the current shift is lost.
