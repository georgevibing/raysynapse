# Drive a character with an animation graph

Your game sets a few values each frame and the graph picks the clips. Idle blends into Walk by speed, a turn plays on the spot, a wave runs over the upper body, footsteps fire and a leg bends or the head turns toward a point. The pose feeds the existing skinning, [attachments](gameplay.md#attach-an-item-to-a-joint) and motion vectors.

## Use it

Include [graph.hpp](../raysynapse/animation/graph.hpp) from `RaySynapse::animation`. It needs GLM only and costs nothing for a game that does not include it. Plain [clip playback](playback.md) keeps working.

### Try it

Create a game with `./dev new ../my-game` and run `./dev` (`./dev.cmd` in PowerShell) or `./dev --web`. The graph in [moves.hpp](../examples/starter/template/moves.hpp) drives the robot. Hold W, A, S or D and Idle blends into Walk. Stand still and it turns on the spot. Walk toward the camera with S and the head turns to it. Edit `describe` in moves.hpp and save: the game rebuilds and restarts where it was.

### A first graph

Every name refers to a clip or joint of the rig or to something declared in the same description.

```cpp
#include <raysynapse/animation/graph.hpp>
namespace anim = raysynapse::animation;
namespace g = raysynapse::animation::graph;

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

The animator borrows the graph and the graph borrows the rig: keep both alive at the same address. `Graph` cannot be copied or moved, so hold it in a `std::unique_ptr`. Several animators, also on several threads, can share one graph. Use each animator from one thread at a time.

### Parameters

| Kind | Values | Set with | Tested by |
|---|---|---|---|
| `number` | Any finite float | `set(index, 1.5)` | `greater`, `less`, `atLeast`, `atMost` a value |
| `flag` | 0 or 1 | `set(index, true)` | `set`, `clear` |
| `trigger` | Set or not | `trigger(index)`, cleared by `reset(index)` | `set`. Cleared when a transition fires on it |

`set` takes a float, double, integer or bool. Keep the index from `graph.parameter(name)` in hot loops, because a name is looked up on each call. A trigger waits for a transition that tests it, so a jump pressed during a blend is not lost. If nothing fires on it, it clears after `Parameter::lasts` seconds, 0.25 s by default. Pass `INFINITY` to keep it until a transition takes it.

### States and blend spaces

A state plays one clip or a blend space. `loop = false` makes a one-shot that holds its last frame. A negative `speed` plays backward. `speedScale` names a number parameter that multiplies the speed each update: the starter plays Turn faster as the robot turns faster.

A blend space lists samples, each a clip at a position. Name the parameter for the position in `x`, and a second one in `y` for a 2D space such as strafing. Outside the samples the nearest sample or edge plays. At a sample its clip plays alone. Samples on one line are refused in 2D: use a 1D space. All samples share one normalized time, so a walk and a run blended together keep their feet in step. `graph.weights(layer, state, {x, y}, out)` returns the weights.

### Transitions

| Field | Meaning |
|---|---|
| `from`, `to` | State names. An empty `from` means any state except `to` itself |
| `when` | Conditions that must all hold |
| `seconds` | Blend time. Zero switches at once |
| `exitTime` | How far the source has played, from 0 to 1, counted in its direction of play: 0.9 of a backward state is near its start. A looping source passes it every cycle. Negative means none. With no conditions the transition fires at the exit time |
| `ease` | `linear`, `smooth` (default), `in` or `out` |
| `priority` | Higher is tested first. During a blend only a higher priority can interrupt |
| `syncPhase` | Start the destination at the source's normalized phase, for walk to run |

A layer starts at most one transition per update. The new state begins at its start, or its end when it plays backward. An interrupted blend blends on from the pose it showed, so the character never jumps.

### Layers

The first layer is the base and covers the whole skeleton. Later layers apply in order:

- **`override`** replaces joints with the layer's pose at the layer weight.
- **`additive`** adds the layer's change from the rig's rest pose. Author additive clips relative to rest.
- **`weight`** and an optional `weightScale` number parameter scale the layer. At zero the layer is not sampled, so a disabled layer costs almost nothing.
- **`mask`** lists joints with a weight each, which covers the subtree. Joints outside it keep the base pose. A masked layer leaves morph weights alone.

### Events

Markers are named times in a clip that the game lists in `Description::markers`. The importer does not read them from a file. They suit [footsteps](sound-feel.md#play-footsteps). Each fires once whenever playback crosses it, across loops and with any time step. After `update`, `events()` lists them sorted by `at`, the fraction of the update when each happened.

- **Blend spaces.** A marker must sit at the same fraction of every sample clip that has it, as footsteps usually do. Idle without footsteps beside Walk with them is fine.
- **Transitions.** Both states fire. `Event::weight` is the state's weight times the weight of the samples that have the marker, so you can ignore light ones.
- **Backward states** fire nothing unless you call `reverseEvents(true)`.

### Root motion

Set `Description::rootMotion` to the joint that carries the travel, often `root` or `Hips`. Each update `rootMotion()` returns the planar translation and the turn about +Y that the clips would have applied, and the pose plays in place. The translation is in the character's frame at the start of the update. Apply it, then turn:

```cpp
auto step = hero.rootMotion();
position += glm::angleAxis(heading, glm::vec3(0, 1, 0)) * step.translation;
heading += step.yaw;
```

Using it is your choice: the starter drives the robot itself. Vertical travel stays in the pose and only the base layer contributes. Author the root over the origin at the start of the clip, or turning the character swings the offset around.

### IK

IK runs after the graph and before skinning. Declare chains in the description and set goals each frame in the space of `Player::joints()`. Convert with `glm::inverse(placement) * worldPoint`. Goals persist until changed and start at weight 0. Call `solve()` once after `update()`.

- **Limb** (`Description::limbs`). Two-bone IK on three joints such as thigh, shin and foot: `reach(limb, target, pole, weight)`. The knee bends toward the pole point. A target out of reach leaves the limb straight and pointing at it.
- **Look** (`Description::looks`). Turns a chain, root first, so the last joint's `forward` axis points at a target: `look(look, target, weight)`. `limits` caps each joint's turn in radians.

Limbs solve first, then looks, in declaration order.

### The frame with Stage

1. Set parameters and IK goals from input and simulation.
2. `animator.update(seconds)`, then read `events()` and `rootMotion()`. Move the character with `stage.move` if you use root motion.
3. `animator.solve()` and `animator.apply(*stage.player(object))`.
4. `stage.update(seconds)` skins the pose on the CPU or GPU and keeps the previous pose for motion vectors. Leave `effects.packedMotion` unset.
5. Place attachments from `stage.player(object)->joints()`.

Stage does not resample a clip over a driven player. Player edits such as `rotate`, `aim`, `reach`, `layer` and `morph` last only until `stage.update`, so put IK in the graph. An exact repeat of a held pose skips the skin in a [`SkinCache`](../raysynapse/animation/README.md#skip-a-held-pose). Without Stage, call `apply(player)` and skin it yourself, or read `locals()` and `weights()`.

## Cost

- **Setup allocates.** Building a graph triangulates 2D blend spaces and copies names. Each animator allocates pose buffers for its rig.
- **An update allocates nothing.**
- **Each character** samples a clip for each weighted sample in each playing state, twice during a transition, then blends all joints once per layer and solves its IK chains.

## Limits

- **Sizes.** One transition per layer per update. No transition fires during the blend of a `bind`.
- **Long steps.** An update fires the markers of at most five passes through a clip and the root motion of at most 4,096 loops. `droppedEvents()` counts the markers that were left out. Clamp the time step after a pause if you need every one.
- **Interruptions and reloads** hold the shown pose for the rest of the blend, so a long blend looks briefly frozen.
- **Root motion is a request.** Apply collision in your game and feed back the result.
- **Not included.** No retargeting beyond [one shared skeleton](playback.md#one-library-of-clips-for-many-characters), motion matching or inertialized transitions. [Ragdolls](ragdolls.md) are in the physics module. Blend spaces use one parameter per axis.

## When it fails

- **A name or value is wrong.** Building the graph or calling `set` throws `std::invalid_argument`. It names the clip, joint, state, parameter or setting and lists what exists. Nothing is half built.
- **Markers disagree.** One marker name at different fractions in a blend space is refused, naming both clips.
- **A reload has a mistake.** Build the new graph first. If it throws, keep the old one. If it builds, `animator.bind(next, seconds)` keeps parameters, triggers, states and IK goals with the same names and blends from the last pose. Destroy the old graph after `bind`.
- **The model file was replaced.** A graph for a different rig is refused. Build a new graph and a new animator, as [moves.hpp](../examples/starter/template/moves.hpp) does.
- **Turn it off for one character.** `play`, `seek` or `resumeFrom` hand the player back to clip playback and fade from the driven pose.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#animation-graph-160) · [How it works](engineering/how-it-works.md#animation-graph)
