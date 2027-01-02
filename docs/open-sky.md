# A sky with weather

Sun, moon, stars, clouds, storms and lightning that you state as numbers. The sky lights your level, casts the shadows of its clouds and fades the distance, at every hour, from the ground up to the air above the clouds. No file to load.

## Turn it on

**The open sky is off** because it replaces the sun and the sky light of your level. Add `raysynapse_stage_open_sky(game)` to CMakeLists.txt. In `raster.hpp` add `q.openSky = true;` after `q.shaders = looks::shaders;` in `prepared`. In `effects` add `fx.openSky.tier = raysynapse::render::SkyTier::low;` before `return fx;`, or `medium` or `high` for a faster card. Set the tier to `off` to return to your own light.

This gives a clear day. Keep one `OpenSky`, change it and copy it into the effects of each frame.

```cmake
raysynapse_stage_pipeline(my_game)
raysynapse_stage_photometric(my_game)
raysynapse_stage_open_sky(my_game)
```

```cpp
#include <raysynapse/device/pipeline.hpp>

namespace render = raysynapse::render;

raysynapse::gpu::Quality q{.photometric = true};
q.openSky = true;
raysynapse::gpu::Pipeline pipeline(scene, config, q);

render::OpenSky sky;
sky.tier = render::SkyTier::medium;
sky.clouds.cover = .35f;       // A third of the ground has a cloud above it.
sky.highClouds.cirrus = .4f;   // Feathers of ice, far above them.

// Each frame, `step` seconds after the last:
sky.time += step;              // Clouds change their shape with it.
sky.driftX += sky.clouds.wind.x * step;
sky.driftZ += sky.clouds.wind.y * step;
raysynapse::gpu::Effects fx;
fx.openSky = sky;
pipeline.draw(view, light, fx);
```

The sky sets `Lighting::direction` and `Lighting::radiance` for the picture, so yours no longer count. Read them from `pipeline.openSkyState().light`. `sky.sunlight` is the strength of the sun above the air, in the unit of your lamps. Use [automatic exposure](exposure.md) for a day that turns to night.

The first 20 to 40 frames have no clouds, so the sun shines even in rain. Draw them behind your loading screen while `pipeline.openSkyState().cloudsComing` is true. A new build's first start on Windows can take five seconds. Draw a [picture for a menu](display.md#show-a-live-view-in-the-hud) again until then.

### Set the hour

Point `sky.sun` and `sky.moon` yourself, or let a place and a date do it.

```cpp
const render::SkyPlace alps{.latitude = 47, .longitude = 8, .north = {0, 0, -1}};
render::placeSky(sky, alps, {.year = 2026, .month = 6, .day = 21, .hour = 17.5}); // Universal time.
```

Sun, moon, its phase and the stars then stand where they do on earth. The moon takes over the shadows once the sun is down. Raise `sky.moonlight` when players must see at night.

### Choose the clouds

| For | Set |
|---|---|
| Small clouds of a fine day | `clouds.cover = .3f`, `clouds.thickness = 400` |
| White towers | `clouds.cover = .3f`, `clouds.thickness = 4000` |
| A grey lid | `clouds.cover = 1`, `clouds.heaps = 0`, `clouds.thickness = 500` |
| Feathers of ice | `highClouds.cirrus = .5f` |
| Small lumps in rows | `highClouds.ripples = .6f`, `highClouds.rows = .6f` |
| A ring around the sun | `highClouds.veil = .3f`, `highClouds.crystals = .6f` |
| A red evening | `highClouds.ripples = .7f`, `highClouds.ripplesHeight = 8000`, the sun 1 to 4 degrees below the horizon |
| A hazy or a very clear day | `air.visibility = 15000` or `150000` |
| Mist that glows far around the sun | `air.hazeSize = 4`. At .4, dry air, the glow stays close to the sun |

Heights are metres above `air.seaLevel`. When you change a number in `clouds`, the sky goes over to it in about four seconds. `highClouds` follow at once, so change them slowly. Another `clouds.seed` gives another sky. The [header](../raysynapse/render/open-sky.hpp) lists every field with unit and range.

### Give it your own look

`sky.look` bends the sky to your taste, and the light on your level, reflections, fog and distance follow. Every number at 1, every colour at white and `nightVision` at 0 is the real sky.

