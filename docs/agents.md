# Build a game with an AI agent

Every project created with `./dev new <folder>` (or `npm create raysynapse <folder>`) ships with structured, non-interactive tooling designed for AI coding agents (Claude Code, Codex, Gemini CLI, Cursor and similar). Every command accepts `--json`, prints one JSON object to stdout, sends human progress logs to stderr only, uses absolute file paths, bounds execution with timeouts and returns a nonzero exit code on failure.

Browser rendering stays **WebGPU-only**. When WebGPU or an adapter is unavailable, `./dev check --web --json` reports `RS-RUN-WEBGPU-UNAVAILABLE` with actionable browser steps before downloading the game payload.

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

In PowerShell substitute `./dev.cmd`. Every problem reported in `problems` has a stable `RS-*` code documented in [Error codes](errors.md), along with `message`, `stage`, `fix`, and `file` / `line` / `column` where known.

## Commands and JSON shapes

All `--json` outputs validate against [`examples/starter/cli-output.schema.json`](../examples/starter/cli-output.schema.json).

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

Plays a deterministic JSON input script at a fixed time step (`1 / fps`, default `60` Hz) without editing C++, saving `<name>.png` and `<name>.json` for every `shot` step.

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
    { "name": "start", "frame": 1, "screenshot": "D:/games/my-game/out/shots/windows/start.png", "state": "D:/games/my-game/out/shots/windows/start.json" },
    { "name": "walked", "frame": 121, "screenshot": "D:/games/my-game/out/shots/windows/walked.png", "state": "D:/games/my-game/out/shots/windows/walked.json" },
    { "name": "copied", "frame": 122, "screenshot": "D:/games/my-game/out/shots/windows/copied.png", "state": "D:/games/my-game/out/shots/windows/copied.json" }
  ],
  "problems": []
}
```

**Precedence with `Game::script`.** Supplying `--input` (or `--script` on Windows / `?script=1` in the browser) overrides `Game::script(unsigned frame)` for that run. Without an external input script (`./dev check`, `--smoke`, `--tour`, `?smoke=N`), the player calls `Game::script(frame)` as before.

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

Checks Node.js, git, the pinned or local renderer, Visual Studio C++ (on Windows), CMake, Ninja, Emscripten, Slang, Playwright + Chromium for headless WebGPU, and the system's graphics adapter. Every item reports `ok`, `found` and `fix`.

```json
{
  "ok": true,
  "command": "doctor",
  "platform": "win32",
  "project": "D:/games/my-game",
  "checks": {
    "node": { "ok": true, "found": "v24.21.0 (C:\\Program Files\\nodejs\\node.exe)", "fix": null },
    "git": { "ok": true, "found": "C:\\Program Files\\Git\\cmd\\git.exe", "fix": null },
    "renderer": { "ok": true, "found": "D:/raysynapse (local via raysynapse.local.json)", "root": "D:/raysynapse", "pinned": false, "revision": "63a1440...", "fix": null },
    "cpp": { "ok": true, "found": "C:\\Program Files\\Microsoft Visual Studio\\...\\cl.exe", "fix": null },
    "cmake": { "ok": true, "found": "C:\\Program Files\\CMake\\bin\\cmake.exe", "fix": null },
    "ninja": { "ok": true, "found": "...\\ninja.exe", "fix": null },
    "emscripten": { "ok": true, "found": "D:/emsdk/upstream/emscripten", "fix": null },
    "slang": { "ok": true, "found": "D:/slang/bin/slangc.exe", "fix": null },
    "browser": { "ok": true, "found": "...\\chrome.exe (via ...)", "fix": null },
    "gpu": { "ok": true, "found": "NVIDIA GeForce RTX 4090", "adapters": ["NVIDIA GeForce RTX 4090"], "fix": null }
  },
  "ready": { "windows": true, "web": true },
  "problems": []
}
```

### Existing commands with `--json`

Every existing command also supports `--json`:

- `./dev new <folder> --json` (and `create-raysynapse <folder> --json`): `{ "ok": true, "command": "new", "project": "...", "title": "...", "renderer": { ... }, "problems": [] }`
- `./dev build [--windows|--web] [--clean] --json`: `{ "ok": true, "command": "build", "target": "windows", "folder": "...", "player": "...", "program": "...", "durationMs": 3100, "problems": [] }`
- `./dev package [--windows|--web] [--pinned] --json`: `{ "ok": true, "command": "package", "title": "...", "outputs": { "windows": { "folder": "...", "program": "...", "archive": "...", "bytes": 123456, "unlistedNotices": [] } }, "problems": [] }`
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
| `wait` | `"wait": 0.5` (seconds) or `"wait": 0, "frames": 30` | Advances frames with no input |
| `stick` | `"stick": [x, y]` (`-1..1`, `x` right, `y` forward), plus `"seconds"` or `"frames"` | Virtual thumbstick mapped to `w`/`a`/`s`/`d` outside a 0.25 deadzone |
| `look` / `pointer` | `"look": [dx, dy]` (radians, right and up positive), optional `"seconds"` / `"frames"` (default 1 frame) | Spreads a pointer drag evenly across the step's frames |
| `shot` | `"shot": "name"` (letters, digits, `.`, `_`, `-`; unique) | Captures `<out>/<name>.png` and `<out>/<name>.json` at the current frame (draws 1 idle frame if first) |

**Key names** are the exact enumerators of `host::Key` in `host/game.hpp` (case-sensitive):

`w`, `a`, `s`, `d`, `up`, `left`, `down`, `right`, `q`, `e`, `space`, `enter`, `shift`, `backtick`, `digit1`, `digit2`, `digit3`, `digit4`

## State format and custom game state

After `./dev check` and at every `shot` step, the player writes a JSON state file. The browser player exposes the identical object on demand via `window.game.snapshot()` (leaving `window.game.state` as the lifecycle string `"loading" | "playing" | "smoke" | "script" | "done" | "failed"` for compatibility with existing checks). During ordinary gameplay, state observation stays off and costs nothing.

```json
{
  "frame": 121,
  "elapsedSeconds": 2.01667,
  "quality": "high",
  "renderSize": { "width": 1280, "height": 720 },
  "camera": {
    "eye": [0, 2.1, -3.8],
    "direction": [0, -0.285227, -0.95846],
    "fovY": 0.75,
    "aspect": 1.77778,
    "near": 0.05,
    "far": 120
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
- **Playwright for headless browser checks**: install `playwright-core` and Chromium (`npx playwright-core install chromium`) or point `PLAYWRIGHT_PATH` to an existing Playwright installation so `./dev check --web` and `./dev shot --web` can drive Chromium with WebGPU.

## Limits

- Browser verification requires desktop Chromium with hardware WebGPU; there is no WebGL fallback.
- Headless browser runs require Playwright (`PLAYWRIGHT_PATH` or installed in `node_modules`).
- `./dev check --windows` enables the D3D12 debug layer by default, which requires the Windows Graphics Tools optional feature (`--no-debug` skips it on machines without Graphics Tools).
- Frame timings reported by `check` and `shot` are indicative single-run measurements; do not treat them as serial GPU benchmarks while other builds share the GPU.
- `docs/errors.md` and `game.schema.json` cover starter tools and `game.json`; custom CMake targets or third-party tools report generic `RS-BUILD-FAILED` until parsed.
