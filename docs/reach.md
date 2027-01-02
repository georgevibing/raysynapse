# Choose quality and use touch controls

A new game picks Low, Medium or High for the device it runs on, and the player can override it at any time. In the browser a touchscreen gets a stick for movement and a Space button, and both work at once.

## Turn it on

Start a [new game](../examples/starter/README.md) with `./dev` on Windows or `./dev --web` in the browser.

### Windows

Press **F5** for Auto, **F6** for Low, **F7** for Medium or **F8** for High. The window title shows the tier and the size of the picture and the scene. `--quality low` sets the initial choice.

Auto reads [local memory headroom](../raysynapse/device/README.md#choose-the-size-and-filter) once after setup. Below 1 GiB it starts at Low, below 4 GiB or without a reading at Medium, otherwise at High. Where High finds no memory at the start, Auto goes on at Medium.

### Browser

Choose **Auto**, **High**, **Medium** or **Low** in the top right. The page shows the size of the picture and, below 100%, the size of the scene in it. A manual choice is [saved for this game](#what-the-browser-stores), and Auto clears it.

On a touchscreen the left stick, or a drag on the left, moves. [The input guide](input.md#put-a-stick-and-buttons-on-a-touchscreen) adds buttons of your own. On the right a short tap presses Space to leave a copy, and a drag turns the camera.

### Presets

Every preset draws all pixels of the window, in a browser [up to those of a 5K display](#limits).

| Preset | Scene, each side | Sun shadows | Rebuilt detail | Reflections | Bloom |
|---|---|---|---|---|---|
| High | 100% | 4 cascades of 1024, out to 80 m | Larger history where it fits | On glossy surfaces | On |
| Medium | 67% | 3 cascades of 1024, out to 40 m | Smaller history | Off | On |
| Low | 50% | One map of 512 | Smaller history | Off | Off |

A smaller scene takes less time. [Rebuilt detail](lighting-motion.md) fills the picture from earlier frames, and text keeps every pixel. `steps` in [host/resolution.hpp](../examples/starter/template/host/resolution.hpp) holds these sizes, and [raster.hpp](../examples/starter/template/raster.hpp) the shadows, history, [reflections](reflections.md) and bloom. A change of preset calls `Game::choose`, which you can override. Create your own renderer with `host::sceneScale` as its `Quality::temporalScale`, and the host changes the size of the scene. Without it the host makes the whole picture smaller, with its text.

### How the start is chosen

The [browser policy](../examples/starter/template/host/web/support.js) starts at Low on software graphics, with two processor cores or fewer, and with 4 GB of memory or less. Otherwise the adapter's texture and buffer limits choose. They do not say how fast a device is, so more rules follow.

- **Shared memory.** Graphics that use the memory of the processor, as in most laptops, start at Medium.
- **Touch.** A phone or a tablet gets Medium at most.
- **A start that failed.** If the page ended by itself before five seconds of play, or the graphics device failed in that time, Auto stays one preset lower for 30 days, or until the player chooses a quality. If the player had saved the preset that failed, that choice is dropped and the page says so.

Then the page measures the graphics card behind the loading cover and goes to the first step of the list below that fits, up to High on a laptop. Where the browser reports the end of a frame too late for that, the first choice stays.

### What Auto does during play

Auto changes the size of the scene, down and up. It lowers the preset when the smallest scene of that preset is still too slow. A higher preset waits for the next start.

| Step | Preset | Scene | Picture | Aims at |
|---|---|---|---|---|
| 1 | High | 100% | 100% | The rate of the display, up to 120 a second |
| 2 | High | 67% | 100% | The same, up to 60 |
| 3 | Medium | 67% | 100% | The same, up to 60 |
| 4 | Medium | 50% | 100% | The same, up to 60 |
| 5 | Low | 50% | 100% | The same, up to 60 |
| 6 | Low | 50% | 67% of each side, enlarged | The same, up to 60 |

- **Down.** A group of 20 frames misses when more than a fifth of them come a third of a refresh late. One miss is enough if the middle frame is late, otherwise two in a row, and three once a step has held. Auto goes straight to the first step that fits.
- **Up.** After six seconds on time it tries the larger scene of the same preset. Where the browser reports that the graphics card has no room for it, it waits 30 seconds. A step that fails is not tried again until the window changes size.
- **Back.** If a smaller scene does not shorten the frames, the display, the browser or the processor sets the pace, and the better picture returns. Auto tries again when frames get clearly longer, or late after a calm time, and after 1, 4 and 16 minutes if the graphics card may be the limit.
- **[Upscaling](upscaling.md).** It sets the scene size, so Auto changes only the preset, after three times as many misses. No scene size is shown.

The first second, compiling, a hidden page and a minimized window do not count.

### What the browser stores

The page keeps two short texts for each game in the browser's local storage and sends neither anywhere.

- **The player's choice**, under `quality:` and the path of the page, until the player chooses Auto or a start at that preset fails.
- **A note about the start**, under `quality.start:` and the path. It has the preset and the day, from just before the game starts, or from a choice in the menu, until five seconds of play. A hidden page takes it away. After a start that failed it stays until the player chooses a quality, or until the first visit after 30 days.

### Read and force the choice

- **Read it.** `window.game.quality` is the current tier name. `window.game.resolution` reports the mode, tier, step, picture width and height, scene in percent (`null` with upscaling), suggested tier and reason.
- **Force it.** `?quality=low`, `medium`, `high` or `auto` overrides the saved choice. Browser and Windows accept `balanced` and `full` as aliases for Medium and High.
- **Script it.** `?smoke=120` uses fixed High and hides the controls. Add `&quality=low` for a scripted Low run. A Windows smoke run draws High at its requested size.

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

[Check a phone or another computer](devices.md#check-another-device) too.

## Cost

- **Pixels.** A scene at 67% shades less than half of the pixels, at 50% a quarter.
- **High on a large display.** At 3840 × 2160 the larger history takes about 660 MB where it fits, and otherwise the smaller one 133 MB. To keep that memory, write `History::output` in the High row.
- **Shadows.** Medium and High each keep 16 MiB of [cascade pages](sun-shadows.md), beside the 5 MiB sun map that Low draws.
- **A tier change.** The [programs of every tier](game-api.md#prepared-tier-costs) are ready at startup. A change replaces the history, reflection images and shadow pages between two frames.
- **First frames.** The browser waits for startup compilation before drawing. With Auto the measurement adds 0.4 to about one second.

## Limits

- **Keyboard for the rest.** The starter's material and profile switches still require a keyboard.
- **Large displays.** The images of a view take 54 bytes a pixel, whatever the size of the scene. A browser does not report free graphics memory, so they stay within 768 MiB there. A 5K display gets every pixel. On a 6K display the picture has 85% of each side and is enlarged, at every preset.
- **No memory on Windows.** Windows does not store a change across launches.
- **Windows does not measure before play.** A slow laptop can start at High and settles after about three seconds.
- **The Windows rate comes from the display settings.** A variable rate counts as its highest.

## When it fails

- **The page shows recovery steps in place of the game.** WebGPU, an adapter or a device is missing, and the page stops before it downloads the game. Use a supported browser and adapter.
- **The page says "Graphics error".** The graphics device refused something, often because memory is short. Reload the page. If it happens again, choose a lower quality.
- **Auto lowered the quality.** Frames came late. The page says which preset it chose and why. Choose a tier by hand to keep it fixed.
- **Auto stays at Low or Medium on a fast device.** An earlier start at a higher quality failed in the last 30 days. Choose a preset and then Auto again. The next visit starts afresh.
- **Text gets softer at Medium and Low in a game of your own.** Its renderer has no `Quality::temporalScale`. Create it with `host::sceneScale`.
- **Windows Auto picked a lower tier than you expected.** Auto reads free local memory, not the card's total. Press **F8** or start with `--quality high`.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#quality-tiers-and-touch)
