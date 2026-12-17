# World coordinates, streaming and editing

These opt-in C++23 building blocks work with a host's own asset format, memory budgets and camera. Link `engine::render` for [coordinates](coordinates.hpp) and [residency](residency.hpp). Enable `ENGINE_BUILD_EDITOR` and link `engine::editor` for [world edits](../editor/world.hpp). Only the editor needs JSON. All examples use metres.

## Keep small motions when far from the origin

```cpp
#include <engine/world/coordinates.hpp>

void flight() {
    using namespace engine::world;
    Grid grid{64.};
    Position eye{{1LL << 56, 0, -2}, {63.999, 1.65, 12.}};
    const auto marker = grid.translate(eye, {.125, 0., -3.});
    const auto previous = eye;
    eye = grid.translate(eye, {.002, 0., 0.});
    [[maybe_unused]] const glm::vec3 now = grid.relative(marker, eye);
    [[maybe_unused]] const glm::vec3 then = grid.relative(marker, previous);
    // Feed now and then to their corresponding zero-eye view matrices.
}
```

- A `Position` contains signed 64-bit cells and three double offsets in the half-open interval from zero to the cell width. Cell -1 ends just before zero. Use `normalize` for unnormalized input and `split` for an existing absolute double. A split cannot recover detail the source already lost.
- Use `translate` to move, `delta` for a double separation and `relative` for a single cast after subtraction. Keep the same grid per coordinate space. Prefer power-of-two widths for exact cell arithmetic. One step must fit a signed 64-bit cell shift. For other widths, keep each displacement below 2^50 cells. Invalid widths, coordinates and overflow throw.
- Choose one origin per view. Rebase geometry, lights, shadow transforms and culling bounds into that frame. Keep the prior origin and prior transforms for reprojection. Invalidate history on discontinuous cuts. An origin crossing during continuous travel needs no cut. Preserve stable local or split coordinates for world-anchored effects.
- For many objects per cluster, convert its anchor once and keep vertex data local. The float error still grows with the distance to the chosen origin. The grid provides translation precision. Projection depth, rotations, mesh precision and visibility need their own error budgets.

### Reuse local buffers across moving views

For a bounded asset far from the origin, `LocalFrame` provides two camera vectors. `high()` is the render origin in asset space and `low()` is the eye offset from it. Both stay independent of the site's absolute cell index. Copy the frame to preserve its previous values for motion.

```cpp
#include <engine/world/coordinates.hpp>

glm::vec3 projectLocalPoint(glm::vec3 root, glm::vec3 meshOffset) {
    using namespace engine::world;
    LocalFrame frame(Grid{8.}, {9007199254740993LL, 0, -9007199254740993LL});
    frame.recenter(frame.world({2028.03125, 1.65, -12.}));
    return ((root - frame.high()) - frame.low()) + meshOffset;
}
```

Upload the two vectors once per view. In a shader, preserve subtraction order and add fine geometry last. Use the original local root for stable procedural noise. Pick a power-of-two width and partition large assets into manageable local regions. This path preserves the precision of the original root and avoids adding fine offsets at its larger magnitude. It cannot restore information already discarded by a source file.

## Stream immutable pages

`Residency(capacity, maxPending, byteLimit)` runs on one owner thread. IDs are nonzero and identify immutable contents and byte counts. The host chooses how pages relate to cells. A page may cover multiple cells or just one layer.

1. Supply a complete set of `Demand{id, bytes, priority}` entries to `select`. Lower finite priorities win, with ID as the tie-break. Repeated IDs agree on size. Pages that exceed the remaining budget are skipped. Keep an independent fallback for missing detail.
2. Pull `issue()` until empty. Each ticket contains the page ID, request serial and slot. Let workers read and check payloads. Queue results back to the owner.
3. Before writing any slot, require `current(ticket)`. Retire every issued read exactly once via `complete(ticket)` or `fail(ticket)`, including stale and cancelled reads. A stale completion releases its IO permit without publishing. Use `retry()` to requeue failed pages.
4. Use `resident(id)` for the slot of a ready page. A changed selection may reuse a slot immediately. Order GPU copies against all prior readers or use per-frame copies. The scheduler accounts for selected bytes. Budget staging, fallbacks and retired resources separately.

