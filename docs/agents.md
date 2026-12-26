# Build a game with an AI agent

Every project created with `./dev new <folder>` ships with structured, non-interactive tooling designed for AI coding agents (Claude Code, Codex, Gemini CLI, Cursor and similar). The [npm creator is planned](distribution.md#distribution-tracker). Every command accepts `--json`, prints one JSON object to stdout, sends human progress logs to stderr only, uses absolute file paths, bounds execution with timeouts and returns a nonzero exit code on failure.

Browser rendering stays **WebGPU-only**. When WebGPU or an adapter is unavailable, `./dev check --web --json` reports `RS-RUN-WEBGPU-UNAVAILABLE` with actionable browser steps before downloading the game payload.

Use `./dev docs recipes --json` for the topic map, `./dev docs load-a-level --json` for the Blender recipe and `./dev docs Pipeline::draw --json` for the draw signature. Start with the [feature matrix](features.md) and [tier edits](choose.md) before changing settings. The digest and recipes work offline. The linked web guides require a connection.

## Generated agent files

Every new game includes three machine- and agent-facing files in its project root:

| File | Purpose |
| --- | --- |
| `AGENTS.md` | Short (< 120 lines) agent instructions: the edit-verify loop, file map, unit/asset rules and where the pinned renderer's docs live on disk |
| `CLAUDE.md` | One-line pointer to `AGENTS.md` for agents that read only `CLAUDE.md` |
| `game.schema.json` | JSON Schema (draft 2020-12) referenced by `$schema` in `game.json`, generated from the importer's own validation table |

None of these files are copied into `dist/windows`, `dist/web` or the shareable ZIP archives written by `./dev package`.

### Keeping agent files current on upgrade

`AGENTS.md` wraps its RaySynapse-maintained section in HTML comment markers:

```markdown
<!-- raysynapse:managed:start -->
...
<!-- raysynapse:managed:end -->
```

Add your own project notes below `<!-- raysynapse:managed:end -->`. When you run `./dev upgrade`, RaySynapse updates only the managed section of `AGENTS.md` and leaves everything outside the markers untouched. `CLAUDE.md` and `game.schema.json` are updated automatically when unmodified from the previous template; if you customised them, `./dev upgrade` keeps your copies and lists them in `templateChanges` and `agentFiles` (`"updated": false`).

## The agent loop

```sh
./dev doctor --json                                 # 1. Check compilers, Emscripten, Slang, Playwright/Chromium and GPU
./dev check --json                                  # 2. Build and run headless verification (add --web, --windows or --all)
./dev shot --input script.json --json               # 3. Play scripted inputs and capture named PNGs + JSON states
./dev compare out/shots/windows/a.png out/shots/windows/b.png --out diff.png --json
./dev package --json                                # 4. Build shareable dist/windows and dist/web
```

In PowerShell substitute `./dev.cmd`. Every problem reported in `problems` has a stable `RS-*` code documented in [Error codes](errors.md), along with `message`, `stage`, `fix`, and `file` / `line` / `column` where known. Output is bounded to at most 20 deduplicated problems (messages capped at 400 characters, total JSON under 16 KB); omitted entries are counted in `dropped` and the complete raw output is written to the absolute `log` path. Unexpected internal or filesystem failures under `--json` always print one JSON object with code `RS-INTERNAL` and a `log` path.

## Path rules and concurrency

- **Relative paths resolve against `cwd`.** Every command (`check --out`, `shot --input`, `shot --out`, `compare A B --out`) resolves relative paths from the current working directory (`process.cwd()`). All paths printed in JSON output are absolute.
- **Per-run outputs and pruning.** When `--out` is omitted, `check` writes to `out/check/run-<timestamp>-<pid>/` and `shot` writes to `out/shots/<target>-<timestamp>-<pid>/`, automatically pruning older auto-created folders to keep the newest 5. Folders passed via `--out` are never pruned. Existing shot outputs in an explicit `--out` directory are deleted before the player starts so stale files are never reported as fresh.
- **Project lock.** `check`, `shot`, `build` and `package` take `out/.dev-check.lock` (recording the active PID). A second concurrent run fails fast with `RS-CLI-BUSY` naming the active PID instead of corrupting Ninja/CMake state. Stale locks from dead processes are recovered automatically.
- **Whole-command timeout and signal cleanup.** `--timeout SEC` (default 300 s; also reported in `timeoutSeconds`) bounds the entire command across build and run stages on both Windows and Chromium. On timeout, RaySynapse kills the player process tree, force-closes Chromium and its static server, frees the port, removes the lock, and prints `RS-RUN-TIMEOUT` with the last frame reached (exit 1). On `SIGINT`, `SIGTERM` or Windows `Ctrl-Break`, RaySynapse runs the same cleanup, prints one JSON object with code `RS-CLI-INTERRUPTED` under `--json`, and exits with code **130**.
- **Pinned locale.** `check` and `shot` pin `--locale en-US` by default (override with `--locale <tag>` or `RAYSYNAPSE_LOCALE`), passing it to both Windows and Chromium and recording `locale` in state JSON. (Note: the starter template's own HUD cycles multilingual greetings every 2 seconds by elapsed time to exercise Unicode fallback fonts.)

## Commands and JSON shapes

All `--json` outputs validate against [`examples/starter/cli-output.schema.json`](../examples/starter/cli-output.schema.json). Whenever `"ok": false` on any command, top-level `"problems"` is always non-empty and carries at least one coded `RS-*` problem. For `./dev check --json`, full per-player lists live under `players.<target>.problems`, and top-level `"problems"` holds one pointer problem per failing player (carrying the first problem's `code`, `file`, `line` and `fix` and pointing to `players.<target>.problems`) plus any comparison diff.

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

For browsing agents, `make site` writes `llms.txt`, `llms-full.txt` (all API digests and recipes concatenated), and a plain Markdown copy (`index.md`) beside every HTML guide.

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

```json
{
  "frame": 121,
  "elapsedSeconds": 2.01667,
  "quality": "high",
  "locale": "en-US",
  "rendering": { "cascades": 4, "autoExposure": true, "ambientOcclusion": true, "contactShadows": true, "rayShadows": false, "rayShadowsReason": "A browser cannot trace rays yet", "screenReflections": false, "reflectionTechnique": "off", "reflectionPlane": null, "reflectionProbe": false, "roughFallback": false, "movingMirror": false, "glassFallback": false, "scatterMode": "none", "focusBlur": "none", "bounceLight": "probes", "geometry": "levels", "geometryReason": "No model in the scene has clusters", "culling": "occlusion", "cullingReason": "", "receiverHistory": false, "splitCoverage": false, "solidFallback": false, "radialCoverage": false, "recovering": false, "historyFrames": 119, "fog": true, "textureFormats": "srgb8", "images": { "streaming": 0, "waiting": 0, "failed": 0, "error": "" }, "temporal": "stock", "temporalCoverage": "none", "internalSize": { "width": 1280, "height": 720 }, "imageBytes": 180555776 },
  "renderSize": { "width": 1280, "height": 720 },
  "camera": {
    "eye": [0, 2.1, -3.8],
    "direction": [0, -0.285227, -0.95846],
    "fovY": 0.75,
    "aspect": 1.77778,
    "near": 0.05,
    "far": 120,
    "why": "follow, priority 0 of 1 offer. First picture"
  },
  "stats": {
    "draws": 7,
    "triangles": 4216,
    "opaqueCalls": 7,
    "opaqueTriangles": 4216,
    "transparentCalls": 0,
    "transparentTriangles": 0,
    "instances": 7
  },
  "lights": {
    "sky": [0.3, 0.45, 0.7],
    "sun": { "direction": [0.415227, 0.830455, 0.373705], "radiance": [3.4, 3.1, 2.7] },
    "localCount": 0
  },
  "objects": [
    { "handle": "0:0", "name": "ground", "model": "ground", "position": [0, 0, 0], "yaw": 0, "scale": [1, 1, 1], "visible": true, "clip": null, "graphState": null },
    { "handle": "1:0", "name": "player", "model": "robot.pack", "position": [0, 0, -8], "yaw": 3.14159, "scale": [0.761905, 0.761905, 0.761905], "visible": true, "clip": null, "graphState": "move" }
  ],
  "hud": { "hostOverlay": true, "problemChannel": true, "lines": ["Hello!", "WASD move"] },
  "game": {}
}
```

To expose your own fields (score, health, level phase, objective position) under `"game"`, override `host::Game::state(host::StateWriter&)` in `main.cpp`:

```cpp
void state(host::StateWriter& out) const override {
    out.integer("score", score);
    out.number("health", health);
    out.flag("grounded", grounded);
    out.text("phase", "chase");
    out.vec3("goal", goalPosition);
}
```

## Using with Claude Code, Codex, Gemini CLI and Cursor

- **Claude Code** reads `CLAUDE.md`, which points directly to `AGENTS.md`.
- **Codex, Gemini CLI, Cursor and other AGENTS-aware tools** read `AGENTS.md` automatically at the project root.
- **Playwright for headless browser checks**: install `playwright-core` and Chromium into `out/tools/playwright` (`npm --prefix out/tools/playwright install --no-save playwright-core && npx --prefix out/tools/playwright playwright-core install chromium`) or set `PLAYWRIGHT_PATH` to an existing `playwright-core` folder matching the installed Chromium build (for example `playwright-core@1.66.0` for `chromium-1259`). `./dev doctor --json` detects installed `ms-playwright/chromium-*` folders and prints exact platform-specific commands.

## Machines without a GPU (Linux containers)

Browser rendering stays **WebGPU-only** everywhere. **Headless `./dev check --web`, `./dev shot --web` and running the game on a machine without a hardware GPU do not work yet.** Chromium's Dawn Vulkan SwiftShader software WebGPU adapter currently loses the graphics device after 3–7 frames (tracked in [docs/roadmap.md#parked-issues](roadmap.md#parked-issues)) and reports `RS-RUN-SOFTWARE-ADAPTER` with `device.lost` `reason` and `message` instead of a shader error.

- **What works without a GPU:** `./dev build --web`, `./dev build --windows` (on Windows), compiling C++23 and Slang shaders, importing models (`game.json` validation), `./dev docs`, `./dev doctor --json`, `./dev compare`, and the portable Node test suite.
- **What needs a hardware GPU:** `./dev check`, `./dev shot`, and running either player.

## Limits

- Browser rendering is WebGPU-only and requires desktop Chromium with a hardware WebGPU adapter. Software WebGPU (Linux SwiftShader) loses the device after a few frames and is not usable yet (see [roadmap.md#parked-issues](roadmap.md#parked-issues)).
- The starter HUD greeting at `y=22` cycles through 6 languages every 2 s by elapsed time (not OS locale), so captures at 2–4 s show `"Γειά σου!"` even when `state.locale` is `"en-US"`.
- Headless browser runs require Playwright (`PLAYWRIGHT_PATH` or installed in `out/tools/playwright` or `node_modules`).
- `./dev check --windows` enables the D3D12 debug layer by default, which requires the Windows Graphics Tools optional feature (`--no-debug` skips it on machines without Graphics Tools).
- Runtime C++ exceptions report the phase (`createGame`, `Game::update`, `Game::draw`, `capture`), frame reached and exception message; exact source file and line are included only when debug symbols provide them, otherwise the message states plainly that the source location is unavailable.
- Frame timings reported by `check` and `shot` are indicative single-run measurements; do not treat them as serial GPU benchmarks while other builds share the GPU.
- `docs/errors.md` and `game.schema.json` cover starter tools and `game.json`; custom CMake targets or third-party tools report generic `RS-BUILD-FAILED` until parsed.
