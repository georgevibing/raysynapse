# Stream live meshes

**Mesh streaming needs your content.** A missing resident version can leave a hole during a swap. No `raster.hpp` tier, Quality or Effects field or extra shader starts the stream. In your scene code use `engine::render::MeshStream stream(scene, {.capacity = 8, .triangles = 12});` for the small example below, then `stream.flush(budget)` before drawing. Use the same calls in a custom loop. Keep the old mesh until the replacement is ready.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Use [`render::MeshStream`](../engine/render/stream.hpp) when new triangles arrive during play. A handle can start as a box and become a custom indexed mesh in the same scene. If you already know the geometry for every actor, a [gameplay pool](gameplay.md) shares vertex data across placements more cheaply.

Watch [Tidal Relay](../examples/orbit/README.md#stream-the-reef) change live meshes and textures, then run its [streaming soak](../examples/orbit/README.md#run-the-streaming-soak) on either player.

## Replace a mesh over several frames

Link `engine::render` and compile as C++23. This example needs only GLM and the headers. Each call to `frame` represents one rendered frame. The first mesh is published immediately. The next three frames keep the box visible, then the fourth shows the plane.

```cpp
#include <engine/render/primitives.hpp>
#include <engine/render/stream.hpp>
#include <iostream>

int main() {
    namespace r = engine::render;
    r::Scene scene;
    r::MeshStream stream(scene, {.capacity = 8, .triangles = 12});
    r::Renderer<> renderer(scene);
    r::ViewInput view{{{0, 0, 4}, {0, 0, -1}, 1, 1, .1f, 20}, 640, 640};
    const auto frame = [&](std::size_t budget) {
        const auto update = stream.flush(budget);
        const auto& packet = renderer.prepare(view, {}, stream.policy());
        std::cout << update.bytes << " bytes, " << update.published
                  << " published, " << packet.opaque.size() << " visible\n";
    };

    auto id = stream.add(r::box(), {.name = "Clay", .base = {.9f, .4f, .1f, 1}});
    frame(4096);
    stream.replace(id, r::plane(2, 2));
    stream.material(id, {.name = "Enamel", .base = {.1f, .5f, .9f, 1}, .roughness = .3f});
    for (int i = 0; i < 4; ++i)
        frame(576);
    stream.remove(id);
    frame(0);
}
```

With a device, create it **after** reserving the stream. Call `device.render(packet)` after `prepare`, or let `pipeline.draw(view, light, effects, stream.policy())` prepare its own packet. Flush once on the render thread before the first view and submit before the next flush. Keep the scene alive at the same address. Never change stream state between recording and submitting a frame.

## Animate vertices while pages change

For a fixed mesh that bends, keep the index buffer and upload one contiguous pose. A second part of the same scene can keep replacing whole meshes and textures. [Tidal Relay](../examples/orbit/README.md#bend-the-wings) does this for the moving wings and the reef. Use the same path for a flag above a changing street, for example.

1. Build static geometry first. Put the animated vertices and their draws last. Static draws must use only static vertices. Multiple animated draws can share vertices.
2. Set each animated draw's local bounds to enclose **all poses** before creating the stream. Keep those bounds and indices fixed. Save the absolute draw and vertex offsets where the animated part begins.
3. Give both offsets to the stream. It appends its own mesh pages. Keep the stream as the only writer of the deformation range for the life of the scene.

```cpp
using engine::render::MeshStream;
MeshStream stream(scene, {.capacity = 12, .triangles = 144},
                  MeshStream::Prefix{firstAnimatedDraw, firstAnimatedVertex});
// Build the world and device here. Each time the pose changes, pass the
// complete animated span in the original order, without any stream pages.
stream.publishVertices(pose);
stream.flush(64 * 1024);
```

Publish before updating the world and drawing. The vertices are copied. The source span can go out of scope. Use ordinary vertex colours in [0, 1], unit normals, orthogonal unit tangents and handedness ±1. The stream checks that each position fits the intersection of its draws' boxes. A rejected pose leaves the previous pose and revision intact. Correct the input or rebuild the scene with wider bounds. Do not mix in a separate animation writer, packed previous positions, compute skinning or GPU bending on the same range.

The example's 64 KiB budget applies to pages. Count the pose separately at 64 bytes per vertex per publication. There is also a CPU bounds cache of two three-component vectors per animated vertex. The device may copy the whole dynamic range if the recorded history cannot describe all pending edits. Skip unchanged poses. For rigid objects use node transforms. Omit the prefix entirely for a page-only stream.

## Schedule changes

- Finish all fixed-topology content first. The stream owns the dynamic range, including the optional animated vertices and one hidden spare page. Every page has one root node, one draw and one fixed material slot. Keep these out of other pools and writers. Choose capacity before constructing a [World](gameplay.md), renderer or device.
- `add(mesh, material, world)` returns a stable `MeshStream::Handle`. A new handle counts toward `live()` immediately and stays hidden until its first publication. `ready(id)` means some version is drawable. `draw(id)` returns its **current** physical draw ID, which can change on replacement.
- `replace`, `material` and `maps` coalesce by handle. A partial replacement writes into a hidden page. The old version stays visible until the last triangle and its material and maps can all publish together. A newer mesh restarts that upload. `move(id, matrix)` moves the old and pending versions together. `remove` hides the mesh immediately, cancels pending work and invalidates the handle. Call `flush` even after the last removal to retire old map bindings.
- For [background loads](loading.md), issue `auto ticket = stream.request(id)` before starting a decode. Deliver the geometry on the render thread with `stream.complete(ticket, mesh)`. It returns false for a stale, duplicate or superseded completion. A failed decode can leave the prior mesh visible. The host chooses what to load or evict, and owns file I/O and worker lifetimes.
- Compose with `stream.policy(world.policy(mask))` to preserve layer filtering and per-view motion resets. Streamed draws use the world's scene layers. For picking, call `world.update()`, `world.touch()` after stream changes and `picker.refit()` before querying. This also covers a texture-only publication that releases a waiting page without another vertex write.

Use finite, invertible, positive-determinant transforms and [validated vertices](meshes.md). The stream accepts indexed triangles or consecutive triples. Keep names within 255 bytes. Set `Limits::doubleSided` at construction and match it on every material. Use filled faces and leave the material's three texture indices at −1. Invalid input throws `std::invalid_argument`. Exhausted slots or map storage throw `std::length_error`. Reduce the request or evict an object.

With [temporal reconstruction](lighting-motion.md), keep using `stream.policy()` for every view. A newly published page drops the old image even when it occupies the same depth. Other draws retain their motion. The optional prefix uses ordinary vertex colour and carries no previous positions. For a changing prefix, supply a new history stamp through the base policy for each edited draw or set `ViewInput::cut` on a discontinuity. See [the page replacement test](../examples/kit-check/README.md#reproject-the-previous-pose).

## Change texture data

Reserve `textureBytes` in the limits. Enable [material replacement](../engine/device/README.md#replace-material-textures-between-frames) with `ENGINE_MATERIAL_MAPS=ON` and use either a photometric Pipeline with `Quality::materialMaps` or a forward Device with `Config::materialMaps`. Pipeline targets require fixed maps. Use direct `Pipeline::draw` when streaming textures. Give the stream sole control of that device's map overrides. It submits the complete active set whenever an image or mapped page changes.

```cpp
r::Texture ink{"Ink", 1, 1, 1, r::Format::srgb8, {35, 101, 218, 255}};
stream.maps(id, {.albedo = ink});
auto changes = stream.flush(64 * 1024, pipeline);
pipeline.draw(view, light, effects, stream.policy());
```

Use tightly packed mip chains, sRGB albedo and linear normals and ORM. Omitted channels return to white or flat. The alpha of the ORM map scales emission, so write 255 there for an even glow. `stream.maps(id, {})` clears all three. The stream copies the pixels. It reserves a flat normal binding at construction and applies normal scale only when that channel is populated.

Set `Limits::maxTextureDimension2D` to fit the created device (default 8192, maximum 16384). Use `Limits::bc7 = true` only with BC compression enabled on that device. On WebGPU check the device's texture limit and `texture-compression-bc` feature when choosing these options.

### Recover from a refused map

- **At `maps`** · Invalid input or an unsupported dimension or format throws `std::invalid_argument`. Exceeding either the raw budget or the padded allocation limit throws `std::length_error`. The previous request is unchanged. Reduce or drop maps before resubmitting. Flush pending clears to release their resident allowance.
- **At `flush`** · A synchronous rejection leaves the old pages and queued updates intact. If a device throws `std::length_error` because older frames still hold resources, render the previous state, allow submissions to retire and retry. A device `std::invalid_argument` requires changing the request. Repeating the same batch can stall every update behind it. Replace the unsupported map on its handle or call `stream.clearMaps(pipeline)` between frames to drop **all** queued and resident overrides. This resets normal strength, keeps pending mesh and material edits and lets the next flush proceed with flat bindings. A failed reset leaves the stream unchanged.
- **After device loss** · Recreate the renderer and device. Call `stream.rebind()` and flush with enough room for all resident maps. If the replacement device has lower limits, use `stream.clearMaps(newDevice)` and queue portable replacements.

## Choose a budget

- Each page uses `triangles × 3` expanded vertices and immutable sequential indices. Unused triangles collapse to a vertex inside the new bounds. With 64-byte vertices and 4-byte indices, scene geometry occupies `(capacity + 1) × triangles × 204` bytes before device copies. CPU staging grows to at most one more vertex page per handle. A visible small mesh still incurs the page's full index count. Split larger areas at authoring time.
- `flush` visits up to eight edits and copies in 192-byte triangle increments. `Stats::bytes` charges changed vertex payloads and **all** packed map bytes submitted that frame. It accounts for the device's whole-tail copy at 75% coverage. `published` counts newly committed slots. `pending` counts queued slots and any pending map restore. On a blocked flush `required` reports the next minimum payload. Supply enough for the entire map set on one frame. [D3D12 staging](skin-ranges.md#fallback-limits) grows with changed ranges. A device that skips submissions can catch up with a larger copy.
- `textureBytes` caps the sum of the larger of each slot's resident and queued payloads. Both copies may coexist. The stream and device share [one admission check](../engine/render/map-charges.hpp) for a 96 MiB map set. It pads rows to 256 bytes, starts mips at 512-byte offsets and rounds each image up to 64 KiB. Even 1×1 maps consume one 64 KiB unit each, so at most 1,536 distinct tiny images fit. The stream reserves the larger resident or queued charge per slot independently of the raw limit. The device also tracks a 512 MiB outstanding allowance. Padded rows, descriptors, instance data, initial uploads, driver storage and resource creation time are outside the stream's payload budget. Track elapsed time separately.
- Use raster drawing with regular vertex colours. GPU skinning, packed motion and bends require different ownership of this suffix. The forward GPU culler conservatively retains dynamic draws. Map edits reset Pipeline history. The [CPU tests](../engine/render/stream-tests.cpp) exercise pressure, delayed completion, failed admission, visibility and 108,000 simulated ticks. Real-time pacing and adapter memory require a separate hardware run.

## Why pages stay allocated

[Three.js update ranges](https://threejs.org/docs/pages/BufferAttribute.html#updateRanges) and [Godot vertex regions](https://docs.godotengine.org/en/stable/classes/class_arraymesh.html#class-arraymesh-method-surface-update-vertex-region) illustrate partial buffer updates. RaySynapse records each range in the [scene revision history](../engine/render/scene.hpp). Each device reads its own [pending ranges](../engine/device/transport.cpp). The spare page protects the visible mesh during a multi-frame upload. It does not replace GPU synchronization.

Native [frame slots](../engine/device/d3d12/slot.hpp) wait on [D3D12 fences](https://learn.microsoft.com/en-us/windows/win32/direct3d12/fence-based-resource-management) before staging memory is reused. [Map resources](../engine/device/map-budget.hpp) remain held through the last referencing submission. [WebGPU writes](https://www.w3.org/TR/webgpu/#dom-gpuqueue-writebuffer) copy the source bytes and run in queue order. Its [map registry](../engine/device/webgpu/map-scene.hpp) waits for submitted GPU work before releasing the reservation. Return to the browser event loop between frames.

## Cost

Budget resident pages, pending uploads and retired buffers together.

## Limits

Keep a usable lower level of detail until the replacement is ready.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md)
