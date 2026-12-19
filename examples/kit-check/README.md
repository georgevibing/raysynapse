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

`kit-check <new folder> --exposure [--debug]` and `node examples/kit-check/check.mjs --exposure <folder>` check [automatic exposure](../../docs/exposure.md) and [HDR output](../../docs/hdr-display.md) against CPU references. The temporal steps capture every frame: jittered history while the exposure adapts must end within 1 code RMS of a fresh run at the final gain, and so must every frame after a switch from automatic to manual and after turning on HDR in manual. It also checks bloom while adapting (within 1.5 codes RMS and 4 codes per pixel of a fixed exposure at the same gain), a render target's own exposure and a target swap, 4× samples, the atmosphere and that ray tracing is refused by name. In the browser use `--exposure --web <player folder> <new folder>`. `node examples/kit-check/check.mjs --agree <folder> <folder>` requires the two backends' readings to agree within 0.05 EV.

The check passes when all of these hold with the sun map and with shadow pages.

- A fully dissolved object matches a hidden one, shadow included.
- A shader that is loaded but not selected matches the stock surface.
- Toon and dissolve change the image.
- The same text gives identical pixels through `Pipeline::setHud`, `Pipeline::present` and `Device::present`, also after new characters arrive and after the sheet overflows.
