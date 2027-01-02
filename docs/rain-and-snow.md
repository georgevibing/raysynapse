# Rain, snow and wet ground

Rain, snow, fog and dust around the camera, wet streets with puddles, and snow that stays on whatever faces up. You state the weather in numbers such as millimetres of rain an hour. Roofs keep the ground below them dry. A replay sees the same drops. For particles of your own, see [Weather](weather.md).

## Turn it on

![Rain falls on a street in the blue hour. Streaks light up below the lamps and before dark houses, and the wet road mirrors the windows](rain-blue-hour.webp)

*Browser player of the [weather check](../examples/kit-check/weather.cpp) at 1920 × 1080, 10 mm of rain an hour, sky and reflections at medium. The sun stands 2.8 degrees below the horizon, where the sky gives about half as much light as the lamps.*

**Weather is off** because rain needs a sky, a sun and a clock that fit it. Add `raysynapse_stage_weather(game)` to CMakeLists.txt. In `raster.hpp` include `raysynapse/render/weather-sky.hpp` and add `q.weather = true;` after `q.shaders = looks::shaders;` in `prepared`. In `effects` add `fx.weather.precipitation = 10;`, `fx.groundWater.wetness = 1;` and `fx.openSky = raysynapse::render::weatherSky(fx.openSky, fx.weather, fx.groundWater);` before `return fx;`. The last one closes the clouds of an [open sky](open-sky.md) over the rain. Set `fx.weather.seconds` to your game time each frame, or the drops hang still. Take the two numbers away for a dry day.

### Use your own loop

Stage the programs beside the others of the camera.

```cmake
raysynapse_stage_pipeline(my_game)
raysynapse_stage_photometric(my_game)
raysynapse_stage_open_sky(my_game)
raysynapse_stage_weather(my_game)
```

This example rains out of a sky that fits. `weatherSky` closes the clouds, takes the hard sun away, whitens the land when snow lies and gives the sky the clock of the weather. It only fills in what you left at its default. The more it rains, the darker the day.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/weather-sky.hpp>

namespace render = raysynapse::render;

raysynapse::gpu::Quality q{.photometric = true};
q.outputPass = q.openSky = q.weather = true;
raysynapse::gpu::Pipeline pipeline(scene, config, q);

render::GroundWater ground; // Keep it beside your game.

