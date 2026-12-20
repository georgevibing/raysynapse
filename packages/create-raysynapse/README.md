# create-raysynapse

The creator is [planned for npm](https://github.com/georgevibing/raysynapse/blob/main/docs/distribution.md#distribution-tracker). Until publication, use `./dev new my-game` from the renderer checkout. The command below shows the intended npm workflow.

Start a C++ game that runs on Windows and in the browser from one codebase, drawn by the [RaySynapse](https://github.com/georgevibing/raysynapse) renderer.

```sh
npm create raysynapse my-game
cd my-game
./dev            # Build and play. In PowerShell use ./dev.cmd
./dev --web      # Play in the browser
./dev package    # Write dist/windows and dist/web to share
```

The new folder holds a small game with a character you steer, sunlight with shadows, text and two surface shaders. Put your own `.glb` in `models/` and edit `main.cpp`.

The game names one exact renderer commit in `raysynapse.json`. The first run fetches that commit into `.raysynapse/` inside the game folder. Anyone who clones the game gets the same renderer. Move to a newer one with `./dev upgrade`.

## What you need

| Player | Install |
| --- | --- |
| Windows | Node.js 24, git and Visual Studio 2022 or newer with **Desktop development with C++** |
| Browser | Node.js 24, git, CMake 3.28, Ninja and Emscripten 7.0.5. Open the game in desktop Chrome or Edge |

See the [starter guide](https://github.com/georgevibing/raysynapse/blob/main/examples/starter/README.md) for models, packaging and hosting.

## If `./dev` is refused after a clone

The new folder has an executable `dev`. A game first committed on Windows loses that, because git there records `dev` as an ordinary file with mode 100644. A clone on macOS or Linux then answers `Permission denied`. Run `sh ./dev` or `node dev.mjs` instead. To fix it for every clone, run this once on any system and push.

```sh
git update-index --chmod=+x dev
git commit -m "Make dev executable"
```

## Licences

This package is MIT. `NOTICES.md` names the Noto fonts and the sample robot that the new game contains. `./dev package` adds a `licenses/` folder to every game it writes, with the licences of the renderer and the libraries built into it.

## Assemble the package

From a RaySynapse checkout, at a commit that is on the public repository:

```sh
node packages/create-raysynapse/build.mjs out/create-raysynapse --pack
```

Choose a fresh or empty directory. Inside a checkout, use a subdirectory of `out/`. To refresh an existing assembly, repeat the command including `--pack`. It verifies the files against `.raysynapse-assembly.json`, builds the new package beside them and replaces the old one only after packing succeeds. The receipt stays out of the npm archive.

If you changed a file or have an older folder without a receipt, keep it and choose a new directory. The archive includes the MIT license and template credits. Each generated project carries them in `RAYSYNAPSE.md`.
