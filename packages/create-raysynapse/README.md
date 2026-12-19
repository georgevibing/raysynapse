# create-raysynapse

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
