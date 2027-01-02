# Stream live meshes

Replace meshes, materials and textures while the game runs, spread over several frames. A handle can start as a box and become a custom mesh in the same scene. The old version stays on screen until the new one can appear whole.

## Use it

**Mesh streaming needs your content.** A missing resident version can leave a hole during a swap. No `raster.hpp` tier, Quality or Effects field or extra shader starts the stream. In your scene code use `raysynapse::render::MeshStream stream(scene, {.capacity = 8, .triangles = 12});` for the small example below, then `stream.flush(budget)` before drawing. Use the same calls in a custom loop. Keep the old mesh until the replacement is ready.

Use [`render::MeshStream`](../raysynapse/render/stream.hpp) when new triangles arrive during play. If you already know the geometry for every actor, a [gameplay pool](gameplay.md) shares vertex data across placements more cheaply. Watch [Tidal Relay](../examples/orbit/README.md#stream-the-reef) change live meshes and textures, then run its [streaming soak](../examples/orbit/README.md#run-the-streaming-soak) on either player.

### Replace a mesh over several frames

Link `RaySynapse::render` and compile as C++23. This example needs only GLM and the headers. Each call to `frame` is one rendered frame. The first mesh is published at once. The next three frames keep the box visible, then the fourth shows the plane.

```cpp
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/stream.hpp>
#include <iostream>

int main() {
    namespace r = raysynapse::render;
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

With a device, create it **after** reserving the stream. Call `device.render(packet)` after `prepare`, or let `pipeline.draw(view, light, effects, stream.policy())` prepare its own packet. Flush once on the render thread before the first view and submit before the next flush. Keep the scene alive at the same address. Never change stream state between recording and submitting a frame. In the browser, return to the event loop between frames.

| `MeshStream::Limits` | Meaning | Default |
|---|---|---|
| `capacity` | Live and pending handles together | required |
| `triangles` | Most triangles in one mesh | required |
| `textureBytes` | Packed mip payload across all active maps | 0 |
| `doubleSided` | Sidedness of every page, fixed at construction. Match it on every material | false |
| `maxTextureDimension2D` | Largest map side. Up to 16384, for a device with larger textures | 8192 |
| `bc7` | Accept BC7 maps. The created device needs BC compression | false |

### Schedule changes

- **Build fixed content first.** The stream owns the dynamic range: the optional animated vertices, its pages and one hidden spare page. Each page has one root node, one draw and one fixed material slot. Keep them out of other pools and writers. Choose capacity before constructing a [World](gameplay.md), renderer or device.
- **Handles are stable.** `add(mesh, material, world)` returns a `MeshStream::Handle`, which counts toward `live()` at once and stays hidden until first published. `ready(id)` means some version is drawable. `draw(id)` returns its **current** draw ID, which can change on replacement.
- **Edits publish whole.** `replace`, `material` and `maps` coalesce by handle. The old version stays visible until the new mesh, material and maps can all publish together. A newer mesh restarts the upload. `move(id, matrix)` moves both versions. `remove` hides the mesh at once and invalidates the handle. Call `flush` even after the last removal to retire old map bindings.
- **Background loads.** For [background loads](loading.md), call `auto ticket = stream.request(id)` before a decode, then `stream.complete(ticket, mesh)` on the render thread. The host chooses what to load or evict, and owns file I/O and workers.
- **Layers, picking and motion.** Compose with `stream.policy(world.policy(mask))` to keep layer filtering and per-view motion resets. Use `stream.policy()` for every view under [temporal reconstruction](lighting-motion.md). For picking, call `world.update()`, `world.touch()` after stream changes and `picker.refit()` before querying.

Use finite, invertible, positive-determinant transforms and [validated vertices](meshes.md), as indexed triangles or consecutive triples. Keep names within 255 bytes. Use filled faces and leave the material's three texture indices at −1.

### Animate vertices while pages change

For a fixed mesh that bends, keep the index buffer and upload one contiguous pose while the rest of the stream keeps replacing meshes, as [Tidal Relay](../examples/orbit/README.md#bend-the-wings) does for its wings.

1. Build static geometry first, then the animated vertices and their draws. Static draws use only static vertices.
2. Set each animated draw's local bounds to enclose **all poses**. Keep bounds and indices fixed. Save the absolute draw and vertex offsets where the animated part begins.
3. Give both offsets to the stream. Keep it the only writer of that range for the life of the scene.

```cpp
using raysynapse::render::MeshStream;
MeshStream stream(scene, {.capacity = 12, .triangles = 144},
                  MeshStream::Prefix{firstAnimatedDraw, firstAnimatedVertex});
// Build the world and device here. Each time the pose changes, pass the
// complete animated span in the original order, without any stream pages.
stream.publishVertices(pose);
stream.flush(64 * 1024);
```

Publish before updating the world and drawing. The vertices are copied. Use vertex colours in [0, 1], unit normals, orthogonal unit tangents and handedness ±1, with each position inside its draws' boxes. Skip unchanged poses, and use node transforms for rigid objects. For a changing prefix under temporal reconstruction, give each edited draw a new history stamp through the base policy, or set `ViewInput::cut` on a discontinuity.

### Change texture data

Reserve `textureBytes`. Enable [material replacement](../raysynapse/device/README.md#replace-material-textures-between-frames) with `RAYSYNAPSE_MATERIAL_MAPS=ON` and use a photometric Pipeline with `Quality::materialMaps` or a forward Device with `Config::materialMaps`. Draw with direct `Pipeline::draw` and give the stream sole control of the device's map overrides.

```cpp
r::Texture ink{"Ink", 1, 1, 1, r::Format::srgb8, {35, 101, 218, 255}};
stream.maps(id, {.albedo = ink});
auto changes = stream.flush(64 * 1024, pipeline);
pipeline.draw(view, light, effects, stream.policy());
```

Use tightly packed mip chains, sRGB albedo and linear normals and ORM. Omitted channels return to white or flat. ORM alpha scales emission, so write 255 for an even glow. `stream.maps(id, {})` clears all three. On WebGPU check the device's texture limit and `texture-compression-bc` before choosing `maxTextureDimension2D` and `bc7`.

## Cost

- **Geometry.** Scene geometry takes `(capacity + 1) × triangles × 204` bytes before device copies: each page holds `triangles × 3` vertices of 64 bytes and fixed 4-byte indices. A small mesh still costs a full page. CPU staging holds only pending mesh vertices and keeps at most eight reusable buffers once published or removed.
- **Each flush.** `flush` visits up to eight edits and copies in 192-byte triangle steps. `Stats::bytes` charges changed vertices and **all** map bytes submitted that frame, so give one frame enough for a whole map set. After a blocked flush, `required` is the least budget that makes progress.
- **Animated vertices.** 64 bytes per vertex per publication, outside the page budget, plus a CPU bounds cache of two three-component vectors per vertex.
- **Maps.** `textureBytes` caps the larger of each slot's resident and queued payload. The maps also need free [GPU memory](memory.md#keep-memory-for-your-own-work), and each image rounds up to 64 KiB there. Map edits reset Pipeline history.
- **Not counted.** Padded rows, descriptors, instance data, initial uploads, driver storage and creation time. Budget resident pages, pending uploads and retired buffers together.

## Limits

For direct scene edits, overlapping vertex or index ranges are uploaded once. List every changed texture exactly once, including appended textures. A mip-only change must leave geometry and draw counts alone. On WebGPU, a late queue rejection can surface on a later frame. Stop drawing and recreate the pipeline from your complete resident scene if the diagnostic calls for recreation.

- **No setting turns it on.** Your scene code drives the stream.
- **Raster drawing with regular vertex colours.** GPU skinning, packed motion, compute skinning and GPU bending cannot share the stream's range.
- **The forward GPU culler** keeps streamed draws conservatively.
- **Pipeline render targets need fixed maps.**
- **The spare page protects the visible mesh**, not the GPU. Keep a usable lower level of detail until the replacement is ready.

## When it fails

- **`std::invalid_argument`.** The input breaks a rule above. Correct it.
- **`std::length_error`.** Slots or map storage are exhausted. Reduce the request or evict an object.
- **A pose is rejected.** The previous pose stays. Correct the input or rebuild with wider bounds.
- **`complete` returns false.** The completion was stale, duplicate or superseded. A failed decode can leave the prior mesh visible.
- **`maps` throws.** The previous request is unchanged. `std::invalid_argument` means an unsupported dimension or format, `std::length_error` an exceeded budget. Reduce or drop maps, and flush pending clears to free their allowance.
- **`flush` throws.** Old pages and queued updates stay. For a device `std::length_error`, render the previous state, let submissions retire and retry. A device `std::invalid_argument` stalls every later update until you replace the map on its handle, or call `stream.clearMaps(pipeline)` between frames. That drops **all** map overrides and resets normal strength but keeps pending mesh and material edits.
- **The device is lost.** Recreate the renderer and device, call `stream.rebind()` and flush with room for all resident maps. If the new device has lower limits, call `stream.clearMaps(newDevice)` and queue portable replacements.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#streaming)
