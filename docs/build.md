# Build and install

[Open the hosted viewer](https://georgevibing.github.io/raysynapse/viewer/) for a quick look. Download the [release and checksums](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.3) to work locally.

## Try the viewer

![The WebGPU model viewer showing the procedural rangefinder camera, orbit controls and quality presets](rangefinder.png)

Extract the [viewer ZIP](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.3/raysynapse-0.1.0-alpha.3-web.zip). In that folder, run this command with Node.js 24.

```sh
node serve.mjs . 8080
```

Open [the viewer](http://127.0.0.1:8080/) in desktop Chromium with hardware WebGPU enabled. Drag to orbit, scroll to zoom, press **Space** to sweep the light and **R** to reset. Drop a self-contained GLB up to 32 MiB to inspect your own model. Files stay on your machine. Stop the server with **Ctrl+C**.

## Build from source

Try [Pocket Cosmos](drawing.md) with the viewer, or build [Night Line](../examples/night-line/README.md) from source to explore [Studio and animation](../examples/model-viewer/README.md).

The [alpha source ZIP](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.3/raysynapse-0.1.0-alpha.3-source.zip) contains the tagged source and examples. Building the model viewer or running the portable CPU checks does not require `pnpm` (`pnpm install --frozen-lockfile` installs the tools for the offline glTF compiler and [documentation site](../website/README.md)).

The standalone viewer renders a generated MIT scene (`example.pack`) with orbit, zoom, light rotation and [four live presets](quality-plan.md). The browser build also packs local self-contained `.glb` files up to 32 MiB on the client with no server upload. On Windows, native `--capture` also accepts `--benchmark` and `--no-shadows`. See [examples/model-viewer/README.md](../examples/model-viewer/README.md) for prerequisites, controls and full CLI details.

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

## From clone to fire and game

The fire and game players build from source on `main`. They are not in the alpha release.

1. **Install the tools.** On Windows use a Visual Studio x64 developer shell with the Windows SDK. Put Node 24, GNU Make, CMake 3.28+, Ninja and [`slangc`](https://github.com/shader-slang/slang/releases/tag/v2026.24) on `PATH`. For the browser builds add Emscripten (`emcmake` on `PATH`).
2. **Add the game tools.** Install Blender 5.1. Set `BLENDER` to its executable if it is not on `PATH` or in the standard Windows folder. From the checkout run `pnpm install --frozen-lockfile` once.
3. **Find the tasks.** Clone and list what you can run.

   ```sh
   git clone https://github.com/georgevibing/raysynapse.git
   cd raysynapse
   ./dev list
   ```

   On Windows run `dev.cmd` with the same arguments. Add `--dry-run` to any task to print its commands without running them.
4. **Light the fire.** Run `./dev fire` for [The Last Coal](../examples/last-coal/README.md). The Make targets `make coal` and `make coal-serve` build the same example directly.
5. **Play the game.** Run `./dev game`. The first run exports the Night Line station from Blender into a pack. Take the brass key, then unlock the route lever. Move with **W A S D**, press **E** to interact, **F** for the flashlight and **backtick** for free flight. `make game` and `make game-web` build the native and WebGPU players directly.

If a step fails, run the same task with `--dry-run` and repeat the printed command that failed. [Developer commands](dev.md) lists each task and its recovery steps. The [Night Shift tutorial](night-shift.md) walks through the game and [the game source](../examples/game/README.md) shows how it uses the renderer.

## Select lights for a pixel

Run `make lights` to compare which lights reach the same pixel with tiled and clustered selection. [Build without Make](../examples/light-selection/README.md) or [enable the experimental GPU options](../engine/device/README.md#experimental-coverage-and-selection). A full list falls back to checking every light. In a 512-light stress test this fallback exceeded the 16.67 ms frame budget on both backends. See the [experiment and limits](many-lights.md).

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

node --test "examples/model-viewer/*.test.mjs" website/release.test.mjs
```

Expect `Opaque draws: 1` from `first-frame`. Run `make help` to list all targets in [`Makefile`](../Makefile).

## Integrate with CMake

Add `engine/` to your application and enable only the modules you need. CMake reuses an existing `glm::glm` target or fetches hash-pinned GLM `1.0.3`.

```cmake
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../raysynapse" CACHE PATH "RaySynapse directory")
set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_ASSETS ON)
add_subdirectory("${RAYSYNAPSE_ROOT}/engine" renderer)

target_link_libraries(my_player PRIVATE engine::device engine::assets)
engine_stage_pipeline(my_player)
```

For CPU-only frame preparation, omit both options and shader staging and link `engine::render` as shown in [examples/first-frame/CMakeLists.txt](../examples/first-frame/CMakeLists.txt).

| Target | CMake option | Role |
|---|---|---|
| [`engine::render`](../engine/render/README.md) | Always on | Header-only C++23 scene, camera, culling, frame packets and [world utilities](../engine/world/README.md) |
| [`engine::assets`](../engine/assets/README.md) | `ENGINE_BUILD_ASSETS` | `SCENE001` pack reader and optional offline Node glTF compiler |
| [`engine::device`](../engine/device/README.md) | `ENGINE_BUILD_DEVICE` | [Direct3D 12](../engine/device/d3d12/README.md) (Windows) or [WebGPU](../engine/device/webgpu/README.md) (Emscripten) with `slangc` shaders |
| [`engine::animation`](../engine/animation/README.md) | `ENGINE_BUILD_ANIMATION` | Skeletal playback, morphs, CPU skinning and optional `.rig` import |
| [`engine::materials`](../engine/materials/README.md) | `ENGINE_BUILD_MATERIALS` | Inherited PBR surface definitions and optional JSON sidecars (`ENGINE_MATERIAL_JSON`) |
| [`engine::editor`](../engine/README.md#register-edits-in-code) | `ENGINE_BUILD_EDITOR` | Development-only edit bindings using hash-pinned `nlohmann/json` `3.12.0` |
| [`engine::upscale`](../engine/device/d3d12/upscale/README.md) | Windows device + `ENGINE_ENABLE_STREAMLINE` | Experimental D3D12 adapter (SDK-free default, proprietary NVIDIA DLLs excluded) |

## Qualification and limitations

- Hardware runs are confirmed only on an NVIDIA GeForce RTX 4090 under Windows Direct3D 12 and desktop Chromium WebGPU. Integrated GPUs, other discrete GPU architectures, non-Chromium browsers and mobile devices are not qualified.
- Direct3D 12 targets Windows x64 (feature level 12.0, Shader Model 6.5, optional inline DXR 1.1). WebGPU runs the raster path only. Linux and macOS builds cover the portable CPU libraries and tests only.
- Photometric lighting, physical sky, shadow page caching, normal and joint filtering, live material map replacement (`ENGINE_MATERIAL_MAPS`), GPU visibility culling and Streamline reconstruction are experimental opt-ins disabled by default. APIs, shader layouts and `SCENE001` pack formats may change during alpha.
- This preview makes no claims of production readiness, cross-GPU stability or visual parity between Direct3D 12 and WebGPU.