### Replay geometry and texture streaming independently

The [residency test](residency-tests.cpp) builds an instrument archive in a temporary directory, streams it and removes it. Reproduce the CPU comparison from the repository root in a C++23 developer shell. Use a fresh output filename for each export.

```sh
cmake -S engine -B out/residency-control/native -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build out/residency-control/native --target engine-residency-tests
ctest --test-dir out/residency-control/native -V -R "^engine-residency-tests$" --no-tests=error
out/residency-control/native/engine-residency-tests --packet out/residency-control/paired.bin
```

On Windows use the `.exe` suffix. For a Node repeat, configure with `emcmake cmake` under `out/residency-control/web`, then build and test in that directory. Export packets from native builds. A checksum failure means the publication order or data changed. Inspect the first divergent tick before changing the recorded checksum.

The 328 ticks cover 177 synthetic instruments in two sparse rows of 32 m cells, including negative coordinates. Each object has independent triangle and RGBA8 pages. The loader keeps a two-triangle profile and a single texel per object available until **both** pages arrive. Native reads run on workers. Node uses the Wasm virtual filesystem on one thread. The test delivers results after two to five fixed ticks by page ID, waiting at that boundary if needed. These are deterministic traffic counts. They cannot establish disk latency or frame pacing.

On 16 December 2026 the native MSVC Release, AddressSanitizer and Emscripten/Node runs agreed on all 673 visible object samples. The streaming cases allowed 18 slots, 32 KiB of selected payload and six pending reads. The permanent fallback adds 13,452 bytes. Counts exclude container overhead, the independent reference, the archive and replay recording.

| Selection | Reads | Bytes read | Peak selected bytes | Peak staging bytes | Fallback samples | Stale reads rejected |
|---|---:|---:|---:|---:|---:|---:|
| Load everything up front | 354 | 552,992 | 552,992 | 0 | 0 | 0 |
| Read every visible pair synchronously each tick | 1,346 | 2,042,056 | 0 | 12,824 | 0 | 0 |
| Request only visible pages | 213 | 334,296 | 12,824 | 11,584 | 475 | 8 |
| Eight-cell ring | 242 | 378,448 | 32,680 | 13,448 | 34 | 8 |
| Shift that ring by six ticks of velocity | 260 | 409,656 | 32,680 | 12,608 | 35 | 10 |

Both prefetch policies protect the visible cells first. Neither needed a fallback in the first 12 ticks of reversal or at the landing announced by a second source 16 ticks ahead. At tick 296 an unannounced cut also corrupts the central instrument's first texture read. All three streaming cases rejected it, retried and delivered full visible detail by tick 305. The ring used 31,208 fewer bytes than the velocity lead for one fewer fallback on this trace. Test other travel speeds and IO distributions before adopting a predictor. The test rejects omitted and duplicate submissions, stale textures and mixed detail. It checks every published page byte against the reference.

#### RMS1 replay packet

Version 2 of the ring trace is 963,892 bytes, SHA-256 `170ff6f8cd4db0012032779e1aad4cf8191325e490da77c89dd0491498aff371`. All fields are little-endian 32-bit words. Only cell indices are signed. Each CRC is IEEE CRC-32 of the payload bytes alone.

