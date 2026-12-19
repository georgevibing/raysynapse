# Check the WebGPU player

Pass `--pipeline` to check the photometric player. Both the scripted shift and interactive controls must report `pipeline`. Omit that switch to test the forward fallback. Use [the timing route](measure/README.md) to check active GPU passes and compare costs.

`review.mjs` runs a built [Night Shift](README.md) page in headless Chromium on the real GPU. It lets the game's autopilot win a scripted shift, then starts a second shift and presses the controls. Any failed check gives a nonzero exit status.

A Pipeline run also edits exposure in Controls, checks the share link and presses **J** to compare and restore the original settings. See `interactive-graded.png` and the input events in the report.

After the ordinary stages, look for `recovery` and `slowStart` in the report. The checks use separate pages and save a screenshot of each recovery control.

- Return a 404 for the first `game.data` request. Clicking **Reload** must start one successful download and render a frame.
- Hold `game.js` and let it finish after **Reload** appears. Focus must pass to **Start shift** without fetching the station again.
- Hold `game.wasm` and reload with **Tab** and **Enter** in a 390 × 360 window. A fresh request must reach the first frame.

Only the slow checks [advance the page clock](https://playwright.dev/docs/clock#fast-forward-time). Use Playwright with clock support. The network requests and WebGPU frames are real.

## Run it

Build the player first. Playwright is not a dependency of this repository, so point `PLAYWRIGHT_PATH` at an installed `playwright` package folder that has its Chromium browser.

```powershell
make game-web
$env:PLAYWRIGHT_PATH = "C:\tools\qa\node_modules\playwright"
node examples/game/review.mjs out/game-web/player --out out/game-review/first
```

The script serves the folder on a free `127.0.0.1` port and stops the server at the end. No window opens. Without `PLAYWRIGHT_PATH` it looks for `playwright` and then `@playwright/test` in this checkout.

| Option | Effect |
|---|---|
| `--pipeline` | Run both stages on the HDR Pipeline |
| `--keep-split` | With `--pipeline`, request both camera layouts on the first scripted frame |
| `--out FOLDER` | New folder for the evidence. Defaults to a timestamp under `out/game-review` |
| `--smoke N` | Scripted frames, 1 to 100000. Defaults to 180. From 180 on the shift must be won |
| `--smoke-scale S` | Scripted render scale from 0.25 to 2. Defaults to 1. The interactive stage is independent. |
| `--size WxH` | Viewport from 640x360 to 3840x2160. Defaults to 1280x720 |
| `--timeout SECONDS` | Limit for each load and step, 5 to 1800. Defaults to 120. The smoke run gets another 0.1 s per frame |
| `--channel NAME` | Playwright browser channel such as `chrome` or `msedge`. Defaults to `chromium` |
| `--json` | Print the report as JSON on stdout and progress on stderr |
| `--help` | List the options |

The exit status is 0 when every check passed, 1 for a failed check or setup and 2 for invalid arguments.

## Compare the departing train

After [building the game](README.md), use the same camera at two render scales. The last car passes behind a narrow post near frame 597. Check the lit doorway at 586 and the lettering behind the train at 551.

```sh
node examples/game/review.mjs out/game-web/player --smoke 610 --smoke-scale 1 --out out/review-native-size
node examples/game/review.mjs out/game-web/player --smoke 610 --smoke-scale 2 --out out/review-fine
```

Compare `scripted-final.png` in the two folders. Substitute the earlier frame count and fresh folders for another pose. In `report.json`, check `stages[0].view` for the actual scale and main target. At 1280 × 720, the 2× run draws at 2560 × 1440. Both screenshots and the HUD stay at 1280 × 720. A split view uses half the canvas width before scaling. The interactive test starts at 1× in both runs. Rebuild the player if these values are missing.

## What it checks

The interactive Pipeline stage also toggles **K** and checks target storage at 1280 × 720 and 1279 × 719. Inspect `interactive-kept.png` and the `targets` samples. A retained camera switch must leave the layout counter unchanged. Disabling reuse must release the spare charge. The forward run checks that K leaves the mode off.

1. **Scripted.** Opens `?smoke=N&scale=S`, waits for every frame and checks the count, canvas size, scale and main target dimensions. With 180 frames or more both `window.nightShift.smoke.won` and `window.nightShift.won` must be true. Shorter runs record the win state without requiring it.
2. **Interactive.** Presses **Start shift**, samples 120 frames for timing, then takes the key and turns on the flashlight. It holds Z, tries 1 and 3, opens V, releases Z and selects 2. G and P must expose three camera reports with the expected target areas in `interactive-frozen.png`. Backtick resumes, V hides the split camera and G clears all reports. It then uses 1 and 0 to return. Check the edges of the bars and the key in `interactive-low.png` and `interactive-high.png`. It then uses T twice, backtick, W with Space and the right arrow, backtick, C twice, N, X and R. Look for the clerk against the platform in `interactive-clerk.png`. It saves `interactive-split.png` with the split view open and `interactive-weather.png` after T switches the weather on. It then narrows the view to 390x844 and restores it.

Both stages also require an empty `window.nightShift.notes`. The player lists missing station content there, including the reason when T has no dust to show. This check comes last, so the screenshots are saved first.

The check waits 12 more frames after each single press. It checks both ends of the zoom and the main target dimensions after each resolution change, split and resize. The interactive stage records them under `views`. Every saved stage must show an image that is not blank. The canvas is judged with the page overlays hidden.

These end the stage at once and fail the run.

- A WebGPU validation, memory or internal error, including errors caught in an error scope
- Device loss, a page crash or an uncaught page error
- The player's own failure screen
- A fallback or software adapter, or a browser that does not report which one it chose
- A missing file or a step over its time limit

The interactive stage still runs after a scripted failure, so one report covers both.

## Read the result

The output folder holds `report.json` and the screenshots. A failed stage adds `scripted-failure.png` or `interactive-failure.png` when the page can still be captured. The report contains the win state, load times, CPU step and frame interval timings, failures and up to 40 browser warnings or errors.

The player reports only a GPU vendor and architecture. For the device name and driver version, `gpu.devices` keeps the raw entries from the browser's CDP interface. Each stage's `device` is the entry that matches its WebGPU vendor, or `null` when none or several match.

Chromium on Windows warns that it ignores the `powerPreference` hint. The report keeps that warning with `known` set to true, and the text summary leaves it out.

```powershell
node examples/game/review.mjs --json > review.json
if ($LASTEXITCODE) { (Get-Content review.json -Raw | ConvertFrom-Json).failures }
```

## Recover from a failure

- **The player folder is missing files.** Run `make game-web`, or pass the folder that contains `index.html` and `game.wasm`.
- **Playwright is not installed or cannot load.** Set `PLAYWRIGHT_PATH` to the absolute package folder, not to `node_modules` or a script inside it.
- **The browser executable is missing.** Run `npx playwright install chromium` in the folder that holds that Playwright package, or use an installed browser with `--channel chrome`.
- **The output folder already exists.** Choose another `--out`. Earlier evidence is never overwritten.
- **Fallback or software adapter.** Update the graphics driver and run in a desktop session with GPU access. Compare the adapter and CDP entries in the report.
- **The scripted shift was not cleared.** The player replaces the view with its failure screen, so the failure screenshot shows only the message. Run again with `--smoke 179` to save the last view without the win rule, or run `make game` for the native play tests.
- **No win, with `smoke.won` or `won` shown as false or null.** The built player predates the win rule. Rebuild it with `make game-web`.
- **The station loaded with fallbacks.** Rebuild the Night Line pack and the player with `make game-web`. The message names the missing content.
- **Timeout.** Open the failure screenshot and the `page` entry for that stage. Raise `--timeout` only if loading was still making progress.
- **`Module._stepGame` is missing.** The built player does not match this checkout. Rebuild it.

## Limits

- Image checks only reject blank output. They do not compare against a reference, so a wrong but detailed image passes. Review the screenshots.
- The script checks key delivery, continued rendering, lens values and main target dimensions. Inspect the images separately for visible defects, including missing dust in `interactive-weather.png`.
- CPU step time includes command submission and is not GPU time. Headless frame intervals can differ from a visible window.
- The required win comes from the autopilot inside the game at a fixed time step. The interactive stage does not play to a win with browser keys.
- Pointer lock, mouse look, touch, audio, device loss recovery and other browser engines are not covered.
- Browser console errors unrelated to WebGPU are listed in the report without failing the run.
