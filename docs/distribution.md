# Install the C++ SDK

Use the C++ SDK in the [current release](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.10) to add rendering to an application. You need CMake 3.28 or newer and a C++23 toolchain. The default package prepares frames on the CPU and depends only on GLM. Enable **device** for a visible result. If you want a ready-made game with input, assets and live editing, [start a game](../examples/starter/README.md) instead.

## Start with vcpkg

These two lines install the default package into your vcpkg checkout, for every project that uses it. They fetch the files of the release first, because RaySynapse is not in the central registry yet.

```sh
git clone --depth 1 -b v0.1.0-alpha.10 https://github.com/georgevibing/raysynapse
vcpkg install raysynapse --overlay-ports=raysynapse/ports
```

`find_package(RaySynapse CONFIG REQUIRED COMPONENTS render)` then finds it in a project that uses the vcpkg toolchain file. The vcpkg inside Visual Studio only installs from a manifest, so use a checkout of your own. For a game, pin the version in the project instead, as below.

[Download the two ready-to-build projects](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.10/raysynapse-0.1.0-alpha.10-vcpkg.zip). Open `cpu` or `device` and follow the included README. Each directory includes both manifests with the exact pins. To set up an existing application, follow the steps below.

Use a current [vcpkg checkout](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started) with Git. The project maintains its own [Git registry](https://learn.microsoft.com/en-us/vcpkg/consume/git-registries). Only the name `raysynapse` comes from it. Pin the registry and commit both JSON files with your project.

1. Copy the [first frame](../examples/first-frame/main.cpp) into an empty directory as `main.cpp`.
2. Save this as `vcpkg.json`.

```json
{
  "builtin-baseline": "9818f30a97c7d9a6e00fc86708cd065773d16ec8",
  "dependencies": ["raysynapse"]
}
```

3. Save this as `vcpkg-configuration.json`. The baseline pins the [commit that registered this version](https://github.com/georgevibing/raysynapse/commit/33f72adfb96e2cac8fb69d5cb57c2c7da6dae305).

```json
{
  "registries": [
    {
      "kind": "git",
      "repository": "https://github.com/georgevibing/raysynapse.git",
      "baseline": "33f72adfb96e2cac8fb69d5cb57c2c7da6dae305",
      "packages": ["raysynapse"]
    }
  ]
}
```

4. Add `CMakeLists.txt` alongside the two files.

```cmake
cmake_minimum_required(VERSION 3.28)
project(MyGame LANGUAGES CXX)
find_package(RaySynapse CONFIG REQUIRED COMPONENTS render)
add_executable(my-game main.cpp)
target_link_libraries(my-game PRIVATE RaySynapse::render)
```

5. In an x64 developer PowerShell with Ninja and `VCPKG_ROOT` pointing to the bootstrapped vcpkg directory, run

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build
./build/my-game.exe
```

CMake runs the install. Expect `Opaque draws: 1` in the terminal. With a POSIX shell use `$VCPKG_ROOT` and `./build/my-game`. Merge these entries into existing manifests and retain your own built-in baseline if it already supplies compatible dependencies.

## Draw on hardware

Copy [the entire first draw project](../examples/installed/README.md) and add both JSON files. In `vcpkg.json` replace the dependencies list with `[{"name":"raysynapse","features":["device"]}]`. Configure and build as above. On Windows run `ctest --test-dir build -C Release -V`. Look for a 960 × 540 triangle in `build/frame.png`. Keep the staged shaders with the executable.

```cmake
find_package(RaySynapse CONFIG REQUIRED COMPONENTS device)
target_link_libraries(my-game PRIVATE RaySynapse::device)
engine_stage_forward(my-game)
```

The device port installs Slang on the build host and compiles the stock programs for the target. Staging copies the requested profiles or preloads them into WebAssembly. A project with [custom materials](shaders.md) also needs `slangc` available when building the application.

Use a separate SDK and build tree for [Emscripten WebGPU](../examples/installed/README.md#browser-webgpu). The browser checks the adapter before fetching the application. Windows D3D12 libraries cannot be linked into a web build. To use the full [starter with an installed SDK](../examples/starter/README.md#link-an-installed-c-sdk), enable `device`, `stage` and `text`. Keep the matching checkout for the model importer, publisher and other authoring tools.

For browser builds in an activated Emscripten 7.0.5 environment, run these commands in the first draw directory. The community triplet needs the host SDK on PATH.

```powershell
$env:EMSCRIPTEN_ROOT = "$env:EMSDK/upstream/emscripten"
cmake -S . -B out/web -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=wasm32-emscripten "-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=$env:EMSCRIPTEN_ROOT/cmake/Modules/Platform/Emscripten.cmake"
cmake --build out/web
python -m http.server 8080 --bind 127.0.0.1 --directory out/web/player
```

Open [localhost](http://127.0.0.1:8080/) and check for the same triangle and a hardware adapter name.

## Choose components

The [module table](../engine/README.md#choose-modules) describes the APIs. Installed CMake targets use `RaySynapse::` and source targets use `engine::`. The C++ headers and namespaces stay the same.

| vcpkg feature | Installed CMake targets, omitting the prefix |
| --- | --- |
| Always | `render` |
| `assets` | `assets`, `assets-stream` |
| `animation` | `animation` |
| `stage` | `stage`, plus assets and animation |
| `materials` | `materials` |
| `material-json` | `material-io`, plus materials and nlohmann/json |
| `editor` | `editor`, plus `material-editor` and `material-io` when materials are enabled |
| `text` | `text` using stb_truetype |
| `shaping` | `shaping` for [Arabic, Hebrew, Indic and Thai](text.md), plus text. It compiles in HarfBuzz and SheenBidi |
| `sound` | `sound`, which plays on Windows and in the browser. On Linux it mixes without an output |
| `input` | `input` for [keyboard, mouse, gamepads and touch](input.md). On Linux it has no devices of its own |
| `save` | `save` for [saved games and settings](saving.md) |
| `navigation` | `navigation` for [walkable ground, paths and crowds](navigation.md) |
| `physics` | `physics` for [bodies, characters and vehicles](physics.md). It compiles in Jolt Physics |
| `device` | `device`, stock shader helpers and the SDK-free `upscale` adapter on Windows |

## Conan 2

With a configured Conan profile and Ninja, these two lines build the package and keep it in your Conan cache.

```sh
git clone --depth 1 -b v0.1.0-alpha.10 https://github.com/georgevibing/raysynapse
conan create raysynapse/packaging/conan -s compiler.cppstd=23 -c tools.cmake.cmaketoolchain:generator=Ninja --build=missing
```

To work from a smaller download, use the [recipe and external consumer test](../packaging/conan/README.md) in the [source archive](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.10/raysynapse-0.1.0-alpha.10-sdk.tar.gz). Extract it and run this from the extracted directory with a configured Conan profile.

```sh
conan create packaging/conan -s compiler.cppstd=23 -c tools.cmake.cmaketoolchain:generator=Ninja --build=missing
```

Now add `raysynapse/0.1.0-alpha.10` to your application's requirements and use CMakeDeps and CMakeToolchain. The recipe is local to your Conan cache. Repeat the create step on a new machine or publish the tested recipe to your team's Conan remote.

## Direct CMake and FetchContent

The named [archive and checksums](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.10) contain the library, two small examples and Conan recipe. From the extracted folder with GLM installed, run

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DRAYSYNAPSE_INSTALL=ON
cmake --build build --config Release
cmake --install build --config Release --prefix ./sdk
```

Add the absolute path to `sdk` to the consumer's `CMAKE_PREFIX_PATH` and use the same `find_package` call. Supply the [module switches](../engine/README.md#choose-modules) when configuring the SDK. With FetchContent, use the public Git tag `v0.1.0-alpha.10`, set `SOURCE_SUBDIR engine` and link the existing `engine::render` target. Source builds retain their pinned dependency downloads.

## Recovery and upgrades

- If vcpkg cannot read `versions/baseline.json`, your checkout may predate the built-in pin. Run `git -C "$env:VCPKG_ROOT" fetch origin 9818f30a97c7d9a6e00fc86708cd065773d16ec8` in PowerShell, or use a fresh vcpkg checkout. Retry in a new build directory.
- If CMake cannot find RaySynapse, check the vcpkg toolchain setting, Conan preset or install prefix. Reconfigure in a fresh directory after changing toolchains.
- A missing requested component names the available set. Add its feature or option, rebuild the SDK and relink. Keep the GLM installation, architecture and Windows C runtime compatible with the player.
- Keep the installed headers, libraries, CMake files and shader data together. Use separate prefixes for different module sets and versions. Rebuild shaders, assets and the application together on upgrade. Revert the dependency pins and rebuild to roll back.
- The SDK carries the version of the [release](releases.md#pick-a-version) it ships in. Pin the full prerelease through the package manager. CMake checks the numeric part and reports the full identifier in `RaySynapse_SDK_VERSION`.

## Distribution tracker

Adoption P0.1 covers distribution to other projects. This table tracks the user-facing delivery paths. Every channel ships in the one [release](releases.md#maintain-a-release) under its version. Keep the [test log](progress.md#install-the-c-sdk) and the [packaging notes](../packaging/README.md) current with each change.

| Language and channel | State | Next check |
| --- | --- | --- |
| C++ · source and CMake SDK | Published · [0.1.0-alpha.10](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.10) · standalone consumer passed | Retest relocation, missing components and shader staging on each release |
| C++ · project vcpkg registry | Published · [pinned projects](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.10/raysynapse-0.1.0-alpha.10-vcpkg.zip) · CPU on Windows and Linux, D3D12 and WebGPU from Windows | Verify both manifests and repeat an uncached install on each release |
| C++ · Conan 2 | Published · [recipe](../packaging/conan/README.md) for a local cache or team remote · CPU on Windows and Linux, D3D12 on Windows | Repeat the external consumer test with fresh profiles on Windows and Linux |
| C++ · central registries | Planned | Track public usage, compatibility and maintenance history before applying to the [vcpkg registry](https://learn.microsoft.com/en-us/vcpkg/contributing/maintainer-guide) and [ConanCenter](https://github.com/conan-io/conan-center-index/blob/master/docs/adding_packages/inclusion_criteria_for_new_recipes.md) |
| JavaScript · `create-raysynapse` | Local [creator and pack tests](../packages/create-raysynapse/package.test.mjs). No public npm release | Select a creator version and renderer pin, test the packed CLI on a clean machine and verify both generated game builds before publishing |
| TypeScript · `raysynapse` on npm | Published · [0.1.0-alpha.10](https://www.npmjs.com/package/raysynapse) · [guide](typescript.md) · built and tested on every commit | [The workflow publishes it](releases.md#maintain-a-release) when the release page goes live. Draw with the published package in hardware Chromium and Safari on each release |
| Other languages | Unscheduled | Record a real consumer and platform before choosing the interface and release channel |

The creator scaffolds a C++ game. The TypeScript package lets a page call the renderer without C++. Neither channel is required by the C++ SDK.
