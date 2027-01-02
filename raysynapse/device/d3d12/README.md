# Direct3D 12 adapter

Link `RaySynapse::device` on Windows. The [forward Device](../device.hpp) and [lighting Pipeline](../pipeline.hpp) require a hardware adapter with Direct3D feature level 12.0 and Shader Model 6.5. The adapter selects a high-performance hardware device. Use `adapter()` to report its name. `Config::debug` requires the Windows Graphics Tools debug layer.

For a custom D3D12 pass using the low-level [Context](context.hpp), pass `DXGI_GPU_PREFERENCE_MINIMUM_POWER` as the second constructor argument to try the low-power hardware first. The default stays high performance. Both orders skip software and unsupported hardware. Check `context.name` before labelling a measurement. The preference does not guarantee a distinct GPU.

## Render and resize

1. Follow the [player example](../README.md#integrate-a-player). Use `raysynapse_stage_forward(my_player)` for Device and `raysynapse_stage_pipeline(my_player)` for Pipeline. Set `Config::shaderDirectory` to the staged `shaders` folder. Use physical pixels for width and height. For an HWND surface, keep the borrowed window valid until the view has been destroyed. A null handle selects offscreen rendering.
2. Finish constructing the [scene](../../render/scene.hpp), [animation ranges](../../animation/README.md) and [material bindings](../../materials/README.md) first. Both APIs upload geometry and textures and retain a reference to the scene for deformation updates. Rebuild the view after changes to topology, texture contents, material maps or sidedness.
3. For [Device](device.cpp), prepare a direct, filled, single-sample packet and call `render(packet, lighting)`. For [Pipeline](transport.cpp), call `draw(input, lighting, effects, policy)`. See the [lighting options](../README.md#lighting-and-quality) for raster, tracing and temporal sampling.
4. The window path presents on vertical sync. Offscreen, call `capture(path)` to save a PNG of the most recent frame. Capture waits on a copy fence. Capturing a swap chain or capturing without a completed draw since creation or resize throws. Keep readback outside performance measurements.
5. Skip minimized or zero-size frames. Call `resize(width, height)`, update camera aspect and draw with matching dimensions. Resize waits for outstanding submissions before replacing the surfaces. Pipeline discards temporal history. Use the same thread for rendering, resizing, capture and shutdown.

For an offscreen `Device`, set `config.offscreenClear = lighting.clear` before construction if using a custom background. The default matches `Lighting{}`. On a change of extent, `device.resize(width, height)` retains that hint. Use `device.resize(width, height, nextLighting.clear)` to change it with the size. Same-size requests keep the existing surface and hint. Components must be finite and in [0, 1].

The render call always clears to the requested colour. A mismatch with the hint can produce a debug performance message. It never reallocates the display. Keep the colour stable for fast clears. The swap chain and WebGPU canvas use their platform's allocation policy. The lighting pipeline uses its own targets.

## Choose a lighting path

Set `Quality::tracing` at Pipeline construction. `Tracing::raster` uses a reflective shadow map. `Tracing::automatic` selects inline DXR 1.1 on supporting hardware and raster on other adapters. `Tracing::required` throws when DXR is unavailable. Use `tracing()` to check which path was selected. Errors creating shaders, resources or the hierarchy propagate to the host. On device loss recreate the graphics resources before drawing again.

[Run the studio](../README.md#build-the-studio) with `out/checked --require-rays --debug` after the executable name to require DXR and validate the two lighting runs. Look for the adapter name, seven `frame-*.png` images and 32 each under `light-*.png` and `ray-*.png`. Compare the reflected emitter in `ray-16.png` with reflections off in `ray-15.png` and the hidden emitter in `ray-31.png`.

## Check recreation and streaming on hardware

The [manual regression](recovery-tests.cpp) runs offscreen at 640 × 360 with one raster sample, fixed exposure, debug validation and [memory tracking](../../../docs/memory.md). Install Windows Graphics Tools and use the [Windows build tools](../../../docs/build.md). From a developer PowerShell at the repository root, set `$card` to a distinctive, case-sensitive part of the high-performance adapter's name. Each run needs a fresh output directory.

```powershell
cmake -S raysynapse -B out/recovery -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DRAYSYNAPSE_BUILD_ASSETS=ON -DRAYSYNAPSE_BUILD_DEVICE=ON -DRAYSYNAPSE_HARDWARE_RECOVERY=ON
cmake --build out/recovery --target raysynapse-hardware-recovery
$test = '.\out\recovery\device\recovery\raysynapse-hardware-recovery.exe'
& $test $card out/recreated --recreate 2
& $test $card out/streamed --stress 2
& $test $card out/long-stream --stress 2 --seconds 1800
```

The switch defaults to off. The executable stays outside the default build and CTest. A missing hardware match, software adapter, absent debug layer or unavailable worker thread in the streaming check fails the run. The count is at least two. The optional duration keeps repeating whole streaming cycles until both minima have elapsed.

- `--recreate` destroys and rebuilds a healthy Pipeline. Two posed cards span the 96 MiB index upload boundary, and their cast is large enough to load before the first frame. The test compares direct skin output and file-backed pixels against separate output with owned pixels. It stages an edit before teardown and refuses one image read during every rebuild. The application catches the error, retries with the same scene and checks the first recovered frame against the edited reference. The old device is already gone during this retry.
- `--stress` cancels a load, refuses a truncated pack and an invalid edit, reloads the pack on a worker and edits vertices and a 4 MiB texture. Each 57-frame cycle fills two slots, then replaces twelve meshes in four steps apiece. One mesh takes 1,327,104 bytes. The test checks stale tickets, partial publication, eviction, return to the original picture, storage retirement and stable allocation sizes and counts. The reusable edit pool has a separate 4 MiB limit.

Both reconstruction modes first simulate a local refusal of staging storage and interrupt one upload after its first batch completes. They check retirement and retry on the same context. These tests avoid physical memory exhaustion and do not interrupt a submitted GPU command. A separate resize check draws at half and full size, checks three successive history ages at each size and compares the accumulated full-size image against the control.

Each live file-backed Pipeline must also handle an unreadable texture replacement. The test checks the original picture after the refusal, retries from the same source, and compares again. The mesh buffer capacity must stay fixed. The first replacement can grow the descriptor heap. A two-cycle rebuild makes 41 submissions. Two streaming cycles make 115, including the initial frame.

### Request a controlled loss

Run this separately, only when you want to test [device loss](../../../docs/graphics-failures.md). Each cycle calls `Pipeline::loseDevice()` after the capture fence completes and a new edit is queued. The next edit and draw must each throw `DeviceLost` with the same report. The test then rebuilds as above.

```powershell
& $test $card out/removed --lose-device 2
```

Exercise the [two compact weight layouts](../../../docs/skinning.md#share-weights) on separate runs. Use `--weight-stride 32` or `--weight-stride 48` after the cycle count for recreation or application-local removal. Omit the option for the original 64-byte layout.

```powershell
python tools/watch-recovery.py $test $card out/four --recreate 2 --weight-stride 32
python tools/watch-recovery.py $test $card out/pairs --recreate 2 --weight-stride 48
python tools/watch-recovery.py $test $card out/shared --recreate 2 --weight-stride 64 --shared-full
python tools/watch-recovery.py $test $card out/fixed --lose-device 2 --weight-stride 64 --shared-full --fixed-rest
```

Both compact fixtures and `--shared-full` bind the same weight span to two independent palettes with two joints each. Use the latter to test all eight active slots on the original shader. The 48-byte fixture uses five nonzero slots including the last joint in the last packed pair. Each run compares against an ordinary 64-byte control, checks a failed upload and replays its edits. The retry checks the reserved bytes. The watchdog checks the requested stride, shared row count and device payload on every rebuild. Alternating row weights make indexing errors visible. A separate 14-vertex case abandons the first deferred upload and a reshape before submission, retries both and checks the GPU positions and prior pose against CPU skinning. Its four submissions appear under `shortSharedSubmissions` outside the frame count. With `--fixed-rest`, the same test instead expects two submissions, checks that shape edits are refused and verifies both stored row counts. Keep the executable and watchdog at the same revision.

This calls [RemoveDevice](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device5-removedevice) on the [D3D12 device shared by this process on that adapter](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-d3d12createdevice). Keep it in the standalone process. No adapter reset or driver timeout is requested. An expected `DXGI_ERROR_DEVICE_REMOVED` can appear on standard error during teardown.

### Watch for stalls

Use the [watchdog](../../../tools/watch-recovery.py) with 64-bit CPython 3.9 or newer on Windows. Replace the leading `&` in any test command with `python tools/watch-recovery.py` and its options. This example watches an hour of streaming.

```powershell
python tools/watch-recovery.py --timeout 120 --interval 0.25 $test $card out/watched --stress 2 --seconds 3600
python tools/recovery-summary.py out/watched out/stream-report
```

The [summary](../../../tools/recovery-summary.py) checks the completed log and retained image hashes before writing `summary.json` and SVG charts to a fresh directory. Compare memory and handles at equivalent points in the workload. For recovery, graphics trends use completed cycles. For timed streaming, they use elapsed time at each return. A short run can show a missed release but cannot establish an hourly leak rate. Submission times include CPU waits and exclude capture work.

By default the script samples its child every 0.25 seconds. The sibling file `out/watched.watch.jsonl` records elapsed and idle seconds, manifest size, [private commit and working set](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex) in bytes, handle count and final status. Choose a fresh name for each run. After 120 seconds without manifest growth, including startup, the watchdog requests a [normal minidump with thread information](https://learn.microsoft.com/en-us/windows/win32/api/minidumpapiset/ne-minidumpapiset-minidump_type) at `out/watched.timeout.dmp` and terminates only the child it started. Keep dumps private. They can contain sensitive data from all thread stacks.

Exit code 124 means a stall. Look for `dump` or `dumpError` in the watchdog log. Code 1 means the child failed. Both include the last reported stage, cycle, frame and any failure message available from the manifest. Code 2 indicates a wrapper error or incomplete evidence, including missing progress, reports or mismatched PNG hashes. A successful run returns zero.

Keep the executable, pack and staged shaders unchanged until the watchdog exits. It verifies those files and all retained PNGs against the manifest. It also checks decoded pixel hashes for each comparison, including the earlier frames replaced on disk. Streaming compares every active and return frame. It checks the intermediate images on cycles 1, 2 and every 60th cycle. The final watchdog entry lists the adapter, cycles, frames, retained captures, graphics and transfer peaks and maximum handle count at teardown. Run `python -B tools/watch-recovery-test.py` to test the manifest checks without a device.

### Read the result

Look for `passed` and exit code zero. Inspect the PNGs and `manifest.jsonl` for input and image hashes, adapter, driver when available, cycle and frame progress, submission and setup times, memory, validation messages and any loss reports. The first and latest comparisons stay on disk. A pixel mismatch stops at the first differing channel. Readback is outside submission timing. This small regression checks deterministic recovery with debug validation. Production timing, physical adapter failures and [the full qualification workload](../../../docs/qualification.md) need separate evidence.

## Extending the native pipeline

The native headers below support custom passes. Keep portable application code on the [shared API](../README.md).

- [Context](context.hpp) manages the device, command queue, fences, descriptors and resource states. The [frame slots](slot.hpp) recycle command allocators, mapped uploads and acceleration structure staging only after the submission serial completes. Drain before destroying any resources still in use.
- [Display](display.hpp) owns either a three-image flip chain or one offscreen image and uses RTV slots starting at zero. Release wrapped references before resizing. A display image starts and ends each submission in `PRESENT`.
- [Geometry](geometry.hpp) uploads interleaved vertices, global indices and mip chains. Descriptor slots are reserved entries, optional host images, then albedo, normal and ORM triples. A host may supply packed 3D images and request per-draw triangle offsets. Upload borrows the bytes only until it returns. Use a fresh geometry object and heap for each upload. Wait for in-flight work to finish before retiring the previous pair.
- [Pipeline helpers](pipeline.hpp) load shader bytecode and build root signatures and graphics states. The [mesh shader inputs](../shaders/mesh.slang) use frame constants at b0, the constants of a draw at b1, structured instances at t0, a wrapping sampler at s0 and three material maps at t1 through t3. Pass the number of the object to `vertex()`: the scene programs read it from the vertex stream `TEXCOORD6`, and a pass that sets it as the first constant at b1 passes `command.id + instanceID`. Both paths use counter-clockwise front faces and D32 depth. Transparent draws use straight-alpha blending with depth testing and no depth writes. The [indexed encoder](../../render/encode.hpp) requires the same bindings throughout each run of one material.
- [Transport](transport.cpp) binds raster light fields at t4–t5 or the [ray query resources](../shaders/queries.slang) at t6–t9 with an unbounded texture table starting at t10. The scene pass writes HDR and motion/depth to two RGBA16F targets. The [resolve](../shaders/resolve.slang) samples those targets and the previous history, then writes the display and the next history. Keep history read and write targets distinct.

## Optional DXR hierarchy

Custom passes can use [Rays and RayPolicy](rays.hpp) when `context.raytracing` reports DXR 1.1 support. The stock Pipeline handles this internally. Device stays rasterized.

1. Prepare one `RayPolicy` per uploaded draw in original ID order. A zero mask at creation omits that draw. For included draws set a nonzero 8-bit query mask and a 24-bit hit group offset. Set `opaque = false` for geometry whose intersections need shader confirmation. Enable `refittable` for draws whose vertices can change. Membership is independent of camera culling.
2. Create a fresh `Rays` and call `create(context, geometry, policy)`. This builds one bottom-level acceleration structure (BLAS) per included draw, preserving original draw IDs. Keep geometry alive and recreate the hierarchy if topology or build policy changes. Allocate one upload buffer of at least `stagingBytes()` per in-flight slot.
3. Use `setMasks(masks)` before update to change visibility of included draws. Supply masks in original draw order. The stock Pipeline uses bit 0 for shadow occlusion and bit 1 for non-blended surfaces visible to reflection and diffuse rays. Hidden draws use zero. A visible solid with shadow casting disabled can still appear in a reflection.
4. Call `update(list, packet.instances, staging, deformed)` on the same ordered graphics queue. Include every original draw transform. Set `deformed` when vertex positions changed and restore shader-readable vertex states before updating. This refits the enabled BLASes and rebuilds the top-level acceleration structure (TLAS) for first use, vertex refits, changed masks or changed transforms. Bind `address()` to the acceleration structure SRV after recording the update.
5. Wait for the submission fence before reusing its staging buffer. Drain before releasing the hierarchy or its geometry.

## Optional reconstruction

[RaySynapse::upscale](upscale/README.md) is a separate Windows integration for DLSS Super Resolution or Ray Reconstruction. A custom host supplies HDR, depth, motion and the required guides and chooses a fallback. The stock Device and Pipeline present their own output. Enabling `RAYSYNAPSE_ENABLE_STREAMLINE` builds the adapter and leaves host integration explicit. See the [input contract](upscale/README.md#input-contract) and [standalone hardware proof](upscale/README.md#verify-from-a-copy-of-the-engine) before enabling it.

## Device bends

Create [`BendPass`](bend.hpp) once with the packed immutable source vertices and the largest output range in vertices. Stage `bend.dxil` with `raysynapse_stage_bend`. Creation uploads the vertices in blocks of up to 32 MiB and waits for each. For each changed range use `render::BendProfile::pose(current, prior, count, reset)` with vertex offsets in the profile and a byte offset into the final buffer. Keep counts at most 65,535 groups of 128 and all buffers alive through the submission fence.

Encode on the direct list before shadow passes and ray refits. Keep the final destination in copy-destination state or eligible for implicit promotion from common. Pass `reuseScratch = false` for the first dispatch of a submission and `true` for subsequent dispatches. Each pass orders UAV writes before copying its range. Transition the destination to all required vertex and shader read states after the last copy, then refit affected geometry. Rebind the next pipeline before issuing draws. Leave unchanged ranges resident only when the consumer ignores stale previous positions. The [host in the package check](../tests/installed/bend.cpp) bends two ranges in one submission.
