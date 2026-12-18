# Play and change Night Shift

Night Shift is a short first-person game at a railway ticket counter. Finish one shift, change a prop, then drive the game from your own program. The rules and drawing live in [`game.hpp`](../examples/game/game.hpp). A host supplies the window, input and [Device](../engine/device/README.md).

## Finish a shift

Install the tools listed in the [player guide](../examples/game/README.md#build-and-play), then run this from the repository root.

```sh
./dev game
```

In PowerShell use `./dev.cmd game`. Add `--web` for the browser player.

1. Click the view to lock the mouse. The brass key glows on the counter in front of you.
2. Press **E** to take the key.
3. Follow the gold arrow to the red and brass lever, then press **E** again.

The key turns, the lever drops and sparks fly from its pivot. Tally, the small robot, cheers while the signal lamp turns green. The shift is complete when **LINE CLEAR** appears and a gold route emblem shows on the floor. Press **R** to start again.

Then try the rest.

- Press **E** while holding the key and looking at nothing usable. Looking around now turns the key. Press **E** to stow it. Backtick also stows it as you take off or land, and you keep the key. If both keys arrive in the same step, backtick wins and **E** is ignored, so press **E** again.
- Press **N** to drop a parcel and **X** to remove the one under the crosshair, or the newest one.
- Press **V** for an overhead view of the counter. The monitor on the counter shows the security camera.
- Press **F** for the flashlight, **T** for evening dust and backtick to fly.

### Try a different resolution

Take the key, tilt up to the grille and hold **Z**. The scene magnifies to 2× while the key stays in reach and the HUD stays the same size. Press **1** for fewer pixels or **3** for finer edges. Press **V** to check that only your camera zooms. Release **Z** and press **0** to restore your launch setting. Check the main target size in the Windows title or the browser's **H** panel.

The [player guide](../examples/game/README.md#controls) lists every control and [render scale limit](../examples/game/README.md#render-scale).

## Change a prop

Open [`props.hpp`](../examples/game/props.hpp) and find `parcel`. Add a red band before `return s;`.

```cpp
s.add(f.red, render::box(.328f, .03f, .248f));
```

Run `./dev game` again and press **N**. All eight parcels have the band because they share one baked shape, as a [gameplay pool](gameplay.md#create-pools) requires. If you change the height of the box, update `parcelHalfHeight` below it so parcels still rest on the floor.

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

The hook replaces the dust. Call `game.onWeather({})` to restore it. Either call leaves weather off without calling the old hook, so stop your own effect first. [Weather](weather.md) explains how to draw rain, snow or fire.

## Find the code for each part

| Part | Where to look | Guide |
|---|---|---|
| Parcels and sparks from fixed pools | `spawnParcel` and `burst` in `game.hpp` | [Pools](gameplay.md#create-pools) |
| **E** ignores parcels and **X** sees only parcels | `layer` and `aim` in `game.hpp` | [Picking](gameplay.md#pick-actors) |
| Lantern in Tally's hand | `place` in `game.hpp` | [Attachments](gameplay.md#attach-an-item-to-a-joint) |
| Monitor, split view and HUD | `draw` and `overlay` in `game.hpp` | [Display](display.md) |
| Flashlight and haze | `lighting` in `game.hpp` | [Forward lighting](forward.md) |
| Emblem clipped to the floor tiles | `projectEmblem` in `scene.hpp` | [Effects](fx.md) |
| Bitmap letters and icons | [`font.hpp`](../examples/game/font.hpp) | [HUD text](display.md#hud-coordinates-and-colour) |

Each step handles input, picks against the last committed frame, simulates, then commits every transform once. Each draw renders the security feed first so the monitor shows the current frame.

## Run the play tests

The [tests](../examples/game/play-tests.cpp) need no GPU device. They finish the shift with `autopilot()`, reset it and require the same step count and final position. They also check parcel limits, picking layers, flight, key inspection across takeoff and landing, the counter, nonfinite input and dust. Each check runs in three small generated halls and in the Night Line pack.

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

- The forward Device has one local light. The flashlight replaces the counter light while it is on. Nothing casts shadows.
- Normal and roughness maps are off because several views need `materialMaps = false`.
- Dust quads face the player, so they can look thin on the monitor and in Tally's view.
- Parcels fall and stack without rotating. They do not block walking.
- Walking bounds are written for the Night Line hall. Another hall loads, but its walls do not stop the player.
- There is no sound and no saved progress.
- Equal input and time steps repeat a shift within one build. Results across compilers are not tested.
