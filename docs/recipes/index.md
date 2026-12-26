# Starter Recipes

Short tasks for a starter game. Paste the code into `main.cpp`, `game.json` or `shaders/`. Every recipe compiles on Windows and in the browser.

To build and run all of them yourself, use `node --test --test-name-pattern="all recipes" examples/starter/recipes.test.mjs`. Set `RAYSYNAPSE_REQUIRE_GPU=1` to fail when a player is missing.

## Choose a topic

- [Make a game](https://raysynapse.com/docs/starter/), [build a level](https://raysynapse.com/docs/levels/) or [set up a character](https://raysynapse.com/docs/animation-graph/).
- [Feature matrix and costs](https://raysynapse.com/docs/features/) · [Tier edits](https://raysynapse.com/docs/choose/) · [Compatibility](https://raysynapse.com/docs/game-api/#which-features-work-together) · [Error codes](https://raysynapse.com/docs/errors/).

## Scene, movement and animation
- [place-a-model](place-a-model.md) — Load a model in `game.json`, spawn copies with `Stage::spawn`, and remove them with `Stage::remove`.
- [pickup](pickup.md) — Spawn collectible copies, remove on proximity, draw a score HUD, report custom state and prove it with `./dev shot`.
- [move-each-frame](move-each-frame.md) — Move or teleport a live object each frame without trails.
- [play-and-blend-clips](play-and-blend-clips.md) — Crossfade named clips and advance animation.
- [animation-graph](animation-graph.md) — Drive blend spaces, transitions, triggers and look-at with `Graph` + `Animator`.
- [attach-to-hand](attach-to-hand.md) — Attach a prop to an animated skeleton joint.
- [drop-and-hear](drop-and-hear.md) — Drop crates and play the sound of what hit what.
- [walk-the-level](walk-the-level.md) — Walk, jump and crouch through a level that is solid.
- [fall-and-rise](fall-and-rise.md) — Flinch from a blow, fall as a ragdoll and get up again.
- [drive-a-car](drive-a-car.md) — Drive a car with four wheels and let the camera follow.
- [break-a-wall](break-a-wall.md) — Throw a ball through a wall and blow up the rest.
- [guards-and-chase](guards-and-chase.md) — Let guards patrol, run after the player and give up again.
- [birds-over-a-town](birds-over-a-town.md) — Let birds circle over the level, around roofs and each other.
- [people-with-errands](people-with-errands.md) — Fill a street with people who walk around each other and around crates.
- [lift-between-floors](lift-between-floors.md) — Let people wait for a lift, ride it and step off.
- [world-in-parts](world-in-parts.md) — Load the ground around the player and find ways through the whole world.
- [float-and-swim](float-and-swim.md) — Drop crates into a lake with waves and swim through it.
- [rewind-time](rewind-time.md) — Hold a key and everything that fell flies back.
- [load-unload-level](load-unload-level.md) — Load a `.pack` zone and unload it to reclaim GPU memory.
- [load-a-level](load-a-level.md) — Read the spawn point and triggers of the Blender level `game.json` names.

## Lighting, materials and shaders
- [add-and-move-light](add-and-move-light.md) — Submit and animate clustered point lights and spotlights.
- [campfire](campfire.md) — Burn a live fire with smoke, sparks and a lamp that flickers with it.
- [day-and-night](day-and-night.md) — Cycle sun direction, sky and radiance with continuous temporal history.
- [custom-surface-shader](custom-surface-shader.md) — Write a Slang surface shader and bind it via `Quality::shaders`.
- [clear-water](clear-water.md) — Lay a lake that shows its ground, darkens with depth and foams at the shore.
- [leave-marks](leave-marks.md) — Let the ground keep a trail with `Quality::hostPictures` and `Pipeline::paint`.
- [change-material-runtime](change-material-runtime.md) — Edit PBR factors and swap textures at run time with `retexture`.
- [car-paint](car-paint.md) — Lay a clear coat with its own finish over a metallic paint.
- [skin](skin.md) — Spread light under a face and let it shine through the ears.
- [eyes](eyes.md) — Put the iris behind a clear cornea and let the pupils follow the light.
- [hair](hair.md) — Give hair two highlights and let the sun shine through its edges.
- [sun-shadow-cascades](sun-shadow-cascades.md) — Enable 1–4 camera-fitted sun shadow cascades.
- [automatic-exposure](automatic-exposure.md) — Enable GPU auto-exposure and read back EV100.
- [hdr-display](hdr-display.md) — Request HDR presentation and inspect active peak nits.
- [compressed-textures](compressed-textures.md) — Inspect UASTC/BC7/ASTC texture stats and pre-transcode off-thread.

## HUD, input, cameras and quality
- [text-and-counter](text-and-counter.md) — Draw Unicode text and a live score counter on the HUD.
- [write-in-any-script](write-in-any-script.md) — Add Arabic, Hebrew, Hindi or Thai to the HUD.
- [picture-on-screen](picture-on-screen.md) — Upload a texture and draw a sprite quad on the HUD.
- [play-a-sound](play-a-sound.md) — Play an effect, and a loop that follows the speed.
- [place-a-sound](place-a-sound.md) — Let a car be heard from where it is.
- [duck-the-music](duck-the-music.md) — Turn music down under speech and muffle the game in a menu.
- [many-shots](many-shots.md) — Limit equal sounds and never lose the alarm.
- [music-with-danger](music-with-danger.md) — Raise the drums as enemies come near and change to a fight on the bar.
- [steps-and-engine](steps-and-engine.md) — Play steps from the walk of a character and an engine that follows its revs.
- [show-the-sounds](show-the-sounds.md) — Write the name of each sound where it comes from, and why others are silent.
- [echo-and-walls](echo-and-walls.md) — Give a cave an echo and muffle what is behind a wall.
- [input-key-pad-touch](input-key-pad-touch.md) — Handle keyboard, gamepad and touch through `host::Input`.
- [choose-controls](choose-controls.md) — Let the player press a new key or button for each action, and keep it.
- [settings-that-stay](settings-that-stay.md) — Remember the volume, the field of view and the language.
- [save-and-continue](save-and-continue.md) — Save by hand, by itself and when the player leaves, and continue there.
- [pick-under-pointer](pick-under-pointer.md) — Cast a normalized camera ray and test live `Stage` object bounds.
- [second-camera-monitor](second-camera-monitor.md) — Show another camera, a character or a mirror live in the HUD.
- [follow-camera](follow-camera.md) — Trail the player, look around and glide to a second camera.
- [keep-everyone-in-view](keep-everyone-in-view.md) — Make room for enemies beside the player and turn behind a walking one.
- [cutscene](cutscene.md) — Play film shots with a cut and focus, then glide back to the player.
- [film-from-blender](film-from-blender.md) — Play the cameras that move in the Blender level.
- [change-quality-slow-device](change-quality-slow-device.md) — Select prepared settings when `host::preset` changes.
- [loading-state](loading-state.md) — Stream packs with `assets::Stream` and wait for WebGPU shader compilation.
- [tune-while-playing](tune-while-playing.md) — Change values in the running game and keep them in a file.
- [find-slow-frames](find-slow-frames.md) — Record the game and save a timeline of every frame.
- [report-error-to-player](report-error-to-player.md) — Catch stage/reload errors into `Game::problem` without crashing.
- [save-screenshot](save-screenshot.md) — Capture PNGs on Windows or via `./dev shot` on both players.
