# Salt Flats

[Open the salt flats](https://raysynapse.com/?world=flats). A driver and a red car stand on a turntable on dry salt, an hour before sunset. The table turns once in 18 seconds and the camera turns with it, so the low sun passes over skin, hair, eyes, cloth, paint and glass from every side.

Every surface is a stock material of the renderer. The scene has no shader of its own, and nothing in it is known to the engine.

| Time | What to watch |
| --- | --- |
| 0–4 s | The face in low sun. The edge of the shadow beside the nose is soft and a little red. The highlight breaks up over the pores, and the eyes jump and blink. |
| 4–9 s | The paint. Flakes sparkle below a clear coat that mirrors the sky, the salt and the dark table. The seats show through the windscreen. |
| 9–13 s | Both against the sun. The table lies in shade and its bare metal rings catch a long streak of light. |
| 13–18 s | The light comes round again. The ponytail glows at its edge, then shows its own highlight. |

## Watch the film

[Play the film](https://raysynapse.com/?world=flats&variant=film). The same 18 seconds, cut into five shots with real lenses. It is not a video: your graphics card draws it, and you can pause it and fly away from any moment.

| Time | Lens | What it shows |
| --- | --- | --- |
| 0–4 s | 46 mm, f/1.8 | The focus moves from the headlight to the driver |
| 4–8 s | 85 mm, f/2 | A close-up with the salt far out of focus |
| 8–11.5 s | 70 mm, f/2 | From behind, with the low sun in the hair |
| 11.5–14.5 s | 50 mm, f/1.8 | The legs of the driver pass close to the lens and uncover the wheel |
| 14.5–18 s | 32 mm, f/4 | The camera rises and comes to rest |

The shots are a few keys at the top of [scene.hpp](flats/scene.hpp). [Film shots](../../docs/film-shots.md) says how to make your own, and [focus and motion blur](../../docs/game-optics.md) what the lens does. In the player it is `--variant film`.

## Look closer

Press **Space** to pause and **backtick** to fly. Go close to an eye: the iris lies below the cornea and moves against it. Look at an ear with the sun behind it. Look along the brushed rings of the table. Press **R** to return. There is no collision detection.

In the [player](main.cpp) `--variant` with `face`, `eye`, `hair`, `paint` or `wide` holds the camera on one place while the light goes round.

## The materials

All of them are set in one function, `dress()` in [scene.hpp](flats/scene.hpp). The models bring the textures.

| Surface | Settings | Guide |
| --- | --- | --- |
| Face and arms | `scatter`, a thickness baked for the ears, and a coat of oil that uses the pores as its normal map | [Skin](../../docs/skin.md) |
| Eyes | `iris`, `pupil` and `fitCornea` | [Eyes](../../docs/eyes.md) |
| Hair | `hair` and `hairAcross` on cards | [Hair](../../docs/hair.md) |
| Shirt and dungarees | `sheenColour` | [Cloth](../../docs/surfaces.md) |
| Paint | A rough metal with a normal map of flakes below a smooth `coat` | [Car paint](../../docs/surfaces.md#car-paint-and-lacquer) |
| Windows | `transmission` | [Glass](../../docs/surfaces.md#glass-cloth-and-brushed-metal) |
| Rings of the table | `anisotropy` along the ring | [Brushed metal](../../docs/surfaces.md#glass-cloth-and-brushed-metal) |

## How it is made

- **The driver** is nobody real. [person.py](flats/author/person.py) shapes a body from numbers with the free [MakeHuman](https://github.com/makehumancommunity/makehuman) data, blends three skins and draws pores, lashes and about 2,000 hair cards. The normals of the cards follow the skull, so no card shows as a step.
- **The car** is [Car Concept](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CarConcept) by Eric Chadwick of Darmstadt Graphics Group GmbH, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). [car.mjs](flats/author/car.mjs) takes off the logos and joins its parts.
- **The salt, the table and the hills** come from [set.py](flats/author/set.py).
- **The sky** is [one photograph](https://polyhaven.com/a/belfast_sunset_puresky). [sky.py](flats/author/sky.py) turns its sun to the place of the light. The same picture draws the sky and lights the scene. For the light, `bake()` in [scene.hpp](flats/scene.hpp) puts the dark table and its bright rims below the horizon. They are what the lower half of the car reflects, and they cost nothing while the scene runs.

## Quality

| Setting | What you get |
| --- | --- |
| High | Full size, four shadow cascades, light that spreads under the skin |
| Medium | Two thirds of the pixels on each side, filled in over time, and three cascades |
| Low | As Medium, without the pass that spreads light under the skin. The shadow on it still has a soft edge |

All materials draw at every setting. The player picks one by itself and reports it, with the way the skin was drawn. [The sources](flats/sources.json) name every downloaded file with its licence. The rest is original work under the [MIT license](../../LICENSE).
