# Heliopause

An eclipse gate stands above a desert basin. The [18-second camera move](heliopause.mjs) crosses the lip of a sandstone ledge. Watch the foreground needles pass in front of the service galleries while the sun tracks through the opening. The framing shifts toward the center on narrow screens.

The [WebGPU shader](heliopause.wgsl) traces concentric metal profiles, tapered needles and a layered terrain height field. Each orbit advances the 24 ribs by one segment. Wind ripples, exposed rock, oxidized bronze and cloud density all come from procedural noise. The shader integrates suspended dust along the view ray up to the nearest surface.

The basin has a 280 m tracing limit. The gate casts a soft annular shadow. Metal reflections, the solar flare and the glow around the aperture use approximations. The example has no collision detection or temporal antialiasing. Fine details can shimmer during flight, especially at low resolution.

The scene and camera are original to this example and covered by the [repository license](../../LICENSE). An original AI-generated concept study guided the composition. The player builds the scene entirely from code and loads no artwork, meshes or textures.
