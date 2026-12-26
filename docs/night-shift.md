# Play and change Night Shift

Night Shift is a short first-person game at a railway ticket counter. Finish one shift, change a prop, then drive the game from your own program. The rules and drawing live in [`game.hpp`](../examples/game/game.hpp). A host supplies the window, input and a [Pipeline or Device](../engine/device/README.md).

## Keep the signal visible at a distance

[Play with Pipeline](https://raysynapse.com/night-shift/?pipeline) or run `./dev.cmd game -- --pipeline`. Look for the small red light by the lever. Walk backward with **S**, then move sideways. The glass turns green when you set the route. At a distance the player spreads its emission over the pixels it covers, even if the glass fits between sample locations.

For a deliberately small image use `?pipeline&scale=0.25` or add `--scale 0.25`. Compare with `&no-emitter-filter` in the browser or `--no-emitter-filter` on Windows. The brass arm can still cover the light. The original mesh remains in close views, the security feed and the forward renderer. See [the motion comparison](progress.md#keep-the-route-signal-visible).

## Finish a shift

Install the tools listed in the [player guide](../examples/game/README.md#build-and-play), then run this from the repository root.

```sh
./dev game
```

In PowerShell use `./dev.cmd game`. Add `--web` for the browser player.

## Turn on the station lights

1. Run `./dev game -- --pipeline` or [open the WebGPU game](https://raysynapse.com/night-shift/?pipeline). Press **V**. Look for the moving reflection on the key, the clerk on the right and a live image on the monitor.
2. In [the host](../examples/game/main.cpp), follow `Session` from the pack to `Quality::photometric`. The [room bake](../examples/game/probes.hpp) describes what the station reflects. Compare it with `--pipeline --no-probes` at the same camera.
3. In [the game](../examples/game/game.hpp), find `lightRoom`. Halve the first pendant’s candela values, rebuild and look at the brass under the sign. Watch Tally’s lantern change colour with the signal. Each frame updates the small light list once.
4. Follow `draw` from the monitor through the player camera and optional side view. Each [target](display.md) keeps its own history. `present` composes their display images and draws the interface at full resolution. Use `--lines` for [debug geometry](draw-tools.md).
5. For a fixed comparison, run `out/game/player/night-shift.exe --pipeline --smoke 225 --capture out/clerk.png` on Windows. The clerk salutes. Add `--lens` to see [focus and motion blur](game-optics.md). During flight, `Game::focusDistance` tracks the distance to the clerk’s face along the camera axis and returns to counter focus as you turn away. Inspecting the key sets focus to 45 cm. The [measurement tool](../examples/game/measure/README.md) compares longer runs.
6. Look down at the polished floor. It shows the live hall and the clerk. Add `--no-mirror`, or `?pipeline&no-mirror` in the browser, for the room bake alone. The browser page makes that change by itself [on a slow device](#play-on-a-slow-device).
7. Add `--local-shadows`, or `?pipeline&local-shadows` in the browser. Press **N**, look down and the parcel gets a contact shadow from the marquee. Press **V** to see the same shadows from the counter camera. `lightRoom` picks the three spotlights that cast. The pendants stay out because they sit inside opaque globes. Swap in `--compact-shadows` or `--hard-shadows` for [cheaper edges](progress.md#cast-spotlight-shadows-in-every-view). Remove the option to restore the original image.

Run `./dev game` for the simpler forward version. A failed Pipeline request never silently switches to it.

1. Click the view to lock the mouse. The brass key glows on the counter in front of you.
2. Press **E** to take the key.
3. Follow the gold arrow to the red and brass lever, then press **E** again.

You lift the key to the light, carry it to the lock and turn it. The lever comes free of its notch, swings over and settles in the next one while sparks fly from its pivot. Tally, the small robot, cheers while the signal lamp turns green. The shift is complete when **LINE CLEAR** appears and a gold route emblem shows on the floor. Turn around to see the lit dining car and the last sleeper pull out of **Platform 7**. Press **R** to bring the train back and start another shift.

Then try the rest.

- Press **E** while holding the key and looking at nothing usable. Looking around now turns the key. Press **E** to stow it. Backtick also stows it as you take off or land, and you keep the key. If both keys arrive in the same step, backtick wins and **E** is ignored, so press **E** again.
- Press **N** to drop a parcel and **X** to remove the one under the crosshair, or the newest one.
- Press **V** to follow the clerk from overhead. The monitor on the counter keeps its own fixed camera.
- Press **F** for the flashlight, **T** for evening dust and backtick to fly.

### Meet the crew

![The clockwork clerk saluting in front of the Night Meridian](../examples/game/salute.png)

1. Press **C** from the walking camera and wait a second. The clerk salutes. Watch the wool pull into folds from his armpit to the buttons and fall back when the arm comes down. Back up with **S** to see his boots stay on the floor, then fly up with **Space**. Press **C** or **backtick** to return.
2. Open **V** and walk sideways. The clerk takes a step for each stretch of ground he covers. Stop at a bench and he settles into a gentle weight shift. The overhead view cuts away columns between you and the clerk.
3. Look at Tally, the little robot on the desk. He waves back, then points at what to do next. Watch his lantern change when you unlock the route.
4. To change the walk, [open the uniform in Blender](../examples/game/README.md#edit-the-clerk-in-blender). You can change the actions without installing the motion generator. To change the models, [edit their scripts](../examples/game/README.md#change-the-clerk-tally-and-the-counter).

![The overhead camera beside a first-person view of the ticket counter](../examples/game/counter.png)

### Try a different resolution

Take the key, tilt up to the grille and hold **Z**. The scene magnifies to 2× while the key stays in reach and the HUD stays the same size. Press **1** for fewer pixels or **3** for finer edges. Press **V** to check that only your camera zooms. Release **Z** and press **0** to restore your launch setting. Check the main target size in the Windows title or the browser's **H** panel.

For a 1280 × 720 Pipeline window, request `--scale 2` or `?pipeline&scale=2`. The main view fits at about **1.63×**. Both players show the effective scale beside the request when capped. The scale refers to the current viewport within the fitted drawing buffer. The browser also limits the canvas itself to 3840 × 2160 pixels in total.

### Keep outlines smooth

Pipeline draws the scene at 67% of an image and [rebuilds the rest](lighting-motion.md) from earlier frames. The image is up to 1.5 times as wide and high as the window, so up to 1920 × 1080 the scene keeps the window's own size. It stops at 5.6 million pixels, where the mirrored floor still fits in memory. A larger window therefore costs little more. Both players use the same rule. `--smoke` prints the active technique and the scene's size after `Smoothing`. The browser has them in `window.nightShift.quality`. To change the image, edit `imagePixels` and `detail` in [`game.hpp`](../examples/game/game.hpp).

The [player guide](../examples/game/README.md#controls) lists every control and [render scale limit](../examples/game/README.md#render-scale).

### Play on a slow device

The browser page draws fewer pixels when frames come late and goes back up when there is room. From the third step on it also draws a lighter look: the floor and the brass reflect the room bake instead of the live hall, contact shade is off and the scene stops at about 1280 × 720. The lamps, the models and the smooth outlines stay. Add `&simple` to see it on any device, or `--simple` on Windows. Add `?scale=1` to keep full size. Read `window.nightShift.quality` in the developer tools for the active step, the look and the reason. The [player guide](../examples/game/README.md#the-lighter-look) compares both looks and what they cost.

To give your own game such a step, change `Effects` and the size of the images, then release what the lighter look does not need with `Pipeline::selectViews`. `Game::simplify` and `Game::views` in [`game.hpp`](../examples/game/game.hpp) do that here.

### Share a colour grade

1. Open Night Shift with `?pipeline`. Press **H** for **Controls**. Release the pointer with **Esc** if necessary. Change **Exposure EV**, **Temperature**, **Contrast** and **Saturation**. The cameras update together while the scene runs. **P** freezes the action for comparison.
2. Select **Share grade**. The new link contains the four slider values and opens a fresh shift. Copy its address to reuse the grade. Time, player position, graphics options and debugging flags stay out of the link.
3. Close Controls and press **J** to compare the original and the edit. Resetting the shift keeps the selection. Reload without grade parameters to discard the edit.

Try the same edit on Windows and the web.

```sh
out/game/player/night-shift.exe --pipeline --exposure -0.5 --temperature -0.4 --contrast 1.22 --saturation 0.78
```

Append `?pipeline&exposure=-0.5&temperature=-0.4&contrast=1.22&saturation=0.78` to the browser player. Expect a darker, cooler station with less saturated colours. On Windows supply the flags at launch and compare with **J**. The web panel prints the flags for the current edit.

These controls use the [Studio ranges](controls.md#match-a-graded-capture). Exposure shifts the example's base by −4 to +4 stops. Temperature is a relative adjustment from −1 to 1. Contrast ranges from 0.5 to 1.8 and saturation from 0 to 2. Missing fields use 0, 0, 1.13 and 1.07 respectively. The same numbers can look different under another light, curve or bloom setting. The counter monitor is a rendered image inside the main view and passes through both finishes. The HUD stays independent.

Use Pipeline. Invalid browser parameters leave the original grade in place with a warning. Fix the URL and reload. Windows rejects invalid values at startup. [Check both players](../examples/game/measure/README.md) with a fixed route.

### Switch cameras without rebuilding targets

On a fresh Windows build, start Night Shift with `--pipeline`. It prepares both camera layouts when the window and full view each fit within 2,073,600 pixels. At 1920×1080 with scale 1 this costs about 320 MiB extra. Only visible cameras draw. At 1920×1080 the floor in the split view then reflects only what is on the screen, because a second mirror does not fit beside the spare images. Above that limit, with `--low-power` or in the browser, the game starts with the active layout alone. Opening or closing the split view then creates its images again, and at 3840 × 2160 the picture stops for a few frames.

Press **K** to override the automatic choice until you quit. Use `--pipeline --active-only` on Windows to save memory or `--pipeline --keep-split` to request both layouts at any size. Use `?pipeline&keep-split` in the browser. An existing CMake cache keeps its ON or OFF preference. Reconfigure with `-DGAME_KEEP_SPLIT_TARGETS:STRING=AUTO` for automatic selection.

1. Press **G**. If the spare is off, press **K**. Look for **K ON** and a nonzero idle size. Toggle **V** twice. A matching layout stays ready through the switch.
2. Press **K** again to free the spare images. Idle falls to zero. Resetting the shift keeps your choice.
3. If you see **K ACTIVE ONLY**, the extra layout did not fit. Play continues with just the current views. Press **1** to reduce internal resolution or shrink the window. The game retries on the next layout change.

The first reservation, a resize or an unmatched resolution can still pause the game while images change. Choose the startup option when the first switch matters. **K** has no effect on the forward player. [Compare storage and switch time](../examples/game/measure/README.md#keep-both-camera-layouts-ready).

### Pause and inspect a frame

1. Press **G** for per-camera counts. Tap **N**, then **P** while the parcel is falling. Use **WASD**, **Space** and **Q** to fly around it. Look with the mouse or arrows and hold **Z** to zoom. The clerk, train, particles and parcel stay at the same simulation time. Camera-facing dust still turns toward you.
2. Tap **P** or **backtick** to return to the saved viewpoint and resume. This works from either walk or live flight. **R** starts a new shift. Use **P** again during the departing train to inspect another instant. Rendering and temporal history continue during inspection.
3. In live play, press **V**, then **1**. The count for each half of a 1280 × 720 window falls from 960 × 1080 to 720 × 810 image pixels. The monitor remains at 320 × 240. **0** restores the starting scale. **G** hides the panel and stops counting.

The [camera counts](frame-stats.md#inspect-one-camera-in-pipeline) measure indexed draws and target area. They help separate geometry changes from resolution changes. To measure a slowdown use the [frame cost test](../examples/game/measure/README.md).

### Find overlapping geometry

[Open Night Shift with the layer view](https://raysynapse.com/night-shift/?pipeline&layers) or run `./dev.cmd game -- --pipeline --layers`. Press **I** to compare with the lit scene. **P** freezes the simulation while you fly. Use **V** during play to inspect two cameras. The monitor feed keeps its ordinary lighting.

1. Face the counter. Blue and teal mark fewer layers. Gold and ivory mark many. The legend runs from black at zero to white at 64 or more. Counts between labels interpolate.
2. Tap **N** several times and press **P** before the parcels settle. Fly toward the overlapping boxes. Compare the ties and wrappers with the open floor. Press **G** for draw counts, then **I** to check where the visible surfaces are.
3. Before removing geometry, [measure the lit path](../examples/game/measure/README.md#inspect-camera-layers) with inspection disabled. Omit `--layers` or remove `&layers` from the address and restart.

Each covered sample counts once per rasterized triangle surviving its material cutout. The test includes hidden surfaces and transparent layers before depth rejection. This can reveal stacked props behind a wall. It cannot tell you how many shader invocations ran or how many milliseconds you would save. [Use the API](../engine/device/README.md#inspect-raster-layers) with your own scene.

### Inspect printed ink

[Open Night Shift with glossy ink](https://raysynapse.com/night-shift/?pipeline&varnish) or run `./dev.cmd game -- --pipeline --varnish`. Press **N**, look down, hold **Z** and move sideways. The print and arrow respond to the changing reflection while the paper stays matte. Press **F** to sweep the flashlight. Turn it off if close glare obscures the lettering. **X** removes the parcel. Omit `varnish` for the original surface. [Paint your own mask](fx.md#paint-roughness-under-a-mask).

## Change a prop

Open [`props.py`](../examples/game/author/props.py) and find `def parcel`. Add a red band before `return m`.

```python
m.add(RED, box(2 * hx + .003, .030, 2 * hz + .003, .0015, 2))
```

Run `./dev game` again and press **N**. Blender models the props again, which takes about a minute. All eight parcels have the band because they share one baked shape, as a [gameplay pool](gameplay.md#create-pools) requires. If you change the height of the box, update `parcelHalfHeight` in [`props.hpp`](../examples/game/props.hpp) so parcels still rest on the floor.

Positions, walking bounds and reach are in `layout` in [`scene.hpp`](../examples/game/scene.hpp). Run the [play tests](#run-the-play-tests) after moving the key or lever, since they must stay reachable.

## Drive it from your own program

This Windows program plays the shift without a person and saves the last frame. Save it as `examples/game/replay.cpp`.

```cpp
#include "game.hpp"

#include <exception>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "Usage replay PACK SHADERS OUTPUT.png\n";
        return 2;
    }
    try {
        shift::Game game(argv[1]);
        for (const auto& note : game.notes())
            std::cerr << "Warning. " << note << '\n';

        const engine::gpu::Config config{.width = 1280, .height = 720, .shaderDirectory = argv[2]};
        engine::gpu::Device device(game.scene(), config);
        for (int i = 0; i < 180; ++i) {
            game.step(game.autopilot(), 1.f / 60);
            game.draw(device, config.width, config.height);
        }
        device.capture(argv[3]);
        std::cout << (game.won() ? "Line clear\n" : "Not cleared\n");
        return game.won() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
```

Add the target inside the last `if(WIN32 AND NOT EMSCRIPTEN)` block of [`CMakeLists.txt`](../examples/game/CMakeLists.txt).

```cmake
add_executable(replay replay.cpp)
target_link_libraries(replay PRIVATE
    engine::render engine::animation engine::assets engine::device user32)
target_compile_features(replay PRIVATE cxx_std_23)
target_compile_definitions(replay PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
```

Build the game once so its pack and shaders exist, then run these commands in an x64 developer PowerShell. The path assumes the Ninja generator.

```powershell
cmake --build out/game --target replay
out/game/replay.exe out/night-line/night-line.pack out/game/player/shaders out/night-shift.png
```

It should print `Line clear` and write the picture. To accept a person instead, fill a `shift::Input` each frame.

| Input field | Value |
|---|---|
| `forward`, `right`, `up` | -1 to 1. `up` applies only while flying |
| `yaw`, `pitch` | Radians to turn in this step, positive right and up |
| `zoom` | True each step while the key is held. Clear it on focus loss |
| `portrait` | One press enters free flight facing the clerk. Either flight key returns to the walking position |
| `resolution` | Host command. `Session` handles it. If you call `Game` directly, pass the desired scale as the fourth argument of `draw` |
| Other buttons | True for one step per press |

Construct the game before the device and destroy it after. Neither can move. Call `Device::resize` before `draw` when the window changes size. `step` treats nonfinite input as zero and limits `dt` to 0.1 seconds.

### Replace the dust

By default **T** switches the dust in [`air.hpp`](../examples/game/air.hpp). Set a hook after constructing the game to use your own effect. This one only sets a flag that your audio code can read.

```cpp
bool wind = false; // Must outlive the game.
game.onWeather([&](bool on) {
    wind = on;
    return true; // Return false to refuse the switch.
});
```

The hook replaces the dust. Call `game.onWeather({})` to restore it. Either call leaves weather off without calling the old hook, so stop your own effect first. [Rain, dust and fire as sprites](weather-particles.md) explains how to draw rain, snow or fire.

## Find the code for each part

| Part | Where to look | Guide |
|---|---|---|
| Parcels and sparks from fixed pools | `spawnParcel` and `burst` in `game.hpp` | [Pools](gameplay.md#create-pools) |
| **E** ignores parcels and **X** sees only parcels | `layer` and `aim` in `game.hpp` | [Picking](gameplay.md#pick-actors) |
| Lantern in Tally's hand | `place` in `game.hpp` | [Attachments](gameplay.md#attach-an-item-to-a-joint) |
| Monitor, split view and HUD | `draw` and `overlay` in `game.hpp` | [Display](display.md) |
| Clerk, gait and greeting | [Pose blending](../examples/game/clerk.hpp), [skinning](../examples/game/crew.hpp) and [models](../examples/game/author/clerk.py) | [Blender actions](../examples/game/README.md#edit-the-clerk-in-blender) |
| Platform and train | [Concourse](../examples/game/concourse.hpp), [skyline](../examples/game/skyline.hpp) and [express](../examples/game/express.hpp) | [Drawing](drawing.md) |
| Flashlight and haze | `lighting` in `game.hpp` | [Forward lighting](forward.md) |
| Emblem clipped to the floor tiles | `projectEmblem` in `scene.hpp` | [Effects](fx.md) |
| Prompts, cards and icons | [`overlay.hpp`](../examples/game/overlay.hpp) and [`icons.hpp`](../examples/game/icons.hpp) | [Text and fonts](text.md) |

Each step handles input, picks against the last committed frame, simulates, then commits every transform once. Every third draw renders the security feed first, so the monitor shows that frame. It [keeps the picture](display.md) for the next two, like a real security camera.

## Run the play tests

The [tests](../examples/game/play-tests.cpp) need no GPU device. They finish the shift with `autopilot()`, reset it and require the same step count and final position. They check the clerk’s idle, salute, boot contact, camera return, train departure and reset, plus parcel limits, picking layers, flight, key inspection across takeoff and landing, the counter, nonfinite input and dust. Each check runs in three small generated halls and in the Night Line pack.

`make game` runs them. To repeat them after an edit, use an x64 developer shell.

```sh
cmake --build out/game --target game-play-tests
ctest --test-dir out/game -C Release -R game-play-tests --output-on-failure
```

A pass prints the step count for each hall. A failure prints the rule that broke. The tests draw nothing, so look at the game after changing shapes, colours or lighting.

## Recover from errors

| Message or symptom | Fix |
|---|---|
| `Cannot load the Night Line pack` | Run `node examples/night-line/build.mjs --out out/night-line`, then check the path |
| `No floor tiles matched` | The emblem uses a flat quad. Name floor materials `Terrazzo` plus any suffix, or `Green marble` |
| `No Seconds node in the hall` | The clock hand stays still. Name its node `Seconds` in your hall |
| `Dust is unavailable` | The note gives the reason. **T** shows a message and the rest of the game works |
| `ALL 8 PARCELS ARE OUT` | Press **X** to free a slot, or raise `parcelSlots` in `scene.hpp` and update the HUD message |
| `std::invalid_argument` while creating a pool | Bake the shape once and place that same model in every slot |
| `std::logic_error` from the picker | Call `refit()` after `World::update()` when `stale()` is true |
| `setTargets` fails | Leave `Config::materialMaps` false |

The first four appear in `game.notes()` or as an exception when the game loads. For build, window and browser problems see the [player guide](../examples/game/README.md#troubleshooting).

## Know the limits

- The forward Device has one local light. The flashlight replaces the counter light while it is on. [Soft contact patches](../examples/game/contacts.hpp) anchor the boots and furnishings. They do not respond to light direction.
- The forward player draws without normal and roughness maps because several views need `materialMaps = false`.
- Dust quads face the player, so they can look thin on the monitor and in Tally's view.
- Parcels fall and stack without rotating. They do not block walking.
- Walking bounds are written for the Night Line hall. Another hall loads, but its walls do not stop the player.
- There is no sound and no saved progress.
- Equal input and time steps repeat a shift within one build. Results across compilers are not tested.

## Cost

Count extra cameras and crowds in the frame budget.

## Limits

Use the same route and tier when checking movement.

[Compiled example](../examples/game/main.cpp) · [How this was measured](progress.md)
