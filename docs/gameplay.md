# Spawn, style and pick actors

Build the meshes once, then reuse them as actors while the game runs. [`gameplay.hpp`](../engine/render/gameplay.hpp) adds pooled actors, per-actor looks and indexed CPU picking to any scene from [`MeshBuilder`](meshes.md). It needs GLM and the `engine::render` target. The caller supplies every mesh, material, transform and rule.

## Run a complete example

Link `engine::render` as shown in [the build guide](build.md#integrate-with-cmake). This program owns its geometry, spawns one actor, picks it through the camera and fades it. It prints `Transparent draws: 1`.

```cpp
#include <engine/render/gameplay.hpp>

#include <cstdint>
#include <iostream>
#include <vector>

int main() {
    using namespace engine::render;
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

To draw on a device, pass the same policy as the fourth argument of [`gpu::Pipeline::draw`](../engine/device/README.md).

## Follow the frame order

1. Call `spawn`, `move`, `style` and `destroy` as game logic runs. These calls stage changes.
2. Call `world.update()` once. It commits the changes and recomputes all world matrices, so it replaces `scene.updateWorld()`.
3. Call `picker.refit()` if `picker.stale()` is true.
4. Pick, then call `prepare` or `draw` for each view.

Until `update()`, renderers and pickers keep seeing the last committed state. A destroyed handle becomes invalid at once, while its meshes stay on screen until the update. Two calls take effect immediately. `world.pool` hides its slots, and `world.sceneLayers(bits)` changes the layers of draws outside every pool.

`world.actor(draw)` reports the current owner at once, including a staged spawn or destroy. If a slot is recycled and you pick before `update()`, the ray meets the old geometry and the lookup names the new actor. Commit and refit first, then resolve `hit->draw` before staging more changes.

## Create pools

`world.pool(nodeIndices)` takes the root node of each slot. Read indices from `b.group(...).index()` or `b.mesh(...).index()` before `finish()`. A slot owns its root and all descendants. One World can hold several pools.

| Rule | Result when broken |
|---|---|
| Roots are in range, unique and outside every other slot | `std::invalid_argument` |
| Each slot contains at least one draw | `std::invalid_argument` |
| Slots in a pool share one node tree, draw order and set of index ranges. Materials may differ. | `std::invalid_argument` |

Register each shape once with `b.geometry(...)` and use that same handle in every slot. Calling `b.mesh(Geometry, ...)` per slot stores a new index range each time, and `pool` rejects the mismatch even when the shapes are identical.

A rejected pool changes nothing. Leave the `local` and `visible` fields of slot roots to the World. Other nodes remain yours to edit before `update()`.

## Control actors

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

Save styles and transforms by copy. Adding another pool can invalidate the returned references. A copy also lets you change one field and keep the rest.

```cpp
auto look = world.style(actor);
look.opacity = .5f;
world.style(actor, look);
```

`local` is relative to the parent of the slot root. Transforms must be finite and affine with a positive determinant, so bake mirrors into the geometry. The product with the parent’s last committed world matrix is checked too. A rejected call leaves the actor as it was.

`update()` also checks the world matrix of every node in a live slot that moved or is activating. Use `visible` to hide a child node, since a zero scale is rejected. A failed update throws `std::invalid_argument`, writes nothing and keeps the changes staged. Correct the transform or destroy the actor, then call it again. Nodes outside pools remain yours to validate.

An `Actor` carries a World identity, a slot and a generation. Reusing a slot advances the generation, so old handles stay invalid. Handles from another or destroyed World are rejected. A slot is retired when its 32-bit generation runs out.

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

Pass the same mask to `world.policy(mask)` and the picker to get matching visibility. Draws outside every pool use the layers given to `game::World world(scene, layers)`, which default to 1. Node visibility applies to both. The default `ScenePolicy` skips free and hidden slots and ignores layers, colours and opacity.

To add host rules, derive from `game::Policy` and call its `configure` first. A custom packet’s `classify` should read `style.blend` for the effective blend state.

## Keep motion history correct

Each renderer remembers the last spawn or teleport it saw for every draw. On a change it sets `Instance::previous` to the current transform for one frame. Other actors keep their history. A view that skipped the respawn frame applies the restart when it next renders. Changes to colour or opacity do not reset temporal colour history.

The restart covers rigid node transforms. If your deformed vertices store previous positions, you must reset those too. Write the current pose as the previous pose on the spawn or teleport frame.

## Pick actors

`picker.raycast(ray, mask)` returns the nearest visible triangle as `std::optional<MeshHit>`. Add a predicate to skip draws, such as the parts of the shooter.

```cpp
const auto hit = picker.raycast(ray, mask, [&](std::size_t draw) {
    return world.actor(draw) == shooter;
});
```

Picking tests the CPU triangles in `Scene` and skips any draw whose bounds the ray misses. Each draw’s local `minimum` and `maximum` must therefore enclose every vertex, including deformed ones. Equal distances resolve to the lowest draw, then the lowest triangle.

A surface shader that [moves vertices on the GPU](shaders.md#move-the-surface) does not change what the picker sees. Rays meet the rest shape, after CPU skinning and morphs. When a hit must follow the moved surface, run the same offset on the CPU: for a hit at mesh position `p`, compute the moved point and compare it with the ray. Or move a separate collision mesh on the CPU.

Choose the query by how many rays share one committed update.

| Situation | Use |
|---|---|
| A few rays per update while draws keep moving | `picker.linear(ray, mask, ignore)`. It visits every draw and needs no refit. |
| Many rays per update, or draws that rarely move | `picker.refit()` once, then `picker.raycast`. The refit visits every draw and each ray searches the tree. |
| Many actors have moved far since the last build | `picker.rebuild()`. Refits keep the old tree shape, so rays may visit more boxes. Results are the same. |

Both queries return the same hit on a refitted picker, and `game::same(a, b)` compares them. Time both on your own scene to find the crossover.

`refit()` rebuilds by itself when the set of active draws changes. `picker.rebuildCount()` counts completed builds and `picker.stats()` reports the draws, nodes and depth of the tree. If the count climbs every frame, spawns and destroys are forcing builds. Hiding an actor with `visible` keeps its slot active and avoids one.

Style changes need `world.update()` only. Direct edits to vertices or draw bounds need `world.touch()` and a refit. A new `scene.deform.revision` is noticed by `update()`.

A stale picker throws `std::logic_error` with both revisions. Bad bounds make the refit throw and leave the picker unusable until a later refit succeeds. Adding or removing nodes or draws throws `std::invalid_argument`. Editing a node’s parent or a draw’s node is caught by the next `update()`. Rebuild the World, pickers and renderers after such a change. Rays need a finite origin, a unit direction and a positive finite distance.

The picker reserves its storage at construction. The spatial index is per draw, and a candidate draw still tests all of its triangles. Refits and queries allocate only to report an error. A predicate may allocate if your code does.

## Attach an item to a joint

[`attachments.hpp`](../engine/animation/attachments.hpp) is header-only and needs no animation library.

```cpp
#include <engine/animation/attachments.hpp>

const auto hand = engine::animation::attachment(actorWorld, player.joints(), boneIndex, offset);
world.move(item, hand);
```

The result is `actorWorld * joints[boneIndex] * offset`. A bone outside the array throws `std::out_of_range`, including the `-1` returned by a failed `Rig::bone` lookup. Nonfinite or projective matrices throw `std::invalid_argument`. The move above suits an item whose slot root has no parent. For a parented slot, multiply by the inverse of the parent’s world matrix first. The helper accepts mirrored matrices and `World::move` rejects them.

## Lifetimes and limits

- The scene must outlive the World. The World must outlive its pickers and policies. World and scene stay at fixed addresses.
- Use one thread at a time for a World and its pickers.
- Topology is fixed. Size each pool for the most actors you need at once.
- Transparent draws sort by draw centre. Parts of a faded actor can show through one another.
- A fade scales a cutout material’s alpha cutoff by the same opacity, so the authored mask keeps its shape.
- Alpha masks, GPU skinning and GPU displacement need a host hit test.

## Run the tests

The [tests](../engine/render/gameplay-tests.cpp) cover handles, rejected input, visibility, fades, shadow page updates, two-view history, indexed and linear picks, recovery and attachments. They link only `engine::render`. Use a C++23 toolchain.

```sh
cmake -S engine -B out/gameplay -DCMAKE_BUILD_TYPE=Release
cmake --build out/gameplay --config Release --target engine-gameplay-tests
ctest --test-dir out/gameplay -C Release -R engine-gameplay-tests --output-on-failure
```

These checks run on the CPU. Inspect fades and motion on your target device before shipping.

## Cost

Keep transient event queues bounded in the update loop.

## Limits

Your game owns physics and input policy. Validate object handles after removal.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md)
