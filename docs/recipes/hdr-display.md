# HDR display output

Request HDR presentation between frames with `Pipeline::setOutput()` and inspect `Pipeline::output()` for active peak nits or SDR fallback reason.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <string>

// Call between frames (requires Quality::outputPass = true and raysynapse_stage_output in CMake).
inline void configureHdrOutput(raysynapse::gpu::Pipeline& pipeline, bool wantHdr, float paperWhiteNits = 203.f) {
    raysynapse::gpu::Output request;
    request.hdr = wantHdr ? raysynapse::gpu::Hdr::available : raysynapse::gpu::Hdr::off;
    request.paperWhite = paperWhiteNits; // ITU-R BT.2408 diffuse white & HUD level (80..1000 nits).
    request.peak = 0.f;                  // Zero follows the display's reported peak (or 1000 nits).
    pipeline.setOutput(request);
}

inline std::string describeOutput(const raysynapse::gpu::Pipeline& pipeline) {
    const raysynapse::gpu::OutputState state = pipeline.output();
    if (state.hdr)
        return "HDR (" + state.format + ", peak " + std::to_string(int(state.peak)) + " nits)";
    return state.reason.empty() ? "SDR (" + state.format + ")" : "SDR: " + state.reason;
}
```

## What you should see

On an HDR-enabled display, highlights and bloom extend cleanly above `paperWhite` up to the display's peak brightness while HUD text stays comfortable at 203 nits. On SDR displays, the pipeline stays in SDR and `output().reason` explains why.

## Likely mistakes

- **Calling `setOutput` with `Hdr::available` when `Quality::outputPass` is `false`**: throws `std::invalid_argument`; enable `Quality::outputPass = true` at construction.
- **Using `Hdr::always` for shipping players**: `Hdr::always` emits HDR encoding even on SDR monitors (intended only for captures and tests); ship with `Hdr::available`.
