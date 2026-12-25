# Find the way

Give the module your level and it finds the shortest way between any two places. Hundreds of people walk at once, go around each other, open doors, take ladders and notice when you block a street. The same run gives the same result on Windows and in the browser. The module is optional.

## Use it

Link the module in the `CMakeLists.txt` of your game:

```cmake
set(ENGINE_BUILD_NAVIGATION ON)          # Before adding the engine
target_link_libraries(game PRIVATE engine::navigation)
```

Make a map from what you draw, add people and tell them where to go:

```cpp
#include <engine/navigation/crowd.hpp>
#include <engine/navigation/scene.hpp>
using namespace engine::navigation;

Map map({.body = {.radius = .3f, .height = 1.8f, .step = .4f}});
map.add(meshOf(stage, town));       // A model on your stage, or your own triangles.
map.finish();                       // Builds the ground now, while the level loads.

Crowd crowd(map);
const auto guard = crowd.add({.at = post, .speed = 2, .tag = 7});
crowd.go(guard, gate);

map.update();                       // Once a frame, in this order.
crowd.update(seconds);
for (const Agent& agent : crowd.agents())
    draw(agent.tag, agent.at, agent.facing, agent.velocity);
```

`agent.doing` says whether somebody is `going`, has `arrived` or has `stopped`, and `agent.why` says why. Units are metres, seconds and radians. [Guards that chase the player](recipes/guards-and-chase.md) and [people with errands](recipes/people-with-errands.md) are complete. [Toy Town](../examples/toy-town/README.md) has two hundred people to play with.

### Ask for a way

```cpp
if (const Path path = map.path(from, to)) follow(path.corners); // The best way, now.
if (map.reaches(from, to)) …                                    // Much cheaper, without the way.
const auto place = map.random(roll, from, 20);                  // Somewhere within 20 metres with a way to it.
const Spot next = map.slide(here, wanted);                      // As far as walls allow, and along them.
```

Without a way, `path.is` is `ends` and the corners lead to the nearest place that can be reached. For many questions or very long ways, `map.find` waits its turn and `map.take` hands out the answer. `update` spreads that work over several frames. Also there: `nearest`, `line` to look along the ground and `wall` for the nearest edge.

### Change the world

| You want | Write |
|---|---|
| Something in the way | `map.block(box({1, 1, 1}), pose)`, and `map.remove` to take it away |
| A door | `map.door(box({1, 2, .3f}), pose)`, then `map.open(door, true)`. With `keys` it opens for whoever has one |
| Mud, a road, a lawn | `map.mark(box(size), pose, 1)` gives that ground the kind 1, and `who.price[1] = 3` makes three metres of one |
| A jump, a ladder, a lift | `map.link({.from = a, .to = b, .seconds = 2})`. `room` says how many are on it at once |
| A new piece of level | `map.add` and `map.remove`, at any time |
| Crates that fall | `Bodies` in `bodies.hpp` blocks the ground under [bodies](physics.md) that lie still |

People look for a new way when theirs is shut, and also when a better one opens. A queue in front of a ladder counts, so some take the stairs.

### Read a level from Blender

```cpp
#include <engine/navigation/level.hpp>

LevelGround ground(world.level->file(), map, {.kinds = {"ground", "mud"}});
map.finish();
map.open(ground.door("Gate"), true);
```

Custom properties of the nodes say the rest: `ground` is a kind, `wall` or `none`. An empty with `door` or `link` becomes one. [level.hpp](../engine/navigation/level.hpp) lists them all.

### Send a group, or follow somebody

`crowd.go(members, goal)` gives each its own place around the goal, at the pace of the slowest. `crowd.follow(dog, player, 2)` stays two metres behind.

### Move the bodies yourself

The player, and people with a [physics character](walking.md), belong in the crowd too, so that others make way. Add them with `.driven = true`, move them as `agent.wanted` asks, or as the player does, and say where they are with `crowd.moved(member, at, velocity)`.

### Climb, jump and swim over a link

