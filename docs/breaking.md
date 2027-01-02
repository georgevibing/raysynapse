# Things that break

A ball knocks a hole into a wall and flies on. A vase shatters, a car takes a fence with it, and a roof comes down when its pillar is gone. You cut the model into pieces once, in Blender for example. The game breaks it where it was hit, the same on Windows and in the browser.

## Use it

Add [physics](physics.md#use-it). Then cut the model, and give the pieces to the physics.

### From a level

In Blender, cut a copy of the model into pieces that fit together, with the Cell Fracture extension or by hand. Make the pieces children of the whole model, and give that one the custom property `breaks`:

| Property | Value |
|---|---|
| `breaks` | The blow that breaks one joint, in newton seconds. 10 kg at 5 m/s make 50 |
| `mass` | Kilograms of all pieces. Then it falls, like a vase. Without it, it stands, like a wall |
| `shatters` | `true` for glass: one such blow breaks all of it |
| `carries` | Kilograms that may hang on one joint before it breaks by itself. Without it, any weight |
| `life` | Seconds until loose pieces go |
| `tap` | The part of `breaks` up to which a blow does nothing, from 0 to 1. Without it, 0.15 |
| `rubble` | The [layer](physics.md#say-what-touches-what) of loose pieces |
| `held` | On a piece: `true` fixes it to the world |

`material` and `layer` work as for [every node](physics.md#make-a-level-solid). Then the level does the rest:

```cpp
#include <raysynapse/physics/stage.hpp>
using namespace raysynapse::physics;

Breakables things(world);
Shards pictures(things, stage);

LevelBodies solid(level.file(), world, {.things = &things});
solid.make();
solid.add(world);
solid.follow(pictures, level);
```

Once a frame, in this order:

```cpp
world.update(seconds);
things.update(seconds);
pictures.show();
stage.update(seconds);
```

The whole model is shown until it breaks. Then its pieces take its place.

### Without a level

Find out once how the pieces of a model hold together, and use it for every copy:

```cpp
const Cracks cracks(piecesOf(stage, objects, at)); // Objects that stand where they belong.
const auto wall = things.add(cracks, {.strength = 50}, {.at = at.at, .turn = at.turn, .motion = Motion::still});
pictures.add(wall, objects, whole);
```

Without a stage, include `breakable.hpp`, make each `Piece` from a shape and a pose, and draw it at `things.where(wall, piece)`.

### Shoot it and blow it up

What moves breaks things by itself when it hits them. For bullets and bombs, call these in place of `world.push` and `world.blast`. They push everything else too:

```cpp
if (const auto hit = world.ray(from, way))
    things.hit(hit->body, glm::normalize(way) * 40.f, hit->at);
things.blast(bomb, 6, 800); // Within 6 metres, 800 newton seconds on a square metre in the middle.
```

The pieces get the whole impulse of a `hit`, less what breaks the joints.

A blow below 15% of `strength` does no damage, so steps never wear out a floor. `BreakSettings::tap` changes that part. With 0 all blows add up.

### Hear and see it

```cpp
for (const auto& one : things.broke()) {
    play(crash(one.material), one.at, one.impulse);
    dust(one.at, one.pieces);
}
```

### Clear away

At most 500 loose pieces lie around. Then the oldest shrink and go. `Breakables things(world, 200)` changes the number.

### Save it

`things.save()` goes with a [save of the world](physics-saves.md). Load both with one call, in place of `world.load`:

```cpp
const auto save = world.save();
const auto broken = things.save();
things.load(save, broken);
```

## Cost

Nothing while it is whole: a wall of 1,000 pieces is one body and one object. A hit that breaks 24 pieces out of it takes 0.1 ms, and 0.3 ms in a browser. All 1,000 at once take 0.4 ms, and 1.6 ms in a browser. After that you pay for each loose piece as for any body and any object until it rests or goes.

## Limits

- **You bring the pieces.** Nothing is cut while the game runs. A piece breaks no further.
- **Pieces are wrapped by hulls.** Cut a piece with a dent into two.
- **They touch, or are at most 1 cm apart.** `Cracks(pieces, .03f)` allows more. A piece without neighbours hangs on the nearest one.
- **`carries` counts weight, not leverage.** A long arm holds as much as a short one.
- **What bends** is not here. Metal and wood break like stone.

## When it fails

- **The node Wall breaks. Give LevelRules::things the Breakables of this world.** Add it as shown above.
- **The node Wall breaks and has no pieces.** Make them its children.
- **It breaks too easily, or never.** Print `impulse` of `things.broke()` or of `world.contacts()`, and set the strength between the blows that should break it and those that should not.
- **It comes down by itself.** `carries` is less than what its lowest pieces hold up. Raise it.
- **It hangs in the air.** Set `carries`, or `held` on fewer pieces.
- **You see both the wall and its pieces.** Call `solid.follow(pictures, level)` before the first frame.

[Recipe](recipes/break-a-wall.md) · [Example](../examples/physics-yard/README.md) · [How this was measured](progress.md#break-things) · [How it works](engineering/how-it-works.md#things-that-break)
