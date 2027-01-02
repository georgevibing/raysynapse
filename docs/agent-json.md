# Command output and input scripts

What the commands of a C++ game answer with `--json`, which steps `./dev shot` plays and what a state file holds. For the way to work with them read [Build with an AI agent](agents.md). The npm package has its own commands, listed by `npx raysynapse help`.

Every answer is one JSON object on stdout and validates against [`cli-output.schema.json`](../examples/starter/cli-output.schema.json). Logs go to stderr. When `ok` is `false`, `problems` has at least one entry with a stable `RS-*` [code](errors.md), a `message`, a `fix`, and `file`, `line` and `column` where they are known. At most 20 are printed, `dropped` counts the rest and `log` is the file with everything.

## Path rules and concurrency

- **Relative paths resolve against `cwd`.** Every command (`check --out`, `shot --input`, `shot --out`, `compare A B --out`) resolves relative paths from the current working directory (`process.cwd()`). All paths printed in JSON output are absolute.
- **Per-run outputs and pruning.** When `--out` is omitted, `check` writes to `out/check/run-<timestamp>-<pid>/` and `shot` writes to `out/shots/<target>-<timestamp>-<pid>/`, automatically pruning older auto-created folders to keep the newest 5. `measure` does the same in `out/measure/`. `deletedRuns` lists the folders that a command deleted, and stderr names them. Folders passed via `--out` are never pruned. Existing shot outputs in an explicit `--out` directory are deleted before the player starts so stale files are never reported as fresh.
- **Project lock.** `check`, `shot`, `build` and `package` take `out/.dev-check.lock` (recording the active PID). A second concurrent run fails fast with `RS-CLI-BUSY` naming the active PID instead of corrupting Ninja/CMake state. Stale locks from dead processes are recovered automatically.
- **Whole-command timeout and signal cleanup.** `--timeout SEC` (default 1200 s; also reported in `timeoutSeconds`) bounds the entire command across build and run stages on both Windows and Chromium. A first build takes minutes when a game uses many features. A stuck game does not wait that long: without `--timeout` a run ends after 90 seconds in `check`, 120 in `shot` and 600 for all runs of `measure`. A script has at most 1,000,000 frames, because all of them are in memory. For a long one raise `--timeout`. If a build runs out of time, `message` names the step it reached, and `fix` says how to go on: run the same command again, and it continues from there. On timeout, RaySynapse kills the player process tree, force-closes Chromium and its static server, frees the port, removes the lock, and prints `RS-RUN-TIMEOUT` with the last frame reached (exit 1). On `SIGINT`, `SIGTERM` or Windows `Ctrl-Break`, RaySynapse runs the same cleanup, prints one JSON object with code `RS-CLI-INTERRUPTED` under `--json`, and exits with code **130**.
- **Pinned locale.** `check` and `shot` pin `--locale en-US` by default (override with `--locale <tag>` or `RAYSYNAPSE_LOCALE`), passing it to both Windows and Chromium and recording `locale` in state JSON. (Note: the starter template's own HUD cycles multilingual greetings every 2 seconds by elapsed time to exercise Unicode fallback fonts.)

## Commands

Full lists for each player of `check` are under `players.<target>.problems`, and the `problems` on top point to them.

### `./dev check [--windows|--web|--all] [--frames N] [--out dir] [--json]`

Checks required tools (`setup`), validates `game.json` and `.glb` imports (`import`), compiles C++ and Slang shaders (`build`), launches the player (`start`) and runs scripted frames headless (`run`), capturing the final frame as PNG and its JSON state. On Windows the D3D12 debug layer is enabled by default (`--no-debug` disables it) and any debug-layer message fails the check with `RS-RUN-D3D12-DEBUG`. In the browser any WebGPU `uncapturederror` or device loss fails with `RS-RUN-WEBGPU-ERROR`, and an unavailable WebGPU adapter fails with `RS-RUN-WEBGPU-UNAVAILABLE`.

When `--all` is passed, both players run sequentially and their final frames are compared (default threshold `2` levels, `--max-percent 0.5`). Without `--windows`, `--web` or `--all`, `check` runs the default player available on the current machine.

```json
{
  "ok": true,
  "command": "check",
  "project": "D:/games/my-game",
  "targets": ["windows", "web"],
  "players": {
    "windows": {
      "ok": true,
      "stage": null,
      "frames": 60,
      "medianMs": 1.42,
      "worstMs": 8.91,
      "adapter": "NVIDIA GeForce RTX 4090",
      "screenshot": "D:/games/my-game/out/check/windows.png",
      "light": { "mean": 0.46, "dark": 0.12, "middle": 0.44, "bright": 0.83, "black": 0, "white": 0.3, "colour": 0.19 },
      "hints": [],
      "state": "D:/games/my-game/out/check/windows.state.json",
      "durationMs": 4120,
      "problems": []
    },
    "web": {
      "ok": true,
      "stage": null,
      "frames": 60,
      "medianMs": 2.15,
      "worstMs": 11.4,
      "adapter": "nvidia ada NVIDIA GeForce RTX 4090",
      "screenshot": "D:/games/my-game/out/check/web.png",
      "state": "D:/games/my-game/out/check/web.state.json",
      "durationMs": 6890,
      "problems": []
    }
  },
  "comparison": {
    "ok": true,
    "size": { "width": 1280, "height": 720 },
    "threshold": 2,
    "maxPercent": 0.5,
    "differingPixels": 14,
    "percent": 0.0015,
    "meanDiff": 0.012,
    "maxDiff": 4,
    "bbox": { "x": 612, "y": 401, "width": 18, "height": 22 },
    "diffImage": "D:/games/my-game/out/check/diff.png"
  },
  "problems": []
}
```

### `./dev shot --input <script> [--windows|--web] [--out dir] [--size WxH] [--quality low|medium|high] [--json]`

Plays a deterministic JSON input script at a fixed time step (`1 / fps`, default `60` Hz) without editing C++, saving `<name>.png` and UTF-8 `<name>.json` for every `shot` step. Without `--windows` or `--web`, `shot` runs the Windows player on Windows and the web player elsewhere (`--all` is rejected with `RS-CLI-TARGET`). Each entry in `shots` echoes that capture's `game` block (trimmed automatically if needed to keep stdout under 16 KB).

**The picture in numbers.** Each capture, and each player of `check`, has `light`: `mean`, `dark`, `middle` and `bright` are brightness from 0 to 1, `black` and `white` the per cent of pixels that lost all detail, and `colour` how far the channels lie apart. `hints` says in words what looks wrong, such as little contrast. They never fail a command, because a night is dark on purpose.

```json
{
  "ok": true,
  "command": "shot",
  "project": "D:/games/my-game",
  "target": "windows",
  "stage": null,
  "outDir": "D:/games/my-game/out/shots/windows",
  "frames": 122,
  "medianMs": 1.38,
  "worstMs": 7.5,
  "adapter": "NVIDIA GeForce RTX 4090",
  "shots": [
    { "name": "start", "frame": 1, "screenshot": "D:/games/my-game/out/shots/windows/start.png", "state": "D:/games/my-game/out/shots/windows/start.json", "game": {} },
    { "name": "walked", "frame": 121, "screenshot": "D:/games/my-game/out/shots/windows/walked.png", "state": "D:/games/my-game/out/shots/windows/walked.json", "game": {} },
    { "name": "copied", "frame": 122, "screenshot": "D:/games/my-game/out/shots/windows/copied.png", "state": "D:/games/my-game/out/shots/windows/copied.json", "game": {} }
  ],
  "problems": []
}
```

**Films.** With a `record` step the report has `films`, each with `name`, `folder`, `pictures`, `fps`, `seconds` and `video`, the ffmpeg command that makes a video of it. ffmpeg is not part of RaySynapse. Without `--timeout` every picture adds a second to the time limits. See [Record it as a video](film-shots.md#record-it-as-a-video).

**Sound.** `game.sound` in the state of a new game says what plays: `status`, `reason`, `playing`, the files and `problems`, which names each file that did not play. `voices` lists the sounds with level, distance and `heard`, or `why` they are silent, and `away` those that a limit turned away ([tools](sound-tools.md)). `headphones` and `channels` say how places are heard. `playing` counts sounds and `heard` those that are mixed. `skipped` and `replaced` count what a [limit](sound-voices.md) turned away or stopped. `music` and `musicNext` name the [music](music.md) that plays and the one that waits for its bar, and `stalls` counts gaps in long files. `echo` is the length of the echo where the listener is, and `muffled` counts sounds behind [walls](sound-rooms.md). `loudness` and `limitedDb` say whether the mix is too loud, and `duckedDb` how far music is turned down for speech. Scripted runs are silent but count as if they were heard. See [Play sounds](sound.md) and [Place sounds in the world](sound-space.md).

**Precedence with `Game::script`.** Supplying `--input` (or `--script` on Windows / `?script=1` in the browser) overrides `Game::script(unsigned frame)` for that run. Without an external input script (`./dev check`, `--smoke`, `--tour`, `?smoke=N`), the player calls `Game::script(frame)` as before.

### `./dev measure [--keep NAME] [--against NAME] [--budget MS] [--runs N] [--input SCRIPT] [--json]`

Plays the same frames several times and reports how long the processor and the graphics card work on one. `--keep` stores the build, and `--against` plays it and the new one in turns. `against.verdict` is `slower`, `faster`, `same` or `cannot tell`, and `against.parts` names what grew or shrank. Slower fails with `RS-MEASURE-SLOWER`, and slow frames over `--budget` fail with `RS-MEASURE-BUDGET`. See [Check if a change made it slower](measure.md).

### `./dev compare <a.png> <b.png> [--out diff.png] [--threshold N] [--max-percent N] [--json]`

Compares two PNGs pixel by pixel. A pixel counts as differing when `max(|dR|, |dG|, |dB|, |dA|) > threshold` (default `0`). Exits `0` when `percent <= maxPercent` (default `0.5`) and `1` otherwise.

```json
{
  "ok": true,
  "command": "compare",
  "a": "D:/games/my-game/out/shots/windows/walked.png",
  "b": "D:/games/my-game/out/shots/windows/walked-repeat.png",
  "size": { "width": 1280, "height": 720 },
  "threshold": 0,
  "maxPercent": 0.5,
  "totalPixels": 921600,
  "differingPixels": 0,
  "percent": 0,
  "meanDiff": 0,
  "maxDiff": 0,
  "bbox": null,
  "diffImage": null,
  "problems": []
}
```

### `./dev doctor [--json]`

Checks Node.js, git, the pinned or local renderer, Visual Studio C++ (on Windows), CMake, Ninja, Emscripten, Slang, Playwright + Chromium for headless WebGPU, and the system's graphics adapter. Every item reports `ok`, `found`, `requiredFor` and `fix`. Top-level `readyPlayers` lists every player ready to build and verify (`["windows"]`, `["web"]`, or `["windows", "web"]`), and `ok` (and exit code `0`) reflects whether `defaultPlayer` (`"windows"` on Windows, `"web"` elsewhere) is ready. Slang auto-downloads on first build and reports `ok: true` unless `SLANGC` points at a broken path.

```json
{
  "ok": true,
  "command": "doctor",
  "platform": "win32",
  "project": "D:/games/my-game",
  "defaultPlayer": "windows",
  "readyPlayers": ["windows", "web"],
  "checks": {
    "node": { "ok": true, "found": "v24.21.0 (C:\\Program Files\\nodejs\\node.exe)", "requiredFor": ["windows", "web"], "fix": null },
    "git": { "ok": true, "found": "C:\\Program Files\\Git\\cmd\\git.exe", "requiredFor": ["upgrade"], "fix": null },
    "renderer": { "ok": true, "found": "D:/raysynapse (local via raysynapse.local.json)", "root": "D:/raysynapse", "pinned": false, "revision": "63a1440...", "requiredFor": ["windows", "web"], "fix": null },
    "cpp": { "ok": true, "found": "C:\\Program Files\\Microsoft Visual Studio\\...\\cl.exe", "requiredFor": ["windows"], "fix": null },
    "cmake": { "ok": true, "found": "C:\\Program Files\\CMake\\bin\\cmake.exe", "requiredFor": ["windows", "web"], "fix": null },
    "ninja": { "ok": true, "found": "...\\ninja.exe", "requiredFor": ["windows", "web"], "fix": null },
    "emscripten": { "ok": true, "found": "D:/emsdk/upstream/emscripten", "requiredFor": ["web"], "fix": null },
    "slang": { "ok": true, "found": "D:/slang/bin/slangc.exe", "requiredFor": ["windows", "web"], "fix": null },
    "browser": { "ok": true, "found": "...\\chrome.exe (via ...)", "requiredFor": ["web"], "fix": null },
    "gpu": { "ok": true, "found": "NVIDIA GeForce RTX 4090", "adapters": ["NVIDIA GeForce RTX 4090"], "requiredFor": ["windows"], "fix": null }
  },
  "ready": { "windows": true, "web": true },
  "problems": []
}
```

### `./dev docs [topic] [--json]`

Reads the pinned, header-generated API digest (`.raysynapse/api/`) and compiled starter recipes (`.raysynapse/recipes/`) completely offline — even in a standalone game created from `create-raysynapse` before any renderer checkout is fetched:

- `./dev docs` — prints the combined API digest module table and recipe index.
- `./dev docs <module>` (for example `./dev docs stage`, `./dev docs pipeline`, `./dev docs animation`) — prints that module's digest (~40–200 lines) instead of multi-thousand-line headers.
- `./dev docs <recipe>` (for example `./dev docs animation-graph`, `./dev docs sun-shadow-cascades`) — prints a compiled <= 60-line copy-paste recipe.
- `./dev docs <symbol>` (for example `./dev docs setSunCascades` or `./dev docs Stage::spawn`) — looks up the matching module and line(s).
- Unknown topics exit `1` with `RS-DOCS-NOT-FOUND` and list available modules.

The digest is generated directly from public headers by `node tools/digest.mjs` into [docs/api/index.md](api/index.md) and refreshed in `.raysynapse/api/` and `.raysynapse/recipes/` by `./dev new`, `create-raysynapse`, and `./dev upgrade`. Every recipe in [docs/recipes/index.md](recipes/index.md) is extracted and compiled against the starter template on Windows (MSVC) and Emscripten (WebGPU) in `examples/starter/recipes.test.mjs`.

For browsing agents, the site serves [llms.txt](https://raysynapse.com/llms.txt), [llms-full.txt](https://raysynapse.com/llms-full.txt) (all API digests and recipes concatenated) and a plain Markdown copy (`index.md`) beside every guide.

### Existing commands with `--json`

Every existing command also supports `--json`:

- `./dev new <folder> --json` (and `create-raysynapse <folder> --json`): `{ "ok": true, "command": "new", "project": "...", "title": "...", "renderer": { ... }, "problems": [] }`
- `./dev build [--windows|--web] [--clean] --json`: `{ "ok": true, "command": "build", "target": "windows", "folder": "...", "player": "...", "program": "...", "durationMs": 3100, "problems": [] }`
- `./dev package [--windows|--web] [--pinned] --json`: builds with compressed UASTC textures (populating or reading the Basis Universal cache in `RAYSYNAPSE_BASIS_DIR` / `out/tools/basis-1.50.0.2`, reporting `RS-BUILD-BASIS-CACHE` if unavailable) and emits `{ "ok": true, "command": "package", "title": "...", "outputs": { "windows": { "folder": "...", "program": "...", "archive": "...", "bytes": 123456, "unlistedNotices": [] } }, "problems": [] }` (`./dev`, `check` and `shot` keep fast offline textures).
- `./dev upgrade [REV] --json`: `{ "ok": true, "command": "upgrade", "changed": true, "from": "...", "to": "...", "config": "...", "templateChanges": [...], "agentFiles": [...], "rollback": "./dev upgrade ...", "problems": [] }`
- `./dev list --json`: `{ "ok": true, "command": "list", "project": "...", "renderer": { ... }, "commands": [...], "players": [...], "problems": [] }`
- **Long-running commands** (`./dev --json`, `./dev --web --json`, `./dev serve --json`) print a single JSON `"event": "ready"` line on stdout with `url` or `window`, `port`, `pid` and `stop`, then keep running with logs on stderr. Stop them by sending `SIGINT` or `SIGTERM` (or `taskkill /PID <pid> /T /F` on Windows):

```json
{"ok":true,"command":"serve","event":"ready","url":"http://127.0.0.1:8080/games/mygame/","port":8080,"folder":"D:/games/my-game/dist/web","pid":12345,"stop":"Send SIGINT/SIGTERM or run taskkill /PID 12345 /T /F","problems":[]}
```

## Input script format

Pass either a path to a `.json` file or an inline JSON string to `./dev shot --input`. A script is either a bare array of steps or an object:

```json
{
  "fps": 60,
  "size": [1280, 720],
  "quality": "high",
  "steps": [
    { "shot": "start" },
    { "hold": "w", "seconds": 2 },
    { "shot": "after-walk" },
    { "press": "space" },
    { "shot": "after-copy" }
  ]
}
```

| Step | Fields | Meaning |
| --- | --- | --- |
| `hold` | `"hold": "w"` or `["w", "shift"]`, plus `"seconds"` or `"frames"` | Holds the key(s) for the duration (edge set on frame 1 of the hold) |
| `press` | `"press": "space"` or `["digit2"]`, optional `"seconds"` / `"frames"` (default 1 frame) | Presses the key(s) once |
| `wait` | `"wait": 0.5` (seconds) or `"wait": true, "frames": 30` (or `"wait": 0, "frames": 30`) | Advances frames with no input |
| `stick` | `"stick": [x, y]` (`-1..1`, `x` right, `y` forward), plus `"seconds"` or `"frames"` | Virtual thumbstick quantised to digital `w`/`a`/`s`/`d` outside a `0.25` deadzone (`host::Input` has no analog speed axis, so half-tilt moves at full speed) |
| `look` / `pointer` | `"look": [dx, dy]` (radians, right and up positive), optional `"seconds"` / `"frames"` (default 1 frame) | Spreads a pointer drag evenly across the step's frames |
| `shot` | `"shot": "name"` (letters, digits, `.`, `_`, `-`; unique) | Captures `<out>/<name>.png` and `<out>/<name>.json` at the current frame (draws 1 idle frame if first) |
| `record` | `"record": "name"` plus `"seconds"`, `"frames"` or `"steps": [...]` to play meanwhile | Saves every frame as `<out>/<name>/00001.png`, `00002.png` and so on, `fps` pictures for a second. No state files. Takes out the numbered pictures of an earlier run in that folder first |

**In short:** fixed `60` Hz step by default (`1/fps` s/frame; starter `walkSpeed` = `4` m/s, `arenaLimit` = `±14` m in `main.cpp`; defaults to `--windows` on Windows, `--web` elsewhere). JSON array of `{"shot":"name"}`, `{"wait":s}` (or `{"wait":true,"frames":n}`), `{"hold":"key","seconds":s}` (`"frames":n`), `{"press":"key"}`, `{"stick":[x,y],"seconds":s}`, `{"look":[dx,dy],"seconds":s}`, `{"record":"name","seconds":s}` (every frame as `name/00001.png`, for a video). Valid keys match `host::Key`: `w`, `a`, `s`, `d`, `up`, `left`, `down`, `right`, `q`, `e`, `space`, `enter`, `shift`, `backtick`, `digit1`..`digit6` (`digit5` HDR, `digit6` auto exposure), `c` (next level camera). `stick: [x, y]` is quantised to `w`/`a`/`s`/`d` outside a `0.25` deadzone.

**Key names** are the exact enumerators of `host::Key` in `host/game.hpp` (case-sensitive):

`w`, `a`, `s`, `d`, `up`, `left`, `down`, `right`, `q`, `e`, `space`, `enter`, `shift`, `backtick`, `digit1`, `digit2`, `digit3`, `digit4`, `digit5`, `digit6`, `c`

## State format and custom game state

After `./dev check` and at every `shot` step, both players write an identical UTF-8 pretty-printed JSON state file (`%.9g` numbers, normalised exponents). In the browser, call `await window.game.snapshot()` to read the same complete object on demand (this differs from the original design brief's `window.game.state()` name because `window.game.state` is already the lifecycle string `"loading" | "playing" | "smoke" | "script" | "done" | "failed"` used by existing browser checks). During ordinary gameplay, state observation stays off at zero cost; calling `await window.game.snapshot()` enables observation for the next rendered frame, captures the full camera, render stats, lights, objects and custom game fields, then turns observation back off.

Read `rendering.temporal` (`single`, `stock`, `shared` or `supersampled`), `rendering.internalSize`, `rendering.imageBytes` (views, histories and shadow maps in memory), `rendering.screenReflections` and `rendering.receiverHistory` for the [last submitted scene view](lighting-motion.md). `rendering.historyFrames` counts frames since the image history last restarted. If it stays 0 in play, [something restarts it every frame](lighting-motion.md#when-it-fails). A loading HUD before the first scene view reports `single` with both dimensions zero. The output `renderSize` stays positive.

### Coordinate conventions

- `objects[*].position` is the model's **foot point** `[x, y, z]` in metres (`+X` right, `+Y` up, `+Z` toward the starting camera).
- Holding `w` moves forward along **`-Z`** (`walkSpeed` = 4 m/s, clamped to `±14` m via `arenaLimit` in the starter `main.cpp`).
- `objects[*].yaw` is in **radians** (`atan2(forward.x, forward.z)`): `0` faces `+Z` (toward the starting camera), `pi` (`3.14159265`) faces `-Z`.
- `objects[*].name` is `"player"` for the player, the pack name for scenery, and the model's pack name (for example `"robot.pack"`) for extra copies created with `Stage::spawn`.
- `scene.objects[*].turn` in `game.json` is in **degrees** (converted to radians at import time).

**State JSON shape (UTF-8):** state files are UTF-8 (contain multilingual HUD text). Player is `"name":"player"`, scenery uses its model name, and extra `stage.spawn(...)` copies also use the model name (e.g. `"robot.pack"`), so count copies via `game` or `objects.length`. HUD text lives in `hud.lines`; custom fields live in `game` (also echoed in `shot --json` as `shots[*].game`):

```json
{
  "frame": 1, "elapsedSeconds": 0.0166667, "quality": "high", "locale": "en-US",
  "rendering": { "cascades": 4, "autoExposure": true, "fog": false, "openSky": "off", "openSkyReason": "", "cloudsComing": false, "weather": { "drops": 0, "sheltered": false, "reason": "" }, "ambientOcclusion": false, "contactShadows": true, "contactLamps": 0, "rayShadows": false, "rayShadowsReason": "", "screenReflections": false, "reflectionTechnique": "off", "reflectionPlane": null, "reflectionProbe": false, "roughFallback": false, "movingMirror": false, "glassFallback": false, "plainLobes": false, "scatterMode": "none", "focusBlur": "none", "bounceLight": "probes", "geometry": "levels", "geometryReason": "No model in the scene has clusters", "culling": "occlusion", "cullingReason": "", "receiverHistory": false, "splitCoverage": false, "solidFallback": false, "radialCoverage": false, "recovering": false, "historyFrames": 119, "textureFormats": "srgb8", "images": { "streaming": 0, "waiting": 0, "failed": 0, "error": "" }, "temporal": "stock", "temporalCoverage": "none", "internalSize": { "width": 1280, "height": 720 }, "upscale": { "active": "Off", "reason": "No fallback needed", "detail": "", "mode": "Off", "technique": "Automatic", "width": 0, "height": 0, "outputWidth": 0, "outputHeight": 0, "heldLastPicture": false }, "imageBytes": 180555776 },
  "renderSize": { "width": 1280, "height": 720 },
  "camera": { "eye": [0, 2.1, 4.2], "direction": [0, -0.285227, -0.95846], "fovY": 0.75, "aspect": 1.77778, "near": 0.05, "far": 120 },
  "stats": { "draws": 7, "triangles": 4216, "opaqueCalls": 7, "opaqueTriangles": 4216, "transparentCalls": 0, "transparentTriangles": 0, "instances": 7 },
  "lights": { "sky": [0.3, 0.45, 0.7], "sun": { "direction": [0.415227, 0.830455, 0.373705], "radiance": [3.4, 3.1, 2.7] }, "localCount": 0 },
  "level": { "name": "yard.level", "models": 5, "placements": 21, "lights": 6, "cameras": 2, "camera": null },
  "objects": [
    { "handle": "0:0", "name": "ground", "model": "ground", "position": [0, 0, 0], "yaw": 0, "scale": [1, 1, 1], "visible": false, "clip": null, "graphState": null },
    { "handle": "1:0", "name": "player", "model": "robot.pack", "position": [0, 0, 0], "yaw": 0.5, "scale": [0.761905, 0.761905, 0.761905], "visible": true, "clip": null, "graphState": "idle" }
  ],
  "hud": { "hostOverlay": true, "problemChannel": true, "lines": ["Hello!", "WASD move"] },
  "game": {}
}
```

### What draws, in `rendering`

**Upscaling** adds `rendering.upscale`: `mode` and `technique` name the request; `active` and `reason` describe what drew in player-facing words, with `detail` for the affected file or setting. `width`, `height`, `outputWidth` and `outputHeight` are pixels. With `heldLastPicture`, those dimensions and `active` describe the retained completed image. An unprepared game reports Off with zero dimensions. For typed capability queries use [Pipeline state](upscaling.md), not these display labels.

**Rendering state** includes the active `temporal` technique (`single`, `stock`, `shared` or `supersampled`) and scene `internalSize`. `imageBytes` counts the views, histories and shadow maps in memory. With `TemporalHistory::surface`, check `temporalCoverage` for `estimated` at one scene sample, `samples` at four and `none` without surface observations. Check `ambientOcclusion`, `screenReflections`, `receiverHistory`, `fog`, `cascades` and `autoExposure` under `rendering` after a scene draw. With mesh widths, `splitCoverage` reports separate pixel halves and `solidFallback` keeps mixed or posed rods on the ordinary depth path. `radialCoverage` selects one weight for fully marked rigid rods. With one sample at 67% and every marked draw on the opaque fallback, expect `stock` at output size. The `recovering` flag marks the sampling cycle after a camera cut. `historyFrames` counts frames since the image history last restarted. If it stays 0, something restarts it every frame. Set `effects.continuousLighting = true` while light changes smoothly.

**Reflections** use one request per pipeline. Check `rendering.reflectionTechnique` for the last submitted view (`off`, `screen` or `planar`) and `rendering.reflectionProbe` for an active local probe. `rendering.reflectionPlane` is the zero-based plane index for `planar` and `null` otherwise. A request for `automatic` reports the selected technique. With `rendering.roughFallback`, broad reflections fade towards the room or sky. Check `movingMirror` for moving solids and `glassFallback` for panes that use the room or sky.

**Skin** reports `rendering.scatterMode` for the last view: `blur` on Medium and High, `edge` on Low or where the blur cannot draw, and `none` when no skin, wax or marble shows. `rendering.plainLobes` is true when skin, glass, cloth, hair and lacquer draw as plain surfaces, which happens only with `--software`. **Focus** reports `rendering.focusBlur`: `layered` while a camera has a `lens.stop`, else `none`. **Bounce light** reports `rendering.bounceLight`: `probes` on Medium and High, `off` on Low. `bounceLight` in [raster.hpp](../examples/starter/template/raster.hpp) turns it off everywhere. **Very detailed static models** and plants draw from clusters. `rendering.geometry` says `clusters` when the renderer can, `levels` when detail levels draw instead and `off` after `set(GAME_VIRTUAL_GEOMETRY OFF)` in `CMakeLists.txt`. `rendering.geometryReason` names what is in the way. A game without such models says `levels`. `rendering.culling` says `occlusion` while objects behind others are left out and `view` otherwise, with `rendering.cullingReason`.

**The open sky** reports `rendering.openSky`, the tier that drew it, with `openSkyReason` when that is not the one you asked for. `cloudsComing` is true while its clouds are still being made. While it draws, `lights.sun` is its sun or moon. **Rain and snow** report `rendering.weather.drops`, 0 on a dry day, and `weather.reason` when they do not draw as drops. Both are off in an unchanged game. [A sky with weather](open-sky.md) turns them on.

**Compressed textures on package:** `./dev`, `check` and `shot` pack fast offline textures; `./dev package` packs compressed UASTC textures (needs Basis cache via `node raysynapse/assets/basis.mjs --fetch` or `RAYSYNAPSE_BASIS_DIR`, else reports `RS-BUILD-BASIS-CACHE`). State JSON reports `rendering.textureFormats`.

### Your own fields

Override `host::Game::state(host::StateWriter&)` in `main.cpp` to add score, health or a goal under `"game"`:

```cpp
void state(host::StateWriter& out) const override {
    out.integer("score", score);
    out.number("health", health);
    out.flag("grounded", grounded);
    out.text("phase", "chase");
    out.vec3("goal", goalPosition);
}
```
