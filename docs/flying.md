# Fly and swim

Birds, drones and fish find a short way through the air or the water of your level, over roofs, under bridges and through windows. Hundreds fly at once and around each other. What you build or shut in the level is in their way too. The same run gives the same result on Windows and in the browser.

## Use it

This is part of `RaySynapse::navigation`. You need [a map with your level](navigation.md#use-it). Then say where there is air, and how large a flyer is:

```cpp
#include <raysynapse/navigation/flock.hpp>
using namespace raysynapse::navigation;

Volume air(map, {.radius = .4f, .rooms = {{.low = {0, 0, 0}, .high = {200, 60, 200}}}});
map.finish();                       // Builds the ground and the air.

Flock flock(air);
const auto bird = flock.add({.at = nest, .speed = 8, .tag = 3});
flock.go(bird, tree);

map.update();                       // Once a frame, in this order.
flock.update(seconds);
for (const Flyer& flyer : flock.flyers())
    draw(flyer.tag, flyer.at, flyer.facing, flyer.velocity);
```

The radius is that of a ball around the whole body, and `at` is its middle. A flock takes the same calls as a crowd: `go` for one or for a group, `follow`, `stop`, `place` and `change`. `flyer.doing` and `flyer.why` say how it goes. A frame may last up to a second. [Birds over a town](recipes/birds-over-a-town.md) is complete.

### Ask for a way

```cpp
if (const Route route = air.path(from, to)) follow(route.corners); // The way, now.
if (air.reaches(from, to)) …                                       // Much cheaper, without the way.
if (!air.line(eye, prey).wall) …                                   // Straight on, with room for the whole body.
const auto place = air.random(roll, nest, 30);                     // Somewhere within 30 metres with a way to it.
```

`find` and `take` do the same over several frames, as on the ground. Also there: `nearest` for the next free place and `slide` to move as far as walls allow.

### Swim

Water is a room whose top is the surface. Make a volume of its own for it, so that no fish leaves the lake and no bird dives into it:

```cpp
Volume water(map, {.radius = .3f, .rooms = {{.low = {40, -6, 40}, .high = {90, 0, 90}}}});
```

A river with a bend is several rooms that touch. How a body floats is [another part](floating.md).

### Change the world

There is nothing to do. `map.block`, `map.door`, `map.add` and `map.remove` count in the air as they do on the ground. A shut door is shut for all who fly. Whoever has its way cut off looks for another one.

### Land on something, or follow a ship

`flock.go(bird, mast, {.on = ship})` takes a goal on a platform, and the bird stays with it. For a landing, let it fly to a place just above the ground and play your animation from there.

### Move the bodies yourself

Add the player's dragon with `.driven = true`, move it as you like, and say where it is with `flock.moved(member, at, velocity)`. The others make way. `flyer.wanted` is where it would go by itself.

### Save it, or build it before the game ships

`flock.save()` and `restore` belong into [a saved game](saving.md). `air.bake()` gives the finished air for a file. Make the volume with `.built = false` in the game, and `air.load()` brings it at once. `air.stream` and `air.unload` keep only what is around the player, as [with the ground](navigation.md#load-a-large-world-in-parts).

### See what they see

`air.draw(lines, eye)` shows what is in the way for the middle of a body, and `flock.draw(lines, eye)` where everybody goes.

## Cost

| | |
|---|---|
| Five hundred birds | 0.3 ms a frame on a laptop, and 0.4 ms in its browser, with their searches |
| A way | 0.3 ms through a town of 176 metres, and 2 ms for one in a hundred. `find` and flocks spread long ones over several frames |
| Air | 0.3 s for that town, and 0.6 s in the browser. From a file it takes 5 ms |
| Memory | 4 MB for the town, and as much as a file. Open air costs next to nothing. Half the `cell` takes four to five times as much |
| A door or a house that changes | Under half a millisecond for a door. A house takes about 1 ms in each of the next frames, and up to 6 ms in the browser |
| In the browser | 51 kB more to download for every page with pathfinding |

A map without a volume pays nothing for this. [Measurements](progress.md#fly-and-swim).

## Limits

- **A body is a ball.** A plane with wide wings needs a large radius, and does not tilt to fit through a gap.
- **Everybody can hover.** Curves follow from `acceleration`. A jet that cannot fly slowly needs its own steering along `route.corners`.
- **One size for each volume.** Smaller flyers can use it too, but take only the gaps of the large one. Give a fly and a dragon a volume each.
- **Gaps have to be wider** than the body. Two radii and four cells always do, and two cells are enough where a gap lies along x, y or z. A cell is half the radius unless you set `cell`.
- **Ways are about 0.2% longer** than the shortest one on average, and up to 4% in places.
- **Platforms are not in the way.** A flyer goes through a ship that moves, unless you `block` it where it lies.
- **Kinds of ground, prices, keys and links** are for those who walk.
- **People and flyers** do not make way for each other.
- **Hundreds that set out at once** get the first stretch of their way within a second, and the rest while they fly. That makes a way about 1% longer.
- **A tunnel for one** can stay blocked for half a minute when two crowds meet in it. Make it wider, or send one side later.
- **Call it from one thread.** Questions alone are safe from several at once.

## When it fails

Wrong settings throw where you give them, with the name of the setting. Nothing throws while you play. `map.problems()` says what else went wrong.

- **`is` is `none`, or a flyer has `noGround`**: the place is in a wall, too near to one or outside of all rooms. Draw the volume. `air.nearest` has the next free place. A flyer that something is put on finds the way out by itself.
- **`unreachable`**: a door may be shut, or the gap is too narrow. Choose a smaller radius or a smaller `cell`.
- **`notLoaded`**: load the part of the volume that is missing. Whoever is in a part that you unload waits there.
- **`load` refuses cubes**: `Report::refused` says why. Bake again after you change the rooms, the radius or the `cell`.
- **`problems` names separate pieces of free space**: a small part of the level has hundreds of holes that do not touch, and the smallest count as solid. Set a smaller `cell`, or fill what nobody can reach.
- **The rooms take too many cubes**: they are very large for such small cells. Leave out the sky where nobody flies, or set a larger `cell`.
- **Somebody hovers and does not arrive**: others rest in a narrow place. After three seconds it pushes them aside, unless they weigh four times as much. `held` has the seconds.

[Recipe](recipes/birds-over-a-town.md) · [How this was measured](progress.md#fly-and-swim) · [How it works](engineering/how-it-works.md#fly-and-swim)
