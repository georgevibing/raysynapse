# World coordinates, streaming and editing

Keep small motions exact when the camera is far from the origin, load immutable pages of a world as the player travels, and edit a world as an overlay on its source. Each block works with your own asset format, memory budgets and camera. All examples use metres.

## Use it

These are opt-in C++23 building blocks. Link `RaySynapse::render` for [coordinates](coordinates.hpp) and [residency](residency.hpp). Enable `RAYSYNAPSE_BUILD_EDITOR` and link `RaySynapse::editor` for [world edits](../editor/world.hpp). Only the editor needs JSON.

### Keep small motions when far from the origin

```cpp
#include <raysynapse/world/coordinates.hpp>

void flight() {
    using namespace raysynapse::world;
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

- **A `Position`** holds signed 64-bit cells and three double offsets from zero up to, not including, the cell width. Cell -1 ends immediately before zero. Use `normalize` for unnormalized input and `split` for an existing absolute double.
- **Move and measure.** Use `translate` to move, `delta` for a double separation and `relative` for a single cast after subtraction. Keep the same grid per coordinate space. Prefer power-of-two widths for exact cell arithmetic.
- **One origin per view.** Rebase geometry, lights, shadow transforms and culling bounds into that frame. Keep the prior origin and prior transforms for reprojection. Invalidate history on discontinuous cuts. An origin crossing during continuous travel needs no cut. Keep stable local or split coordinates for world-anchored effects.
- **Many objects in a cluster.** Convert its anchor once and keep vertex data local.

### Reuse local buffers across moving views

For a bounded asset far from the origin, `LocalFrame` gives two camera vectors. `high()` is the render origin in asset space and `low()` is the eye offset from it. Neither depends on the site's absolute cell index. Copy the frame to keep its previous values for motion.

```cpp
#include <raysynapse/world/coordinates.hpp>

glm::vec3 projectLocalPoint(glm::vec3 root, glm::vec3 meshOffset) {
    using namespace raysynapse::world;
    LocalFrame frame(Grid{8.}, {9007199254740993LL, 0, -9007199254740993LL});
    frame.recenter(frame.world({2028.03125, 1.65, -12.}));
    return ((root - frame.high()) - frame.low()) + meshOffset;
}
```

Upload the two vectors once per view. In a shader, keep the subtraction order and add fine geometry last. Use the original local root for stable procedural noise. Pick a power-of-two width and split large assets into manageable local regions.

### Stream immutable pages

`Residency(capacity, maxPending, byteLimit)` runs on one owner thread. IDs are nonzero and identify immutable contents and byte counts. You choose how pages relate to cells. A page may cover several cells or one layer.

1. Pass a complete set of `Demand{id, bytes, priority}` entries to `select`. Lower finite priorities win, with ID as the tie-break. Repeated IDs must agree on size. Pages that exceed the remaining budget are skipped. Keep an independent fallback for missing detail.
2. Pull `issue()` until empty. Each ticket holds the page ID, request serial and slot. Let workers read and check payloads, and queue results back to the owner.
3. Before writing any slot, require `current(ticket)`. Retire every issued read exactly once with `complete(ticket)` or `fail(ticket)`, including stale and cancelled reads. Use `retry()` to requeue failed pages.
4. Use `resident(id)` for the slot of a ready page. A changed selection may reuse a slot at once, so order GPU copies against all prior readers or use per-frame copies.

### Edit independently of residency

```cpp
#include <raysynapse/editor/world.hpp>

void edit() {
    using namespace raysynapse::editor;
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

The document is a sparse overlay on a source you own. Assign stable nonzero 64-bit IDs, reserve a separate range for authored additions and include the source revision in the scene key. At each load, skip generated IDs for which `modified(id)` is true, then append `cell(key)` for that destination in ID order. A moved object then appears once, even when its old page is absent. Removing a generated object leaves a tombstone. Removing an addition cancels it. `restore(id)` discards the override.

- **Groups and history.** Use `apply` for an atomic group of distinct IDs. Undo and redo keep up to 64 transactions and 32,768 object changes. An edit after undo discards the redo branch. A no-op edit keeps it.
- **Follow changes.** Check `revision()`, then read `changedIds()` and invalidate both source and destination pages. Copy data that workers need before the next mutation.
- **Load.** A successful load replaces the whole overlay, clears history and needs a full refresh.
- **Save format.** Version 1 JSON stores cell coordinates and IDs as decimal strings and rotations in w, x, y, z order. Keep the project, scene and grid identical when reopening.
- **Save to a file.** Write to a new sibling, verify a successful close, then atomically replace the destination where the filesystem supports it. Keep the previous file until that succeeds.

## Cost

- **Coordinates.** Upload two vectors per view for a local frame. Convert one anchor per cluster.
- **Residency.** The scheduler counts selected bytes only. Budget staging, fallbacks and retired resources separately. In the recorded replay, prefetching a ring of cells around the camera read somewhat more than requesting only visible pages and showed far fewer fallback samples. Test your own travel speeds and IO before choosing a predictor.
- **Editing.** Save and import are explicit operations, and a large file can take longer than an interactive frame. Keep serialization, import and disk work outside the frame loop.

## Limits

- **The grid gives translation precision only.** Float error still grows with distance from the chosen origin. Projection depth, rotations, mesh precision and visibility need their own error budgets.
- **Nothing restores lost detail.** `split` and `LocalFrame` cannot recover precision the source already lost.
- **Cell steps.** One step must fit a signed 64-bit cell shift. For widths that are not a power of two, keep each displacement below 2^50 cells.
- **Residency runs on one owner thread.** Workers read and check payloads and queue results back to it.
- **Document size.** Up to 32,768 overrides including tombstones and 64 MiB of JSON. Each object has a unit quaternion, a nonzero scale per axis and up to 16 numeric properties. Scope names use 1 to 128 printable ASCII characters and property names 1 to 32, without whitespace, quotes or backslashes.
- **Current edits only.** Collaborative merges, schema migrations and saved undo history are outside this API. A rename alone gives no power-loss durability.
- **Do not read and mutate a live document at the same time.**

## When it fails

- **Coordinates throw.** Invalid widths, coordinates and overflow throw. Fix the input or shorten the step.
- **A read finishes after the selection changed.** `current(ticket)` is false. Call `complete(ticket)` anyway: a stale completion releases its IO permit without publishing.
- **A read fails or a payload is bad.** Call `fail(ticket)`, then `retry()`. Draw your fallback until the page arrives.
- **An import is malformed.** It throws without changing the existing document. Read bounded input. To validate your own ID ranges, capacity, prototypes or properties, import into a temporary document first.

[How it works](../../docs/engineering/how-it-works.md#large-worlds)
