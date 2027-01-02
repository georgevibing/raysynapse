# Hair and fur

Give hair two highlights, one white and one in its own colour, and let light travel through it. The edge of a head glows with the sun behind it and dark strands stay dark inside. It works on the hair cards of a character and on a closed shape, on Direct3D 12 and WebGPU.

## Turn it on

**Hair is a material choice.** Set `lobes.hair` on the material of the hair and it draws with strands that let light through on every tier. In `raster.hpp` leave `q.lobes = lobes;` in `prepared` and keep `raysynapse_stage_lobes(game)` in CMakeLists.txt. In your loop set `q.lobes = true;`. Compare with `fx.disableLobes = true;`, which draws a brushed surface.

### Set up hair

Strands run along the texture's `v`, from root to tip, as on most hair cards. The base colour is the colour of the hair in daylight.

```cpp
auto hair = b.material({.name = "hair", .roughness = .3f,
                        .cutoff = .4f, .doubleSided = true,
                        .lobes = {.ior = 1.55f,      // Hair bends light a little more than glass.
                                  .hair = .004f}},   // Metres in which light falls to a third.
                       {.albedo = strands, .normal = bumps, .orm = shade}); // Red of orm: occlusion.
```

| Field | Default | Meaning |
|---|---|---|
| `hair` | 0, off | Metres of hair in which straight light falls to a third, up to 1. Less makes denser hair |
| `hairAcross` | 0.3 | Roughness across a strand, 0 to 1. Low for sleek hair, high for dry hair |
| `hairTilt` | 0.035 | How far the scales of a strand lift, in radians up to 0.2. It parts the two highlights |
| `hairRotation` | 0 | Turns the strands in the texture, in radians from `v` towards `u` |

The `roughness` of the material spreads the highlights along the strands. Start with 0.2 for sleek hair and 0.35 for dry hair. For strands that curl inside one card, set `lobes.anisotropyMap` to a map of their direction, red along `u` and green along `v`.

**The occlusion map says how deep a strand lies.** White is the outside of the hair. Darker strands get less light, and what reaches them has taken more colour on its way. Models with hair cards often have this map.

In a [material library](../raysynapse/materials/README.md#surface-contract) set the same fields. The [hair recipe](recipes/hair.md) sets up a loaded model.

### Keep the ends smooth

Thin ends of cards flicker in a picture without history. The starter already rebuilds its picture over time. In your own pipeline use this before you create it:

```cpp
q.temporalScale = raysynapse::gpu::TemporalScale::native;
view.sampling = raysynapse::render::Sampling::temporal;
```

## Cost

- **Where hair shows**, every light costs more than on a plain surface, and the sun and each lamp with shadow pages read sixteen texels of their shadow map to find out how much hair lies in front.
- **Cards that overlap** draw every layer that is not hidden yet. Draw a distant head with fewer and wider cards.
- **Hair adds no pass and no image of its own.** It uses the same shader as [glass and cloth](surfaces.md). The first such material of a scene brings that shader and the [scene copy](surfaces.md#cost) that glass needs. After it, hair loads nothing more.
- **On a laptop** a close-up of a face beside a car [holds 60 frames a second](progress.md#a-face-and-a-car-on-a-macbook-air) at Medium on a MacBook Air. Test on your slowest device.

## Limits

- **A brushed surface draws instead** without `Quality::lobes` and with `Effects::disableLobes`. It keeps one highlight across the strands, and no light comes through.
- **The mesh is yours.** The renderer lights cards, shells and closed shapes. It grows no strands and moves none.
- **Light through hair needs a shadow map.** A lamp without shadow pages guesses the depth from the way the surface faces.
- **Anything in front counts as hair.** The shadow map gives a distance, so a wall close behind a head darkens it as so much hair would.
- **Even light has no highlight.** The sky, probes and bounced light reach hair without a clear highlight. They lighten the outline of dark hair, whatever stands behind it. [Screen reflections](reflections.md) leave it out.
- **The lightest hair is 0.84.** A brighter base colour draws as 0.84, because white strands would return more light than they get.
- **Hair is not glass, cloth, skin or an eye.** The same material cannot set their fields, nor `anisotropy`, `specular` or `coatRoughness`. A `coat` is left out.
- **[Ambient occlusion](ambient-occlusion.md) sees the cards, not the strands.** Paint the shade between strands into the occlusion map.
- **glTF has no agreed setting for hair yet.** Set it in code or in a material library.
- **Hair needs [`Quality::lobes`](surfaces.md#limits)** and shares its incompatible settings. The forward Device refuses it by name.

## When it fails

| Message or symptom | What to do |
|---|---|
| `invalid MaterialLobes::hair (hair has no ...)` | Set the field that it names to its default, or `hair` to 0 |
| `invalid MaterialLobes::hair (0, or 0.00001 to 1 metre)` | It counts metres. 4 mm is `.004f` |
| The highlight runs along the strands | They lie along the texture's `u`. Set `hairRotation` to 1.5708 |
| The coloured highlight lies nearer the root than the white one | The tip is at the other end of the texture. Make `hairTilt` negative |
| The hair looks flat and evenly bright | Give it an occlusion map, and check that its shadow map covers the head |
| The hair looks solid from behind | `hair` is too small for the thickness of the head of hair. Make it larger |
| The hair glows everywhere | The model is not in metres, or nothing of it casts a shadow. Check `hair` against its size |
| The ends are jagged or flicker | Rebuild the picture over time, as above, and blur the alpha of the texture a little |

[How it works](engineering/how-it-works.md#hair) · [How this was measured](progress.md#hair-that-lets-light-through) · [See it on a head](../examples/worlds/flats.md)
