# Layer inspection control

This noninteractive player checks raster coverage after alpha discard and before depth rejection. It does not measure shader invocations or frame cost. The C++ host builds the same synthetic scene on both APIs and switches a single photometric pipeline between ordinary shading and `Finish::layers` at each sample count. At 4× the cutout uses per-sample alpha tests. Jitter, temporal feedback, shadows and indirect light are off.

From the repository root use a Windows x64 developer shell with Ninja and Slang. The checker uses the repository's `pngjs` dependency. Choose a new capture directory.

```powershell
cmake -S examples/layer-check -B out/layer-native -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/layer-native
out/layer-native/player/layer-check.exe out/layer-native/captures
node examples/layer-check/check.mjs out/layer-native/captures
```

With Emscripten active, serve the web player on localhost.

```powershell
emcmake cmake -S examples/layer-check -B out/layer-web -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/layer-web
python -m http.server 8123 --bind 127.0.0.1 --directory out/layer-web/player
```

Open `http://127.0.0.1:8123/?samples=1` and repeat with `?samples=4` in hardware Chromium. Use device scale 1. Await `window.ready` for the adapter and the first diagnostic image. For each sample count, await `window.draw(0)`, `window.draw(1)` and `window.draw(2)` in sequence. Capture the `#probe` canvas after each call as `1-before.png`, `1-layers.png`, `1-after.png`, then the corresponding `4-` files. Run `node examples/layer-check/check.mjs out/layer-web/captures` on those six images. Report the adapter for each run.

The two rows reverse opaque stack submission order. At y = 48 and 144, read x = 32 + 64i for i = 0…11. Expect **0, 1, 2, 3, 4, 8, 16, 32, 64, 1, 2, 3**. The final three probes cover a hole and a solid texel in the same masked sheet above a backing, then two half-opacity sheets above a solid. The thin strip at x = 8.5 gives half coverage at x = 8 under standard 4× MSAA. The checker requires exact RGB codes and identical shading before and after the diagnostic.