| For | Set |
|---|---|
| Stronger or paler colours | `look.saturation`, or `look.dusk` around sunset alone |
| A bright band along the horizon | `look.horizonGlow = 2` |
| A deep blue night | `look.nightVision = .8f`, `look.nightColor = {.4f, 1, 1.45f}` |
| A night without a moon that players can see in | `look.nightLight = 3`, `look.galaxy = 3` |
| Stars that stand still | `look.twinkle = 0` |
| A carpet of small stars, or only the bright ones | `look.faintStars = 3`, or 0 |
| Larger stars, more colour in them, a wider glow around the bright ones | `look.starSize`, `look.starColor`, `look.starGlow` |
| A milky way as in a long exposure | `look.galaxy = 5`, `look.galaxyContrast = 1.3` for darker dust, `look.galaxyColor`, `look.nebulae` for its red gas |
| A shooting star now and then | `sky.shootingStars = 30`, how many fall in an hour |
| A wide glow around the sun, or a tight one | `look.aureole` above or below 1 |
| A sun like an even disc, or like a ball | `look.sunEdge = 0`, or 2 |
| Distance in another colour, or farther away | `look.airTint`, `look.airReach = 2` |
| Clouds in another colour | `look.cloudColor` for the light of the sun in them, `look.cloudShade` for the dark side |
| Flat clouds or dramatic ones | `look.cloudContrast` below or above 1, `look.silver` for bright rims |
| Shapes in a closed grey layer | `look.cloudContrast` near .5: above 1 flattens it |
| Faint or strong halos and rainbows | `look.halo`, `look.rainbow` |

