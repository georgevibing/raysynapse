# Find what makes a frame slow

See where the time of a frame goes while you play: which steps of the graphics card take longest, which parts of your game do, and which of the two holds the frame back. The profiler remembers the last seconds, names the cause of a stutter and writes files that free timeline viewers open.

## Turn it on

**The profiler is off by default** because a finished game does not need it. Turn on [debug shapes](debug-draw.md#turn-it-on) in `raster.hpp` and CMakeLists.txt first, because the panel is drawn with them. In `main.cpp`, include `<engine/render/profile-panel.hpp>` and add the members `engine::render::Profiler profiler;` and `engine::render::ProfilePanel panel;` to the game. At the end of the constructor add `profiler.start();`. At the start of `update` add `profiler.frame();`. In `draw`, before `effects.debugDraw = &draws;`, add `panel.draw(draws, profiler);`.

The panel appears in the corner. [Physics Yard](../examples/physics-yard/README.md) shows it on key **5**.

### Read the panel

| Line | Meaning |
|---|---|
| `16.7 ms, 60 a second` | From one frame to the next, as an average of the last 60 |
| `cpu`, `gpu` | How long the game worked and how long the graphics card was busy. Waiting is left out |
| `limit` | What to improve first. `display` means that both are done early and wait for the screen |
| `99% under` | Only one frame in a hundred took longer |
| Bars | One for each frame. The line is your target, 60 a second. Yellow is over it, red is far over it |
| `Graphics card`, `Game` | Average and worst time of each step |
| The last lines | Counters, and why the newest stutter happened |

### Name your own work

Put a `Zone` where a piece of work begins. It ends with its scope, may hold others and works on any thread:

```cpp
#include <engine/render/profile.hpp>

void Guards::think() {
    const engine::render::Zone zone("Guards think");
    for (auto& guard : all) {
        const engine::render::Zone path("Find a path");
        guard.plan();
    }
}
```

`profiler.count("Guards", all.size())` adds a number of your own. Put `ZoneKind::wait` behind the name of a zone that only waits. RaySynapse names its own work, so there is nothing to add for it: loading a model, animation, the changes sent to the graphics card, physics steps, shaders that Windows compiles and every pass. `Graphics MB` and `Shaders to compile` are among its numbers.

### Read it in code

```cpp
const auto last = profiler.summary(120); // The newest 120 frames.
if (last.limit == engine::render::FrameLimit::graphics && last.p95 > 18)
    lowerTheQuality();
for (const auto& pass : profiler.rows(engine::render::ProfileTrack::graphics))
    std::printf("%.*s %.2f ms\n", int(pass.name.size()), pass.name.data(), pass.ms);
```

`json()` has all of it as text, for a script or an [agent](agents.md). In the starter, add `out.json("profile", profiler.json());` to `state`, and `./dev shot` returns it with the picture.

### Catch a stutter

A frame that takes twice the target and twice the usual time is a hitch. `hitches()` keeps the last 32, and `why()` puts one in words: `Frame 812 took 64.0 ms, usually 16.7: Load the level 47.1 ms, usually 0.0`.

```cpp
engine::render::Profiler profiler({.target = 1000. / 120, .holdOnHitch = true}); // 120 frames a second.
```

With `holdOnHitch` the recording stops soon after, so the seconds around the hitch are still there. Call `skip()` in a frame that follows a pause or a hidden window.

### Look at every frame

`trace()` returns a file for [Perfetto](https://ui.perfetto.dev), a free timeline viewer that opens it in your browser without uploading it. `csv()` returns a table with one row for each frame. [A recipe](recipes/find-slow-frames.md) saves both with one key.

## Cost

A zone takes about 0.06 microseconds in a native build and 0.1 in a browser, so a thousand of them take 0.1 ms. While nothing records, a zone is one look at a flag and the graphics card is not measured at all. The memory is fixed: about 3 MB for 65,536 zones and 1,200 frames, which `Settings` changes. The panel has a zone of its own, so you see what it costs.

## Limits

- **A browser rounds its clocks.** Chrome gives the time of the graphics card and of your zones in steps of 0.1 ms. Averages are right, but a single short zone reads as 0 or 0.1.
- **Where a browser does not measure the graphics card**, `gpu` says `not measured` and `limit` can only name the processor. Everything else works.
- **A pass gets the time it adds.** Graphics cards run passes at the same time. A pass counts from the end of those that finished before it, so the lines add up to the busy time.
- **A graphics card that has little to do slows down** to save power. Then a pass seems to take longer than it needs. Compare at the same load.
- **Results come a few frames late**, because nothing waits for them.
- **One profiler records at a time.** The forward `Device` has zones and no times of the graphics card.
- **It does not look inside a pass or a function.** Its steps have the same names in PIX and RenderDoc on Windows and in the WebGPU Inspector extension.

## When it fails

- **`Another Profiler records`.** Stop the first one.
- **`Profiler::Settings needs ...`.** A number is out of the range that the message names.
- **The panel says `Waiting for the first frames`.** Nothing calls `profiler.frame()`.
- **A zone is missing.** Zones under 0.05 ms are left out of the panel. Lower `panel.smallest`.
- **Zones are lost.** `lost()` counts them. A thread can end 8,192 zones in one frame, so put one zone around a loop and not one in it.
- **The game has little `cpu` time but feels slow.** What follows the last zone of a frame counts as waiting. Put a zone around all of `update`.
