# Beside Cycles and Unreal

## Clear coat

32 coated spheres: red paint, blue paint, gold and silver, over every base and coat roughness. One picture has only a sun and the other only a studio of soft boxes. Cycles is the truth. Unreal Engine 5.9 is the shipped reference that ours has to match. [What done means](../../../docs/engineering/character-shading.md#done-means).

```sh
node coat-scene.mjs out/coat                                             # scene.json and the studio panorama
kit-check out/coat --coat-scene                                          # ours-sun.png and ours-studio.png
blender -b --factory-startup -P coat-cycles.py -- out/coat               # cycles-*.f32, Blender 5.1
node coat-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/coat       # unreal-*.f32, a new project
node coat-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/coat --legacy
node coat-compare.mjs out/coat                                           # mean error of every sphere
```

Every picture goes through the same display curve, so an error is a step of 255 that a player could see. `UNREAL_JOBS=3` limits Unreal's shader compiler to three processes. Its first run compiles for several minutes. Both reference programs run as installed and nothing of theirs is stored here.

## Skin

Five pictures: edges of shadows on a slab, spheres of light skin, dark skin and marble, a head, thin sheets lit from behind and an ear with the sun behind it. Every surface is purely diffuse. The first four use distances about three times those of real skin, so that the glow covers enough pixels to measure. The ear uses real ones.

```sh
node skin-scene.mjs out/skin                                             # meshes and scene.json. Downloads the head
kit-check out/skin --skin-scene                                          # ours-*.png, soft-*.png and plain-*.png
blender -b --factory-startup -P skin-cycles.py -- out/skin               # cycles-*.f32 and lambert-*.f32
node skin-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/skin       # unreal-*.f32, a new project
node skin-compare.mjs out/skin                                           # mean error of every renderer
```

`ours` is the blur, `soft` the softer shadow edge and `plain` neither. Cycles walks at random through a volume with the same glow. Unreal uses its Substrate subsurface profile with the blur at full size, and its older shadow maps, because its virtual ones let no light through skin.

The head is "Infinite, 3D Head Scan" by Lee Perry-Smith, [Infinite-Realities](https://www.triplegangers.com), [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/). The script reads it from the three.js repository, checks its hash and scales it. It is not stored here.

## Eyes

One ball 24 mm across with a cornea, one texture seen from the front and four lights: the sun from the front, from the side and low beside the camera, and even light from all sides.

```sh
node eye-scene.mjs out/eye                                               # meshes, texture, scene.json and the sun on the iris
kit-check out/eye --eye-scene                                            # ours-*.png and painted-*.png
blender -b --factory-startup -P eye-cycles.py -- out/eye                 # cycles-*.f32
blender -b --factory-startup -P eye-cycles.py -- out/eye 256 check       # solved-*.f32, a second opinion on the sun
node eye-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/eye         # unreal-*.f32, a new project
node eye-compare.mjs out/eye                                             # mean error of every renderer
```

`ours` has the cornea and `painted` is the same material without it. In Cycles the cornea is glass above a flat iris. A path tracer hardly ever finds a small sun behind glass, so `eye-scene.mjs` follows a dense grid of sun rays through the same cornea and stores the light on the iris. The solver that Cycles has for this case draws `solved`. It agrees except for holes near the rim, where it finds no path. The drawn scene is a hundred times larger than life, because that solver takes nothing under a millimetre.

Unreal uses `MF_refractedUVs`, the refraction of a MetaHuman eye, with its eye shading model. It gets the exact height of our mesh, the iris colour that matches the truth from the front and the one free number of the shading model that comes nearest to the truth. It needs the MetaHuman Character plugin. No content or code of it is stored here.

## Hair

Two tresses 40 mm thick, one with its strands along it and one with its strands around it, in brown and blonde, with the sun from the front, the side and behind and in even light. Three more pictures say where the two highlights lie.

```sh
node hair-scene.mjs out/hair                                             # meshes and scene.json
kit-check out/hair --hair-scene                                          # ours-*.png
blender -b --factory-startup -P hair-cycles.py -- out/hair               # cycles-*.f32 and cover-*.f32
node hair-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/hair       # unreal-*.f32, a new project
node hair-compare.mjs out/hair                                           # mean error and highlights of every renderer
```

Cycles draws every strand with its Chiang model and lets light bounce until it is gone. Each picture is the mean of six tresses. The other two draw the outside of the tress as a mesh, as a game does. A tress looks the same all along, so the comparison takes the mean of each column. Unreal uses its hair shading model with the scatter value that comes nearest to the truth. No content or code of it is stored here.

## Motion

The driver of [Salt Flats](../../worlds/flats.md) from the chest up, in four moves of 120 frames: the camera goes round, the driver turns, the sun goes once round and the camera backs away. Every pose is drawn twice, as a player sees it and held still until it settles. [The rules and the limit](../../../docs/engineering/character-shading.md#done-means) were fixed before the first frame.

```sh
node motion-scene.mjs out/motion                                         # bust.pack, bust.glb and scene.txt
kit-check out/motion --motion-scene                                      # ours/*.png
node motion-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/motion   # unreal/*.png, a new project
node motion-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/motion unreal-cascades
node motion-compare.mjs out/motion                                       # trail, flicker and kept hair of every set
```

Two more commands time the blur of the skin with the face filling the view. The first needs a build of kit-check with `-DKIT_CHECK_COST=ON`.

```sh
kit-check out/motion --motion-cost
node motion-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/motion unreal-cost
```

`ours` is the starter's High level. `unreal` uses its virtual shadow maps and `unreal-cascades` its older ones. The smaller number of the two is the limit. A set takes 2,040 pictures at 1920 × 1080 and about 0.6 GB.

## Dense scenes

A stone town of 6,303 objects made of eight meshes, in two sizes. `town` has 81 million triangles and `scan` has twenty times as many in the same places. `grove` puts trees, bushes and grass on the same streets, 87 million triangles that move in the wind. Three camera paths of 120 frames go down a street, over the roofs and along a wall. [The plan](../../../docs/engineering/dense-scenes.md) has the results and the limits.

```sh
node dense-scene.mjs out/town                                            # meshes, scene.json and scene.txt
node dense-scene.mjs out/scan scan                                       # the same places, finer meshes
node dense-scene.mjs out/grove grove                                     # plants in the wind
node dense-scene.mjs out/open open                                       # a field where nothing hides anything
node dense-scene.mjs out/painted painted --stream                        # the town in four stones, with 96 images of 2048 texels
node dense-scene.mjs out/night scan --night                              # no sun and six lamps, for contact shadows from lamps
kit-check out/town --dense-scene                                         # ours-*.png, and full-*.png with every triangle
kit-check out/town --dense-film                                          # the first 60 frames of each path instead
kit-check out/town --dense-cost                                          # times. Needs -DKIT_CHECK_COST=ON
kit-check out/scan --dense-cost 0.5                                      # with half a pixel of error, also for --dense-film
kit-check out/scan --dense-contact                                       # that film again with contact shadows
kit-check out/scan --dense-contact-cost                                  # each path off, on, off and on. Needs -DKIT_CHECK_COST=ON
kit-check out/scan --dense-wide                                          # near-*.png and wide-*.png, without and with shadows beyond 80 m
kit-check out/scan --dense-wide-cost                                     # the same four turns, and a camera that draws both far maps every frame
node dense-web.mjs out/web/player out/scan out/contact-web --contact --clusters # the same times in a browser
node dense-web.mjs out/web/player out/scan out/wide-web --wide --clusters    # the far maps in a browser: times, and both pictures of each path's first view
node dense-web.mjs out/web/player out/town out/town-web                  # the same pictures in a browser, or --time [--medium] [--reverse] [--flow] [--quick]
kit-check out/stream --dense-travel                                      # each path at 60 frames a second, with packs that stream
node dense-web.mjs out/web/player out/stream out/stream-web --travel     # the same in a browser
node dense-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/town      # Nanite, unreal-*.png and its times
node dense-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/town unreal-lods
node dense-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/town unreal-every
node dense-compare.mjs out/town clusters full                            # how much each changes the picture
node dense-compare.mjs out/town unreal unreal-every
node dense-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/town unreal-film
node dense-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/town unreal-every-film
node dense-compare.mjs out/town unreal-film unreal-every-film            # how much each jumps from frame to frame
```

`ours-*.png` come from detail levels, `clusters-*.png` from [virtual geometry](../../../docs/virtual-geometry.md) and `full-*.png` from every triangle. The browser needs a player built with Emscripten and `PLAYWRIGHT_PATH`.

`--time` in a browser prints the time of the processor and of the graphics card for each path. Add `--flow` for the time from one frame to the next at full load, which is what a player gets. The way that is faster on the card is not always the one with more frames, because the script and the browser take time too. `--quick` draws only a few frames, to see whether all of it works before a long run. Its times mean nothing.

For the travel, copy `scene.txt` of the scan to `out/stream` and import each of its models there with `node raysynapse/animation/model.mjs out/scan/wall.glb out/stream/wall.pack --stream`. The room is a quarter of all pieces. The players print the longest frame, the memory in use, how many pieces were waiting and how many failed. They write `travel-*.png` after each cut.

`painted` makes its packs itself, which takes about ten minutes. Its images have room for a quarter of their 512 MiB. `images-*.png` show that room with every piece in memory, and `fits-*.png` have room for all that the paths ask for. Build both players with `-DRAYSYNAPSE_BASIS_TRANSCODER=ON`.

`unreal` has the settings of a new project, with Nanite and virtual shadow maps. `unreal-lods` has neither and uses detail levels that Unreal makes, with sun cascades. Its importer needs more than twelve minutes to make them for one mesh of the scan, so that pair is not part of the results. `unreal-every` draws every triangle without Nanite and is what the pictures are compared with. `unreal-full` is Nanite at its finest, which is not every triangle of the scan. A run takes four to six minutes. Nothing else may use the graphics card while times are taken.

A name that ends in `-film` writes the first 60 frames of each path and takes no times. Both runs of a pair start each path at the same number of the frame, because the jitter and the shadow noise of Unreal follow it. Otherwise the same picture differs by up to 3.7% between two runs. `dense-compare.mjs` gives the light of Unreal the tone curve of our pictures before it compares, because a curve makes a difference in bright stone smaller. Unreal draws no sky here, so an outline against black counts for more than ours does. Nothing of Unreal is stored here.
