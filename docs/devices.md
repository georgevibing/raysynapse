# Devices and browsers

RaySynapse supports native Vulkan on Windows, Linux and Android. Windows defaults to Direct3D 12. The browser player checks for WebGPU before downloading the game. See which devices have run each build below.

## Use it

### Where it runs

| Where | Result |
|---|---|
| Windows Direct3D 12 | Supported. Default native Windows build |
| [Windows Vulkan](../examples/vulkan/README.md#desktop) | Studio, offscreen rendering and SDR presentation tested on an RTX 4090. Physical HDR monitor runs pending. [Image comparisons and frame time limits](progress.md#vulkan-depth-reuse-and-cloud-shadows) |
| [Linux Vulkan](../examples/vulkan/README.md#desktop) | Offscreen Ubuntu tested under WSL with Mesa llvmpipe and Vulkan validation. Physical Linux GPU and window presentation pending |
| [Android Vulkan](../examples/vulkan/README.md#android) | ARM64 build instructions, shader packaging and simulated lifecycle checks. Local Android toolchain, APK build and physical phone runs pending |
| Chromium and Edge on Windows | The starter plays and starts at high. [District](../examples/district/README.md#check-it) plays in Chromium |
| Firefox on Windows, in a window | The starter plays. It starts at medium, because Firefox does not name the graphics card |
| Firefox without a window | Stops before the download with "no graphics adapter is available" |
| WebKit, the build Playwright installs | Stops before the download with "cannot show 3D graphics with WebGPU" |
| Chromium on a MacBook Air with an Apple M5 | The starter and District play. Auto starts at high and settles on medium within half a minute. Medium [holds 60 frames a second](progress.md#rebuild-detail-by-default-on-a-macbook-air) after ten minutes. With District's crowd of 120 robots it goes on to low |
| Safari 26.6 on the same MacBook Air | The starter and District play in a window half the screen wide. The starter stays at high. District goes from high to medium once the machine is warm. A window that fills the screen is not verified |
| Browsers on phones, tablets, Linux and other laptop graphics | Not verified. Use the check below |

Touch was tried with emulated fingers only. [How it works](engineering/how-it-works.md#devices-and-browsers) has the browser versions and the computer.

### What the page does on any device

- **It checks before it downloads.** The page asks the browser for WebGPU, a graphics adapter and a device. If one is missing it says which and what to do, and downloads nothing large. The renderer needs only the limits every WebGPU device has and no optional feature, so a device that starts has what the starter needs.
- **It guesses a quality.** The address takes priority over a setting saved by the player. Otherwise [Auto](reach.md#how-the-start-is-chosen) uses adapter limits and device information. It can reuse a lower automatic result saved for this game.
- **It measures the guess.** If more than one frame in twenty comes too late for 60 frames a second, it goes one step lower, tells the player and measures again. It keeps watching during play. It never goes up by itself, so it cannot go back and forth. A quality from the address or from the player is never changed.
- **The player decides.** Choose Auto, High, Medium or Low at the top right. Auto clears both the saved choice and any earlier measurement.
- **Touch.** The stick holds W, A, S and D, and a second finger presses Space.

[Quality tiers and touch](reach.md) has the presets, the thresholds and the touch controls. The Windows program takes `--quality auto`, `low`, `medium` or `high`. [Windows Auto](reach.md#windows) reads memory headroom once at startup.

### Check another device

Use this for a MacBook Air or any other computer. It needs no build. Both pages are hosted with the site.

1. Open the [starter](https://raysynapse.com/starter/). On a Mac try Safari first and then Chrome.
2. Look at five things. A robot stands on a tiled floor within a few seconds. **W A S D** moves it and its shadow follows. **1**, **2** and **3** change its surface. The text at the top left is sharp and the greeting changes language. The **Quality** box at the top right names a preset. Note which one, and whether a line appeared saying it was lowered.
3. Open the [District](https://raysynapse.com/district/). Press **1** for a crowd of 120 robots, **Space** for other clothes and **Enter** for the other quality. Walk along a street with **W** until new blocks appear ahead.
4. After ten seconds of play on each page, open the console and type `JSON.stringify(game)`. In Safari turn on **Settings > Advanced > Show features for web developers** and press **Option Command C**. In Chrome press **Option Command J**.
5. Send back that line for each page and browser, the model and year of the computer, and the versions of the system and the browser. If a page shows a message in place of the game, send its text.

| Field | Meaning |
|---|---|
| `state` | `playing`, or `failed` with the reason in `error` |
| `quality` | The preset in use after any lowering |
| `resolution` | Active tier, selection mode, reason and canvas size |
| `adapter` | The graphics card as the browser names it |
| `frameMs` | The middle frame time of the last 120 frames, in milliseconds |
| `frames` | Frames drawn so far |

Add the device to the table above only after these results exist.

### Repeat the check here

```sh
./dev new ../my-game && cd ../my-game && ./dev build --web
node ../raysynapse/examples/starter/review/reach.mjs out/web/player ../reach chromium msedge firefox webkit
```

[reach.mjs](../examples/starter/review/reach.mjs) opens the player in each browser Playwright has. Set `PLAYWRIGHT_PATH` if Playwright is installed elsewhere and `REACH_HEADED=1` to open windows, which Firefox needs to reach the graphics card.

## Cost

- **Before the game.** Nothing large downloads until WebGPU, an adapter and a device exist.
- **District.** A compressed download of about 0.7 MB.
- **The check.** Ten seconds of play on each page, in each browser.

## Limits

- **Adapter limits are a guess.** They describe what the browser can allocate and predict frame time poorly on some machines, so check the first seconds of play and the busiest part of the game.
- **A slow display looks like a slow device.** On a display that refreshes fewer than 40 times a second the page ends at low.
- **Touch covers movement, look and Space.** There are no on-screen buttons for 1, 2, 3 or the free camera.
- **Not tried.** A phone held upright, a small screen and a browser that loses the graphics device in the background.

## When it fails

- **A message shows in place of the game.** It names what is missing: WebGPU, an adapter or a device, and what to do in that browser. Send its text with the check.
- **"no graphics adapter is available" in a test run.** Firefox without a window cannot reach the graphics card. Set `REACH_HEADED=1`.
- **"cannot show 3D graphics with WebGPU".** The browser has no WebGPU. Try another browser.
- **A line says the quality was lowered.** Frames came late for a few seconds, or the display is slow. The player can raise it in the box.
- **`state` is `failed`.** The reason is in `error`. Send the whole line.

[How it works](engineering/how-it-works.md#devices-and-browsers)
