# Your game

```sh
./dev             # Build and play on Windows
./dev --web       # Build and play in the browser, on Windows, macOS or Linux
./dev package     # Write dist/ to share
./dev help        # Every command
```

In PowerShell type `./dev.cmd`. Anywhere, `node dev.mjs` does the same.

Move with WASD or the arrow keys. Space leaves a blue copy of the player behind, up to eight. Press 1, 2 or 3 for the standard, toon and dissolve looks. Backtick flies the camera with WASD, Q, E and dragging. Press it again to return. Escape closes the Windows player.

## Change it while it runs

Leave `./dev` or `./dev --web` running and save a file. The game on screen follows.

| Save | What happens |
| --- | --- |
| [game.json](game.json) | Sky, sun, text, where scenery stands and material values change in place, in well under a second |
| A `.glb` in [models](models) | The model is imported again and replaced without a pause. That covers its mesh, textures, materials and clips |
| A `.slang` file in [shaders](shaders) | The shader is compiled again and used from the next frame |
| `main.cpp`, anything in [host](host), `CMakeLists.txt` | The game is built again and restarts where it was |

The player keeps its position and heading, the camera stays and the look you chose stays. `./dev` prints how long each save took to reach the screen.

When a save cannot be used, the game keeps what it had and shows the reason in yellow at the bottom of the window. The terminal has the full message. That covers a damaged model, a renamed clip, a mistake in `game.json`, a shader that does not compile and C++ that does not build. Save a corrected file and the message goes away.

A restart after a C++ edit keeps what `save()` in [main.cpp](main.cpp) returns and hands it to `restore()`. Add the values your game must not lose, such as a score. Change `restore()` together with `save()`. When the number of values no longer matches, the sample ignores them and starts fresh.

In the browser, open the address `./dev --web` prints and leave the tab open. Only that tab follows your saves. A packaged game contains none of this.

## Make it yours

