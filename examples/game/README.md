# Night Shift

A short first-person game at the Night Line ticket counter. The same [gameplay header](game.hpp) runs in a native Direct3D 12 window on Windows and in a WebGPU page. The [host](main.cpp) owns the window or canvas, input, frame pacing, smoke runs and captures. The station comes from the [Night Line pack](../night-line/README.md).

![The clerk greets you on Platform 7](salute.png)

[Keep both camera layouts ready](measure/README.md#keep-both-camera-layouts-ready) to try a faster Pipeline camera switch on Windows. The option uses more memory.

## Light the station

[Play the Pipeline version](https://georgevibing.github.io/raysynapse/night-shift/?pipeline) in desktop Chromium or [open the forward player](https://georgevibing.github.io/raysynapse/night-shift/). The games use the current source on `main`.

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

In PowerShell use `./dev.cmd game`. This builds the player, runs its play tests and opens the window. Put player options after `--`, for example `./dev game -- --limit 60 --scale 0.75`. See the [launcher guide](../../docs/dev.md) for previews and reusing a build.

For the browser activate Emscripten first. The command serves the page on 127.0.0.1 until you press Ctrl+C.

```sh
./dev game --web
```

Open the printed address in desktop Chrome or Edge and press **Start shift**. Add `?play` to skip the start panel or `?drag` to look by dragging without pointer lock. `?scale=0.75` renders fewer pixels and `?scale=1.5` renders more. Join several with `&`, for example `?play&scale=0.75`.

The web build [prepares the station finishes](surfaces.md) before linking and [compresses the station and shaders](compress.mjs) after linking. It verifies the complete decoded body against the original before replacing `game.data`. Keep that file beside the scripts and serve it as binary. The [loader](station.mjs) accepts raw or gzip bytes, checks the expanded size and limits either representation to 256 MiB. A failed station transfer, 30 seconds without a new chunk of station data or a mismatched bundle shows an error. Check that the host published all the player files together, then use **Reload**.

If the player script or WebAssembly takes over 30 seconds after the station unpacks, the game keeps loading and offers **Reload**. Wait to keep the current download, or press **Tab** to focus **Reload** and **Enter** to start a fresh page. If loading finishes while the button has focus, focus moves to **Start shift**. [Check both routes](review.md).

### Use make directly

| Command | Result |
|---|---|
| `make game` | Builds `out/game/player/game.exe` and runs the play tests. It does not open the game |
| `make game-web` | Builds the WebGPU page into `out/game-web/player` |
| `make game-serve` | Builds the page if needed and serves it on 127.0.0.1. Set `PORT=8081` to change the default 8080 |

Each player includes the station and both sets of shaders. The web player includes only the final colour maps. Rebuild after changing the pack. Pass `--pack PATH` to `game.exe` to try another compiled station without rebuilding.

To configure with CMake yourself, pass the absolute path of a compiled pack.

```powershell
node examples/night-line/build.mjs --out out/night-line
$pack = (Resolve-Path out/night-line/night-line.pack).Path
cmake -S examples/game -B out/game -G Ninja -DCMAKE_BUILD_TYPE=Release "-DSTATION_PACK=$pack"
cmake --build out/game
```

## Controls

[Edit a colour grade](../../docs/night-shift.md#share-a-colour-grade) under **H** in web Pipeline, or supply `--exposure`, `--temperature`, `--contrast` and `--saturation` to `game.exe --pipeline`. Press **J** to compare with the original after setting a grade.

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

Press **G** to see draws and target pixels for the main camera and the counter monitor. During play, press **V** to add the overhead camera. Compare **2** at native resolution with **1** at 0.75×. The main and overhead pixel counts fall while the monitor stays at 320 × 240. **0** restores the starting scale. Pixel counts measure target area, so they cannot tell you how many times a pixel was shaded or how long a frame took. Press **G** again to stop counting.

## Inspect a parcel

Add `--varnish` or `?pipeline&varnish` for [glossier printing](../../docs/fx.md#paint-roughness-under-a-mask). Omit the option for matte ink. The eight slots share a single extra 524,284-byte linear texture when enabled.

Press **N** to drop a parcel. Look down and hold **Z** to see the red Track 7 panel on the left and the arrow pointing right. For a closer look, press **backtick** and descend with **Q**. Aim at the parcel and press **X**. Turn and press **N** again. The ticket turns with the next parcel and leaves no copy on the floor.

The [dispatch ticket, folded paper and striped flax binding](parcel-label.hpp) are original MIT artwork drawn in code. The print uses the [Night Shift typeface](font.hpp) and a decorative barcode. The [parcel builder](props.hpp) projects the print onto the paper triangles once in local space. All eight slots share the mesh and textures, with each ticket attached to its own parcel.

## Meet the clerk

Press **C**. The clerk will put his right glove to the brim of his cap. Back away with **S** for a full-length view or circle him with **A** or **D** and the mouse. He notices a sustained look in free flight. Look away and come back after a few seconds for another salute. Press **C** or **backtick** to resume where you were walking.

Press **V** and walk to either end of the hall. The split camera tracks the clerk and cuts away a column when it blocks him. The little monitor on the counter stays fixed. Look at Tally on the desk for a wave, then take the key and unlock the red lever with **E**. Turn around as soon as the signal turns green. The Night Meridian leaves through the lit arches behind you.

![Split view of the counter and the clerk](counter.png)

## Test without a player

`--smoke N` plays N frames at a fixed 1/60 s. The game's autopilot turns to the key, presses E, turns to the lever and presses E again through the same input as a person. A run of 180 frames or more must clear the shift.

```powershell
out/game/player/game.exe --smoke 180
out/game/player/game.exe --smoke 60 --capture out/game-split.png --size 1600x900
out/game/player/game.exe --smoke 300 --visible --no-vsync
```

Frames count from 0 and follow the same schedule for every N, so choose N to stop at the view you want.

| Frame | Script |
|---|---|
| 0 | Untouched start view. This is all `--smoke 1` draws |
| 1 onward | Autopilot looks and presses E until the line is clear |
| 8 and 24 | F on and off |
| 36 and 72 | V opens and closes the overhead camera. `--smoke 60` ends with it open |
| 76 and 100 | T turns evening dust on and off. The game shows a message if dust is unavailable |
| About 110 | Shift cleared. The clerk salutes and the express starts to move after a short pause |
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

Each view is limited to 8192 pixels per side. The forward Device allows 33,554,432 pixels across all targets. Night Shift's single-sample HDR Pipeline budgets 18,874,368 pixels at 40 bytes per pixel, leaving 48 MiB of the [768 MiB target limit](../../docs/display.md#memory-and-speed) for allocation padding. Both paths reserve the monitor first, then divide the remaining pixels equally in split view. A view over a limit shrinks to fit and keeps its proportions.

At 3840 × 2160 the forward renderer fits 2×. The Pipeline fits 1.5× and caps a 2× request at about 1.51×. At 1920 × 1080 both fit 2×. Check the Windows title or press **H** in the browser for the main target and the effective scale when capped. In `window.nightShift`, `scale` is the request. After a draw, `effectiveScale` refers to the main viewport in the fitted canvas. A capped value uses the square root of the pixel area ratio. Ordinary nearest-pixel rounding keeps the requested value. `viewWidth` and `viewHeight` are zero until the first draw.

The browser fits the canvas uniformly inside the device side limit, 8192 per axis and 8,294,400 total pixels. Windows also fits oversized clients uniformly within 8192 per side. Resizing back restores the requested scale when it fits. The existing monitor and split-view budgets still apply.

Holding **Z** changes the player's field of view over 0.18 seconds. It leaves the overhead lens, monitor and interaction reach alone. Inspecting the key eases the lens back to 1×. If you keep holding **Z**, zoom returns when you stow the key.

### Frame cap

The player sleeps between frames and wakes for input, so a cap also lowers CPU and GPU use. A late frame skips the missed ones without a burst afterwards.

- With vsync on, the display rate is still the upper limit. Caps that divide it evenly, such as 60 at 120 Hz, look smoothest. A cap at or just below the display rate can drop an occasional frame, so leave `--limit` off there.
- Use `--no-vsync` with a cap above the display rate.
- Below 10 the shift runs slower than real time, because one frame advances the game by at most 0.1 s.
- While you drag or resize the window, Windows drives drawing at about 60 Hz or less and the cap can pace unevenly.
- The browser has no cap. It draws once per animation frame.

## Edit the clerk in Blender

The game uses the [baked pose samples](clerk-clips.hpp). To edit them, start in a Windows x64 developer PowerShell at the repo root after `make game`. Put Blender 5.1 on PATH. The following commands export the actual unposed C++ mesh and bind each rigid shell to its joint. They work from the checked-in clips without downloading a model.

```powershell
cl.exe /nologo /EHsc /O2 /DNDEBUG /std:c++latest /MD /permissive- /Zc:__cplusplus /utf-8 /I. /external:Iout/game/_deps/glm-src /external:W0 examples/game/author/uniform.cpp /Foout/uniform.obj /Feout/uniform.exe
./out/uniform.exe out/uniform.txt
blender -b --factory-startup --python-exit-code 1 --python examples/game/author/rig.py -- out/uniform.txt examples/game/clerk-clips.hpp out/clerk.blend
```

Open `out/clerk.blend`. Select **Clerk** in the Outliner and pick **Idle**, **Walk** or **Salute** in the Action Editor. Try adjusting the head nod during Salute at frame 41. Key the bone's quaternion rotation and save. The exporter reads local quaternion keys and pelvis location at 30 Hz scene time, with fewer samples for slowly changing poses. Keep the names, pivots, object transform, FPS and action lengths intact. The game replaces the mesh from C++ on each build. Edit [uniform](props.hpp) to change its shape.

```powershell
blender -b --factory-startup --python-exit-code 1 --python examples/game/author/rig.py -- out/uniform.txt out/edited.hpp out/clerk.blend --rebake
```

Review `out/edited.hpp` before copying it over `examples/game/clerk-clips.hpp`. Rebuild both players and check a walk, a stop and the glove against the visor. If Blender cannot find an action, check its spelling and first slot, or regenerate the file from the original header. A round trip through Blender can change the last bit of a normalized quaternion.

For a new performance, [generate Kimodo takes](author/kimodo/README.md) first. From the repository root with the three selected JSON files in `out/clerk-takes`, run

```powershell
blender -b --factory-startup --python-exit-code 1 --python examples/game/author/rig.py -- out/uniform.txt out/new-clips.hpp out/new-clerk.blend --takes out/clerk-takes --contact 88
```

[rig.py](author/rig.py) maps world-space landmarks onto the shorter limbs, uses a two-link solve to hold the planted foot and guides the glove to the brim. [clerk.hpp](clerk.hpp) blends the 15 local rotations, advances a full walk cycle per 1.13 m of travel and seats the lower boot on the floor. [game.hpp](game.hpp) applies one pose to all cameras. No inference runs in the game.

## Troubleshooting

- **Configure stops at STATION_PACK.** Build the pack with `node examples/night-line/build.mjs --out out/night-line` and pass its absolute path.
- **The Windows window stops for several seconds right after it opens.** Windows starts its Game Bar for a program called `game.exe`. On the test computer the window then stopped for about 12 s in two of six starts, and in none of six after `game.exe` was copied to `night-shift.exe` in the same folder. Start the copy to avoid it. See the [measurements](../../docs/progress.md#start-without-a-twelve-second-pause).
- **Missing station pack or shader folder at startup.** Rebuild the `game` target. It stages both beside the executable. Running a copied `game.exe` needs the `shaders` folder and pack next to it, or `--pack`.
- **A Night Shift warning appears at startup.** The station loaded with a fallback, such as a clock hand that stays still. The game remains playable. Rebuild the Night Line pack if the warning is unexpected. The browser also lists these in `window.nightShift.notes`.
- **The scripted shift was not cleared.** Repeat with `--visible` to watch the run, or add `--capture` to save its last frame. A custom `--pack` can block the view of the key or lever.
- **Keys do nothing.** Click the view to give it focus. In the browser, focus leaves the game while a menu or button is selected.
- **The mouse does not turn the camera.** Click once to lock it. If the browser refuses pointer lock, drag instead or open the page with `?drag`. On Windows raw mouse input can be unavailable in remote sessions, where right-drag and arrow keys still work.
- **The cursor stays hidden on Windows.** Press Escape or switch windows to release it.
- **The browser reports WebGPU unavailable or a software adapter.** Use a current desktop Chrome or Edge, enable hardware acceleration and update the graphics driver. Serve from `127.0.0.1` or https, since WebGPU requires a secure page.
- **Graphics device lost or Rendering stopped.** The page stops drawing and shows the message. Reload to rebuild the station. On Windows the player rebuilds the device and restarts the shift up to two times, then exits with the error.
- **Low frame rate.** The browser caps the drawing buffer at 2× device pixels and 3840 × 2160 pixels in total. Press **1** or try `?scale=0.75` or `--scale 0.75`, shrink the window, or compare `--no-vsync` on Windows. Check that no `--limit` is set. Report the adapter line with any timing.

## Limits

- The hall, train, walking bounds, boot shadows and column cutaway are authored for this station. Free flight allows passage through props. The contact patches are painted, and the express moves as one rigid object.
- Windows needs a Direct3D 12 adapter with Shader Model 6.5. Build with MSVC or clang-cl because the entry point is `wmain`.
- `--capture` uses an offscreen device, so it cannot record a visible window. The browser has no capture option. Use the browser's screenshot tools.
- A smoke run checks that frames render and that the shift can be won. It does not compare images or check that F, V and T look right.
- The Windows player draws during a window drag at about 60 Hz, or less under a lower cap. Minimizing pauses the game.
- Device loss in the browser needs a reload. Progress in the current shift is lost.
