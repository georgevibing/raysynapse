# A picture as the sky

Put a panorama behind your scene. Clouds, stars or a painted dusk fill the background, light the level and show in floors, metal and glass. Edges stay clean while the camera turns.

## Turn it on

**A sky picture is off** because it is your content. Add `raysynapse_stage_sky(game)` to CMakeLists.txt. In `raster.hpp` include `raysynapse/materials/sky.hpp`, add `inline raysynapse::materials::SkyPicture picture;` above `quality` and write `if (picture.levels) q.sky = &picture;` after `q.shaders = looks::shaders;` in `prepared`. Fill `picture` as shown below. Leave it empty to return to one colour.

In `main.cpp` of the [starter](../examples/starter/README.md), make the light and the picture from one file. This replaces the line with `host::makeSky()`.

```cpp
static materials::Environment loadSky(const std::filesystem::path& content) {
    const auto dusk = materials::loadRadianceHdr(content / "dusk.hdr");
    raster::picture = materials::makeSkyPicture(dusk);
    return materials::bakeEnvironment(dusk.width, dusk.height, dusk.pixels, 128, 128);
}
materials::Environment sky = loadSky(content);
```

Put `dusk.hdr` next to `game.json` and ship it with the game. In CMakeLists.txt, add this above `add_custom_target(content`.

```cmake
configure_file(dusk.hdr "${content}/dusk.hdr" COPYONLY)
list(APPEND files "${content}/dusk.hdr")
```

### Use your own loop

Stage the program with `raysynapse_stage_sky(my_game)` beside `raysynapse_stage_photometric(my_game)`. Any array of linear RGB colours works, so you can draw the sky in code.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/sky.hpp>

namespace mat = raysynapse::materials;

mat::Panorama dusk = mat::loadRadianceHdr("dusk.hdr"); // Or set width, height and pixels yourself.
mat::turnPanorama(dusk, glm::radians(90.f));           // Before both calls, so light and picture agree.
const auto light = mat::bakeEnvironment(dusk.width, dusk.height, dusk.pixels, 128, 128);
const auto picture = mat::makeSkyPicture(dusk);

raysynapse::gpu::Quality q{.photometric = true, .environment = &light};
q.sky = &picture; // Both are borrowed while the pipeline is created.
raysynapse::gpu::Pipeline pipeline(scene, config, q);
```

### Lay out the picture

The panorama is twice as wide as it is high and covers every direction. The top row is straight up. The middle of the picture is +X, and +Z is three quarters of the way across. `turnPanorama` moves what stood at +X towards +Z.

Colours are linear and use the same units as your lights. A `.hdr` file holds them as they are. `Effects::environmentScale` dims the picture together with its light and reflections, for example as night falls. Set `Effects::continuousLighting` while it changes, or every frame restarts the image history.

### Add a sun

A sun in the picture lights the scene softly and casts no shadow. For a real shadow, point `Lighting::direction` at the sun in the picture. Then lower the few brightest pixels to the colour of the sky around them before `bakeEnvironment`, or the sun counts twice. Keep them in `makeSkyPicture`, so the player still sees the sun.

## Cost

The sky adds 0.03 ms at 1080p and 0.08 ms at 4K on an RTX 4090 when it fills the screen, and nothing where a wall hides it. A picture of 4096 × 2048 takes 43 MiB and half a second to prepare. Its light takes about two seconds. Bake that ahead of time with `encodeEnvironment` and load the file with `decodeEnvironment`. [Measurements](progress.md#put-a-picture-behind-the-scene).

A larger file looks sharper. A view of 60 degrees across shows a sixth of the width, so 4096 × 2048 gives about 680 pixels of sky across the screen and 8192 × 4096 twice that. Clouds are soft and look fine at 4096.

## Limits

- **One picture per pipeline.** Create the pipeline again to change it. Clouds do not move.
- **Fog.** [Volumetric fog](fog.md) covers the sky like any distance. `Lighting::fogDensity` leaves the sky clear, so match its colour to the picture near the horizon.
- **Below the horizon** the lower half of the picture shows past the edge of your ground. Use distant hills or fog to hide the line.
- **Orthographic views** have no horizon. They show `Lighting::clear`.
- **Photometric raster only.** `Quality::atmosphere`, `Quality::tracing` and `Quality::alternateRaster` are refused by name. Use [a sky with weather](open-sky.md) when the sun or the clouds should move, or when the player flies.
- **It works the same on Windows and in the browser.** There is no fallback to choose.

## When it fails

- **`Missing shader sky-...`.** Call `raysynapse_stage_sky(game)`, then rebuild and relink the player.
- **`Quality::sky requires Quality::environment`.** Bake the light from the same picture with `bakeEnvironment`.
- **`A sky picture has 4 to 8192 columns and 2 to 4096 rows`.** Export a smaller panorama. Some phones and laptops allow a browser no more.
- **`dusk.hdr: ...`.** The message names what is wrong with the file. Only Radiance `.hdr` panoramas with RGB colours load. Convert an OpenEXR one with `node raysynapse/assets/exr.mjs dusk.exr dusk.hdr`.
- **The background is a plain colour.** `Quality::sky` was not set when the pipeline was created, or the camera is orthographic.
- **Shadows fall towards the sun in the picture.** Turn the picture before both calls, or change `Lighting::direction`.
