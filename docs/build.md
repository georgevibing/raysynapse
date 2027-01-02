# Build and install

For a native C++23 application, [install the CMake SDK](distribution.md#direct-cmake-and-fetchcontent) or [add the engine from source](#integrate-with-cmake). Both work without Node.js. The game starter, web build and asset tools have separate prerequisites. No build needs PyTorch or CUDA. [What a build needs](../ARCHITECTURE.md#what-a-build-needs) lists who needs what.

[Open the hosted viewer](https://raysynapse.com/viewer/) for a quick look. Download the [release and checksums](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.14) to work locally.

For [native Vulkan](../examples/vulkan/README.md), use this checkout and a separate CMake build with `-DRAYSYNAPSE_VULKAN=ON` (legacy alias `-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON`). Windows defaults to Direct3D 12 and browsers stay WebGPU-only. Follow the [desktop](../examples/vulkan/README.md#desktop) or [Android](../examples/vulkan/README.md#android) steps and check [device coverage](devices.md#where-it-runs) before shipping.

## Try the viewer

![The WebGPU model viewer showing the procedural rangefinder camera, orbit controls and quality presets](rangefinder.png)

Extract the [viewer ZIP](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.14/raysynapse-0.1.0-alpha.14-web.zip). In that folder, run this command with Node.js 24.

```sh
node serve.mjs . 8080
```

Open [the viewer](http://127.0.0.1:8080/) in desktop Chromium with hardware WebGPU enabled. Drag to orbit, scroll to zoom, press **Space** to sweep the light and **R** to reset. Drop a self-contained GLB up to 32 MiB to inspect your own model. Files stay on your machine. Stop the server with **Ctrl+C**.

## Build from source

Try [Pocket Cosmos](drawing.md) with the viewer, or build [Night Line](../examples/night-line/README.md) from source to explore [Studio and animation](../examples/model-viewer/README.md).

The [alpha source ZIP](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.14/raysynapse-0.1.0-alpha.14-source.zip) contains the tagged source and examples. Building the model viewer or running the portable CPU checks does not require `pnpm` (`pnpm install --frozen-lockfile` installs the tools for the offline glTF compiler and the checks of the guides).

The standalone viewer renders a generated MIT scene (`example.pack`) with orbit, zoom, light rotation and [four live presets](engineering/quality-plan.md). The browser build also packs local self-contained `.glb` files up to 32 MiB on the client with no server upload. On Windows, native `--capture` also accepts `--benchmark` and `--no-shadows`. See [examples/model-viewer/README.md](../examples/model-viewer/README.md) for prerequisites, controls and full CLI details.

```sh
# WebGPU (Emscripten, CMake 3.28+, Ninja, Node 24, slangc)
emcmake cmake -S examples/model-viewer -B out/viewer-web -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/viewer-web
node examples/model-viewer/serve.mjs out/viewer-web/player 8080

# Windows Direct3D 12 (Visual Studio 2022 C++23 shell, Windows SDK, CMake 3.28+, Ninja, Node 24, slangc)
cmake -S examples/model-viewer -B out/viewer -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/viewer
out/viewer/player/model-viewer.exe
```

With GNU Make, run `make viewer-web` then `make serve` (`PORT=8081` changes the port), or `make viewer` on Windows.

## Build the browser games

`make games` builds every game, world and viewer that raysynapse.com hosts into `out/games` and checks the folder. It needs Node 24, pnpm 12.29.0, GNU Make, CMake 3.28+, Ninja, Blender 5.1 (set `BLENDER` to the executable if needed), [Slang 2026.24](https://github.com/shader-slang/slang/releases/tag/v2026.24) with `slangc` on `PATH` and an activated Emscripten 7.0.5 environment. The first build is long.

```sh
pnpm install --frozen-lockfile
make games
node tools/serve.mjs 8080 out/games
```

Open a game by its folder, such as [the starter](http://127.0.0.1:8080/starter/). For models with KTX2 textures in Studio, run `node raysynapse/assets/basis.mjs --fetch` first.

## From clone to fire and game

The fire and game players build from source on `main`. They are not in the alpha release.

1. **Install the tools.** Install Node 24 and GNU Make. On Windows add Visual Studio 2022 or newer with Desktop development with C++. It includes CMake and Ninja. For browser builds add Emscripten 7.0.5 and set `EMSDK`. Elsewhere install CMake 3.28+ and Ninja. The Slang compiler is downloaded once.
2. **Add the game tools.** Install Blender 5.1. Set `BLENDER` to its executable if it is not on `PATH` or in the standard Windows folder. From the checkout run `pnpm install --frozen-lockfile` once.
3. **Open the menu.** Clone, start and pick something to play.

   ```sh
   git clone https://github.com/georgevibing/raysynapse.git
   cd raysynapse
   make start
   ```

   Press **I** on an entry to see its commands. Without Make run `./dev`, or `dev.cmd` on Windows.
4. **Light the fire.** Run `./dev fire` for [The Last Coal](../examples/last-coal/README.md). The Make targets `make coal` and `make coal-serve` build the same example directly.
5. **Play the game.** Run `./dev game`. The first run exports the Night Line station from Blender into a pack. Take the brass key, then unlock the route lever. Move with **W A S D**, press **E** to interact, **F** for the flashlight and **backtick** for free flight. `make game` and `make game-web` build the native and WebGPU players directly.

If a step fails, run the same task with `--dry-run` and repeat the printed command that failed. [Developer commands](dev.md) lists each task and its recovery steps. The [Night Shift tutorial](night-shift.md) walks through the game and [the game source](../examples/game/README.md) shows how it uses the renderer.

## Select lights for a pixel

Run `make lights` to compare which lights reach the same pixel with tiled and clustered selection. [Build without Make](../examples/light-selection/README.md) or [enable the experimental GPU options](../raysynapse/device/README.md#experimental-coverage-and-selection). A full list falls back to checking every light. In a 512-light stress test this fallback exceeded the 16.67 ms frame budget on both backends. See the [experiment and limits](many-lights.md).

## Run the portable no-GPU check

On Windows, Linux or macOS with a C++23 compiler, CMake 3.28+ and Node 24, run `make check` (or pass `GENERATOR="Unix Makefiles"` without Ninja) to test the render core, build [the first frame](../examples/first-frame/main.cpp) and [light selection](../examples/light-selection/README.md), then check the viewer and release metadata.

```sh
cmake -S . -B out/core -G Ninja -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build out/core
ctest --test-dir out/core --output-on-failure --no-tests=error

cmake -S examples/first-frame -B out/first-frame -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/first-frame
out/first-frame/first-frame

cmake -S examples/light-selection -B out/light-selection -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/light-selection
ctest --test-dir out/light-selection --output-on-failure --no-tests=error

node --test "examples/model-viewer/*.test.mjs" packaging/release.test.mjs
```

Expect `Opaque draws: 1` from `first-frame`. Run `make help` to list all targets in [`Makefile`](../Makefile).

## Integrate with CMake

Start with a C++23 compiler and CMake 3.28 or newer. Copy `raysynapse/` into your project or point `RAYSYNAPSE_ROOT` at its parent. CMake reuses an existing `glm::glm` target or fetches hash-pinned GLM `1.0.3`.

For CPU frame preparation, link `RaySynapse::render` alone. From the checkout, run this [first frame](../examples/first-frame/CMakeLists.txt) without a GPU, shader compiler, Node.js or Python.

```sh
cmake -S examples/first-frame -B out/frame -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DRAYSYNAPSE_BUILD_SAMPLE=OFF
cmake --build out/frame --config Release --target first-frame
ctest --test-dir out/frame -C Release -R "^first-frame$" -V --no-tests=error
```

Look for `Opaque draws: 1`. This prepares a draw list in memory. To see pixels on Windows, add the Direct3D 12 device and put `slangc` on your build machine's PATH. The following lines assume you have already defined an executable called `my_player` and want the [forward Device](../raysynapse/device/README.md).

```cmake
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../raysynapse" CACHE PATH "RaySynapse directory")
set(RAYSYNAPSE_BUILD_DEVICE ON)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

target_link_libraries(my_player PRIVATE RaySynapse::device)
raysynapse_stage_forward(my_player)
```

Use `-DBUILD_TESTING=OFF -DRAYSYNAPSE_BUILD_SAMPLE=OFF` for the library alone. Keep the staged `shaders` directory beside the player and pass its path in `Config::shaderDirectory`, as in [first draw](../examples/installed/main.cpp). With the [installed device](distribution.md#draw-on-hardware) you can stage the forward shaders without a local Slang compiler. For `Pipeline`, use `raysynapse_stage_pipeline(my_player)` and the [staging helpers](../raysynapse/device/README.md) for your chosen features.

The [module list](../raysynapse/README.md#choose-modules) covers every CMake target, its dependencies and the flags to set **before** `add_subdirectory`. Use the [starter build](../examples/starter/template/CMakeLists.txt) for a complete example with an animated character, text and photometric shaders. [Choose a rendering path](game-api.md) before combining features.

For native Ninja builds that consume read-only pinned source checkouts, set `-DRAYSYNAPSE_STABLE_SHADER_INPUTS=ON` (off by default) before `add_subdirectory` to mirror stock shader sources into `${CMAKE_BINARY_DIR}/_raysynapse_shader_mirror/<hash>` so unchanged stock shaders are reused when `RAYSYNAPSE_ROOT` moves between pins. The mirror key hashes the sorted stock file set together with `slangc` and its adjacent compiler libraries: editing a file's contents rebuilds only shaders that include it, whereas adding or removing a stock file or upgrading the compiler switches keys and triggers a full stock rebuild. Configure logs the active mirror directory, and Slang diagnostics and Ninja depfiles report mirrored paths—never edit generated files under `_raysynapse_shader_mirror`. Keep this option off during active engine shader editing (every mirrored source edit triggers a CMake reconfigure); it applies only to native Ninja source checkouts (not Emscripten, installed SDK packages, other generators, external shaders, or a second source tree sharing the same key in one build). Old `_raysynapse_shader_mirror/<hash>` directories are kept rather than deleted automatically, so prune unused ones or clean the build tree when reclaiming space.

### Build a smaller browser module

C++ exceptions work in two ways in a browser. Set `RAYSYNAPSE_WEB_EXCEPTIONS` to `-fwasm-exceptions` before `add_subdirectory`, or on the command line, for the smaller and faster one:

```sh
emcmake cmake -S . -B out/web -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_WEB_EXCEPTIONS=-fwasm-exceptions
```

The module of the starter shrinks by 15%, or 4% after compression. It calls faster too, which the test log shows in [two large scenes](progress.md#find-the-processor-time-of-two-large-scenes). Every browser with WebGPU can run it. All C++ in one module needs the same flag, so libraries that you compiled with `-fexceptions` must be compiled again. The default stays `-fexceptions`.

A game that never sets `ReadOptions::deriveThinFeatures` can leave out its code with `-DRAYSYNAPSE_ASSETS_THIN_FEATURES=OFF`. That saves 7 kB after compression. Setting the option in such a build throws an error that names the switch.

## Qualification and limitations

- The production target is the NVIDIA GeForce RTX 4090 on Windows. The [device coverage table](devices.md#where-it-runs) lists the separate browser checks, including Safari and Chromium on Apple M5, and the remaining hardware gaps.
- Direct3D 12 targets Windows x64 (feature level 12.0, Shader Model 6.5, optional inline DXR 1.1). Native Vulkan is a selectable C++ backend enabled with `-DRAYSYNAPSE_VULKAN=ON` (legacy alias `-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON`) and is exercised on Windows RTX 4090 hardware plus offscreen Linux software (WSL llvmpipe). WebGPU runs the raster path in browsers. Native macOS builds cover the portable CPU libraries and tests only.
- Photometric lighting, physical sky, shadow page caching, normal and joint filtering, live material map replacement (`RAYSYNAPSE_MATERIAL_MAPS`), GPU visibility culling and Streamline reconstruction are experimental opt-ins disabled by default. APIs, shader layouts and `SCENE001` pack formats may change during alpha.
- This preview makes no claims of production readiness, cross-GPU stability or visual parity between Direct3D 12 and WebGPU.
