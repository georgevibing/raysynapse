# Draw with an installed RaySynapse package

Copy this directory into an empty project. You need CMake 3.28 or newer, a C++23 toolchain and a RaySynapse installation with the **device** component and GLM for that target. The two platforms need separate installations. The example uses only the package and its stock shaders. There are no models to import.

The [CMake project](CMakeLists.txt) requests `RaySynapse::device` and calls `engine_stage_forward(first-draw)`. [The C++ host](main.cpp) keeps the triangle alive while the renderer and device use it. It submits a single frame using the default lighting. Look for an amber tip above a pink and cyan base on a dark background.

## Windows D3D12

Run in the copied directory from a developer PowerShell. Set `$sdk` to the installed prefix. If GLM is in its own prefix, append it to the path list with a semicolon.

```powershell
$sdk = 'C:/sdk/windows'
cmake -S . -B out/native -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$sdk"
cmake --build out/native --config Release
ctest --test-dir out/native -C Release -V
```

The test prints the adapter name and saves a 960 × 540 image at `out/native/frame.png` without opening a window. To choose another file, run `out/native/player/first-draw.exe out/triangle.png`. Keep the staged `shaders` directory beside the executable.

## Browser WebGPU

Activate Emscripten, use its matching install prefix and serve the resulting player over HTTP on localhost. This example uses Python 3 for the local server.

```sh
emcmake cmake -S . -B out/web -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_FIND_ROOT_PATH=/path/to/wasm-sdk
cmake --build out/web
python -m http.server 8080 --bind 127.0.0.1 --directory out/web/player
```

Open [the local page](http://127.0.0.1:8080/) in a WebGPU browser. The canvas should show the same triangle and the page reports the adapter information the browser exposes. In the console `await window.ready` returns the result. The host checks WebGPU and requests a hardware device before downloading the application module, Wasm or shader data. To check the unavailable paths with Node 24, run `node --test preflight.test.mjs`.

If configuration reports a missing device, check the selected prefix and ensure the package was built for this platform with `ENGINE_BUILD_DEVICE=ON`. Reconfigure in a fresh build directory after changing the package. Keep the entire `player` directory together when publishing the web build.
