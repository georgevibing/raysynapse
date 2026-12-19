# Start your own game

Create a small project with your own animated model moving on screen. It includes a sun with shadows, text in several scripts and two custom surface shaders. The same code builds a Windows program and a web page, and one command packages both to share.

[Play the unchanged starter in your browser](https://georgevibing.github.io/raysynapse/starter/) with desktop Chrome or Edge.

![A robot on a tiled floor under a blue sky, with a greeting and the key list in the corner. Captured from the Windows player.](starter.png)

## Create and run

From a RaySynapse checkout:

```sh
./dev new ../my-game
cd ../my-game
./dev             # Windows
./dev --web       # Browser, http://127.0.0.1:8080
./dev package     # dist/windows/MyGame.exe and dist/web/ to share
```

In PowerShell use `./dev.cmd`. The first run downloads a pinned [Slang](https://github.com/shader-slang/slang) compiler and installs the model importer with pnpm. Later runs rebuild only what changed.

A robot drives with WASD and blends between its Idle and Walk clips. Press 1, 2 or 3 for the standard, toon and dissolve looks. Press backtick to fly and again to return.

Without a checkout, the [create-raysynapse](../../packages/create-raysynapse/README.md) package makes the same project. It is not on the npm registry yet. [Build it from a checkout](#check-the-package) to try it.

## Share it

`./dev package` builds both players and writes four things into `dist/`.

| Output | Use |
| --- | --- |
| `dist/windows/` | `MyGame.exe` with its `shaders/` and `content/` folders |
| `dist/MyGame-windows.zip` | The same folder in one file. Players unpack it and start the program |
| `dist/web/` | A static web page. Upload the contents to a web host |
| `dist/MyGame-web.zip` | The same files with `index.html` at the top |

The Windows program carries the C++ runtime and opens without a console window. A computer with Windows 10 or 11 and a Direct3D 12 graphics card needs nothing installed. Packaging stops if the program would need a DLL that Windows does not include.

Try the web folder with `./dev serve`. It serves `dist/web` from a subfolder with only basic file types, like a plain web host. Then upload it. The rules for a host are short.

| Rule | Why |
| --- | --- |
| HTTPS | Browsers turn WebGPU off on plain `http://` pages. The page then says it needs a secure address |
| Any folder | Every file loads by relative address |
| Usual types for `.html` and `.js` | With `.wasm` as `application/wasm` the program starts sooner. With any other type it still starts |
| No extra headers | The game uses one thread and needs no cross-origin isolation |
| Compression if offered | 3.1 MB becomes 0.6 MB with gzip for the unchanged starter |

This was checked in Chromium from a subfolder of a plain local server, with `.wasm` sent as `application/octet-stream`, and on GitHub Pages, where [the starter above](https://georgevibing.github.io/raysynapse/starter/) is hosted. Other hosts and game portals follow the same rules but were not tried.

A browser without WebGPU gets an explanation before anything large downloads. It names what to do in that browser. Add `"download": "https://…"` to `raysynapse.json` to show a link to your Windows build there. The game is tested in desktop Chrome and Edge.

## The renderer is pinned

`raysynapse.json` in the game names one exact RaySynapse commit.

```json
{
  "title": "My game",
  "renderer": {
    "repository": "https://github.com/georgevibing/raysynapse.git",
    "revision": "0123456789abcdef0123456789abcdef01234567"
  }
}
```

Commit this file with the game. Someone who clones only the game runs `./dev`. It fetches that commit into `.raysynapse/` inside the game folder and builds with it, whatever has happened to RaySynapse since. git checks the download against the commit name. Without git the commit is downloaded from GitHub as an archive.

```sh
./dev upgrade            # Move the pin to the newest RaySynapse
./dev upgrade <name>     # Or to a tag, branch or commit
./dev doctor             # Show the renderer and tools in use
```

An upgrade is the only thing that changes the pin. It fetches the new renderer first, then rewrites `raysynapse.json`, lists the template files that changed and prints the command that goes back. Your own files are never edited. Build and play before you commit the new pin. Earlier renderers stay in `.raysynapse/` so that going back is quick. The folder holds about 270 MB after the first build. Delete it whenever you like. `./dev` restores what the pin needs.

`./dev new` also writes `raysynapse.local.json`, which points the game at the checkout that created it. That file is not committed and applies to your computer only. Builds then use your checkout, including uncommitted changes. Before you share a build, run `./dev package --pinned` to build with the committed pin, as a teammate would. A pin must be a commit that exists in the repository it names, so push the renderer commit first if you work on RaySynapse itself.

Projects created before the pin stored a path as `"root"` and start with `node run.mjs`. They keep working with the checkout they name. To move one over, create a new project and copy your `main.cpp`, `models/`, `shaders/` and `fonts/` into it.

## Use your own model

Put a `.glb` in `models/`, delete `robot.glb` and run again. With several files the first by name is the player and the others stand behind it. No code changes are needed.

The player walks with the first clip whose name contains `walk` and rests with the first that contains `idle`. Case does not matter. Without a match the first clip in the file plays. To use another clip, ask for it in [main.cpp](template/main.cpp).

```cpp
model.play(jumping ? "jump" : speed > 0 ? "walk" : "idle"); // Blends for 0.2 s when the clip changes.
```

`model.motion->player` is an [engine::animation::Player](../../engine/animation/README.md). Use it to layer clips, aim a bone, reach for a target or play a clip once.

The importer prepares common exports.

- Occlusion in a separate image is packed with roughness and metalness. If it uses another UV map than the other textures it is skipped with a note.
- Skeletons, shape keys and moving objects play when the file has animation. The build prints the clip names.
- A character without animation stands in its rest pose.
- If an animation cannot be used, the model stands still and the build says why. The usual cause is more than eight bones on one vertex.
- Glow textures are skipped with a note.
- Mirrored transforms, damaged files and unsupported features stop the build. The message names the file and the fix.

## Resize and recover

Run the game, move with WASD, then try 2, 3 and 1 while narrowing the window. Portrait mode puts movement and material controls on separate lines. Below a 3:5 aspect ratio the camera widens its vertical field so the turning character stays visible. Wait for the Japanese, Chinese and Korean greetings to check the second font. Very small windows and unusually wide poses can still crop content.

Use `./dev build` or `./dev build --web` to check a replacement without launching. The build hashes the GLBs, imports changed models under the build folder and waits for the full set before installing it. A rejected import leaves the last successful player usable. Correct the named GLB or move it outside `models/`, then run again. A successful export without a usable clip can still replace motion with a static pose. Check the printed clip names.

If an edit does not show up after restoring files from an archive or a backup, their dates are older than the last build. Run `./dev build --clean`.

Run one build at a time per output directory. This protects against rejected imports. It does not provide live replacement inside a running game or crash-safe deployment.

## What you need

| Player | Install |
| --- | --- |
| Windows | Node.js 24, git and Visual Studio 2022 or newer with **Desktop development with C++**. It includes CMake and Ninja |
| Browser | Node.js 24, git, CMake 3.28, Ninja and Emscripten 7.0.5. Open it in desktop Chrome or Edge with WebGPU |

`./dev` finds Visual Studio on its own, so any terminal works. It finds Emscripten when `EMSDK` names its folder, or when an `emsdk` folder sits in your home folder. If something is missing it prints the install step. `./dev doctor` lists everything it found.

## Files

[template/main.cpp](template/main.cpp) is the game. Window, input and loading code sits in [template/host](template/host). `dev`, `dev.cmd` and [dev.mjs](template/dev.mjs) start the tools. `dev.mjs` only restores the pinned renderer and hands over to [run.mjs](run.mjs) inside it, so the build and package steps always match the renderer in use.

See [surface shaders](../../docs/shaders.md), [text](../../docs/text.md) and [drawing meshes from code](../../docs/meshes.md) for the next step. [author.mjs](author.mjs) generates the sample robot.

## Check the package

`create-raysynapse` creates the same project without a checkout and pins the commit it was assembled from.

```sh
node packages/create-raysynapse/build.mjs out/create-raysynapse --pack
cd ..
npm exec --package=./raysynapse/out/create-raysynapse/create-raysynapse-0.1.0-alpha.3.tgz -- create-raysynapse my-game
```

Assemble it from a commit that is on the public repository. A game cannot fetch a pin that exists only on your computer.

## Limits

There is no physics or sound in the template. Clips play in place, so export walks without forward movement. Animated vertices are computed on the CPU each frame. For a crowd read about [GPU skinning](../../docs/skinning.md). It does not hot reload. The browser player needs WebGPU. The Windows package has no installer, icon or code signature, so Windows may ask before the first start.
