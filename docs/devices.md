# Devices and browsers

The browser player needs WebGPU. There is no other way to draw in the browser. This page lists what was run, says what the page does on a device nobody has tried, and gives the steps to check one more.

## What was run

Everything below ran on one computer, with Windows 11 and a GeForce RTX 4090.

| Browser | Starter | District |
|---|---|---|
| Chromium 160 | Plays. Starts at high | Plays. Its [check](../examples/district/README.md#check-it) passes |
| Edge 159 | Plays. Starts at high | Not run |
| Firefox 162, the build Playwright installs, in a window | Plays. Starts at medium, because Firefox does not name the graphics card | Not run |
| The same Firefox without a window | Stops before the download with "no graphics adapter is available" | Not run |
| WebKit 27.2, the build Playwright installs | Stops before the download with "cannot show 3D graphics with WebGPU" | Not run |

Nothing else was run. That means no Mac, no phone, no tablet, no Linux and no laptop graphics. Touch was tried with emulated fingers in Chromium and Edge on the desktop. No real touch screen was used. The Windows player was run on the same computer only.

## What the page does on any device

**It checks before it downloads.** The page asks the browser for WebGPU, a graphics adapter and a device. If one is missing it says which, says what to do in that browser and downloads nothing large. The renderer asks for the limits every WebGPU device has, and for no optional feature, so a device that starts has what the starter needs.

**It picks a quality to start with.** In order:

1. `?quality=low`, `medium` or `high` in the address.
2. What this player chose in the box at the top right on an earlier visit.
3. A guess from what the browser reports. A phone or tablet, a device with 4 GB of memory or less and a browser that draws without a graphics card start at low. NVIDIA and AMD graphics start at high. Apple, Intel and unnamed graphics start at medium.

**It measures the guess.** After the first 45 frames the page looks at the next 90. If the middle one took longer than 25 ms, it goes one step lower, tells the player and measures again. It never goes up by itself, so it cannot go back and forth. The lower quality is remembered for the next visit. A quality from the address or from the player is never changed.

**The player decides.** The box at the top right offers all three. A choice is kept for later visits. To go back to the automatic choice, clear the site's data in the browser.

**Touch.** A finger on the left half of the screen is a stick that holds W, A, S and D. A drag elsewhere turns the camera where the game uses it. A short tap presses Space.

In the starter the three presets mean this. Change them in `raster.hpp` and at the top of `host/web/host.js` in your project.

| Preset | Most pixels drawn | Pixels for each point of the page | Shadow map | Bloom |
|---|---|---|---|---|
| Low | 1280 × 720 | 1 | 512 | Off |
| Medium | 1920 × 1080 | 1.5 | 1024 | On |
| High | 2560 × 1440 | 2 | 2048 | On |

The Windows program takes `--quality low`, `medium` or `high` and starts at high. It does not measure.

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

- The guess goes by the name of the graphics maker. A weak NVIDIA or AMD card starts at high and is lowered by the measurement after about two seconds.
- The measurement cannot tell a slow device from a slow display. On a display that refreshes fewer than 40 times a second the page ends at low. The player can raise it in the box.
- The measurement runs during the first seconds only. A game that becomes heavy later is not lowered.
- Touch has one stick and one tap. There are no on-screen buttons for 1, 2, 3 or the free camera.
- A phone held upright, a small screen and a browser that loses the graphics device in the background were not tried.
