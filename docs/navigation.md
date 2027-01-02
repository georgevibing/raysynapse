# Find the way

Give the module your level and it finds the shortest way between any two places. Hundreds of people walk at once, go around each other, open doors, jump off ledges, take ladders and notice when you block a street. The same run gives the same result on Windows and in the browser. The module is optional.

## Use it

Link the module in the `CMakeLists.txt` of your game:

```cmake
set(RAYSYNAPSE_BUILD_NAVIGATION ON)          # Before adding the engine
target_link_libraries(game PRIVATE RaySynapse::navigation)
```

Make a map from what you draw, add people and tell them where to go:

```cpp
#include <raysynapse/navigation/crowd.hpp>
#include <raysynapse/navigation/scene.hpp>
using namespace raysynapse::navigation;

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

`agent.doing` says whether somebody is `going`, has `arrived` or has `stopped`, and `agent.why` says why. Units are metres, seconds and radians. A frame may last up to a second. [Guards that chase the player](recipes/guards-and-chase.md) and [people with errands](recipes/people-with-errands.md) are complete. [Toy Town](../examples/toy-town/README.md) has two hundred people to play with.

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
| A ladder, a zip line | `map.link({.from = a, .to = b, .seconds = 2})`. `room` says how many are on it at once |
| A new piece of level | `map.add` and `map.remove`, at any time |
| Crates that fall | `Bodies` in `bodies.hpp` blocks the ground under [bodies](physics.md) that lie still |

People look for a new way when theirs is shut, and also when a better one opens. A queue in front of a ladder counts, so some take the stairs.

### Jump down, across and up

```cpp
Map map({.body = {.jumpAcross = 2, .jumpDown = 4, .jumpUp = 1, .runUp = 5, .walking = 3.5f}}); // What your character can do, in metres and metres a second.
for (const Crossing& one : crowd.crossings())
    if (one.jumps) play(one.tag, jump, one.seconds);              // And one.along(t) is its curve.
```

The map finds every ledge, gap and crate where a jump leads somewhere, and tests its whole curve against the level. People jump where that is faster than walking at `body.walking`, spread out along the edge, and wait until the place where they land is free. `body.runUp` is their speed across a gap. A second in the air counts as two, and `who.jumping` changes that. `never` is for a guard with a trolley. To forbid one jump, put a block in its way.

### Dogs, giants and low ceilings

```cpp
Map map({.body = {.height = 1.8f, .crouched = 1.1f}, .others = {{.radius = .2f, .height = .7f}, {.radius = 1, .height = 3}}});
crowd.add({.at = lair, .who = {.body = 2}});                 // The second of the others, a giant.
hero.crouch(agent.crouched);                                 // On a physics character.
```

Each body walks where it fits, and all of them make way for each other. Whatever you change in the world counts for all. With `crouched` people also go through ducts and under tables, at half their speed. A metre there counts as two, and `who.crouching` changes that. `never` keeps somebody upright.

### Walk on a ship, a train or a lift

A platform is ground with a space of its own. Whatever is `on` it is given in that space and moves with it.

```cpp
const auto ship = map.platform({.at = {0, 0, 40}});
map.add(deck, {}, 1, ship);
map.link({.from = quay, .to = {0, 0, -3.5f}, .toOn = ship}); // The gangway.
map.finish();

map.drive(ship, {.at = place, .turn = heading});             // While it moves, before update().
```

People walk on deck as if it lay still, also when it turns and rolls. Questions and goals are in the world and find the deck where it is now, and `spot.on` and `agent.on` name the platform. A goal on deck moves along.

Ways lead over a link wherever the ship is. People cross only while both ends are within `gap`, which is 2 metres, and wait until then. So two links make a lift: people wait, ride and step off. Its `.wait` is how long that usually takes, so that they compare it with the stairs. `crowd.waiting(link)` tells the lift where to go. [A lift that comes when somebody waits](recipes/lift-between-floors.md). Shut the link with `map.open(link, false)` when the ship does not come back. After `map.remove(ship)` its passengers are in the world, where they were last.

### Read a level from Blender

```cpp
#include <raysynapse/navigation/level.hpp>

