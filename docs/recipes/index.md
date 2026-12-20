# Starter Recipes

Short, copy-paste tasks for `examples/starter/` (`main.cpp`, `game.json`, `shaders/`). Every recipe compiles against the starter template on Windows and Emscripten. With both players available, `node --test --test-name-pattern="all recipes" examples/starter/recipes.test.mjs` runs the same 26 examples on Windows and hardware Chromium WebGPU. Set `RAYSYNAPSE_REQUIRE_GPU=1` to fail on a missing player. The browser test checks the documented false return from native screenshot capture.

## Choose a topic

- [Make a game](https://georgevibing.github.io/raysynapse/docs/starter/), [build a level](https://georgevibing.github.io/raysynapse/docs/levels/) or [set up a character](https://georgevibing.github.io/raysynapse/docs/animation-graph/).
- [Feature matrix and costs](https://georgevibing.github.io/raysynapse/docs/features/) · [Tier edits](https://georgevibing.github.io/raysynapse/docs/choose/) · [Compatibility](https://georgevibing.github.io/raysynapse/docs/game-api/#which-features-work-together) · [Error codes](https://georgevibing.github.io/raysynapse/docs/errors/).

## Scene, movement and animation
- [place-a-model](place-a-model.md) — Load a model in `game.json`, spawn copies with `Stage::spawn`, and remove them with `Stage::remove`.
- [pickup](pickup.md) — Spawn collectible copies, remove on proximity, draw a score HUD, report custom state and prove it with `./dev shot`.
- [move-each-frame](move-each-frame.md) — Move or teleport a live object each frame without trails.
- [play-and-blend-clips](play-and-blend-clips.md) — Crossfade named clips and advance animation.
- [animation-graph](animation-graph.md) — Drive blend spaces, transitions, triggers and look-at with `Graph` + `Animator`.
- [attach-to-hand](attach-to-hand.md) — Attach a prop to an animated skeleton joint.
- [load-unload-level](load-unload-level.md) — Load a `.pack` zone and unload it to reclaim GPU memory.
- [load-a-level](load-a-level.md) — Read the spawn point and triggers of the Blender level `game.json` names.

## Lighting, materials and shaders
- [add-and-move-light](add-and-move-light.md) — Submit and animate clustered point lights and spotlights.
- [day-and-night](day-and-night.md) — Cycle sun direction, sky and radiance with continuous temporal history.
- [custom-surface-shader](custom-surface-shader.md) — Write a Slang surface shader and bind it via `Quality::shaders`.
- [change-material-runtime](change-material-runtime.md) — Edit PBR factors and swap textures at run time with `retexture`.
- [sun-shadow-cascades](sun-shadow-cascades.md) — Enable 1–4 camera-fitted sun shadow cascades.
- [automatic-exposure](automatic-exposure.md) — Enable GPU auto-exposure and read back EV100.
- [hdr-display](hdr-display.md) — Request HDR presentation and inspect active peak nits.
- [compressed-textures](compressed-textures.md) — Inspect UASTC/BC7/ASTC texture stats and pre-transcode off-thread.

## HUD, input, cameras and quality
- [text-and-counter](text-and-counter.md) — Draw Unicode text and a live score counter on the HUD.
- [picture-on-screen](picture-on-screen.md) — Upload a texture and draw a sprite quad on the HUD.
- [input-key-pad-touch](input-key-pad-touch.md) — Handle keyboard, gamepad and touch through `host::Input`.
- [pick-under-pointer](pick-under-pointer.md) — Cast a normalized camera ray and test live `Stage` object bounds.
- [second-camera-monitor](second-camera-monitor.md) — Render two `RenderTarget` views and composite picture-in-picture.
- [follow-camera](follow-camera.md) — Orbit and smoothly damp a third-person camera behind the player.
- [change-quality-slow-device](change-quality-slow-device.md) — Select prepared settings when `host::preset` changes.
- [loading-state](loading-state.md) — Stream packs with `assets::Stream` and wait for WebGPU shader compilation.
- [report-error-to-player](report-error-to-player.md) — Catch stage/reload errors into `Game::problem` without crashing.
- [save-screenshot](save-screenshot.md) — Capture PNGs on Windows or via `./dev shot` on both players.
