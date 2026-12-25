# See what fills the memory

List everything that the renderer keeps in graphics memory, by name and size, with the largest first. On Windows you also see how much the system lets your game have before frames slow down. A console command shows the list over the picture.

## Turn it on

**The list is off by default** because most players never need it. One line in the `Config` of the pipeline starts it, before the pipeline is made:

```cpp
config.trackMemory = true;
```

Then ask at any time:

```cpp
const auto memory = pipeline->memory();
std::puts(memory.text().c_str());
```

The first lines for [Physics Yard](../examples/physics-yard/README.md) at High look like this:

```text
Graphics memory 365.0 MB, at most 365.0 MB
Program memory 78.3 MB
88.6 MB  Scene draws (3)
70.3 MB  Temporal history (4)
64.0 MB  Sun map (2)
```

A number in brackets counts the pieces that share the name. `uses` has the same as data, with the most that each name ever took, and `json()` has it for a script.

### Show it in the game

With a [console](console.md), one line adds the commands `memory`, `graphics`, `lose-device`, `layer` and `profiler`:

```cpp
#include <engine/device/console-commands.hpp>

engine::gpu::addCommands(console, {.pipeline = [&]() -> engine::gpu::Pipeline& { return *pipeline; },
                                   .layer = &layer, .profiler = &profiler});
```

Leave `layer` or `profiler` out when your game has none.

### Stay inside the budget

Windows gives each program a budget that changes while others run. Look at it once a second:

```cpp
if (memory.used && memory.budget && *memory.used > *memory.budget)
    lowerTheQuality();
```

### Find a leak

Note `bytes` when a level has started, leave it, start it again and compare. A name that grows each time is the one.

## Cost

Each buffer and image that is made or freed takes about a microsecond more. A frame that makes none costs nothing. `memory()` sorts a list of about 40 names, so ask once a second and not in every frame.

## Limits

- **A browser does not tell its memory.** The sizes are worked out from what the renderer asked for. The browser and the driver need some more.
- **In a browser, your own images and buffers that nobody uses leave late**, when the page collects its garbage. What a pipeline made leaves at once when you close the pipeline.
- **`Program memory` in a browser never shrinks.** WebAssembly keeps what it has taken.
- **Only the renderer is in the list.** On Windows, `used` counts all of the program, with what your own Direct3D code made.
- **The window's own images are missing.** They belong to the system.

## When it fails

- **`Graphics memory is not tracked`.** `trackMemory` was off when the pipeline was made.
- **`used` and `budget` are empty.** You are in a browser, or the driver does not tell. `json()` says `null`.
- **`Without a name`.** Something made on the same device by your page. Give it a `label`.
- **A name is far too large.** Look for its option in the guide of the feature. Shadows, the history of the picture and the size of the window take most.