| Change | Where |
| --- | --- |
| Rules and camera | [main.cpp](main.cpp) |
| The player and its actions | [game.json](game.json) names the player's file in [models](models) and the clip each action plays |
| Sky, sun, scenery, material values and text | [game.json](game.json), described below |
| Animation | `world->play(model, "walk")` in [main.cpp](main.cpp) blends to the clip that `game.json` gives the action `walk` |
| Models that come and go | `world->stage` in [main.cpp](main.cpp) loads, copies, moves, tints and removes models during play. Space shows it. The [stage guide](https://github.com/georgevibing/raysynapse/blob/main/docs/stage.md) lists every call |
| Scenery | Every other `.glb` in [models](models). Adding one never changes the player |
| Surface shaders | [shaders](shaders), then the name in `CMakeLists.txt` and in `Quality::shaders` |
| Fonts | [fonts](fonts), then the file name in `main.cpp` |
| Keys, window and loading | [host](host) |
| Title | `raysynapse.json` |

The build prints the clips it found in each file. If `game.json` asks for a clip the file does not have, for example after an action was renamed in Blender, the build stops, lists the clips the file does have and keeps the game you built last. Export walks in place, without forward movement.

### What game.json holds

```json
{
  "player": { "model": "robot.glb", "actions": { "idle": "Idle", "walk": "Walk" }, "size": 1.6 },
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
| `materials` | For a file and a material name from Blender, any of `colour` (three or four numbers from 0 to 1), `roughness`, `metallic` (0 to 1) and `glow` (red, green and blue from 0 up) | The values in the file |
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

### Put the web folder online

Run `./dev serve` and open the address it prints. It serves `dist/web` from a subfolder with only basic file types, like a plain web host. If the game plays there, it plays on a host that follows these rules.

- **Use HTTPS.** Browsers turn WebGPU off on plain `http://` pages, except on your own computer. The page then says it needs a secure address.
- **Any folder works.** The page loads its files by relative address, so `https://example.org/games/mine/` is fine.
- **No special headers.** Serve `.html` and `.js` with their usual types. If the host can, serve `.wasm` as `application/wasm`. Without that the game still starts, a little later.
- **Turn on compression** if the host offers it. The unchanged starter is a 3.1 MB download and 0.6 MB with gzip.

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

The game has three presets, low, medium and high. [raster.hpp](raster.hpp) says what each asks of the renderer in `levels`, and the top of [host/web/host.js](host/web/host.js) says how many pixels the page draws for each in `PIXELS`. Change both for your game. `host::preset` is the one in use.

- **In the browser** the page picks one. It takes `?quality=low` from the address, then what the player chose before, then a guess from the graphics card and kind of device the browser reports. It measures a guess for the first seconds and goes one step lower when the middle frame takes more than 25 ms. It never goes up by itself. The box at the top right lets the player choose, and `Game::choose` in `main.cpp` then starts the renderer again with the new preset.
- **On Windows** start the program with `--quality low`, `medium` or `high`. Without it the game starts at high.
- **Touch.** A finger on the left half of the screen holds W, A, S and D like a stick. A short tap anywhere else presses Space. This was tried with emulated touch on a desktop only.
- **A browser without WebGPU**, or one whose graphics device does not start, gets a message before anything large downloads.

The game ran in Chromium, Edge and Firefox on one Windows computer. [Devices and browsers](https://github.com/georgevibing/raysynapse/blob/main/docs/devices.md) lists what was run and gives the steps to check another device. Type `JSON.stringify(game)` in the browser console to read the quality in use, the graphics card and the middle frame time.

## Switch quality during play

Set `switchQuality` to `true` in [raster.hpp](raster.hpp) and run again. Walk with WASD and press **Enter** to go from one sample per pixel and a 512 × 512 shadow map to 4× MSAA and a 2048 × 2048 map. Look at the moving silhouette and its shadow. Press **Enter** again to return.

Both settings use the same device and reserve extra GPU memory at startup. If the player cannot allocate it, set `switchQuality` back to `false` and rebuild. This restores the original single profile with one sample per pixel and a 2048 × 2048 shadow map.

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
./dev -- --tour 600                        # 600 frames in the window, at the display's pace
```

In the browser add `?smoke=180` to the address. `window.game.state` becomes `done` when the frames are drawn. The [District](https://github.com/georgevibing/raysynapse/tree/main/examples/district#readme) level is tested this way on both players.

## If something stops

- **A tool is missing.** The message names it and how to install it. `./dev doctor` lists them all. Windows needs Node.js 24, git and Visual Studio 2022 or newer with Desktop development with C++. The browser build needs Node.js 24, git, CMake, Ninja and Emscripten.
- **The renderer cannot be fetched.** Check the connection and that `renderer.revision` in `raysynapse.json` is a commit that exists at `renderer.repository`.
- **A model is rejected.** A failed model import keeps the last working player. Fix the file named in the message or move it outside `models/` and run again.
- **A clip or the player's file is not found.** The message lists the clips or files that exist. Change the name in Blender or in `game.json`.
- **A save does not reach the running game.** Read the last lines `./dev` printed. A yellow message in the game means the save was refused. In the browser, use the tab opened from the printed address. A project made before live editing has no `host/live.hpp`. It still builds and plays, and needs the newer [host](host) files to follow saves.
- **The Windows window stops for several seconds right after it opens.** Windows starts its Game Bar for a program called `game.exe`, and on the test computer that held up about every second start for 12 seconds. This project builds `out/windows/player/playtest.exe` and `./dev package` names the program after your game, so do not rename either to `game.exe` and do not call the game "Game".
- **An edit does not show up after a build.** Files restored from an archive can carry old dates, and the build then skips them. Run `./dev build --clean`.
- **A build is interrupted.** Keep the last working player. If the error names a backup folder, recover those files first. Retry with one build at a time per target.
- **The folders moved.** Correct or delete `raysynapse.local.json`.

The fonts are Noto Sans under the [SIL Open Font License](fonts/OFL.txt). The robot and the shaders are MIT. Both are yours to replace.
