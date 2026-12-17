# RaySynapse

[**Explore the worlds**](https://georgevibing.github.io/raysynapse-renderer/) · [Documentation](https://georgevibing.github.io/raysynapse-renderer/docs/) · [Live model viewer](https://georgevibing.github.io/raysynapse-renderer/viewer/)

[**Download the WebGPU viewer**](https://github.com/georgevibing/raysynapse-renderer/releases/download/v0.1.0-alpha.1/raysynapse-0.1.0-alpha.1-web.zip) · [Alpha release and checksums](https://github.com/georgevibing/raysynapse-renderer/releases/tag/v0.1.0-alpha.1) · [Viewer controls](examples/model-viewer/README.md#controls) · [MIT license](LICENSE)

RaySynapse is a modular C++23 renderer for Windows Direct3D 12 and browser WebGPU. Both players share Slang shaders and scene data. Use the CPU render core with GLM alone, then add the device, materials and animation modules as needed.

[![Heliopause, a live WebGPU flight through a desert solar gate](website/media/share.jpg)](https://georgevibing.github.io/raysynapse-renderer/)

## Explore a world

Fly through [Heliopause](https://georgevibing.github.io/raysynapse-renderer/?world=heliopause), [The Drowned Choir](https://georgevibing.github.io/raysynapse-renderer/?world=choir) and [Blue Meridian](https://georgevibing.github.io/raysynapse-renderer/?world=meridian). These [examples](examples/worlds/README.md) pair the C++ render core with custom WebGPU shaders. They are on main and postdate the alpha archive. See [site development](website/README.md) to run the demos and docs with `make docs`.

## Try the viewer

![The WebGPU model viewer showing the procedural rangefinder camera, orbit controls and quality presets](docs/rangefinder.png)

Extract the [viewer ZIP](https://github.com/georgevibing/raysynapse-renderer/releases/download/v0.1.0-alpha.1/raysynapse-0.1.0-alpha.1-web.zip). In that folder, run this command with Node.js 24.

```sh
node serve.mjs . 8080
```

Open [the viewer](http://127.0.0.1:8080/) in desktop Chromium with hardware WebGPU enabled. Drag to orbit, scroll to zoom, press **Space** to sweep the light and **R** to reset. Drop a self-contained GLB up to 32 MiB to inspect your own model. Files stay on your machine. Stop the server with **Ctrl+C**.

## Build from source

The [alpha source ZIP](https://github.com/georgevibing/raysynapse-renderer/releases/download/v0.1.0-alpha.1/raysynapse-0.1.0-alpha.1-source.zip) contains the tagged source and examples. Building the model viewer or running the portable CPU checks does not require `pnpm` (`pnpm install --frozen-lockfile` is needed only for the optional offline glTF compiler).

The standalone viewer renders a generated MIT scene (`example.pack`) with orbit, zoom, light rotation and `low`, `standard` and `high` profiles. The browser build also packs local self-contained `.glb` files up to 32 MiB on the client with no server upload. On Windows, native `--capture` also accepts `--benchmark` and `--no-shadows`. See [examples/model-viewer/README.md](examples/model-viewer/README.md) for prerequisites, controls and full CLI details.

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

## Run the portable no-GPU check

On Windows, Linux or macOS with a C++23 compiler, CMake 3.28+ and Node 24, run `make check` (or pass `GENERATOR="Unix Makefiles"` without Ninja) to test the render core, build [examples/first-frame](examples/first-frame/main.cpp) and run the viewer Node tests.

```sh
cmake -S . -B out/core -G Ninja -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build out/core
ctest --test-dir out/core --output-on-failure --no-tests=error

cmake -S examples/first-frame -B out/first-frame -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/first-frame
out/first-frame/first-frame

node --test "examples/model-viewer/*.test.mjs"
```

Expect `Opaque draws: 1` from `first-frame`. Run `make help` to list all targets in [`Makefile`](Makefile).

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

For CPU-only frame preparation, omit both options and shader staging and link `engine::render` as shown in [examples/first-frame/CMakeLists.txt](examples/first-frame/CMakeLists.txt).

| Target | CMake option | Role |
|---|---|---|
| [`engine::render`](engine/render/README.md) | Always on | Header-only C++23 scene, camera, culling, frame packets and [world utilities](engine/world/README.md) |
| [`engine::assets`](engine/assets/README.md) | `ENGINE_BUILD_ASSETS` | `SCENE001` pack reader and optional offline Node glTF compiler |
| [`engine::device`](engine/device/README.md) | `ENGINE_BUILD_DEVICE` | [Direct3D 12](engine/device/d3d12/README.md) (Windows) or [WebGPU](engine/device/webgpu/README.md) (Emscripten) with `slangc` shaders |
| [`engine::animation`](engine/animation/README.md) | `ENGINE_BUILD_ANIMATION` | Skeletal playback, morphs, CPU skinning and optional `.rig` import |
| [`engine::materials`](engine/materials/README.md) | `ENGINE_BUILD_MATERIALS` | Inherited PBR surface definitions and optional JSON sidecars (`ENGINE_MATERIAL_JSON`) |
| [`engine::editor`](engine/README.md#register-edits-in-code) | `ENGINE_BUILD_EDITOR` | Development-only edit bindings using hash-pinned `nlohmann/json` `3.12.0` |
| [`engine::upscale`](engine/device/d3d12/upscale/README.md) | Windows device + `ENGINE_ENABLE_STREAMLINE` | Experimental D3D12 adapter (SDK-free default, proprietary NVIDIA DLLs excluded) |

## Qualification and limitations

- Hardware runs are confirmed only on an NVIDIA GeForce RTX 4090 under Windows Direct3D 12 and desktop Chromium WebGPU. Integrated GPUs, other discrete GPU architectures, non-Chromium browsers and mobile devices are not qualified.
- Direct3D 12 targets Windows x64 (feature level 12.0, Shader Model 6.5, optional inline DXR 1.1). WebGPU runs the raster path only. Linux and macOS builds cover the portable CPU libraries and tests only.
- Photometric lighting, physical sky, shadow page caching, normal and joint filtering, live material map replacement (`ENGINE_MATERIAL_MAPS`), GPU visibility culling and Streamline reconstruction are experimental opt-ins disabled by default. APIs, shader layouts and `SCENE001` pack formats may change during alpha.
- This preview makes no claims of production readiness, cross-GPU stability or visual parity between Direct3D 12 and WebGPU.

## License, notices and guides

RaySynapse source code, shaders and generated example fixtures are licensed under the [MIT License](LICENSE) (`Copyright (c) 2026 georgevibing and contributors`).

See [`NOTICES.md`](NOTICES.md) for the verified dependency inventory and LGPL/GPL review notes. Stock CMake C++ dependencies (`glm`, optional `nlohmann/json` and optional Streamline interface headers) use permissive upstream licenses, while GCC or MinGW-w64 builds link `libstdc++` and `libgcc` (GPL-3.0 with runtime exception) and Linux binaries link `glibc` (LGPL-2.1). Nothing in this repository is legal advice or a statement that redistribution of third-party components or build outputs is cleared.

See [`CONTRIBUTING.md`](CONTRIBUTING.md), [`CHANGELOG.md`](CHANGELOG.md) and [`SECURITY.md`](SECURITY.md) for issue reporting, preview history and private security disclosures.