`crowd.crossings()` names who has just begun a link, with its `kind` and time. The crowd carries them in a straight line. To play the climb yourself, add them with `.crosses = false` and call `crowd.finish(member)` at the top.

### See what they see

```cpp
engine::render::DebugLines lines;
map.draw(lines, {.eye = eye}), crowd.draw(lines, eye);
engine::gpu::drawDebug(hud, lines, camera, {0, 0, width, height});
```

The edge of the ground is bright, obstacles are grey, ways are green and what is shut is red.

### Save it, or build it before the game ships

`map.save()` and `crowd.save()` give bytes for [a saved game](saving.md), and `restore` takes them. `map.bake()` gives the finished ground for a file, and `map.load()` reads it in a few milliseconds instead of building it.

### Load a large world in parts

While you build the game, bake each part of the level and one overview of all of it. The outer parts should reach a few metres beyond the world.

```cpp
write("ground-7", map.bake({.low = {64, 0}, .high = {128, 64}})); // x and z.
write("overview", map.bakeOverview());
```

In the game, load the overview once. Then keep the parts around the player:

```cpp
map.loadOverview(read("overview"));
map.stream(read("ground-7"));                      // A few tiles in every update().
map.unload({.low = {64, 0}, .high = {128, 64}});   // Obstacles and doors there wait for its return.
```

A way over ground that is not there says `notLoaded`. It leads to the last place before the gap, `path.missing` is what to load next, and `path.rest` tells how far it is from there. People walk that far, wait and go on when the ground has come. [The whole loop](recipes/world-in-parts.md).

## Cost

A thousand people take about 0.4 ms a frame on a laptop and 0.6 ms in its browser. A way across a town takes about 0.04 ms, and one of 500 metres about 1 ms. Crowds spread long ones over several frames. The ground is built in squares of about six metres, half a millisecond each on another thread on Windows and up to one millisecond a frame in the browser. A new obstacle is part of it after a few frames, and people avoid it until then. That costs the same in a world of one street and of a square kilometre. A town of 180 metres takes 2.5 MB, and 5 MB as a file. To stream a town past a player with 200 people takes 0.1 ms a frame and 0.8 ms at most. An overview has about 1.6 MB for a square kilometre, and a third of that when the server compresses it. [Measurements](progress.md#find-the-way).

## Limits

- **One size for each map.** Everybody in it fits where a body of `Settings::body` fits. Make a second map for a cart or a giant.
- **People walk.** Nobody flies or dives freely. Links are placed by you.
- **Ground that moves**, such as a ship, needs a map of its own.
- **A closed house is hollow.** The floor inside is ground that nobody reaches. Put a `block` in it, add it with `walkable` set to false, or ask with `reaches`.
- **With several prices** the way is about 0.2% longer than the best one on average. On ground of one price it is the shortest.
- **In a dense crowd** people squeeze past each other and may overlap by a few centimetres.
- **Call it from one thread.** Questions alone are safe from several at once.

## When it fails

Wrong settings throw where you give them. Nothing throws while you play. `map.problems()` says each thing once, in words.

- **`is` is `none`, or an agent has `noGround`**: there is no ground within reach of the start. Draw the map. The place may be too narrow, too steep or too high.
- **`unreachable`**: there is ground, and no way to it. A door may be shut, or a step may be higher than `body.step`.
- **`notLoaded`**: the way needs ground that is not there. Load what is around `path.missing`. The map knows of it only with an overview, or if it had it once.
- **Nobody goes through a door frame**: it needs twice the radius and one `cell` more. Choose a smaller radius or `cell`.
- **Somebody stands and does not arrive**: others may block a narrow place. `held` has the seconds. Send them elsewhere after a few.
- **Nobody uses a link**: an end is further than `reach` from the ground. It is drawn in red.
- **The ground is upside down**: the corners of a triangle must turn to the left, seen from above.
- **A tile could not be built**: the message has its place. What was there before stays.

[Recipe](recipes/guards-and-chase.md) · [Example](../examples/toy-town/README.md) · [How this was measured](progress.md#find-the-way) · [How it works](engineering/how-it-works.md#find-the-way)