1. Header `[0x31534D52, 2, 328 ticks, 18 dynamic slots, 177 objects, 6 upload limit]`.
2. Permanent pairs in object order. Each record contains `[slot, object, meshWords, mapSide, meshCRC, mapCRC]`, then the mesh and `mapSide²` RGBA8 texels. Slots start at 18. Meshes contain unindexed XYZ triangles in millimetres. Each coarse mesh has 18 words and one texel.
3. For each tick read `[tick, uploadCount, drawCount]`. Apply every `[slot, object, kind, words, CRC]` upload followed by its payload. Kind 0 is a mesh of up to 468 words. Kind 1 is a square texture with side 8, 16, 24 or 32. Each draw is `[object, meshSlot, mapSlot, cellX, cellZ]`. Object IDs start at zero. Expect 233 committed uploads, 639 fine draws and 34 fallback draws. Failed and stale requests never publish.
4. Full detail pairs in the same format as the permanent records start at slot 195. For an exact device control, render from these immutable pairs for the fine draws and from the permanent pairs for the fallback draws. A separate all-fine comparison measures the cost in detail during loading.

## Edit independently of residency

```cpp
#include <engine/editor/world.hpp>

void edit() {
    using namespace engine::editor;
    WorldDocument doc("museum", "rooms.v3");
    WorldObject item;
    item.id = 42;
    item.prototype = 7;
    item.position = doc.grid().split({1., 0., -2.});
    item.properties["roughness"] = .4;
    doc.add(item);
    item.position = doc.grid().translate(item.position, {65., 0., 0.});
    doc.replace(item);
    const auto text = doc.serialize();
    doc.undo();
    doc.redo();

    WorldDocument reopened("museum", "rooms.v3");
    reopened.load(text);
    [[maybe_unused]] const auto occupants = reopened.cell(item.position.cell);
}
```

The document is a sparse overlay on a host-owned source. Assign stable nonzero 64-bit IDs, reserve a separate range for authored additions and include source revision in the scene key. At each load, skip generated IDs for which `modified(id)` is true. Append `cell(key)` for that destination, in ID order. A moved object then appears once, including when its old page is absent. Removing a generated object leaves a tombstone. Removing an addition cancels it. `restore(id)` discards the override.

Use `apply` for an atomic group of distinct IDs. Undo and redo retain up to 64 transactions and 32,768 object changes. Edits after undo discard the divergent redo branch. No-op edits preserve it. Check `revision()` for a change, then read `changedIds()` and invalidate both source and destination pages. Copy data needed by workers before the next mutation. A successful load replaces the complete overlay, clears history and requires a full refresh. Import into a temporary document first if the host must validate its own ID ranges, capacity, prototypes or properties.

Version 1 JSON stores cell coordinates and IDs as decimal strings and rotations in w, x, y, z order. Keep the project, scene and grid identical when reopening. Each object supports a unit quaternion, a nonzero scale per axis and up to 16 numeric properties. Scope names use 1–128 printable ASCII characters and property names 1–32, excluding whitespace, quotes and backslashes. Documents allow up to 32,768 overrides including tombstones and 64 MiB of JSON. Read bounded input. Malformed imports throw without changing the existing document.

The host owns storage. Keep serialization and import outside the frame loop. For files, write to a new sibling, verify a successful close, then atomically replace the destination where the filesystem supports it. A rename alone gives no power-loss durability guarantee. The document stores current edits only. Collaborative merges, schema migrations and saved undo history are outside this API.

## Verify

Configure the engine with `BUILD_TESTING=ON` and `ENGINE_BUILD_EDITOR=ON`, then build and run CTest. The [coordinate tests](coordinates-tests.cpp) and [document tests](../editor/world-tests.cpp) accept `--benchmark` for warmed CPU measurements. [Residency tests](residency-tests.cpp) exercise request retirement and capacity. These tests run without a graphics device. Check each integration separately with stationary and moving views, boundaries in both directions, a teleport, pending reads, unload, redo, restart and malformed saves.

Save and import remain explicit operations. The writer emits the ordered version 1 records into a single output stream. The reader constructs an isolated candidate before publishing edits. Preserve the previous file until a complete temporary write and replacement succeed. Large files can exceed an interactive frame. Keep disk operations off frame-critical work, and do not read and mutate a live document concurrently. The large-document replay covers native and Wasm controls.
