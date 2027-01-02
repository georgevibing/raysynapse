# A character that falls

A hero who is hit flinches and goes on. One who loses the fight lets go, tumbles down the stairs, lies still and gets up again where they fell. It works with the animated models that you have. How far each knee and elbow bends comes from your own clips. It is part of the physics module.

## Use it

Add [physics](physics.md#use-it). Then make the parts of a model once, and a ragdoll for each character:

```cpp
#include <raysynapse/physics/ragdoll.hpp>
using namespace raysynapse::physics;

const auto parts = partsOf(*stage.rig(model), stage.limbs(model)); // Once for a model.
Ragdoll doll(world, *stage.rig(model), parts, stage.where(object), {.mass = 80});
doll.animation().play(walk);                                       // In place of stage.player(object).
```

Once a frame, in this order:

```cpp
world.update(seconds);
doll.place(where);       // Where the character stands.
doll.update(seconds);
doll.show(stage, object);
stage.update(seconds);
```

While it plays its clips, its limbs are bodies too. A ray finds the arm that it hits, and `doll.part(body)` says which one that is. [The recipe](recipes/fall-and-rise.md) is a whole character in 45 lines.

### Let it fall

`doll.limp()` lets go. `doll.limp(.4f)` falls with some life in it: the arms still follow the clip and tire within two seconds. `doll.push(impulse)` throws all of it.

### Let it flinch

```cpp
if (const auto hit = world.ray(from, way); hit && doll.part(hit->body) >= 0)
    doll.hit(hit->body, glm::normalize(way) * 8.f, hit->at);
```

The limb takes the whole impulse, and the joints pass it on. A rifle bullet has about 8 newton seconds, a punch about 30. The limb and what hangs with it give way and find back within half a second. The legs go on walking.

### Get up again

```cpp
if (doll.rested()) {
    doll.animation().play(doll.faceUp() > 0 ? fromBack : fromFront, false);
    hero.place(doll.rise().at);
}
```

`rise` turns the character so that the first pose of the clip lies as the ragdoll does, and glides into it. It returns where to stand.

### Save it

`doll.save()` and `doll.load(bytes)` go with a [save of the world](physics-saves.md#take-ragdolls-with-you).

### Use it with other modules

- **A walking character.** Give `.owner = hero.body()`, so the limbs pass through their own [character](walking.md).
- **An [animation graph](animation-graph.md).** Call `animator.apply(doll.animation())` before `doll.update`.
- **Another idea of the limits.** `parts` is a plain list. Change the angles, the radius or the share of the weight before you use it.

## Cost

Fifty that fall at once take about 1.2 ms a step on one core, and 1.4 ms in a browser. Fifty that play their clips take 0.1 ms. With `.touchable = false` a character costs nothing until it falls. Nothing on the graphics card.

## Limits

- **At most 15 limbs.** Fingers and faces follow the hand and the head.
- **One scale for all axes**, and no mirrored models.
- **It does not keep its balance.** It flinches or it falls. Steps that catch a fall need clips.
- **Clips that get up are yours.** Without one, `rise` glides into any pose that you play.
- **The same fall twice** needs the same computer. Clips round their numbers a little differently on Windows and in a browser.

## When it fails

- **A ragdoll needs an animated model and its limbs.** The model has no joints, or `limbs` came from another model.
- **The transform of a ragdoll needs the same scale on all axes.** The object is stretched or mirrored. Scale it evenly.
- **It explodes when it lets go.** Its limbs start inside a wall or the ground. Lift it a little, or check the size of the parts with `world.draw`.
- **A joint bends too far.** Its clips do so, or its name says nothing. Set `swing`, `aside` and `twist` of that part.
- **The feet lag behind.** `doll.update` runs before `world.update`. Keep the order above.

[Recipe](recipes/fall-and-rise.md) · [Example](../examples/physics-yard/README.md) · [How this was measured](progress.md#add-ragdolls-and-vehicles) · [How it works](engineering/how-it-works.md#ragdolls)
