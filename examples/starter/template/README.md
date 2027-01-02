# Your game

```sh
./dev             # Build and play on Windows
./dev --web       # Build and play in the browser, on Windows, macOS or Linux
./dev check       # Build and run headless verification (--all for both players, --json for agents)
./dev shot        # Play a JSON input script and save named PNGs + state JSONs (--input ...)
./dev compare A B # Compare two PNG screenshots (--out diff.png)
./dev measure     # Time the frames, and compare with an earlier build (--keep NAME, --against NAME)
./dev package     # Write dist/ to share
./dev help        # Every command
```

AI coding agents should read [AGENTS.md](AGENTS.md) (and [game.schema.json](game.schema.json) before editing [game.json](game.json)).

Keep `RAYSYNAPSE.md` with the starter code and robot. It records their MIT license and the included font credits. The `dist/windows` and `dist/web` directories and ZIPs are generated outputs. Store your own files outside them.

In PowerShell type `./dev.cmd`. Anywhere, `node dev.mjs` does the same.

Move with WASD, the arrow keys or the left stick of a gamepad. Space, or the lower button of a gamepad, leaves a blue copy of the player behind, up to eight. Press 1, 2 or 3 for the standard, toon and dissolve looks, and 3 again for the wobble from shaders/wobble.slang, which moves the vertices. [looks.hpp](looks.hpp) sets each look on the materials. Backtick flies the camera with WASD, Q, E and dragging. Press it again to return. Escape closes the Windows player, unless `Game::escape()` in your game uses it first. Medium and High use the [bloom pyramid](https://github.com/georgevibing/raysynapse/blob/main/docs/finish.md#bloom-pyramid), which keeps moving lights steady. Press 4 to compare the local filter with coverage bloom and temporal history filtering. Both start off.

The game picks a starting quality. On Windows press F5 for Auto, F6 for Low, F7 for Medium or F8 for High. In the browser use the quality list. Its selection survives a reload. On a touchscreen the left stick moves and the right button copies. A missing WebGPU adapter stops startup before the game downloads.

For [upscaling](https://raysynapse.com/docs/upscaling/), change `GAME_UPSCALING` from `OFF` to `ON` in [CMakeLists.txt](CMakeLists.txt) and rebuild with `./dev --web --clean` or, on Windows, `./dev --clean`.
The mode starts at Off and the technique at Automatic; the menus show what actually draws when you change them.
Try Quality, Temporal reconstruction and Off while walking; backtick still enters and leaves free flight.

## Change it while it runs

Leave `./dev` or `./dev --web` running and save a file. The game on screen follows.

| Save | What happens |
| --- | --- |
| [game.json](game.json) | Sky, sun, text, where scenery stands and material values change in place, in well under a second |
| A model in [models](models), or a picture beside it | The running game loads the replacement after import. That covers its mesh, textures, materials and clips |
| A `.slang` file in [shaders](shaders) | The shader is compiled again and used from the next frame |
| `main.cpp`, anything in [host](host), `CMakeLists.txt` | The game is built again and restarts where it was |

The player keeps its position and heading, the camera stays and the look you chose stays. Press Space and save a shader or another model. The blue copy stays. Replacing the player's own model removes its copies and starts its animation again. `./dev` prints how long each save took to reach the screen.

When a save cannot be used, the game keeps what it had and shows the reason in yellow at the bottom of the window. The terminal has the full message. That covers a damaged model, a renamed clip, a mistake in `game.json`, a shader that does not compile and C++ that does not build. Save a corrected file and the message goes away.

A restart after a C++ edit keeps what `save()` in [main.cpp](main.cpp) returns and hands it to `restore()`. Add the values your game must not lose, such as a score. Change `restore()` together with `save()`. When the number of values no longer matches, the sample ignores them and starts fresh.

In the browser, open the address `./dev --web` prints and leave the tab open. Only that tab follows your saves. If you reload it or open a second tab, the page first fetches what changed since the last full build and shows the same game. A packaged game contains none of this.

## Make it yours

| Change | Where |
| --- | --- |
| Rules | [main.cpp](main.cpp) |
| Cameras | [views.hpp](views.hpp) follows the player, lets you look around with a drag or the right stick, stays out of walls and switches to the cameras of the level and to free flight. See [game cameras](https://raysynapse.com/docs/game-cameras/) |
| The player and its actions | [game.json](game.json) names the player's file in [models](models) and the clip each action plays |
| Sky, sun, scenery, material values and text | [game.json](game.json), described below |
| Animation | [moves.hpp](moves.hpp) blends the player's clips by speed and turning and turns its head toward the camera, using the clips `game.json` gives the actions `idle`, `walk` and `turn`. See the [animation graph guide](https://github.com/georgevibing/raysynapse/blob/main/docs/animation-graph.md). `world->play(model, "walk")` in [main.cpp](main.cpp) plays a clip directly when there is no graph |
| Models that come and go | `world->stage` in [main.cpp](main.cpp) loads, copies, moves, tints and removes models during play. Space shows it. The [stage guide](https://github.com/georgevibing/raysynapse/blob/main/docs/stage.md) lists every call |
| Scenery | Every other model in [models](models): `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz`. Adding one never changes the player |
| The level | A `.glb` laid out in Blender in [levels](levels), named under `"level"` in [game.json](game.json). Its lights, cameras and start point come with it. C cycles its cameras. See [Build a level in Blender](https://github.com/georgevibing/raysynapse/blob/main/docs/levels.md) |
| Surface shaders | [shaders](shaders), then the name in `CMakeLists.txt` and in `Quality::shaders` |
| Fonts | [fonts](fonts), then the file name in [host/hud.hpp](host/hud.hpp) |
| Sounds | Put a `.wav`, `.ogg` or `.mp3` in [sounds](sounds) and write `sounds.play("name")` in [main.cpp](main.cpp). See [Play sounds](https://github.com/georgevibing/raysynapse/blob/main/docs/sound.md) |
| Keys, gamepad buttons and touch | [actions.hpp](actions.hpp) names what the player can do and lists the controls for it. See [input](https://github.com/georgevibing/raysynapse/blob/main/docs/input.md) |
| Saves and settings | `host::settings()` keeps what the player chose, and `host::saveOptions()` starts a store for saved games. See [Save games and settings](https://github.com/georgevibing/raysynapse/blob/main/docs/saving.md) |
| Window and loading | [host](host) |
| Title | `raysynapse.json`. Saves are found by it. Before you change the title of a game that people play, add `"id"` with the old one |

The build prints the clips it found in each file. If `game.json` asks for a clip the file does not have, for example after an action was renamed in Blender, the build stops, lists the clips the file does have and keeps the game you built last. Export walks in place, without forward movement.

`set(GAME_ACTIONS idle walk)` in `CMakeLists.txt` lists the actions `main.cpp` plays on the player. An animated player needs each of them under `player.actions`. If one is missing or mistyped, such as `"walkk"` for `"walk"`, the build stops, names the action and keeps the game you built last. When you play a new action in `main.cpp`, add it to that list and to `game.json`. `game.json` can hold more actions than the list, and a player without clips needs none.

### What game.json holds

```json
{
  "player": { "model": "robot.glb", "actions": { "idle": "Idle", "walk": "Walk", "turn": "Turn" }, "size": 1.6 },
  "scene": {
    "sky": [0.3, 0.45, 0.7],
    "sun": { "toward": [0.5, 1, 0.45], "light": [3.4, 3.1, 2.7] },
    "objects": [
      { "model": "crate.glb", "at": [2, 0, -1], "turn": 30, "size": 1 },
      { "model": "crate.glb", "at": [-3, 0, -2] }
    ]
  },
  "materials": {
    "robot.glb": { "Shell": { "colour": [0.9, 0.2, 0.1], "roughness": 0.4 } }
  },
  "text": [
    { "words": "WASD move", "at": [34, 88], "size": 20, "when": "wide" }
  ]
}
```

| Setting | Meaning | When left out |
| --- | --- | --- |
| `player.model` | The file in `models/` that WASD moves | Required |
| `player.actions` | An action name used in `main.cpp` and the clip it plays | No actions |
| `player.size`, `size` of an object | Length of the longest side in metres, 0.01 to 1000 | 1.6 |
| `scene.sky` | Background colour, red, green and blue from 0 to 1 | `[0.3, 0.45, 0.7]` |
| `scene.sun.toward` | Direction from the ground to the sun. X is right, Y is up, Z is toward the camera. Y must be above 0 | `[0.5, 1, 0.45]` |
| `scene.sun.light` | Brightness of the sun, red, green and blue from 0 to 1000 | `[3.4, 3.1, 2.7]` |
| `scene.objects` | Scenery. Each entry places one model `at` a position in metres, turned by `turn` degrees around the vertical. The same file can appear many times | A model nobody places stands behind the player |
| `materials` | For a file and a material name from Blender, any of `colour` (three or four numbers from 0 to 1), `roughness`, `metallic` (0 to 1), `glow` (red, green and blue from 0 up) and `wetting`, which says [how it takes water](https://raysynapse.com/docs/rain-and-snow/#say-how-a-material-takes-water) in a game with rain | The values in the file |
| `text` | Lines on screen. `at` is right and down from the top left corner of a window 720 units tall. `when` is `"always"`, `"wide"` or `"narrow"` for landscape or portrait windows | No text |

A misspelt setting or a value outside its range stops the build and names what belongs there. A material value replaces the number in the file. A texture on the model still multiplies the colour.

`World` in [host/world.hpp](host/world.hpp) reads these values. `main.cpp` uses them as `world->sky`, `world->text` and `model.at`. Change either file when your game needs more than the table offers.

`NotoSansCJK-sample.ttf` holds only the characters of the sample greetings. Replace it with a full font before writing your own Japanese, Chinese or Korean text. Missing characters show as a box.

## Share it

```sh
./dev package
```

This builds both players and writes

| Output | Use |
| --- | --- |
| `dist/windows/` | The game for Windows. `<Name>.exe` with its `shaders/` and `content/` folders. Keep them together |
| `dist/<Name>-windows.zip` | The same folder in one file to send. Players unpack it and start the program. Nothing else needs installing |
| `dist/web/` | The game as a web page. Upload the contents to a web host |
| `dist/<Name>-web.zip` | The same files with `index.html` at the top, the layout game portals ask for |

`<Name>` is the title from `raysynapse.json` without spaces. Add `--windows` or `--web` to write one of them. On macOS and Linux only the web package is built.

Each package holds a `licenses/` folder with the licence texts of the renderer and the libraries built into the game, any licence file from [fonts](fonts) and a `NOTICES.txt` that lists them. Keep it with the game. If a text was not found on your computer, the command says so and `NOTICES.txt` gives its address. Add the notices for your own models, fonts and code.

A package is replaced only by a complete one. If the web player lacks a file its page loads, such as `game.data`, the command names it and keeps the last package. Run `./dev build --web`, with `--clean` if the file stays missing, then `./dev package` again.

For optional signed runtime files in a finished Windows game, follow [the packaging instructions](https://raysynapse.com/docs/upscaling/#package-a-finished-windows-game); `./dev package --windows --upscale-runtime DIR` copies verified files into `vendor/<provider>/` and creates their lock automatically. The starter template does not wire vendor runtimes by default: enable `RAYSYNAPSE_ENABLE_STREAMLINE` or `RAYSYNAPSE_ENABLE_FSR_SIGNED` in a source build's `CMakeLists.txt` and pass those folders in `Config::vendorUpscaling` (for example in `host/windows.cpp`).

### Put the web folder online

Run `./dev serve` and open the address it prints. It serves `dist/web` from a subfolder with only basic file types, like a plain web host. If the game plays there, it plays on a host that follows these rules.

- **Use HTTPS.** Browsers turn WebGPU off on plain `http://` pages, except on your own computer. The page then says it needs a secure address.
- **Any folder works.** The page loads its files by relative address, so `https://example.org/games/mine/` is fine.
- **No special headers.** Serve `.html` and `.js` with their usual types. If the host can, serve `.wasm` as `application/wasm`. Without that the game still starts, a little later.
- **Turn on compression** if the host offers it. The unchanged starter is a 9.8 MB download and 2.3 MB with gzip.

On GitHub Pages, publish the contents of `dist/web` in any folder of the site. It needs no configuration.

Players need a browser with WebGPU. The game was run in desktop Chrome, Edge and Firefox on Windows. Any other browser gets a short explanation before anything large downloads. To offer those players the Windows build, add its address to `raysynapse.json`.

```json
"download": "https://example.org/MyGame-windows.zip"
```

## The renderer is pinned

`raysynapse.json` names one exact RaySynapse commit. `./dev` downloads that commit once into `.raysynapse/` and builds with it. Commit `raysynapse.json` with your game. Anyone who clones the game gets the same renderer, whatever has happened to RaySynapse since.

```sh
./dev upgrade            # Move to the newest RaySynapse
./dev upgrade v0.2.0     # Or to a tag, branch or commit
./dev doctor             # Show the renderer and tools in use
```

An upgrade changes only the pin. It lists the template files that differ in the new renderer, so you can copy what you want into your own. It also prints the command that goes back. `.raysynapse/` holds about 270 MB and can be deleted at any time. `./dev` restores what the pin needs.

If `raysynapse.local.json` exists, it names a RaySynapse folder on this computer to build with instead. `./dev new` writes it when you create the game from a checkout. It is not committed. Add `--pinned` to any command to ignore it, and do that once before you share a build.

## Quality, touch and other devices

Choose Low, Medium or High. [raster.hpp](raster.hpp) sets shadow size and bloom, and reserves the bloom pyramid where a level has bloom. Medium and High shadow the sun in three and four [cascades](https://github.com/georgevibing/raysynapse/blob/main/docs/sun-shadows.md) out to 40 and 80 m, and two coarser maps shade what stands still out to 320 m. The last value of a row is that reach, and zero turns it off. Low keeps one shadow map around the player. Set `cascades` to zero in a level to turn them off. Medium draws five 1024² pages, High six and Low the small sun map. Only the chosen level's pages, history and reflection images are in memory. Every level [rebuilds fine detail](https://raysynapse.com/docs/lighting-motion/) from earlier frames. High [reflects](https://raysynapse.com/docs/reflections/) in glossy surfaces. Change the `true` after `.01f` to `false` to turn that off. [host/resolution.hpp](host/resolution.hpp) has the size of the scene and of the picture for every preset and for each step of Auto, on Windows and in the browser. Write `Scale::off` in the rows of a preset to draw it without rebuilding. Read `host::preset` for the current tier. Changing tiers calls `Game::choose`. The starter selects prepared settings and resets history.

- **Browser.** Set `?quality=low`, `medium`, `high` or `auto` in the address, or use the menu at the top right. A manual selection is saved for this game. To forget it, pick Auto. The page also [notes a start that failed](https://raysynapse.com/docs/reach/#what-the-browser-stores) and then starts one preset lower for 30 days. Both stay in the browser of the player.
- **Auto.** In the browser it measures the graphics card behind the loading cover. It aims at the rate of the display, up to 120 frames a second at High and 60 below. When frames come late it first draws a smaller scene, then a lower preset. After a calm time the scene gets larger again. A higher preset waits for the next start.
- **Windows.** Start with `--quality auto`, `low`, `medium` or `high`. Auto checks available graphics memory at startup. The F5–F8 keys change the choice until you quit.
- **Touch.** Use the stick and Space together to steer and copy. Drag elsewhere on the left to move or on the right to look around. A short right tap also presses Space. These controls have been tested with simulated touch on desktop.
- **A browser without WebGPU**, or one whose graphics device does not start, gets a message before anything large downloads.

The game ran in Chromium, Edge and Firefox on one Windows computer. [Devices and browsers](https://github.com/georgevibing/raysynapse/blob/main/docs/devices.md) lists what was run and gives the steps to check another device. Type `JSON.stringify(game)` in the browser console to read the quality in use, the graphics card and the middle frame time.

## Switch quality during play

Set `switchQuality` to `true` in [raster.hpp](raster.hpp) and run again. Walk with WASD and press **Enter** to go from one sample per pixel and a 512 × 512 shadow map to 4× MSAA and a 2048 × 2048 map. Look at the moving silhouette and its shadow. Press **Enter** again to return.

Both settings use the same device and reserve extra GPU memory at startup. If the player cannot allocate it, set `switchQuality` back to `false` and rebuild.

## Play it the same way every time

For a test, let the game play itself. Override `script` in `main.cpp` and return the keys for each frame. Without it the starter's own short walk plays.

```cpp
host::Input script(unsigned frame) override {
    host::Input input;
    input.held = 1u << unsigned(host::Key::w);                    // Walk forwards the whole time.
    if (frame == 60)
        input.edges = 1u << unsigned(host::Key::space);           // Press Space once.
    return input;
}
```

```sh
./dev -- --smoke 180 --capture frame.png   # 180 frames without a window, the last one saved
./dev -- --smoke 120 --frames frames       # also save every frame as frames/N.png
./dev -- --tour 600                        # 600 frames in the window, at the display's pace
```

In the browser add `?smoke=180` to the address. `window.game.state` becomes `done` when the frames are drawn. Add `&step` to wait after each frame until a test calls `window.game.step()`. The [District](https://github.com/georgevibing/raysynapse/tree/main/examples/district#readme) level is tested this way on both players.

## If something stops

- **`./dev` answers `Permission denied` on macOS or Linux.** The game was committed on Windows, where git records `dev` as an ordinary file. Run `sh ./dev` or `node dev.mjs`. To fix it for every clone, run `git update-index --chmod=+x dev` on any system, then commit and push. `git ls-files -s dev` shows 100755 once it is recorded.
- **A tool is missing.** The message names it and how to install it. `./dev doctor` lists them all. Windows needs Node.js 24, git and Visual Studio 2022 or newer with Desktop development with C++. The browser build needs Node.js 24, git, CMake, Ninja and Emscripten.
- **The renderer cannot be fetched.** Check the connection and that `renderer.revision` in `raysynapse.json` is a commit that exists at `renderer.repository`.
- **A model is rejected.** A failed model import keeps the last working player. Fix the file named in the message or move it outside `models/` and run again.
- **A clip or the player's file is not found.** The message lists the clips or files that exist. Change the name in Blender or in `game.json`.
- **An action is missing or mistyped.** The message names the action the game plays and the ones `game.json` has. Rename or add it under `player.actions`. If `main.cpp` no longer plays it, take it out of `GAME_ACTIONS` in `CMakeLists.txt`.
- **`./dev package` says a file is missing.** The last package in `dist/` was kept. Run `./dev build` or `./dev build --web`, with `--clean` if it happens again, then package again.
- **There is no sound.** A browser plays none before the first click, tap or key press, and the game says so. `./dev check` and other scripted runs are silent on purpose. Otherwise read `game.sound` in the state: `reason` and `problems` name the cause.
- **A save does not reach the running game.** Read the last lines `./dev` printed. A yellow message in the game means the save was refused. In the browser, use the tab opened from the printed address. A project made before live editing has no `host/live.hpp`. It still builds and plays, and needs the newer [host](host) files to follow saves.
- **The Windows window stops for several seconds right after it opens.** Windows starts its Game Bar for a program called `game.exe`, and on the test computer that held up about every second start for 12 seconds. This project builds `out/windows/player/playtest.exe` and `./dev package` names the program after your game, so do not rename either to `game.exe` and do not call the game "Game".
- **An edit does not show up after a build.** Files restored from an archive can carry old dates, and the build then skips them. Run `./dev build --clean`.
- **A build is interrupted.** Keep the last working player. If the error names a backup folder, recover those files first. Retry with one build at a time per target.
- **The folders moved.** Correct or delete `raysynapse.local.json`.

The fonts are Noto Sans under the [SIL Open Font License](fonts/OFL.txt). The robot, the shaders and the sounds are MIT. All of them are yours to replace.
