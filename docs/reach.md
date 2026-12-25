# Choose quality and use touch controls

A new game picks Low, Medium or High for the device it runs on, and the player can override it at any time. In the browser a touchscreen gets a stick for movement and a Space button, and both work at once.

## Turn it on

Start a [new game](../examples/starter/README.md) with `./dev` on Windows or `./dev --web` in the browser.

### Windows

Press **F5** for Auto, **F6** for Low, **F7** for Medium or **F8** for High. The window title shows the active tier and internal size. `--quality low` on the command line sets the initial choice.

Auto reads [local memory headroom](../engine/device/README.md#choose-the-size-and-filter) once on the selected adapter after setup. Below 1 GiB it picks Low, below 4 GiB it picks Medium, otherwise High. An unavailable reading selects Medium.

### Browser

Choose **Auto**, **High**, **Medium** or **Low** in the top right. The page shows the actual canvas size. A manual choice is saved for this game when storage is available. Auto clears it and any previous measurement.

On a touchscreen the left stick, or a drag on the left, moves. [The input guide](input.md#put-a-stick-and-buttons-on-a-touchscreen) adds buttons of your own. On the right a short tap presses Space to leave a copy, and a drag turns the camera. Backtick on a keyboard enters or leaves free flight.

### Presets

| Preset | Browser pixel ratio cap | Approximate pixel budget | Sun shadows | Rebuilt detail | Reflections | Bloom |
|---|---|---|---|---|---|---|
| High | 2 | 2560 × 1440 | 4 cascades of 1024, out to 80 m | Larger history where it fits | On glossy surfaces | On |
| Medium | 1.5 | 1920 × 1080 | 3 cascades of 1024, out to 40 m | Smaller history | Off | On |
| Low | 1 | 1280 × 720 | One map of 512 | Off | Off | Off |

The pixel budget keeps the viewport shape. The starter selects shadows, [rebuilt detail](lighting-motion.md), [reflections](reflections.md) and bloom in [raster.hpp](../examples/starter/template/raster.hpp). Change the presets there and in `host/web/support.js` and `host/resolution.hpp` in your project. A tier change calls `Game::choose`, which you can override. If you enable the starter's separate Enter switch, its prepared profiles control shadow size.

### How the start is chosen

The [browser policy](../examples/starter/template/host/web/support.js) starts at Low on software graphics, a weak or mobile device or touch as the main pointer. Otherwise the adapter's texture and buffer limits choose Low, Medium or High.

Auto aims at 60 frames a second. It skips 45 frames, then looks at 90 at a time. A group misses when more than 5% of its frames take longer than 25 ms, which is one and a half refreshes of a 60 Hz display. Auto goes one step lower at once if the middle frame is that slow, and otherwise after two groups in a row miss. It then measures again.

Auto keeps watching while you play. Once a preset has held, three groups in a row must miss before it steps down. One busy moment changes nothing, but a crowd that stays or a device that slows as it warms up does. It never goes up by itself and remembers reductions per game. Choose a tier by hand to keep it fixed.

### Read and force the choice

- **Read it.** `window.game.quality` is the current tier name. `window.game.resolution` reports the mode, tier, canvas width and height, suggested tier and reason.
- **Force it.** `?quality=low`, `medium` or `high` overrides storage. `?quality=auto` starts with a fresh suggestion. Browser and Windows accept `balanced` and `full` as aliases for Medium and High.
- **Script it.** `?smoke=120` uses fixed High and hides the controls. At 1280 × 720 with pixel ratio 1 the canvas stays 1280 × 720. Add `&quality=low` for a scripted Low run. A Windows smoke run keeps its requested size unless you supply `--quality`.

### Check it without a device

```sh
node --test examples/starter/starter.test.mjs examples/starter/reach.test.mjs
```

### Check it on a device

Set `PLAYWRIGHT_PATH` to an installed Playwright module and run these from the renderer checkout, with fresh output directories.

```sh
node examples/starter/review/controls.mjs ../my-game/dist/web out/touch-check chromium
node examples/starter/review/reach.mjs ../my-game/dist/web out/browser-check chromium chrome msedge
```

The first checks touch and the unavailable-device cases, the second the preset sizes. [Devices and browsers](devices.md) says how to check a MacBook Air or another computer.

On a phone or tablet, serve the web folder over HTTPS. In portrait and landscape, walk in all eight directions, copy while moving, lift both fingers and switch apps. Reject a stuck direction, a double copy, unreadable text or a control under a screen cutout. Check Low and High. Record the device, browser, power mode and `JSON.stringify(game)`.

## Cost

- **Pixels.** A lower pixel cap reduces view storage and fragment work.
- **Shadows.** Medium and High each keep 16 MiB of [cascade pages](sun-shadows.md), beside the 5 MiB sun map that Low draws.
- **A tier change.** The [programs of every tier](game-api.md#prepared-tier-costs) are ready at startup. A change replaces the history, reflection images and shadow pages between two frames, so a tier never pays for a higher one. The pixel budget can still trigger a resize.
- **First frames.** The browser waits for startup compilation before drawing.

## Limits

- **Keyboard for the rest.** The starter's material and profile switches still require a keyboard.
- **No memory on Windows.** Windows does not store a change across launches.
- **A slow display looks like a slow device.** It can also trigger a reduction.
- **One choice per game.** Older site-wide choices are ignored so that one game cannot change another.
- **Emulated touch is not a phone.** Desktop touch simulation alone cannot establish mobile support.

## When it fails

- **The page shows recovery steps in place of the game.** WebGPU, an adapter or a device is missing, and the page stops before it downloads the game. Use a supported browser and adapter.
- **Auto lowered the quality.** More than 5% of the frames took longer than 25 ms. The page says which preset it chose and why. Choose a tier by hand, or open the page with `?quality=high`, to keep it fixed.
- **Windows Auto picked a lower tier than you expected.** Auto reads free local memory, not the card's total, and an unavailable reading selects Medium. Press **F8** or start with `--quality high`.
- **Turn Auto off.** Choose a tier in the box, press F6 to F8, or pass `?quality=` or `--quality`.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#quality-tiers-and-touch)
