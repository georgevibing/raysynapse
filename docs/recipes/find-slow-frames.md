# Find slow frames

Press a key to record, press it again to save the last seconds for a timeline viewer. See [the profiler](../profiler.md).

```cpp
#include <raysynapse/render/profile.hpp>
#include <raysynapse/save/store.hpp>

#include <span>
#include <string>

struct Recording {
    raysynapse::render::Profiler profiler;

    // At the start of each update. `pressed` is true in the frame in which the key goes down.
    void frame(bool pressed) {
        if (pressed && !profiler.running())
            profiler.start();
        else if (pressed) {
            profiler.stop();
            const std::string timeline = profiler.trace();
            raysynapse::save::offerFile("frames.json", std::as_bytes(std::span(timeline)));
        }
        profiler.frame();
    }

    // Around work of your own.
    static void think() {
        const raysynapse::render::Zone zone("Think");
    }

    // What the last seconds were like, in a line.
    std::string line() const {
        const auto last = profiler.summary();
        const auto hitches = profiler.hitches();
        return "99% of the frames under " + std::to_string(last.p99) + " ms, held back by the " +
               raysynapse::render::describe(last.limit) + (hitches.empty() ? "" : ". " + hitches.back().why());
    }
};
```

## What you should see

The second press downloads `frames.json` in a browser and asks where to put it on Windows. Drop the file on [ui.perfetto.dev](https://ui.perfetto.dev). It shows a row for the frames, one for each thread and one for the graphics card. A long frame is called `Hitch`.

## Likely mistakes

- **The file is empty**: nothing called `profiler.frame()` between the two presses.
- **No row for the graphics card**: this browser does not measure it.
- **The save module is missing**: add `find_package` or the [save target](../saving.md#use-it) to CMakeLists.txt, or write the text to a file yourself.
