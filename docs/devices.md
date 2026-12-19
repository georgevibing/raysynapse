# Devices and browsers

The browser player needs WebGPU. There is no other way to draw in the browser. This page lists what was run, says what the page does on a device nobody has tried, and gives the steps to check one more.

## What was run

Earlier checks on one Windows 11 computer with a GeForce RTX 4090 are recorded below. See [the merged player checks](progress.md#integrate-the-two-game-workflows) for the current starter.

| Browser | Starter | District |
|---|---|---|
| Chromium 160 | Plays. Starts at high | Plays. Its [check](../examples/district/README.md#check-it) passes |
| Edge 159 | Plays. Starts at high | Not run |
| Firefox 162, the build Playwright installs, in a window | Plays. Starts at medium, because Firefox does not name the graphics card | Not run |
| The same Firefox without a window | Stops before the download with "no graphics adapter is available" | Not run |
| WebKit 27.2, the build Playwright installs | Stops before the download with "cannot show 3D graphics with WebGPU" | Not run |

Mac, phone, tablet, Linux and laptop graphics remain unverified. Touch was tried with emulated fingers in Chromium and Edge on the desktop. No real touch screen was used. The Windows player was run on the same computer only.

## What the page does on any device

**It checks before it downloads.** The page asks the browser for WebGPU, a graphics adapter and a device. If one is missing it says which, says what to do in that browser and downloads nothing large. The renderer asks for the limits every WebGPU device has, and for no optional feature, so a device that starts has what the starter needs.

**Initial quality.** The address takes priority over a setting saved by the player. Otherwise [Auto](reach.md#how-the-start-is-chosen) uses adapter limits and device information. It can reuse a lower automatic result saved for this game.

**It measures the guess.** After the first 45 frames the page looks at the next 90. If the middle one took longer than 25 ms, it goes one step lower, tells the player and measures again. It never goes up by itself, so it cannot go back and forth. The lower quality is remembered for the next visit. A quality from the address or from the player is never changed.

**The player decides.** Choose Auto, High, Medium or Low at the top right. Auto clears both the saved choice and any earlier measurement.

**Touch.** Use the stick to hold W, A, S and D. Press the Space button with a second finger. You can also drag from the left half to move, drag on the right to look around or tap on the right for Space.

In the starter the three presets mean this. Change them in `raster.hpp` and in `host/web/support.js` and `host/resolution.hpp` in your project.

| Preset | Most pixels drawn | Pixels for each point of the page | Shadow map | Sun cascades | Bloom |
|---|---|---|---|---|---|
| Low | 1280 × 720 | 1 | 512 | Off | Off |
| Medium | 1920 × 1080 | 1.5 | 1024 | 3 of 512, out to 40 m | On |
| High | 2560 × 1440 | 2 | 2048 | 4 of 1024, out to 80 m | On |

[Sun cascades](sun-shadows.md) shadow the ground out to the distance. The shadow map then lights only the bounce, but its memory stays: 4 MiB at 1024 and 16 MiB at 2048, beside 3 and 16 MiB of cascade pages.

The Windows program takes `--quality auto`, `low`, `medium` or `high`. [Windows Auto](reach.md#windows) reads memory headroom once at startup.

## Check another device

Use this for a MacBook Air or any other computer. It needs no build. Both pages are hosted with the site.

1. Open the [starter](https://georgevibing.github.io/raysynapse/starter/). On a Mac try Safari first and then Chrome.
2. Look at five things. A robot stands on a tiled floor within a few seconds. **W A S D** moves it and its shadow follows. **1**, **2** and **3** change its surface. The text at the top left is sharp and the greeting changes language. The **Quality** box at the top right names a preset. Note which one, and whether a line appeared saying it was lowered.
3. Open the [District](https://georgevibing.github.io/raysynapse/district/), a compressed download of about 0.7 MB. Press **1** for a crowd of 120 robots, **Space** for other clothes and **Enter** for the other quality. Walk along a street with **W** until new blocks appear ahead.
4. After ten seconds of play on each page, open the console and type `JSON.stringify(game)`. In Safari turn on **Settings > Advanced > Show features for web developers** and press **Option Command C**. In Chrome press **Option Command J**.
5. Send back that line for each page and browser, the model and year of the computer, and the versions of the system and the browser. If a page shows a message in place of the game, send its text.

The line holds what decides the next step.

| Field | Meaning |
|---|---|
| `state` | `playing`, or `failed` with the reason in `error` |
| `quality` | The preset in use after any lowering |
| `resolution` | Active tier, selection mode, reason and canvas size |
| `adapter` | The graphics card as the browser names it |
| `frameMs` | The middle frame time of the last 120 frames, in milliseconds |
| `frames` | Frames drawn so far |

Add the device to the table above only after these results exist.

## Repeat the check here

```sh
./dev new ../my-game && cd ../my-game && ./dev build --web
node ../raysynapse/examples/starter/review/reach.mjs out/web/player ../reach chromium msedge firefox webkit
```

[reach.mjs](../examples/starter/review/reach.mjs) opens the player in each browser Playwright has. It reports the starting quality, changes it in the box, compares the pixels drawn at each preset, removes WebGPU to read the message and moves the character with emulated touch, checking that the floor moves past. It needs Playwright. Set `PLAYWRIGHT_PATH` if it is installed elsewhere and `REACH_HEADED=1` to open windows, which Firefox needs to reach the graphics card.

## Limits

- Adapter limits describe what the browser can allocate. They predict frame time poorly on some machines, so check the first seconds of play and the busiest part of the game.
- The measurement cannot tell a slow device from a slow display. On a display that refreshes fewer than 40 times a second the page ends at low. The player can raise it in the box.
- The measurement runs during the first seconds only. A game that becomes heavy later is not lowered.
- Touch covers movement, look and Space. There are no on-screen buttons for 1, 2, 3 or the free camera.
- A phone held upright, a small screen and a browser that loses the graphics device in the background were not tried.
