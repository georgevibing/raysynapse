# Drive a character with an animation graph

An animation graph decides which clips a character plays from values your game sets each frame. It blends Idle into Walk by speed, switches to a turn when the character spins on the spot, layers a wave over the upper body, fires footstep markers, reports how far the clips moved the root and bends a leg or turns the head toward a point. The result is a pose that the existing CPU and GPU skinning, [attachments](gameplay.md#attach-an-item-to-a-joint) and motion vectors use unchanged.

It is optional. Include [graph.hpp](../engine/animation/graph.hpp) from `engine::animation`. It needs GLM only, adds no dependency and costs nothing for a game that does not include it. Plain [clip playback](playback.md) keeps working.

## Try it

Create a game with `./dev new ../my-game` and run `./dev` (`./dev.cmd` in PowerShell) or `./dev --web`. The robot is driven by the graph in [moves.hpp](../examples/starter/template/moves.hpp).

- Hold W, A, S or D. Idle blends into Walk as the speed eases in. Release the key and Walk blends back.
- Stand still for a second. The robot turns on the spot and plays Turn, with one wheel rolling forward and the other back.
- Walk toward the camera with S. The head and chest turn to look at it. Press backtick and fly around; the head follows the flying camera while it is in front of the robot.

Edit `describe` in moves.hpp and save. The game rebuilds and restarts where it was, like any C++ edit.

## A first graph

The game owns the description. Every name refers to a clip or joint of the rig or to something declared in the same description.

```cpp
#include <engine/animation/graph.hpp>
namespace anim = engine::animation;
namespace g = engine::animation::graph;

// rig is the character's anim::Rig. With Stage use *stage.rig(model).
g::Description moves;
moves.parameters = {{"speed"}, {"jump", g::Kind::trigger}};
moves.layers = {{"body",
                 {{"move", "", {{"Idle", {0, 0}}, {"Walk", {1, 0}}, {"Run", {3, 0}}}, "speed"},
                  {"jump", "Jump", {}, "", "", false}},
                 {{"", "jump", {{"jump"}}, .1f},
                  {"jump", "move", {}, .25f, .85f}}}};
moves.markers = {{"Walk", .1, "step"}, {"Walk", .5, "step"}};

anim::Graph graph(rig, moves);       // Checks every name. Throws std::invalid_argument.
anim::Animator hero(graph);          // One per character. Allocates its buffers here.
const int speed = graph.parameter("speed");

// Every frame.
hero.set(speed, metresPerSecond);
if (pressedJump)
    hero.trigger("jump");
hero.update(seconds);
for (const auto& event : hero.events())
    if (event.name == "step")
        playFootstep(event.weight);
hero.solve();                        // IK, if the graph has limbs or looks.
hero.apply(*stage.player(object));   // Show the pose. Stage::update then skins it.
```

The graph borrows the rig and the animator borrows the graph. Keep both alive and at the same address. `Graph` cannot be copied or moved, so hold it in a `std::unique_ptr` or another fixed place. Several animators can share one graph, also from several threads. Use each animator from one thread at a time.

## Parameters

| Kind | Values | Set with | Tested by |
|---|---|---|---|
| `number` | Any finite float | `set(index, 1.5)` | `greater`, `less`, `atLeast`, `atMost` a value |
| `flag` | 0 or 1 | `set(index, true)` | `set`, `clear` |
| `trigger` | Set or not | `trigger(index)`, cleared by `reset(index)` | `set`. Cleared when a transition fires on it |

A trigger waits for a transition that tests it. Pressing Jump during a blend is not lost:
- In the update when a transition fires on it, every layer that tests it sees it, whichever layer comes first. It clears at the end of that update.
- If nothing fires on it, it clears itself after `Parameter::lasts` seconds of update time, 0.25 s by default. The update in which it was set always tests it. Pass `INFINITY` to keep it until a transition takes it.
- `reset(index)` clears it at once, for example when the jump it asked for is no longer possible.

`set` takes a float, double, integer or bool. By name it looks the name up each call: keep the index from `graph.parameter(name)` for hot loops. A wrong name, a wrong kind or a nonfinite value throws `std::invalid_argument` naming the parameter.

## States and blend spaces

A state plays one clip or a blend space. Set `loop = false` for a one-shot that holds its last frame. `speed` scales playback, and a negative speed plays backward. A one-shot that plays backward starts at its end, also as the entry state. Name a number parameter in `speedScale` to multiply the speed each update. The starter plays Turn at a rate proportional to how fast the robot turns, backward for a right turn.

A blend space lists samples, each a clip at a position. Name the parameter for the position in `x`. Name a second parameter in `y` for a 2D space such as strafing, with speed and direction.

- **1D.** The two samples either side of the value blend linearly. Below the first or above the last sample the nearest one plays alone.
- **2D.** The samples are triangulated once when the graph is built (Delaunay). Inside a triangle the three corners blend with barycentric weights. Outside the samples the point moves to the nearest edge. Samples on one line are refused: use a 1D space.
- **At a sample** its clip plays alone, exactly. Weights never go negative and sum to one.
- **Phase.** All samples share one normalized time. A 0.8 s walk and a 1.2 s run blended half and half both take 1.0 s per cycle, so their feet stay in step. Each update the phase advances by the time step divided by the weighted mean of the sample durations.

`graph.weights(layer, state, {x, y}, out)` returns the weights for tools and tests.

## Transitions

| Field | Meaning |
|---|---|
| `from`, `to` | State names. An empty `from` means any state except `to` itself |
| `when` | Conditions that must all hold |
| `seconds` | Blend time. Zero switches at once |
| `exitTime` | How far the source has played, from 0 to 1, counted in its direction of play: 0.9 of a backward state is near its start. A looping source passes it every cycle. Negative means none. With no conditions the transition fires at the exit time |
| `ease` | `linear`, `smooth` (default), `in` or `out` |
| `priority` | Higher is tested first. During a blend only a higher priority can interrupt |
| `syncPhase` | Start the destination at the source's normalized phase, for walk to run |

Each update a layer advances its states, then tests transitions out of the current state and from any state, highest priority first, and starts at most one. The new state begins at its start, or its end when it plays backward. The source keeps playing during the blend.

**Interruption.** When a higher-priority transition interrupts a blend, the pose the blend shows at that moment is held and blended into the new destination. The character never jumps. The held pose does not move, so a long blend from it looks briefly frozen. Its root motion keeps the velocity it had when it froze, so a character moved by root motion does not brake.

**Blend.** Translations and scales are mixed linearly. Rotations take a normalized linear blend along the shorter arc. Morph weights are mixed linearly.

## Layers

The first layer is the base. It covers the whole skeleton at weight 1. Later layers apply in order:

- **override** replaces joints with the layer's pose at the layer weight;
- **additive** adds the layer's change from the rig's rest pose, so author additive clips relative to rest;
- `weight` and an optional `weightScale` number parameter scale the layer;
- `mask` lists joints with a weight each. By default a joint's weight covers its subtree. Joints outside the mask keep the base pose bit for bit.

A masked layer leaves morph weights alone. An unmasked layer blends them with its weight. A layer whose weight is zero keeps its clock, transitions and markers but is not sampled, so a disabled layer costs almost nothing.

## Events

Markers are named times in a clip, supplied by the game in `Description::markers`. The rig format has no place for them, so the importer does not read them from a file.

- Each marker fires once each time playback crosses it, in order, across loops and with any time step, including steps longer than the clip. One update fires the markers of at most five passes through a clip. A longer step, such as resuming after a pause, skips the later loops' markers. Clamp the time step if you need them all.
- A marker exactly at the start fires when the state is entered.
- In a blend space markers fire from the shared phase, each once, from the samples that have weight. A marker name must sit at the same fractions of every sample clip that has it, as footsteps usually do. A sample may lack it: Idle without footsteps beside Walk with them is fine. Building the graph refuses markers with one name at different fractions and names both clips.
- During a transition both the source and the destination fire. `Event::weight` is the state's weight times the weight of the samples that have the marker, so ignore light ones if you need to.
- A state playing backward fires nothing unless you call `reverseEvents(true)`. Markers then fire in reverse order.
- `events()` lists the last update's events sorted by `at`, the fraction of the update when each happened. Names borrow from the graph.

## Root motion

Set `Description::rootMotion` to the joint that carries the character's travel, often `root` or `Hips`. Each update `rootMotion()` returns the planar translation and the turn about +Y that the clips would have applied, blended with the same weights as the pose. The pose then plays in place: that joint keeps its starting horizontal position and heading.

The translation is in the character's frame at the start of the update. Apply it, then turn:

```cpp
auto step = hero.rootMotion();
position += glm::angleAxis(heading, glm::vec3(0, 1, 0)) * step.translation;
heading += step.yaw;
```

The game decides whether to use it. Ignore it and drive the character yourself, as the starter does. Vertical travel stays in the pose. Only the base layer contributes. A blend space blends its samples' travel with their weights, a transition blends both states' travel, and a step over several loops composes them. An interrupted blend and a reload keep the root velocity of the pose they froze. Author the root over the origin at the start of the clip: the in-place pose keeps the starting offset, and turning the character swings that offset around.

## IK

IK runs after the graph and before skinning. Declare chains in the description and set goals each frame in the character's own space, the space of `Player::joints()`. Use `glm::inverse(placement) * worldPoint` to convert. Goals persist until changed and start at weight 0. Call `solve()` once after `update()`.

- **Limb** (`Description::limbs`): two-bone IK on three joints that form a chain, such as thigh, shin and foot. `reach(limb, target, pole, weight)`. The pole is a point the knee or elbow bends toward. A target out of reach leaves the limb straight and pointing at it. Weight 0 leaves the pose untouched.
- **Look** (`Description::looks`): turns a chain, root first, so the last joint's `forward` axis points at a target. Each joint takes an equal share of the remaining turn and the last one takes the rest. `limits` caps each joint's turn in radians. `look(look, target, weight)`.

Limbs solve first, then looks, in declaration order. The twist already in the pose is kept.

## The frame with Stage

1. Set parameters and IK goals from input and simulation.
2. `animator.update(seconds)`, then read `events()` and `rootMotion()`. Move the character with `stage.move` if you use root motion.
3. `animator.solve()` and `animator.apply(*stage.player(object))`.
4. `stage.update(seconds)` skins the driven pose on the CPU or GPU and keeps the previous pose for motion vectors. Stage reports this layout to the pipeline. Leave `effects.packedMotion` unset to use it.
5. Place attachments from `stage.player(object)->joints()`.

A driven player keeps its pose through `advance`, so Stage does not resample a clip over it. As with clip playback, `rotate`, `aim`, `reach`, `layer` and `morph` edits made on the player last until the next `advance`, which `stage.update` calls: put IK in the graph with `solve()` instead. An exact repeat of a held pose skips the skin in a [`SkinCache`](../engine/animation/README.md#skip-a-held-pose). `play`, `seek` or `resumeFrom` hand the player back to clip playback and fade from the driven pose. Without Stage, call `apply(player)` and skin the player yourself, or read `locals()` and `weights()` directly.

## Cost

- **Setup** allocates: building a graph triangulates 2D spaces and copies names, and each animator allocates pose buffers for its rig.
- **Per update** nothing is allocated. The event list is reserved for the most markers one update can fire. A test counts allocations over 2,000 updates and in a 60 s step and finds none.
- **Per character** the cost is a clip sample for each sample with weight in each playing state, twice during a transition, plus a blend over all joints for each layer and the IK chains.
- **Measured** on one thread of the test PC: 1,000 characters with 48 joints, a three-state graph with a 1D space, root motion and one limb take about 5.8 ms per update in total, about 6 µs each. This was an indicative reading taken while other builds shared the computer. Run `engine-graph-tests --bench` from a release build to repeat it.

## Limits and recovery

- A wrong clip, joint, state or parameter name throws `std::invalid_argument` naming it and listing what exists. Wrong values name the setting. Nothing is half built.
- **Reload.** Build the new graph first. If it throws, keep the old one: the animator never saw it. If it builds, `animator.bind(next, seconds)` keeps parameter values, triggers, states and IK goals with the same names and blends each layer from the last pose. Destroy the old graph after `bind`. A graph for a different rig is refused. When a model file is replaced, build a new graph for the new rig and a new animator. [moves.hpp](../examples/starter/template/moves.hpp) does both.
- 64 samples per blend space. One transition per layer per update. No transition fires during the blend of a `bind`.
- An update fires the markers of at most five passes through a clip and the root motion of at most 4,096 loops. Unlike `sampleCues`, which refuses more than 4,096 hits, the graph keeps playing.
- Interruptions and reloads hold the shown pose for the rest of the blend rather than inertializing it.
- Player edits on a driven pose expire at the next `advance`, as with clips.
- No retargeting, ragdolls, motion matching or inertialized transitions. Blend spaces use one parameter per axis.

## How it was chosen

- **Blending** follows [ozz-animation's BlendingJob](https://github.com/guillaumeblanc/ozz-animation/blob/master/src/animation/runtime/blending_job.cc): weighted sums with rotations flipped onto one hemisphere and normalized, per-joint mask weights, and additive layers that scale the rotation from identity.
- **2D blend spaces** follow [Godot's AnimationNodeBlendSpace2D](https://github.com/godotengine/godot/blob/master/scene/animation/animation_blend_space_2d.cpp): a Delaunay triangulation, barycentric weights inside and the closest point on an edge outside. The alternative considered was gradient band interpolation (Johansen, *Automated Semi-Procedural Animation for Character Locomotion*, 2009, used by Unity's freeform blend trees). It needs no triangulation but costs O(n²) per evaluation and does not clamp outside the samples. The triangulation reproduces each sample exactly and is cheap with few samples.
- **Transitions** are cross-fades that sample both states, with a held pose for interruptions, the approach of Unity's Mecanim and Godot's state machine. The alternative was inertialization (David Bollo, [*Inertialization: High-Performance Animation Transitions in Gears of War*](https://www.gdcvault.com/play/1025165/Inertialization-High-Performance-Animation-Transitions), GDC 2018), which evaluates only the destination and decays the offset. It is cheaper during a blend and handles interruptions more naturally, but it needs per-joint velocities and a tuned decay. The cross-fade gives the exact blend the tests check and is the familiar behavior. Inertialization is a reasonable follow-up.
- **Two-bone IK** uses the law of cosines for the knee, then swings the limb onto the target and turns the bend plane toward the pole, as in Daniel Holden's [*Simple Two Joint IK*](https://theorangeduck.com/page/simple-two-joint) and ozz's [`IKTwoBoneJob`](https://github.com/guillaumeblanc/ozz-animation/blob/master/src/animation/runtime/ik_two_bone_job.cc). ozz also softens targets near full reach and blends the correction from identity by weight. RaySynapse clamps instead of softening and blends by weight the same way. CCD or FABRIK handle longer chains but iterate and do not give an exact, stable knee plane for a leg.
- **Look-at** spreads the turn over a chain, each joint taking an equal share of what remains, clamped by a per-joint limit. ozz's [`IKAimJob`](https://github.com/guillaumeblanc/ozz-animation/blob/master/src/animation/runtime/ik_aim_job.cc) aims a single joint with no limits. Its [look-at sample](https://github.com/guillaumeblanc/ozz-animation/blob/master/samples/look_at/sample_look_at.cc) runs it over a chain from the head down to the spine, with a fixed partial weight for each joint and full weight for the last so the target is reached. The graph distributes the turn root first in equal shares and adds per-joint limits instead.

The contracts are tested in [graph-tests.cpp](../engine/animation/graph-tests.cpp) with a synthetic walker. Stage on both skinning paths is tested in [the Stage tests](../engine/stage/tests.cpp).