LevelGround ground(world.level->file(), map, {.kinds = {"ground", "mud"}});
map.finish();
map.open(ground.door("Gate"), true);
```

Custom properties of the nodes say the rest: `ground` is a kind, `wall` or `none`. An empty with `door` or `link` becomes one. [level.hpp](../raysynapse/navigation/level.hpp) lists them all.

### Send a group, or follow somebody

`crowd.go(members, goal)` gives each its own place around the goal, at the pace of the slowest. `crowd.follow(dog, player, 2)` stays two metres behind.

### Move the bodies yourself

The player, and people with a [physics character](walking.md), belong in the crowd too, so that others make way. Add them with `.driven = true`, move them as `agent.wanted` asks, or as the player does, and say where they are with `crowd.moved(member, at, velocity)`.

### Climb over a link

`crowd.crossings()` names who has just begun a link or a jump, with its `kind` and time. The crowd carries them, over a link in a straight line. To move them yourself, add them with `.crosses = false` and call `crowd.finish(member)` at the other end.

### See what they see

```cpp
raysynapse::render::DebugLines lines;
map.draw(lines, {.eye = eye}), crowd.draw(lines, eye);
raysynapse::gpu::drawDebug(hud, lines, camera, {0, 0, width, height});
```

The edge of the ground is bright, obstacles are grey, ways are green, jumps are light blue and what is shut is red.

### Save it, or build it before the game ships

`map.save()` and `crowd.save()` give bytes for [a saved game](saving.md), and `restore` takes them. `map.bake()` gives the finished ground for a file, and `map.load()` reads it in a few milliseconds instead of building it.

### Load a large world in parts

While you build the game, bake each part of the level and one overview of all of it. The outer parts should reach a few metres beyond the world.

```cpp
write("ground-7", map.bake({.low = {64, 0}, .high = {128, 64}})); // x and z.
write("overview", map.bakeOverview());
```

With several bodies each needs an overview of its own: `map.bakeOverview(100, {.body = 1})`. In the game, load them once. Then keep the parts around the player:

```cpp
map.loadOverview(read("overview"));
map.stream(read("ground-7"));                      // A few tiles in every update().
map.unload({.low = {64, 0}, .high = {128, 64}});   // Obstacles and doors there wait for its return.
```

A way over ground that is not there says `notLoaded`. It leads to the last place before the gap, `path.missing` is what to load next, and `path.rest` tells about how far it is from there. People walk that far, wait and go on when the ground has come. [The whole loop](recipes/world-in-parts.md).

## Cost

| | |
|---|---|
| A thousand people | 0.4 ms a frame on a laptop, and 0.6 ms in its browser |
| A way | 0.04 ms across a town, and 1 ms for 500 metres. Crowds spread long ones over several frames, and hundreds who go to one place share a single search |
| Ground | Half a millisecond for a square of six metres, on another thread on Windows and up to one millisecond a frame in the browser |
| An obstacle | It is part of the ground after a few frames, in one street as in a square kilometre. People avoid it until then |
| Memory | 2.5 MB for a town of 180 metres, and 5 MB as a file |
| Another body | Its own ground. A giant beside people doubles the time to build it, and a dog also makes the cells finer. Each person costs the same as before |
| Jumps | Building takes 2 to 3.5 times as long, and up to 7 times for a body that jumps 5 m across. Files are 2 to 6 times as large |
| A world in parts | 0.1 ms a frame with 200 people, and 0.8 ms at most. An overview has 1.6 MB for a square kilometre, and a third of that when the server compresses it |
| A platform | Nothing to drive it, however large it is |

[Measurements](progress.md#find-the-way).

## Limits

- **256 bodies** in one map. The smallest sets how finely the ground is measured for all, so give a mouse and a dragon a map each.
- **People walk and jump.** The map finds jumps straight away from an edge, and you place ladders as links. Birds and fish have [a part of their own](flying.md).
- **Two platforms are two places.** Whoever is on one does not make way for somebody beside it. Put a link between two carriages.
- **An overview leaves platforms out.** Load all of a ship, with `map.load(bytes, ship)`.
- **A closed house is hollow.** The floor inside is ground that nobody reaches. Put a `block` in it, add it with `walkable` set to false, or ask with `reaches`.
- **With several prices** the way is about 0.2% longer than the best one on average.
- **In a dense crowd** people squeeze past each other and may overlap by a few centimetres.
- **Call it from one thread.** Questions alone are safe from several at once.

## When it fails

Wrong settings throw where you give them. Nothing throws while you play. `map.problems()` says each thing once.

- **`is` is `none`, or an agent has `noGround`**: there is no ground within reach of the start. Draw the map. The place may be too narrow, too steep or too high.
- **`unreachable`**: there is ground, and no way to it. A door may be shut, a step may be higher than `body.step`, or its body does not fit through.
- **`notLoaded`**: the way needs ground that is not there. Load what is around `path.missing`. The map knows of it only with an overview, or if it had it once.
- **Nobody goes through a door frame**: it needs twice the radius and one `cell` more. Choose a smaller radius or `cell`.
- **Somebody stands and does not arrive**: others may block a narrow place. After two seconds it looks for a way around those who stand. If there is none, whoever weighs less than ten times as much makes way and comes back. A weight of 1000 makes way for nobody. `held` has the seconds. Send it elsewhere if they keep growing.
- **Nobody jumps somewhere**: a gap counts from edge to edge, and a block, a railing or a low ceiling may be in the way of the curve. Where walking is as fast there is no jump.
- **Nobody uses a link**: an end is further than `reach` from the ground. It is drawn in red.
- **Somebody waits in front of a ship or a lift**: the ends of the link are further apart than `gap`. It is drawn in grey until they are near.
- **The ground is upside down**: the corners of a triangle must turn to the left, seen from above.
- **A tile could not be built**: the message has its place. What was there before stays.

[Recipe](recipes/guards-and-chase.md) · [Example](../examples/toy-town/README.md) · [How this was measured](progress.md#find-the-way) · [How it works](engineering/how-it-works.md#find-the-way)
