# Count frame work on the CPU

See how many draws, triangles and pixels each camera sends, how much memory your render targets hold, and cap the frame rate. The counters run on the CPU, without GPU queries or readbacks, and run only when you call them.

## Use it

Pick the counter that matches the way you draw. The HDR Pipeline reports the indexed commands it encoded for each camera. On the forward path, `FrameStats::record` predicts the commands from a prepared packet.

### Inspect one camera in Pipeline

Press **G** in [Night Shift](night-shift.md#pause-and-inspect-a-frame). To show the same numbers in your own game, pass a fresh `raysynapse::gpu::FrameStats::Totals` to each draw. Include [pipeline.hpp](../raysynapse/device/pipeline.hpp) and link the device library.

```cpp
raysynapse::gpu::FrameStats::Totals camera{};
pipeline.renderTo(target, view, lights, effects, raysynapse::render::ScenePolicy{}, &camera);
if (camera.views == 1) {
    const auto draws = camera.opaque.calls + camera.transparent.calls;
    // Display draws and camera.pixels in your HUD.
}
```

For the window use `pipeline.draw(view, lights, effects, raysynapse::render::ScenePolicy{}, nullptr, &camera)`. Omit the final pointer to stop counting. See [both paths in Game::draw](../examples/game/game.hpp). Each call overwrites the destination. Read it only when `views == 1`, and clear snapshots for inactive cameras yourself. Material splits and repeated transparency draws count, and a placement drawn twice counts twice.

### Read target storage

After `setTargets`, query the image bytes charged to each configured index. With the three targets from [the HDR camera example](display.md#draw-several-hdr-views), a host that renders the feed and eye while keeping the map ready can report

```cpp
const auto active = pipeline.targetStorage(feed) + pipeline.targetStorage(eye);
const auto idle = pipeline.targetStorage(map);
```

Missing indices return zero, and so does a browser until it has the images of the set. `setTargets({})` releases the set. D3D12 charges the adapter's allocation sizes for each target's six images. WebGPU and Vulkan charge their logical texel payload. In [Night Shift](night-shift.md#switch-cameras-without-rebuilding-targets) **G** shows active and idle MiB.

### Predict a direct packet

`raysynapse::gpu::FrameStats` is a header-only counter for the forward path, where a `render::Renderer<>` prepares a packet and `gpu::Device::render` or `gpu::Device::renderTo` draws it. Include [frame-stats.hpp](../raysynapse/device/frame-stats.hpp) and link `RaySynapse::render`.

| Counter | Meaning |
|---|---|
| `views` | Direct camera views recorded |
| `pixels` | Target width × height from `FrameView::screen`. Shaded fragments and overdraw are outside this count |
| `opaque`, `transparent` | Separate per pass. `instances` is the visible placements, `calls` is indexed draw calls after [instance-run batching](drawing.md#make-one-mark-stamp-it-144-times), `triangles` is `indexCount / 3` × instances and `binds` is material bindings |
| `timed`, `cpu` | Number of `time()` calls and the CPU wall time spent inside them |

Prepare each packet at the size of the surface it draws to: the device size for `render`, the target size for `renderTo`. Record once per submitted packet.

This program builds one indexed triangle with [MeshBuilder](meshes.md), spreads three placements of it across the view and counts 60 frames.

```cpp
#include <raysynapse/device/frame-stats.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/renderer.hpp>
#include <iostream>

int main() {
    using namespace raysynapse;
    render::MeshBuilder b;
    const glm::vec3 corners[] = {{-.3f, -.3f, 0}, {.3f, -.3f, 0}, {0, .3f, 0}};
    const std::uint32_t face[] = {0, 1, 2};
    auto shape = b.geometry(render::triangles(corners, face));
    auto paint = b.material({.name = "paint", .base = {.9f, .45f, .1f, 1}});
    std::uint32_t placed[3];
    for (auto& id : placed)
        id = b.mesh(shape, paint).index();

    auto scene = b.finish();
    for (int i = 0; i < 3; ++i) // One unit apart, leaving a 0.4 gap between copies.
        scene.nodes[placed[i]].local = glm::translate(glm::mat4(1), {float(i - 1), 0, 0});
    scene.updateWorld();
    scene.instanceRuns = true; // Set before constructing the renderer and device.

    render::Renderer<> renderer(scene);
    gpu::FrameStats stats;
    const render::ViewInput view{.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 10.f},
                                 .width = 320, .height = 320};
    for (int frame = 0; frame < 60; ++frame) {
        const auto& packet = renderer.prepare(view);
        if (const auto status = stats.record(scene, packet); status != gpu::FrameStats::Status::accepted)
            std::cerr << "Stats skipped: " << gpu::FrameStats::describe(status) << '\n';
        stats.time([&] { /* device.render(packet, light); */ });
    }
    const auto& t = stats.totals();
    std::cout << t.views << " views, " << t.opaque.instances << " placements, " << t.opaque.calls
              << " calls, " << t.opaque.triangles << " triangles, " << t.opaque.binds << " binds\n";
}
```

Expect `60 views, 180 placements, 60 calls, 180 triangles, 60 binds`. Set `instanceRuns = false` and the calls rise to 180. Hide the middle copy with `scene.nodes[placed[1]].visible = false` and batching gives 120 calls for 120 placements.

### Use it in a game loop

Keep one collector per view. Record the packet you are about to draw, time the draw only when the packet was accepted and report averages at your own interval.

```cpp
const auto& packet = renderer.prepare(input);
const auto draw = [&] { device.render(packet, light); };
if (stats.record(scene, packet) == gpu::FrameStats::Status::accepted)
    stats.time(draw);
else
    draw(); // Always render. Only the statistics skip this frame.
if (++frames == 120) {
    const auto& t = stats.totals();
    if (t.views && t.timed)
        overlay.show(double(t.opaque.calls + t.transparent.calls) / double(t.views),
                     *stats.cpuMilliseconds() / double(t.timed));
    stats.clear();
    frames = 0;
}
```

`overlay`, `frames` and the interval are host choices. Both averages cover the same accepted frames. Call `clear()` to start a new window.

`time()` returns the `steady_clock` duration of your command in milliseconds. `cpuMilliseconds()` stays empty until one call completes. It works without `record()`, so you can wrap `pipeline.draw` to measure its CPU cost.

### HUD counts

`FrameStats` excludes the HUD. After `Device::present` succeeds, `device.displayStats()` returns a `DisplayStats` for that frame, with `views` as its `renderTo` calls and `quads` and `batches` for the HUD. They do not accumulate. They are zero before the first `present`, and `Device::render` does not update them.

### Cap the frame rate and scale the view

[pacing.hpp](../raysynapse/device/pacing.hpp) holds two opt-in CPU helpers that work without `FrameStats`. `FramePacer` tells your loop when to draw. `scaledTarget` sizes a [render target](display.md) below or above window resolution while the HUD stays at native pixels. Neither reads a clock, sleeps or touches the GPU.

This Windows loop body caps drawing at 50 frames per second. `pumpMessages`, `advance` and `draw` are your own functions.

```cpp
#include <raysynapse/device/pacing.hpp>
#include <algorithm>
#include <chrono>
#include <thread>

double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

raysynapse::gpu::FramePacer pacer(50); // 0 is uncapped.

while (pumpMessages()) {
    advance(seconds()); // Your fixed-timestep simulation, independent of drawing.
    const auto step = pacer.step(seconds());
    if (step.status == raysynapse::gpu::FramePacer::Status::wait) {
        // Short waits keep input responsive. The deadline is absolute, so oversleeping never accumulates.
        const double left = std::clamp(step.deadline - seconds(), 0., .005);
        std::this_thread::sleep_for(std::chrono::duration<double>(left));
        continue;
    }
    draw(); // Permitted, or an invalid timestamp. Drawing unpaced is the fallback.
}
```

In a browser, never sleep. Call `step` from `requestAnimationFrame` with its timestamp and return without drawing on `wait`. The canvas keeps its last image.

```cpp
#include <emscripten/html5.h>

emscripten_request_animation_frame_loop([](double milliseconds, void* user) -> EM_BOOL {
    auto& pacer = *static_cast<raysynapse::gpu::FramePacer*>(user); // Must outlive the loop.
    advance(milliseconds * .001);
    if (pacer.step(milliseconds * .001).status != raysynapse::gpu::FramePacer::Status::wait)
        draw();
    return EM_TRUE;
}, &pacer);
```

Deadlines sit on a fixed grid from the first frame, so a 50 cap on a 120 Hz display averages 50 without drift. A late frame skips the deadlines it missed and reports them in `step.skipped`. There is no catch-up burst.

Call `scaledTarget` at startup and when the window or scale changes.

```cpp
// On resize. width and height are the window's native pixels.
if (const auto view = raysynapse::gpu::scaledTarget(width, height, .75f)) {
    device.resize(width, height);
    device.setTargets({&*view, 1});
    input.width = view->width; // ViewInput for target 0. Set the camera aspect to match.
    input.height = view->height;
} // Empty means a minimised window. Skip drawing until it has a size.

// Each permitted frame.
device.renderTo(0, renderer.prepare(input), light);
hud.clear();
hud.target(0, {0, 0, float(width), float(height)}); // Stretched to the window. Add native HUD items after it.
device.present(hud);
```

The default side limit is 8192, which every WebGPU device supports. Pass 16384 as the fourth argument on D3D12. Pass a number of pixels as the fifth argument to bound the cost of a view.

### Turn on timing and layer inspection

**Timing and inspection are off** because a blocking readback can hitch and diagnostic channels replace the normal picture. There is no tier entry in `raster.hpp`. With `RAYSYNAPSE_STUDIO_BENCHMARK` defined consistently in the host and device, set `q.benchmark = true;` in `prepared` and read `pipeline.benchmarkSample()` when ready. There is no Effects field for timing. To count overdraw use `q.layerInspection = true;` and `fx.finish.layer = raysynapse::gpu::PictureLayer::overdraw;` in a raster host with [one profile](choose.md#one-profile-without-material-hooks). [See the layers of a picture](picture-layers.md) has the others.

## Cost

- **Counting.** `record` is linear in the material count plus the visible draws, with no allocation, locks or GPU work. `time()` adds two clock reads. These costs have not been benchmarked, so measure your player with and without the collector.
- **Target storage.** The queries use existing layout data and do not read back a frame. A configured target still costs memory when you skip drawing it.
- **Scaling.** Changing the target set clears every target to black, so avoid changing the scale each frame.
- **Benchmark samples.** Queries and readback add overhead. Collect a separate run without them.

## Limits

- **Pipeline counts cover the camera draws only.** Shadow passes, post-processing, indirect work and HUD are outside the report. A submitted view can still fail to reach the screen. Keep [GPU and pacing measurements](../examples/game/measure/README.md) separate.
- **`FrameStats` counts what is submitted.** It leaves out GPU time, fragments and overdraw, every pass but the camera draws, state changes, uploads, skinning, memory, culled draws, HUD quads, GPU-driven packets and frames the device drops or rejects.
- **`time()` measures the CPU.** It covers recording, submission and any blocking inside the command. On D3D12 `Device::render` can include display pacing. `Device::renderTo` only records its view, so time `present` as well. WebGPU submission returns before the GPU finishes. Use [the profiler](profiler.md) for the time of the graphics card.
- **Pass the same scene.** Pass the scene that built the renderer and device. Both devices copy `instanceRuns` at construction. Rebuild all three after changing it.
- **View size is not checked.** The collector checks only that each side is a whole number in range, not that it matches the device or target.
- **One collector per thread or per view.** It has no internal synchronisation. `record` does not accept `FramePacket<N>` for N > 0. A host type derived from `FramePacket<>` is accepted.
- **Target storage leaves things out.** It excludes the window, shared scene resources, descriptors, replacement sets, driver costs, the [output pass](exposure.md) linear image and the [bloom pyramid](finish.md#bloom-pyramid). See [limits and recovery](display.md#memory-and-speed).
- **Pacing follows the display.** A cap cannot exceed the display rate under vsync or in a browser. Only caps that divide the refresh rate evenly, such as 60 or 40 at 120 Hz, give equal intervals. Use 0 to run at the display rate, because a cap slightly below it drops an occasional frame. A browser that rounds timestamps coarsely can pace unevenly.
- **Windows sleeps overshoot.** An ordinary sleep can overshoot by a timer tick, often about 15.6 ms. Use a high-resolution waitable timer when that matters. With vsync on, `present` also blocks.

## When it fails

- **A Pipeline snapshot shows `views != 1`.** The submission was rejected or skipped, or a counter overflowed.
- **`record` returns a status other than `accepted`.** It never throws, and only `accepted` changes the totals.

| Status | Cause |
|---|---|
| `gpuDriven` | `packet.gpuDriven` is set, with `Config::gpuCulling` on or off. The final draws are chosen after the packet is prepared, so it cannot predict them |
| `sampled` | `packet.view.sampling` is temporal or progressive. `Device::render` and `Device::renderTo` draw single-sample frames only |
| `wireframe` | A material draws as lines. Edge counts differ between backends |
| `malformed` | Unknown draw ID, a draw whose material or index range lies outside the scene, an instance buffer whose size differs from the scene's draw count, wireframe flags for a different material count, or a view side that is not a whole number from 1 to 16,777,216 |
| `saturated` | A counter would pass `FrameStats::limit`, 2^53, so every value converts to `double` exactly. Call `clear()` |

- **A timed command throws.** The exception propagates and adds nothing.
- **The pacer or scaling is given a bad value.**

| Problem | What happens and what to do |
|---|---|
| Rate other than 0 or 1 to 1000 | The constructor and `setRate` throw `std::invalid_argument`. A failed `setRate` keeps the old schedule |
| Timestamp not finite or beyond 2^32 seconds either way | `step` returns `invalid` and keeps the schedule. Draw anyway and fix the clock |
| Timestamp moves backwards, as after a counter wrap | The schedule restarts and the frame draws. Use one clock per pacer, since mixing two can restart it repeatedly |
| Pause, hidden tab or stall | One frame draws, then pacing resumes on the original grid. Call `reset()` to start a new grid instead |
| Scale of 0, below it or not finite | `scaledTarget` throws `std::invalid_argument` |
| Scaled size over a limit | The size shrinks to fit and keeps its aspect to the nearest pixel. Compare the result with the size you asked for |

- **A new target set is rejected.** A synchronous limit rejection keeps the previous `targetStorage` values.
- **Turn it off.** Omit the final pointer to stop Pipeline counting. Remove the `FrameStats` collector, since nothing else depends on it. Use a `FramePacer` rate of 0 for uncapped drawing.

[Compiled example](../examples/kit-check/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#frame-statistics)
