<!-- raysynapse:managed:start -->
# Agent instructions

This is a **RaySynapse** C++23 real-time 3D game that builds for Windows Direct3D 12 and browser WebGPU from the same C++ code, glTF models and Slang shaders. Browser rendering is **WebGPU-only**. The renderer changes often, so trust `./dev docs` over what you remember.

## The loop

1. Before you design a scene read `docs/look.md` in the folder that `./dev doctor --json` names as `checks.renderer.root`. It is one page: one sentence first, one main light, shapes before effects.
2. Ask before you guess: `./dev docs recipes`, `./dev docs load-a-level`, `./dev docs Pipeline::draw`. It is short and works offline.
3. Edit code, assets, shaders or [game.json](game.json), then verify: `./dev check --json` (add `--web`, `--windows` or `--all`). It builds, imports, plays and takes a picture.
4. If `ok` is `false`, fix each item in `problems` by its `file`, `line` and `fix`. The full output is in `log`.
5. **Look at the picture** in `players.<target>.screenshot`. `light` has its brightness in numbers and `hints` what looks wrong. Name the worst thing, fix it and take the same picture again.
6. Play it without editing C++:
   `./dev shot --input '[{"shot":"start"},{"hold":"w","seconds":2},{"shot":"moved"},{"press":"space"},{"shot":"copied"}]' --json`
   Each capture has a PNG, a state file with the place of everything, and your own fields in `shots[*].game`.
7. `./dev compare a.png b.png --out diff.png --json` compares two pictures. `./dev measure --keep before`, a change, then `./dev measure --against before --json` compares speed.
8. `./dev package --json` writes what you can share.

`--json` prints one object on stdout, logs go to stderr, and the exit code is not 0 on failure. `./dev doctor --json` says which tools are missing. In PowerShell write `./dev.cmd`. `./dev --json` and `./dev serve --json` keep running: they print a line with `url`, `pid` and `stop`.

## Files

**Edit these:**
- [main.cpp](main.cpp): rules, camera, light, and `Game::state(host::StateWriter&)` for your own state. [actions.hpp](actions.hpp): what the player can do (`enum class Do`). Ask `player.pressed(Do::jump)` or `player.stick(Do::move)`. `host::settings()` keeps what the player chose, and `host::saveOptions()` starts a `save::Store`.
- [game.json](game.json): player model, actions, sky, sun, scenery, materials and HUD text. Unknown keys stop the build, so read [game.schema.json](game.schema.json) first.
- [moves.hpp](moves.hpp): the animation graph. [raster.hpp](raster.hpp): quality profiles, light, effects, sun shadows (`cascades`, `sunDistance`), `autoExposure`, `bounceLight`, `fogTile`, `reflections` and bloom.
- [skies.hpp](skies.hpp): seventeen skies with their weather, and a blend between any two. Nothing uses it until `main.cpp` includes it. See `docs/open-sky.md`.
- `models/`: `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz`, named without the folder in `game.json`. `levels/`: `.glb` levels from Blender, picked by `"level"`. `shaders/`, `fonts/`, `sounds/`: `sounds.play("jump")` plays `sounds/jump.wav`.
- [CMakeLists.txt](CMakeLists.txt): `GAME_ACTIONS`, more C++ sources and `raysynapse_stage_material(...)`.

**Leave alone:** `host/`, `.raysynapse/`, [game.schema.json](game.schema.json), `out/` and `dist/`.

## What you cannot guess

- **Units.** Metres, seconds, radians, linear colours. `+X` right, `+Y` up, `+Z` towards the starting camera. `w` walks to `-Z`. `yaw` 0 faces `+Z`. Only `scene.objects[*].turn` in [game.json](game.json) is in **degrees**.
- **`position` is the foot point** `[x, y, z]` of a model.
- **Every action in `GAME_ACTIONS`** also needs an entry in `player.actions` of [game.json](game.json).
- **Paths** after `--input`, `--out` and `compare` start at the folder you are in.
- **One build at a time.** A second one fails with `RS-CLI-BUSY`.
- **HUD.** The starter draws a greeting at `y=22` that changes language every 2 s, its own lines down to `y=166`, errors at `y=500` and reload problems at `y=560`. Put yours at `y=195..460` for text up to 32 px, with `hud.text(...)`, `hud.rect(...)` or `hud.sprite(...)`. Do not call `pipeline->setHud(...)`.
- **`shot`** plays at a fixed `60` Hz and defaults to `--windows` on Windows, `--web` elsewhere. The starter has `walkSpeed` = `4` m/s and `arenaLimit` = `±14` m in `main.cpp`.
- **What draws can differ from what you asked for.** `rendering` in the state names the active technique and the reason.
- **Without a graphics card** `check`, `shot` and the player do not work yet (`RS-RUN-SOFTWARE-ADAPTER`). `build`, `doctor`, `docs` and the shader compiler do.

## Guides on disk

Never edit the folder of the renderer. In its `docs/`: `look.md` (a good picture), `agent-json.md` (every answer, input step and state field), `errors.md` (`RS-*` codes), `choose.md` (lines to change for each option), `features.md` (cost and limits), `stage.md`, `levels.md`, `input.md`, `sound.md`, `saving.md`, `animation-graph.md` and `shaders.md`. The same guides are at https://raysynapse.com/docs/.

