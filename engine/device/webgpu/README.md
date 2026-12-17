# WebGPU device

Use [engine::gpu::Device](../device.hpp) for a forward scene. With the Emscripten toolchain, enable `ENGINE_BUILD_DEVICE` and link `engine::device`. The library propagates the Emdawnwebgpu port. Set `CXX_SCAN_FOR_MODULES` to `OFF` for a host that includes the native port headers. Package the `engine-forward-shaders` outputs as virtual filesystem files named `forward-vs.wgsl` and `forward-ps.wgsl` under `Config::shaderDirectory`.

## Browser startup and lifetime

- Create the canvas, request a hardware adapter and install the resulting device on `Module.preinitializedWebGPUDevice` before starting Wasm. Pass the canvas CSS selector in `Config::canvas`. Include the `texture-compression-bc` feature when the scene contains BC7 textures. Ordinary RGBA textures work without it.
- React to device loss and uncaptured validation errors in the browser host. Stop issuing frames on failure. Recreate the Wasm module and its resources with a fresh device after loss. `adapter()` reports the browser-provided vendor and architecture when available. Check `isFallbackAdapter` in the host when validating hardware.
- Keep scene topology alive through device destruction. The device uploads vertices, indices and textures once. It borrows draw ranges and index storage. Finish constructing any other devices before releasing the CPU texture bytes.
- Call `resize(width, height)` when the canvas drawing buffer size changes. Use positive pixel dimensions within the device's texture limits. Prepare the next frame at the matching resolution. Submit once per animation frame. A surface timeout skips that frame. The browser presents the canvas when the callback completes.

## Custom passes

The stock renderer and custom hosts can share [ScenePass](scene-pass.hpp). Derive a WebGPU implementation from it for custom attachments and shader bindings. Supply uniform byte size and any extra instance slots at construction. `uploadScene` consumes the resolved [material maps](../../render/bindings.hpp). Optional array groups list compatible texture IDs in layer order. The first ID addresses the array view, and each ID can appear only once. Material maps must be standalone 2D textures.

A [Program](scene-pass.hpp) borrows its shader modules, pipeline layout, entry point names and target formats during pipeline creation. Configure color formats, depth bias and full-screen behavior per pass. The mesh pipeline consumes [Vertex](../../render/scene.hpp) locations 0–4 and [Instance](../../render/frame.hpp) storage indexed by the original draw ID. Group 1 supplies base color, normal and ORM maps in that order. Hosts bind group 0 before calling `draw`. Opaque and blended lists use separate pipelines with variants for one- and two-sided materials. Blending preserves the secondary color targets and disables depth writes.

On resize, call `configure` and recreate custom attachments when it returns true. For each frame, acquire the canvas texture, write the frame and instance data, encode passes and call `submit`. Keep GPU writes and submissions ordered on the same queue. Never retain borrowed frame packets for later browser callbacks.

## Device bends

Stage `bend.wgsl` with `engine_stage_bend`. Create [`BendPass`](bend.hpp) once with the immutable source vertices, maximum output length in vertices and one field slot per range. Both storage buffers must fit the device limits. Pass `render::BendProfile::pose(current, prior, count, reset)` with vertex offsets in the profile. Give `encode` a destination vertex buffer with `CopyDst` usage and a vertex-aligned byte offset. Use each field slot at most once per submission. Queue writes populate distinct uniform buffers before the dispatches. The encoder ends each compute pass and copies its result before reusing storage. Record shadow and scene passes after these copies. Idle ranges can keep their previous results when the consuming shader ignores stale motion.
