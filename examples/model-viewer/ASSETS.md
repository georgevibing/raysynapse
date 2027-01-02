# Model Viewer Hero Asset Provenance

The rangefinder is generated locally from its model script.

## OPEN panel

- **Source** [light-panel.mjs](light-panel.mjs), original RaySynapse contributor work under [MIT](../../LICENSE), 19 December 2026. A hand-coded 5 × 7 letter grid and outline, no fonts or downloaded assets.
- **Use** [Convert the sign](../../docs/engineering/import-report.md#keep-the-lettering-on-a-glowing-sign) to generate a local `open.glb`. At width 1 and strength 4, glTF Transform 4.5.1 produced SHA-256 `57895cb11e56a7534137ffcb2bea5ee065833232ba3867d93574999234a0322d`. The two-by-two colour test is generated in memory. No artwork is bundled with the player.

## Meridian plate

- **Source** [meridian.py](meridian.py), original RaySynapse contributor work under [MIT](../../LICENSE), 18 December 2026.
- **Method** Blender 5.1 primitives, editable lettering with the built-in typeface and a procedural normal field made with Blender's bundled NumPy. No downloaded inputs.
- **Use** [Compare generated tangents with Blender](../../docs/engineering/import-report.md#try-the-meridian-plate) on ordinary and mirrored UVs. The optional generator writes `Meridian.blend`, `wave.png`, `authored.glb`, `generated.glb` and `framed.glb` into a new local directory. These files stay outside the player.
- **Camera** On 19 December 2026 the generator added an original parented perspective view with roll to `framed.glb` for the [camera check](../../docs/engineering/import-report.md#check-a-blender-camera). Same licence and inputs.
- **Test inputs** SHA-256 of `wave.png` was `6e191ee034c2ff907981d59843aee8e4438e492eb1ea88db321b25e327e9ef9a`. Small floating-point differences on untextured parts can change GLB hashes between exports.

## Hero asset

- **ID:** `model-viewer-camera`
- **Kind:** Original procedural 3D asset (no external downloads, no third-party files, no copyrighted marks or logos)
- **Date:** 2026-12-17
- **Author:** RaySynapse contributors
- **Licence:** MIT (matching the repository [LICENSE](../../LICENSE))
- **Source:** [model.mjs](model.mjs)
- **Verification test:** [model.test.mjs](model.test.mjs)
- **Generated output:** `example.pack` (written into the CMake build output directory at build time; not committed as a binary)
- **Dependencies:** Node.js built-in modules (`node:path`, `node:url`) and stock [raysynapse/assets/pack.mjs](../../raysynapse/assets/pack.mjs) (`writePack`), resolved via the relative checkout path by default or `RAYSYNAPSE_ROOT` when copied outside the repository root.

## Design brief summary

An original, standalone machined retro 35mm SLR / rangefinder camera hero for 360-degree product inspection (no backdrop plane or scene environment), oriented facing `+Z` with `+Y` up and centered near the origin:

- Textured charcoal pebble-grain leatherette body wrap with sculpted front grip contour and recessed shadow seams.
- Satin silver bevelled top housing, sculpted central prism crown with accessory hot shoe, matching bevelled bottom baseplate and machined side strap eyelets.
- Layered front lens assembly with bayonet mount flange, knurled 3D aperture and focus rings, warm orange anodized accent band and alignment markers, engraved ivory/orange index ticks, stepped internal matte baffle, 7-blade mechanical iris diaphragm, coated sapphire inner meniscus optic and outer curved blended glass dome with cool reflections.
- Top and front controls: knurled shutter speed dial with radial lathe-turned cap and engraved ticks, concave warm orange soft-release shutter button with knurled silver collar, swept film advance lever, frame counter, folding rewind crank, secondary exposure dial, front self-timer lever, front sub-command wheel, optical viewfinder window with brightline frame and auxiliary rangefinder window.
- Rear and underside detailing: rubber-cupped optical rear eyepiece, sculpted thumb rest, rear command dial, recessed rear display frame with protective glass, tactile D-pad and buttons, film door hinge knuckles, central 1/4"-20 tripod socket with concentric thread rings, coin-slot battery cap, baseplate twist latch and four rubber contact feet.

## Generator and procedural textures

`model.mjs` uses deterministic parametric 3D geometry builders (turned/knurled lathes with automatic crease splitting, lofted stadium and chamfered prisms, bevelled aperture frames, spherical optical domes, tori and oriented boxes) and deterministic integer-hash procedural 128×128 RGBA8 textures with complete 8-level mip chains:

- `LeatherAlbedo` (sRGB8, format `1`), `LeatherNormal` (linear RGBA8, format `0`) and `LeatherORM` (linear RGBA8, format `0`): periodic 16×16 Worley pebble-grain leatherette (`seeds 101, 203, 307, 409`).
- `BrushedNormal` and `BrushedORM` (linear RGBA8, format `0`): periodic horizontal machined brushed metal (`seeds 613, 719, 821`).
- `TurnedNormal` and `TurnedORM` (linear RGBA8, format `0`): concentric radial lathe-turned dial cap micro-grooves.

All vertex normals, orthonormal tangent frames, Float32 draw bounds, positive-determinant affine transforms, colour-space bindings and CCW outward triangle windings conform to `raysynapse::assets::loadScene(..., {.validateSurface = true})`.

## Regenerate and verify

Run from any working directory with Node 24+ inside a RaySynapse checkout or extracted source archive:

```sh
node examples/model-viewer/model.mjs out/example.pack
node --test examples/model-viewer/model.test.mjs
```

When `examples/model-viewer` is copied outside the repository root (such as a standalone build configured with `-DRAYSYNAPSE_ROOT=...`), set `RAYSYNAPSE_ROOT` to the RaySynapse root directory so `model.mjs` can locate `raysynapse/assets/pack.mjs`:

```sh
RAYSYNAPSE_ROOT=/path/to/raysynapse node model.mjs out/example.pack
RAYSYNAPSE_ROOT=/path/to/raysynapse node --test model.test.mjs
```

Exact vertex, index, draw, texture and `SCENE001` pack byte counts are computed deterministically and verified against the emitted binary by [model.test.mjs](model.test.mjs).

## Pocket Cosmos

Original RaySynapse Contributors work, 18 December 2026, [MIT](../../LICENSE). [orrery.hpp](orrery.hpp) generates the entire object at runtime. The design brief was a tabletop solar system with a hand-painted blue planet, brass dial and enamel sun, made from the public C++ primitives. All colours and patterns are procedural. No downloaded meshes, textures, fonts or image generator inputs.

[cosmos.png](cosmos.png) is an unedited 2048 × 1152 RTX 4090 Direct3D 12 capture for the README. Run the viewer with --orrery --studio --quality high --capture out/cosmos.png. SHA-256 ca15a2047788c8cfeb0e6670b2bb9827944f115b6548f33b93fc379b26593a61.
