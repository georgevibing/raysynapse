# Check shaders and text on a GPU

A test host for [surface shaders](../../docs/shaders.md) and [HUD text](../../docs/text.md). It draws simple shapes, reads the frames back and compares them. It is not a game.

```sh
cmake -S examples/kit-check -B out/kit-check -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/kit-check
out/kit-check/player/kit-check.exe out/kit-check/shots --debug
node examples/kit-check/check.mjs out/kit-check/shots
```

Run these in a Visual Studio x64 developer shell with `slangc` on PATH. The output folder must be new. `--debug` turns on the Direct3D debug layer.

For WebGPU configure with `emcmake`, set `PLAYWRIGHT_PATH` to a Playwright package and run `node examples/kit-check/check.mjs --web out/kit-check-web/player out/kit-check-web/shots`.

The check passes when all of these hold with the sun map and with shadow pages.

- A fully dissolved object matches a hidden one, shadow included.
- A shader that is loaded but not selected matches the stock surface.
- Toon and dissolve change the image.
- The same text gives identical pixels through `Pipeline::setHud`, `Pipeline::present` and `Device::present`, also after new characters arrive and after the sheet overflows.

## Moving surfaces

[wave.slang](wave.slang) moves a strip with a travelling sine through `materialVertex`. [vertex.hpp](vertex.hpp) draws it in four modes: the sun map, shadow pages, 4 samples, and a GPU-skinned bar. [vertex.mjs](vertex.mjs) compares every frame with the analytic shape that kit-check writes to `vertex.jsonl`. These must hold on both backends.

- The silhouette lies within 1 pixel of the curve, also in a display target and the layer view. The unmoved strip fails the same test.
- The shadow edges on the ground lie within 2 shadow texels of the moved strip's shadow. The unmoved strip's shadow fails.
- A plate whose rest bounds lie outside the view is drawn, and a plate above the sun box casts its shadow, when `Material::displacement` covers the move. Without it both are culled. Shadow pages still draw the second plate into a coarse page, so only the sun map tests that half.
- After 60 temporal frames at a constant speed, the image differs from a single-sample frame at the same time by at most 2 codes away from edges. The velocity view is nonzero on the strip and zero on the ground.
- The vertex function moves the skinned bar after its pose.
- The debug box of an under-declared reach shows the crests leaving it.

The frames from before the moving shader existed must stay byte-identical. Compare them with a build of the previous commit.
