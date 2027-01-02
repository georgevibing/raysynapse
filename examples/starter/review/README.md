# Keep a running character through edits

[The CPU test](reload.cpp) loads the starter world, spawns the blue copy made by Space and starts a custom action. It checks that reloading unchanged packs keeps the character, the copy and the animation time. A second world has identical slot numbers. Its handles must be refused by the first world, even after a reload.

## Run the regression

From the repository root, use CMake 3.28 or newer, Ninja and a native C++23 compiler. On Windows, open an x64 Visual Studio developer shell. CMake downloads the pinned GLM headers on first use.

```sh
cmake -S examples/starter/review -B out/reload-test -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/reload-test --target starter-reload --parallel 2
```

With Node 24 and the importer dependencies installed, compile just the stock robot and run the test. Use `pnpm install --frozen-lockfile` first if the importer reports a missing package.

```sh
node examples/starter/import.mjs examples/starter/template/models/robot.glb out/reload-test/robot.pack --project examples/starter/template
./out/reload-test/starter-reload out/reload-test/robot.pack out/reload-evidence
```

Expect exit code zero and `Stage isolation, shader reload, duplicate placements, changed prop, rollback and replacement passed`. The test writes its own model copies and scene in the last folder. Use a new folder for each run. A failure prints the first failed condition and leaves the files for inspection.

## Use a generated game instead

Keep the original robot in a [new starter project](../README.md). From the game's folder run `./dev build` on Windows or `./dev build --web` with the web toolchain. In PowerShell use `./dev.cmd`. Both builds write the same `robot.pack` with the Idle and Walk clips. Back in the renderer root, pick the matching command for a game in `../my-game`.

```sh
./out/reload-test/starter-reload ../my-game/out/windows/imports/robot.pack out/reload-windows
./out/reload-test/starter-reload ../my-game/out/web/imports/robot.pack out/reload-web
```

## What this checks

- The host reload path used after a shader save keeps existing copies. A custom action and a size change still work at the draw budget.
- Repeated placements keep separate identities. Changing a prop's bytes without changing its length replaces only that prop.
- A missing pack after a valid replacement leaves the old world usable. Removing a prop and replacing the player invalidate their respective handles.

This test exercises CPU state. Use [the live edit check](../README.md#change-it-while-it-runs) for the watcher, shader compilation, player output and timing on Direct3D 12 and WebGPU.

## Check that the wobble keeps the robot closed

[wobble.mjs](wobble.mjs) builds a new starter project four times with variants of its `shaders/wobble.slang` and captures scripted frame 280, where the wobble has run for 40 frames. It restores the shader afterwards. Run it from the renderer root in a developer shell, with the web toolchain and Playwright for `--web`.

```sh
node examples/starter/review/wobble.mjs ../my-game out/wobble-d3d12
STARTER_PLAYWRIGHT=<playwright folder> node examples/starter/review/wobble.mjs ../my-game out/wobble-webgpu --web
```

Every robot pixel in the moving frame needs a colour the still robot has within 8 pixels. Expect `wobble keeps the robot closed`, with at most 20 gap pixels for the shipped shader. A control that pushes along the vertex normal must show more than 20, so the check can see the cracks it opens in the wheels. `gaps-shipped.png` and `gaps-torn.png` mark the gaps in red.

## Measure the presets at the size a player gets

[tiers.mjs](tiers.mjs) with `--play` opens a window as large as the screen and plays fixed routes at 60 steps a second: a walk, a fast turn and the busiest view. It needs a web build of the starter or District, and Playwright for Chromium.

```sh
./dev build --web                     # In a game folder. Writes out/web/player.
node examples/starter/review/tiers.mjs ../my-game/out/web/player --play starter
node examples/starter/review/tiers.mjs out/district-web/player --play district --quality medium --minutes 10 --json medium.json
```

Each row prints the middle and 95th percentile frame interval, the longest one, the share of frames over one and a half refreshes, CPU time and GPU time. Above the rows are the canvas and scene sizes, the technique in use, `rendering.imageBytes`, the time to the first frame and the download. The JSON adds the GPU time of every pass.

- `--quality auto` plays like a person and reports what the page picks and each change of step.
- `--crowd` with `--quality auto` fills the view first, to see where Auto settles when it stays busy.
- `--quality switch` changes the preset with the quality box while the player walks. It prints the longest frame of each change, the least lit share of any frame and the distance walked.
- `--minutes 10` keeps playing and then measures again. Use it on a computer without a fan.
- `--uncapped` lifts the display's limit in Chromium. A GPU with time to spare lowers its clock, so two settings compare fairly only this way.
- `--browser Safari` opens the address in Safari and waits for its results. Safari gives no GPU times.
- `--query "&district=wet"` adds to the address.

Keep the window in front and other programs closed. A covered window stops drawing.
