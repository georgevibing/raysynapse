# Shade under characters

Characters in the shadow of a building, in a street whose light is baked or in a room lit by a glowing ceiling can look as if they float. Body shade gives each one a soft shadow on the ground, on walls and on each other. It follows every step without a shadow map.

## Turn it on

**Body shade is off by default** because it costs time for every character near the camera. Nothing in `raster.hpp` or CMakeLists.txt changes. In `main.cpp` of the [starter](../examples/starter/README.md), add `(void)world->stage.fitBodyShade(world->models.front().model);` at the end of the constructor and of `reload`. In `draw`, after `stage.sync`, add `pipeline->setBodyShade(world->stage.bodyShade(shot.eye));`. Remove that line to stop.

### Use your own loop

With [Stage](stage.md), wrap the model once after loading it and pass its copies to the renderer each frame.

```cpp
stage.fitBodyShade(robot);                       // Once, after load.

stage.update(seconds);                           // Every frame.
pipeline.setBodyShade(stage.bodyShade(view.camera.eye));
```

`fitBodyShade` wraps the mesh in up to 15 capsules that follow its joints, clothes included. It works with any skeleton. A simple shape needs fewer: `stage.fitBodyShade(robot, 6)`. Call it again when a reload replaces the model. `bodyShade` returns the visible copies within 40 metres, nearest first.

To see it, stand in the shadow of a house and look at your character's feet. In [District](../examples/district/README.md), set `DISTRICT=shade` on Windows or open `?district=shade` in the browser.

### Use characters without Stage

Fit the limbs of a rig and add the capsules of each posed character.

```cpp
#include <raysynapse/animation/limbs.hpp>

const auto limbs = raysynapse::animation::fitLimbs(rig, triangles); // Once. Throws for a bad rig.

capsules.clear();                                               // Every frame.
for (std::uint32_t i = 0; i < people.size(); ++i)
    raysynapse::animation::appendCapsules(limbs, people[i].player, people[i].place, i, capsules);
pipeline.setBodyShade(capsules);
```

A car or a crate has no joints. Fill `raysynapse::render::shade::Capsule` yourself with two ends, a radius and a body number, in world metres. Equal ends make a ball. An empty list turns the effect off.

### Controls

Pass these as the second argument of `setBodyShade`.

| Field | Default | What to change |
| --- | --- | --- |
| `ambient` | 1 | Strength on light from all around, 0 to 1 |
| `lamps` | 1 | Strength on lamps without a shadow of their own, 0 to 1. Use 0 to save time under many lamps |
| `softness` | 0.12 | Width of a lamp's soft edge for each metre behind the body, 0.001 to 1 |
| `reach` | 4 m | Distance from the body where the shade has faded out, 0.1 to 100 |
| `self` | 0.5 | Share of `ambient` that a body keeps on its own skin and clothes, 0 to 1. Lower it when an arm stains a wide coat |

### What it darkens

Ambient and environment light, [baked bounce](baked-light.md) and every lamp that has no shadow page or ray shadow. With [probes](indirect-light.md#light-a-level-with-probes), each of the four nearest glowing surfaces throws a soft shadow away from itself, as wide as the surface looks from there. `lamps` sets its strength. The sun and shadowed lamps keep their own shadows. [Ambient occlusion](ambient-occlusion.md) can stay on. Where both find the same contact, it darkens once.

## Cost

You pay for the pixels near a character. More limbs, more lamps on the same spot and characters that fill the screen cost more. Out of view they cost almost nothing. Use a coarser [level of detail](lod.md) for people whose triangles are smaller than a pixel, because each of those triangles repeats the work. Glowing surfaces in probe light add about as much as a lamp with a wide edge. It adds no shader variant, texture or shadow map. The [measured times](engineering/how-it-works.md#shade-under-characters) are in the engineering record.

## Limits

- **At most 64 bodies of 16 capsules in a frame.** Leave out the ones far from the camera, as `Stage::bodyShade` does.
- **It is soft.** Fingers and a sword leave no outline. Give the lamp that matters a [shadow of its own](many-lights.md).
- **Fog** does not get darker behind a body.
- **A glowing surface behind a wall still counts.** Next to a bright room, the shadow of a character is a little lighter.
- **Photometric `Pipeline` only.** It works the same on Windows and in the browser, so there is no fallback to choose. The forward `Device` draws without it.

## When it fails

- **`Body shade requires the photometric pipeline`.** Set `Quality::photometric = true` when you create the pipeline.
- **`Body shade holds at most 64 bodies`** or **`has more than 16 capsules in a row`.** Shorten the list. The last accepted list stays active.
- **`Body shade capsule ... needs finite ends and a radius`.** The number is its place in your list. Check the pose or the scale of that character.
- **`Fitting capsules needs ...`.** The rig has no skinned vertices, or the triangles belong to another mesh.
- **`Fit 1 to 16 capsules to a rig`.** Choose a count in that range.
- **`Body shade and the local light grid exceed 4 MiB`.** Raise `render::lights::Options::tileSize`.
- **Nothing changes.** `fitBodyShade` returned false because the model has no skeleton, or the character stands in full sunlight. The sun already has a shadow.
