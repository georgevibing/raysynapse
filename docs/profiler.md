# Find what makes a frame slow

See where the time of a frame goes while you play: which steps of the graphics card take longest, which parts of your game do, and which of the two holds the frame back. The profiler remembers the last seconds, names the cause of a stutter and writes files that free timeline viewers open.

## Turn it on

**The profiler is off by default** because a finished game does not need it. Turn on [debug shapes](debug-draw.md#turn-it-on) in `raster.hpp` and CMakeLists.txt first, because the panel is drawn with them. In `main.cpp`, include `<raysynapse/render/profile-panel.hpp>` and add the members `raysynapse::render::Profiler profiler;` and `raysynapse::render::ProfilePanel panel;` to the game. At the end of the constructor add `profiler.start();`. At the start of `update` add `profiler.frame();`. In `draw`, before `effects.debugDraw = &draws;`, add `panel.draw(draws, profiler);`.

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

### Find expensive draw or shadow work

In a [starter](agents.md) build, run the player with `--smoke 420 --warm 60 --size 1672x941 --record out/run-01`. Use a new directory each time. Open `profile.json` for the averages and `trace.json` to inspect the slowest frames. Look under `Draw` in the game thread.

- `Classify draws` includes the caller's policy, per-draw appearance, detail selection and submitting visible draw IDs. `Finish draw lists` includes sorting.
- `Choose clusters` and `Prepare cluster shadows` are work on the processor. The graphics card reports its own cluster and depth passes separately.
- Expand `Prepare shadows`. `Fit shadow maps` includes `Gather casters`, which validates geometry and finds changes. `Schedule pages` decides what can stay. Use `ownMs` when adding work together. Parent durations already include children.

On WebGPU the renderer checks that the timed commands and the separate query resolve both reached the staging buffer. It drops a sample if either set of commands fails to run. Check the browser's GPU errors if gaps persist. For a driver-free test, build `raysynapse-webgpu-marker-probe` in an Emscripten device build with testing enabled. Run `ctest -R raysynapse-webgpu-marker-probe --output-on-failure` in that build directory.

A timestamp belongs to the recording that issued it. Results can arrive several frames later. The renderer discards results from an earlier recording after you restart the profiler. Keep it running until the frames of interest finish.

D3D12 and WebGPU measure pairs of timestamps for up to 256 named zones per recording. Vulkan shares a timestamp between adjacent zones. A 257th zone invalidates the Vulkan sample because the final duration would include work outside its label. An absent sample gives no information about the cost of the missing work.

A zone can be absent when its path is disabled. GPU times depend on timestamp support. For a CPU-only check, build `raysynapse-shadow-pages-tests` with testing enabled and run it with `--profile-movers`. Compare its checksums on the same toolchain before comparing times. See [the controls and results](progress.md#profile-dense-animated-shadows).

### Name your own work

Put a `Zone` where a piece of work begins. It ends with its scope, may hold others and works on any thread:

```cpp
#include <raysynapse/render/profile.hpp>

void Guards::think() {
    const raysynapse::render::Zone zone("Guards think");
    for (auto& guard : all) {
        const raysynapse::render::Zone path("Find a path");
        guard.plan();
    }
}
```

`profiler.count("Guards", all.size())` adds a number of your own. Put `ZoneKind::wait` behind the name of a zone that only waits. RaySynapse names its own work, so there is nothing to add for it: loading a model, animation, the changes sent to the graphics card, physics steps, shaders that Windows compiles and every pass. `Graphics MB` and `Shaders to compile` are among its numbers.

### Read it in code

```cpp
const auto last = profiler.summary(120); // The newest 120 frames.
if (last.limit == raysynapse::render::FrameLimit::graphics && last.p95 > 18)
    lowerTheQuality();
for (const auto& pass : profiler.rows(raysynapse::render::ProfileTrack::graphics))
    std::printf("%.*s %.2f ms\n", int(pass.name.size()), pass.name.data(), pass.ms);
```

`json()` has all of it as text, for a script or an [agent](agents.md). In the starter, add `out.json("profile", profiler.json());` to `state`, and `./dev shot` returns it with the picture.

### Catch a stutter

A frame that takes twice the target and twice the usual time is a hitch. `hitches()` keeps the last 32, and `why()` puts one in words: `Frame 812 took 64.0 ms, usually 16.7: Load the level 47.1 ms, usually 0.0`.

```cpp
raysynapse::render::Profiler profiler({.target = 1000. / 120, .holdOnHitch = true}); // 120 frames a second.
```

With `holdOnHitch` the recording stops soon after, so the seconds around the hitch are still there. Call `skip()` in a frame that follows a pause or a hidden window.

### Look at every frame

`trace()` returns a file for [Perfetto](https://ui.perfetto.dev), a free timeline viewer that opens it in your browser without uploading it. `csv()` returns a table with one row for each frame. [A recipe](recipes/find-slow-frames.md) saves both with one key.

## Cost

A zone takes about 0.06 microseconds in a native build and 0.1 in a browser, so a thousand of them take 0.1 ms. While nothing records, a zone is one look at a flag and the graphics card is not measured at all. The memory is about 3 MB for 65,536 zones and 1,200 frames, which `Settings` changes, and grows with the counters of a frame. The panel has a zone of its own, so you see what it costs.

## Limits

- **A browser rounds its clocks.** Chrome gives the time of the graphics card and of your zones in steps of 0.1 ms. Averages are right, but a single short zone reads as 0 or 0.1.
- **Where a browser does not measure the graphics card**, `gpu` says `not measured` and `limit` can only name the processor. Everything else works.
- **A pass gets the time it adds.** Graphics cards run passes at the same time. A pass counts from the end of those that finished before it, so the lines add up to the busy time.
- **A graphics card that has little to do slows down** to save power. Then a pass seems to take longer than it needs. Compare at the same load.
- **Results come a few frames late**, because nothing waits for them. Direct3D 12 and WebGPU keep at most eight command lists waiting. Each view sends at least one. With more on their way some are not timed, and their frames read too low.
- **One profiler records at a time.** The forward `Device` has zones and no times of the graphics card.
- **It does not look inside a pass or a function.** Its steps have the same names in PIX and RenderDoc on Windows and in the WebGPU Inspector extension.
- **A few passes differ between the graphics APIs.** Vulkan shows all layers of the shadow maps as `Shadow pages`, and the others show a `Shadow page` for each. A browser can draw two passes in one, such as `Opaque and transparent`. Most names are the same everywhere, so you can compare them.

## When it fails

- **`Another Profiler is recording`.** Stop the first one.
- **`Profiler::Settings needs ...`.** A number is out of the range that the message names.
- **The panel says `Waiting for the first frames`.** Nothing calls `profiler.frame()`.
- **A zone is missing.** Zones under 0.05 ms are left out of the panel. Lower `panel.smallest`.
- **Zones are lost.** `lost()` counts them. A thread can end 8,192 zones in one frame, so put one zone around a loop and not one in it.
- **The game has little `cpu` time but feels slow.** What follows the last zone of a frame counts as waiting. Put a zone around all of `update`.
