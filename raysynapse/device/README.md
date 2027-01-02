# Render a frame on hardware

Start with [the starter frame loop](../../examples/starter/template/main.cpp) for a lit game. If you already have a renderer, [choose how much of the frame RaySynapse owns](../../docs/game-api.md#which-draw-call-should-i-use).

Link `RaySynapse::device` for [Direct3D 12](d3d12/README.md) on Windows, [WebGPU](webgpu/README.md) with Emscripten or [native Vulkan](#try-vulkan). Choose the API that fits your frame loop.

For native C++, the [installed device example](../../examples/installed/README.md) uses precompiled shaders. A [source build](https://raysynapse.com/docs/overview/#integrate-with-cmake) needs Slang on the build machine. Neither path requires Node.js or Python for ordinary native rendering. For WebGPU, Emscripten builds the player and Node.js processes the generated WGSL. The starter and contributor commands also use Node.js.

For renderer contributors, the [private hardware example](../../tools/staging/hardware/README.md) checks upload, indexed drawing, asynchronous readback and recovery without loading an application. The [graph tests](tests/graph/tests.cpp) exercise resource ordering with a CPU encoder. On a graphics card, `raysynapse-fault-tests` [refuses, delays or loses one call at a time](tests/faults/faults.cpp) and compares the next picture, and `raysynapse-program-tests` [removes, damages and exchanges staged programs](tests/programs/check.mjs). Build either by name. These interfaces are internal to the source build.

Both [`Pipeline::draw` and `Pipeline::renderTo`](pipeline.hpp) borrow your scene policy until the call returns. The [view implementation](view.cpp) checks the camera and target, chooses the scene resolution and prepares history before calling the policy. After selection it prepares the render packet and updates the picture statistics on success. A policy can be move-only. The [installed consumer](tests/installed/main.cpp) links both calls and checks how the scene renderer recovers from a throwing policy on the CPU. Rebuild the device library and your application together when updating the headers.

After drawing, read `Pipeline::openSkyState()` and `Pipeline::weatherState()` for the last submitted view. If a camera or surface is pending, retry the same view. A rejected view keeps the last submitted camera, shutter interval and fall direction for rain and snow. Retry with the same weather time and camera pose. A provider history reset preserves shutter motion, including when upscaling was prepared in Off mode. A camera cut, resize or exposure mode change still restarts it. The window and each target remember a one-tick `ViewInput::cut` until that view produces a picture, even when the HUD waits for a target or the view size is invalid. An upscaling refusal updates `upscaleState()` without publishing a new picture. The [submission result](passes/submission.hpp) separates these outcomes. An adapter still has to retain resources for any commands the queue accepted, even when the picture did not reach the screen.

The [forward draw plan](passes/forward-draw.hpp) checks the selected mesh, programs, instance ranges and indirect command buffer. The [loop over the draws of a scene](passes/scene-draws.hpp) then records them through the [recorder](rhi/draws.hpp) of each adapter, as it does for a `Pipeline`. Use `Device` for these draws. The D3D12 and Vulkan `cull.hpp` files are private and no longer installed. The WebGPU header remains available for the [capability check](../../examples/cull-probe/web.cpp). The D3D12 and WebGPU `bend.hpp` headers keep the `BendPass` interface. Link the device library for its encoder. Their private `skinning.hpp` files are no longer installed. For skeletal animation, use [the skinning guide](../../docs/skinning.md) and pass a pose to the pipeline. Rebuild consumers against a clean SDK.

To [enable layered focus](../../docs/game-optics.md#reserve-the-layers-in-your-own-pipeline), set `Quality::focusBlur` and stage the output and focus programs. Read `Pipeline::focusBlur()` after the draw. The backend-specific `focus.hpp` files are gone. Rebuild consumers against a clean SDK and use the pipeline API. One private [pass](passes/focus.hpp) records the seven dispatches and the final composite on every backend.

The camera lends the pass its resolved linear picture and its feedback. Both are whole, single-level colour images. The composite blends into the picture and keeps its alpha. Feedback is only read. Prepare a view before its frame records anything. Another size replaces its images, and a new history binds again by itself. Run `ctest -R "raysynapse-focus-schedule-tests|raysynapse-render-graph-tests" --output-on-failure` in the test build. They check the bindings, the histories, a refusal and the recorded order against the graph.

For [material scattering](../../docs/choose.md), set `Quality::lobes` and `Quality::scatterBlur`, stage `raysynapse_stage_scatter(player)` alongside the lobe programs and use a material with positive `lobes.scatter`. Check `Pipeline::scatterMode()` after drawing. Eligible opaque stock surfaces use two [light pyramids](scatter.hpp). The renderer keeps the soft shadow edge when a target lacks room for the blur, when only blended or supported host surfaces scatter, or when `Effects::scatterBlur` is off. D3D12 and WebGPU now keep their backend-specific `scatter.hpp` files private. Rebuild against a clean SDK and use the pipeline interface on all three backends.

The private [compute encoder](rhi/compute.hpp) checks the resource views, buffer ranges and layout of each dispatch in the [hardware checks](../../tools/staging/hardware/lab.hpp). Shared effects record through the [effect interface](rhi/effects.hpp), which keeps what they give up until the [submission](rhi/pending.hpp) that used it is over. Abandoning an unsent list releases its memory.

Use the public pipeline settings for [sky and clouds](../../docs/open-sky.md) and [fire and smoke](../../docs/volumes.md). The headers named `open-sky.hpp` inside backend directories are implementation details and are excluded from the SDK. The shared [sky](passes/sky.hpp) and [volume](passes/volume.hpp) schedules own the work for a view, and one [effect](passes/smoke.hpp) holds the cells of all volumes, steps them, lights them and draws them over the scene on all three APIs. Keep the current scattering and gas indices valid until submission. A skipped picture can still submit a prefix containing simulation work. Do not replay a submitted step on the next camera. Discard a pending fog history change when recording fails before queue submission. WebGPU rebuilds the affected sky and shelter caches after this failure.

The [smoke composition](passes/volume.hpp) fixes the visible slots and gas images when a view opens. Each group marches back to front and copies the scene only for heat distortion. A blend can reuse layer depth. Call `depthChanged()` after glass or another surface writes depth. The next group rebuilds depth for every visible plume, including disjoint regions left for a later group. Its [layer](passes/smoke-layer.hpp) owns the images, which all views share and which only grow. Run `ctest -R "raysynapse-(volume|smoke)-schedule-tests" --output-on-failure` in the test build for order, refusal and retry checks.

Use the pipeline for [volumetric fog](../../docs/fog.md) and [precipitation](../../docs/rain-and-snow.md). The common [fog plan](passes/fog.hpp) selects the grid, history and integration passes, and one [effect](passes/fog-volume.hpp) records them on all three. The [weather plan](passes/weather.hpp) orders shelter updates, uploads and drop layers, and one [effect](passes/falling.hpp) records them on all three. The [air volume](passes/air-volume.hpp) carries fog, far haze and weather to every program of the camera. The copies of `fog.hpp`, `weather.hpp` and `air.hpp` inside backend directories and the WebGPU `parts.hpp` are no longer installed. Use the common public headers from a clean SDK.

For [persistent fields](../../docs/fields.md), start with [the probe example](../../examples/fields/README.md). The [field schedule](passes/field.cpp) plans state updates and a tagged snapshot, and one [owner](passes/field-simulation.hpp) records them on all three. Poll submitted tags before reusing them. A fourth pending copy is refused. A WebGPU camera wait permits a retry with the same tag. A reported submission failure requires a fresh pipeline and a restored field. Rebuild against a clean SDK and use `Pipeline` for field work. The private D3D12 and Vulkan field implementations, the WebGPU header `field-copies.hpp` and the Vulkan output pass no longer ship as headers. To read values back, set `FieldFrame::copy` and call `Pipeline::pollField` on every backend. Use the common field and display interfaces in the SDK.

The field plan fixes the upload, reset, result buffer and exact snapshot range, tag and slot together. The resolve must read that result and the same inputs as the update. The owner names both, and each adapter binds them to its pixel shader. A snapshot carries a receipt from the constants of its own command list, so memory that an earlier list wrote never counts. Run `ctest -R raysynapse-field-schedule-tests --output-on-failure` in the test build for the recorded order, lost frames, stale copies, graph ranges and retry controls.

| API | Supply each frame | Rendering |
|---|---|---|
| [Device](device.hpp) | A prepared `FramePacket<>` and optional lighting | Forward pass with depth, material maps, direct light and blending |
| [Pipeline](pipeline.hpp) | A `ViewInput`, optional lighting, effects and a draw policy | Owns frame preparation, shadowing, indirect light, HDR and temporal resolve. Optional Windows D3D12 and native Vulkan ray tracing. Photometric raster also draws [several views](#draw-several-views) |

Both use the same [scene and camera](../render/README.md). Load a [compiled asset](../assets/README.md) or supply your own validated scene. [Materials](../materials/README.md) and [skeletal animation](../animation/README.md) are optional libraries.

For a game, add [fog and a flashlight](../../docs/forward.md), draw into [render targets with a HUD and vsync control](../../docs/display.md), skin [on the device](../../docs/skinning.md) and read [CPU frame statistics](../../docs/frame-stats.md) from [FrameStats](frame-stats.hpp). Use [FramePacer and scaledTarget](pacing.hpp) to cap frame rate and choose an internal resolution independently of the HUD. Pass an optional `FrameStats::Totals*` as the last argument to `Pipeline::draw` or `Pipeline::renderTo` for the indexed geometry commands of one camera. Use `views == 1` to check availability. `FrameStats::record` predicts direct forward work separately. Neither counter requests GPU readback. [Night Shift](../../examples/game/README.md) uses the forward Device by default. Start it with `--pipeline` on Windows or `?pipeline` in the browser to use the HDR Pipeline.

With a photometric Pipeline you can also light a room with [local probes](../../docs/local-probes.md). Any Pipeline can add [depth of field and motion blur](../../docs/game-optics.md). On D3D12 and [native Vulkan](#try-vulkan), [keep pipeline data between runs](../../docs/pipeline-cache.md) to let the driver reuse previous work.

Try [debug lines or per-view triangle ordering](../../docs/draw-tools.md) with the same camera. See [live mesh changes](../../docs/streaming.md) for staging limits and map ownership. Target views use fixed texture bindings. Use a single direct draw for live texture overrides.

On Windows `Config::preferLowPower` asks DXGI to try power-saving adapters first. The default prefers high performance. On WebGPU the host requests the adapter before device creation. Pass `powerPreference: "low-power"` to `requestAdapter` there. Verify the selected hardware in either case. See the [two-player timing guide](../../examples/game/measure/README.md).

Use the public pipeline settings for [contact shadows](../../docs/contact-shadows.md). Each [camera](passes/mixed.hpp) describes the depth prepass, lighting work and destination together. Report the live attachments with `Recording::stored` at the end of each early depth writer. A reflection with partial coverage invalidates previous visibility depth. Fill any missing depth before `Recording::sample` runs light points, rays or current occlusion. If encoding fails, discard the recording and start a fresh view. Keep the two history images distinct and provide a separate depth image for each active view. The SDK no longer installs `contact-shadows.hpp` from the D3D12 and WebGPU directories or Vulkan's `occlusion.hpp`. The common contact shadow and ambient occlusion headers remain available. Rebuild consumers against a fresh installation.

For [indirect light](../../docs/indirect-light.md), the [lighting plan](passes/lighting.hpp) checks the whole reserved light prefix, including probe and triangle data. A light layout that cannot be represented exactly by the shader falls back to per-pixel evaluation. The [shadow page plan](passes/pages.hpp) keeps moving casters after cached copies, and one [step](passes/page-steps.hpp) draws the layers on all three.

For [ray-traced shadows](../../docs/ray-traced-shadows.md), set the camera policy with `Quality::tracing`. WebGPU accepts automatic fallback and refuses `Tracing::required` before surface creation. Check `Pipeline::tracing()` for the camera route and `shadowTechnique()` for the actual shadows. A clean SDK installs the common `ray-shadows.hpp` and excludes the private D3D12 header of the same name.

The [camera constants](passes/view-constants.hpp) come from one function. A backend names plain facts of the view in `ViewState`, such as its sample count or whether its history holds a picture. Add a rule for a new word there, not in a backend. The [view plan](passes/view-plan.hpp) then adds what the sky, shadows, occlusion and reflections decide, all before the first command. A backend copies the finished constants to its buffer. The [upscaler route](passes/temporal.hpp) and the [open sky inputs](passes/sky.hpp) follow the same split.

The [camera material pass](passes/material.hpp) checks the camera images and mesh streams before recording depth and opaque draws. It uses the current instances to separate cutouts, keeps glass out of early depth and leaves a host shader without a depth program to its colour pass. The camera can reuse reflection depth only when the two passes cover the same surfaces. Panes, separate thin pieces and materials that read the scene prevent that reuse. D3D12 and WebGPU group consecutive draws by shader. Vulkan selects the material inside its indexed batch.

For [glass and transparent surfaces](../../docs/surfaces.md), keep each scene copy alive until the last material that reads it has finished. The [transparent pass](passes/transparency.hpp) checks the source, mip chain and motion images. It requests a second copy only when later readers need the picture after the first group of draws.

A failed D3D12 fence signal or an asynchronous WebGPU rejection can leave scene history unconfirmed. Stop using that pipeline, recreate it and restore the scene before another draw. This includes a failed provider list after a successful D3D12 scene. A WebGPU prefix can produce this error even when no picture reached the screen. A later draw or exposure query can report the rejection even for a view with manual exposure. A synchronous exception before submission lets the next view rebuild the affected resources. Each view retains its own camera cut after a sky restart.

When [reconstructing a temporal view](../../docs/lighting-motion.md), keep history and exposure per view. A submitted sky or fog update without a picture does not advance the camera's exposure. Follow the active technique and fallback reported by the pipeline.

The [reflection pass](passes/reflection.hpp) prepares the next source, pre-exposure and sample index per output. The [trace](passes/reflection-trace.hpp) is written once for the three APIs. A backend draws the front surfaces and the mirrored camera and lends their images. Publish all three together after the camera submission succeeds. A rejected view keeps the last accepted sample. A measurement view invalidates the colour source. Run `ctest -R raysynapse-temporal-schedule-tests` for cut, resize and retry controls.

To update a direct native integration, rebuild against the matching SDK. `Pipeline::reflectionState()` is unchanged. For code that accessed backend internals, `TracePass::View::past` of an output holds `source` and `frame` together on D3D12 and WebGPU. Replace calls to the old advancing `frame(slot, cut)` with a read of the accepted frame index, using zero on a cut. Advance the pair only when that view is submitted.

The built-in [FSR 3.1](passes/fsr31.hpp) is written once for the three APIs too. A backend creates its programs once for a pipeline and one view for each camera. Ask for a size with `prepare` until it answers yes, then call `accept` in the frame in which your own images change to that size. The accepted size draws meanwhile. `record` returns a ticket. Call `submitted` with it when the queue took the list and `discarded` when the list was dropped, before the next frame. Without `submitted` the next frame reads the same histories again. The constants lie in the upload of the frame, so wait for the flight's last reader before you begin it again. Direct native code replaces the private `Fsr31` class of each backend with this view. Run `ctest -R "raysynapse-(fsr31|reconstruction)-schedule-tests"` for order, retries, cuts and new sizes.

The [provider bridge](passes/upscale-bridge.hpp) reads the previous reflection before clouds and the opaque snapshot reuse its storage. The composite consumes that snapshot before the new reflection can replace it. The [steps themselves](passes/upscale.hpp) are written once for the three APIs. A backend makes the images, lends them with the state in which they rest and calls the upscaler between `compose` and `finish`. The [FSR recording](passes/reconstruction.hpp) names the physical image and buffer slots, initializes each mip on first use and rotates history only on submission. Keep the reconstructed image separate from camera attachments, stock history and the final display target. After abandoning a recording, discard its ticket before retrying on D3D12 or WebGPU. The Vulkan adapter discards it on the next encode. See the [retry and replacement tests](tests/passes/reconstruction-tests.cpp) and the [mixed camera checks](tests/passes/mixed-tests.cpp).

Use the common [display settings](output.hpp) and pipeline API for finishing and [HUD composition](../../docs/display.md). The [output plan](passes/output.hpp) chooses when to retain linear colour and when to apply overlays. The [display pass](passes/display.hpp) is written once for the three APIs. Between `open` and `record` a backend resolves into its picture and draws what belongs under the bloom. Call `submitted` only for a frame that the queue accepted. Run `ctest -R raysynapse-display-schedule-tests` for the readings, a rejected frame and a new size. Rebuild consumers against a clean SDK. The private D3D12 and WebGPU `output.hpp`, `bloom.hpp` and `sky.hpp` files and the Vulkan `outline.hpp`, `page-marks.hpp` and `reflection.hpp` implementations are no longer installed. The common output and outline headers remain available.

The renderer resolves camera history before drawing the thin foreground, rain, layered focus and display mapping, in that order. Outlines and debug shapes follow. The window can then draw the HUD and a [host panel](../../docs/own-panels.md). Use the pixel size, format and white scale from `LastPass::Frame` for this draw only. If the callback throws, the renderer abandons the unfinished picture. Correct or disable the callback before retrying.

<a id="try-experimental-vulkan"></a>
The [point lighting](../../docs/indirect-light.md) schedule decides whether a view has complete depth. Each adapter supplies the availability of its depth programs. Vulkan and WebGPU also report the space left for [contact masks](../../docs/contact-shadows.md#limits) after other lighting allocations. The same selection drives allocation and sampling.

Forward views on a single native command list share a completion signal. The renderer checks every participating resource lease before submitting the first view. If any lease refuses the signal, the whole group stays pinned until queue teardown. The same rule covers focus and field imports recorded together. A failed presentation cannot cancel work already accepted by the queue.

A full picture submission advances the [skinned vertex revision](../../docs/skin-ranges.md) and its owning palette history. A second view borrowing that pose cannot publish it again. The window ends the sharing, also when its picture is refused or held, so the next target poses again. A HUD that is rejected before drawing keeps the frame and its pose open. A provider prefix alone leaves the pose pending. After a presentation error, restore the surface and start the next view with a cut.

## Try Vulkan

Set `RAYSYNAPSE_VULKAN` before adding the engine in a **separate native build directory** to select Vulkan for `RaySynapse::device`. The older `RAYSYNAPSE_EXPERIMENTAL_VULKAN` option still works. A regular Windows build still defaults to D3D12, and browser builds use WebGPU and reject Vulkan. For an [installed Vulkan SDK](../../examples/installed/README.md#vulkan-on-linux-or-windows), point CMake at that SDK prefix and call `find_package(RaySynapse CONFIG REQUIRED COMPONENTS device)`. Setting `RAYSYNAPSE_VULKAN=ON` in the consumer is optional and enforces a Vulkan SDK match. The [capture studio](#studio-captures-on-vulkan) supports native Windows and offscreen Linux builds.

Start with the [runnable desktop and Android example](../../examples/vulkan/README.md). You need a Vulkan 1.1 loader and headers, a graphics and compute queue, and the host Slang compiler on PATH. To use the forward path from an existing CMake target named `player`, add the following.

```cmake
set(RAYSYNAPSE_VULKAN ON)
add_subdirectory(raysynapse/raysynapse renderer)
target_link_libraries(player PRIVATE RaySynapse::device)
raysynapse_stage_forward(player)
```

Vulkan checks depth support for the requested image usage and sample count. Standard depth prefers D32, then packed X8/D24 and D16. Reversed scene depth, shadow pages and weather shelter require D32. Moving pages also need copies in both directions. FSR uses sampled D32 or reports a fallback. For unsupported combinations, try one sample and standard depth or disable the affected effect.

Set `Config::shaderDirectory` to the staged `shaders` directory beside the executable. CMake splits large shader sets into short copy commands for Windows builds. Groups that stage the same absolute shader path on one player share the copy. A different file with the same name still overrides it in declaration order. After a relative path or generator expression, CMake retains all remaining copies. If an older build succeeded but a staged program is missing, reconfigure with the updated package and rebuild the player. Vulkan loads the shared Slang shaders as SPIR-V files with a `.spv` extension. Stage `raysynapse_stage_culling(player)` for GPU-driven forward draws, `raysynapse_stage_hud(player)` for the HUD or `raysynapse_stage_pipeline(player)` for the lighting pipeline. A photometric pipeline also needs `raysynapse_stage_photometric(player)`. Rebuild after changing shader profiles. Keep each backend's staged files with the matching executable. When updating a Vulkan player, rebuild and restage the focus and outline groups together. The sampled integer formats in the three fragment programs now come from the image views. See [the format check](../../docs/progress.md#match-the-sampled-vulkan-image-format).

- Leave the window and surface empty for offscreen rendering. On Windows supply an HWND in `Config::window`. For another window system, include [surface.hpp](vulkan/surface.hpp) and supply `Config::vulkanSurface`. The host supplies instance extension names, creates a surface on the renderer's instance and keeps the window alive until teardown. Provide a destroy callback for window libraries that own that step. The renderer owns the surface, device, swapchain and synchronization. Resize using the drawable size in pixels. Stop drawing when minimized. Catch `VulkanSurfaceLost` when the window disappears during creation, acquisition or presentation. Release the device and recreate it on a live window from the render thread. A graphics device loss still raises `DeviceLost`.
- A `DeviceLost` from a draw, capture, resize or resource update stays available through `Pipeline::lost()`. Recreate the pipeline and its resources. See [graphics failures](../../docs/graphics-failures.md#vulkan) for diagnostics and surface recovery.
- Inspect `adapter()` after construction. CPU Vulkan is an explicit diagnostic via `Config::softwareAdapter`. Set `Config::debug` only with the Khronos validation layer installed. See [Vulkan diagnostics](../../docs/graphics-failures.md#vulkan) for labels, validation and captures. A missing loader, surface or shader is an error. Rebuild the correct profile or install the missing dependency before retrying.
- Try indexed meshes, mapped materials, target views, a HUD and a PNG capture first. The pipeline also draws a reflective shadow map, photometric lighting, cached shadow pages, temporal history and 1x or 4x coverage. Stage the corresponding programs for [skinning](../../docs/skinning.md), sky and atmosphere, SDR metering, bloom and focus. See the [paired test targets](CMakeLists.txt) for the staging calls. The Vulkan pipeline allows up to two submissions in flight when different views can overlap safely. Overlap admission checks accounted per-flight scratch against a 48 MiB limit. Other per-flight resources, driver overhead and unbounded effect allocations sit outside that check. Exceeding the limit drains in-flight work, keeps existing scratch allocated and falls back to flight 0. An out-of-memory failure during overlap setup drains in-flight work, falls back to flight 0 and releases flight-1 edit and picture staging plus any flight-1 instance buffer grown in that call. None asks for that memory again until 300 more views have drawn. Each view still waits for its own prior submission and any shared pose or open sky. Volumes share their cells and constants between flights. They wait for the queue when a box gets other cells, a solid another pattern or the smoke layer a larger size. Painted host pictures use per-flight staging after initial creation. Views also share the lists and the page pool of virtual geometry. Barriers order them, each view keeps its own counters, and lists that longer ones replace stay until the frames that read them are over. Barriers also order the drops of rain and snow and the map of what keeps them away, which all views share, and each flight has its own constants for them. Ray paths, upscaling, host fields, custom resolve or last passes, CPU skinning uploads, first-time picture setup, benchmark mode, captures, resizes and HUD-only presentations drain all in-flight work first. With occlusion culling on a compatible raster view, the pipeline reuses visibility depth through a load-op second pass for newly exposed objects, skipping a duplicate full depth pass before early consumers and loading completed depth into opaque draws. Virtual geometry, ray transport, layer inspection and joint filtering keep their existing depth passes. Automatic exposure and occlusion culling track per-view submission serials so concurrent views keep their own readbacks.
- For depth-only shadow pages, Vulkan groups 32 to 65,536 ordinary casters per clear or load. It keeps cutout tests, host shaders and draw IDs. Updates with at least 512 caster IDs can record on one worker per shadow pool, using an extra command pool per active frame slot and up to 1 MiB of sorting data. Submission waits for recording to finish. If worker creation or optional command allocation fails, the camera thread records the pages. Set `scene.preserveOpaqueOrder = true;` before creating the pipeline to retain authored order and inline recording. Debug shaders, clustered draws and instance runs retain their own paths.
- Vulkan records dirty HUD glyph rows in the same command buffer as `Pipeline::draw`, `Pipeline::present` or `Device::present`. A rejected draw can retry the upload. Budget for staging memory that all effects share and that grows in powers of two. Graphics passes skip duplicate bindings and unused material textures on stock vertex-only depth draws. Budget for replacement resources during scene or profile changes.
- A Vulkan presentation error can arrive after the queue has accepted the camera commands. The renderer tracks those uploads and histories against the accepted serial even if presentation throws. The next camera draw starts with a history cut. Follow the [surface and device recovery instructions](../../docs/graphics-failures.md#vulkan) before drawing again. If the failed submission replaced the window image, draw or present another window frame before capture or benchmark readback. A rejected recording and a render to another target both leave the previous window image available.
- Vulkan places only initial and grown vertex buffers of 64 MiB or more in pure device-local memory when a discrete heap fits them. Initial loads and synchronous updates stage in blocks up to 16 MiB, while small in-place edits up to 4 MiB queue for GPU staging in the next view. Smaller vertex buffers, unified or software adapters, index buffers and baked light prefer [device-local mapped geometry](../../docs/memory.md#separate-graphics-and-process-memory), with ordinary host memory as fallback. Vulkan also shares identical fixed skin rows and can use one [open lamp mask](../../docs/baked-light.md) for a large bake, keeping the dense lamp stream when dynamic vertex stride is unavailable. Direct3D 12 and WebGPU keep their existing buffer placement.
- When light points or shadows need a full depth prepass, Vulkan can [reuse its depth](../../docs/progress.md#vulkan-depth-reuse-and-cloud-shadows) without writing it again in the opaque pass. This uses `VK_EXT_extended_dynamic_state`. Devices without it and paths with partial coverage keep the usual depth writes. No application setting is needed.
- On Vulkan, the pipeline can copy coherent instance uploads of 1 MiB or more while recording the camera. It waits for the previous use of that flight and finishes the copy before submitting commands. Smaller writes, mappings that need flushing, skin staging and systems where the worker cannot start use the serial path. No application thread or extra instance buffer is required. See the [upload and history checks](../../docs/progress.md#vulkan-temporal-sampling-and-instance-uploads).
- For [temporal reconstruction](../../docs/lighting-motion.md), set the scale and history on a photometric pipeline and enable temporal sampling on the view. A camera feed keeps its own history. Vulkan budgets for detail fields and scene copies up front and allocates them on first use. Check `temporalState()` for the actual technique, render dimensions and reserved bytes. The detailed history requires fragment storage writes and enough room for both buffers.
- Use `raysynapse_stage_outlines(player)` with `Quality::outlineSamples` set to 1 or 4. Use `raysynapse_stage_debug_draw(player)` with `Quality::debugDraw`. Both draw over the finished picture before the HUD. The outline mask has its own sample count.
- For a static light bake, stage `raysynapse_stage_baked_light(player)` after the photometric and other camera programs, set `Quality::bakedLight` and supply [baked vertex light](../../docs/baked-light.md). Both dense and [compact](../../docs/baked-light.md#keep-the-cpu-copy-compact) storage work. Include changed bake entries in the vertex ranges of the scene edit. Missing entries use neutral light. For dynamic bounce, use `raysynapse_stage_diffuse_grid(player)` with `Quality::diffuseGrid` instead. With `Quality::ambientOcclusion`, also stage `raysynapse_stage_ambient_occlusion(player)` before the grid. Traced occlusion uses probe geometry and falls back to the high horizon setting without probes. With ordinary shadow pages, automatic light points share probe and occlusion work across nearby pixels. Use `LightPoints::everyPixel` for the reference. Traced contact can still use per-pixel rays at small dimensions. Check `diffuseLight()`, `occlusionTraced()` and `lightPoints()` for the actual techniques.
- Use [the scene edit API](#edit-a-scene-under-its-pipeline) to update geometry, baked light or textures between frames. Small in-place writes defer on a busy device, larger changes and buffer growth wait first, and unedited images, shadow pages and feeds stay live. See the [streaming example](tests/pictures/streaming-tests.cpp) for upload counters.
- Stage `raysynapse_stage_reflections(player)` and enable `Quality::screenReflections`. The current camera traces into the previous picture. For a virtual mirror supply `Quality::reflectionPlanes` as well. Choose the active view profile and read `reflectionState()` to see which technique drew. Low quality, insufficient memory and unmatched surfaces keep the screen technique. See the [moving mirror check](tests/pictures/planar-tests.cpp).
- The [ambient occlusion schedule](passes/occlusion.hpp) selects pixel or point tracing, smoothing and filtering. Check the [camera controls](../../docs/ambient-occlusion.md) with a cut, a moving view and a switch to `LightPoints::everyPixel`. The [lighting tests](tests/passes/lighting-tests.cpp) cover scratch growth, failed resize, fallback and reuse of the last accepted field.
- The [shared visibility schedule](passes/visibility.hpp) checks the depth levels and culling ranges before dispatch. The [cluster walk](passes/cluster-walk.hpp) owns retry order and indirect offsets. The [forward pass](passes/cull.hpp) uses one bounds table for CPU and GPU selection. Rebuild the table after animation and check each upload slice against its own capacity. Preserve the barrier between levels and the handoff from storage writes to indirect arguments. Run the [CPU checks and camera example](../../docs/culling.md) after changing them.
- For [occlusion culling](../../docs/culling.md), stage `raysynapse_stage_occlusion_culling(player)` and use `Quality::occlusionCulling` on a photometric raster camera with shadow pages. The GPU tests the current boxes against the depth of the predicted visible objects. The second draw includes newly exposed objects immediately. Vulkan reserves up to 256 KiB of extra capacity per growing visibility buffer within `maxStorageBufferRange`. Replacing a shared device-local buffer waits for prior use. The depth pyramid keeps its exact size. Inspect `occlusionCulling()` after several frames for the reason or the counts. Small objects use ordinary draws. A depth pyramid that exceeds the storage limit leaves view culling active.
- Use [the profiler example](vulkan/timing-tests.cpp) to collect GPU durations on queues with timestamps. An effect names its own passes, so they are called as on the other backends. [The exceptions](../../docs/profiler.md#limits) are few. Each flight slot keeps its own timestamp query pool and reports completed passes in submission order on later recordings. Keep the recording active through subsequent submissions until in-flight views retire. GPU spans use the CPU submission that waited least for the GPU as an approximate time origin and exclude the final swapchain blit. An unsupported clock leaves CPU counters available.
- For [volumetric fog](tests/pictures/fog-tests.cpp) stage `raysynapse_stage_fog(player)` and set `Quality::fogTile` and `Quality::fogSlices`. For [live smoke and fire](tests/pictures/volume-tests.cpp) stage `raysynapse_stage_volumes(player)`, reserve `Quality::volumes` and call `setVolumes` before drawing. Both use photometric raster. Volumes require independent blending, extended storage formats and RG32F storage images. With 4× sampling they also require sample-rate shading. Choose single sampling if that is the only missing feature. Otherwise leave volumes off.
- For thin strips, supply [the width stream](tests/pictures/thin-tests.cpp) with the scene. The camera composites the marked geometry at output size after reconstruction. Vulkan requires independent blending for colour and motion on this path.
- Stage a [material shader](tests/pictures/painted.slang) with `raysynapse_stage_material(player NAME painted SOURCE painted.slang)`. List `"painted"` in `Quality::shaders` and select index 0 on its material. The [example](tests/pictures/material-tests.cpp) reserves an RGBA8 and an R8 picture. Call `paint` between frames with a stride measured in texels. Overlapping rectangles keep the last write. For the D3D12 control, refresh a changed `doubleSided` flag with `edit({})`.
- For [layered terrain](tests/pictures/terrain-tests.cpp), stage `raysynapse_stage_terrain_layers(player)`. For [transmission and clear coats](tests/pictures/lobe-tests.cpp), stage `raysynapse_stage_lobes(player)` and enable `Quality::lobes`. A [host shader](tests/pictures/behind-tests.cpp) can read the scene with `behind` or `behindAlong`. Use the `VERTEX` option on `raysynapse_stage_material` if it also moves vertices.
- For [scattering](tests/pictures/scatter-tests.cpp), add `raysynapse_stage_scatter(player)` to the lobe build and set `Quality::scatterBlur`. Vulkan and WebGPU use linear clamp filtering. D3D12 blends neighbouring mip levels explicitly to keep depth and light consistent at a [moving edge](../../docs/progress.md#vulkan-diffusion-and-exposure).
- With the photometric pipeline, stage `raysynapse_stage_indirect_light(player)` for [indirect light from supplied rectangles](tests/pictures/indirect-tests.cpp). To add a [field](tests/pictures/field-tests.cpp), use `raysynapse_stage_field(player field-test.slang)` or `raysynapse_stage_field_graph(player field-test.slang)`. Use `raysynapse_stage_resolve(player resolve-test.slang)` for a custom resolve. Match the examples' program sizes and issue `pollField` with the original copy tag and destination size.
- Stage `raysynapse_stage_open_sky(player)` for [sun, air and clouds](tests/pictures/open-sky-tests.cpp). The Vulkan path requires independent blending. Clouds also check storage image formats. Stage both `raysynapse_stage_weather(player)` and `raysynapse_stage_output(player)` for [rain, snow, dust and shelter](tests/pictures/weather-tests.cpp). Enable `Quality::weather` and `Quality::outputPass`. A moving roof needs six stationary observations, sampled every eight views, before it counts as shelter again. See the [sky and FSR checks](../../docs/progress.md#vulkan-depth-reuse-and-cloud-shadows).
- For [virtual geometry](tests/pictures/clusters-tests.cpp), stage `raysynapse_stage_virtual_geometry(player)`, supply the cluster data and select the mesh and error in the draw policy. Check `virtualGeometry()` for the actual technique, reason, residency and counters. Cluster bins select independent or packed lobe maps and bind the scene colour for materials that read behind. The [cluster test](tests/pictures/clusters-tests.cpp) uses both kinds of material and checks a coarse mesh and a moving surface. Devices with too few buffers or insufficient compute limits keep that fallback too.
- For [ray shadows](tests/pictures/ray-shadow-tests.cpp), stage `raysynapse_stage_ray_shadows(player)` with photometric centre-filtered shadow pages. Reserve `Quality::rayShadows` before enabling the effect. Read `rayShadows().drawn` and `rayShadows().reason` after drawing. The [combined shadow checks](tests/pictures/ray-shadow-tests.cpp) exercise the centre-page cameras with grid lighting, baked bounce, host materials and lobes. Stage the matching groups on the same target. Vulkan traces opaque casters at their original widths. Stock cutouts use the same alpha test as Direct3D 12 when the device can index the material textures. Otherwise the [cutouts keep mapped shadows](../../docs/ray-traced-shadows.md#limits) alongside eligible opaque rays. Per-sample masks and widened strips can read maps where the prepass had no camera depth. For four-sample cutouts, add `raysynapse_stage_photometric_cutouts(player)`. Use a separate profile for host shaders. For [ray transport](tests/pictures/ray-transport-tests.cpp), stage `raysynapse_stage_ray_transport(player)` and choose `Tracing::automatic` or `Tracing::required`. Both paths need Vulkan 1.2 with ray queries and acceleration structures. Shading ray hits also requires descriptor indexing for material maps. Automatic transport can use raster lighting when unavailable. Required transport reports an error. Read `tracing()` after construction.
- For [HDR display and captures](../../docs/hdr-display.md), reserve `Quality::outputPass` and stage `raysynapse_stage_output(player)`. Use `Hdr::available` for automatic switching on a Windows HWND. Check `output().hdr` and `output().reason`. External surface callbacks lack a monitor signal and automatic mode stays in SDR. Forced HDR requires an FP16 scRGB surface or an offscreen pipeline. If a swapchain rebuild loses scRGB, the next frame rechecks the format before drawing any views. Automatic mode can resume in SDR. For forced HDR, catch `std::invalid_argument` and call `setOutput({})` before retrying in SDR.
- To draw [your own panels](../../docs/own-panels.md#record-a-vulkan-overlay), set `Effects::lastPass`. Record inside the supplied render pass. This applies to the finished display after the HUD, including HDR.
- Stage `raysynapse_stage_upscaling(player)` after the camera groups for [built-in FSR 3.1](../../docs/upscaling.md#vulkan). Inspect `upscaleState()` for the chosen technique, render size and reason. Signed vendor runtimes are unavailable on this backend.
- For a stable set of materials, try [`Quality::fixedMaterials`](../../docs/shaders.md) to create Vulkan material pipelines on first use. New combinations can stall a draw. Test [edits with reconstruction](tests/pictures/upscale-materials-tests.cpp) before enabling it in a player.
- See [the particle example](../../docs/particle-batch.md#vulkan) for a standalone compute batch and indirect draw on a Vulkan context. The caller provides the graphics pipeline and material.
- Query `localMemoryHeadroom()` for a snapshot of the largest device-local heap if the driver exposes [VK_EXT_memory_budget](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceMemoryBudgetPropertiesEXT.html). A value of zero means the current process has reached its budget. An empty optional means the budget is unavailable. `Config::reservedMiB` counts as used. Leave room for allocations in flight.
- For unsupported options check the reported fallback or turn off the setting named in the error. Check the [test log and remaining work](../../docs/progress.md#bring-up-native-vulkan) before choosing a shipping target.

### Studio captures on Vulkan

From the checkout root, install the workspace packages for the image check with `pnpm install --frozen-lockfile`. Use CMake 3.28 or newer, Ninja, Node 24, Slang and a native Vulkan toolchain. On Windows use a Visual Studio developer shell and add `.exe` to the player path. Pick an empty proof directory. Both commands write distinct files into that directory.

```sh
cmake -S raysynapse -B out/studio-vk -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_BUILD_SAMPLE=ON -DRAYSYNAPSE_VULKAN=ON -DRAYSYNAPSE_MATERIAL_MAPS=ON
cmake --build out/studio-vk --target raysynapse-studio -j 2
out/studio-vk/sample/player/raysynapse-studio out/proofs-vk --map-versions
out/studio-vk/sample/player/raysynapse-studio out/proofs-vk
node tests/vulkan-images.mjs out/proofs-vk
```

The [studio](../sample/main.cpp) prints the adapter and captures the cards, lights and ribbon. The image check compares GPU bends with the control. Windows also exercises a hidden presentation window. Linux captures offscreen. With material maps expect 64 raster images, including five map versions. Hardware ray queries add 50 more. Pass `--require-rays` to the second run to fail if tracing is unavailable, or append `--software` to **both** player commands for a CPU diagnostic. Do not combine these modes. You can pass a separate matching D3D12 folder as the second argument to the image check. For the optional fixed-tick studio and meter, follow [Measure a Vulkan frame](../sample/README.md#measure-a-vulkan-frame).

To compare all 64 raster images with hardware Chromium, activate Emscripten and build its studio with the same material setting. Install Playwright and its Chromium channel or set `PLAYWRIGHT_PATH` to an absolute path to the installed Playwright module. Use a fresh output directory and replace the example name with the full Vulkan adapter name.

```sh
emcmake cmake -S raysynapse -B out/studio-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_BUILD_SAMPLE=ON -DRAYSYNAPSE_MATERIAL_MAPS=ON
cmake --build out/studio-web --target raysynapse-studio -j 2
node tests/vulkan-webgpu.mjs out/studio-vk out/studio-web out/proofs-web-vk "NVIDIA GeForce RTX 4090"
```

The [runner](../../tests/vulkan-webgpu.mjs) compares the packed scene and rig, runs both players and checks the actual browser device before loading each player. It refuses software and ambiguous adapters. Look in `hardware.json` for each device and for the three simulated preflight rejections without payload requests. `images.log` reports the largest channel difference. Preserve a failed folder and use a new name to retry.

With Ninja, Slang tracks the includes used by each DXIL, SPIR-V and WGSL program. A change to a shared file rebuilds its readers. A material edit that changes the required passes also reruns CMake. Other generators use broader file lists. If Slang rejects `-depfile`, use the pinned toolchain and reconfigure in a fresh directory. Run `node --test tools/shader-includes.test.mjs tools/transport-bindings.test.mjs` to check incremental edits, failed compilation and recovery.

## Add effects and batching

The [particle](particles.hpp) and [visibility](visibility.hpp) schedules own kernel order. After changing one, build `raysynapse-dispatch-mirrors` in a native repository build with tests enabled. Run the executable with `--write` from the repository root, inspect the two [browser modules](webgpu/) and the [digests](../../tools/particle-batch/packed.json) of what the particle code packs, and rerun `ctest -R 'raysynapse-(particle-schedule-tests|dispatch-mirrors)' --output-on-failure` in the build directory. A new digest means that [particles.mjs](webgpu/particles.mjs) has to pack the same: `node --test tools/particle-batch.test.mjs` compares it. Standalone engine builds still test the C++ schedule without the generator.

For particle collisions and child rules, use the [interaction plan](particle-interactions.hpp). Choose [managed particle batches](../../docs/particle-batch.md), [lower-level GPU buffers](../../docs/gpu-particles.md), [grid transport](../../docs/flow.md) or [volume scattering](../../docs/medium.md) for your data. The host chooses how to composite the result.

For repeated meshes try [indexed instancing](../render/README.md#draw-meshes) in [Pocket Cosmos](../../docs/drawing.md). Recompile both players and their shaders together. D3D12 adds the local instance ordinal to the first scene draw ID in the root constant. WebGPU passes that ID as the first instance. The switch leaves indirect dispatch and per-object history storage intact.

## Build the studio

From the directory containing `raysynapse`, use a Visual Studio developer shell with a recent Windows SDK, CMake 3.28 or newer, Ninja, Node 24 and `slangc` on PATH. The [studio build](../sample/CMakeLists.txt) generates two coloured cards and a skinned ribbon with built-in Node modules. The first build can fetch GLM and the optional editor's JSON dependency.

```sh
cmake -S raysynapse -B out/studio -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_BUILD_SAMPLE=ON -DBUILD_TESTING=ON
cmake --build out/studio
ctest --test-dir out/studio --output-on-failure
out/studio/sample/player/raysynapse-studio.exe out/proofs
```

CTest covers CPU contracts, including [binding, uniform and input checks](tests.cpp). Run the player separately for GPU verification. The [Windows sample](../sample/main.cpp) exercises a hidden swap chain, writes seven offscreen `frame-*.png` images, then runs the [32 lighting shots](../sample/lighting.hpp) under `light-*.png`. DXR hardware adds 32 `ray-*.png` files. Each backend also writes nine paired `bend-control-*` and `bend-compute-*` views using its own surface. Use a fresh output directory to avoid stale results. To require hardware tracing and enable the Windows Graphics Tools debug layer for the lighting runs, use the following command.

```sh
out/studio/sample/player/raysynapse-studio.exe out/checked --require-rays --debug
```

For the browser activate Emscripten, keep `slangc` on PATH and serve the generated directory on loopback. The editor flag enables the optional material panel.

```sh
emcmake cmake -S raysynapse -B out/studio-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_BUILD_SAMPLE=ON -DRAYSYNAPSE_BUILD_EDITOR=ON -DBUILD_TESTING=ON
cmake --build out/studio-web
ctest --test-dir out/studio-web --output-on-failure
python -m http.server 8080 --bind 127.0.0.1 --directory out/studio-web/sample/player
```

Open the [sample page](../sample/index.html) in desktop Chromium with hardware WebGPU.

- At `http://127.0.0.1:8080/?materials` choose **Pigment0** and reduce **Red** to darken the left card. **Undo** restores it. Use [Export JSON and Import](../materials/README.md#try-a-finish) to keep edits across reloads. Lighting opens its own scene in a separate tab.
- At `http://127.0.0.1:8080/?advanced&studio` compare **Cast shadow** with **Bent ribbon and shadow**, then **Indirect light** with **Emitter off**. The shadow should move with the ribbon and switching off emission should reduce the red bounce. Compare **Temporal filtering** and **Jitter only** over the same five samples. Reload to restart.
- Use `/?bend` for the device deformation pass and `/?bend&cpu` for the reference. Call `await window.draw(1)` to load the ribbon. Shot 2 disables its shadow. Shot 3 bends the opposite way and 4 returns to rest. Draw 5–8 in order to exercise temporal movement, rest and a camera cut. Compare 5 and 8 to check history reset. Reload the page to clear the sequence.
- For repeatable individual shots use the bare page for forward or `/?advanced` for lighting. In the console call `await window.ready` to check the adapter and `await window.draw(4)` to draw a shot. Check `window.errors` after submission. Run sequences in order to populate history.

| Shots | What to check |
|---|---|
| Forward 0–6 | Directional, ambient and point lighting, opaque and blended overlap, resize and return to the original view |
| Lighting 0–5 | Shadow enable, bend and return, bounce with emission on and off |
| 6–14 and 22–27 | Temporal accumulation and ribbon motion, cut at 12 and resize at 13. Compare 6–11 to the same jitter sequence with feedback disabled at 22–27 |
| 15–21 and 31 | On DXR compare reflection off, on and emitter hidden at 15, 16 and 31. Compare the two brush orientations, unlit paint and masked emitter on both paths |
| 28–30 | Move the translucent card right. Compare 29 with the cut at 30 for a trail at the old position |

In the interactive lighting view press **Play** to loop the bend. **Pause** freezes the pose and the time slider seeks within the two-second clip. Choosing an example stops playback and restores that example's pose. Both panels are temporary. Export material changes before closing the page.

## Integrate a player

For a live geometry edit, the [upload plan](passes/stream.hpp) merges dirty rows and checks byte ranges before staging. One [plan of the whole edit](passes/scene-data.hpp) says which buffers grow and sends the rows. A backend makes what can be refused before it changes what a frame reads. Native copies pack the changed rows without copying holes. WebGPU writes the same destination ranges from host memory. Replacement buffers retain the previously published prefix until their last reader completes. Run `ctest -R raysynapse-stream-schedule-tests --output-on-failure` for sparse updates, overflow and retry.

The [skinning pass](passes/skinning.hpp) holds the rest vertices, weights and results of a deformation tail for all three APIs and records its dispatches and copies. Direct3D 12 and Vulkan can split a dispatch where two actors share stored weights. WebGPU uploads expanded rows. A split keeps the original copy range intact. A tail that outgrows its buffers moves into longer ones in the next frame, and a frame that is given up sends its rows again. The [deformation plan](passes/deform.hpp) selects the shared pose for each view and checks a bend. Run `ctest -R "raysynapse-(skinning|stream)-schedule-tests" --output-on-failure` for clipped poses, camera cuts, growth, lost frames, refused memory and bend offsets. See [GPU skinning](../../docs/skinning.md#when-it-fails) for recovery.

The [forward display](passes/forward.hpp) records one view per camera, and [one body for all adapters](passes/forward-device.hpp) puts the steps of a frame in order. It checks target generation and records opaque draws before transparent ones. Transparent draws stay direct even when opaque draws use GPU culling. See [several cameras and a HUD](../../docs/display.md) for a runnable example. Build `raysynapse-forward-schedule-tests` and `raysynapse-forward-device-schedule-tests` in a device build with testing enabled, then run `ctest -R raysynapse-forward --output-on-failure` in its build directory to exercise target replacement, culling fallback and HUD retry without a graphics card.

With a device package installed for the target toolchain, define your executable, link the device and stage the programs for the API you use. See the [standalone first draw](../../examples/installed/CMakeLists.txt).

```cmake
find_package(RaySynapse CONFIG REQUIRED COMPONENTS device)
add_executable(my_player main.cpp)
target_link_libraries(my_player PRIVATE RaySynapse::device)
raysynapse_stage_forward(my_player) # Device, including HUD
```

For `Pipeline`, use `raysynapse_stage_pipeline(my_player)` and the helpers for the features you enable. Call both if you use both APIs. The package includes compiled stock programs. A game using only these programs can build without Slang on its path. Custom [surface shaders](../../docs/shaders.md) and `raysynapse_stage_terrain_layers` compile in the game build and need `slangc` on PATH or `-DSLANGC=<path-to-compiler>`. A browser build that compiles shaders also needs Node, which Emscripten includes. The package includes the shader sources for these helpers.

To produce the package, enable `RAYSYNAPSE_INSTALL` and `RAYSYNAPSE_BUILD_DEVICE`, supply GLM and the host Slang compiler, build the default target and then install. Use a separate build directory and install prefix for each toolchain. Choose Windows for DXIL, Emscripten for WGSL or a native Vulkan build with `RAYSYNAPSE_VULKAN=ON` (legacy alias `RAYSYNAPSE_EXPERIMENTAL_VULKAN=ON`) for SPIR-V. Consuming a Vulkan SDK imports directly with `find_package(RaySynapse CONFIG REQUIRED COMPONENTS device)`, and setting `RAYSYNAPSE_VULKAN=ON` enforces a matching Vulkan SDK. Read `RaySynapse_DEVICE_BACKEND` after import to check the selected backend. If a shader is missing, check the staging calls, reinstall the matching package including its data directory and relink the player.

To [check staging](tests/installed/CMakeLists.txt), configure `raysynapse/device/tests/installed` as a separate CMake project. Set `RaySynapse_DIR` and `glm_DIR` to the directories containing the installed package configurations. Use `emcmake cmake` for the WebGPU build, including when preparing a header-only GLM package. Build the default target. It checks every staged stock program against its installed hash, compiles custom materials with Slang and links a [host with its own bends](tests/installed/bend.cpp). On Windows with Direct3D 12 run `ctest` in the build directory to bend two ranges on the software adapter. Run the first draw separately to check rendering.

For a source checkout, enable the libraries before adding the directory. Use the same staging calls.

```cmake
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
add_subdirectory(raysynapse)
target_link_libraries(my_player PRIVATE RaySynapse::device RaySynapse::assets)
raysynapse_stage_pipeline(my_player)
# Also call raysynapse_stage_forward(my_player) if using Device.
```

The helpers place DXIL files under `shaders` beside the Windows executable or preload WGSL files at `/shaders` in Wasm. Stage your scene pack separately. For production leave `RAYSYNAPSE_BUILD_SAMPLE`, `RAYSYNAPSE_BUILD_EDITOR` and `BUILD_TESTING` off.

```cpp
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/device/pipeline.hpp>

struct PlayerView {
    raysynapse::render::Scene scene;
    raysynapse::gpu::Pipeline pipeline;

    PlayerView(const std::filesystem::path& directory, void* window = nullptr)
        : scene(raysynapse::assets::loadScene(directory / "studio.pack")),
          pipeline(scene, {.width = 360, .height = 240,
                           .shaderDirectory = directory / "shaders",
                           .window = window, .canvas = "#proof"},
                   {.tracing = raysynapse::gpu::Tracing::automatic}) {}

    void draw(float seconds) {
        raysynapse::gpu::Lighting light;
        light.direction = {0, 0, 1};
        scene.updateWorld();
        pipeline.draw({
            .camera = {{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), 1.5f, .1f, 30},
            .width = 360, .height = 240, .time = seconds,
            .sampling = raysynapse::render::Sampling::temporal
        }, light);
    }
};
```

On Windows pass the executable directory and an HWND. Leave the window null for offscreen rendering and call `pipeline.capture(path)` after a draw. For a custom forward `Device` background, set `config.offscreenClear = lighting.clear` before construction. This [D3D12 allocation hint](d3d12/README.md#render-and-resize) has no effect on the colour specified at render time. In Wasm pass `"/"`, create the named canvas and set `Module.preinitializedWebGPUDevice` before loading the module. Request BC compression for BC7 textures. The host owns the event loop, device-loss recovery and surface lifetime. In the browser, wait until [`compiling()`](webgpu/README.md#browser-startup-and-lifetime) is zero before the first frame, so the page does not stand still while pipelines compile. It is always zero on Windows.

For the forward path stage `raysynapse_stage_forward(my_player)` and keep a `render::Renderer<>` and `gpu::Device` on the same scene. Use `device.render(renderer.prepare(input), light)` with `Sampling::single`. To apply a material policy, call `renderer.prepare(input, {}, policy)` or `pipeline.draw(input, light, effects, policy)`.

### Interpret the reflective shadow map timer

When the sun has shadow pages and the frame uses a diffuse grid or probes, the pipeline leaves the single map's caster list empty. Clears and resource transitions can still show up under `Reflective shadow map`. If no grid was built and a sun bounce is requested, the map draws again. Without sun pages, it also supplies direct visibility for surfaces and fog. Check the active `Pipeline::diffuseLight()` and `Pipeline::shadowStats()` alongside [the frame profile](../../docs/profiler.md#find-expensive-draw-or-shadow-work).

## Prepare a second raster profile

Use [the starter example](../../docs/engineering/quality-plan.md#change-coverage-during-gameplay) for changes to scene MSAA (1 or 4) and directional map edge (32–8192). Set `Quality::alternateRaster` to a different pair before constructing the Pipeline. Call `selectRaster` between frames, outside drawing and target batches. A real switch invalidates view history and retains the device, display, scene and HUD. Reselecting the active pair succeeds without resetting history. Unsupported selections return false. Query `rasterProfile()` for the effective pair. With no alternate, only the original pair can be selected.

On a Vulkan profile switch, `pipeline.exposure()` keeps the last completed window reading until the next one arrives. Frame numbers continue across the switch. The new view starts adaptation from a cut. See the [meter control](tests/pictures/upscale-samples-tests.cpp) for manual switches and FSR.

Use direct photometric raster with fixed maps. The [raster options table](../../docs/game-api.md#raster-option-reference) lists the required reservations. The constructor, frame checks and later selection calls read [the same rules](raster-options.def). After editing them run `node tools/raster-options.mjs --write` from the repository root and run the `raysynapse-raster-options-tests` CTest. Host surface shaders and [GPU skinning](../../docs/skinning.md) work. Invalid pairs and incompatible configurations throw at setup. Both profiles share one page pool. To change the fit too, call `selectRaster(profile, cascades, metres)`. Use two zeroes to disable cascades. An optional fourth argument selects a page side of 128, 256, 512 or 1024 pixels. Zero restores the original size. The fifth gives the far reach in metres. The sixth sets the optional depth budget in MiB for [sun tiles](../../docs/sun-shadows.md#reuse-shadows-while-the-camera-moves). A change of pool reallocates the depth array and restarts history. Direct3D 12 waits for the GPU once. `rasterStorage()` reports logical bytes for the window attachments, two histories, sun maps, page pool and targets (including their histories). It counts shared images once and includes idle prepared images. Exclude padding, swap chain, transient effect buffers and scene resources from comparisons with this count. This overload throws `std::invalid_argument` before switching on a bad profile or fit. See the [option table](../../docs/game-api.md#raster-option-reference) for restrictions. Leave tracing, bends, replaceable material maps, atmosphere, cutout sampling, joint filtering, differential motion, separate coverage and layer inspection off. Render targets require a separate Pipeline. Both profiles use the current render size.

For each distinct sample count S, reserve `(20 × S + 16) × width × height` bytes for scene colour, motion, depth and two histories. Add `20 × edge²` per distinct light map. Include presentation, scene resources and driver overhead separately. A resize can overlap the old and new allocations. If creation or device resize fails, recreate with a smaller extent or a single profile. Do not retry allocation inside a frame loop. Stage both shader variants with the [photometric build](../../examples/starter/template/CMakeLists.txt).

## Draw several views

Both APIs draw into your own targets with `setTargets`, `renderTo` and `present`. With the Pipeline, each target keeps separate cuts and temporal history, and perspective and orthographic cameras can share a frame. Add `raysynapse_stage_photometric(my_player)` and `raysynapse_stage_hud(my_player)` after `raysynapse_stage_pipeline(my_player)`, then create the pipeline with `Quality{.photometric = true}`.

```cpp
const std::array targets{raysynapse::gpu::RenderTarget{960, 1080}, raysynapse::gpu::RenderTarget{960, 1080}};
pipeline.setTargets(targets); // Once, and again when a size changes.

// Each frame. The size and camera aspect of each view match its target.
pipeline.renderTo(0, playerView, lighting, effects);
pipeline.renderTo(1, mapView, lighting, effects);
hud.clear();
hud.target(0, {0, 0, 960, 1080});
hud.target(1, {960, 0, 960, 1080});
pipeline.present(hud);
```

- One set can use the GPU memory that is free, or 768 MiB where the driver does not report it. Replacing it briefly needs room for both sets. [`targetStorage(index)`](../../docs/frame-stats.md#read-target-storage) reports the image bytes charged to that index in the current set or zero if absent. D3D12 includes adapter padding. WebGPU reports logical payload. This excludes the window, shared resources and pending releases.
- Every view repeats the directional light pass, scene and resolve.
- Targets need photometric raster without compute bends and with fixed material maps. Share a CPU or [GPU pose](../../docs/stage.md#share-one-gpu-pose-across-cameras) between views. Directional shadows, fog and spots from `setLights` work in every view. Reserve `Quality::shadowPages` to [shadow selected lights](../../docs/display.md#cast-spotlight-shadows-in-every-view) in all of them.
- If `setTargets` reports a limit, the old set still works. A browser answers about the memory some frames later. Until then, and after a refusal, the old images draw and [the state says why](../../docs/display.md#when-it-fails). If `present` rejects the HUD, correct it and call `present` again. If Direct3D 12 reports a failed submission, recreate the pipeline.
- A window that draws a view of its own shows targets too. Put them in the HUD of `setHud`, call `renderTo` for each and finish with `draw` instead of `present`. See [a live view in the HUD](../../docs/display.md#show-a-live-view-in-the-hud).
- Call `setTargets({})` to release the targets.

See the [complete example, device differences and recovery table](../../docs/display.md#draw-several-hdr-views).

## Replace material textures between frames

The experimental `RAYSYNAPSE_MATERIAL_MAPS` option defaults to off. Set it before adding the engine, link `RaySynapse::device`, then enable either `Config::materialMaps` on a forward Device or `Quality::materialMaps` on a photometric Pipeline. Rebuild all targets with the same options. Ordinary players can keep their initial textures throughout. No editor, filesystem or scene-specific names are required.

```cpp
// Scene and slot are valid for the lifetime of the pipeline.
raysynapse::gpu::Quality quality{.photometric = true, .materialMaps = true};
raysynapse::gpu::Pipeline pipeline(scene, config, quality);
raysynapse::render::Texture colour{"Ink", 1, 1, 1, raysynapse::render::Format::srgb8, {34, 101, 218, 255}};
const std::array maps{raysynapse::gpu::MaterialMap{slot, raysynapse::gpu::Channel::albedo, &colour}};
pipeline.setMaterialMaps(maps);
pipeline.draw(view);
pipeline.setMaterialMaps({});
pipeline.draw(view);
```

- Call from the render thread between frames, outside policy callbacks. Supply **all** changed slots on each request. Omitted entries restore original bindings. The last accepted request before drawing wins. Identical source pointers within that request share storage. The host can release source data on return. No scene texture, material factor, draw or persistent asset is rewritten. The host owns history of edits and file storage.
- Supply exact tightly packed mip bytes. Use sRGB8 or sRGB BC7 for albedo, linear RGBA8, RGBA16F or linear BC7 for tangent normals and packed occlusion, roughness and metallic. Request BC support when creating a browser device. Give a material an initial normal texture before replacing that channel. Check the original factor, UVs and tangent frame. Protect cutout alpha and inspect cached shadows after a change. Pipeline resets temporal history on acceptance and invalidates affected albedo caster revisions at draw time.
- A new set can use three quarters of the GPU memory that is free. Where the driver does not report it, the new set and those still in use share 512 MiB for each renderer, or for each shared WebGPU device. Allow for the original scene separately. Windows keeps resources through the last referencing frame fence. Browser builds link `retirement.js` automatically. Set `Module.preinitializedWebGPUDevice` before loading the module. Return to the event loop so submitted work and error scopes can settle. Measure driver usage separately.
- WebGPU copies each accepted image into private storage before the call returns. Reuse the caller's buffer after acceptance. The snapshot uses descending, fixed-size copies to bound the cost observed with some Wasm allocation layouts. Copies and queue writes still consume time. Measure the first edit and repeated multi-channel batches separately from unchanged frames. Restore the original maps with an empty span.
- Invalid input or a synchronous budget refusal leaves the last accepted set intact. Correct the data, reduce the batch or retry after old frames retire. A draw that throws before its commands reach the queue leaves the accepted set to the next one. Treat submission failures and asynchronous GPU errors as fatal to that renderer. Recreate the failed device and renderer from known good inputs. A successful call cannot predict later asynchronous failure.
- Run the [studio](../sample/main.cpp) with the option enabled. On Windows compare `frame-0.png`, `frame-7.png` and `frame-8.png`. On the plain browser studio page run `await window.draw(7)` then `await window.draw(8)`. Only the first print should change, then both should match the originals. A different host should also test full-size replacements, repeated edits, pressure, resize and teardown. No background streaming or atomic disk save is implied.

### Reuse one submitted version

On a photometric Pipeline with the same opt-ins, use a version when the application knows it wants exactly the last set again. For example, an author can compare a new finish with the original while moving the light. The forward Device keeps its usual replacement API.

```cpp
auto version = pipeline.cacheMaterialMaps(maps);
pipeline.draw(view);
if (!pipeline.selectMaterialMaps(version, false))
    pipeline.setMaterialMaps({});
pipeline.draw(view);
if (!pipeline.selectMaterialMaps(version, true))
    version = pipeline.cacheMaterialMaps(maps);
pipeline.draw(view);
pipeline.setMaterialMaps({});  // Invalidate the version and restore the initial set.
pipeline.draw(view);
```

- Cache a **nonempty complete set**. Every cache call takes a fresh snapshot, even at the same address. Change a mip, channel or binding by supplying a new set. The caller can discard its pixels after acceptance. Keep a way to reconstruct them for a cache miss. Never infer identity from a file name or address.
- Keep the opaque `MaterialMapVersion` with that edit. It does not own pixels or retain GPU memory. Only the creating pipeline can select it, after the first successful submission. Pass `false` for originals and `true` for the submitted version. Either success resets temporal history and updates affected alpha caster revisions on the next draw. An empty, foreign, superseded or unsubmitted handle returns false with no change. Draw a pending version before attempting reuse.
- While hidden, the last set still counts against the outstanding allowance. Dropping the handle does not evict it. Any successful `setMaterialMaps`, including an empty one, or a new cache call invalidates the handle. A rejected request leaves the previous state intact. Allow for overlapping storage on replacement. Previously submitted work must still finish before retirement. If space is tight, restore with an empty set, draw and wait for retirement before retrying. Recreate a failed device and upload anew.
- Configure both studios with `-DRAYSYNAPSE_MATERIAL_MAPS=ON`. Run `raysynapse-studio.exe OUTPUT --map-versions` or open the web build with `?versions` and call `await window.draw(i)` for i from 1 through 4 in order. The first and last views show the original. Steps 1 and 3 show blue ink on the receiver, with the original between them. The [studio example](../sample/lighting.hpp) uses a local texture that dies before its first draw.

## Lighting and quality

Both paths use vertex colour, base colour, tangent normals, packed occlusion, roughness and metallic maps, emission, alpha cutoff and sorted straight-alpha blending. The [surface functions](shaders/surface.slang) support coat and brushed finishes. Use finite nonnegative linear RGB, a nonzero direction **toward** the source, ambient light, directional radiance, a world-space inverse-square point light and nonnegative exposure. Set radiance or point intensity to zero to disable that source. Supply clear channels in [0, 1]. Forward clears in display space. Pipeline uses the clear RGB as a linear background and presents opaque output. The optional [display finish](../../docs/finish.md) adds Studio grading, local bloom and inspection to the pipeline. For bloom on moving lights, reserve `Quality::bloomPyramid` with the output pass, stage `raysynapse_stage_bloom` and set `Finish::bloomFilter = BloomFilter::pyramid` ([bloom pyramid](../../docs/finish.md#bloom-pyramid)). Use [single-frame raster inspection](../../docs/finish.md#diagnostic-modes) for mapped world normals (`Finish::shadedNormals`) or estimated albedo detail (`Finish::albedoMip`). This replaces colour in the HDR target and clears history. By default [display mapping](shaders/display.slang) applies `x / (1 + x)` to exposed colour and encodes sRGB into a UNORM target.

Set `Quality::lobes` and call `raysynapse_stage_lobes(my_player)` to draw [glass, cloth and brushed metal](../../docs/surfaces.md#glass-cloth-and-brushed-metal) from `Material::lobes` in a photometric raster Pipeline. Off by default. With it each view keeps a scene colour of `8 × width × height × 4/3` bytes, and the copy into it runs only in frames with a transmissive surface. The forward Device draws the stock surface.

Choose `Quality` at construction. `Tracing::raster` is the default. `automatic` can select DXR 1.1 on D3D12 or [ray queries on Vulkan](#try-vulkan) when the hardware, shaders and selected settings support them. Otherwise it uses raster lighting. `required` throws when unavailable, including on WebGPU. Read `adapter()` and `tracing()` to confirm selection. The [build schedule](passes/rays.hpp) orders mesh updates before the scene hierarchy and the first ray query. A failed instance upload leaves its transform update pending for retry. Shader, device and allocation errors propagate to the host. `shadowResolution` defaults to 1024 and accepts 32–8192 subject to device limits and available memory.

Set [Effects](pipeline.hpp) per frame. Use finite nonnegative strengths and distances.

| Options | Effect and limits |
|---|---|
| `center`, `extent` | Center and half-width of the directional light volume in world units. Extent defaults to 6 and must be at least 0.001. Keep relevant receivers and casters within the raster volume |
| `shadows`, `bias`, `penumbra` | Direct visibility, world-space offset and filter radius. Defaults are enabled, 0.002 and 1.5 texels. DXR uses penumbra divided by resolution as the directional spread |
| `indirect`, `bounceRadius`, `samples` | Sun gather strength, radius in world units and sample count. Defaults are 1, 1.5 and 16. Zero strength or radius disables the gather. Choose 1–64 samples. Scene grids use the same strength and ignore the gather radius and sample count. |
| `reflections` | DXR reflection strength, default 1. Set 0 to skip the reflected ray |
| `feedback` | Upper bound on temporal history weight, default 0.9. Use 0 to disable reuse. Values must be below 1 |
| `packedMotion` | Off by default. Enable when all deformed draws carry previous local positions and packed RGB8 |
| `fog` | Empty, so no fog. A medium in metres lit by the sun through its shadows, the local lights and the ambient. Needs `Quality::fogTile` and `raysynapse_stage_fog`. An empty frame discards this view’s fog history. WebGPU validates the grid including its 64-byte header against the granted device limits at setup, resize and target changes. See [volumetric fog](../../docs/fog.md) |
| `Pipeline::setVolumes` | No fire by default. Boxes of live fire and smoke for the next frames, stepped by the seconds given. Needs `Quality::volumes` and `raysynapse_stage_volumes`. `volumeState()` says what draws and why. See [live fire and smoke](../../docs/volumes.md) |
| `exposure` | Manual by default, using `Lighting::exposure`. `ExposureMode::automatic` meters each view on the GPU and adapts at rates in 1/s. Needs `Quality::outputPass` and `raysynapse_stage_output`. See [automatic exposure](../../docs/exposure.md) |
| `ambientOcclusion` | Off by default. Darkens ambient, environment, probe and bounce light where nearby geometry hides the sky, within `radius` metres. Needs `Quality::ambientOcclusion` and `raysynapse_stage_ambient_occlusion`. Traced contact sizes scratch for the active ray path. Switching to rays at every pixel can grow the buffer and wait on Direct3D 12. See [ambient occlusion costs](../../docs/ambient-occlusion.md#cost) |

`Pipeline::setOutput({.hdr = gpu::Hdr::available})` sends highlights above paper white to an HDR display: FP16 scRGB on Windows, an `rgba16float` canvas with extended tone mapping in the browser. `output()` reports what is in use and why. With `Hdr::available`, each direct draw or `present` counts once toward the 30-frame display recheck, including HUD-only frames. See [HDR display output](../../docs/hdr-display.md).

**Scene-derived diffuse light.** Call `raysynapse_stage_diffuse_grid(game)` after all camera and material programs. Use `Quality::photometric = true`, `Quality::diffuseGrid = true` and `Tracing::raster`. Keep `Quality::indirectSurfaces` off. Start with `fx.diffuseLight = raysynapse::gpu::DiffuseLight::shared;` and `fx.indirect = 1;`. Choose 4, 8 or 16 area samples with `fx.diffuseSamples` (default 8). Low uses two. Both shared and automatic trace the same instance and mesh trees in compute on Windows and WebGPU. An explicit `enhanced` request can use inline DXR 1.1 on Windows. The fallback is shared.

With a diffuse grid the device keeps the light list, shadow pages and probe field at fixed addresses. The triangle trees follow them. The trees start at 256 KiB and the grid starts at 64 KiB. Each grows independently to the next power of two that fits, capped at 12 MiB per group of 512 draws for the trees and 4 MiB for the grid. Points and contact data follow the grid. The buffer keeps its capacity on smaller views. When it grows, the next frame copies the old content into the new buffer. Nothing waits for that, so on D3D12 and Vulkan the old one stays until the last frame that reads it is over. Rebuild consumers with matching headers. No shader binding or pack change is needed for this layout.

When the selected region changes and the mesh arena reaches its limit, the CPU repacks the resident triangle trees. It can reuse a matching tree from the previous packing, even at a different address. The six face samples, two emitter samples and subtree ends move together. During compaction the CPU temporarily holds a second packing up to the tree limit, plus allocation and lookup overhead. The device receives only the changed suffix. Scene edits still invalidate the triangle cache. A new mesh, a transform with different local bounds or a previously omitted mesh can still require work.

After each successful view, `pipeline.diffuseLight()` returns `DiffuseTechnique::off`, `surface`, `rayTraced`, `probes` or `hardwareProbes`. Check `pipeline.diffuseLimited()` for reduced coverage, coarser grids, missing geometry or deformed draws. The solve selects up to `Quality::diffuseDraws` draws, large ones near the camera first, without refusing larger scenes. For GPU skinning it selects with the live animation bounds but traces against the mesh in its bind pose. A scene edit invalidates cached triangle data. A non-shadow-casting mesh can emit light and must still fit the mesh budget. Above 64 enabled draws, expect six directional sites per resident draw. Restage all grid programs, including `diffuse-wide`, when upgrading. `pipeline.diffuseBytes()` reports working storage and peak acceleration payload, excluding driver overhead. Set strength to zero for a zero-return comparison. Omit the reservation and staging call to keep the original binaries. See [setup, costs and limits](../../docs/indirect-light.md#light-a-small-scene) and the [light room](../../examples/light-room/README.md).

[Nearby reflections](../../docs/progress.md#estimate-the-distance-to-reflected-light) lose strength when the receiver lies farther from a bright surface than the probe does. Capture fits a distance to the dominant direction of reflected light, ignoring the distances of animated hits and open sky. The camera and light points apply the same bounded correction. They also account for sideways travel past a compact bright patch. A broad source such as a sunlit floor loses less light. It fades away when directly sampled emitters supply a sixteenth of the light. The next bounce reads the original field. There are no extra rays or allocations.

[Two-sided triangle materials](../../docs/progress.md#light-both-sides-of-a-sheet) block a probe ray from either side. Each side reflects light with its own facing normal. Use `Material::doubleSided` for an opaque sheet. Its back winding no longer counts toward escaping a solid. Closed box proxies retain their inside test. This applies to software and inline probe queries, including the triangles reached by traced contact after its near-hit exclusion. Light points also compare the base and mapped normals, limiting the reflected light a bump can pick up from below the surface. The per-pixel fallback skips that comparison. Shader and CPU records must agree, so rebuild the player and its shaders together.

[Light at an opening](../../docs/progress.md#check-a-skylight-from-the-surface) can reach a probe while the surface lies in shade. Light points check up to eight camera depths toward a concentrated reflection. A nearby surface can be the source, so this takes away at most half the reflection and fades out for sampled emitters. A narrow sky grazing a surface also gets one short visibility test on the coarser grids. It uses the software tree even with inline probe capture. On an incomplete traversal the sky estimate stands. The sky test skips posed meshes. The depth test sees visible foreground objects, including moving ones, and can miss off-screen blockers. These corrections affect the base for traced contact as well. Per-pixel lookups and probe feedback skip them.

**Experimental sky history.** On D3D12, configure a separate build with `-DRAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY=ON` and follow [the paired walk](../../examples/sponza-gi/README.md#check-the-sky-above-the-arch). The option defaults off. It targets the stock single-sample photometric grid camera with light points, shared edge recovery, no environment map, no screen reflections and no sampled emitters. It does not run with the experimental panel solver. Other backends keep their ordinary shaders.

An extra visibility check at the boundary of a narrow sky opening uses the existing point search. Only a confirmed obstruction can contribute. With no lamp colour to store, two bytes of the lamp word carry the blocked fraction. The surface writes a negative luminance correction in opaque alpha. On an unlocked receiver, a negative surround in the detail history stores that correction. Keep all three shader stages together. A stationary receiver with full depth support retains 90% of the previous correction. Other receivers use the current estimate. The resolve writes the ordinary colour history before darkening the displayed result. This approximates the missing energy with a scalar and can over-darken freshly lit stone. Return to the ordinary build if that happens.

**Experimental adaptive resolve.** For a [moving edge comparison](../../examples/sponza-gi/README.md#inspect-moving-bright-edges) build D3D12 with `-DRAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE=ON`. It defaults off and works independently of the sky trial. Stage `raysynapse_stage_output`, enable `Quality::outputPass` and request shared edge recovery. Use the ordinary manual SDR finish with a single scene sample, output history and a smaller raster in both dimensions. Native restart frames, grids outside 50–65,535 tiles, automatic exposure, HDR display, enhanced detail, other upscalers and optical effects such as bloom and sharpening skip the correction.

The output pass ranks 8 × 8 tiles by brightness differences with four neighbours. A stationary tile also gets priority when its current and previous output samples disagree. Revisit the current raster on the top two percent of tiles rounded down. Equal scores keep row order. Partial tiles count toward the budget. Where depth agrees, limit the correction toward the previous brightness. On any stable tile the display can also restore local contrast, attenuated across steep edges. This second operation can reach pixels outside the two percent. The combined shift stays within 4.75 levels before rounding. Neither history receives it. At 1080p the buffer still occupies 320 KiB per allocated output in addition to the linear image. Stage both selection shaders with the new player. Fixed 32-lane devices use wave ballots. Others retain the group scan. If edges flash, rebuild with the option off.

**Experimental sky rim.** With the D3D12 sky history trial, add `-DRAYSYNAPSE_EXPERIMENTAL_SKY_RIM=ON` to [check narrow skylights](../../examples/sponza-gi/README.md#check-transparent-lighting-and-shadow-work). On a confirmed hit near the edge of a small sky opening, the point pass tests one more direction towards the surface normal. Two hits can reduce direct sky before interpolation. The second walk stops at a hit or 192 nodes. Misses, incomplete walks without a hit and explicit emitters keep the existing estimate. This option defaults off and does nothing without sky history. If a partly open surface darkens or flickers on relighting, turn the rim option off and rebuild.

**Experimental grid scheduling.** Try [the native comparison](../../examples/sponza-gi/README.md#time-a-native-grid-camera) on Windows with `-DRAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE=ON`. Stock single-sample D3D12 photometric grid shaders with centred pages defer direct sunlight until visibility selects the centre or the filtered footprint. The regular bare camera reads two adjacent points at a time in the original order. The scheduled D3D12 point and field shaders fold both probe coordinates together. Scheduled single-sample points fetch four visibility planes before decoding them and skip zero-weight radiance loads while retaining interpolation support. The regular front shader omits widened gradients and skips clustered draws. With the optional `solid-page-vs.dxil`, eligible solid sun casters use a position-only pass. Masked draws keep the coverage shader. Signed alpha risk, vertex or texture edits, custom materials and clustered geometry can disable the shortcut. Missing bytecode restores ordinary page drawing. Single-sample contact unrolls the eight point reads without dropping either depth layer. A smaller shader handles front surfaces with light points, ambient occlusion, no local lights and zero coat and grain values throughout the draw range. The CPU checks the final instance values. The previous shader handles other ranges, upscaling integrations and missing optional bytecode. The native supersampled resolve also tests the entire border of each cubic filter against one depth mask before doing the filter. Its inner four samples still determine support. On D3D12 the scheduled resolve selects the depth test once per parent pixel for all 25 taps. The four child histories still use their own motion support and cubic weights. Compiler unrolling can change rounding. Compare a moving edge at native resolution as well as a stationary frame. With the blend trial below enabled too, native temporal views can use the same depth fit as edge recovery. Rebuild with scheduling off to restore the previous shaders and restrict the fit to recovery. The panel experiment, custom shaders and other backends stay unchanged. Keep shader files with their matching build.

**Experimental light points on blends.** Build the [D3D12 comparison](../../examples/sponza-gi/README.md#check-transparent-lighting-and-shadow-work) with `-DRAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS=ON` to try the stock photometric grid pass with centred shadow pages. This defaults off. During single-sample edge recovery or the native trial above, a non-emissive blended surface without separate emitters can borrow indirect lighting from nearby, similarly oriented depth samples. The shader compares depth at the sample's own pixel. Support fades to zero by 5 cm behind or 2 mm in front. Materials separated by less than this can still exchange light. A weak fit uses the full probe lookup. Reflection views, custom blends, the panel trial and other backends keep their ordinary path. Inspect thin overlays in motion and rebuild with the flag off if a highlight changes.

**Experimental contact reuse.** Independently add `-DRAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE=ON` to the [D3D12 comparison](../../examples/sponza-gi/README.md#inspect-moving-bright-edges). It defaults off. With shared edge recovery, single-sample reduced raster, valid histories and hardware contact rays at probe light points, the contact pass can evaluate the current point's directional lighting at its rounded normal. The packed fit includes local transmission, so compare blocked surfaces and narrow openings. The hit still queries the probe field. Native frames, reflections, resets, separate emitters, the panel trial and unsupported paths retain ordinary shading. Rebuild the player and shaders together with the option off to isolate unexpected shading changes.

[When sunlight returns](../../docs/progress.md#renew-a-reflection-after-sunrise), the first few new rays can point toward the wrong blocker. If both solar and total power rise by more than a quarter of the larger total, light points suspend the depth check for reflected light. The check fades back in over passes five through eight across all four probe levels. A partial update does not count. A large drop in solar power or replacing the field clears the counter. Sky visibility still applies. This reuses the normal probe updates.

Rebuild and stage `raysynapse-grid-shaders` with the player. Keep `diffuse-snapshot` and `diffuse-field` together. During the [initial software solve](../../docs/progress.md#reuse-geometry-when-a-probe-step-rounds-away) a stationary probe reuses its first intersections and sun visibility. If a placement step rounds back to the same stored position, the probe can reuse the directions it already traced there. A change of position invalidates them. This uses the existing snapshot buffer. Rays still gather new light on every pass. A mover in the field or a hardware tracing request keeps full traversal. A later draw always starts with fresh geometry tests. [Time the first draw](../../examples/sponza-gi/README.md#replay-a-light-change) before deciding when to show it.

Light points now read depth for both placement and probe lighting. At four samples the latter needs `point-probes4` in addition to the single-sample `point-probes`. Use the same build for both and check `Pipeline::lightPoints()` after changing sample count. [Replay the opposite aisle](../../examples/sponza-gi/README.md#check-the-vault).

[Nearby folds](../../docs/progress.md#keep-reflections-behind-folds) can hide a probe even when their tangent planes miss the receiver. If most of the probe's depth samples in that direction hit a static surface well before the receiver and in front of it, reduce the light the probe contributes. Ease that correction if the offset used to avoid self-shadow points away from the true receiver. Keep the probe's weight in the average so a bright probe on the other side cannot take its place. Thin gaps and deep folds can still leak or lose light. Inspect the [side aisle](../../examples/sponza-gi/README.md#check-reflections-at-the-curtain) with and without probes.

Restage the capture and read shaders together and reset the field when replacing shaders. In a full probe record the low half of word 523 holds either the nonnegative lamp mean or the negated range weight. In the second case the lamp mean comes from the packed lamp colour in word 525. The smaller snapshot, asset format, host interface and technique selection are unchanged.

[Narrow sky openings](../../docs/progress.md#check-the-sky-from-the-wall) get a second visibility test at the surface. The camera and light points read four stored hit planes at the end of a short segment toward the sky. When that direction is concentrated and the endpoint remains partly open, they read up to four more [halfway along it](../../docs/progress.md#catch-a-ceiling-between-samples). Both tests use the same cached rays. A static ledge can block sky without removing reflected light. Broad sky, moving blockers and capture feedback skip this correction. Thin trim can still leak. Rebuild and restage camera, point and occlusion shaders together. [Check both sides of a ledge](../../examples/sponza-gi/README.md#check-the-shade-under-a-ledge) before changing ambient power.

For [small skylights above the horizon](../../docs/progress.md#check-a-skylight-above-the-horizon), probe light points can also trace from the receiver against the same software geometry. At an edge or ridge, adjacent depths weaken that test. The first 192 node visits carry full weight. Up to 64 further visits can confirm a blocker at diminishing strength. This [visibility bound](../../docs/progress.md#keep-the-ceiling-shadow-steady) only applies to the small opening. Other rays still use their own distance and visit limits. Where the surface supports a narrow opening, [blend the square roots of sky visibility](../../docs/progress.md#blend-sky-under-small-openings) within each probe level. Squaring the result reduces spill when a few probes see sky. Keep whichever estimate blocks more light. A miss can still leave this interpolation correction in place. Check a sun switch for local darkening steps. Compare with `LightPoints::everyPixel` at the cost of evaluating probes per pixel.

[Stationary probes](../../docs/progress.md#keep-stationary-probes-stable) count back hits over all 256 directions to decide whether they are inside a solid. This avoids rejecting an otherwise usable probe on alternate draws. Tracked motion, posed meshes or 16 back hits in one phase keep the immediate 32-ray test. Moving to a new site starts a fresh count. Rebuild and restage the diffuse grid shaders together. [Check a stationary camera](../../examples/sponza-gi/README.md#check-a-stationary-camera) to compare phases.

[Sudden turns of a bright sun](../../docs/progress.md#refresh-the-view-ahead-after-a-sun-turn) refresh half the field per leading draw for 16 draws. The trigger compares the distance between unit directions times the lower sun power with a quarter of the higher total light estimate. Slow turns and weak sources retain the usual stagger. Power jumps still refresh all four levels. The extra work can persist under repeated turns.

A level perspective view without a cut, posed mesh or tracked mover starts with the eight columns facing the camera at every scale. The opposite eight follow. If the eye, direction or leading target changes after `k` forward draws, the next `k` draws cover the opposite half. The remaining draws use whole pairs of levels. Vertical and orthographic views keep the whole pairs throughout. A newly wrapped slot can still need several regular updates to settle. Rebuild consumers after a header change and stage the snapshot and capture shaders together. Use the [Sponza replay](../../examples/sponza-gi/README.md#replay-a-light-change) to check recovery and cost. Set `Effects::indirect` to zero to compare without bounce.

When a probe level supplies almost all the light, the shader stops sampling coarser levels. The small unused fraction stays inside the field. Only the outermost boundary fades to unoccluded sky. Rebuild and restage the diffuse grid and camera shaders together. The [closed house test](../../docs/progress.md#keep-the-sky-out-of-closed-rooms) separates sky from direct sun.

The [solve](passes/diffuse-light.hpp) is written once for the three APIs. Every probe sees the completed field from the previous pass. Before each update, `diffuse-snapshot` copies the data read from neighbours in the levels being updated. Other levels stay readable in place. The copy reuses the space that light points and contact shadows occupy later. It needs 2,195,456 bytes per level, up to 8,781,824 bytes for all four. With light points at 1080p the existing space suffices. The backing buffer retains its high-water capacity. `diffuseBytes()` counts the larger of the active probe copy and light points once for the view. If the shader is missing, rebuild the player with `raysynapse_stage_diffuse_grid` and replace the old shader directory with the matching staged set. [Check repeatability](../../docs/progress.md#give-every-probe-the-same-previous-light).

### Texture colour at indirect hits

Set `Quality::diffuseTextureMips = true` with `diffuseGrid` to try bounced colour from stock material maps. This experimental option is off by default. It runs on the CPU before the shared light upload. It changes the RGB return at a secondary hit, keeping the camera shading, visibility, geometry, sample counts and buffer layouts intact.

For a complete `srgb8` albedo chain, decode the 1×1 RGB texel to linear light and multiply the instance colour. For `rgba8` ORM, multiply the metallic factor by the blue channel. The diffuse share is one minus that product. An unlit surface still contributes no diffuse return. There is no texture lookup per ray. Deferred pack readers must [keep the last texel](../assets/README.md) at load. Rebuild consumers for the new source interface.

If any necessary map lacks a usable tail, the entire material uses factors. That includes block compression and partial chains. Custom shaders and pipelines with `materialMaps` use factors as well. A single colour cannot follow atlas regions, holes or metal patterns. Use the existing path there and compare [the two modes](../../examples/sponza-gi/README.md#try-textured-bounce).

### Hardware traversal for probes

[Set the preference](../../docs/indirect-light.md#try-hardware-tracing-for-probes) on an existing raster pipeline with a diffuse grid. The default remains software. D3D12 stages `diffuse-field-trace.dxil` with the grid and loads the matching variant on demand. A missing file is a staging error. Rebuild the executable and restage its shaders together after the change to `Effects`.

The experimental request has two ways to build the DXR 1.1 hierarchy. With original meshes the enhanced surface solve and probes can share all draws, including hidden ones, up to 262,144 triangles. When a blocker uses a simpler indexed mesh, probes can build from the exact selected rigid spans instead, up to 524,288 triangles. The build and the hit shader use the same compact index stream. Both paths must fit the lesser of 64 MiB and the available local budget, including scratch and uploads. Only selected blockers participate in probe queries.

Rigid transforms can change. A different compact selection, including a change of blocker membership or index range, uses software until the stored selection returns or an edit invalidates the hierarchy. A skinning setup, a selected deforming mesh, an incomplete upload, a missing tree or a cluster cut also keeps the field on software. After an incomplete append, recreate the pipeline from a complete scene. A refused hierarchy can retry after a scene edit. Rebuild callers together with the library.

`Pipeline::diffuseLight()` reports `hardwareProbes` for a field last updated with inline queries, `probes` for software and `off` when the view draws no diffuse grid. Only leading views update a field. `diffuseBytes()` counts the retained hierarchy even after a switch. Use separate fresh pipelines to compare memory. See the [experiment](../../docs/progress.md#trace-the-probe-field-with-dxr).

With traced contact at light points, a view updating hardware probes can borrow that draw's hierarchy, vertices and matching index stream. Ambiguous close hits retry on the shared tree. The separate panel build, per-pixel evaluation, WebGPU, a view reusing a field and a missing optional query file keep software contact. A corrupt file is an error. Rebuild and restage `raysynapse_stage_ambient_occlusion` with `raysynapse_stage_diffuse_grid` to install the new 1× and 4× shaders. Neither `occlusionTraced()` nor the last probe technique identifies which contact shader ran. Check the ambient occlusion dispatch or compare with the [software control](../../docs/progress.md#reuse-probe-geometry-for-contact).

If the nearest triangle is a back face inside the mesh tolerance, an inline query visits triangles on the original segment. It checks winding, coverage and distance in the same centred frame as the software tree. [Unsupported geometry and uncertain hits](../../docs/progress.md#look-past-a-close-back-face) keep the software retry. At narrow skylights both players use the [same receiver test](../../docs/progress.md#check-the-support-for-a-small-skylight) for light points.

### Probe updates

When a rigid blocker appears or disappears, the window can refresh nearby cached rays using the same boxes as object motion. This handles up to four nearby changes per update in complete sets below the draw cap. Objects 0.2 to 3 m across their longest axis qualify. A full grid replacement, a jump, a deforming object or a larger span keeps the usual schedule. The first draw can still show the old shadow. See the [removal test](../../docs/progress.md#clear-the-shadow-of-a-removed-object).

With `DiffuseLight::probes`, a settled probe inside a moving box can move and replace its 256 cached directions in one update. The shader checks for a clear exit within the existing displacement limit of 45% of the spacing per axis. This costs extra ray tests near recent motion and keeps the probe buffer size unchanged. See [measured device memory](../../docs/progress.md#keep-a-probe-beside-a-moving-box). A failed exit or an arbitrary triangle mesh keeps the usual solid test. Restage `diffuse-field` on both players. See [probe lighting](../../docs/indirect-light.md#light-a-level-with-probes).

When the view driving the probes moves at least 96 m along X or Z, or 48 m along Y, even the coarsest grid loses all overlap. During the 30-draw cooldown between settling bursts, a disjoint move replaces all four levels on draw one. Draws two and three each update the nearest level four times. Draws four through ten update every level once each. This costs up to 8,192 probe updates per draw. New cells need eight updates in place to contribute. Nearby light can return on the third draw. Moving probes and distant light can take longer. A follower view does not spend the refill budget. The origin and schedule advance on submission. The [room check](../../examples/kit-check/README.md#automatic-diffuse-light) compares a 768 m cut and return with a 780 m control.

### Other lighting options

For local shadows on a separate photometric camera, `Tracing::automatic` with `Effects::traceLocalShadows` can select raster pages. Read `pipeline.shadowTechnique()`. Use `Tracing::required` for a hard requirement.

**Screen reflections.** For a photometric raster pipeline stage `raysynapse_stage_reflections(game)` and set `q.screenReflections = true;`. Select `fx.reflections = 1;` before drawing or zero to skip it. The shared pass works with `q.lobes`, registered surface programs, contact shade and temporal reconstruction. After each draw check `pipeline.reflectionState()` for the active technique, target index (`UINT32_MAX` for the window) and local probe. An empty `Quality::reflectionPlanes` or explicit `ReflectionTechnique::screen` uses the shared path. With automatic selection the pipeline copies the supplied rectangles during construction. Centres and positive half extents are in metres. The normal and tangent must be perpendicular unit vectors and `maxRoughness` must be in [0.05, 1]. Invalid inputs throw `std::invalid_argument` naming `Quality::reflectionPlanes`. The closest eligible visible plane uses the per-view mirror if it fits. The state then reports `planar` and the zero-based plane index. `movingMirror` indicates a matched mirror grid for moving solids fully inside both views. `glassFallback` means a reconstructed view with lobes keeps the room or sky reflection on a pane while transmitting the reflected floor. `roughFallback` means the broadest footprints can use the room bake or sky. This flag describes the available path for this plane, even if a particular frame contains no rough pixels. On low, without an eligible plane or without memory for the reservation, it reports `screen` and `UINT32_MAX`. Leave atmosphere and alternate raster off. For a room under an open sky, provide equally sized sky and room atlases through `q.environment` and `q.probeEnvironment`. Set `fx.probes` to the baked box for that view. Outside the box the fallback shows the sky. A moving source outside the image can vanish. See [setup and limits](../../docs/reflections.md) and [the compiled example](../../examples/district/main.cpp).

**Baked static light.** Call `raysynapse_stage_baked_light(game)` last and set `Quality::bakedLight = true`. The camera then reads dense or compact [baked light](../../docs/baked-light.md#keep-the-cpu-copy-compact) per vertex, `DrawStyle::baked` per draw and `lights::Light::bakedLamp`. Without the setting the constructor refuses a scene with values and names both calls. See [baked static light](../../docs/baked-light.md).

For occlusion at light points, Direct3D 12 decodes a 12 × 12 neighbourhood once per 8 × 8 workgroup. The two surfaces share 12,672 bytes of group memory. The last group fills the border before any out-of-view lane returns. WebGPU gathers directly. Both keep the same ray budget, bindings and temporal history. Restage `ambient-occlusion-point-smooth` with `raysynapse_stage_ambient_occlusion` when rebuilding. See [measurements and controls](../../docs/progress.md#share-light-points-within-a-group).

[Traced contact on a cut](../../docs/progress.md#keep-contact-on-the-first-frame) can use the current depth at light points. Check `pipeline.occlusionTraced()` and `pipeline.lightPoints().occlusion`. When both are true and the view has no active mirror, a draw without a valid field traces before shading and reads its own result through the camera header. Only this first draw uses two thirds of the requested strength. The next draw reads the same field at full strength. With valid history the trace runs after shading as usual. Per-pixel traces wait for camera depth and leave the first draw unshaded. Look for grain or a brief loss of contrast in the [Sponza walk](../../examples/sponza-gi/README.md#replay-a-light-change).

With traced contact enabled, read `pipeline.occlusionTraced()` and `pipeline.lightPoints().probes` after the draw. Both return false when the view stops using probes, including a draw with `fx.indirect = 0`. High screen-space occlusion can still use light points. Restore a positive indirect strength and `DiffuseLight::probes` to trace again. See [ambient occlusion](../../docs/ambient-occlusion.md).

To try [separate visibility for a rectangular light](../../docs/ambient-occlusion.md#try-one-rectangular-light), configure with `-DRAYSYNAPSE_EXPERIMENTAL_PANEL_GI=ON` and rebuild the device and staged shaders together. The option defaults to off. `pipeline.lightPoints().panel` reports whether the last draw traced the panel at light points. The camera reads that field on the next compatible draw. Switching to `LightPoints::everyPixel` restores the ordinary per-pixel trace. Never mix shader directories across builds.

On a restart the first panel trace uses probes for distant bounce and corrects nearby hits. With a matching history it can trace farther. The [history word](shaders/panel-history.slang) still takes four bytes per pixel. Fully open and blocked samples store 11 bits of bounce brightness. Partial shadows keep eight and have 112 intermediate visibility levels. A 13-bit logarithmic depth and the dominant world normal axis separate a floor from a moving side at similar depth. Equal previous and current depths in the half-precision motion target use the receiver depth for reprojection. If bilinear taps fail, the camera can also check pairs three and four pixels away in four directions. These cost at most eight more reads. The filter and camera check the layout tag before using the pair. A mismatched panel falls back to the probes. Restart the player after restaging shaders so the camera never reads a field from an earlier build. Inspect the wall and sphere on return in the [room check](../../examples/kit-check/README.md#indirect-light). Moving shadows can lag and partial shadows can still look grainy.

**Supplied diffuse return.** Set `Quality::indirectSurfaces` and stage `raysynapse_stage_indirect_light` to replace the sun gather with [indirect light](../../docs/indirect-light.md#keep-a-supplied-panel-list) from `Pipeline::setIndirectSurfaces`. The copied rectangles block light on both sides. The front reflects the sun and local lights and can emit. Strength and radius use `Effects::indirect` and `bounceRadius`. Choose 1–8 cells per axis with `indirectGrid` (default 4). An active draw rejects grid² × reflecting or emitting rectangles × all rectangles above 256 before submission. Retry with a smaller grid or list. Empty gives no dynamic return. The [compatibility table](../../docs/game-api.md#which-features-work-together) lists refusals including alternate raster, separate coverage, live material maps, compute bend and fog. Use the same origin as the view. For glossy receivers add `raysynapse_stage_reflections` on the same target and set `Quality::screenReflections`. A cut resets the reflected image and keeps the current diffuse return. To combine contact shade and reflections, also stage `raysynapse_stage_ambient_occlusion`, reserve `Quality::ambientOcclusion` and build the combined material variants.

**Raster.** The [light pass](shaders/transport.slang) renders directional-light depth, normals and outgoing light. [Filtering](shaders/bounce.slang) uses nine shadow taps and samples a rotating disk on this reflective shadow map to approximate one diffuse bounce. Only the nearest surface seen by the light contributes at each texel. Thin geometry can leak light. The point light is unshadowed. The light pass still runs with direct shadows off.

**DXR.** [Inline queries](shaders/queries.slang) test cutout coverage, trace directional and point visibility, sample a diffuse hemisphere and trace a rough reflected direction. The outgoing light estimate at a hit includes direct lighting and emission. This is a bounded one-bounce estimate. Misses return black. Directional visibility and reflection rays travel up to twice the extent. Blended surfaces are excluded from secondary shading.

**Temporal.** Select `Sampling::temporal` to accumulate linear HDR history. The [resolve](shaders/resolve.slang) removes projection jitter from motion, rejects depth mismatches and clamps history against a 3 × 3 neighbourhood in YCoCg. Motion and partial coverage reduce reuse. Blended fragments invalidate history at covered pixels. `Sampling::single` disables history. Both paths require filled, direct draws. Pipeline rejects progressive accumulation.

### Draw thin geometry

For photometric raster supply [local widths](../render/README.md#supply-the-width-of-a-thin-mesh) before creating the pipeline. The physical programs include the foreground vertex and composite variants. The stream costs 32 bytes per vertex. A scene with mixed draws also needs four bytes per index in each distinct range that contains a marked triangle. The camera keeps the unmarked triangles of that range in the opaque pass. Separate foreground draws from their backing to avoid this extra buffer. Rebuild and stage them together. Without temporal reconstruction the input draws after the opaque surfaces with depth testing. With reconstruction the foreground reuses the camera attachments at output size and compares each sample to resolved axial depth. It contributes to the displayed image and the exposure meter, outside the background history. Standard opaque materials only. Leave atmosphere, alternate raster and compute bend off.

Read `temporalState()` after submission. With one scene sample and reconstruction, `splitCoverage` indicates that planar strips can shade two half-pixel bands. A smooth lighting change (`Effects::continuousLighting`) keeps one weight. `radialCoverage` indicates one weight for the foreground of a view with fully marked rigid rods. `solidFallback` indicates a mixed or posed rod remains in the opaque pass. It can coexist with separate strips in the same scene. With one sample at 67% and no usable width draw, `solidFallback` selects `stock` at output size. A native one-sample camera using planes without lobes or marked widths also selects `stock`. The choice precedes plane culling. A switch resets history. `recovering` indicates the sampling cycle after a cut.

If a game switches a marked mesh to a surface shader, cutout or lobe, the camera uses the complete original geometry with its new material. Switching back restores the width pass. Temporal foreground pixels bypass focus, shutter and local bloom. Use ordinary geometry for depth, motion and lighting inspections because a covered foreground pixel can retain its surface colour there.

Texture replacements can mark draws for shadow refresh if the instance, material and index range stay the same. Recreate the pipeline for topology or width edits. `Pipeline::edit` rejects geometry changes with a width stream. Drawing and editing both reject a stream added, removed or resized since construction. To restore ordinary rendering, clear `scene.thin` and construct a new pipeline.

### Reconstruct a temporal view

When GPU skinning is enabled, stage the entire `raysynapse_stage_skinning` group again after updating the engine. D3D12 uses `skin.dxil` by default and `skin-posed.dxil` for reconstruction or motion across a shape change. WebGPU shares `skin.wgsl`. [Compact weights](../../docs/skinning.md#share-weights) select `skin-four.dxil`, `skin-four-posed.dxil` and `skin-four.wgsl` respectively for up to four active weights. Otherwise select the corresponding `skin-pairs` variants. They retain all eight weights and put two 16-bit palette indices in each word. All use the `skinVertices` entry. A missing selected shader fails during creation. Rebuild and restage the player.

For [experimental reconstruction](../../docs/lighting-motion.md), create a photometric raster Pipeline with `quality.temporalScale = TemporalScale::percent67;` and draw a temporal view at the output size. The same setting works on D3D12 and WebGPU. `off` retains stock sampling. `native`, `percent67` and `percent50` select the shared resolve. Each dimension rounds up independently. A single-sample view always draws full size. The optional profile switch resets history and the four-sample path scales jitter to a quarter of its ordinary amplitude. Keep the published output extent and camera aspect when resizing or drawing to a target.

`pipeline.temporalState()` returns a copy for the last successfully submitted window or target view. Read it immediately after that draw. Its `width` and `height` count scene pixels and start at zero. `technique` distinguishes `single`, `stock`, `shared` and `supersampled`. `scale` is the effective setting. `coverage` is `TemporalCoverage::none` during motion and on smaller histories. With `Quality::temporalHistory = TemporalHistory::surface` a still view on the finer tier reports `estimated` for temporal coverage from one sample per scene pixel or `samples` for the four raster samples. A policy sees the internal size in `FrameView::screen`. Screen-space footprints in custom shaders must use this size. The HUD, presentation, history and output pass use full dimensions. Existing attachments retain their full allocation.

**Experimental edge recovery.** Set `effects.recoverEdges = true` on a jittered temporal view with `quality.temporalScale = gpu::TemporalScale::percent67` and `quality.temporalHistory = gpu::TemporalHistory::output`. Use a single scene sample without a separate upscaler or thin-line coverage. Other configurations follow their normal reconstruction. Rebuild all callers and restage the shaders. [Try the switch](../../examples/sponza-gi/README.md#check-moving-highlights) before using it on a moving camera.

Run the [Vulkan and D3D12 camera controls](tests/pictures/temporal-tests.cpp) with `--only temporal` in the [paired check](../../docs/progress.md#vulkan-studio-and-reconstructed-effects). They cover the first frame, motion, resizing, resets and settings that disable recovery.

A new view or explicit lighting or camera cut draws at native resolution on the first two samples. Then the scene returns to 67% while the history stays on the output grid. A late discontinuity detected inside frame preparation can start the native samples on the next draw. A true output resize, shot change or another cut still clears history. At a stationary opaque depth step, jitter may briefly hide the brighter side. The resolve can retain its previous colour if the depths match and the motion is under 0.01 output pixels. It keeps depth rejection and the ordinary history weight limit. Expect higher cost and possible resource reallocations at a reset. If an animated edge lingers, turn the flag off. Changing the flag also clears history.

The [shared shader](shaders/temporal.slang) reprojects a point on the stable grid by adding previous minus current UV. Positive axial depth validates taps. Zero means no reuse. A separate buffer stores lock lifetime, coverage, surrounding brightness and the depth behind an observed ridge. The output-size fallback extends the clip only to observed extrema. The finer grid follows the rear depth in a neighbourhood with coherent motion and carries the lock for at most eight frames without a new observation. A stream replacement can write a new depth without accepting its predecessor. Use cuts for discontinuities and supply previous poses for deforming draws. The same resolve follows the shaded receiver when [indirect light](../../docs/indirect-light.md) is active. There is no separate receiver cache. `receiverHistory` reports false. The new path owns reconstruction and rejection, so the legacy `recenter` and `guardHistory` choices affect only stock filtering. The [compatibility table](../../docs/game-api.md#which-features-work-together) lists exclusions. Invalid combinations throw at setup. Rebuild both shader sets and use `off` before restoring an excluded reservation.

On D3D12 the four finer samples reuse a packed 5 × 5 neighbourhood for [cubic reconstruction](../../docs/progress.md#compare-reconstruction-costs). Each of the 25 depth tests depends only on the parent surface, so its result occupies one bit in a [shared mask](../../docs/progress.md#reuse-depth-tests-across-a-pixel) local to the pixel. WebGPU reads and tests each footprint separately. Both clamp addresses at the display boundary. No extra history allocation is needed.

`Quality::temporalHistory` defaults to `TemporalHistory::automatic`. The extra pair costs 16 bytes per output pixel for `shared`, or 80 for `supersampled` with four additional half-float colour and depth samples in each buffer. `TemporalHistory::output` caps the size at `shared`. `TemporalState::historyBytes` reports the logical bytes of that pair for the last submitted temporal view. The `surface` request uses the same limits and memory as `automatic`. A stationary view reuses these buffers. Leave `automatic` for motion or to avoid a visible transition into a hold. Use `ViewInput::cut` after editing an asset in place. The stock colour histories still serve reflections. Switching sample profiles resets history and shares the extra pair. Use `rasterStorage()` for logical totals across prepared profiles.

The window and the targets can each take three quarters of the GPU memory that is free when their history is planned. Where the driver does not report it, the window can take 256 MiB, and the targets share 768 MiB with their images. The [list of images](passes/view-images.hpp) counts them for every backend. First reserve output-sized history for every target. Spend remaining space in declaration order. If the output-sized histories do not all fit, the targets declared first keep theirs and the others draw the stock resolve. The budget can allow a pair that the card then refuses. On Vulkan and in a browser the window asks for the smaller pair next, and after another refusal it draws the stock resolve and [asks again after 300 views](../../docs/graphics-failures.md#when-it-fails). The [shared rule](passes/temporal.hpp) is the same on every device. D3D12 reserves the minimums against the DXGI local memory budget remaining after attachment allocation. One buffer holds at most 1 GiB. A failed budget query selects output-sized history. WebGPU checks both maximum buffer size and storage binding size. It exposes no available VRAM counter. On an insufficient budget for the larger tier the view falls back to `shared`. If even the smaller pair cannot fit, reduce the output size or target count before retrying. Reducing the scene scale alone leaves the history size unchanged. Stage the rebuilt photometric programs, plus the corresponding atmosphere and output programs when used. Only opted-in pipelines bind these buffers.

## Filter a distant luminous sphere

For the photometric raster Pipeline, call [filterEmissiveSphere](../render/emitter.hpp) on the draw style for a small spherical emitter. [Supply the centre and radius for this camera](../render/README.md#keep-small-signals-visible). The shared scene vertex shader expands the footprint. The physical scene fragment shader integrates the light and uses the existing transparent blend state and opaque depth test. The shader keeps its original depth values on the expanded mesh. Occlusion at a thin edge is approximate. Alpha invalidates motion history there. No new attachment or light-list entry is needed. On WebGPU the existing transparent pair sets override 12 in both shader stages. Opaque draws leave it off. Rebuild the modules and host together.

This option only reconstructs the source before the bloom threshold. It does not preserve the halo of an arbitrarily dim source. Use ordinary geometry for other device paths, metering, layers, surface inspection, atmospheric views and ray tracing.

## Inspect raster layers

To find repeated camera coverage, opt in when creating a raster Pipeline. Use the same caller-owned scene, view, lights and ordinary effects for comparison.

```cpp
raysynapse::gpu::Quality quality;
quality.layerInspection = true;
raysynapse::gpu::Pipeline pipeline(scene, config, quality);
auto inspect = effects;
inspect.finish.layer = raysynapse::gpu::PictureLayer::overdraw;
pipeline.draw(view, lights, inspect);
pipeline.draw(view, lights, effects); // restore on the next frame
```

The [known-count control](../../examples/layer-check/README.md) runs with a photometric pipeline at 1× and 4×. The [game](../../docs/night-shift.md#find-overlapping-geometry) chooses this per camera. With the opt-in off there are no counting pipeline states. With it on, each sidedness gets one extra raster state and a second one when per-sample cutouts are available. No extra target, replay or readback. The HDR pass accumulates one unit per surviving triangle per sample in red, ignores depth and bypasses lighting. The resolve maps the sample mean to display codes, clears history and saturates at 64. Returning to the original view restarts history.

Counts include occluded triangles in submitted draws and blended fragments even when nearly transparent. Clipping, culling, deformation and material discard still apply. The image excludes the shadow pass and HUD and cannot measure shader invocations, quad occupancy or frame time. At reduced scale the composed image may filter the colours. Inspect a native-resolution capture for exact values.

Use raster tracing mode without separate transparent coverage. Turn off meters and set `Quality::layerInspection` before using this layer. The pipeline turns off averages over frames and footprints by itself. Invalid combinations throw. [All layers](../../docs/picture-layers.md). Recreate the pipeline without the opt-in to release the diagnostic states. See the [fault injection and timing evidence](../../docs/progress.md#inspect-overlapping-draws).

## Meter light in a player

This experimental profile works with any validated scene. Rebuild both the library and the player. Add `raysynapse_stage_photometric(my_player)` after `raysynapse_stage_pipeline(my_player)`. The ordinary profile still uses the original programs. D3D12 photometric players also need `physical-scene-vs.dxil` from that staging call. It limits arithmetic contraction in the current and previous camera transforms. Native page projections and receiver depths use matching arithmetic. WGSL has no corresponding contraction control. Check silhouette and shadow differences on each supported device. If a shader is missing, rebuild the executable with both staging calls and check its shader directory.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/photometry.hpp>

void illuminate(raysynapse::render::Scene& scene, const raysynapse::gpu::Config& config,
                raysynapse::render::ViewInput view) {
    using namespace raysynapse;
    using namespace render::photometry;
    gpu::Pipeline pipeline(scene, config, {.sceneSamples = 4, .photometric = true,
                                          .reversedDepth = true, .shadowPages = 48});
    gpu::Lighting sun;
    sun.radiance = tint(650, {1, .95f, .85f});
    sun.exposure = Camera{.aperture = 4, .seconds = 1. / 60, .iso = 200}.exposure();
    const render::lights::Light lamp{.position = {0, 1, 2}, .range = 6,
                                      .intensity = tint(pointCandela(800))};
    pipeline.setLights(std::span(&lamp, 1));
    pipeline.setShadowPages({.lights = {0}, .directional = true});
    pipeline.draw(view, sun);
}
```

For continuous playback keep the pipeline alive across frames. The host chooses the camera, light set and shadow region. This example assumes a receiver close to the origin and uses metres. A 100 cd white point one metre in front of a facing surface gives 100 lux when the range cutoff is disabled. For spot half-angles up to 0.125 radians the photometric shader normally reconstructs the receiver at the pixel centre from the eye, current view-projection and interpolated clip W. This reduces beam-edge error on perspective views. Use a matching eye and matrix with a nearby origin. The narrow cone uses the difference between the lamp and eye before subtracting the receiver offset. The D3D12 shader marks both subtractions precise. Verify precision on each WebGPU implementation. Rebase before constructing float positions if their original separation cannot be represented. A parallel view reconstructs the receiver from the eye plane along the fixed view direction. Occlusion tests still start at the surface. See the [meter](../sample/meter.cpp) for executable controls.

- **Units and exposure.** The incoming directional value is illuminance at normal incidence. Punctual RGB intensities use candela. `Camera::exposure()` computes an ideal manual gain with a 1.2 saturation constant. Compensation +1 doubles it. Supply a finite positive gain. The pipeline applies it before writing scene and reflective-map colour to half floats. Use linear HDR inputs. Exposed values above 65,000 can still clip.
- **Environment.** Pass a validated [baked environment](../materials/README.md#bake-an-environment-light) in `Quality::environment`. Construction copies it to device memory and replaces constant ambient. Change `Effects::environmentScale` to adjust the strength. To replace the atlas, construct a new pipeline before releasing the old one. A global map cannot account for local occlusion or parallax. Set `Effects::probes` to fit the map to [one box-shaped room](../../docs/local-probes.md). Probes without a baked environment throw `std::invalid_argument`. DXR secondary hits use the simpler direct-light model.
- **Coverage.** Set `sceneSamples` to 1 or 4. Four samples cover scene colour, depth and motion. The resolve integrates coverage before display mapping and rejects mixed motion. In photometric mode, rounding on a shared edge can differ by up to 1/128 pixel of motion and 1/1024 of the smaller depth. Larger differences or an empty sample invalidate the motion. The photometric temporal resolve checks depth at all contributing history samples before reconstructing colour. At silhouettes this can leave fewer accumulated samples. Compare edges in motion against a fresh frame at the same jitter phase. The reflective map is single sample. `reversedDepth` also works independently of photometry. It reverses only scene D32 testing. CPU picking, culling, stored motion distances, reflective-map and page coordinates retain their original conventions.
- **Alpha cutouts.** For thin alpha-tested edges, try `gpu::Quality quality{.sceneSamples = 4, .photometric = true, .sampleCutouts = true};` at pipeline construction. The scene uses the standard four sample offsets. Each sample tests the original mip-zero opacity, vertex colour and material factor against its cutoff. A surviving sample keeps its own colour and depth through intersections and occlusion. Opaque cutouts interpolate colour after multiplying each source texel by alpha. The two additional pipeline states apply only to opaque instances with a positive resolved cutoff. Alternating masked and unmasked instances can increase binding work. When normal filtering is active, each covered sample takes its share of a 4 × 4 grid for the directional light. The four normals per grid cell estimate the spread of the base and coat highlights. Check narrow glints, degenerate tangent frames and normal or roughness textures that cross mask boundaries. This filter remains experimental. Blended draws keep their continuous alpha. Use the same setting when rebuilding after a resize. Other sample counts are rejected. Set `sampleCutouts = false` and recreate the pipeline to restore the single alpha test. Add `raysynapse_stage_photometric_cutouts(my_player)` after the usual staging calls if the player needs masked photometric shading. For the atmosphere variant also add `raysynapse_stage_atmosphere_cutouts(my_player)`. Omit both extra calls for players that never enable the option. Test the GPU’s sample pattern and very small details in motion. The shader differentiates the perspective numerator and reciprocal clip W before dividing at each sample. On these draws a narrow spotlight uses the eye ray at that same sample. For an oblique triangle the ray meets the local geometric plane estimated from position derivatives. A nearly parallel or degenerate plane, or an intersection behind the eye, keeps the sample’s interpolated clip W. Keep float positions near the camera and check grazing faces. This updates local illumination on the receiving surface. If a sample and the centre are in different depth bins, the clustered list merges the two masks before shading, counting each light once. For a spotlight with outer half-angle at most .125 radians, page lookup and slope now follow the same covered sample. Projection uses the receiver relative to the lamp. The native local shadow ray starts at the reconstructed site with the existing normal offset. Shading normals, view direction and wider lights retain their previous inputs. This leaves caster rendering and reflective maps unchanged. A page may partially light a sample near an edge where a hard ray is fully blocked. Check oblique contacts, tiny moving casters and large coordinates separately.
- **Fine detail.** Use `Effects::filterNormals` with the [surface compiler](../assets/README.md). It integrates directional radiance at up to 25 subpixel positions on normal-mapped surfaces. The directional path retains the full grid on rough materials. The stock D3D12 probe camera skips the integral in full shadow and keeps all 25 samples in penumbrae. [Check both sides of the shadow edge](../../examples/sponza-gi/README.md#compare-hardware-and-software). A reduced sample count failed moving scan comparisons. Local and environment light use a cheaper normal approximation. Leave it off when validating legacy appearance. Check performance with real screen coverage and verify the roughness mip chain at distance.
- **Reduced sunlight filter (experimental).** Configure with `-DRAYSYNAPSE_EXPERIMENTAL_SUN_FILTER=ON` to test a 3 by 3 grid over one output pixel at each jitter position. The stock photometric grid pass needs `filterNormals`, temporal reconstruction and both scene axes at most 68% of output. Other views keep the 5 by 5 grid over a scene pixel. Test moving fabric and thin highlights in [Sponza](../../examples/sponza-gi/README.md#check-moving-highlights). If they sparkle, rebuild with the option off and restage the shaders.
- **Joint filtering (experimental).** To inspect opaque textured surfaces under a directional source and a studio environment, add `raysynapse_stage_joint_filtering(my_player)` alongside `raysynapse_stage_pipeline` and `raysynapse_stage_photometric`. On either raster API, create with `gpu::Quality quality{.sceneSamples = 4, .photometric = true, .jointFiltering = true};` and pass `gpu::Effects effects{.filterNormals = true, .jointFiltering = true};` to `draw`. The [standalone meter](../sample/meter.cpp) demonstrates both flags. The extra pixel program evaluates colour, tangent normal and packed surface channels together at 16 positions per pixel. Each position uses reduced gradients for mip selection. The shader averages the directional, ambient and environment response. It retains the original shadow lookup and local lights. The camera sample count remains one or four.
  - Set `effects.jointFiltering = false` to return immediately to the existing normal filter. Turning off `filterNormals` also requires clearing `jointFiltering`. A change resets history. Leave both joint flags false and omit the extra staging call to keep the original programs and package.
  - Blended and alpha-tested draws stay on their original programs, including pixel-frequency masks. Unlit surfaces and zero normal strength keep their original response. Requesting the variant together with an atmosphere, shadow pages or a tracing mode other than `raster` fails at construction. An illuminance measurement must disable the effect. The exposed-colour readback remains available.
  - This is a fixed integration grid. Compare grazing highlights, surface detail, moving shadows, anisotropy and changes of mip level on real content. It does not integrate a new shadow or geometric normal for each stratum. Glossy subpixel features or almost edge-on surfaces can still alias. Check CPU submission, scene GPU time and actual texture coverage before enabling it in a host.
- **History.** A new set of lights invalidates history by default. For continuous source motion opt into `Effects::continuousLighting` and set `ViewInput::cut` on abrupt edits, lighting jumps and view cuts. Exposure and transport changes restart accumulation. Display-only finish edits preserve linear history. See [jitter compensation](../../docs/optics.md#jitter-compensation) for the optional photometric resolve. Use `reset()` for a new take.
- **Linear readback.** For analytical checks use `Sampling::single`, even with four coverage samples. Set `Effects::measurement` to `illuminance` for direct, unoccluded lux or `exposed` for linear colour. Select `channel` from 0 to 2. Append a zero byte to the captured RGB bytes and read a big-endian IEEE float. For illuminance the shader stores the chosen channel in two linear half-float lanes. Below one lux it multiplies by 32,768. At or above one lux it divides by 256. The resolve combines both after blending and sample averaging. The upper limit remains 16,640,000 lux. The readback omits the low eight bits of the final float. Restore `Measurement::none` for display.

## Programmable pixels and fields

Use a resolve program to shade the lit camera image with your own Slang function. Choose a [field](#program-a-field) when you also need persistent simulation state. Both paths are experimental. Supply one program per player target. Leave both options empty for ordinary rendering.

### Shade the camera image

In addition to `raysynapse_stage_pipeline(game)` and `raysynapse_stage_photometric(game)`, call `raysynapse_stage_resolve(game tint.slang)`. List any extra source dependencies after the filename. CMake builds both 1× and 4× variants. For example, multiply the lit colour by a caller-supplied tint wherever a sample contains geometry.

```hlsl
bool resolvePixel(float2 pixel, inout float3 colour) {
    if (resolveDepth(int2(pixel), 0) <= 0.) return false;
    colour *= resolveConstant(0).rgb;
    return true;
}
```

```cpp
namespace gpu = raysynapse::gpu;
gpu::ResolveProgram program{};
gpu::Pipeline player(scene, config, {.photometric = true, .resolve = &program});
gpu::Effects effects{};
effects.resolve.enabled = true;
effects.resolve.parameters[0] = {1.f, .75f, .5f, 0.f};
player.draw(view, lighting, effects);
```

The function runs once per pixel, before temporal filtering and display conversion. The input includes the background and uses **pre-exposed linear RGB**. Return true to suppress rigid motion history for that pixel. Leave the input unchanged and return false elsewhere. Turning off `effects.resolve.enabled` skips the function while keeping its bindings. To release resources, rebuild the pipeline without a program.

| Slang operation | Value |
| --- | --- |
| `resolveConstant(0)`, `resolveParameter(i)` | Nine finite `float4` arguments per frame. Use a literal 0 through 8 without a suffix for direct access. Variable indices outside the range return zero. |
| `resolveEye()`, `resolveTime()`, `resolveScreen()` | World eye, seconds, width and height in pixels followed by their reciprocals. |
| `resolveAmbient()`, `resolveLightDirection()`, `resolveLightRadiance()`, `resolveExposure()` | Ambient RGB, direction towards the light, directional RGB and the multiplier from radiance to exposed RGB. |
| `sceneRay(pixel, a, b, w)`, `traceScene(world, direction, limit, hit)` | Perspective ray with basis outputs. The screen-space trace returns unexposed RGB and confidence from sample zero. Rays leaving the image or crossing hidden surfaces need an application fallback. |
| `resolveDepth(p, i)`, `resolveColor(p, i)` | Clamped integer pixel and sample. Positive axial depth or zero for empty, exposed scene RGB and alpha before the background. Iterate to `resolveSamples` for mixed edges. |
| `resolveSampleDepth(p, i)`, `resolveSampleRGB(p, i)` | Direct loads for an in-bounds `int2` and an index below `resolveSamples`. Use the clamped queries for offsets. |

### Supply image data

Provide up to 12 `ResolveTexture` entries and four `ResolveSampler` values as spans on `ResolveProgram`. Keep the spans and pixels valid through construction. The pipeline owns the uploaded copies. Image dimensions are 1 through 8192. Use exactly one representation per texture.

- Set width and height and supply a tightly packed row-major `rgba8` or finite binary16 `rgba16f` span with four components per pixel.
- Or set only `layers` to 1 through 256 matching `render::Texture` mip chains. Use RGBA8, sRGB8 or RGBA16F. Halve dimensions at each level, rounding down to at least one.

Declare entry zero as `[[vk::binding(5,0)]] Texture2D<float4> image : register(t3);`. For multiple layers use `Texture2DArray<float4>`. Increment both indices for each subsequent image. The built-in `linearClamp` is available. Additional samplers start at `[[vk::binding(20,0)]] SamplerState tap : register(s1);`. Increment both indices in order. Choose nearest clamp, linear clamp, linear repeat or anisotropic repeat. Match shader types and bindings to the host exactly. Rebuild both variants after changing them.

Allow four or eight bytes per texel across every mip and layer, plus temporary upload storage and alignment. A 2048² half-float level takes 32 MiB. Count these images separately from material texture statistics. Fetch cost scales with your shader and sample count. Use photometric raster on Windows D3D12 or hardware WebGPU, without an atmosphere atlas, illuminance measurement or a field program. Check the program and image descriptions on construction errors. Keep the ordinary pipeline available if shader compilation or allocation fails.

Use a perspective camera on the primary raster profile and opaque or cutout geometry. Disable the output pass, alternate raster profile and temporal scaling. Recentring and lens or shutter gathers use scene depth and skip pixels the program replaces. Bloom uses the original neighbours. See the [complete examples](../../examples/fields/README.md) for executable players.

## Program a field

Use this experimental path to define your own simulation and how it looks in the lit scene. The application owns the equations, dimensions, initial data, time, world mapping and appearance. The device owns two GPU buffers, step ordering, synchronization with the opaque pass, depth queries, display encoding and history rejection. For scatter, reductions or CPU feedback see [schedule field passes](#schedule-field-passes).

In a parent with `RaySynapse::device`, give each program its own shader output directory. In addition to `raysynapse_stage_pipeline(player)` and `raysynapse_stage_photometric(player)`, call `raysynapse_stage_field(player my-program.slang)`. The source is compiled once for compute and twice for the 1× and 4× resolves. Add any out-of-directory include dependencies after the program argument. Each shader directory holds one matched set. Rebuild and restage the target when the program changes.

Here is a minimal stateful effect. A scalar accumulates once per step. Only background pixels receive its light.

```hlsl
#ifdef FIELD_STEP
float4 fieldStep(uint i, uint step, uint steps) {
    return fieldRead(i) + fieldInput(0);
}
#else
bool fieldShade(FieldRay ray, inout float3 radiance) {
    if (ray.limit < 1.e7) return false;
    radiance += float3(.1, .4, .8) * fieldRead(0).x;
    return true;
}
#endif
```

Construct the pipeline once with an ordinary nonempty scene. Keep it alive between calls.

```cpp
raysynapse::gpu::Quality quality{.photometric = true, .field = {1, 1}};
raysynapse::gpu::Pipeline player(scene, config, quality);
std::array inputs{glm::vec4(.01f, 0, 0, 0)};
player.drawField(view, {inputs}, lighting);
player.drawField(view, {inputs, 0}, lighting);       // Display the same state
player.drawField(view, {inputs, 1, true}, lighting); // Clear and run step zero
player.draw(view, lighting);                         // Bypass and retain
```

### Data and lifetime

- `Quality::field` gives the exact input and state counts in 16-byte float4 records. Both default to zero. Set both to 1–4,194,240 to opt in. Each instance has its own initially zero state. Keep sizes stable until reconstruction.
- Pass finite values in `FieldFrame::inputs`. The device copies them during the draw. Keep the span alive through the return. For custom draw policies and deformation, pass the frame as the final argument to `draw(view, lights, effects, policy, bend, nullptr, field)`. Empty inputs with the default step count and no reset bypass both hooks.
- Steps range from zero to 64 per submitted draw. Each step reads the previous complete state and writes every record exactly once. Index and step are zero-based. Dispatch width is 64. Extra lanes return before calling your function. All steps see the same inputs. Subdivide your timestep or stage different kernels by step number. State persists across camera cuts, resize, bypass and `Pipeline::reset()`. Request `FieldFrame::reset` with inputs to clear simulation state. To import external results directly, use zero steps and read the input span in the fragment program. Reserve one unused state record.
- One pair of persistent state buffers costs 32 bytes per record. Inputs cost 16 bytes each on the device plus one transfer per active draw. D3D12 adds a fenced input upload per frame slot and a zero page up to 1 MiB. WebGPU uses 64 aligned 256-byte control slots. The field resolve has its own 768-byte constants. Unconfigured pipelines allocate no field resources.
- Use trusted application code. The helpers clamp before buffer loads, including on D3D12 root descriptors. Avoid raw storage reads and writes. Keep grid extents positive, offsets in range, products representable and outputs finite. Invalid C++ counts, values and modes throw before dispatch. Include the three compiled programs with a staged build or remove `Quality::field` to restore the stock path.

### Shader operations

| Operation | Contract |
| --- | --- |
| `fieldInput(i)`, `fieldRead(i)` | Host records and GPU state, clamped to the last record. Use `fieldInputCount()` and `fieldCount()` for lengths. |
| `fieldIndex(cell, size)` | Clamped 2D integer indexing, X fastest. |
| `fieldBilinear(p, size, offset)`, `fieldTrilinear(p, size, offset)` | 2D or 3D interpolation at continuous cell coordinates. Integer positions are centers. Pass a fourth argument `true` for host grids. Z advances by a full XY slice. |
| `FieldRay`, `fieldBox(ray, lo, hi)` | Perspective origin, unit direction, pixel center and distance limit in world units. The clipped interval is empty when entry ≥ exit. Use the limit to stop before opaque geometry. |
| `sceneDepthAt(pixel)`, `sceneColorAt(pixel)` | Current frame sample zero at a valid integer pixel. Positive axial depth, zero at a miss. Color is linear scene light before exposure. |
| `traceScene(origin, direction, limit, hit)` | Unit ray in world space. Returns RGB and edge confidence. A miss returns zero with hit equal to limit. The 27 taps reach at most 22.54 units. Supply your own fallback at screen edges and for hidden or off-screen geometry. |
| `dielectricFresnel(cosine, ratio)`, `mediumRadiance(behind, scatter, extinction, distance)` | Transmitted over incident refractive index. Homogeneous RGB extinction per world unit and asymptotic scatter. |
| Include [heightfield.slang](shaders/heightfield.slang) after defining `float fieldHeight(float2 xz)` | Find a first crossing from above with `fieldHeightHit(ray, interval, taps, refinements, distance)` and sample a centered gradient with `fieldHeightNormal(xz, dx)`. Choose enough taps to bracket narrow crests. |
| Include [water-detail.slang](shaders/water-detail.slang) | Noise, cell boundaries and `waveSlopes(xz, footprint, elongation, seconds, wind, strength, seed, Hz)`. Returns slope XY and unresolved variance. Use positive playback frequency. |
| Include [shallow.slang](shaders/shallow.slang) | Hydrostatic face flux, wall reflection, depth-to-velocity conversion and explicit timestep bound for square grids. Supply the bed, forcing and dry tolerance. |

The resolve receives unexposed linear HDR and writes it back when `fieldShade` returns true. The device rejects rigid history there. A false return preserves the original sample. At mixed-depth 4× edges, the program runs separately for each sample with a common pixel-center ray. Single-layer screen queries cannot reconstruct multiple transparent surfaces. Use opaque or cutout geometry when depth ordering matters.

The current path requires photometric raster on Windows D3D12 or hardware WebGPU. Keep the custom resolve, atmosphere atlas, ray queries and measurement mode off for this path. The application owns collision models, numerical stability, force integration and physical validation. Both programs support [asynchronous readback](#collect-a-snapshot).

## Schedule field passes

Use `raysynapse_stage_field_graph(player my-program.slang)` in place of `raysynapse_stage_field` for particle transfers, histograms, reductions or other work with different dispatch sizes and output addresses. Keep `raysynapse_stage_pipeline` and `raysynapse_stage_photometric`. Set `Quality::field = {inputRecords, stateRecords, true}`. This chooses a single persistent arena, initially zero, with 16 bytes per state record. Each compute invocation calls `fieldKernel(uint lane, uint kernel)` under `FIELD_GRAPH`. The usual `fieldShade` reads the final arena through `fieldRead(index)`. The ordinary two-buffer program still uses `FIELD_STEP`. A shader directory holds one matched program.

For example, consider counting contributions into one cell. The application supplies the number of lanes. Each lane contributes one unit. A later pass converts the count into a float. Stage this file with the graph helper.

```hlsl
#ifdef FIELD_GRAPH
void fieldKernel(uint lane, uint kernel) {
    if (kernel == 0) fieldScatterBits(0, 0, uint4(0));
    if (kernel == 1) fieldAdd(0, 0, 0, 1u);
    if (kernel == 2) fieldScatter(1, 0, float4(float(fieldBits(0, 0).x), 0., 0., 0.));
}
#else
bool fieldShade(FieldRay ray, inout float3 light) {
    if (ray.limit < 1.e7) return false;
    light += float3(.02, .2, .4) * fieldRead(1).x / 1000.;
    return true;
}
#endif
```

With a live scene, view and device configuration, keep the pipeline alive across frames. The last field of each node lists predecessor **indices in the array**, independent of the application's kernel IDs.

```cpp
using namespace raysynapse::gpu;
Quality q{.photometric = true, .field = {1, 2, true}};
Pipeline player(scene, config, q);
const FieldRange clear[]{{0, 1, FieldAccess::write}};
const FieldRange vote[]{{0, 1, FieldAccess::atomic}};
const FieldRange publish[]{{0, 1}, {1, 1, FieldAccess::write}};
const unsigned cleared[]{2}, counted[]{1};
const FieldNode nodes[]{{2, 1, publish, counted}, {1, 1000, vote, cleared}, {0, 1, clear}};
std::array inputs{glm::vec4(0)};
player.drawField(view, {.inputs = inputs, .passes = nodes, .copy = {42, 1, 1}});
```

### Data dependencies

- Supply up to 64 nodes per draw. Each has a kernel number, 1–4,194,240 lanes, 1–12 bindings and optional predecessors. Slices count float4 records. Binding indices in compute are local to the node, starting at zero. Only the resolve and copy request use absolute offsets. The spans, including nested ranges and predecessor lists, need to live through the draw. Keep `steps` at its default 1. `FieldFrame::validate` checks the mode, inputs and copy bounds. The device validates the graph during draw before submission. Empty passes with inputs display the retained state. Empty inputs bypass the graph and resolve.
- The scheduler visits ready nodes in declaration order. It rejects cycles, bad indices, duplicates, empty or overflowing slices, writable aliases within a node and unordered overlapping accesses where either node writes. Declare a direct or transitive path for each such pair. Shared readers and disjoint slices need no edge. Each pass sees the previous pass's completed writes. The shader discards inactive lanes in the last workgroup. Do not put workgroup barriers inside `fieldKernel`. Split synchronized work across passes. Across frames the last submitted state persists. Use reset or an explicit clear kernel when starting a new accumulation.
- `fieldLength(slot)` returns the number of records and `fieldLanes()` the number of invocations. `fieldInput(i)` reads host data. A read binding supports `fieldRead(slot, i)` and `fieldBits(slot, i)` for float4 and uint4 views. With a write binding, use `fieldScatter(slot, i, value)` or `fieldScatterBits`. Assign one writer to each destination. A record is four separate words. The scheduler cannot prove uniqueness of data-dependent addresses.
- For collisions, `fieldAdd(slot, i, channel, value)` requires an atomic binding. It returns the previous unsigned 32-bit word and wraps on overflow. Components run from 0 to 3. Use the old count for a unique append address, checking capacity. Arrival order is unspecified. An invalid slot, index or permission gives zero for loads and drops stores. A rejected add returns `0xffffffffu`. Direct use of internal descriptors bypasses these checks.
- For signed deposits, quantize to integer units, pass the bit pattern with `asuint`, and reinterpret with `asint` in a dependent pass. Bound the total absolute contribution below 2³¹. Normalize mass and momentum in that later pass. There is no portable floating-point atomic add in this API.
- Dependencies are between slices of the field arena on one queue. The scheduler serializes dispatches, including independent ones. D3D12 uses UAV barriers and a fenced 256-byte constant slot per dispatch. WebGPU uses dispatch ordering and dynamic uniform offsets. This interface does not schedule arbitrary textures, external GPU handles, graphics passes or multiple queues.

### Collect a snapshot

Both field programs support `FieldFrame::copy = {tag, first, count}` after the last update, including on pause or reset. Use a unique nonzero 64-bit tag and request 1–65,536 contiguous records. A zero-initialized request skips the copy. A skipped surface submission with a requested copy reports an error. On a subsequent application tick, call the following once for a pending tag.

```cpp
std::array<glm::vec4, 1> result;
if (player.pollField(42, result)) {
    // result[0].x is 1000. Mark tag 42 consumed in application state.
}
```

Poll from the submitting thread. A pending copy returns false with the destination untouched. Yield to the browser between attempts so WebGPU can deliver its map callback. A successful poll copies the bits, releases the slot and consumes the tag. A wrong destination size leaves the request valid. An unknown, duplicate or consumed tag, or a fourth outstanding copy, raises `std::invalid_argument`. Drain a prior result before reusing a tag. A failed map raises a runtime error. Discard pending application tags on device loss or pipeline destruction. A reset, bypass or resize preserves earlier snapshots.

There are three lazy staging slots, each with up to 1 MiB of payload. D3D12 grows each to the requested size and checks the queue fence before mapping. WebGPU reserves up to the smaller of arena size and 1 MiB per used slot plus an eight-byte trailer. A separate queue write marks the copy pending. The same submitted commands that copy the data clear the marker. Polling checks it before exposing any payload, so a dropped command buffer cannot silently reuse the previous result. No copy or map is issued unless requested. Tag each physics tick and consume its impulse once. A deterministic host can defer the next step until the result arrives. A real-time integration must choose and test a policy for delayed feedback.

## Draw a physical sky

Add `raysynapse_stage_atmosphere(my_player)` after `raysynapse_stage_pipeline(my_player)` and `raysynapse_stage_photometric(my_player)`. Bake a [profile](../render/README.md#atmospheric-scattering) offline. Upload the immutable data once during construction. This example assumes a Y-up scene, a camera above sea level, an existing scene, configuration, view and directional light.

```cpp
auto sky = raysynapse::render::atmosphere::bake();
raysynapse::gpu::Quality quality{.sceneSamples = 4, .photometric = true,
                             .reversedDepth = true, .atmosphere = &sky};
raysynapse::gpu::Pipeline player(scene, config, quality);
raysynapse::gpu::Effects effects{};
effects.seaLevel = 0;
effects.atmosphereSteps = 24;
player.draw(view, sun, effects);
```

Include `<raysynapse/render/atmosphere.hpp>` and `<raysynapse/device/pipeline.hpp>`. Set `sun.direction` toward the sun, and `sun.radiance` to illuminance above the atmosphere on a perpendicular surface. Avoid attenuating it twice. Exposure is a positive linear gain. Empty samples see the sky and spherical ground in place of the clear colour. Surface colour receives aerial perspective. Keep the camera inside the atmospheric shell. Choose 1–128 steps. The tested starting range is 16–32. A path under 500 m uses one midpoint segment. Changing altitude with a floating origin requires updating `seaLevel` too.

An invalid atlas throws during construction. Rebuild for a different composition and swap only after the new pipeline succeeds. To restore ordinary lighting, omit the atlas, reset both atmospheric settings and supply a clear colour. A static environment probe remains static. Neither reflected sky misses nor local terrain occlusion of in-scattering, clouds or fog are included. A positive `Lighting::fogDensity` or an orthographic camera throws `std::invalid_argument` with an atmosphere. Qualify DXR separately from D3D12 raster and WebGPU.

### Bounded directional casters

Photometric raster supports two independent experimental switches. Rebuild and stage the light and receiver shaders together. The device uses the existing two half-float attachments.

```cpp
raysynapse::gpu::Quality quality{.shadowResolution = 2048, .photometric = true};
raysynapse::gpu::Effects effects{.center = {0, 0, 0}, .extent = 8};
effects.preciseShadowDepth = true;
effects.extendSunReceivers = true;
```

- **Depth.** Split 24-bit orthographic depth over two exactly representable channels. Store the third normal component in flux alpha. Direct lighting still reads once per tap. Bounce uses both surfaces. A fully clear texel remains lit. Constrain native photometric texel coordinate arithmetic to limit disagreements at tap boundaries. This last arithmetic rule also applies to the conventional photometric format. A scene with [hair](../../docs/hair.md) always splits the depth, since light finds its way through hair by it.
- **Reach.** A parallel beam can reach a receiver beyond the far plane through an occupied texel. Fit the full moving caster set with a filter guard. Uncaptured objects cannot block light. Keep the near and lateral limits. Use [draw style](../render/README.md) to exclude partially captured backgrounds from this pass. If a silhouette crosses the footprint, use a larger map or a directional page set instead. The option rejects directional pages. Local pages remain available.
- **Recovery.** Both flags default to false. Restore false to use depth plus one and to stop at the far plane. A switch invalidates history. Neither flag is accepted on legacy or active ray pipelines. The [meter](../sample/meter.cpp) uses shot 87 for a travelling blocker and shot 88 for a tilted emitter. Method bits 1 and 2 independently select split depth and extended reach.

## Local lights and shadow pages

Spotlights with an outer half-angle of 0.125 radians or less use the squared distance between unit directions for falloff. This preserves precision near the axis. Rebuild the shader and light producer together. The original validation still rejects inner and outer angles indistinguishable as single-precision cosines.

`setLights` copies up to 4,096 [point and spot sources](../render/lights.hpp). Empty input removes them. All three methods use the same source order. Compare `Method::clustered` with `tiled` for shallow scenes and `exhaustive` as a reference. A full tile or a grid exceeding the 4 MiB budget falls back to exhaustive evaluation. Inspect `lightStats()` after the draw. Keep the lamp order consistent with the indices selected for shadows.

### Experimental coverage and selection

For a high count of moving emitters, start with the example above and build the renderer and shaders together. The same calls work on the four-sample photometric D3D12 raster and WebGPU paths.

```cpp
raysynapse::gpu::Quality quality{.sceneSamples = 4, .photometric = true,
                             .separateCoverage = true};
raysynapse::gpu::Pipeline player(scene, config, quality);
raysynapse::render::lights::Options options{.reconstructSpots = true,
                                       .spotBounds = true, .farBounds = true};
player.setLights(lamps, options);
player.draw(view, sun);
```

- `separateCoverage` keeps four samples and the existing transparency order. It reads interpolated tint at a covered location in ordinary surface shading and issues the transparent draws twice with disjoint sample masks. Cutouts with explicit sample interpolation retain the centre tint gradients. This costs a second pass over transparent geometry. Recreate with the flag off for the ordinary path.
- `reconstructSpots` extends the squared chord to all spotlights and intersects the camera ray with the triangle plane where stable. Grazing and degenerate cases keep the interpolated depth. This can change lighting at cone boundaries. Keep the same setting on the exhaustive reference. Switching reconstruction resets history even for continuous lights. The local spot page and ray origin use the corresponding receiver. Treat these opt-ins with shadowed local lights as unqualified until the boundary sweep passes.
- `spotBounds` uses angular support to exclude finite spots. With this enabled, `farBounds` can add a second, tighter grid when a spot spans the eye plane. If the additional grid would exceed the packet budget, the first grid still works. Overflow of the primary tile examines every source, including finite range tests in groups of eight. Source accumulation stays in index order. Restore `options = {}` and call `setLights` again to compare.
- For scenes with **a known upper bound**, `Effects::exposedPeak` is a host promise that every exposed fragment RGB component, before blending, is at most that value. Supply a finite positive value up to 65,000. The renderer chooses the largest power of two up to 65,536 fitting that bound in 65,000, then undoes the scale at resolve. This reduces rounding near black without changing exposure, lux readout or history units. An understated bound can clip highlights. There is no automatic peak analysis. Use zero, the default, whenever the bound is uncertain. Check the brightest individual foreground and background fragments, including hidden layers, independently.

Spot, cube and cascade lookups share a single filter call in [the receiver](shaders/shadow-pages.slang). A second loop evaluates a resident child first and reads the root only when needed. Preserve the face order at cube corners, the cascade blend, the page guard and the light-relative spot projection. Duplicating the filter can increase pipeline setup time even if only one branch is taken. Rebuild both receiver profiles for your host after a shader change. No new switch or pack migration is required.

### Sun cascades fitted to the camera

To [reduce redraws on a slow move](../../docs/sun-shadows.md#group-fitted-updates), opt in to `groupSunTexels` on your shadow settings. Set the complete selection outside a batch. Changing it resets history. Rebuild all clients against the new shadow options layout.

Call `pipeline.setSunCascades(cascades, metres)` to fit 1–4 of the sun's pages to each view's camera instead of nesting them around `Effects::center`. It keeps the other `shadows::Options`. The lower-level route sets `options.sunDistance` and `options.cascades`, or `shadows::Options::sun(cascades, metres)`, and passes them to `setShadowPages`. A fitted cascade is one page unless `directionalDivisions` is set. Reserve one page per cascade for each view drawn with `renderTo` as well as the main view: each keeps its own pages. `setShadowPages`, `setSunCascades` and `setLights` reject a pool too small for the cascades and the shadowed lights and name `Quality::shadowPages`. [Sun shadows over a whole level](../../docs/sun-shadows.md) covers setup, memory, passes and limits. A cascade that is redrawn often leaves out casters whose shadow no visible point reads, and `shadowStats().skipped` counts them. A custom shader may look the sun up at any point the camera can see. At a point outside the view, or below the lowest visible draw, a shadow can be missing. The sun's source header now has 12 words: words 4–11 hold the fitted flag, fade start and end, texel bias and the view-depth plane. They are zero for nested cascades. Rebuild [the page shader](shaders/shadow-pages.slang) with the host. Both `Quality::alternateRaster` profiles can share one page pool. Use `Quality::sunCascades` and `Quality::sunDistance` to fit the pages at construction, including after reload. A reserved pool with no selection warns on the first shadowed draw and uses the sun map.

To assign more detail to near directional shadows without multiplying every local projection, set `options.divisions = 1`, `options.cascades = 3` and `options.directionalDivisions = {4, 4, 1}`. This takes up to 35 directional layers and one layer per local face. Zero entries retain the global setting. Compile the matching [page shader](shaders/shadow-pages.slang) together with the host. A face now carries its own subdivision count in word 19. Bindings and the header layout are unchanged.

To increase resolution on selected local lights, set `options.localDivisions` in the same order as `options.lights`. This works on both raster APIs. A narrow spot at 2 × 2 can take four additional layers. For a cube the same setting adds up to 24. Leave the vector empty to use `divisions` throughout or specify zero per entry for inheritance. The other valid entries are 1, 2, 4 and 8. Invalid lengths or values raise `std::invalid_argument`. Clear the vector when clearing the selection. The legacy point light uses the global value.

```cpp
raysynapse::render::shadows::Options options;
options.divisions = 1;
options.lights = {7, 3}; // Indices into a host array containing at least eight lights.
options.localDivisions = {2, 0}; // Refine light 7 only.
```

On raster pipelines reserve a page pool when constructing the device. Page sides of 128, 256, 512 and 1024 allow up to 256, 224, 56 and 14 layers respectively. Every light needs complete coarse coverage. Reserve six layers per point or spot wider than 60° half-angle, one per narrower spot and one per directional cascade. Insufficient root space is an error. Reduce the selection or increase the pool. Missing fine detail uses an existing root. For a refreshed reference set `cache = false` and `allPages = true` and allow space for every fine page. For production diagnostics compare `shadowStats()` updates, hits, evictions and fallbacks with the full redraw.

To test a constrained sun grid, choose the program **before constructing the pipeline**. An ordinary page pipeline stages only the centre receiver. This is the default even if the package also contains the extra programs. To let the host compare both modes, pass `DIRECTIONAL_REFINEMENT` to `raysynapse_stage_photometric` and to each atmosphere or cutout staging helper in use. Keep the regular pipeline staging call unchanged.

```cmake
raysynapse_stage_pipeline(player)
raysynapse_stage_photometric(player DIRECTIONAL_REFINEMENT)
```

```cpp
raysynapse::gpu::Quality quality{.sceneSamples = 4, .photometric = true,
                             .shadowPages = 56, .pageSize = 512,
                             .directionalRefinement = true};
raysynapse::gpu::Pipeline player(scene, config, quality);
raysynapse::render::shadows::Options pages;
pages.directional = true;
pages.refineDirectional = true;
player.setShadowPages(pages);
```

For code using the original trial in `4262c22`, add both the staging argument and the quality flag. Rebuild the program and shaders together in a fresh directory. A missing page pool or requesting refinement on an ordinary pipeline raises `std::invalid_argument`. An unsupported toggle leaves the previous selection intact. Rebuild the package if a shader is missing or the stages disagree. Custom page readers use the fourth word of the sun source to select centroid interpolation. Zero keeps the pixel centre.

The switch keeps the shadow receiver on the covered primitive at partially covered edges. The page vertex program emits a second world position. Only the sun lookup reads it. Plane derivatives, material coordinates and motion still use centre interpolation. The chosen point can differ between devices. It represents the primitive once per pixel and cannot resolve a shadow that varies between covered samples. It also cannot correct missing alpha coverage in the caster. Compare a complete grid and a constrained pool with the switch enabled on both. Clear the switch to restore centre interpolation and ordinary world bounds. The legacy directional map, local lights and DXR keep their previous sampling. The capable program still occupies memory when the per-frame switch is off. In the first RTX 4090 station test the difference was 18 MiB of DXGI process local usage. To restore the smaller program, recreate the pipeline with the quality flag off. Omit the optional staging argument to remove the unused shaders from a clean package.

The window and all render targets share one pool on one ordered queue. Pages from the previous view are reused when the projection, resolution and casters still match. `Quality::pageFilter` selects soft, compact or hard edges when the pipeline is created. Call `setShadowPages` between frames, before the first `renderTo`.

`setShadowPages({})` restores the default directional map and unshadowed raster local lights. It keeps the page receiver program and its [shading cost](../../docs/progress.md#cast-spotlight-shadows-in-every-view). Recreate the pipeline without a pool to remove that too. The shadow pool requires `Tracing::raster`. For a portable shadow request use `Quality{.tracing = Tracing::automatic, .photometric = true}` and `effects.traceLocalShadows = true`. Leave the page pool empty and differential motion off. `pipeline.shadowTechnique()` reports `ShadowTechnique::rayTraced` on DXR 1.1 and `ShadowTechnique::raster` on the fallback. The latter reserves 48 pages of 256² for the built-in point and the first seven local lights, including cube faces. Later lights remain unshadowed. The sun uses its usual map. Calls to `setShadowPages` and `setSunCascades` require a manually reserved raster pool, even when automatic selects pages. Use manual raster pages for a different selection or `Tracing::required` to reject a missing device capability. Local shadowing is direct illumination only. For a hard emitter use `penumbra = 0`. Keep CPU bounds conservative for animated casters, including those outside the view. Recreate the pipeline after changing immutable topology, textures or sidedness. For an untouched stock host leave photometry, reversed depth and the extra programs disabled.

## Cull repeated meshes on the GPU

The optional [visibility plan](visibility.hpp) works with a custom draw pass. Supply indexed meshes, a fixed-capacity array of 32-byte instance records and a camera. Each record is two float4s, `a` and `b`. Use the same coordinates for `a.xyz` and the eye. One material can use one to six meshes ordered finest to coarsest. The GPU classifies each instance once, assigns stable prefix ranks and emits one compacted vertex stream plus one 20-byte indexed indirect command per level. Retain the direct draw for devices without the needed features. The base Device and Pipeline leave this pass disabled.

This example prepares 129 instances across two contiguous source ranges. At 1,000 pixels of focal length and unit bias the second mesh starts at 12 metres. The final physical transition guarantees the coarse mesh by 30 metres even with a longer lens.

```cpp
#include <raysynapse/device/visibility.hpp>

int main() {
    namespace v = raysynapse::gpu::visibility;
    v::Plan plan;
    plan.add({.sphere = {.5f, .8f, 0, 0}, .cutoffs = {.012f}, .options = {0, 1, 24, 30}},
             {{120, 0}, {24, 120}});
    const std::array ranges{v::Block{0, 128, 0, 0}, v::Block{128, 1, 0, 0}};
    plan.assign(ranges, 129, 2);
    return plan.meshes.size() == 2 ? 0 : 1;
}
```

- A block stores first slot, population from 1 to 128, prototype index and a one-based suppression mask index. Use 0 for no mask. Sort by prototype and within each prototype by the required draw order. Do not list the same slot twice unless a duplicate is intended. An empty span clears all command counts at the next dispatch. Validate the actual GPU source buffer against the capacity given to `assign`. Keep the mesh catalogue fixed and flag every change to profiles or blocks. Maximums are 32,768 blocks and 4,096 commands.
- To hide deleted or superseded instances without moving slots, pass a fourth argument to `assign`, a span of `Block` masks. Each mask contains four 32-bit words. Setting bit `lane % 32` in word `lane / 32` suppresses that lane. Several blocks can share a mask. The backends append masks to the uploaded table and remap references. Keep the CPU block indices one-based. Signal updates when masks change. A missing referenced mask is an error.
- Place the sphere at `a.xyz + (0, sphere.x * a.w, 0)`. Its radius is `options.x + abs(a.w) * hypot(sphere.y, sphere.w * abs(b.z) * length(b.xy)) + sphere.z * length(b.xy)`. Include all deformation and every level. Zero radius keeps the instance in the frustum pass. A perspective camera conservatively tests the eye and side planes. Hidden-surface occlusion and exact near/far clipping remain separate.
- Cutoffs increase in world units per pixel. Put thresholds one to four in `cutoffs` and the fifth in `tuning.x`. The selection uses distance to the sphere centre divided by vertical focal length in pixels. Set `options.y` to 1 for normal detail, less than 1 for finer detail or 0 to keep level zero until the optional physical transition. Use `options.zw` as a start and end distance for matching a permanent coarse representation before eviction. Equal endpoints disable that transition.
- To fade instead of switching in one frame, optionally list the same blocks and meshes under a pair of profiles. Set `transition = {0, 0, halfWidth, 0}` and `{0, 0, halfWidth, 1}`. The band runs from cutoff × (1 − halfWidth) to cutoff × (1 + halfWidth). Adjacent bands must be disjoint. Both profiles need their own output capacity. Outside a band, and in a shadow pass, only the primary emits. Inside, the finer primary and coarser companion emit complementary coverage. The detailed-to-permanent transition reaches the end of the last band before eviction.
- This encoding requires a **positive finite normal float** in `b.w` with nine dispensable low bits, such as a tint. No negative values or negative zero. In both profiles an output with sign set carries coverage in bits 0–7 (units of 1/255), companion flag in bit 8. Use `asfloat(asuint(b.w) & 0x7ffffe00u)` to decode a marked value. Leave unmarked values intact. Use the same per-pixel threshold pattern for both draws. With threshold sample s in [0,1), keep primary pixels where s is below their coverage and companion pixels where s is at least one minus theirs. This trades more draws and a small scalar quantisation for a smoother transition. For exact data or different shaders leave all four fields zero.
- Optional `tuning.yz` reduces density smoothly across a world-distance interval. Use it only where other geometry maintains coverage or small details can disappear. `tuning.w` staggers transitions by a fraction below 1. Both use a stable hash of `b.xy`. Choose varied, persistent values for that pair.
- The [shared compute shader](shaders/visibility.slang) reads nine float4s at the start of the uniform buffer. Supply four column-major matrix columns, eye/time, right, up, forward and viewport dimensions with reciprocal dimensions. Scale the right/up vectors by the respective half-frustum tangents, use unit forward and set `right.w = 0` for the camera. For a directional light set `right.w = 1` and supply the orthographic light matrix, with depth in [0, 1]. Keep all eye vectors and viewport values for consistent detail. Leave `up.w = 0` to match camera detail. A positive `up.w` sets a minimum shadow sample pitch in world units per texel and can reduce far caster detail. Check for detached shadows when increasing it. Keep `forward.w` zero for a shared light atlas. For a directional map consumed solely by the supplied eye, a positive value enables receiver culling. Set it in world units to bound the maximum normal displacement, filter footprint, comparison bias and any eye projection jitter. The shader conservatively clips the swept caster sphere against the expanded eye planes along increasing orthographic depth.

Compile `classifyMain`, `prefixMain` and `scatterMain` separately. The example build stages `visibility-{classify,prefix,scatter}.dxil` or `.wgsl` with column-major layout. Budget 4,672 bytes per reserved block for the dispatch table, mask capacity, ranks and full output, plus 96 bytes per prototype and 36 bytes per command. Account separately for the source, upload buffers and optional readback.

1. On [D3D12](d3d12/visibility.hpp), call `VisibilityPass::create` once, then `encode` before drawing. For several sequential views call `upload` once and `dispatch` per view. Pass `reuse = true` after the first view in the same submission. Draw each view before overwriting its output. Use one direct queue and wait for each frame slot's fence before writing its staging memory again.
2. On [WebGPU](webgpu/visibility.mjs), require `indirect-first-instance`, a storage source and a uniform buffer per simultaneous camera. Pass the validated tables to `update(blocks, profiles, catalogue, masks)` before `dispatch`. The fourth argument is an optional `Uint32Array`. After the first update the catalogue may be null. Use the optional third dispatch argument to select another camera buffer. Submit the previous frame before writing its buffers again.
3. Bind your geometry and pipeline, then call `bind` for a per-instance vertex slot with stride 32. D3D12 `draw` takes the first command and command count. WebGPU `draw` takes one command index. A measured run can copy the final counters for inspection after GPU completion. Ordinary frames need no readback. Recreate all affected buffers and bindings on a capacity change or device replacement.

The [kernel test](tests/kernels/main.cpp) runs this pass on D3D12 with empty, sparse and full masks and two cameras, and compares every drawn instance and measured count with a CPU reference. It also drives the depth pyramid on D3D12 and Vulkan, and the flow kernels where a D3D12 or Vulkan host stages them. Build the target `raysynapse-vulkan-kernels`, then pass its shader folder and a new output folder.

## Style particles over their lifetime

Give your draw shader up to 16 keys for size and linear RGBA. Pack your own `fx::LifetimeKey` values with [packParticleCurve](particle-curve.hpp) in C++ or use [the JavaScript packer](webgpu/particles.mjs). Both produce a 528-byte uniform payload. Upload it on edits and bind it in your material. Reuse an existing uniform block if it has enough space.

Include [particle-curve.slang](shaders/particle-curve.slang) and call `sampleParticleCurve(curve, saturate(age / lifetime), radius)` for a live particle. Draw at the returned radius and use the colour with straight alpha. Linear interpolation holds the first and last values outside their key times. Upload an empty curve to restore the original radius and opaque white. The optional helper leaves particle storage, collision sizes and simulation bindings unchanged.

See the [upload and shader example](../../docs/particle-batch.md#change-size-and-colour-over-life) and [Particle Lab's vertex stage](../../examples/particle-lab/sprite.slang). To check a live edit, select **WebGPU**, pause, change **Midpoint** and watch the sprites resize at the same playback time.

## Bounce particles on a moving mesh

The experimental [particle batch](../../docs/particle-batch.md) takes your particle records and a separate collision mesh. Use the same triangle and corner order at the start and end of a simulation tick. For skinned models, transform both poses into world metres after skinning. The batch advances and sorts particles. Bind your material and issue the indirect draw separately.

On WebGPU, pass flat XYZ triples, nine floats per triangle. This example reserves up to 256 triangles.

```js
const batch = await createParticleBatch(device, {
  capacity: 4096, interactions: true, moving: true, maxTriangles: 256
});
batch.setInteractions({triangles: before, friction: 0.1});
batch.load(myFloat32Records);
batch.setMovingCollider(before, after);
batch.run({steps: 1, eye, forward, restitution: 0.5});
```

On D3D12 use [ParticleBatch](d3d12/particles.hpp) with `particleInteract` compiled as a separate DXIL blob. Pass the triangle budget and `true` after that blob to enable motion. Use spans of [Triangle](particle-interactions.hpp) for each pose. See [both implementations](../../docs/particle-batch.md#move-a-receiver) and try **WebGPU → Graph → Mesh → Travel** in [Particle Lab](../../examples/particle-lab/README.md#add-a-second-burst).

Call `setInteractions` once when installing a mesh or replacing child rules. It resets the simulation. During playback repeat only the last two calls above with new poses. Pausing with zero steps preserves a pending pair. The first active step consumes it and later steps hold the end pose. For a teleport submit the destination twice. Omit the motion option for a fixed mesh.

Allow up to 32,768 triangles and three contacts per particle per step. The [motion report](../../docs/gpu-particles.md#pose-pairs) gives the first hit time and surface velocity. A time of −2 means the sweep stopped without resolving the remaining travel. Simplify the collision mesh or shorten the step. Fast rotations can pass between samples. For several poses in one 60 Hz tick use [sampled CPU contacts](../render/README.md#sample-a-moving-collision-mesh).

## Bend a flexible mesh

Reserve a contiguous tail of vertices and draws with `scene.deform.firstVertex` and `firstDraw`. Set conservative local draw bounds for the whole motion. Supply fixed bind vertices with ordinary RGB, valid normals and tangents. Use separate ranges for rigid draws. Add `raysynapse_stage_bend(my_player)` beside `raysynapse_stage_pipeline(my_player)`. The extra shader and buffers are optional. [LightingStudio::drawBend](../sample/lighting.hpp) uses a generated ribbon on both platforms.

```cpp
// Construct once. The declared tail stays immutable over this pipeline's life.
raysynapse::gpu::Pipeline pipe(scene, config, {.computeBend = true});
auto initial = scene.nodes[node].local;
raysynapse::render::Bend field{.reach = {2, -3, .4f, .2f}, .collar = .01f};
raysynapse::gpu::Effects effects{.packedMotion = true};

// Per frame, drive the positive and negative ends in local coordinates.
field.top = {.08f, -.06f, .002f, 0};
field.bottom = {-.02f, .01f, 0, 0};
scene.nodes[node].local = initial * field.carrier();
scene.updateWorld();
pipe.draw(input, light, effects, raysynapse::render::ScenePolicy{}, &field);
```

The [field](../render/README.md#local-bend-field) is borrowed for this call. The pipeline remembers the prior parameters for motion vectors, computes the current vertices before lighting, and refits the moving ray geometry on DXR. Camera cuts and changes to the pivot, scale, reach, vertical gains or collar discard prior positions. A single pipeline uses one field for the whole tail. Keep its revision fixed and disable CPU skinning there. For mixed or independent streams, use the lower-level device passes and provide a separate field per range. Keep the CPU skinning path for poses driven by a skeleton.

## Choose the size and filter

For bright saturated material, try `effects.finish.luminanceShoulder = true;` with a photometric raster camera. This optional [display curve](../../docs/finish.md) takes precedence over `filmic`. Reset the flag to restore the selected curve. Rebuild consumers and restage the display shaders together. Use named fields when setting `Finish` because the new flag precedes `bloomFilter`.

`Pipeline::localMemoryHeadroom()` returns an optional byte count. D3D12 queries the active adapter's current DXGI local segment budget minus current usage and `Config::reservedMiB`, clamped to zero. Vulkan does the same with `VK_EXT_memory_budget`. A query failure or WebGPU returns `std::nullopt`. This is a snapshot, with no reservation or prediction of throughput. The [starter](../../docs/reach.md) checks once at startup and leaves the choice with the player.

Two [experimental raster switches](../../docs/lighting-motion.md) default to false. `Finish::coverageBloom` uses partial coverage for bloom extraction. `Effects::guardHistory` softens the confidence boundary in photometric temporal resolve. Leave both disabled when tracing. Reset history between comparisons. Neither restores missing geometry samples.

## Edit a scene under its pipeline

A pipeline follows a scene that grows. Append vertices, indices, textures, materials, nodes and draws to your `render::Scene`, or rewrite existing ones in place, then describe what changed in a `render::SceneEdit` and call `Pipeline::edit`. Only the listed ranges are sent. When a buffer is too small the pipeline allocates one of at least twice the size, copies the old contents on the GPU and releases the old buffer when no submitted frame reads it. Shaders, render targets, a [second raster profile](#prepare-a-second-raster-profile), temporal history and cached shadow pages stay as they are.

```cpp
#include "raysynapse/render/append.hpp"

// `scene` already draws under `pipeline`. `mesh` is another render::Scene of yours, for
// example from MeshBuilder or a loaded pack. appendStatic adds it and says where it went.
const auto part = raysynapse::render::appendStatic(scene, std::move(mesh));
scene.updateWorld();

const raysynapse::render::SceneEdit::Range vertices{part.firstVertex, part.vertexCount};
const raysynapse::render::SceneEdit::Range indices{part.firstIndex, part.indexCount};
std::vector<std::uint32_t> textures(part.textureCount);
for (std::uint32_t i = 0; i < part.textureCount; ++i)
    textures[i] = part.firstTexture + i;
const raysynapse::gpu::SceneStorage storage =
    pipeline.edit({.vertices = {&vertices, 1}, .indices = {&indices, 1}, .textures = textures});
pipeline.draw(input, light, effects);
```

You can also write the arrays yourself. `appendStatic` is only a convenience for whole meshes.

| `SceneEdit` member | List here |
|---|---|
| `vertices`, `indices` | Every range you appended or rewrote. An appended element you leave out stays unwritten on the device, so do not draw it before a later edit lists it |
| `textures` | Each texture you appended or replaced, once. Every appended texture must be listed |
| `draws` | Existing draws that now show another mesh, or whose vertices you moved. Their motion vectors and cached shadows start again. Without the entry a cached shadow keeps the old outline. Appended draws need no entry |

Materials, nodes and draws are read from the scene on every edit and need no entry of their own. The call returns `SceneStorage` with the bytes it sent, the vertex and index bytes now reserved, the bytes of replaced storage still waiting for frames in flight and whether anything grew.

- **Only grow.** Never erase or reorder elements. To take something away, hide its draw and give its vertices, indices and draw to the next mesh. Keep the white and flat textures the constructor appended.
- **Ranges.** The [shared edit planner](passes/stream.cpp) merges overlapping or adjacent ranges and checks updated indices and physical buffer sizes before patch writes. Growth copies only published rows. A patch wins over that copy. WebGPU retains the accepted draw table and borrows the host index array for wire inspection. It prepares replacement buffers, images and primary material groups before publishing them. If a later binding operation or queue rejection leaves the scene unusable, rebuild the pipeline from the current host scene. See [live meshes](../../docs/streaming.md) for a working loop.
- **Retry.** Correct a refused edit and submit it again before drawing. Vulkan keeps staged edits for a retry if recording or submission fails before queue acceptance. Once the queue accepts the copies, a later presentation failure does not replay them.
- **Between frames.** Call it after changing the arrays and before the next draw, and not between `renderTo` and the `draw` or `present` that ends the frame.
- **Animation.** The [animated tail](#lifetime-and-inputs) may appear or start earlier with an edit. List the vertices it newly covers. Poses published before the edit are still sent.
- **Settings.** Edits need `Tracing::raster`, `Quality::computeBend = false` and `Quality::materialMaps = false`. With ray tracing, a [bend](#bend-a-flexible-mesh) or live material maps the call throws `std::logic_error` and names them. With [GPU skinning](../../docs/skinning.md#add-and-remove-actors-while-the-game-runs) add or remove the actor in the same step. The [Stage](../../docs/stage.md) tracks the new range if a growing static mesh displaces the animated vertices.
- **Errors.** An unusable edit throws `std::invalid_argument` before anything changes. That includes a texture whose data does not match its size. On D3D12 compressed data that cannot be decoded throws `std::runtime_error`, also before anything changes. A scene that outgrows the device throws `std::length_error` that names both sizes. `Pipeline::limits()` returns them beforehand: 4 GiB for one buffer on D3D12, the device's `maxBufferSize` and `maxStorageBufferBindingSize` on WebGPU.
- **Cost.** A small change is cheap enough for every frame. The call checks each draw and material once and sends the listed ranges. On D3D12 the copies wait for the next frame and run right before it, so several edits in one frame share one submission. Many edits without a frame between them are sent from time to time by themselves. `SceneStorage::retiring` therefore falls only after a later frame has finished. A new image and a buffer that has to grow take longer.
- **Vulkan.** Invalid edits throw before updating the live scene, checking counts, `SceneEdit::levelsOnly` rules, draws, textures, materials and changed or added indices. Overlapping ranges merge once. On a busy device, or for vertex edits on a pure device-local vertex buffer of 64 MiB or more, in-place vertex, index and baked-light writes up to 4 MiB pending save a snapshot and return without waiting. The next raster view stages queued snapshots into a per-flight transfer buffer within the 48 MiB scratch admission check and copies them in call order on the GPU before drawing. On an idle or drained device without GPU staging, host-mapped buffers write directly and pure device-local vertex buffers stage updates in blocks up to 16 MiB after allocating staging up front. Edits wait for prior work when any buffer outgrows capacity, textures, material bindings, draw tables or lobe maps change, `Quality::rayShadows` is reserved, or pending writes pass 4 MiB. Growth keeps queued writes, waits for the copy and keeps shadow-page and monitor bindings. Direct3D 12 and WebGPU keep their existing edit paths.
- **HUD.** On D3D12 a HUD sprite can show a scene texture only if the scene had it when the HUD was first used. WebGPU has no such limit. Native Vulkan reads scene textures from the current texture set on the next frame.
- **Your own renderer.** `render::Renderer::grow()` follows the same growth for a CPU renderer you keep yourself, and `restart(id)` marks a draw that shows another mesh.

On the RTX 4090 an edit that grew a 45 MiB scene to 69 MiB took one frame of 17 to 19 ms on D3D12 and 13 to 16 ms in Chromium, against 230 ms to create a new pipeline for the small starter scene. See the [measurements](../../docs/progress.md#spawn-and-remove-models-without-a-pause). The [stage](../../docs/stage.md) does this bookkeeping for whole models, with handles, reuse of freed storage and budgets. [stage-check](../../examples/stage-check/README.md) compares a grown scene with one uploaded at once.

## Lifetime and inputs

1. Finalize scene topology, animation ranges and bindings before constructing a view. [Map binding](../render/bindings.hpp) may append shared white and flat-normal defaults. Keep the scene in place and the window or canvas valid through destruction. To add meshes, textures or draws later, [edit the scene](#edit-a-scene-under-its-pipeline). Rebuild to remove elements, reorder them or change sidedness.
2. Update transforms, visibility, factors and lighting between frames. Keep world transforms nonsingular and orientation preserving. Bake mirrored geometry before import. Call `scene.updateWorld()` after local edits. Use one Device or Pipeline per surface on one thread. Consume borrowed packets before preparing another frame.
3. [Animation](../animation/README.md) uses a contiguous tail of vertices and draws. Publish the pose before drawing. Each device uploads the tail when its revision changes. Use ordinary vertex colour with Device. With Pipeline and `packedMotion` set, use `actor.skin(scene, player, true)` and seed the new pose twice on a seek. This encoding sacrifices vertex alpha. To preserve fading particles before the opaque rig, set `Effects::firstPackedDraw` to the first rig draw and leave `scene.deform.firstDraw` at the common tail. The default retains whole-tail packing. See the [mixed example](../../docs/fx-runtime.md).
4. Skip zero extents. Update the canvas drawing buffer and call `resize(w, h)` with physical pixels, then update camera aspect and input dimensions. Pipeline resets history on resize, camera cuts, changes to lights or effects and skipped surface submissions. Render targets keep their own size, so call `setTargets` when they should follow the window. Call `reset()` or set `input.cut` on teleports, material edits and other discontinuities.
5. Handle exceptions at the host boundary. Correct invalid data before retrying. On graphics device loss stop rendering and recreate the device and resources. Follow the [WebGPU startup and recovery rules](webgpu/README.md#browser-startup-and-lifetime) for browser sessions.

## Extend the pipeline

To add an effect, a look, a resource of the shaders, an image of a view or another graphics API, follow [the architecture page](../../ARCHITECTURE.md#add-to-a-frame). Every backend makes its objects from the same lists and records the same steps.

Keep the [instance layout](shaders/types.slang), [forward uniforms](lighting.cpp) and [pipeline constants](transport.hpp) synchronized with their shaders. For custom passes use the [Windows](d3d12/README.md#extending-the-native-pipeline) or [browser](webgpu/README.md#custom-passes) primitives. [raysynapse_shader](compile.cmake) accepts an output variable, output directory, stem, source path, entry point, stage and optional flags. It uses column-major matrices, SM 6.5 DXIL on Windows and `WEB=1` WGSL on Wasm. Track additional include directories in build dependencies.

### Reflect at a dielectric surface

Include [dielectric.slang](shaders/dielectric.slang) in a custom Slang pass. `dielectricReflectance(-dot(ray, normal), nIncident / nTransmitted)` returns the unpolarized reflected fraction at a smooth, lossless boundary. Use finite positive indices, a unit ray toward the surface and a unit normal facing the incident medium. The cosine is clamped to [0, 1]. Equal indices return 0 and total internal reflection returns 1.

`reflectPoint(point, normal, distance)` mirrors a position across `dot(normal, position) = distance`. Supply a unit plane normal and a signed distance in the same coordinate system as the point. Both functions are pure shader math. The host supplies the reflected and transmitted light, clipping, render targets and fallback. See the [example and precision limits](../../docs/medium.md#reflect-at-a-dielectric-surface).

## Test conservative depth rejection

The optional [packed depth pyramid](occlusion.hpp) and [compute passes](shaders/occlusion.slang) take current-camera **reversed** depth samples. The caller supplies one linear array of 32-bit floats in pixel order, then sample order. Read every 1× or 4× sample from opaque geometry. Clear, invalid samples and incomplete tiles keep boxes visible. Only a strictly nearer surface across the entire padded projection can reject a box.

```cpp
#include <raysynapse/device/occlusion.hpp>

bool hidden(std::span<const float> depth) {
    using namespace raysynapse::gpu::visibility;
    OcclusionParams params{{128, 96, 4, 0}, {1, 21, 21, 0},
                           {64.f, 48.f, .01f, 12000.f}, {64.f, 48.f, 0, 0}};
    OcclusionPyramid pyramid;
    pyramid.build(params, depth);
    return pyramid.occluded(params, {{-1, -1, 8, 0}, {1, 1, 10, 0}});
}
```

Pass a positive-forward view-space box enclosing all deformations and detail levels. Set the current camera and depth tokens to the same nonzero value only for the exact same frame, jitter, viewport and lens. Set the caster field for shadow work. Skip rejection on missing inputs, invalid history, camera cuts without a fresh depth seed, or an unsupported sample count. Check dimensions and buffer sizes on the CPU before issuing any work. The CPU builder throws on malformed layouts.

Dispatch `reduceMain` over each output level in 8 × 8 groups with a separate immutable parameter block per dispatch. Use `occlusionLevel` for packed offsets. The first level reduces 4 × 4 pixels including every sample. Later levels halve each axis with upward rounding. Order writes before dependent reads, including a UAV barrier between levels on D3D12. Dispatch `queryMain` over 64 boxes per group. Only flag 1 means hidden. Bindings 0–4 are the uniform block, source depths, boxes, writable levels and writable flags. These controls have no effect on existing draw lists until a host supplies depth and consumes the flags. Start with counts only and compare to an unculled raster oracle. See the independent hardware checks.

## Experimental differential motion

When narrow triangles on one smooth moving object appear to lose history, compare the two motion paths. This option interpolates the difference between previous and current clip coordinates. It preserves the previous depth separately and rejects reprojection at or behind the previous eye plane. The history weights, jitter convention, depth and velocity checks stay the same.

Rebuild the library and application together after updating the `Quality` header. Stage the matching shader pair on the host target. Never substitute either stage individually. Their internal varying has a different meaning from the ordinary pair.

```cmake
raysynapse_stage_pipeline(my_player)
raysynapse_stage_photometric(my_player)
raysynapse_stage_differential_motion(my_player)
```

```cpp
raysynapse::gpu::Quality quality{};
quality.photometric = true;
quality.sceneSamples = 4;
quality.differentialMotion = true;
```

Use that quality at pipeline construction. Request temporal sampling on the view and keep consecutive frames in the same pipeline. Compare with a fresh pipeline setting `differentialMotion` to false. Restore the original path by omitting the option and its staging call. The [meter](../sample/README.md#compare-differential-motion) exercises this without a consumer.

Set `Effects::continuousLighting` for a sun that turns smoothly. A fast one keeps less history by itself. Leave it false for a fast lamp. Retaining history across a fast change of its light produced visible lag at a moving boundary, even when both devices agreed.

This pilot covers ordinary photometric raster on both APIs and the Windows ray-query path. The default stays off. Missing programs are setup errors. The profile rejects atmosphere, shadow pages, directional refinement, sample-frequency cutouts and the joint filtering pipeline. Changing a depth calculation cannot distinguish separate objects with indistinguishable depth and velocity. Evaluate disocclusions, deformation and transparency on your own content before using it.
