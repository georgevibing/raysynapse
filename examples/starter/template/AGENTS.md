<!-- raysynapse:managed:start -->
# Agent instructions

This is a **RaySynapse** C++23 real-time 3D game that builds for Windows Direct3D 12 and browser WebGPU from the same C++ code, glTF models and Slang shaders. Browser rendering is **WebGPU-only** (never add WebGL).

## The edit-verify loop

Always use `--json` so stdout is a single JSON object (human logs go to stderr, exit code 0 on pass, nonzero on failure):

1. Check tools once if anything fails at setup: `./dev doctor --json` (PowerShell: `./dev.cmd doctor --json`).
2. Edit game code, assets, shaders or [game.json](game.json).
3. Verify build, import and headless run: `./dev check --json` (add `--web`, `--windows` or `--all`).
4. If `ok` is `false`, fix each item in `problems` using `code`, `file`, `line` and `fix`.
5. Inspect the saved PNG (`players.<target>.screenshot`) and JSON state (`players.<target>.state`).
6. Test gameplay input sequences without editing C++:
   `./dev shot --input '[{"shot":"start"},{"hold":"w","seconds":2},{"shot":"moved"},{"press":"space"},{"shot":"copied"}]' --json`
7. Compare frames quantitatively: `./dev compare a.png b.png --out diff.png --json`.
8. Package when ready to share: `./dev package --json`.

Long-running commands (`./dev --json`, `./dev serve --json`) print one JSON `"event":"ready"` line with `url`, `port`, `pid` and `stop`, then keep running until stopped via `SIGINT`/`SIGTERM` (or `taskkill /PID <pid> /T /F` on Windows).

## File map

**Edit these:**
- [main.cpp](main.cpp) — game rules, camera, lighting, input handling and `Game::state(host::StateWriter&)` for custom state assertions.
- [game.json](game.json) — player model, animation actions, sky, sun, scenery placement, material overrides and HUD text (validated strictly against [game.schema.json](game.schema.json)).
- [moves.hpp](moves.hpp) — player animation graph (blend spaces, transitions, look-at).
- [raster.hpp](raster.hpp) — quality preset shadow resolution and bloom settings.
- `models/` — `.glb` files (player and scenery). Export walks in place; apply transforms in Blender.
- `shaders/` — Slang surface shaders (list names in `CMakeLists.txt` and `Quality::shaders`).
- `fonts/` — TTF fonts for HUD text.
- [CMakeLists.txt](CMakeLists.txt) — `GAME_ACTIONS`, extra C++ sources and `engine_stage_material(...)`.

**Leave alone (managed by RaySynapse):**
- `host/` — Windows and WebGPU platform entry points, state/script runners and resolution/touch policy.
- `.raysynapse/` — cached pinned renderer checkout (never edit files here; change version only via `./dev upgrade`).
- [game.schema.json](game.schema.json) — generated JSON Schema for [game.json](game.json).
- `out/` and `dist/` — generated build and package outputs (git-ignored).

## Rules that prevent common mistakes

- **Units:** metres, seconds and radians in C++ (`heading`, `fovY`, `look`). Exception: `scene.objects[*].turn` in [game.json](game.json) is in **degrees**.
- **`game.json` is strict:** unknown or misspelt keys stop the build. Read [game.schema.json](game.schema.json) before editing.
- **Models live in `models/`:** reference them by bare filename (e.g. `"robot.glb"`), case-sensitively. Never include `models/` in `game.json` values.
- **Actions match `GAME_ACTIONS`:** every action listed in `GAME_ACTIONS` in [CMakeLists.txt](CMakeLists.txt) must exist under `player.actions` in [game.json](game.json) for animated models.
- **Custom state for assertions:** override `void state(host::StateWriter& out) const override` in [main.cpp](main.cpp) to add fields (score, health, mode) under `"game"` in state JSON.
- **Input script keys:** valid key names for `./dev shot` are the exact `host::Key` names in `host/game.hpp`: `w`, `a`, `s`, `d`, `up`, `left`, `down`, `right`, `q`, `e`, `space`, `enter`, `shift`, `backtick`, `digit1`, `digit2`, `digit3`, `digit4`.
- **Never edit the pinned renderer:** run `./dev doctor --json` and check `checks.renderer.root` for where the renderer lives on disk.
- **Missing tools:** run `./dev doctor --json` and follow each item's `fix`.

## Renderer documentation on disk

Find the active renderer root in `checks.renderer.root` from `./dev doctor --json` (either `.raysynapse/renderer-<rev>/` when pinned, or the local checkout in `raysynapse.local.json`). Key guides inside `<renderer-root>/docs/`:
- `docs/agents.md` — agent CLI commands, JSON schemas, input scripts and state snapshots
- `docs/errors.md` — every `RS-*` problem code, cause and fix
- `docs/game-api.md` — rendering paths and feature compatibility table
- `docs/stage.md` — `Stage` runtime model loading, spawning, tinting, skinning and budgets
- `docs/animation-graph.md` — blend spaces, transitions, layers, markers and IK
- `docs/shaders.md` — writing Slang surface shaders

<!-- raysynapse:digest:start -->
## API digest and recipes

*Reserved for the generated API digest and recipe index arriving in a follow-up RaySynapse release. Until then, consult the `<renderer-root>/docs/` guides listed above.*
<!-- raysynapse:digest:end -->
<!-- raysynapse:managed:end -->

## Project notes

Add your own game rules, conventions and design notes below this line.
`./dev upgrade` updates only the managed section between `raysynapse:managed:start` and `raysynapse:managed:end` and leaves everything below untouched.
