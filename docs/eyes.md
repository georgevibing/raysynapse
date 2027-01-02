# Eyes

Put the iris of an eye behind a clear cornea, from one texture on one mesh. The iris stays in place inside the eye when the camera moves round it, light from the side gathers on its far side, and the cornea keeps its own sharp highlight. It draws on Direct3D 12 and WebGPU.

## Turn it on

**An eye is a material choice.** Set `lobes.iris` on the material of an eyeball and it draws with a cornea on every tier. In `raster.hpp` leave `q.lobes = lobes;` in `prepared` and keep `raysynapse_stage_lobes(game)` in CMakeLists.txt. In your loop set `q.lobes = true;`. Compare with `fx.disableLobes = true;`, which draws the eye as painted.

### Set up an eye

The base colour shows the eye from the front: a round iris with its pupil in the middle and the white around it. That is how most eye textures are painted.

```cpp
const auto picture = b.texture(eyeTexture);              // The eye from the front.
auto eye = b.material({.name = "eye", .roughness = .1f,
                       .lobes = {.ior = 1.336f,         // How much the cornea bends light.
                                 .iris = .16f,          // Radius of the iris in the texture, in UV.
                                 .irisCentre = {.5f, .5f}}},
                      {.albedo = picture});
```

| Field | Default | Meaning |
|---|---|---|
| `iris` | 0, off | Radius of the iris in texture coordinates, up to 0.5 |
| `irisCentre` | 0.5, 0.5 | Its centre in texture coordinates |
| `irisDepth` | 0.61 | From the top of the cornea down to the iris |
| `corneaShape` | a human cornea | How far the mesh falls below its top. Read it from the mesh, below |
| `pupilPainted` | 0.35 | Radius of the pupil in the texture |
| `pupil` | 0, as painted | Radius of the pupil to draw, below 1. Change it as the light changes |
| `limbus` | 0.1 | Width of the soft edge where the white meets the iris, up to 0.5 |

The lengths from `irisDepth` on count in radii of the iris, so they hold for an eye of any size. The normal map gives relief to the iris and to the white. The cornea in front of the iris stays smooth.

### Fit the eye to your mesh

The iris only stays in place when the renderer knows how the cornea bulges. One call reads it from a loaded model:

```cpp
stage.fitCornea(model, "eye"); // After lobes.iris and irisCentre are set.
```

Call it once while the level loads. Both eyes may share the material. The mesh needs a dome over the iris, with or without a bulge, and no hole for the pupil. Without a Stage, `render::corneaShape` in `raysynapse/render/cornea.hpp` returns the same three numbers from vertices and indices.

In a [material library](../raysynapse/materials/README.md#surface-contract) set the same fields. The [eye recipe](recipes/eyes.md) sets up a loaded model and moves its pupils.

## Cost

- **Where the iris shows**, a pixel reads its texture a second time, and its normal map if there is one. Each light there also solves for its way through the cornea and looks up a second shadow, so it costs more than a plain light. An eye covers few pixels except in a close-up.
- **Elsewhere** on the same model a pixel only checks that it is no eye.
- **No pass, no image and no memory** are added. An eye uses the same shader as [glass and cloth](surfaces.md), so a scene that already has one of them loads nothing more.
- **On a laptop** a close-up of a face beside a car [holds 60 frames a second](progress.md#a-face-and-a-car-on-a-macbook-air) at Medium on a MacBook Air. Test on your slowest device.

## Limits

- **The painted eye draws instead** without `Quality::lobes` and with `Effects::disableLobes`. The iris then lies on the surface, as in any painted ball.
- **The texture must show the eye from the front**, evenly round the iris. A texture that wraps round the ball like a map of the world does not fit, and `fitCornea` says so.
- **One iris and one flat plane.** The pupil is a disc in the texture. A slit of a cat works as painted, but `pupil` widens it as a circle.
- **An eye is not glass, cloth or a tinted metal.** The same material cannot set `transmission`, `thickness`, `sheenColour` or `specularColour`. A tear film can go on top with `coat`, and the white can use [`scatter`](skin.md).
- **The eyelid needs its own shadow.** [Ambient occlusion](ambient-occlusion.md) darkens the socket and is too coarse for the thin line under the lid. Paint that into the occlusion map, or place a thin dark mesh there.
- **Only the sun and lamps leave a bright crescent.** The sky and light that bounces reach the iris without one.
- **The back of a double-sided eye** draws as painted.
- **glTF has no agreed setting for eyes yet.** Set them in code or in a material library.
- **Eyes need [`Quality::lobes`](surfaces.md#limits)** and share its incompatible settings. The forward Device refuses them by name.

## When it fails

| Message or symptom | What to do |
|---|---|
| `invalid MaterialLobes::iris (an eye has no ...)` | Set the field that it names to its default, or `iris` to 0 |
| `invalid MaterialLobes::irisDepth` | The iris would stick out of the cornea. Make it deeper, or call `fitCornea`, which does |
| `set lobes.iris before you fit its cornea` | Do that first. The message names the material |
| `the iris is not round in the texture` | `irisCentre` lies beside the iris, or the mesh stretches the texture there. Unwrap the eye from the front |
| `the mesh is not a round dome over the iris` | Check `iris` and `irisCentre`. They count in UV, not in pixels |
| `fewer than 12 vertices in the iris` | The ball is too coarse, or `irisCentre` points elsewhere |
| `an eye has no thickness` | Leave out `bakeThickness` for this material |
| The iris slides over the ball as the camera moves | `corneaShape` belongs to another mesh. Call `fitCornea` |
| A white rim shows inside the iris | `iris` is a little too large |
| The pupil jumps when `pupil` starts to change | `pupilPainted` is not the radius in the texture. Measure it from the centre, over that of the iris |

[How it works](engineering/how-it-works.md#eyes) · [How this was measured](progress.md#an-iris-behind-a-cornea) · [See it on a face](../examples/worlds/flats.md)
