# Count frame work on the CPU

**Timing and inspection are off** because a blocking readback can hitch and diagnostic channels replace the normal picture. There is no tier entry in `raster.hpp`. With `ENGINE_STUDIO_BENCHMARK` defined consistently in the host and device, set `q.benchmark = true;` in `prepared` and read `pipeline.benchmarkSample()` when ready. There is no Effects field for timing. For single-frame inspection use `q.layerInspection = true;` and `fx.finish.debug = engine::gpu::Finish::layers;` in a separate raster host with [one profile](choose.md#one-profile-without-material-hooks). Restore `fx.finish.debug = 0;` for play.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Pick the counter that matches the way you draw. The HDR Pipeline can report the indexed commands it encoded for each camera. On the forward path, `FrameStats::record` predicts the commands from a prepared packet. Both work on the CPU without GPU queries or readbacks.

## Inspect one camera in Pipeline

Press **G** in [Night Shift](night-shift.md#pause-and-inspect-a-frame). To show the same numbers in your own game, pass a fresh `engine::gpu::FrameStats::Totals` to each draw. Include [pipeline.hpp](../engine/device/pipeline.hpp) and link the device library. For a configured target and its matching view, the call looks like this.

```cpp
engine::gpu::FrameStats::Totals camera{};
pipeline.renderTo(target, view, lights, effects, engine::render::ScenePolicy{}, &camera);
if (camera.views == 1) {
    const auto draws = camera.opaque.calls + camera.transparent.calls;
    // Display draws and camera.pixels in your HUD.
}
```

For the window use `pipeline.draw(view, lights, effects, engine::render::ScenePolicy{}, nullptr, &camera)`. Omit the final pointer to stop counting. See [both paths in Game::draw](../examples/game/game.hpp). Each call overwrites the destination and releases the pointer before returning. Read it only when `views == 1`. Rejected or skipped submissions and overflow leave the snapshot unavailable. Clear snapshots for inactive cameras yourself.

The instrumented encoder observes the actual opaque and transparent camera draws on D3D12 and WebGPU, including material splits and repeated transparency draws. A placement drawn twice contributes twice. Shadow passes, post-processing, indirect work and HUD are outside the report. A submitted view can still fail to reach the screen. Keep [GPU and pacing measurements](../examples/game/measure/README.md) separate.

## Read target storage

After `setTargets`, query the image bytes charged to each configured index. For example, with the three targets from [the HDR camera example](display.md#draw-several-hdr-views), a host that renders the feed and eye while keeping the map ready can report

```cpp
const auto active = pipeline.targetStorage(feed) + pipeline.targetStorage(eye);
const auto idle = pipeline.targetStorage(map);
```

The host knows which views are active. A configured target still costs memory when you skip drawing it. Missing indices return zero. A synchronous limit rejection keeps the previous values. `setTargets({})` releases the set. These queries use existing layout data and do not read back a frame.

D3D12 charges the adapter's allocation sizes for each target's six images. WebGPU charges their logical texel payload. Neither figure includes the window, shared scene resources, descriptors, transient replacement sets or other driver costs, nor a target's [output pass](exposure.md) linear image and [bloom pyramid](finish.md#bloom-pyramid) levels. See [limits and recovery](display.md#memory-and-speed). In [Night Shift](night-shift.md#switch-cameras-without-rebuilding-targets) the monitor is charged once. **G** shows active and idle MiB rounded individually. Narrow views omit the total.

## Predict a direct packet

`engine::gpu::FrameStats` is an opt-in, header-only counter for the direct forward path, where a `render::Renderer<>` prepares a packet and `gpu::Device::render` or `gpu::Device::renderTo` draws it. It reads your scene and the prepared packet. It never touches the GPU, allocates or adds a pass. Include [frame-stats.hpp](../engine/device/frame-stats.hpp). It depends only on the `engine/render` headers, GLM and the standard library, so linking `engine::render` is enough.

Each accepted packet adds to the counters in this table.

| Counter | Meaning |
|---|---|
| `views` | Direct camera views recorded |
| `pixels` | Target width × height from `FrameView::screen`. Shaded fragments and overdraw are outside this count |
| `opaque`, `transparent` | Separate per pass. `instances` is the visible placements, `calls` is indexed draw calls after [instance-run batching](drawing.md#make-one-mark-stamp-it-144-times), `triangles` is `indexCount / 3` × instances and `binds` is material bindings |
| `timed`, `cpu` | Number of `time()` calls and the CPU wall time spent inside them |

The pass counts come from running `render::encodeInstances` with `scene.instanceRuns` on `packet.opaque` and then `packet.transparent`, the same call the D3D12 and WebGPU devices make for a direct packet. The totals predict that direct CPU encoding, including culling holes that split a run and back-to-front transparency that prevents merging. The prediction holds for a successful, unmodified direct submission. It cannot include a frame the device drops or rejects.

The same counters apply to `Device::render` and `Device::renderTo`. Prepare each packet at the size of the surface it draws to, which is the device size for `render` and the target size for `renderTo`. Record once per submitted packet. Night Shift uses direct offscreen targets on both D3D12 and WebGPU.

GPU-driven packets are never counted. When `packet.gpuDriven` is set, `record` returns `Status::gpuDriven` and leaves the totals unchanged, whatever the value of `Config::gpuCulling`. That option only lets `Device::render` draw such packets. `Device::renderTo` always refuses them.

Before counting, `record` also rejects the packets both calls refuse on sampling, wireframe and instance count. Temporal and progressive sampling are rejected, and `packet.instances.size()` must equal `scene.draws.size()` exactly, so a packet with extra entries is rejected too.

## Try it without a GPU

This program builds one indexed triangle with [MeshBuilder](meshes.md), spreads three placements of it across the view and counts 60 frames.

```cpp
#include <engine/device/frame-stats.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/renderer.hpp>
#include <iostream>

int main() {
    using namespace engine;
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

## Use it in a game loop

Keep one collector per view next to your renderer and device. Record the packet you are about to draw, time the draw only when the packet was accepted and report averages at your own interval.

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

`overlay`, `frames` and the interval are host choices. A rejected packet changes neither the counts nor the timing here, so both averages cover the same accepted frames while the game keeps drawing. Call `clear()` to start a new window. Remove the collector to restore the original loop. Nothing else depends on it.

## HUD counts

`FrameStats` excludes the HUD. After `Device::present` succeeds, `device.displayStats()` returns a `DisplayStats` for that last presented frame, with `views` as its `renderTo` calls and `quads` and `batches` for the HUD. These values describe one frame and do not accumulate, so keep them apart from the `FrameStats` totals. They are zero before the first `present`, and `Device::render` does not update them.

## CPU time and GPU time

`time()` takes two `steady_clock` readings around your command and returns that duration in milliseconds. `cpuMilliseconds()` stays empty until one call completes. The measurement covers recording and submission on the calling thread, plus any blocking inside the command. On D3D12 `Device::render` can wait for a frame slot and for presentation, so the figure can include display pacing. `Device::renderTo` only records its view, and `Device::present` submits it, so time `present` as well to cover submission. WebGPU submission returns before the GPU finishes. Neither case reports when the GPU completed the work. Use GPU timestamp queries or a platform profiler for that. A command that throws propagates its exception and adds nothing.

`time()` works independently of `record()`. You can wrap `pipeline.draw` to measure its CPU cost, but no draw counts are available for Pipeline.

## Cap the frame rate and scale the view

[pacing.hpp](../engine/device/pacing.hpp) holds two opt-in CPU helpers that work without `FrameStats`. `FramePacer` tells your loop when to draw. `scaledTarget` sizes a [render target](display.md) below or above window resolution while the HUD stays at native pixels. Neither reads a clock, sleeps or touches the GPU.

This Windows loop body caps drawing at 50 frames per second. `pumpMessages`, `advance` and `draw` are your own functions.

```cpp
#include <engine/device/pacing.hpp>
#include <algorithm>
#include <chrono>
#include <thread>

double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

engine::gpu::FramePacer pacer(50); // 0 is uncapped.

while (pumpMessages()) {
    advance(seconds()); // Your fixed-timestep simulation, independent of drawing.
    const auto step = pacer.step(seconds());
    if (step.status == engine::gpu::FramePacer::Status::wait) {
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
    auto& pacer = *static_cast<engine::gpu::FramePacer*>(user); // Must outlive the loop.
    advance(milliseconds * .001);
    if (pacer.step(milliseconds * .001).status != engine::gpu::FramePacer::Status::wait)
        draw();
    return EM_TRUE;
}, &pacer);
```

Deadlines sit on a fixed grid from the first frame, so a 50 cap on a 120 Hz display averages 50 without drift. A late frame skips the deadlines it missed and reports them in `step.skipped`. There is no catch-up burst.

Call `scaledTarget` at startup and when the window or scale changes. Changing the target set clears every target to black, so avoid changing the scale each frame.

```cpp
// On resize. width and height are the window's native pixels.
if (const auto view = engine::gpu::scaledTarget(width, height, .75f)) {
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

| Problem | What happens and what to do |
|---|---|
| Rate other than 0 or 1 to 1000 | The constructor and `setRate` throw `std::invalid_argument`. A failed `setRate` keeps the old schedule |
| Timestamp not finite or beyond 2^32 seconds either way | `step` returns `invalid` and keeps the schedule. Draw anyway and fix the clock |
| Timestamp moves backwards, as after a counter wrap | The schedule restarts and the frame draws. Use one clock per pacer, since mixing two can restart it repeatedly |
| Pause, hidden tab or stall | One frame draws, then pacing resumes on the original grid. Call `reset()` to start a new grid instead |
| Scale outside 0 to 2, or exactly 0 | `scaledTarget` throws `std::invalid_argument` |
| Scaled size over a limit | The size shrinks to fit and keeps its aspect to the nearest pixel. Compare the result with the size you asked for |

- **Refresh rate.** A cap cannot exceed the display rate under vsync or in a browser. Only caps that divide the refresh rate evenly, such as 60 or 40 at 120 Hz, give equal frame intervals. 50 at 120 Hz alternates between two and three refreshes. Use 0 to run at the display rate, because a cap just below the true refresh rate drops an occasional frame.
- **Early frames.** A timestamp up to 1 ms early, or a quarter period if shorter, counts as on time. This absorbs callback jitter and does not move the grid. A browser that rounds timestamps more coarsely can still pace unevenly.
- **Sleep accuracy.** An ordinary Windows sleep can overshoot by a timer tick, often about 15.6 ms, which delays or skips frames. Use a high-resolution waitable timer in the host when that matters. With vsync on, `present` also blocks.
- **Size limits.** The default side limit is 8192, which every WebGPU device supports. Pass 16384 as the fourth argument on D3D12. All targets share 33,554,432 pixels, so pass each view its share as the fifth argument when you use several.

The [pacing tests](../engine/device/pacing-tests.cpp) use synthetic timestamps. They do not measure a real display or sleep. A passing run prints `pacing: all checks passed`.

## Rejected input

`record` returns a status and never throws. Only `accepted` changes the totals.

| Status | Cause |
|---|---|
| `gpuDriven` | `packet.gpuDriven` is set, with `Config::gpuCulling` on or off. The final draws are chosen after the packet is prepared, so it cannot predict them |
| `sampled` | `packet.view.sampling` is temporal or progressive. `Device::render` and `Device::renderTo` draw single-sample frames only |
| `wireframe` | A material draws as lines. Edge counts differ between backends |
| `malformed` | Unknown draw ID, a draw whose material or index range lies outside the scene, an instance buffer whose size differs from the scene's draw count, wireframe flags for a different material count, or a view side that is not a whole number from 1 to 16,777,216 |
| `saturated` | A counter would pass `FrameStats::limit`, 2^53, so every value converts to `double` exactly. Call `clear()` |

`record` does not accept `FramePacket<N>` for N > 0. For a Pipeline view use the per-camera snapshot above. A host type derived from `FramePacket<>` is accepted.

## Overhead

`record` scans every `packet.wireframe` flag, validates every opaque and transparent ID once, then makes one `encodeInstances` scan with counting callbacks. The cost is linear in the material count plus the visible draws, with no allocation, locks or GPU work. `time()` adds two clock reads. These costs have not been benchmarked. Measure them in your own player with and without the collector. The collector has no internal synchronisation. Use one per thread or per view.

## What it does not count

- GPU execution time, completion time and frame pacing.
- Shaded fragments, overdraw, vertex invocations and depth rejection. `pixels` is only the target size.
- Shadow maps, shadow pages, light, bounce, resolve, display finish, particle and custom passes.
- Pipeline state and index buffer changes, uploads, skinning, descriptor writes and memory.
- Draws culled before the packet. Only submitted IDs count.
- HUD quads and batches. Read `device.displayStats()` for those.
- GPU-driven packets, and frames that `Device::render` or `Device::renderTo` drops or rejects.

## Cost

Queries and readback add overhead. Collect a separate run without them.

## Limits

Check timestamp availability before interpreting a zero.

- Pass the same scene that built the renderer and device. Both devices copy `instanceRuns` at construction. Rebuild all three after changing it.
- `Device::render` also requires the view at the current device size, and `Device::renderTo` at the size of its target. The collector cannot see either, so it checks only that each side is a whole number in range.
- Duplicate IDs are counted as submitted, as the device would draw them. A range whose index count is not a multiple of three contributes the whole triangles only, matching a triangle list.
- `binds` counts the material-run callbacks. Each device sets one material table or bind group per callback.

The [standalone tests](../engine/device/frame-stats-tests.cpp) use a real `Renderer` on empty, repeated and nonrepeated placements, hidden copies and disabled batching. They also cover every rejection with unchanged totals, the 2^53 bound, timing with an exception, and reset. The rejection controls include temporal and progressive sampling and instance buffers shorter or longer than the scene. A passing run prints `frame-stats: all checks passed`.

[Compiled example](../examples/kit-check/main.cpp) · [How this was measured](progress.md)
