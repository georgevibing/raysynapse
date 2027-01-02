# Install the C++ SDK

Use the C++ SDK in the [current release](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.14) to add rendering to an application. The [native CMake path](#direct-cmake-and-fetchcontent) uses CMake 3.28 or newer, a C++23 toolchain and GLM. It works without Node.js or Python. The default package prepares frames on the CPU. Enable **device** for a visible result. The [game starter](../examples/starter/README.md) uses Node.js 24 and Git.

This page is for the published version: the next release has [new names](releases.md#change-engine-to-raysynapse-in-your-game) for the headers, options and CMake functions, and the main branch has them already.

## Start with vcpkg

These two lines install the default package into your vcpkg checkout, for every project that uses it. They fetch the files of the release first, because RaySynapse is not in the central registry yet.

```sh
git clone --depth 1 -b v0.1.0-alpha.14 https://github.com/georgevibing/raysynapse
vcpkg install raysynapse --overlay-ports=raysynapse/ports
```

`find_package(RaySynapse CONFIG REQUIRED COMPONENTS render)` then finds it in a project that uses the vcpkg toolchain file. The vcpkg inside Visual Studio only installs from a manifest, so use a checkout of your own. For a game, pin the version in the project instead, as below.

[Download the two ready-to-build projects](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.14/raysynapse-0.1.0-alpha.14-vcpkg.zip). Open `cpu` or `device` and follow the included README. Each directory includes both manifests with the exact pins. To set up an existing application, follow the steps below.

Use a current [vcpkg checkout](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started) with Git. The project maintains its own [Git registry](https://learn.microsoft.com/en-us/vcpkg/consume/git-registries). Only the name `raysynapse` comes from it. Pin the registry and commit both JSON files with your project.

1. Copy the [first frame](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/first-frame/main.cpp) into an empty directory as `main.cpp`.
2. Save this as `vcpkg.json`.

```json
{
  "builtin-baseline": "9818f30a97c7d9a6e00fc86708cd065773d16ec8",
  "dependencies": ["raysynapse"]
}
```

3. Save this as `vcpkg-configuration.json`. The baseline pins the [commit that registered this version](https://github.com/georgevibing/raysynapse/commit/9e92587fb18f1bfd094e8acc4a2f48b954d2e3e8).

```json
{
  "registries": [
    {
      "kind": "git",
      "repository": "https://github.com/georgevibing/raysynapse.git",
      "baseline": "9e92587fb18f1bfd094e8acc4a2f48b954d2e3e8",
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

Copy [the entire first draw project](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/installed/README.md) and add both JSON files. In `vcpkg.json` replace the dependencies list with `[{"name":"raysynapse","features":["device"]}]`. Configure and build as above. On Windows run `ctest --test-dir build -C Release -V`. Look for a 960 × 540 triangle in `build/frame.png`. Keep the staged shaders with the executable.

```cmake
find_package(RaySynapse CONFIG REQUIRED COMPONENTS device)
target_link_libraries(my-game PRIVATE RaySynapse::device)
engine_stage_forward(my-game)
```

For **native Vulkan**, use the [direct CMake build](#direct-cmake-and-fetchcontent) below. The vcpkg and Conan device packages use the default backend for the target.

The device port installs Slang on the build host and compiles the stock programs for the target. Staging copies the requested profiles or preloads them into WebAssembly. A project with [custom materials](shaders.md) also needs `slangc` available when building the application.

Use a separate SDK and build tree for [Emscripten WebGPU](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/installed/README.md#browser-webgpu). The browser checks the adapter before fetching the application. Windows D3D12 libraries cannot be linked into a web build. To use the full [starter with an installed SDK](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/starter/README.md#link-an-installed-c-sdk), enable `device`, `stage` and `text`. Keep the matching checkout for the model importer, publisher and other authoring tools.

For browser builds in an activated Emscripten 7.0.5 environment, run these commands in the first draw directory. The community triplet needs the host SDK on PATH.

```powershell
$env:EMSCRIPTEN_ROOT = "$env:EMSDK/upstream/emscripten"
cmake -S . -B out/web -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=wasm32-emscripten "-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=$env:EMSCRIPTEN_ROOT/cmake/Modules/Platform/Emscripten.cmake"
cmake --build out/web
python -m http.server 8080 --bind 127.0.0.1 --directory out/web/player
```

Open [localhost](http://127.0.0.1:8080/) and check for the same triangle and a hardware adapter name.

## Choose components

The [module table](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/engine/README.md#choose-modules) describes the APIs. Installed CMake targets have the prefix `RaySynapse::`. The C++ headers and namespaces are those of a source build.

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
git clone --depth 1 -b v0.1.0-alpha.14 https://github.com/georgevibing/raysynapse
conan create raysynapse/packaging/conan -s compiler.cppstd=23 -c tools.cmake.cmaketoolchain:generator=Ninja --build=missing
```

To work from a smaller download, use the [recipe and external consumer test](../packaging/conan/README.md) in the [source archive](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.14/raysynapse-0.1.0-alpha.14-sdk.tar.gz). Extract it and run this from the extracted directory with a configured Conan profile.

```sh
conan create packaging/conan -s compiler.cppstd=23 -c tools.cmake.cmaketoolchain:generator=Ninja --build=missing
```

Now add `raysynapse/0.1.0-alpha.14` to your application's requirements and use CMakeDeps and CMakeToolchain. The recipe is local to your Conan cache. Repeat the create step on a new machine or publish the tested recipe to your team's Conan remote.

## Direct CMake and FetchContent

Download the C++ SDK archive ending in `-sdk.tar.gz` and verify it against the [release checksums](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.14). The archive contains the library, two small examples and a Conan recipe. With GLM installed, run these commands from the extracted directory. Add any [module switches](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/engine/README.md#choose-modules) to the first command.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DENGINE_BUILD_SAMPLE=OFF -DRAYSYNAPSE_INSTALL=ON
cmake --build build --config Release
cmake --install build --config Release --prefix ./sdk
```

For **Windows Direct3D 12**, put `slangc` on PATH and add `-DENGINE_BUILD_DEVICE=ON` to the first command. To build a [Vulkan SDK](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/installed/README.md#vulkan-on-linux-or-windows) on Windows or Linux, install the Vulkan development headers and loader, put `slangc` on PATH and use `-DENGINE_VULKAN=ON`. Use a separate build directory and install prefix for each backend. The [desktop and Android hosts](../examples/vulkan/README.md) are in the full source download.

Move the entire `sdk` directory to its final location. Add its absolute path to the consumer's `CMAKE_PREFIX_PATH` and use the same `find_package` call. With a device build, copy [first draw](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/installed/README.md) to a fresh directory and follow the steps for your backend. Expect an adapter name and a 960 × 540 triangle in `frame.png`. The stock forward shaders are precompiled. Building your own surface shaders or terrain layers still needs Slang.

With FetchContent, use the public Git tag `v0.1.0-alpha.14`, set `SOURCE_SUBDIR engine` and link the existing `engine::render` target. Source builds retain their pinned dependency downloads.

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
| C++ · source and CMake SDK | Published · [0.1.0-alpha.14](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.14) · standalone consumer passed | Retest relocation, missing components and shader staging on each release |
| C++ · project vcpkg registry | Published · [pinned projects](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.14/raysynapse-0.1.0-alpha.14-vcpkg.zip) · CPU on Windows and Linux, D3D12 and WebGPU from Windows | Verify both manifests and repeat an uncached install on each release |
| C++ · Conan 2 | Published · [recipe](../packaging/conan/README.md) for a local cache or team remote · CPU on Windows and Linux, D3D12 on Windows | Repeat the external consumer test with fresh profiles on Windows and Linux |
| C++ · central registries | Planned | Track public usage, compatibility and maintenance history before applying to the [vcpkg registry](https://learn.microsoft.com/en-us/vcpkg/contributing/maintainer-guide) and [ConanCenter](https://github.com/conan-io/conan-center-index/blob/master/docs/adding_packages/inclusion_criteria_for_new_recipes.md) |
| JavaScript · `create-raysynapse` | Local [creator and pack tests](../packages/create-raysynapse/package.test.mjs). No public npm release | Select a creator version and renderer pin, test the packed CLI on a clean machine and verify both generated game builds before publishing |
| TypeScript · `raysynapse` on npm | Published · [0.1.0-alpha.14](https://www.npmjs.com/package/raysynapse) · [guide](typescript.md) · built and tested on every commit | [The workflow publishes it](releases.md#maintain-a-release) when the release page goes live. Draw with the published package in hardware Chromium and Safari on each release |
| Other languages | Unscheduled | Record a real consumer and platform before choosing the interface and release channel |

The creator scaffolds a C++ game. The TypeScript package lets a page call the renderer without C++. Neither channel is required by the C++ SDK.
