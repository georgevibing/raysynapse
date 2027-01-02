# Save a screenshot

Capture an 8-bit PNG directly from Windows D3D12 with `Pipeline::capture()`, or capture both Windows and WebGPU via `./dev shot`.

```cpp
#include "host/state.hpp"
#include "host/world.hpp"
#include <filesystem>

// Save a PNG on Windows (no-op in browser builds; on the web use `./dev shot --web`).
inline bool saveScreenshot(const raysynapse::gpu::Pipeline& pipeline, const std::filesystem::path& path) {
#ifndef __EMSCRIPTEN__
    pipeline.capture(path); // Waits for the GPU to finish the last presented frame.
    return true;
#else
    (void)pipeline;
    (void)path;
    return false;
#endif
}

// Expose game-specific fields in Game::state() so `./dev shot` writes them next to every PNG.
inline void writeShotMetadata(host::StateWriter& out, int score, std::string_view phase) {
    out.integer("score", score);
    out.text("phase", phase);
}
```

## What you should see

On Windows, calling `saveScreenshot(*pipeline, "out/snap.png")` writes an 8-bit sRGB PNG of the last drawn frame. On both Windows and WebGPU, running `./dev shot --input '[{"shot":"snap"}]' --json` captures `snap.png` alongside `snap.json` containing your `score` and `phase`.

## Likely mistakes

- **Calling `pipeline.capture()` unconditionally without `#ifndef __EMSCRIPTEN__`**: `capture()` is Windows-only and fails to compile under Emscripten.
- **Calling `pipeline.capture()` inside every frame**: `capture()` synchronizes with the GPU; trigger it only on a keypress or use `./dev shot` for automated captures.
