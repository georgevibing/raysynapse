# Direct3D 12 adapter

Link `engine::device` on Windows. The [forward Device](../device.hpp) and [lighting Pipeline](../pipeline.hpp) require a hardware adapter with Direct3D feature level 12.0 and Shader Model 6.5. The adapter selects a high-performance hardware device. Use `adapter()` to report its name. `Config::debug` requires the Windows Graphics Tools debug layer.

For a custom D3D12 pass using the low-level [Context](context.hpp), pass `DXGI_GPU_PREFERENCE_MINIMUM_POWER` as the second constructor argument to try the low-power hardware first. The default stays high performance. Both orders skip software and unsupported hardware. Check `context.name` before labelling a measurement. The preference does not guarantee a distinct GPU.

## Render and resize

1. Follow the [player example](../README.md#integrate-a-player). Use `engine_stage_forward(my_player)` for Device and `engine_stage_pipeline(my_player)` for Pipeline. Set `Config::shaderDirectory` to the staged `shaders` folder. Use physical pixels for width and height. For an HWND surface, keep the borrowed window valid until the view has been destroyed. A null handle selects offscreen rendering.
2. Finish constructing the [scene](../../render/scene.hpp), [animation ranges](../../animation/README.md) and [material bindings](../../materials/README.md) first. Both APIs upload geometry and textures and retain a reference to the scene for deformation updates. Rebuild the view after changes to topology, texture contents, material maps or sidedness.
3. For [Device](device.cpp), prepare a direct, filled, single-sample packet and call `render(packet, lighting)`. For [Pipeline](transport.cpp), call `draw(input, lighting, effects, policy)`. See the [lighting options](../README.md#lighting-and-quality) for raster, tracing and temporal sampling.
4. The window path presents on vertical sync. Offscreen, call `capture(path)` to save a PNG of the most recent frame. Capture waits on a copy fence. Capturing a swap chain or capturing without a completed draw since creation or resize throws. Keep readback outside performance measurements.
5. Skip minimized or zero-size frames. Call `resize(width, height)`, update camera aspect and draw with matching dimensions. Resize waits for outstanding submissions before replacing the surfaces. Pipeline discards temporal history. Use the same thread for rendering, resizing, capture and shutdown.

For an offscreen `Device`, set `config.offscreenClear = lighting.clear` before construction if using a custom background. The default matches `Lighting{}`. On a change of extent, `device.resize(width, height)` retains that hint. Use `device.resize(width, height, nextLighting.clear)` to change it with the size. Same-size requests keep the existing surface and hint. Components must be finite and in [0, 1].

The render call always clears to the requested colour. A mismatch with the hint can produce a debug performance message. It never reallocates the display. Keep the colour stable for fast clears. The swap chain and WebGPU canvas use their platform's allocation policy. The lighting pipeline uses its own targets.

## Choose a lighting path

Set `Quality::tracing` at Pipeline construction. `Tracing::raster` uses a reflective shadow map. `Tracing::automatic` selects inline DXR 1.1 on supporting hardware and raster on other adapters. `Tracing::required` throws when DXR is unavailable. Use `tracing()` to check which path was selected. Errors creating shaders, resources or the hierarchy propagate to the host. On device loss recreate the graphics resources before drawing again.

[Run the studio](../README.md#build-the-studio) with `out/checked --require-rays --debug` after the executable name to require DXR and validate the two lighting runs. Look for the adapter name, seven `frame-*.png` images and 32 each under `light-*.png` and `ray-*.png`. Compare the reflected emitter in `ray-16.png` with reflections off in `ray-15.png` and the hidden emitter in `ray-31.png`.

## Extending the native pipeline

The native headers below support custom passes. Keep portable application code on the [shared API](../README.md).

- [Context](context.hpp) manages the device, command queue, fences, descriptors and resource states. The [frame slots](slot.hpp) recycle command allocators, mapped uploads and acceleration structure staging only after the submission serial completes. Drain before destroying any resources still in use.
- [Display](display.hpp) owns either a three-image flip chain or one offscreen image and uses RTV slots starting at zero. Release wrapped references before resizing. A display image starts and ends each submission in `PRESENT`.
- [Geometry](geometry.hpp) uploads interleaved vertices, global indices and mip chains. Descriptor slots are reserved entries, optional host images, then albedo, normal and ORM triples. A host may supply packed 3D images and request per-draw triangle offsets. Upload borrows the bytes only until it returns. Use a fresh geometry object and heap for each upload. Wait for in-flight work to finish before retiring the previous pair.
- [Pipeline helpers](pipeline.hpp) load shader bytecode and build root signatures and graphics states. The [mesh shader inputs](../shaders/mesh.slang) use frame constants at b0, an instance ID at b1, structured instances at t0, a wrapping sampler at s0 and three material maps at t1 through t3. Both paths use counter-clockwise front faces and D32 depth. Transparent draws use straight-alpha blending with depth testing and no depth writes. The [indexed encoder](../../render/encode.hpp) requires the same bindings throughout each run of one material.
- [Transport](transport.cpp) binds raster light fields at t4–t5 or the [ray query resources](../shaders/queries.slang) at t6–t9 with an unbounded texture table starting at t10. The scene pass writes HDR and motion/depth to two RGBA16F targets. The [resolve](../shaders/resolve.slang) samples those targets and the previous history, then writes the display and the next history. Keep history read and write targets distinct.

## Optional DXR hierarchy

Custom passes can use [Rays and RayPolicy](rays.hpp) when `context.raytracing` reports DXR 1.1 support. The stock Pipeline handles this internally. Device stays rasterized.

1. Prepare one `RayPolicy` per uploaded draw in original ID order. A zero mask at creation omits that draw. For included draws set a nonzero 8-bit query mask and a 24-bit hit group offset. Set `opaque = false` for geometry whose intersections need shader confirmation. Enable `refittable` for draws whose vertices can change. Membership is independent of camera culling.
2. Create a fresh `Rays` and call `create(context, geometry, policy)`. This builds one bottom-level acceleration structure (BLAS) per included draw, preserving original draw IDs. Keep geometry alive and recreate the hierarchy if topology or build policy changes. Allocate one upload buffer of at least `stagingBytes()` per in-flight slot.
3. Use `setMasks(masks)` before update to change visibility of included draws. Supply masks in original draw order. The stock Pipeline uses bit 0 for shadow occlusion and bit 1 for non-blended surfaces visible to reflection and diffuse rays. Hidden draws use zero. A visible solid with shadow casting disabled can still appear in a reflection.
4. Call `update(list, packet.instances, staging, deformed)` on the same ordered graphics queue. Include every original draw transform. Set `deformed` when vertex positions changed and restore shader-readable vertex states before updating. This refits the enabled BLASes and rebuilds the top-level acceleration structure (TLAS) for first use, vertex refits, changed masks or changed transforms. Bind `address()` to the acceleration structure SRV after recording the update.
5. Wait for the submission fence before reusing its staging buffer. Drain before releasing the hierarchy or its geometry.

## Optional reconstruction

[engine::upscale](upscale/README.md) is a separate Windows integration for DLSS Super Resolution or Ray Reconstruction. A custom host supplies HDR, depth, motion and the required guides and chooses a fallback. The stock Device and Pipeline present their own output. Enabling `ENGINE_ENABLE_STREAMLINE` builds the adapter and leaves host integration explicit. See the [input contract](upscale/README.md#input-contract) and [standalone hardware proof](upscale/README.md#verify-from-a-copy-of-the-engine) before enabling it.

## Device bends

Create [`BendPass`](bend.hpp) once with the packed immutable source vertices and the largest output range in vertices. Stage `bend.dxil` with `engine_stage_bend`. Creation uploads and waits once. For each changed range use `render::BendProfile::pose(current, prior, count, reset)` with vertex offsets in the profile and a byte offset into the final buffer. Keep counts at most 65,535 groups of 128 and all buffers alive through the submission fence.

Encode on the direct list before shadow passes and ray refits. Keep the final destination in copy-destination state or eligible for implicit promotion from common. Pass `reuseScratch = false` for the first dispatch of a submission and `true` for subsequent dispatches. Each pass orders UAV writes before copying its range. Transition the destination to all required vertex and shader read states after the last copy, then refit affected geometry. Rebind the next pipeline before issuing draws. Leave unchanged ranges resident only when the consumer ignores stale previous positions.
