# Run a shader or a GPU simulation

These six fixed-camera examples use the same [player](main.cpp). Start with `prism` to change the camera image or `probe` to keep data between frames. Each [CMake target](CMakeLists.txt) stages its own Slang program. See [Custom pixels and fields](../../docs/fields.md) to add one to a game.

## Run a capture

Use the [build tools](../../docs/build.md) and run from the repository root. In a Windows developer shell with Slang on PATH, build two examples and write a pair of PNGs.

```powershell
cmake -S examples/fields -B out/fields -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/fields --target prism probe
out/fields/prism/fields.exe out/fields/beam.png 120 4 run
out/fields/prism/fields.exe out/fields/plain.png 120 4 off
out/fields/probe/fields.exe out/fields/counter.png 8 1 run
```

In the first image a white beam splits into a spectrum behind a marker. Its magenta edge marks partially covered pixels at four samples. The second image keeps the marker and removes the shader. The counter changes the background and leaves a calibration patch in the top left.

For a browser, activate Emscripten and build the six players.

```sh
emcmake cmake -S examples/fields -B out/fields-web -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/fields-web
python -m http.server 8080 --bind 127.0.0.1 --directory out/fields-web
```

Open [the beam](http://127.0.0.1:8080/prism/index.html?frames=120&samples=4&mode=run) or [a moving paddle](http://127.0.0.1:8080/exchange/index.html?frames=48&samples=1&mode=run). The page checks WebGPU before loading Wasm and waits for compilation before tick zero.

## Choose a program

| Target | What to look for | Change it here |
|---|---|---|
| `prism` | Three swatches show an array mip, a wrap seam and per-frame parameters. Switch to one sample to remove the silhouette highlight. | [Textures and parameters](prism.hpp), [pixel shader](prism.slang) |
| `probe` | Two functions count steps and shade the background. Use `snapshots` to check polling and queue limits. | [Counter](probe.slang), [snapshot checks](probe-readback.hpp) |
| `tidal` | A moving hull leaves a wake. Compare `uncoupled` to remove its pressure or `fixed` to hold the shoal high. | [Bed and hull](basin.hpp), [shallow water](tidal.slang) |
| `plume` | Hot smoke rises in a volume. The shader transports density, adjusts pressure and integrates light along each view ray. | [Volume shader](plume.slang), [solver notes](plume.md) |
| `exchange` | Particles push a paddle. A CPU check verifies the returned impulse before moving it. Compare `fixed` to keep the paddle centred. | [Passes and reference](exchange.hpp), [particle kernels](exchange.slang) |
| `histogram` | Votes from many threads form a histogram. The player checks each count and the appended sample list. | [Verification](histogram.hpp), [count and append](histogram.slang) |

Use the target name in the path. Set 1–3600 ticks at 60 Hz and 1 or 4 samples per pixel. `run` advances the program. `off` bypasses it. `pause`, `resize` and `resume` should repeat the last frame exactly. `reset` repeats tick zero. `clear` displays zero simulation state or turns off the prism. In the prism, `recenter` uses jittered temporal rendering. The colour swatches must remain visible.

## Use the installed SDK

With a [device SDK](../../docs/distribution.md) built from a revision that includes programmable fields, you can copy just `examples/fields` to a new directory. Keep `slangc` available for the application shaders. From that directory point CMake at the installation prefix and make GLM available to `find_package`.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_USE_PACKAGE=ON "-DCMAKE_PREFIX_PATH=$env:RAYSYNAPSE_PREFIX"
cmake --build build --target prism tidal histogram
build/prism/fields.exe build/beam.png 120 4 run
```

These three programs cover a pixel function, a field step and a pass graph. For a browser build, use a WebGPU SDK and prefix the configure command with `emcmake`. Use a separate build directory per toolchain. If CMake reports a missing helper, check the installed revision or use the source build above.

## Cost and limits

The player renders at 640 × 360. On Windows source builds append `--timing` for serialized timings after warmup. To capture every tick, use a fresh directory in place of the PNG, select `run` and append `--sequence`. The two programs with several kernels wait for the CPU check each tick. A game can do other work while a snapshot is pending.

The [procedural inputs](assets.json) use the [project licence](../../LICENSE). The basin has one height per cell and cannot overturn. The hull follows a prescribed path. The smoke uses a low-resolution pressure solve. The beam illustrates texture sampling. These models are examples of application code.

## If a capture fails

Use a new filename or output directory. Rebuild the same target after editing its shader and keep its executable beside its own shader directory. Use `--debug` on Windows with Graphics Tools installed. In a browser check hardware acceleration and serve over localhost or HTTPS. Reload after device loss.

## Check both players

Use the [hardware comparison](check.mjs) on a Windows machine with an RTX 4090, the D3D12 debug layer and hardware Chromium WebGPU. Build all six targets in each directory first. Install the repository dependencies. Set `VIEWER_PLAYWRIGHT` to an installed Playwright module with its Chromium browser available. Use fresh output directories.

```powershell
cmake --build out/fields
cmake --build out/fields-web
node examples/fields/check.mjs out/fields out/fields-web out/field-images
```

To check native Vulkan, configure a third directory with `-DENGINE_VULKAN=ON` and pass it in place of `out/fields`. `results.json` names the API that drew.

Check the adapter, image differences and readbacks in `results.json`. Both players must report the target card. The test compares motion, pause, resize, reset, bypass, mixed edges, scatter totals and snapshot lifetimes at both sample counts. If a browser cannot expose the adapter, inspect its hardware acceleration setting.

To exercise failed maps and dropped submissions without a GPU, run the [copy test](web-copy/mock.mjs) in an Emscripten shell. It uses the real field and browser adapter with a simulated device.

```sh
emcmake cmake -S examples/fields/web-copy -B out/field-copy -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/field-copy
ctest --test-dir out/field-copy --no-tests=error --output-on-failure
```
