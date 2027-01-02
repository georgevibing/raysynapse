# Install RaySynapse with Conan 2

Use CMake 3.28 or newer, Ninja, Conan 2 and a C++23 developer shell. On Windows use Developer PowerShell for x64. Run `conan profile detect` once if you need a default profile.

## Add the recipe to your cache

Extract [raysynapse-0.1.0-alpha.14-sdk.tar.gz](https://github.com/georgevibing/raysynapse/releases/download/v0.1.0-alpha.14/raysynapse-0.1.0-alpha.14-sdk.tar.gz). Run this command from the extracted directory.

```sh
conan create packaging/conan -s compiler.cppstd=23 -c tools.cmake.cmaketoolchain:generator=Ninja --build=missing
```

Expect `RaySynapse SDK check passed` on a native build. This command builds the render core, tests an external CMake consumer and keeps the recipe and sources in your Conan cache. Repeat it on fresh machines and CI. ConanCenter supplies the dependencies. The RaySynapse recipe comes from the archive.

## Use it in your project

In a new directory put the archive's [first frame](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/first-frame/main.cpp) in `main.cpp`. Add this `conanfile.txt`.

```ini
[requires]
raysynapse/0.1.0-alpha.14

[generators]
CMakeDeps
CMakeToolchain
```

Create `CMakeLists.txt` alongside it.

```cmake
cmake_minimum_required(VERSION 3.28)
project(FirstFrame LANGUAGES CXX)
find_package(RaySynapse CONFIG REQUIRED COMPONENTS render)
add_executable(first-frame main.cpp)
target_link_libraries(first-frame PRIVATE RaySynapse::render)
```

Configure and build from your new project.

```sh
conan install . -of out/release -s compiler.cppstd=23 -c tools.cmake.cmaketoolchain:generator=Ninja --build=missing
cmake --preset conan-release
cmake --build --preset conan-release
./out/release/first-frame
```

Expect `Opaque draws: 1`. The core prepares a frame on the CPU. For Debug use a separate output directory, pass `-s build_type=Debug` and use the `conan-debug` preset.

## Add modules

Append an `[options]` section to `conanfile.txt`, then repeat the install and build commands. For example, to link `RaySynapse::stage` enable both dependencies.

```ini
[options]
raysynapse/*:assets=True
raysynapse/*:animation=True
```

The other switches are `materials`, `material_json` (requires `materials`), `editor`, `text`, `shaping` (requires `text`), `sound`, `input`, `save`, `navigation`, `physics` and `device`. Each defaults to off. `physics` and `shaping` download the sources of the libraries they compile in, checked by their hash, and the package holds the licences. For a missing component enable its switch and rerun `conan install` with `--build=missing`. Keep the same options and compiler profile when rebuilding.

For the [first GPU draw](https://github.com/georgevibing/raysynapse/blob/v0.1.0-alpha.14/examples/installed/CMakeLists.txt) enable `device` and put the host Slang compiler `slangc` on PATH before building the package. The device requires Windows D3D12 or an Emscripten WebGPU toolchain. Link `RaySynapse::device` and call `engine_stage_forward(your_target)` to ship the forward shaders.
