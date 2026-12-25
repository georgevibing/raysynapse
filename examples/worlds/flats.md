# Salt Flats

[Open the salt flats](https://raysynapse.com/?world=flats). A driver and a red car stand on a turntable on a flooded salt flat, an hour before sunset. The table turns once in 18 seconds and the camera turns with it, so the low sun passes over skin, hair, eyes, cloth, paint and glass from every side. The water between the ridges of salt mirrors all of it.

Every surface is a stock material of the renderer. The scene has no shader of its own, and nothing in it is known to the engine.

| Time | What to watch |
| --- | --- |
| 0–4 s | The face in low sun. The edge of the shadow beside the nose is soft and a little red. The highlight breaks up over the pores, and the eyes jump and blink. |
| 4–9 s | The paint. Fine flakes glow below a clear coat that mirrors the sky, the salt and the dark table. The seats show through the windscreen. |
| 9–13 s | Both against the sun. Their shadows lie across the dusty table, and the bare metal ring catches a long streak of light. |
| 13–18 s | The light comes round again. The ponytail glows at its edge, then shows its own highlight. |

## Watch the film

[Play the film](https://raysynapse.com/?world=flats&variant=film). The same 18 seconds, cut into six shots with real lenses. It is not a video: your graphics card draws it, and you can pause it and fly away from any moment.

| Time | Lens | What it shows |
| --- | --- | --- |
| 0–2.8 s | 110 to 125 mm, f/4 | A hand-held close-up. The eyes open, sink shut and open again, and the pupils close as the sun reaches them |
| 2.8–5.8 s | 24 mm, f/4 | Low and fast along the car, until the sun comes out from behind its nose |
| 5.8–9.4 s | 23 to 130 mm, f/2.8 | A dolly zoom. The camera moves back while the lens gets longer, so the head keeps its size and the sun behind it grows |
| 9.4–12.3 s | 70 to 36 mm, f/2.8 | Close to a dark lamp. It flickers, comes on, and the camera flies back over the water |
| 12.3–14.5 s | 46 mm, f/1.8 | The focus moves from the headlight to the driver |
| 14.5–18 s | 24 mm, f/5.6 | A crane shot, away over the water and up to rest |

The shots are `Script` at the top of [scene.hpp](flats/scene.hpp). Four of them are a few keys. The other two have the sun in the picture while the table turns, so they work out their keys from where it stands. [Film shots](../../docs/film-shots.md) says how to make your own, and [focus and motion blur](../../docs/game-optics.md) what the lens does. In the player it is `--variant film`.

## Look closer

Press **Space** to pause and **backtick** to fly. Go close to an eye: the iris lies below the cornea and moves against it. Look at an ear with the sun behind it. Look along the brushed rings of the table. Go down to the water, or read the wall of a tyre. Press **R** to return. There is no collision detection.

In the [player](main.cpp) `--variant` with `face`, `eye`, `hair`, `paint` or `wide` holds the camera on one place while the light goes round.

## The materials

All of them are set in one function, `dress()` in [scene.hpp](flats/scene.hpp). The models bring the textures.

| Surface | Settings | Guide |
| --- | --- | --- |
| Face and arms | `scatter`, a thickness baked for the ears, and a coat of oil that uses the pores as its normal map | [Skin](../../docs/skin.md) |
| Eyes | `iris`, `pupilPainted`, `pupil` and `limbus`. The lids are skin with a wet edge | [Eyes](../../docs/eyes.md) |
| Hair | `hair` and `hairAcross` on cards | [Hair](../../docs/hair.md) |
| Shirt and dungarees | `sheenColour` | [Cloth](../../docs/surfaces.md) |
| Paint | A rough metal with a normal map of flakes below a smooth `coat` | [Car paint](../../docs/surfaces.md#car-paint-and-lacquer) |
| Windows | `transmission` | [Glass](../../docs/surfaces.md#glass-cloth-and-brushed-metal) |
| Lamps | `emissive` cells behind dark glass, and two spot lights for the beams. In the film a card with an `emissive` picture faces the camera before each lamp, for the flare of the lens | [Lights](../../docs/many-lights.md) |
| Water | A smooth dark surface, with one `reflectionPlanes` rectangle for the whole flat | [Reflections](../../docs/reflections.md) |
| Haze | A low `fog` layer that takes the colour of the sun | [Fog](../../docs/fog.md) |
| Rings of the table | `anisotropy` along the ring | [Brushed metal](../../docs/surfaces.md#glass-cloth-and-brushed-metal) |

## How it is made

- **The driver** is nobody real. [person.py](flats/author/person.py) shapes a body from numbers with the free [MakeHuman](https://github.com/makehumancommunity/makehuman) data, blends three skins and draws pores, lashes and about 2,000 hair cards. The normals of the cards follow the skull, so no card shows as a step. [eyes.py](flats/author/eyes.py) then builds the eyes, the lids and every lash in their real sizes and paints the iris.
- **The car** is [Car Concept](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CarConcept) by Eric Chadwick of Darmstadt Graphics Group GmbH, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). [car.mjs](flats/author/car.mjs) takes off the logos and joins its parts.
- **The salt, the water, the table and the mountains** come from [set.py](flats/author/set.py), with the lamps of the car, their flare and the lettering of its tyres. The ridges near the table are real shapes, so they catch the light and stand in the water. One picture of the table holds the dust, the tracks and the soft shade below the car.
- **The sky** is [one photograph](https://polyhaven.com/a/belfast_sunset_puresky). [sky.py](flats/author/sky.py) turns its sun to the place of the light, deepens the clouds and draws the disc of the sun. The same picture draws the sky and lights the scene. For the light, `bakeLight()` in [light.hpp](flats/light.hpp) puts the dark table and its bright rims below the horizon. They are what the lower half of the car reflects, and they cost nothing while the scene runs.
- **The face** has a soft white light of its own, like the board beside a film camera. [Light layers](../../docs/many-lights.md) keep it off the car.

## Quality

| Setting | What you get |
| --- | --- |
| High | Full size, four shadow cascades, light that spreads under the skin, a sharp mirror in the water |
| Medium | Two thirds of the pixels on each side, filled in over time, three cascades and a softer mirror |
| Low | As Medium, without the pass that spreads light under the skin. The shadow on it still has a soft edge. The water mirrors only what is in the picture |

All materials draw at every setting. The download is about 29 MB. The player picks one by itself and reports it, with the way the skin was drawn. [The sources](flats/sources.json) name every downloaded file with its licence. The rest is original work under the [MIT license](../../LICENSE).
