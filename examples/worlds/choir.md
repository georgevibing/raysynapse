# The Drowned Choir

[Enter the flooded cathedral](https://georgevibing.github.io/raysynapse/?world=choir). The 18-second [camera path](choir.mjs) starts at the waterline and rises past the lamps.

| Time | What to watch |
| --- | --- |
| 0–5 s | Light from the rose window and side aisles breaks up in the water. |
| 5–9 s | The mist lifts and the rose dims. A bronze orrery rises below the organ. Three rings open around a turning ocean planet. |
| 9–12 s | Gold shafts fan out from the planet and a blue wave crosses the pool and pillars. |
| 12–18 s | The rings fold, sink and leave a wake. The camera returns to the waterline. |

Pause near 8 seconds with **Space** and enter free flight with **backtick**. Move closer with **W**. Strafe with **A** or **D** to see how far the clockwork stands off the rim. Look between two blue stones, then resume time to watch the gear teeth turn in opposite directions. Press **R** to return to the opening view.

For recording, the camera module also exports `shot(seconds, aspect, variant)`. Pass its result as the second argument to `draw`. Use variant 1 for the instrument at 7–11 seconds and variant 2 for a low view across the water. Omit the pose to restore the guided route.

## How the scene works

The [WGSL pass](choir.wgsl) marches rays through a distance field in metres. Folded coordinates repeat the bays. Separate profiles form the pointed arches, fluted piers, bronze lanterns, organ pipes and tracery. Layered noise varies the limestone, leaves, leaded glass and wet stone.

Each ring rotates around a local axle on the previous ring. The outer calendar repeats twelve settings with faceted stones, curved claws and paired 12- and 8-tooth wheels. The gears turn at a fixed ratio. The code models the visible parts and drives them by time without simulating mechanical contact. Only rays crossing the instrument’s bounding sphere need to trace the mechanism.

The same distance fields form the openings in the lamp hoods, the carved stones in the flood and the small pointed windows below the side arches. A second ray follows the reflection from the rippled water. Refraction offsets the submerged tiles and a moving cell pattern approximates caustics. The same clock drives the moving light, the crest in the water and its reflection.

## Limits and provenance

Stay above the water and inside the nave for free flight. The scene has no collision detection. Thin details can shimmer at grazing angles or low resolution. The shader uses a bounded trace, local shading and an artistic lighting model. Water motion and caustics are procedural approximations.

The geometry, materials and animation are original code under the repository's [MIT license](../../LICENSE). An AI-generated concept study guided the composition. The renderer uses no concept image, external models, texture files or prerecorded footage.
