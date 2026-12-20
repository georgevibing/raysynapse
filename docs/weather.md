# Add rain, snow, dust, fog and fire

**A planetary sky is off** because an eye outside its shell or a wrong sea level places the horizon incorrectly. There is no tier entry in `raster.hpp`. Supply a baked Atlas and set `q.atmosphere = &atlas;` in `prepared` and `fx.seaLevel = 0; fx.atmosphereSteps = 24;` in `frame` for a world with sea level at zero metres. Use the same fields in a perspective loop. Stage `engine_stage_atmosphere(game)`. Use the [single profile instructions](choose.md#one-profile-without-material-hooks) and plain materials. Omit fog and reflections. Rain and snow need separate scene data.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

**Experimental** · [API](../engine/render/weather.hpp) · [Tests](../engine/render/weather-tests.cpp) · [Runnable example](../examples/weather/main.cpp)

Describe particles with a `Field` or a `Plume`, evaluate them at an absolute time, then write them into quads reserved in your scene. You supply every colour, texture, speed and position. The result depends only on your inputs and the time, so you can pause, seek and replay without saving particle state.

| Effect | Use | Typical setup |
|---|---|---|
| Rain | `Field` | `Facing::streak`, fast downward velocity, `streakSeconds` near a camera shutter |
| Snow | `Field` | Slow downward velocity with `sway` and `swayFrequency` |
| Dust | `Field` | Mostly `wind`, large sprites with low alpha |
| Fire | `Plume` | Keys that cool from bright to dark, with `buoyancy` and `drag` |
| Fog | `Fog` or the device | Per-pixel fog in the forward `Device`, or per-draw fog through `Policy` |

## Run the example

From the source root, with the [CPU build tools](build.md) installed, run

```sh
make weather
```

It prepares each effect alone, then rain with fire and fog, then a clear scene. The CPU [Renderer](../engine/render/README.md) builds every frame and the program checks that switches, fog, storage reuse and replay behave as expected. It opens no window and draws no pixels. A failure prints a reason and exits with 1.

### Save pictures on Windows

This optional build draws the same scenes offscreen with the D3D12 forward `Device`. Open an x64 Visual Studio developer PowerShell, put [`slangc`](build.md) on `PATH` and run these commands from the source root.

```powershell
cmake -S examples/weather -B out/weather-capture -G Ninja -DCMAKE_BUILD_TYPE=Release -DWEATHER_CAPTURE=ON
cmake --build out/weather-capture --config Release
.\out\weather-capture\player\weather.exe --capture out/weather-capture/captures
```

Expect `rain`, `snow`, `dust`, `fog`, `fire`, `storm` and `clear` as 1280 × 720 PNG files. The directory must be new or empty. The program exits with 1 if any two pictures are identical, since that means an effect did not draw. It does not judge how they look, so open them. Running `weather.exe` without arguments still performs the CPU check.

## Add it to a game

Give the effects an identity node and an unlit blended material. Attach after the scene is complete and before you construct a `Renderer` or `Device`.

```cpp
#include <engine/render/weather.hpp>

namespace render = engine::render;
namespace weather = render::weather;

struct Sky {
    weather::Stage stage;
    weather::Field rain;
    weather::Plume fire;
    std::vector<weather::Sprite> sprites; // Reused every frame.

    Sky(render::Scene& scene, std::uint32_t node, std::uint32_t rainMaterial, std::uint32_t fireMaterial)
        : stage(weather::Stage::attach(scene, std::array{weather::Layer{node, rainMaterial, 3000},
                                                         weather::Layer{node, fireMaterial, 300}})) {
        rain.count = 3000;
        rain.halfExtent = {9, 6, 9};
        rain.velocity = {0, -9, 0};
        rain.size = {.012f, .05f};
        rain.facing = weather::Facing::streak;
        rain.streakSeconds = .035f;
        rain.color = {.6f, .7f, .85f, .5f};
        rain.fade = {.05f, .05f, .15f};

        fire.count = 300;
        fire.origin = {0, 0, -4};
        fire.radius = .3f;
        fire.maxSpeed = 1;
        fire.buoyancy = 2.5f;
        fire.drag = 1.4f;
        fire.keys[0] = {0, {1, .8f, .4f, 0}, .2f};
        fire.keys[1] = {.2f, {1, .5f, .1f, .6f}, .4f};
        fire.keys[2] = {1, {.3f, .03f, 0, 0}, .1f};
        fire.keyCount = 3;
    }

    // Returns the brightness and centre of the fire for your own point light.
    weather::Glow update(render::Scene& scene, const render::Perspective& camera, double seconds) {
        const auto view = weather::View::from(camera);
        sprites.clear();
        weather::evaluate(rain, seconds, camera.eye, sprites);
        stage.write(scene, 0, sprites, view, {.nearFade = .8f});
        sprites.clear();
        weather::evaluate(fire, seconds, sprites);
        stage.write(scene, 1, sprites, view);
        stage.publish(scene);
        return weather::glow(sprites, fire.count);
    }
};
```

Call `update` once per frame, then pass `weather::Policy<>(scene, nullptr, &sky.stage)` to the renderer. The policy hides empty layers and applies `setBrightness`.

```cpp
const auto glow = sky.update(scene, input.camera, gameSeconds);
const auto& frame = renderer.prepare(input, {}, weather::Policy<>(scene, nullptr, &sky.stage));
```

Use game time for `seconds` and stop advancing it to pause. `evaluate` appends, so clear the vector first. Two plumes can share one layer if they share a material.

## Change the weather

- Ramp `density` between 0 and 1 to start or stop rain gradually. Particles keep their positions.
- Call `stage.enable(scene, layer, false)` to remove a layer at once. Enable it again and write as usual.
- Pass up to 64 world-space boxes as the last argument of a field `evaluate` to keep rain out of dry spaces. Cover the whole dry volume, not only the roof.
- Call `stage.setBrightness(layer, 3)` for flames brighter than 1.
- Set `atlas` columns and rows for sprite variety. A plume with `flipbook` steps through the cells as it ages.

## Choose one kind of fog

With the forward `Device`, use its [per-pixel fog](forward.md). It fogs every surface and sprite by its distance. With a photometric `Pipeline`, use [volumetric fog](fog.md): the sun, its shadows and local lights light it, so it shows light shafts.

```cpp
engine::gpu::Lighting lighting;
lighting.fogColor = {.28f, .32f, .38f};
lighting.fogDensity = .06f;
device.render(frame, lighting);
```

Without it, pass a `weather::Fog` to both the sprites and the policy. This version adds height falloff, a clear starting distance and a maximum opacity.

```cpp
weather::Fog fog{.color = {.28f, .32f, .38f}, .density = .06f, .heightFalloff = .1f};
stage.write(scene, 0, sprites, view, {.fog = &fog});
const weather::Policy<> policy(scene, &fog, &stage);
const auto& frame = renderer.prepare(input, {}, policy);
```

The policy picks one fog amount per draw from the centre of its bounds. A large floor therefore gets a single flat amount. Split big meshes or use per-pixel fog. Never enable both, since the fog would apply twice.

To keep your own scene policy, use `weather::Policy<MyPolicy&>(scene, mine, &fog, &stage)`. Yours runs first.

## Recover from errors

Bad values throw `std::invalid_argument` with the field name and the accepted range. The sprite vector, scene and layer stay as they were, so fix the value and call again.

| Message or symptom | Fix |
|---|---|
| `weather.plume requires at least one key` | Fill `keys` and set `keyCount` |
| `weather.layer.node needs an identity world transform` | Use a separate root node and call `scene.updateWorld()` |
| `weather.stage no longer matches the scene` | Attach a new stage after rebuilding the scene, then rebuild the renderer and device |
| `Written::dropped` is above zero | Raise the layer capacity or lower `count`. The nearest sprites are kept |
| Nothing is visible | Check `count`, the material's `blend` flag, `Written::faded` and the `publish` call |
| Colours do not change with age | Set `unlit = true`. Emission ignores vertex colour |
| `WEATHER_CAPTURE needs a native Windows D3D12 build` | Use `make weather` on this platform |
| Configuration cannot find `SLANGC` | Put `slangc` on `PATH` and configure again |
| `--capture needs a new or empty directory` | Choose another directory or move the old pictures |
| `A hardware Direct3D 12 adapter with Shader Model 6.5 is required` | Update the graphics driver or use the CPU check |

## Cost

Atmosphere integration cost grows with the number of steps.

## Limits

Use a perspective camera in the atmosphere and disable incompatible fog.

- A field or plume holds up to 262,144 particles and a stage up to 64 layers. Evaluation and sorting run on the CPU. Run the tests to print one timing for your machine.
- Sprites sort within a layer. Layers sort as whole draws, so rain behind a flame can blend over it.
- Particles do not collide, splash, cast light or pile up. Use [GPU particles](gpu-particles.md) for contacts. Sprites have no soft depth fade and can cut a hard line through geometry.
- Changing velocity, wind, lifetime, extent or seed also moves living particles. Ramp wind slowly and change the others while `density` is 0.
- Plume wind needs a positive `drag`.
- Moving a plume's `origin` moves all of its particles. It leaves no trail.
- Fog through `Policy` does not cover the background. It adds emission to fogged draws, which indirect lighting may treat as a light source.
- Height falloff exists only in the CPU fog. `weather::constants` and `weather::resolve` provide the data and reference math for a host shader, but no shipped shader uses them.
- The policy and `weather::resolve` measure fog from the eye point. With an orthographic camera use CPU fog on sprites only, or the per-pixel device fog.
- Keep `packedMotion` off when the deformation tail contains only weather. If the scene also has CPU-skinned actors, attach the stage before them and follow the [mixed range setup](fx-runtime.md).
- Positions are limited to 1,000 km from the origin. Rebase large worlds to keep small sprites precise.

Build the core and run the API tests with these commands.

```sh
make core
ctest --test-dir out/core -C Release -R engine-weather-tests --output-on-failure --no-tests=error
```

[Compiled example](../examples/weather/main.cpp) · [How this was measured](progress.md)
