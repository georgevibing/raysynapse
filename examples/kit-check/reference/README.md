# Clear coat and skin beside Cycles and Unreal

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
