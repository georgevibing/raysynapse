<!-- raysynapse:managed:start -->
# Agent instructions

This is a **RaySynapse** C++23 real-time 3D game that builds for Windows Direct3D 12 and browser WebGPU from the same C++ code, glTF models and Slang shaders. Browser rendering is **WebGPU-only**.

## The edit-verify loop

Always use `--json` so stdout is a single JSON object (human logs go to stderr, exit code 0 on pass, nonzero on failure):

1. Check tools once if anything fails at setup: `./dev doctor --json` (PowerShell: `./dev.cmd doctor --json`). `readyPlayers` lists ready targets; `ok` is `true` when the default player is ready.
2. Edit game code, assets, shaders or [game.json](game.json).
3. Verify build, import and headless run: `./dev check --json` (add `--web`, `--windows` or `--all`).
4. If `ok` is `false`, fix each item in `problems` using `code`, `file`, `line` and `fix` (at most 20 problems are printed; full output is in `log`).
5. Inspect the saved PNG (`players.<target>.screenshot`) and UTF-8 JSON state (`players.<target>.state`).
6. Test gameplay input sequences without editing C++ (`--windows` or `--web`; defaults to Windows on Windows, web elsewhere; `shot --json` includes each capture's `shots[*].game` block):
   `./dev shot --input '[{"shot":"start"},{"hold":"w","seconds":2},{"shot":"moved"},{"press":"space"},{"shot":"copied"}]' --json`
7. Compare frames quantitatively: `./dev compare a.png b.png --out diff.png --json`. Compare speed: `./dev measure --keep before`, change the game, then `./dev measure --against before --json`.
8. Package when ready to share: `./dev package --json`.

Long-running commands (`./dev --json`, `./dev serve --json`) print one JSON `"event":"ready"` line with `url`, `port`, `pid` and `stop`, then keep running until stopped via `SIGINT`/`SIGTERM` (or `taskkill /PID <pid> /T /F` on Windows). In a live browser page call `await window.game.snapshot()` to capture a complete state snapshot on the next frame.

## File map

- Run `./dev docs recipes` for the topic map and `./dev docs load-a-level` for level code. Check [tier edits](https://raysynapse.com/docs/choose/) and [feature costs and restrictions](https://raysynapse.com/docs/features/) before combining options.

**Edit these:**
- [main.cpp](main.cpp) — game rules, camera, lighting and `Game::state(host::StateWriter&)` for custom state assertions. [actions.hpp](actions.hpp) — what the player can do (`enum class Do`), with keys, gamepad buttons and touch. Ask `player.pressed(Do::jump)` or `player.stick(Do::move)`. See `docs/input.md` in the renderer. `host::settings()` keeps what the player chose and `host::saveOptions()` starts a `save::Store`: `docs/saving.md`.
- [game.json](game.json) — player model, animation actions, sky, sun, scenery placement, material overrides and HUD text (validated strictly against [game.schema.json](game.schema.json)).
- [moves.hpp](moves.hpp) — player animation graph (blend spaces, transitions, look-at).
- [raster.hpp](raster.hpp) — prepared quality profiles, keys 4 to 6, light, frame effects and sun shadow cascades (`cascades`, `pageSize`, `sunDistance`, `sunReach`), automatic exposure (`autoExposure`), volumetric fog (`fogTile`, `fogExtinction`, off by default), rebuilt detail at Medium and High (`detail`, `history`, off with `Scale::off`), reflections on glossy surfaces at High (`reflections`, off with `false`), shadow map size and bloom. [skies.hpp](skies.hpp) — fifteen skies with their weather and a blend between any two, not in use until `main.cpp` includes it. See `docs/open-sky.md`.
- `models/` — `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz` files (player and scenery), with their pictures beside them. Export walks in place; apply transforms in Blender.
- `levels/` — `.glb` levels laid out in Blender; `"level"` in [game.json](game.json) picks one. Custom property `spawn` = `player` marks the start. See `docs/levels.md` in the renderer.
- `shaders/` — Slang surface shaders (list names in `CMakeLists.txt` and `Quality::shaders`).
- `fonts/` — TTF fonts for HUD text. `sounds/` — `.wav`, `.ogg` or `.mp3` files: `sounds.play("jump")` plays `sounds/jump.wav`. See `docs/sound.md` in the renderer.
- [CMakeLists.txt](CMakeLists.txt) — `GAME_ACTIONS`, extra C++ sources and `engine_stage_material(...)`.

**Leave alone (managed by RaySynapse):**
- `host/` — Windows and WebGPU platform entry points, state/script runners and resolution/touch policy.
- `.raysynapse/` — cached pinned renderer checkout (never edit files here; change version only via `./dev upgrade`).
- [game.schema.json](game.schema.json) — generated JSON Schema for [game.json](game.json).
- `out/` and `dist/` — generated build and package outputs (git-ignored).

## Rules that prevent common mistakes

- **Coordinates and units:** metres, seconds and radians in C++ (`heading`, `fovY`, `look`). `objects[*].position` is the model's foot point `[x, y, z]` in metres (`+X` right, `+Y` up, `+Z` toward the starting camera). Holding `w` moves forward toward `-Z`; `yaw` is in radians with `0` facing `+Z` (`pi` faces `-Z`). Exception: `scene.objects[*].turn` in [game.json](game.json) is in **degrees**.
- **Relative CLI paths:** `--input`, `--out` and `compare` arguments always resolve relative to the current working directory (`cwd`).
- **One build/check at a time:** concurrent `./dev check`, `shot` or `build` in one project fails fast with `RS-CLI-BUSY` naming the running PID; wait for it before rerunning.
- **`game.json` is strict:** unknown keys or explicit `null` values stop the build. Read [game.schema.json](game.schema.json) before editing.
- **Models live in `models/`:** reference them by bare filename (e.g. `"robot.glb"`), case-sensitively. Never include `models/` in `game.json` values.
- **Actions match `GAME_ACTIONS`:** every action listed in `GAME_ACTIONS` in [CMakeLists.txt](CMakeLists.txt) must exist under `player.actions` in [game.json](game.json) for animated models.
- **Custom state for assertions:** override `void state(host::StateWriter& out) const override` in [main.cpp](main.cpp) to add fields (score, health, mode) under `"game"` in state JSON. The starter reports `game.sound` there: `status`, the `reason`, how many copies are `playing`, and `problems` with the name of each file that did not play. `blocked` means that the browser waits for the first click, tap or key press. Scripted runs play at volume 0, with the same counts.
- **Starter HUD layout and greeting cycle:** `host::Overlay` draws the greeting at `y=22` (cycles 6 languages every 2 s by elapsed time, not OS locale: `Hello!`, `Γειά σου!`, `Привет!`, `こんにちは`, `你好`, `안녕하세요`), `game.json` lines at `y=84..114`, status at `y=142..166`, animation errors at `y=500` and `./dev` reload `problem` at `y=560`. Queue custom HUD items via `hud.text(...)` (safe band `y=195..460` for text up to 32 px, `Overlay::safeTop..safeBottom`), `hud.rect(...)`, `hud.sprite(...)` or `hud.append(...)` rather than calling `pipeline->setHud(...)` directly.
- **Input script steps (`./dev shot --input`):** fixed `60` Hz step by default (`1/fps` s/frame; starter `walkSpeed` = `4` m/s, `arenaLimit` = `±14` m in `main.cpp`; defaults to `--windows` on Windows, `--web` elsewhere). JSON array of `{"shot":"name"}`, `{"wait":s}` (or `{"wait":true,"frames":n}`), `{"hold":"key","seconds":s}` (`"frames":n`), `{"press":"key"}`, `{"stick":[x,y],"seconds":s}`, `{"look":[dx,dy],"seconds":s}`, `{"record":"name","seconds":s}` (every frame as `name/00001.png`, for a video). Valid keys match `host::Key`: `w`, `a`, `s`, `d`, `up`, `left`, `down`, `right`, `q`, `e`, `space`, `enter`, `shift`, `backtick`, `digit1`..`digit6` (`digit5` HDR, `digit6` auto exposure), `c` (next level camera). `stick: [x, y]` is quantised to `w`/`a`/`s`/`d` outside a `0.25` deadzone.
- **State JSON shape (UTF-8):** state files are UTF-8 (contain multilingual HUD text). Player is `"name":"player"`, scenery uses its model name, and extra `stage.spawn(...)` copies also use the model name (e.g. `"robot.pack"`), so count copies via `game` or `objects.length`. HUD text lives in `hud.lines`; custom fields live in `game` (also echoed in `shot --json` as `shots[*].game`):
```json
{
  "frame": 1, "elapsedSeconds": 0.0166667, "quality": "high", "locale": "en-US",
  "rendering": { "cascades": 4, "autoExposure": true, "fog": false, "ambientOcclusion": false, "contactShadows": true, "contactLamps": 0, "rayShadows": false, "rayShadowsReason": "", "screenReflections": false, "reflectionTechnique": "off", "reflectionPlane": null, "reflectionProbe": false, "roughFallback": false, "movingMirror": false, "glassFallback": false, "scatterMode": "none", "focusBlur": "none", "bounceLight": "probes", "geometry": "levels", "geometryReason": "No model in the scene has clusters", "culling": "occlusion", "cullingReason": "", "receiverHistory": false, "splitCoverage": false, "solidFallback": false, "radialCoverage": false, "recovering": false, "historyFrames": 119, "textureFormats": "srgb8", "images": { "streaming": 0, "waiting": 0, "failed": 0, "error": "" }, "temporal": "stock", "temporalCoverage": "none", "internalSize": { "width": 1280, "height": 720 }, "imageBytes": 180555776 },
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
- **Compressed textures on package:** `./dev`, `check` and `shot` pack fast offline textures; `./dev package` packs compressed UASTC textures (needs Basis cache via `node engine/assets/basis.mjs --fetch` or `RAYSYNAPSE_BASIS_DIR`, else reports `RS-BUILD-BASIS-CACHE`). State JSON reports `rendering.textureFormats`.
- **Rendering state** includes the active `temporal` technique (`single`, `stock`, `shared` or `supersampled`) and scene `internalSize`. `imageBytes` counts the views, histories and shadow maps in memory. With `TemporalHistory::surface`, check `temporalCoverage` for `estimated` at one scene sample, `samples` at four and `none` without surface observations. Check `ambientOcclusion`, `screenReflections`, `receiverHistory`, `fog`, `cascades` and `autoExposure` under `rendering` after a scene draw. With mesh widths, `splitCoverage` reports separate pixel halves and `solidFallback` keeps mixed or posed rods on the ordinary depth path. `radialCoverage` selects one weight for fully marked rigid rods. With one sample at 67% and every marked draw on the opaque fallback, expect `stock` at output size. The `recovering` flag marks the sampling cycle after a camera cut. `historyFrames` counts frames since the image history last restarted. If it stays 0, something restarts it every frame. Set `effects.continuousLighting = true` while light changes smoothly.
- **Reflections** use one request per pipeline. Check `rendering.reflectionTechnique` for the last submitted view (`off`, `screen` or `planar`) and `rendering.reflectionProbe` for an active local probe. `rendering.reflectionPlane` is the zero-based plane index for `planar` and `null` otherwise. A request for `automatic` reports the selected technique. With `rendering.roughFallback`, broad reflections fade towards the room or sky. Check `movingMirror` for moving solids and `glassFallback` for panes that use the room or sky.
- **Skin** reports `rendering.scatterMode` for the last view: `blur` on Medium and High, `edge` on Low or where the blur cannot draw, and `none` when no skin, wax or marble shows. **Focus** reports `rendering.focusBlur`: `layered` while a camera has a `lens.stop`, else `none`. **Bounce light** reports `rendering.bounceLight`: `probes` on Medium and High, `off` on Low. `bounceLight` in [raster.hpp](raster.hpp) turns it off everywhere. **Very detailed static models** and plants draw from clusters. `rendering.geometry` says `clusters` when the renderer can, `levels` when detail levels draw instead and `off` after `set(GAME_VIRTUAL_GEOMETRY OFF)` in `CMakeLists.txt`. `rendering.geometryReason` names what is in the way. A game without such models says `levels`. `rendering.culling` says `occlusion` while objects behind others are left out and `view` otherwise, with `rendering.cullingReason`.
- **No-GPU machines (Linux containers):** `./dev check`, `./dev shot` and running the player do not work yet without a hardware GPU (software WebGPU loses the device after 3–7 frames and reports `RS-RUN-SOFTWARE-ADAPTER`; see `docs/roadmap.md#parked-issues`). Without a GPU you can still run `./dev build`, shader compilation, `./dev doctor`, `./dev docs` and Node tests.
- **Never edit the pinned renderer:** run `./dev doctor --json` and check `checks.renderer.root` for where the renderer lives on disk.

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

**Check the digest before calling a function; if it is not there, it does not exist.**
Query the offline pinned digest and recipes in `.raysynapse/api/` and `.raysynapse/recipes/` without network access:
`./dev docs` (index), `./dev docs <module>`, `./dev docs <recipe>`, `./dev docs <symbol>` (add `--json` for JSON).

**API modules (`.raysynapse/api/`):**
- `host` — `Game`, `Input`, `World`, `Model`, `FreeFlight`, `OutputSwitch`, `Overlay`, `StateWriter`, `raster::*`, `Moves`
- `stage` — `Stage::load`, `spawn`, `move`, `tint`, `glow`, `opacity`, `retexture`, `play`, `update`, `sync`, `unload`, `Budget`
- `pipeline` — `Pipeline`, `Quality`, `Effects`, `Finish`, `setSunCascades`, `Exposure`, `Output`, `setOutput`, `setLights`, `setTargets`
- `volumes` — `Volume`, `VolumeSource`, `VolumeSolid`, `VolumeMover`, `FlameLook`, `SmokeLook`, `VolumeSparks`, `VolumeState` for `setVolumes`
- `device` — `Device`, `Config`, `Lighting`, `TextureStats`, `prepareSceneTextures`, `Hud`, `RenderTarget`, `FrameStats`
- `render` — `Perspective`, `Ray`, `Scene`, `Material`, `ViewInput`, `Format`, `CompressionSupport`, `MeshBuilder`, `raycast`
- `cameras` — `camera::Director`, `Orbit`, `Subject`, `Fly`, `State`, `Lens`, `look()`, `from()`, `Film`, `Shot`, `Key`, `Rail` · `input` — `input::Actions`, `Action`, `State::pressed`, `stick`, `look`, `Devices`, `Settings`, `Key`, `Mouse`, `Pad`, `Touch`, `chord`, `prompt`, `rumble`
- `lights` — `lights::Light`, `shadows::Options`, `shadows::sunSplits`, `materials::Environment`, `bakeEnvironment`
- `animation` — `Rig`, `Player`, `Graph`, `Animator` (blend spaces, transitions, IK, look-at, root motion), `attachment()`
- `text` — `Fonts`, `Style`, `Layout`, `text::draw` · `sound` — `sound::Mixer`, `Voice`, `Group`, `Play` · `assets` — `loadScene`, `CancelScope`, background `Stream<T>`, `Source`, `sceneDecoder`
- `gameplay` — fixed-topology pooled `game::World`, `game::Style`, BVH `game::Picker` · `debug` — `render::Profiler`, `Zone`, `ProfilePanel`, `DebugDraw` · `save` — `save::Store`, `Parts`, `Facts`, `Settings`, `Fields`, `Value`, `changes` · `navigation` — `navigation::Map`, `Crowd`, `Path`, `LevelGround`, `meshOf`

**Compiled recipes (`.raysynapse/recipes/` — fetch any with `./dev docs <name>`):**
- Scene & animation: `place-a-model`, `pickup`, `move-each-frame`, `play-and-blend-clips`, `animation-graph`, `attach-to-hand`, `load-unload-level`, `load-a-level`, `drop-and-hear`, `walk-the-level`, `fall-and-rise`, `drive-a-car`, `break-a-wall`, `guards-and-chase`, `people-with-errands`, `lift-between-floors`, `world-in-parts`, `birds-over-a-town`, `float-and-swim`, `rewind-time`
- Lighting & materials: `add-and-move-light`, `campfire`, `day-and-night`, `custom-surface-shader`, `leave-marks`, `change-material-runtime`, `car-paint`, `skin`, `eyes`, `hair`, `sun-shadow-cascades`, `automatic-exposure`, `hdr-display`, `compressed-textures`
- HUD, input, cameras & sound: `text-and-counter`, `write-in-any-script`, `picture-on-screen`, `input-key-pad-touch`, `choose-controls`, `settings-that-stay`, `save-and-continue`, `pick-under-pointer`, `second-camera-monitor`, `follow-camera`, `keep-everyone-in-view`, `cutscene`, `film-from-blender`, `change-quality-slow-device`, `loading-state`, `find-slow-frames`, `tune-while-playing`, `report-error-to-player`, `save-screenshot`, `play-a-sound`, `place-a-sound`, `duck-the-music`, `many-shots`, `echo-and-walls`, `music-with-danger`, `steps-and-engine`, `show-the-sounds`
<!-- raysynapse:digest:end -->
<!-- raysynapse:managed:end -->

## Project notes

Add your own game rules, conventions and design notes below this line.
`./dev upgrade` updates only the managed section between `raysynapse:managed:start` and `raysynapse:managed:end` and leaves everything below untouched.
