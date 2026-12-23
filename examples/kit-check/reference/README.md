# Clear coat beside Cycles and Unreal

32 coated spheres: red paint, blue paint, gold and silver, over every base and coat roughness. One picture has only a sun and the other only a studio of soft boxes. Cycles is the truth. Unreal Engine 5.9 is the shipped reference that ours has to match. [What done means](../../../docs/engineering/character-shading.md#done-means).

```sh
node coat-scene.mjs out/coat                                             # scene.json and the studio panorama
kit-check out/coat --coat-scene                                          # ours-sun.png and ours-studio.png
blender -b --factory-startup -P coat-cycles.py -- out/coat               # cycles-*.f32, Blender 5.1
node coat-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/coat       # unreal-*.f32, a new project
node coat-unreal.mjs "C:/Program Files/Epic Games/UE_5.9" out/coat --legacy
node coat-compare.mjs out/coat                                           # mean error of every sphere
```

Every picture goes through the same display curve, so an error is a step of 255 that a player could see. `COAT_JOBS=3` limits Unreal's shader compiler to three processes. Its first run compiles for several minutes. Both reference programs run as installed and nothing of theirs is stored here.
