# From the starter to Meridian

Build a third-person trip through a mountain observatory. Keep your game outside the renderer tree. Set `BLENDER` to the Blender 5.1 executable if it is absent from PATH.

```sh
node examples/meridian/create.mjs ../meridian
cd ../meridian
./dev check --all --timeout 1200 --json
./dev --web
```

## Build it in steps

1. Start with [a fresh game](../examples/starter/README.md). [The generator](../examples/meridian/create.mjs) keeps the starter's player hosts, robot, packer and build commands.
2. Run [level.py](../examples/meridian/level.py) in Blender to export one GLB. Set `"level": "meridian.glb"` in `game.json`. Use [level cameras and lights](levels.md) to frame the doorway and let warm lamps pick out the columns.
3. Put the near slopes in [a TerrainModel](terrain.md). Fit the sun's [cascades](sun-shadows.md) to the terrace in metres. Call the terrain update before synchronising the Stage.
4. Spawn two instances of your actor in [Stage](stage.md). Give each its own [graph](animation-graph.md) and update all three poses once per tick. Route [input](controls.md) to your own movement and lamp switch.
5. Assign [glass and cloth](meshes.md#glass-cloth-and-brushed-metal) before preparing the Pipeline. Attach [a vertex function](shaders.md) only to the plain pennant. Press 2 to see its hem lift.
6. Set [exposure compensation](exposure.md) for the crossing. Add the [objective](text.md) and call the stock draw. Compare the [builds and costs](../examples/meridian/README.md) at the same camera.

## Cost

At 1920 × 1080 High took 1.85 ms on Windows and 2.00 ms in Chromium through submission on the RTX 4090.

## Limits

Glass and floor reflections need separate builds.

Example generation replaces files inside a marked destination. Keep your own edits separately. Use `glass` for the lens and `mirror` for the floor. If either shader set is absent, regenerate the example and rebuild. See [supported combinations](game-api.md#which-features-work-together).

Three measured checks on this example still fail and are [parked](roadmap.md#parked-issues). With characters moving, three of the five fixed views change by more than one code from frame to frame. The following camera's image differs from a single-sample image by more than two codes at a paving seam behind the antenna. The `mirror` floor differs between the Windows and browser players in 1.55% of pixels, against a limit of 0.5%. Keep environment reflections when both players must match.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md#walk-through-meridian)
