# Choose quality and use touch controls

Start a [new game](../examples/starter/README.md) with `./dev` on Windows or `./dev --web` in the browser. The starter picks a quality level. You can override it at any time.

## Windows

Press **F5** for Auto, **F6** for Low, **F7** for Medium or **F8** for High. The window title shows the active tier and internal size. The window stays the same size. A command-line override such as `--quality low` sets the initial choice. Windows does not store a change across launches.

Auto reads [local memory headroom](../engine/device/README.md#choose-the-size-and-filter) once on the selected adapter after setup. Below 1 GiB it picks Low, below 4 GiB it picks Medium, otherwise High. An unavailable reading selects Medium. The pixel budgets below apply to client pixels, with an 8192 limit on either dimension. A Windows smoke run keeps its requested size unless you supply `--quality`.

## Browser

Choose **Auto**, **High**, **Medium** or **Low** in the top right. The page shows the actual canvas size. A manual selection is saved for this game when storage is available. Auto clears the saved manual choice and any previous measurement. Older site-wide choices are ignored so that one game cannot change another.

On a touchscreen hold the left stick for movement and tap Space with your right thumb to leave a copy. Both inputs work at once. Dragging elsewhere on the left also moves. On the right, a short tap presses Space and a drag controls the camera in free flight. Press backtick on a keyboard to enter or leave free flight. The starter's material and profile switches still require a keyboard.

## Presets

| Preset | Browser pixel ratio cap | Approximate pixel budget | Shadow map | Bloom |
|---|---|---|---|---|
| High | 2 | 2560 × 1440 | 2048 | On |
| Medium | 1.5 | 1920 × 1080 | 1024 | On |
| Low | 1 | 1280 × 720 | 512 | Off |

The pixel budget preserves the viewport shape up to the device's dimension limits. The starter uses [raster.hpp](../examples/starter/template/raster.hpp) to select shadows and bloom. Changing tiers calls `Game::choose`. The starter selects [prepared resources](game-api.md#prepared-tier-costs) between frames. The browser waits for startup compilation before drawing. The pixel budget can still trigger a resize. Games can override that policy. [District](../examples/district/README.md) keeps both target sizes resident. If you enable the starter's separate Enter switch, its prepared profiles control shadow size.

## How the start is chosen

The [browser policy](../examples/starter/template/host/web/support.js) starts at Low for software graphics, two or fewer cores, 4 GB of memory or less, a mobile device or touch as the main pointer. Otherwise it reads the adapter's texture and buffer limits. Below 8192 pixels on a side starts at Low. At least 16384 pixels and 1 GiB per buffer starts at High. Everything in between starts at Medium. When texture limits are missing it tries High for reported NVIDIA or AMD graphics and Medium otherwise.

Auto skips 45 frames and measures the next 90. A median interval over 25 ms lowers the preset one step and repeats the check. It stops at Low or once the frame time fits. It remembers reductions per game. A slow display can also trigger a reduction. Manually choose a tier to keep it fixed.

## Read and force the choice

- `window.game.quality` is the current tier name. `window.game.resolution` reports the mode, tier, canvas width and height, suggested tier and reason.
- `?quality=low`, `medium` or `high` overrides storage. `?quality=auto` starts with a fresh suggestion. Browser and Windows accept `balanced` and `full` as aliases for Medium and High.
- `?smoke=120` uses fixed High and hides the controls. At 1280 × 720 with pixel ratio 1 the canvas stays 1280 × 720. Add `&quality=low` for a scripted Low run.
- A browser missing WebGPU, an adapter or a device shows recovery steps before requesting the game payload.

## Check it without a device

```sh
node --test examples/starter/starter.test.mjs examples/starter/reach.test.mjs
```

These cover device selection, slow frames, pixel budgets, manual overrides, eight stick directions, simultaneous presses and loss of focus.

## Check it on a device

Set `PLAYWRIGHT_PATH` to an installed Playwright module. From the renderer checkout run the checks against a packaged starter with fresh output directories.

```sh
node examples/starter/review/controls.mjs ../my-game/dist/web out/touch-check chromium
node examples/starter/review/reach.mjs ../my-game/dist/web out/browser-check chromium chrome msedge
```

The first checks 120 frames, three unavailable-device cases, two fingers at the C++ input boundary, cancellation, rotation and saved choices. The second compares preset sizes and checks visible movement. See [devices and browsers](devices.md) for hardware coverage and the [MacBook Air check](devices.md#check-another-device).

On a phone or tablet, serve the web folder over HTTPS. In portrait and landscape, walk in all eight directions, copy while moving, lift both fingers and switch apps. Reject a stuck direction, a double copy, unreadable text or a control under a screen cutout. Check Low and High. Record the device, browser, power mode and `JSON.stringify(game)`. Desktop touch simulation alone cannot establish mobile support.

## Cost

A lower pixel cap reduces view storage and fragment work.

## Limits

An unsupported WebGPU device stops before the payload download. Use a supported browser and adapter.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md)
