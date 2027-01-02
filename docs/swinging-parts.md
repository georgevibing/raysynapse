# Hair and straps that swing

Let a ponytail, ears, a tail, a strap or earrings swing behind a character. Name the joint where the part starts and it follows the body, hangs, streams behind a runner and stays out of the body. It works on top of every clip.

## Turn it on

The part needs joints of its own, each below the one before it. Three to six are enough for a ponytail.

```cpp
stage.swing(hero, {{.joint = "hair.1"}, {.joint = "strap", .stiffness = 1.5f}});
```

Call it once after `spawn`. Every `stage.update(seconds)` moves the parts. In [TypeScript](typescript.md) it is `hero.swing([{ joint: 'hair.1' }, { joint: 'strap', stiffness: 1.5 }])`.

| Setting | What it does | At first |
| --- | --- | --- |
| `stiffness` | Pulls back to the modelled shape, in times the weight of the part. 0 hangs freely, 5 hardly moves | 0.6 |
| `drag` | How fast a swing dies down, from 0 to 1 | 0.12 |
| `gravity` | 1 is as on earth, 0 floats | 1 |
| `radius` | Metres that it keeps from the body. About half the thickness of the part | 0.015 |
| `limit` | The most each joint bends, in radians | No limit |
| `collides` | Stays out of the body | Yes |

At rest the part stands as it was modelled. Clips may move it too: the swing is added to them.

Where a joint has several below it, each of them goes on as a part of its own. So one name is enough for a skirt of straps or a head full of dreadlocks.

### Avatars that bring their own

A [`.vrm` avatar](import-support.md) says itself what swings and what it stays out of. Ask for it without a list:

```cpp
stage.swing(avatar);
```

### Wind and jumps

```cpp
auto* swing = stage.swing(hero);
swing->wind({2 + std::sin(time * 3), 0, 0}); // Metres a second. Vary it for gusts.
swing->air(0);                               // No air, as on the moon: no wind and no drag. At first 1.6.
```

In TypeScript these are `hero.swing().wind` and `hero.swing().air`. A copy that you [teleport](stage.md) takes its hair along without a whip. Every other move counts as motion, at any speed. `swing->rest()` forgets all motion by hand, for example at a cut.

### Bodies of your own

`stage.swing(hero, parts)` fits capsules to the body by itself. To choose them, fill an `animation::SwingSetup` with bodies and chains and give that to `swing`. Without a stage, make an `animation::Swing` and call `apply` after the clip and before the skin.

## Cost

- **Processor.** About a microsecond for each joint that swings. It allocates nothing after the first call.
- **The first copy of a model** takes some milliseconds longer, because the body is measured. Its other copies share that. `.collides = false` on every part leaves it out.
- **Graphics card.** Nothing. The joints are part of the pose.

## Limits

- **It follows and does not push.** Hair moves with the body and stays out of it. It does not push the body, a wall or other hair.
- **It is not cloth.** Capes, skirts and coats need cloth, which is on the [roadmap](roadmap.md).
- **The body is made of capsules.** A long strand can touch a nose or a shoulder pad that stands out of them. Raise `radius`.
- **Both back ends draw the same swing.** The work is done on the processor and there is no fallback.

## When it fails

- **`swing` throws and names the joints there are.** No joint has this name. In Blender the bones have it, not the mesh.
- **The part stands still.** Its joints have no weight on the mesh, or the first joint has nothing below it. The last joint of a part marks its end and does not bend.
- **It trembles or stands off the body.** It starts inside a capsule. Lower `radius` or set `.collides = false`.
- **It whips when the character appears elsewhere.** The copy was moved and not [teleported](stage.md). Teleport it, or call `rest()`.
- **It hangs like a rope.** Raise `stiffness`. For short, stiff hair use 2 to 4. Above about 1500 times the length of a joint in metres, divided by the number of joints, more changes little: 18 for five joints of 6 cm. Fewer, longer joints hold stiffer.
- **`Stage::swing` returns null.** The model has no joints. [Keep its skeleton](faces.md#models-that-work-at-once).

How it works inside is in the [engineering record](engineering/how-it-works.md#hair-and-straps-that-swing).
