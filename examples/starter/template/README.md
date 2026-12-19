# Your game

```sh
./dev             # Build and play on Windows
./dev --web       # Build and play in the browser, on Windows, macOS or Linux
./dev package     # Write dist/ to share
./dev help        # Every command
```

In PowerShell type `./dev.cmd`. Anywhere, `node dev.mjs` does the same.

Move with WASD or the arrow keys. Press 1, 2 or 3 for the standard, toon and dissolve looks. Backtick flies the camera with WASD, Q, E and dragging. Press it again to return. Escape closes the Windows player.

## Make it yours

| Change | Where |
| --- | --- |
| Rules, camera, light and text | [main.cpp](main.cpp) |
| The player and its actions | [game.json](game.json) names the player's file in [models](models) and the clip each action plays |
| Animation | `model.play("walk")` in [main.cpp](main.cpp) blends to the clip that `game.json` gives the action `walk` |
| Scenery | Every other `.glb` in [models](models). Adding one never changes the player |
| Surface shaders | [shaders](shaders), then the name in `CMakeLists.txt` and in `Quality::shaders` |
| Fonts | [fonts](fonts), then the file name in `main.cpp` |
| Keys, window and loading | [host](host) |
| Title | `raysynapse.json` |

Each model is scaled so its longest side is 1.6 m. The build prints the clips it found in each file. If `game.json` asks for a clip the file does not have, for example after an action was renamed in Blender, the build stops, lists the clips the file does have and keeps the game you built last. Export walks in place, without forward movement.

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

Players need a browser with WebGPU. The game is tested in desktop Chrome and Edge. Any other browser gets a short explanation before anything large downloads. To offer those players the Windows build, add its address to `raysynapse.json`.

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

## Switch quality during play

Set `switchQuality` to `true` in [raster.hpp](raster.hpp) and run again. Walk with WASD and press **Enter** to go from one sample per pixel and a 512 × 512 shadow map to 4× MSAA and a 2048 × 2048 map. Look at the moving silhouette and its shadow. Press **Enter** again to return.

Both settings use the same device and reserve extra GPU memory at startup. If the player cannot allocate it, set `switchQuality` back to `false` and rebuild. This restores the original single profile with one sample per pixel and a 2048 × 2048 shadow map.

## If something stops

- **A tool is missing.** The message names it and how to install it. `./dev doctor` lists them all. Windows needs Node.js 24, git and Visual Studio 2022 or newer with Desktop development with C++. The browser build needs Node.js 24, git, CMake, Ninja and Emscripten.
- **The renderer cannot be fetched.** Check the connection and that `renderer.revision` in `raysynapse.json` is a commit that exists at `renderer.repository`.
- **A model is rejected.** A failed model import keeps the last working player. Fix the file named in the message or move it outside `models/` and run again.
- **A clip or the player's file is not found.** The message lists the clips or files that exist. Change the name in Blender or in `game.json`.
- **An edit does not show up.** Files restored from an archive can carry old dates, and the build then skips them. Run `./dev build --clean`.
- **A build is interrupted.** Keep the last working player. If the error names a backup folder, recover those files first. Retry with one build at a time per target.
- **The folders moved.** Correct or delete `raysynapse.local.json`.

The fonts are Noto Sans under the [SIL Open Font License](fonts/OFL.txt). The robot and the shaders are MIT. Both are yours to replace.