<!-- raysynapse:digest:start -->
## API digest and recipes

**Check the digest before calling a function; if it is not there, it does not exist.**
Query the offline pinned digest and recipes in `.raysynapse/api/` and `.raysynapse/recipes/` without network access:
`./dev docs` (index), `./dev docs <module>`, `./dev docs <recipe>`, `./dev docs <symbol>` (add `--json` for JSON).

**API modules (`.raysynapse/api/`):**
- `host` — `Game`, `Input`, `World`, `Model`, `FreeFlight`, `OutputSwitch`, `Overlay`, `StateWriter`, `raster::*`, `Moves`
- `stage` — `Stage::load`, `spawn`, `move`, `tint`, `glow`, `opacity`, `retexture`, `play`, `update`, `sync`, `unload`, `Budget`
- `pipeline` — `Pipeline`, `Quality`, `Effects`, `Finish`, `setSunCascades`, `Exposure`, `Output`, `setOutput`, `setLights`, `setTargets`
- `upscaling` — `Upscale`, `UpscaleSupport`, `UpscaleState`, `Pipeline::setUpscale`, `upscaleState`
- `volumes` — `Volume`, `VolumeSource`, `VolumeSolid`, `VolumeMover`, `FlameLook`, `SmokeLook`, `VolumeSparks`, `VolumeState` for `setVolumes`
- `device` — `Device`, `Config`, `Lighting`, `TextureStats`, `prepareSceneTextures`, `Hud`, `RenderTarget`, `FrameStats`
- `render` — `Perspective`, `Ray`, `Scene`, `Material`, `ViewInput`, `Format`, `CompressionSupport`, `MeshBuilder`, `raycast`
- `cameras` — `camera::Director`, `Orbit`, `Subject`, `Fly`, `State`, `Lens`, `look()`, `from()`, `Film`, `Shot`, `Key`, `Rail` · `input` — `input::Actions`, `Action`, `State::pressed`, `stick`, `look`, `Devices`, `Settings`, `Key`, `Mouse`, `Pad`, `Touch`, `chord`, `prompt`, `rumble`
- `lights` — `lights::Light`, `shadows::Options`, `shadows::sunSplits`, `materials::Environment`, `bakeEnvironment`
- `physics` — `physics::World`, `Body`, `Shape`, `box`, `Contact`, `Joint`, `Layers`, `LevelBodies` · `characters` — `physics::Character`, `Ragdoll`, `Vehicle`, `Breakables`, `Water` · `diffuse-light` — `DiffuseLight`, `LightPoints`, `AmbientOcclusion`
- `animation` — `Rig`, `Player`, `Graph`, `Animator` (blend spaces, transitions, IK, look-at, root motion), `attachment()`
- `text` — `Fonts`, `Style`, `Layout`, `text::draw` · `sound` — `sound::Mixer`, `Voice`, `Group`, `Play` · `assets` — `loadScene`, `CancelScope`, background `Stream<T>`, `Source`, `sceneDecoder`
- `gameplay` — fixed-topology pooled `game::World`, `game::Style`, BVH `game::Picker` · `debug` — `render::Profiler`, `Zone`, `ProfilePanel`, `DebugDraw` · `save` — `save::Store`, `Parts`, `Facts`, `Settings`, `Fields`, `Value`, `changes` · `navigation` — `navigation::Map`, `Crowd`, `Path`, `LevelGround`, `meshOf`

**Compiled recipes (`.raysynapse/recipes/` — fetch any with `./dev docs <name>`):**
- Scene & animation: `place-a-model`, `pickup`, `move-each-frame`, `play-and-blend-clips`, `animation-graph`, `attach-to-hand`, `living-face`, `talk-to-the-player`, `swing-a-ponytail`, `load-unload-level`, `load-a-level`, `drop-and-hear`, `walk-the-level`, `fall-and-rise`, `drive-a-car`, `break-a-wall`, `guards-and-chase`, `people-with-errands`, `lift-between-floors`, `world-in-parts`, `birds-over-a-town`, `float-and-swim`, `rewind-time`
- Lighting & materials: `add-and-move-light`, `campfire`, `day-and-night`, `custom-surface-shader`, `clear-water`, `leave-marks`, `change-material-runtime`, `car-paint`, `skin`, `eyes`, `hair`, `sun-shadow-cascades`, `automatic-exposure`, `hdr-display`, `upscaling`, `compressed-textures`
- HUD, input, cameras & sound: `text-and-counter`, `write-in-any-script`, `picture-on-screen`, `input-key-pad-touch`, `choose-controls`, `settings-that-stay`, `save-and-continue`, `pick-under-pointer`, `second-camera-monitor`, `follow-camera`, `keep-everyone-in-view`, `cutscene`, `film-from-blender`, `change-quality-slow-device`, `loading-state`, `find-slow-frames`, `tune-while-playing`, `report-error-to-player`, `save-screenshot`, `play-a-sound`, `place-a-sound`, `duck-the-music`, `many-shots`, `echo-and-walls`, `music-with-danger`, `steps-and-engine`, `show-the-sounds`
<!-- raysynapse:digest:end -->
<!-- raysynapse:managed:end -->

## Project notes

Add your own game rules, conventions and design notes below this line.
`./dev upgrade` updates only the managed section between `raysynapse:managed:start` and `raysynapse:managed:end` and leaves everything below untouched.
