# Draw with an installed RaySynapse package

Copy this directory into an empty project, from the [tag of the version that you installed](https://github.com/georgevibing/raysynapse/tree/v0.1.0-alpha.14/examples/installed). You need CMake 3.28 or newer, a C++23 toolchain and a RaySynapse installation with the **device** component and GLM for that target. Each platform and backend needs a separate installation. The example uses only the package and its stock shaders. The native D3D12 and Vulkan builds need no Node.js, Python or local shader compiler. The [WebGPU build](#browser-webgpu) needs Emscripten.

The [CMake project](CMakeLists.txt) requests `RaySynapse::device` and calls `raysynapse_stage_forward(first-draw)`. [The C++ host](main.cpp) keeps the triangle alive while the renderer and device use it. It submits a single frame using the default lighting. Look for an amber tip above a pink and cyan base on a dark background.

## Windows D3D12

Run in the copied directory from a developer PowerShell for the MSVC toolset and architecture used to build the SDK. This example uses Ninja so CMake picks up that shell’s compiler. If you use a Visual Studio generator, select the matching toolset explicitly. Check the compiler printed during configuration and use a fresh build directory if it is wrong.

Set `$sdk` to the installed prefix. If GLM is in its own prefix, append it to the path list with a semicolon.

```powershell
$sdk = 'C:/sdk/windows'
cmake -S . -B out/native -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$sdk"
cmake --build out/native --config Release
ctest --test-dir out/native -C Release -V
```

The test prints the adapter name and saves a 960 × 540 image at `out/native/frame.png` without opening a window. To choose another file, run `out/native/player/first-draw.exe out/triangle.png`. Keep the staged `shaders` directory beside the executable.

<a id="experimental-vulkan-on-linux-or-windows"></a>
## Vulkan on Linux or Windows

Choose a native SDK built with `RAYSYNAPSE_VULKAN=ON` (legacy alias `RAYSYNAPSE_EXPERIMENTAL_VULKAN=ON`) and install the Vulkan development headers and loader. From the copied directory, point CMake at the SDK prefix and GLM. Add `-Dglm_DIR=/path/to/share/glm` if GLM is in its own prefix.

```sh
cmake -S . -B out/vulkan -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/sdk
cmake --build out/vulkan
ctest --test-dir out/vulkan --output-on-failure
```

Look for `frame.png` under `out/vulkan`. The draw runs offscreen on a Vulkan 1.1 GPU. No window toolkit or local shader compiler is needed. Adding `-DRAYSYNAPSE_VULKAN=ON` (or legacy `-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON`) is optional and ensures the selected prefix is a Vulkan SDK. Use a new build directory to change backends. If no adapter is suitable, check the installed GPU driver and loader. The example requires hardware.

## Browser WebGPU

Activate Emscripten and use the matching WebGPU SDK prefix. If GLM is installed separately, add `-Dglm_DIR=/path/to/wasm-glm/share/glm` to the first command. Point it at the directory containing the GLM package configuration built with Emscripten. This example uses Python 3 to serve the player over HTTP on localhost.

```sh
emcmake cmake -S . -B out/web -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_FIND_ROOT_PATH=/path/to/wasm-sdk
cmake --build out/web
python -m http.server 8080 --bind 127.0.0.1 --directory out/web/player
```

Open [the local page](http://127.0.0.1:8080/) in a WebGPU browser. The canvas should show the same triangle and the page reports the adapter information the browser exposes. In the console `await window.ready` returns the result. The host checks WebGPU and requests a hardware device before downloading the application module, Wasm or shader data. To check the unavailable paths with Node 24, run `node --test preflight.test.mjs`.

If configuration reports a missing device, check the selected prefix and ensure the package was built for this platform with `RAYSYNAPSE_BUILD_DEVICE=ON`. Reconfigure in a fresh build directory after changing the package. Keep the entire `player` directory together when publishing the web build.