// Each frame, `step` seconds after the last:
raysynapse::gpu::Effects fx;
fx.weather = {.temperature = 9, .humidity = .9f, .precipitation = 10, .wind = {4, 1}, .seconds = gameSeconds};
ground = render::weather::settle(ground, fx.weather, step); // Wet in a minute, dry again in ten.
fx.groundWater = ground;
fx.openSky.tier = render::SkyTier::medium;
fx.openSky = render::weatherSky(fx.openSky, fx.weather, ground);
pipeline.draw(view, light, fx);
```

Below about one degree the same line snows. Set `snowFraction` to 0 or 1 to decide it yourself.

For a shower with the sun out, set a cover of your own before you call `weatherSky`. Your clouds then keep their shape and gaps, and carry the rain.

```cpp
fx.openSky.clouds.cover = .5f;
fx.openSky.clouds.heaps = .4f; // Partly a layer, which rains more than single clouds.
```

Look away from the sun for the rainbow. It shows best while the sun is lower than 42 degrees and the clouds are no thicker than the default 1200 metres.

### Choose the weather

| For | Set in `fx.weather` |
|---|---|
| Drizzle, rain, a cloudburst | `precipitation` = 0.5, 5 or 50 millimetres an hour |
| Snow | `temperature = -3`, `precipitation` from 0.5 to 4 |
| Mist over a meadow | `fog = .06f`, `fogTop = 2`, `fogFalloff = 1`, `humidity = .95f` |
| A foggy day | `visibility = 200`, in metres |
| A sandstorm | `dust = .02f`, `wind = {18, 0}`, `humidity = .1f` |
| Wind in gusts, as between houses | `gustiness = .4f` |

One wind moves the drops, the fog, the ripples and the clouds. Ask `render::weather::windAt(fx.weather, {x, z}, height)` for it to bend your own grass and flags. The [header](../raysynapse/render/weather-state.hpp) lists every field with its unit and range.

### Change it over time

Give a schedule a few keys and ask it for any second. It adds the wind up exactly, so a jump in time shows the same drops as playing up to it. Without a schedule that holds only while the wind stays the same. The veil of streaks behind the near drops also follows how the camera moved.

```cpp
render::weather::Schedule day{{{0, clear}, {600, clear}, {720, storm}, {1500, clear}}}; // Your own weathers.
fx.weather = day.at(gameSeconds);
fx.groundWater = day.ground(gameSeconds);
```

A `weather::Front` moves the border of two weathers over the land.

### Wet and snowy surfaces

Every opaque material takes part. Rough stone gets dark, a film closes over it, hollows on level ground become puddles with rings where drops land, and water runs off slopes and down walls. Snow lies on what faces up. `fx.groundWater` holds what the ground remembers, so you can have a wet street after the rain.

Switch it off for somebody indoors and for water with `stage::Look::weathers = false`, or `DrawStyle::weathers` in your own policy. A [surface shader](shaders.md) that defines `OWN_WEATHER` is left alone.

### Say how a material takes water

Say what your plants are, and what takes more or less water than its roughness suggests. Each layer of [layered terrain](terrain.md#layers) has its own:

| `Material::wetting` | For | In the rain |
|---|---|---|
| `automatic`, the default | Stone, concrete, asphalt, metal | The rougher it is, the darker it gets, except metal. A film and puddles form |
| `sealed` | Skin, leather, matte paint, rough plastic, glazed tiles, tyres | Keeps its colour. A film and puddles form |
| `porous` | Cloth, earth, bare wood, smooth sandstone | Gets darkest. A film and puddles form |
| `foliage` | Grass and leaves | Gets a little darker. No film and no puddle |

```cpp
scene.materials[lawn].wetting = render::Wetting::foliage;
```

In Blender, give the material the custom property `raysynapseWetting` with one of these words, and export custom properties. A [surface shader](shaders.md) sets `s.wetting`, also to a mix, and `s.height` from a height map.

### Change how it looks

| `fx.weatherLook` | Default | What it does |
|---|---|---|
| `veil` | 2 | How much more the drops nearby show than real ones. 1 is real rain, which the eye hardly sees |
| `shutter` | 0.02 | Seconds that a drop leaves its streak. Longer draws longer and fainter ones |
| `brightness` | 1 | Light of drops and flakes |
| `detail` | 1 | Share of the near drops that are drawn. Lower it on a slow device |
| `splashes` | on | Where drops land |

White snow under a grey sky looks grey to a camera, as in real life. Add `render::weather::snowExposure(ground)` to your [exposure](exposure.md) compensation, as a photographer does.

## Cost

On a dry day a browser draws nothing extra, and with Direct3D 12 solid surfaces take about 3% longer, since their programs hold the weather all the time. A street in rain of 10 millimetres an hour that fills the view at 1080p takes about 10 ms more than a dry one on a laptop. You can leave out each part:

| Part | Medium | High | Leave it out with |
|---|---:|---:|---|
| Haze of the rain | 1.5 to 3 ms | 1.5 to 4 ms | Nothing, it is the rain far away. It is less where you have [fog](fog.md) already |
| Drops | 0.5 to 1.5 ms | up to 1.5 ms | `fx.weatherLook.detail = 0` |
| Splashes | up to 0.5 ms | up to 1 ms | `fx.weatherLook.splashes = false` |
| Wet ground | 1 to 1.5 ms | up to 2 ms | An empty `fx.groundWater` |
| What it mirrors | 4.5 ms | 3.5 to 4.5 ms | `Quality::screenReflections = false`, and a wet street mirrors the sky alone |

The columns are the tier of the [sky](open-sky.md), with [reflections](reflections.md) at medium quality. The map of what is sheltered takes 1.2 ms in the frame that draws it. Without reflections damp ground takes about 1.5 ms, a downpour 4 ms and snow 3.5 ms. Low takes about 2 ms.

Keep reflections at `ReflectionQuality::medium` in wet weather. Wet ground then takes one ray for four pixels, and fine glitter on wet asphalt can flicker a little when nothing moves. `ReflectionQuality::high` traces every pixel there, for about 5 ms more and a difference that is hard to see. Choose it for stills and strong graphics cards.

The first use takes about 7 MB of graphics memory. The map of what is sheltered is drawn again when something within 48 metres comes to rest or leaves, or when the camera has gone 8 metres, not every frame.

The weather builds one more variant of each camera program that you stage, also of those for [ray-traced shadows](ray-traced-shadows.md), and of those for fog, fire and smoke. On Windows that is about 80 programs for the starter, 11 MB on disk and 8 in a zip file. The [open sky](open-sky.md#cost) brings as much again. A game that stages neither weather nor the open sky has none of their code in its shaders.

## Limits

- **Drops are drawn out to 50 metres.** Beyond them rain is in the air as haze. Under an [open sky](open-sky.md) from the medium tier on, the clouds draw it, so far rain has curtains and gaps.
- **Shelter reaches 48 metres** from the camera on each side, with an edge as fine as a hand. Farther out everything counts as open.
- **What moves shelters nothing** until it has stood still for about a second. A roof on wheels stays leaky.
- **Lamps without shadows light the drops** behind a wall too, and the dry patch under a parked car.
- **Snow has no depth.** It colours and smooths the surface, ends in a line at its edges and leaves no tracks. Paint those with [painted pictures](painted-pictures.md).
- **No drops on the lens, no sounds and no presets.** They belong to your game.
- **Glass, hair and eyes stay dry.**
- **Nothing is told by its colour.** Grass whose material does not say so gets puddles, and dark joints in a picture fill no sooner than the stones. Only a surface shader can give a height.
- **All views share the drift of the air.** One with a wind or a time of its own needs its own `Weather::drift` and `carried = true`, or it moves the drops of the others.
- **Photometric raster only.** `Quality::atmosphere` and `Quality::tracing` are refused by name.
- **Both devices draw the same.** `pipeline.weatherState()` says how many drops there are, how far one sees, and in `reason` why something is missing.

## When it fails

`render::weather::inspect(fx.weather, fx.openSky)` says in plain words what does not go together, such as rain from a clear sky. Show it in your tools.

- **`Quality::weather requires ...`.** Set `q.photometric = true` and `q.outputPass = true`.
- **`Effects::weather requires Quality::weather`.** Set `q.weather = true` before the pipeline is created.
- **`Missing shader weather-...`,** or in the browser **`Quality::weather is not linked into this player`.** Call `raysynapse_stage_weather(game)`, then rebuild and relink the player.
- **`Weather::precipitation must be in [0, 300]`** and messages like it name the field and its range. The last good frame stays until you correct it.
- **The drops hang in the air.** `fx.weather.seconds` stands still.
- **It rains, but one hardly sees it.** Rain shows against dark things and near lamps, and almost not against the sky. Raise `veil` or the rain.
- **Rain under a blue sky with hard shadows.** Give `fx.openSky` the result of `weatherSky`, or lower `Lighting::radiance` yourself.
- **It rains indoors.** The roof casts no shadow, or it still moves.

[Compiled example](../examples/kit-check/weather.cpp) · [How it works](engineering/how-it-works.md#rain-snow-and-wet-ground) · [How this was measured](progress.md)
