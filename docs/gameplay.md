# Spawn, style and pick actors

Build the meshes once, then reuse them as actors while the game runs. Spawn and destroy them from pools, tint, flash or fade each one, find the one under a ray and attach an item to a joint. Your game supplies every mesh, material, transform and rule.

## Use it

[`gameplay.hpp`](../raysynapse/render/gameplay.hpp) works with any scene from [`MeshBuilder`](meshes.md). It needs GLM and the `RaySynapse::render` target. Link `RaySynapse::render` as shown in [the build guide](build.md#integrate-with-cmake).

### Run a complete example

This program owns its geometry, spawns one actor, picks it through the camera and fades it. It prints `Transparent draws: 1`.

```cpp
#include <raysynapse/render/gameplay.hpp>

#include <cstdint>
#include <iostream>
#include <vector>

int main() {
    using namespace raysynapse::render;
    const glm::vec3 corners[] = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    const std::uint32_t faces[] = {0, 1, 2, 0, 2, 3};

    MeshBuilder b;
    const auto paint = b.material({.base = {.2f, .6f, .9f, 1}});
    const auto quad = b.geometry(triangles(corners, faces));
    std::vector<std::uint32_t> slots;
    for (int i = 0; i < 8; ++i) {
        const auto root = b.group();
        b.mesh(quad, paint, glm::mat4(1), root);
        slots.push_back(root.index());
    }
    auto scene = b.finish();

    game::World world(scene);
    const auto pool = world.pool(slots);
    const auto target = world.spawn(pool, glm::mat4(1), game::Style{.layers = 1u});
    Renderer<> renderer(scene);
    game::Picker picker(world);
    world.update();
    picker.refit();

    const ViewInput view{.camera = {{0, 0, 5}, {0, 0, -1}, 1.f, 1.f, .1f, 100.f},
                         .width = 640, .height = 640};
    if (const auto ray = view.camera.ray(.6f, .45f))
        if (const auto hit = picker.raycast(*ray, 1u))
            if (world.actor(hit->draw) == target)
                world.style(target, {.flash = {1, 0, 0}, .opacity = .5f});

    world.update();
    const auto& frame = renderer.prepare(view, {}, world.policy(1u));
    std::cout << "Transparent draws: " << frame.transparent.size() << '\n';
}
```

To draw on a device, pass the same policy as the fourth argument of [`gpu::Pipeline::draw`](../raysynapse/device/README.md).

### Follow the frame order

1. Call `spawn`, `move`, `style` and `destroy` as game logic runs. These calls stage changes.
2. Call `world.update()` once. It commits the changes and recomputes all world matrices, so it replaces `scene.updateWorld()`.
3. Call `picker.refit()` if `picker.stale()` is true.
4. Pick, then call `prepare` or `draw` for each view.

Until `update()`, renderers and pickers see the last committed state, and a destroyed actor stays on screen. A few things apply at once: a destroyed handle is invalid, `world.pool` hides its slots, `world.sceneLayers(bits)` changes the layers of draws outside every pool, and `world.actor(draw)` names the current owner, including a staged spawn or destroy. So resolve `hit->draw` before staging more changes.

### Create pools

`world.pool(nodeIndices)` takes the root node of each slot. Read indices from `b.group(...).index()` or `b.mesh(...).index()` before `finish()`. A slot owns its root and all descendants. One World can hold several pools.

| Rule | Result when broken |
|---|---|
| Roots are in range, unique and outside every other slot | `std::invalid_argument` |
| Each slot contains at least one draw | `std::invalid_argument` |
| Slots in a pool share one node tree, draw order and set of index ranges. Materials may differ. | `std::invalid_argument` |

Register each shape once with `b.geometry(...)` and use that handle in every slot. Calling `b.mesh(Geometry, ...)` per slot stores a new index range each time, and `pool` rejects the mismatch even when the shapes are identical. Leave the `local` and `visible` fields of slot roots to the World. Other nodes remain yours to edit before `update()`.

### Control actors

| Call | Behaviour |
|---|---|
| `spawn(pool, local, style)` | Returns an `Actor`. Throws `std::length_error` when the pool is full. |
| `trySpawn(pool, local, style)` | Returns no value when the pool is full. Invalid input still throws. |
| `move(actor, local, motion)` | Replaces the root transform. `game::Motion::teleport` also restarts motion history. |
| `style(actor, look)` | Replaces the whole `Style`. |
| `style(actor)`, `local(actor)` | References to the latest staged values. |
| `destroy(actor)` | Invalidates the handle and frees the slot. |
| `alive(actor)` | Safe for any handle, including a default one. |
| `node(actor)` | Root node index of a live actor. |
| `actor(draw)` | Current occupant of the slot owning that draw. Empty for other scene draws and free slots. |
| `capacity(pool)`, `live(pool)` | Registered slots and live actors. |

Save styles and transforms by copy, because adding another pool can invalidate the returned references. A copy also lets you change one field and keep the rest.

```cpp
auto look = world.style(actor);
look.opacity = .5f;
world.style(actor, look);
```

`local` is relative to the parent of the slot root. Transforms must be finite and affine with a positive determinant, also after multiplying by the parent's last committed world matrix. Bake mirrors into the geometry. Hide a child node with `visible`, since a zero scale is rejected.

### Style fields

| Field | Default | Effect |
|---|---|---|
| `tint` | `{1, 1, 1}` | Multiplies base colour. Range 0 to 1. |
| `flash` | `{0, 0, 0}` | Adds to emission. Range 0 to 65504. |
| `opacity` | `1` | Multiplies alpha. Range 0 to 1 inclusive. Only values strictly between 0 and 1 move the actor to the transparent queue. Below 1 it casts no shadow. Zero hides it. |
| `layers` | `1` | Shown and pickable when it shares a bit with the mask. |
| `visible` | `true` | False hides the actor from rendering and picking. |
| `unlit` | `false` | Forces unlit shading when true. False keeps the material setting. |

`visible = false` and `opacity = 0` both hide the actor from rendering, shadows and picking. A hidden actor stays alive and keeps its slot.

Pass the same mask to `world.policy(mask)` and the picker to get matching visibility. Draws outside every pool use the layers given to `game::World world(scene, layers)`, 1 by default. The default `ScenePolicy` skips free and hidden slots and ignores layers, colours and opacity. For host rules, derive from `game::Policy` and call its `configure` first. A custom packet's `classify` reads `style.blend` for the effective blend state.

### Keep motion history correct

A spawn or a teleport restarts motion history for that actor only. A view that skipped the respawn frame applies the restart when it next renders. Colour and opacity changes do not reset temporal colour history.

The restart covers rigid node transforms. If your deformed vertices store previous positions, write the current pose as the previous pose on the spawn or teleport frame.

### Pick actors

`picker.raycast(ray, mask)` returns the nearest visible triangle as `std::optional<MeshHit>`. Add a predicate to skip draws, such as the parts of the shooter.

```cpp
const auto hit = picker.raycast(ray, mask, [&](std::size_t draw) {
    return world.actor(draw) == shooter;
});
```

Picking tests the CPU triangles in `Scene` and skips any draw whose bounds the ray misses. Each draw's local `minimum` and `maximum` must enclose every vertex, including deformed ones. Rays need a finite origin, a unit direction and a positive finite distance. Equal distances resolve to the lowest draw, then the lowest triangle.

Choose the query by how many rays share one committed update.

| Situation | Use |
|---|---|
| A few rays per update while draws keep moving | `picker.linear(ray, mask, ignore)`. It visits every draw and needs no refit. |
| Many rays per update, or draws that rarely move | `picker.refit()` once, then `picker.raycast`. The refit visits every draw and each ray searches the tree. |
| Many actors have moved far since the last build | `picker.rebuild()`. Refits keep the old tree shape, so rays may visit more boxes. Results are the same. |

Both queries return the same hit on a refitted picker, and `game::same(a, b)` compares them. Time both on your scene.

Style changes need `world.update()` only. Direct edits to vertices or draw bounds need `world.touch()` and a refit. `update()` notices a new `scene.deform.revision`.

### Attach an item to a joint

[`attachments.hpp`](../raysynapse/animation/attachments.hpp) is header-only and needs no animation library.

```cpp
#include <raysynapse/animation/attachments.hpp>

const auto hand = raysynapse::animation::attachment(actorWorld, player.joints(), boneIndex, offset);
world.move(item, hand);
```

The result is `actorWorld * joints[boneIndex] * offset`. The move above suits an item whose slot root has no parent. For a parented slot, multiply by the inverse of the parent's world matrix first.

## Cost

- **Memory.** The picker reserves its storage at construction. Refits and queries allocate only to report an error. A predicate may allocate if your code does.
- **Picking.** The spatial index is per draw, so a candidate draw still tests all of its triangles. A refit visits every draw.
- **Rebuilds.** `refit()` rebuilds when the set of active draws changes. If `picker.rebuildCount()` climbs every frame, spawns and destroys are forcing builds: hide actors with `visible` instead, which keeps the slot active. `picker.stats()` reports the draws, nodes and depth of the tree.

## Limits

- **Lifetimes.** The scene outlives the World, and the World its pickers and policies, all at fixed addresses. Use one thread at a time for a World and its pickers.
- **Fixed topology.** Size each pool for the most actors you need at once.
- **Handles.** Reusing a slot invalidates its old handles. A slot is retired when its 32-bit generation runs out.
- **Transparency.** Transparent draws sort by draw centre, so parts of a faded actor can show through one another. A fade scales a cutout material's alpha cutoff by the same opacity, so the mask keeps its shape.
- **The picker sees the CPU shape.** Alpha masks, GPU skinning and GPU displacement, including a surface shader that [moves vertices on the GPU](shaders.md#move-the-surface), need a host hit test. Run the same offset on the CPU and compare the moved point with the ray, or move a separate collision mesh.
- **Mirrors.** The attachment helper accepts mirrored matrices and `World::move` rejects them.
- **Your game owns** its rules. [Physics](physics.md), [input](input.md), [pathfinding](navigation.md) and [saved games](saving.md) are optional modules.

## When it fails

- **A pool is rejected.** `world.pool` throws `std::invalid_argument` for the rules in the table and changes nothing.
- **A call is rejected.** `spawn` on a full pool throws `std::length_error`. A bad transform leaves the actor as it was. Handles from another or a destroyed World are rejected.
- **`update()` throws `std::invalid_argument`.** A moved or activating node in a live slot has a bad world matrix. Nothing is written and the changes stay staged. Correct the transform or destroy the actor, then call it again. Nodes outside pools remain yours to validate.
- **A pick names the wrong actor.** A slot was recycled before `update()`: the ray met the old geometry and the lookup named the new actor. Commit and refit before picking.
- **The picker throws `std::logic_error`.** It is stale, and the message gives both revisions.
- **The refit throws.** A draw's bounds are bad. The picker stays unusable until a later refit succeeds.
- **The scene changed shape.** Adding or removing nodes or draws throws `std::invalid_argument`. A new parent for a node or a new node for a draw is caught by the next `update()`. Rebuild the World, pickers and renderers.
- **The attachment throws.** A bone outside the array throws `std::out_of_range`, including the `-1` of a failed `Rig::bone` lookup. Non-finite or projective matrices throw `std::invalid_argument`.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#pick-pool-and-attach)
