# Start at a size the device can draw

**19 December 2026 · adoption P1.3 · Experimental.** A new browser game picks its starting resolution from what the device reports, shows the choice and lets the player lower it. On a touch screen a stick and a button move the starter character. Rendering stays WebGPU-only. A browser without WebGPU still gets its explanation before the game downloads.

See the [hardware log](progress.md#play-through-a-changing-district) for the machines actually exercised. Desktop browser emulation checks the input wiring. A real touchscreen and an Apple GPU remain separate checks.

## Windows

In a new starter, press **F5** for Auto, **F6** for Low, **F7** for Balanced or **F8** for Full. The window title shows the chosen tier and internal size. The window stays the same size. A command-line override such as `--quality low` sets the initial choice. Windows does not store a change across launches.

Auto reads [local memory headroom](../engine/device/README.md#choose-the-size-and-filter) on the pipeline's own adapter once at startup. Below 1 GiB it picks Low, below 4 GiB it picks Balanced, otherwise Full. An unavailable reading selects Balanced. The pixel budgets below apply to client pixels, with an 8192 limit on either dimension. A scripted Windows smoke run keeps its requested size unless you supply `--quality`.

## Browser

## What a player sees

Play a new project with `./dev --web`. Two things are added to the page, both in [host/web](../examples/starter/template/host/web/index.html) of your project.

- **Bottom right, a small resolution list.** It reads `Auto (Balanced)` followed by the size drawn, for example `1786 × 1161`. Open it to choose **Full**, **Balanced** or **Low**. A choice by hand shows that preset's name in place of `Auto`, is saved for that game in this browser and applies from the next frame. Choose `Auto` to return to the device's start.
- **On a touch screen, a stick at the bottom left and a Space button at the bottom right.** The stick holds W, A, S and D in eight directions. The button is the Space key. Both work at once with two fingers. Another finger on the picture still turns the free-flight view. Where touch is the main pointer the controls show from the start. On a laptop with a touch screen they appear at the first touch.

Neither appears on the loading page, on the unsupported page or during a scripted `?smoke` run.

## Presets

A preset caps the device pixel ratio and the number of pixels. It changes resolution only. Shadows, effects and the raster profile are untouched, and so is the game's own Enter switch.

| Preset | Pixel ratio up to | Pixels up to | 1470 × 956 window at ratio 2 |
|---|---|---|---|
| Full | 2 | 2560 × 1440 | 2381 × 1548 |
| Balanced | 1.5 | 1920 × 1080 | 1786 × 1161 |
| Low | 1 | 1280 × 720 | 1190 × 774 |

Full is the size the page drew before presets existed. Each side is also limited to the device's `maxTextureDimension2D` and is never below 16 pixels.

**Cost.** The preset is known before the first frame, so the game allocates its targets once. Changing it during play resizes the canvas, and the game rebuilds its render targets on the next frame as it does for a window resize. Expect one slow frame. Nothing is recompiled or downloaded.

## How the start is chosen

[`startTier`](../examples/starter/template/host/web/support.js) reads these, in this order. The first rule that applies decides.

| The device reports | Start |
|---|---|
| A software adapter (`isFallbackAdapter`) | Low |
| No adapter limits, or `maxTextureDimension2D` below 8192 | Low |
| Two processor cores or fewer, or 2 GB of memory or less | Low |
| Touch as the main pointer | Balanced |
| 4 GB of memory or less | Balanced |
| `maxTextureDimension2D` of 16384 or more and `maxBufferSize` of 1 GiB or more | Full |
| Anything else | Balanced |

Limits come from the **adapter**. A device created without `requiredLimits` reports only the defaults, so it says nothing about the hardware. No graphics card name, vendor or browser name is read. Memory is reported by Chromium only and cores can be missing. A missing value skips its rule.

**Limits of this choice.** It is a starting point from coarse signals and measures no frame. Adapter limits describe a class of device, not its speed. A strong tablet starts at Balanced and a weak laptop with large limits starts at Full. That is why the lower presets are one tap away and the page always says whether the choice was automatic. The Full thresholds have only been exercised on one desktop GPU. Record what each device reports before changing them.

## Read and force the choice

`window.game.quality` holds what is in use.

```js
{ mode: 'auto', tier: 'balanced', width: 1786, height: 1161, auto: 'balanced', reason: 'adapter reports baseline limits' }
```

`mode` is `auto`, `manual` or `fixed`. `auto` and `reason` are what the device would start with, whatever is selected. `width` and `height` are the canvas size passed to the game.

| Address | Result |
|---|---|
| `?quality=low`, `balanced` or `full` | That preset, shown as chosen by hand. Wins over a saved choice |
| `?quality=auto` | The device's start, ignoring a saved choice |
| `?smoke=N` | `fixed` at Full on every device. The saved choice is ignored and no controls are drawn |
| `?smoke=N&quality=low` | The scripted run at that preset |

An unknown name is ignored and the game starts. If the browser refuses storage, a choice lasts until the page closes.

**The 1280 × 720 smoke run is unchanged.** Open `?smoke=N` in a 1280 × 720 viewport at pixel ratio 1. The canvas is 1280 × 720 and `window.game.state` ends at `done`, as before.

## Check it without a device

```sh
node --test examples/starter/reach.test.mjs
```

Thirteen tests, no browser or GPU. They cover the smoke size and the earlier formula as a control, the pixel budget and order of the presets, every start rule, a card name that must change nothing, the order of link, saved choice and device, the eight stick directions and the dead middle, two fingers at once, a cancelled finger, a late move, loss of focus, and that the page loads nothing from outside the template. `make check` runs them with the rest of the starter suite.

## Check it on a device

To exercise a packaged starter on a desktop with Playwright, set `PLAYWRIGHT_PATH` to an installed Playwright module. From the renderer checkout run the following command with a fresh output directory. Substitute `chrome` or `msedge` for `chromium` to try installed browsers. This runs 120 scripted frames, hides WebGPU and the adapter in separate pages, then injects two touch points into a live player. It reads the key bits at the C++ boundary, checks cancellation, rotates the viewport and tests preset persistence.

```sh
node examples/starter/review/reach.mjs ../my-game/dist/web out/touch-check chromium
```

For physical devices, write each result in the [test log](progress.md) with the browser version and what `window.game.quality` printed.

**Desktop, Chrome or Edge with a mouse.**

1. `./dev --web`. The list at the bottom right is the only new thing on screen. No stick, no button. The game's text at the top left is untouched.
2. WASD moves, Space copies, backtick flies and returns, dragging turns the flight view.
3. Choose Low. The size beside the list drops and the picture softens after one slow frame. WASD still moves without clicking the picture again.
4. Reload. The list still says Low. Choose Auto, reload, and it says Auto.
5. Tab to the list, open it with Space, pick with the arrow keys and Enter. The character does not move while the list has the keys.
6. Hold W, switch to another window and come back. The character stands still.
7. In DevTools turn on device emulation with touch and reload. The stick and button appear, and a mouse drag on the stick walks the character.

**MacBook Air, Safari 26 or later and Chrome.** WebGPU needs `https` or `localhost`, so a plain `http://192.168…` address shows the secure-address page by design.

1. Either build on the Mac with `./dev --web` and open `http://127.0.0.1:8080`, or open a published `https` copy. A `dist/web` folder copied from another computer also works from any local server on the Mac at `http://localhost`.
2. Read `window.game.quality` and `window.game.support` in the console. Note the preset, the reason and the size. In a 1470 × 956 window at pixel ratio 2, Full draws 2381 × 1548.
3. Play for two minutes on battery and again plugged in. Walk, copy eight characters with Space, switch looks with 1, 2 and 3. Note whether motion stays smooth at the automatic preset, then at each lower one.
4. Turn on Low Power Mode and repeat step 3 once. Safari may then draw 30 frames a second at every preset. The automatic choice does not see this.
5. Resize the window narrow and tall, then wide. The list stays at the bottom right and the text at the top left still fits.
6. Open `?smoke=120` in a 1280 × 720 viewport. Expect `state: 'done'` and `quality.mode: 'fixed'`.

**Phone or tablet with WebGPU.** Open an `https` copy.

1. In portrait, the stick is under the left thumb, Space under the right, the list in the corner below it. Nothing covers the game's text.
2. Push the stick in a circle. The character walks in all eight directions and stops when the thumb returns to the middle or lifts.
3. Hold the stick and tap Space several times. Each tap copies once and walking never stops.
4. While holding the stick, turn the device, pull down the system shade or switch apps. On return the character stands still and the stick is free.
5. In landscape, repeat steps 1 to 3. Controls stay clear of the notch and the home bar.
6. Choose Low and Full. The size changes and touch keeps working.

**A browser without WebGPU.** Open the page in one. The explanation appears, with no stick, button or list. In the network panel only the page, `host.js` and `support.js` were requested.

## Known limits

- The automatic choice does not measure frames and never changes during play. A device that turns out slow needs the player to choose a lower preset.
- Presets change resolution only.
- Touch covers W, A, S, D and Space. The starter's 1, 2, 3, 4, Enter and backtick need a keyboard. Add a button in `index.html` and a bit from `host::Key` in `fingers()` of `host.js` for a game that needs more.
- On a phone held on its side, the stick can sit over the yellow `./dev` problem line that the starter writes near the bottom left while a save cannot be used. It is see-through and the line does not appear in a packaged game.
- Low at a fractional pixel ratio such as 1.25 draws below the screen's own resolution and is scaled up. The size shown is the size drawn.
- Browser checks use hardware acceleration with explicit test flags. Repeat in an ordinary browser session on the target device before promising support.

## If something goes wrong

- **The list shows a preset you do not want after a reload.** Choose `Auto`, or open the page once with `?quality=auto`.
- **The character keeps walking after a touch.** That is a defect. Note the browser and what happened just before, such as a rotation or a system gesture. Switching to another tab and back releases every control.
- **The stick and button show on a desktop.** The browser reported touch as the main pointer or a touch arrived. They do not block the keyboard or the mouse.
- **To remove either feature from your game**, delete the `#touch` or `#quality` element from `index.html`. `host.js` skips what is missing. Without the list, `?quality=` and `window.game.quality` still work.
