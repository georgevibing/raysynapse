# Heliopause

[Enter the basin](https://georgevibing.github.io/raysynapse/?world=heliopause). Move the timeline to pause. Press **Space** to play from that point.

| Time | What to look for |
| --- | --- |
| 0–4 s | The camera skims a sandstone ledge. Watch the bronze drive turn behind the rock needles. |
| 5–7 s | The locking bars slide inward. A dark star forms inside the aperture and the basin falls into shadow. |
| 8–10 s | Watch the near edge of the glowing disc cross the dark core. The far edge bends around it. |
| 10.9–14 s | A bright flare fills the gate. The pressure wave lifts dust over the dunes, then fades as the camera pulls back. |

The sequence includes a bright flash. Pause and move directly to 15 seconds to skip it. Press **R** to return to the opening view. Backtick switches between the guided route and free flight. There is no collision detection.

## Inspect the machinery

At each foot, cables hang between five lifting jacks. Fly down to see the tie rods, stepped mounts and broken basalt at the edge of the sand.

Pause at 6 seconds, enter free flight and approach the left edge. Look along the side of the drive to see the gaps between cooling fins, rails and clamps. The [shader](heliopause.wgsl) traces these parts as solid profiles. The [machinery generator](foundry.mjs) builds solid bearings, return pipes, radiators, truss members and collars for the rock needles. Each drive sector repeats around the main shaft. Rivet shading, oxidation, louvres and fine scratches complete the surfaces. The main rotor advances five of its 24 sections in 18 seconds. The inner vanes turn the other way.

For a separate close-up, import `shot` from [heliopause.mjs](heliopause.mjs) and pass a pose as the second argument to the [world renderer](render.mjs). This example assumes `flight` is the result of `await createWorld(canvas, "heliopause")`.

```js
const t = 4;
flight.draw(t, shot(t, canvas.width / canvas.height, "clutch"));
```

Use `"clutch"` from 2.8 to 5.4 seconds or `"dune"` from 0 to 2.6 seconds for a low pass over the sand. Omit the pose to restore the looping route. [Rebuild the site](../../website/README.md) after editing a shot.

## How the eclipse works

The scene computes the near and far images of an accretion disc from each view ray. The bending, colour shift, sky reflections and metal highlights are artistic approximations. The flare and the expanding dust front share one clock, so scrubbing also moves the airborne sand. Ray tracing stops at 280 metres. Fine seams and thin highlights can shimmer at low resolution.

An original AI-generated concept study guided the composition. The player builds the scene from code and loads no external artwork, models or textures. The scene and camera use the [repository license](../../LICENSE).
