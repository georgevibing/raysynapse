# See under roofs

Keep a character in sight when they walk under a roof or behind a wall. A soft round hole opens in what hides them and closes again behind them. It moves with them, so nothing pops in or out. The roof keeps its shadow, so the ground below does not light up.

## Turn it on

**Holes are off by default** because only you know what may open. In `raster.hpp`, after the line that starts with `fx.finish =` in `frame`, add `fx.cutaways[0] = {.position = player + glm::vec3(0, 1, 0), .radius = 2};`. In `main.cpp`, at the end of the constructor and of `reload`, add `for (const auto i : world->level->having("pushable")) (void)world->stage.cutaway(world->level->object(i), true);`. Walk past a crate until it stands between the player and the camera: it opens. In a level of your own, give each roof and wall a custom property such as `opens` in Blender and use that name.

### In your own loop

There is nothing to reserve and nothing to stage. Give the place that has to stay in sight in every frame.

```cpp
engine::gpu::Effects fx;
fx.cutaways[0] = {.position = hero + glm::vec3(0, 1, 0), .radius = 2.5f}; // The middle of the body, in metres.
```

Then say what may open. With [Stage](stage.md):

```cpp
stage.cutaway(roof, true); // Once, when the roof is placed.
```

Without Stage, set `style.cutaway = true` for its draws in the `configure` of your draw policy. Leave the mark in place: each change of it draws the shadows of that object again.

### Choose what opens

Mark roofs, awnings, high walls, tree tops and beams. Leave out the ground, and landmarks that should stay whole. For those an [outline](outlines.md) can show the character instead. Four holes can be open at once, for a party or a target.

| Field | What it does |
|---|---|
| `position` | What stays in sight |
| `radius` | Metres around it that stay in sight. Take 2 to 3 for one character, so that whoever stands beside them shows too. 0 closes the hole |
| `softness` | The share of the radius over which the edge fades, 0.01 to 1. The default is 0.5 |
| `margin` | How far in front of `position` something must stand to open, in metres. The default is 0.5 |
| `strength` | How much goes in the middle, 0 to 1. Below 1 a veil of the roof stays |

A hole needs no timer. It depends on where the character and the camera are, so it slides in from the edge of a roof as they walk below it. For a cut to another camera there is nothing to reset.

## Cost

Marked objects draw with an alpha test while a hole is open, and the ones in front of a place work out a distance for each pixel. What the hole uncovers is drawn as if the roof were not there. Without a hole nothing changes. It takes no memory. [Measured times](progress.md#see-under-roofs).

## Limits

- **The edge is made of fine dots.** [Temporal reconstruction](lighting-motion.md) blends them into an even fade. Without it the dots can be seen up close, also with four samples.
- **Light and mirrors ignore the hole.** Shadows, baked and bounced light and mirrored floors all see the whole roof. A dark room stays dark, so bring a lamp for the character. See [light layers](many-lights.md#light-only-chosen-objects).
- **The inside of a closed shape shows** where a hole cuts through a thick wall. Mark thin things, or give the wall a dark inside.
- **Picking still hits the roof.** Leave marked objects out of your ray test, or test them last.
- **Not with ray tracing, and not in the forward `Device`.** They draw the roof whole. There is no fallback to choose: the same programs run on Windows and in the browser.

## When it fails

- **`Effects::cutaways needs a finite position…`** One of the four entries is out of range. The message lists the limits.
- **Nothing opens.** The object is not marked, `radius` is 0, or it stands less than `margin` in front of the place.
- **The ground opens too.** It is marked. Mark roofs and walls only.
- **The edge of a low roof is cut where the character stands beside it.** Raise `margin`, or give `position` a point nearer to the head.
