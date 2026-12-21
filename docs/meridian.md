# From the starter to Meridian

Build a third-person trip through a mountain observatory. Light the lens, walk across the polished floor and watch the pennants move in the wind.

## Use it

Keep your game outside the renderer tree. Set `BLENDER` to the Blender 5.1 executable if it is absent from PATH.

```sh
node examples/meridian/create.mjs ../meridian
cd ../meridian
./dev check --all --timeout 1200 --json
./dev --web
```

For [floor reflections](reflections.md), add `mirror` to the first command. The lens still transmits light from the core. Use `return` for the same effects with contact shade and light from the surfaces supplied by the game. Select High for either choice.

### Build it in steps

1. Start with [a fresh game](../examples/starter/README.md). [The generator](../examples/meridian/create.mjs) keeps the starter's player hosts, robot, packer and build commands.
2. Run [level.py](../examples/meridian/level.py) in Blender to export one GLB. Set `"level": "meridian.glb"` in `game.json`. Use [level cameras and lights](levels.md) to frame the doorway and let warm lamps pick out the columns.
3. Put the near slopes in [a TerrainModel](terrain.md). Fit the sun's [cascades](sun-shadows.md) to the terrace in metres. Call the terrain update before synchronising the Stage.
4. Spawn two instances of your actor in [Stage](stage.md). Give each its own [graph](animation-graph.md) and update all three poses once per tick. Route [input](controls.md) to your own movement and lamp switch.
5. Assign [glass and cloth](meshes.md#glass-cloth-and-brushed-metal) before preparing the Pipeline. Attach [a vertex function](shaders.md) only to the plain pennant. Press 2 to see its hem lift.
6. Set [exposure compensation](exposure.md) for the crossing. Add the [objective](text.md) and call the stock draw. Compare the [builds and costs](../examples/meridian/README.md) at the same camera.

## Cost

Start with [the default glass build](progress.md#walk-through-meridian) and budget extra GPU time and memory for [floor reflections](reflections.md#cost) on High.

## Limits

On the shared reflection path, moving objects outside the view may disappear from the floor. The lens can look different from `glass` when it also reflects the room. The `return` build uses only the supplied surfaces to block indirect light.

Moving characters can flicker in fixed views, and a paving seam can shimmer behind the antenna. Keep `glass` when the two players must match closely, since floor reflections can differ.

## When it fails

If a shader set is absent, run `node examples/meridian/create.mjs ../meridian mirror --reuse-level` from the renderer root and rebuild. The generator replaces files inside a marked destination. Keep your own edits separately. Use `glass` to restore the default. See [supported combinations](game-api.md#which-features-work-together).

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md#reflect-a-lamp-beyond-the-screen)