`sky.sunColor` and `sky.moonColor` tint the two lights. For a sun that dazzles, add the [bloom](finish.md#bloom-pyramid) of the camera, .06 as in the starter.

### Start from a finished sky

The starter brings seventeen skies in [skies.hpp](../examples/starter/template/skies.hpp), from a clear day to a blizzard and a bright galaxy.

```cpp
const auto now = skies::blend(skies::fairWeather(), skies::downpour(), t); // t goes from 0 to 1 over the change.
skies::show(now, fx, render::SkyTier::medium, seconds);
```

Rain begins after the middle and stops before its clouds are gone. `show` also limits automatic exposure, so that a night stays dark and snow white. The starter's `low` level has none: turn on `autoExposure` in its line of [raster.hpp](../examples/starter/template/raster.hpp). Nights are brighter than real ones.

### Go from one sky to another

Keep each mood as an `OpenSky` and blend two of them.

```cpp
#include <raysynapse/render/sky-blend.hpp>

fx.openSky = render::blend(calm, wild, t); // t goes from 0 to 1 over your change.
```

In a long change, clouds with another `seed` clear up before the new ones grow. `tier`, `time` and the drift stay those of the first sky, so keep them running there. 20 seconds or more look natural. Set your own clouds before the blend.

### Bring a storm

Place up to four, each a tower with an anvil, rain and lightning.

```cpp
sky.clouds.storms[0] = {.x = 0, .z = -20000, .radius = 5000, .age = .5f, .rain = 40, .flashes = 6};
```

A `radius` of 5000 or more reads as a storm from 15 km away. Turn `clouds.wind` across your view to see its whole anvil, and keep `cover` low. Move `x` and `z` with the drift and let `age` run from 0 to 1 over its life. A low sun behind the camera adds a rainbow.

To end it, blend from it to the calm sky, and not the first blend backwards.

For its thunder, call this once a frame.

```cpp
#include <raysynapse/render/lightning.hpp>

const auto storm = render::skyStorm(sky, 0);
for (const auto& clap : render::thunder(storm, camera.eye, sky.time - step, sky.time))
    playThunder(clap.position, clap.loudness, clap.rumble); // Your own sounds.
```

**Flashes can harm people who are sensitive to light.** At a steady rate each rises and falls once, a second or more apart. Change the rate slowly. Give players a switch that sets `flashes` to 0.

### Shape the lightning

`sky.lightning` says how flashes look.

```cpp
sky.lightning = {.color = {1, .5f, 2}, .bolts = .6f, .branches = 2}; // Violet, many bolts, richly forked.
```

| For | Set |
|---|---|
| Colour and strength of all the light | `color`, `strength`. Raise it in bright nights |
| More bolts, more channels along the cloud, or flashes only inside it | `bolts`, `crawlers`, both 0 for the last |
| Several strikes at once | `forks` |
| Bare or rich channels, short or far branches, straight or crooked | `branches`, `reach`, `crooked` |
| Thicker or brighter channels, a softer light around them | `width`, `line`, `glow` |
| What lights up: clouds, rain, and land and streets for kilometres around | `clouds`, `rain`, `ground` |
| A quick or a slow flash | `duration` |

`flicker = true` shows the strokes one by one, up to ten a second. That can harm, so warn players and let them turn it off.

### Let it rain on the player

[Rain, snow and wet ground](rain-and-snow.md) adds rain, snow, fog and dust around the camera and on the ground. Leave `driftX` and `driftZ` at 0 and the clouds go with its wind.

## Cost

Each view has its own [scattering history](../raysynapse/device/passes/sky.hpp).

Explicit D3D12 mip blending added 0.013 ms per [forced diffuse refresh](progress.md#vulkan-sky-filtering) on an RTX 4090.

| Tier | Clouds | GPU time at 1080p on a MacBook Air M5 | On an RTX 4090 at 1080p and 4K | Memory at 1080p |
|---|---|---|---|---|
| Any | None, a clear sky | 1 ms | 0.2 and 0.3 ms | 8 MB. At night 10, 13 or 17 by tier |
| `low` | Worked out for each view, at an eighth of its pixels across and down, with long steps. For phones and small laptops | 2 to 3 ms more | 0.8 and 1 ms more | 42 MB, 44 with a storm, up to 68 during a change of weather and for ten seconds after it |
| `medium` | Worked out for each view, at a quarter of its pixels across and down | 4 to 5 ms more | 1 and 1.6 ms more | 99 MB, 103 with a storm, up to 160 during a change of weather and for a minute after it |
| `high` | More pixels, more steps, every ray in every frame. For a fast graphics card | 17 to 23 ms more | 2 and 4 ms more | 175 MB, 182 with a storm, up to 298 during a change of weather and for a minute after it |

[Native Vulkan](progress.md#vulkan-sky-continuity) retains sky lighting across sample changes. Allow temporary space for replacement images. Direct3D now [rounds cloud-shadow depths to match Vulkan](progress.md#vulkan-depth-reuse-and-cloud-shadows).

New clouds appear in about a second, up to two after a jump. A [camera cut](cameras.md) shows them immediately in one longer frame.

**Changing weather** draws two cloud sets, adding 2.5 ms on `low` and `medium` for six seconds during a quick change, almost a minute during a one-minute change and half of a five-minute transition. To save memory, switch with `view.cut = true` while the sky is hidden.

Browser CPU time is 0.2 ms per frame, 0.6 with clouds and 0.8 during transitions. `openSkyState().bytes` includes some storage retained from the largest window until the tier changes.

Windows starter builds add 120 programs, 11 MB and 80 seconds on four cores. Weather can add 25% to compilation time for large custom shaders.

Lightning costs a browser 1.4 ms on `low` and `medium` while a bolt burns, and nothing with `flashes = 0`. On Windows it takes 0.01 ms in every frame.

A game without `raysynapse_stage_open_sky` pays nothing for it but 26 kB of download in a browser.

## Limits

- **Clouds are softer while the weather changes.** Night to day in 5 seconds shows squares.
- **Every tier draws the same sky.** On `low`, clouds are coarser, their edges show steps up close, and a night has fewer faint stars. Pictures less than 256 pixels wide and mirrors have softer clouds without lightning, which follow a change over half a second. The game reads what ran in `openSkyState().tier`, and why in `reason`.
- **If a device cannot make the clouds,** the rest of the sky still draws.
- **Glass, fire and particles** show in front of a cloud before them.
- **One sky for all views of a frame.** A second camera high above the first gets the light of the first. All views draw with the tier of the window, or else of the first target.
- **Cloud shadows** reach 24 km from the camera. Farther away the ground is evenly lit. They dim light that bounces too.
- **[Baked light](baked-light.md) and [local probes](local-probes.md)** stay the same at every hour and below every cloud. Leave the sun out of a bake.
- **The light of a flash** has shade within 40 metres of the camera, and only while [Weather](weather.md) wets or covers the ground. Else it passes through walls. In a browser, glass catches none.
- **The stars are invented.** They turn as real ones do, in no known constellation. Water and mirrors show the milky way's glow and the brightest stars.
- **Sunlight on far water** ignores a mountain before the sun beyond the reach of your [shadow maps](sun-shadows.md).
- **Parallel cameras** look in one direction only, so the sky has one colour.
- **Photometric raster only.** `Quality::sky`, `Quality::atmosphere` and `Quality::tracing` are refused by name. To paint your own sky, use [a picture](sky.md).

## When it fails

- **`Quality::openSky requires Quality::photometric and Tracing::raster`.** Set `q.photometric = true` and leave `q.tracing` alone.
- **`Quality::openSky draws the sky itself. Leave out Quality::sky`.**
- **Effects::openSky is refused.** Set `q.openSky = true` before the pipeline is created.
- **`Missing shader open-sky-...`** or **`Quality::openSky needs code ...`.** Call `raysynapse_stage_open_sky(game)`, then rebuild.
- **`SkyClouds::cover must be in [0, 1]`** and messages like it name the field and its range. The last good frame stays until you correct it. `render::blend needs a share in [0, 1]` asks you to clamp `t`.
- **The picture is white or black.** Turn on [automatic exposure](exposure.md), or set `sky.sunlight` to the strength of your old sun.
- **Clouds jump when the wind changes.** Add small steps to `driftX` and `driftZ`.
- **Clouds do not change.** `sky.time` stands still.
- **There are no clouds.** While `openSkyState().cloudsComing` is true they are being made. Then `reason` says what is missing.

[Compiled example](../examples/kit-check/open-sky.cpp) · [How it works](engineering/how-it-works.md#a-sky-with-weather) · [How this was measured](progress.md)
