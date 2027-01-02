# Check an indexed draw without a renderer

The [offscreen example](indexed.cpp) draws through the private [interface of the effects](../../../raysynapse/device/rhi/effects.hpp), as the renderer does. It uses the same C++ code for D3D12, Vulkan and Chromium WebGPU. It doesn't load a scene, call the public renderer, create a window or present a frame. For applications, use the [public device target](../../../raysynapse/device/README.md).

## Run the CPU checks

Use a C++23 compiler, Ninja and CMake 3.28 or newer in a source checkout. The root build needs GLM. The contract tests themselves use only the standard library. Run from the repository root.

```sh
cmake -G Ninja -S . -B out/contracts -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build out/contracts --target raysynapse-rhi-storage-tests raysynapse-rhi-offscreen-tests raysynapse-render-graph-tests
ctest --test-dir out/contracts -R "raysynapse-(rhi|render-graph)-" --output-on-failure
```

[Storage](../../../raysynapse/device/tests/rhi/storage-tests.cpp) exercises replacement, foreign references, pinned views and delayed completion. [Offscreen](offscreen-tests.cpp) runs the [handles and the frame](offscreen.cpp) of the example on a stand-in for the graphics card. Invalid arguments reach no native object and leave room for a corrected frame. An error while a frame is recorded gives that frame up. A failure during submission holds the resources until the queue is drained or destroyed, and so does a handle that is released while its frame is on its way.

The [graph tests](../../../raysynapse/device/tests/graph/tests.cpp) inspect the actual dependency edges, versions and physical ranges. A bad batch must produce zero calls to the spy encoder. The [odd-size workload](../../../raysynapse/device/tests/graph/focus.cpp) compares a graph and an explicit schedule using logical allocation sizes. Its separate scene and output images are test inputs. GPU heap alignment and residency need hardware measurements.

## Run the three-API comparison

The contributor check below targets a Windows RTX 4090, a Visual Studio x64 developer shell, Ninja, Slang and Vulkan SDK 1.1 or later. The build downloads GLM, or takes the folder that `FETCHCONTENT_SOURCE_DIR_GLM` names. Set up Emscripten with the emdawnwebgpu port and use Node 24 for the comparison tools. Set `PLAYWRIGHT_PATH` to an installed Playwright package directory with Chromium available. Neither the browser nor the Node comparison tools are linked into the native builds.

```sh
cmake -G Ninja -S tools/staging/hardware -B out/tri-dx -DCMAKE_BUILD_TYPE=Release
cmake -G Ninja -S tools/staging/hardware -B out/tri-vk -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_VULKAN=ON
emcmake cmake -G Ninja -S tools/staging/hardware -B out/tri-web -DCMAKE_BUILD_TYPE=Release
cmake --build out/tri-dx
cmake --build out/tri-vk
cmake --build out/tri-web
node tools/staging/hardware/check-native.mjs --out out/tri-native-result out/tri-dx out/tri-vk
node tools/staging/hardware/check-web.mjs --build out/tri-web --native out/tri-native-result --out out/tri-web-result
```

Repeat with `-DRHI_TEST_FAILURES=ON` on all three configure commands, separate build and output directories, and `--faults` on both Node commands. The programs inject partial construction and signal failures. WebGPU also fails after its queue has taken the uploads. A new device must complete the original workload. These controls do not reset the driver.

The native harness copies each executable and shader pair into a fresh directory. The executable brings the program that packs the picture with it. It records file digests, hardware identity and four tight, top-to-bottom RGBA8 images. The first draw uses a 127 × 73 target and indices 1, 2 and 3. A clear-only frame, a 64 × 64 draw and an exact repeat follow. Both the packed picture and the destination start with sentinel values. The checks cover alpha, orientation, interpolation, tight rows, index offsets and identical output across APIs. A subpixel tolerance applies only to the analytic color check. The cross-API byte comparison has no tolerance.

Chromium must identify the same hardware before loading the module. A missing or masked adapter, device loss, validation error, timeout, unrecognized program pair or missing frame fails the check. The browser host checks error scopes as well as asynchronous mapping and queue completion. Inspect `stdout.log`, `stderr.log`, `report.json` and the raw captures where available. Keep the failed directory and use a new name for each retry. Run `node --test tools/hardware.test.mjs` to exercise the verifier without a GPU.

## Run one mode at a time

The same program has eighteen modes. Nine exercise a device: compute, indirect draws and dispatches, timestamps, expired and foreign handles, unsupported requests, presentation, device loss and a held queue. Nine lower a [render graph](../../../raysynapse/device/graph/plan.hpp) and print the plan beside what the native API was asked to do. [modes.mjs](modes.mjs) lists them and says what each one has to show.

```sh
node tools/staging/hardware/check-native.mjs --modes all --out out/tri-modes out/tri-dx out/tri-vk
node tools/staging/hardware/check-web.mjs --modes all --build out/tri-web --native out/tri-modes --out out/tri-web-modes
```

Name some modes with commas between them instead of `all` for a short run. A witness stands between the program and the API and notes each native call. It is part of this program alone: [Direct3D 12](witness-d3d12.cpp) and [Vulkan](witness-vulkan.cpp) replace the entry points and [WebGPU](witness-web.js) wraps the browser's objects. Each mode runs a second time with one deliberate mistake, which it has to refuse for the expected reason. Vulkan has no call that loses a device, so its fence reports `VK_ERROR_DEVICE_LOST` while the work is pending. In a browser a held queue delays the notice of completion, not the work itself.

## Create every staged program

This check reads a folder of staged shaders and the Ninja file that made them. It creates each program on the graphics card with the layout that its own bytes declare, and prints the name, digest, stage and number of bindings. Then it repeats a small group with one file missing, cut, changed or without a binding. The program has to refuse each by name and take the restored files again. The first run compiles everything and takes about 100 seconds on an RTX 4090. Later ones find the results in the cache of the driver and take a few seconds.

```sh
node tools/staging/hardware/check-programs.mjs --api d3d12 --program out/tri-dx/indexed.exe --staged out/dx/device/shaders --recipe out/dx/build.ninja --out out/programs-dx
node tools/staging/hardware/check-programs.mjs --api vulkan --program out/tri-vk/indexed.exe --staged out/vk/device/shaders --recipe out/vk/build.ninja --out out/programs-vk
node tools/staging/hardware/check-programs.mjs --api webgpu --program out/tri-web --staged out/web/device/shaders --recipe out/web/build.ninja --out out/programs-web
```

A Vulkan driver does not compare a program with its layout, so the missing binding is left to the validation layer there. The [program tests](../../../raysynapse/device/tests/programs/check.mjs) draw with replaced, missing and exchanged programs through the renderer, and the [fault tests](../../../raysynapse/device/tests/faults/faults.cpp) refuse, delay or lose one native call at a time.
