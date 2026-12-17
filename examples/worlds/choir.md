# The Drowned Choir

Follow the waterline through a flooded cathedral. The 18-second [camera path](choir.mjs) crosses the nave, rises past the hanging lamps and returns to its starting point. Watch the broken stonework pass in front of the side aisles and the sunlit ripples move across the submerged paving.

## How the scene works

The [WGSL pass](choir.wgsl) marches rays through a distance field in metres. Folded coordinates repeat the bays. Separate profiles form the pointed arches, ribs, bundled piers, bronze lanterns and rose window. Layered noise varies the limestone, creeping plants and wet edges.

A second ray follows the reflection from the rippled water. Refraction offsets the submerged tiles and a moving cell pattern approximates caustics. The shader integrates shafts of light along each visible ray and places drifting dust in world space. The camera, flames, water and dust share the same loop period.

## Limits and provenance

Stay above the water and inside the nave for free flight. The scene has no collision detection. Thin details can shimmer at grazing angles or low resolution. The shader uses a bounded trace, local shading and an artistic lighting model. Water motion and caustics are procedural approximations.

The geometry, materials and animation are original code under the repository's [MIT license](../../LICENSE). An AI-generated concept study guided the composition. The renderer uses no concept image, external models, texture files or prerecorded footage.
