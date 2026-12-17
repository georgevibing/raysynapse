# Blue Meridian

The [18-second flight](meridian.mjs) leaves a rocky shoreline, rises over drifting ice and follows the lights of an observation station back to the inlet. Watch the red mast beacon break into ripples on the return leg. A wider vertical field of view keeps the ringed planet in the shot on portrait screens.

The [WebGPU shader](meridian.wgsl) marches a height field for the coast and a separate field for the ice floes. It intersects the station, planet and rings analytically. A second ray traces the mountains, lights and aurora reflected in the water. Samples along the view ray place two moving layers of mist between the ridges.

The water uses a flat surface with moving normals. The floes bob independently and have no collision simulation. Reflections omit the floes, stars and detailed shadows. The terrain trace stops at 390 scene units. Fine rock edges, lights and reflections can shimmer in motion, particularly at low resolutions. Press **R** to return to the route after flying outside the fjord.

The shader and camera are original to this example and covered by the [repository license](../../LICENSE). A GPT Image study guided the composition. All geometry, textures and lighting in the player come from code.
