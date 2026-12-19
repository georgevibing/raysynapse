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

`kit-check <new folder> --exposure [--debug]` and `node examples/kit-check/check.mjs --exposure <folder>` check [automatic exposure](../../docs/exposure.md) and [HDR output](../../docs/hdr-display.md) against CPU references. The temporal steps capture every frame: jittered history while the exposure adapts must end within 1 code RMS of a fresh run at the final gain, and so must every frame after a switch from automatic to manual and after turning on HDR in manual. It also checks bloom while adapting, a render target's own exposure and a target swap, 4× samples, the atmosphere and that ray tracing is refused by name. In the browser use `--exposure --web <player folder> <new folder>`. `node examples/kit-check/check.mjs --agree <folder> <folder>` requires the two backends' readings to agree within 0.05 EV.

The check passes when all of these hold with the sun map, with shadow pages and with [sun cascades](../../docs/sun-shadows.md).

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

## Sun cascades over a long ground

The same run draws a 480 m ground with four 2 × 10 × 2 m posts 2, 10, 40 and 120 m away and a 160 m beam, under a sun 35° up, with four cascades of 1024 out to 160 m. [reach.mjs](reach.mjs) re-fits the cascades from the camera to know which one shades each point, then checks at 4K:

- every post's shadow is at least 30% darker than the lit ground beside it, through the window, a render target, four samples and an orthographic camera,
- the shadow edge of the 2 m post is at most 4 cm from 10% to 90%,
- a dissolved post or beam leaves the same image as a hidden one, in every cascade,
- turning 90° in 120 steps from 30 m up, walking 20 m in 120 steps from 8 m up, and turning 90° and walking 20 m at a player's 1.7 m eye height, no shadow edge moves more than a texel of its cascade between frames and no point away from an edge changes from lit to shadowed. Each sequence has 64 edge points on the shadows it faces, and at least 48 must be read in two frames running. A point is read by averaging the pixels within 5 m along its edge into half-texel bins across it, so it needs at least 4 pixels in each bin and pixels in 8 texel-wide stretches along the edge. The output counts the points read and gives the reason for each one dropped,
- along the beam's shadow and the lit ground beside it, facing across the sun and twice facing away from it, no step in a blend band between cascades exceeds 2 colour codes,
- a cut to another place matches a new pipeline that never saw the first view.

The thresholds are fixed. A failure names the frame, the point and its cascade.

