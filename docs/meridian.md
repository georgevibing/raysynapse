# From the starter to Meridian

Build a third-person visit to a mountain observatory. A robot rolls across a sunlit court, pulls a lever in a dark hall and lights a great lens. You see how a level, extra models, two rooms with their own light and one careful interaction come together in a starter game.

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

1. Start with [a fresh game](../examples/starter/README.md). [The generator](../examples/meridian/create.mjs) keeps the starter's player hosts, packer and build commands. It replaces the robot and the game code.
2. Model the building in Blender. [level.py](../examples/meridian/level.py) exports lamps and survey cameras as a [level](levels.md) and the textured building as a model. [orrery.py](../examples/meridian/orrery.py), [keeper.py](../examples/meridian/keeper.py) and [land.py](../examples/meridian/land.py) add the instrument, the robot and the landscape.
3. Load the extra models in `furnish()` in [main.cpp](../examples/meridian/main.cpp). The starter shows a small copy of every file in `models/` that `game.json` does not name. Unload those copies first, then place your own.
4. Lay the near slopes with [terrain layers](terrain.md) and keep the sky dome centred on the camera, as [scenery.hpp](../examples/meridian/scenery.hpp) does. Bake the light of the game from the same sky picture, so that sun, haze and shade agree.
5. Give the hall [its own probe](local-probes.md). Without one, floor and brass mirror the sky indoors. [hall.hpp](../examples/meridian/hall.hpp) paints a simple room with its lamps and bakes it.
6. Hold the [exposure](exposure.md) down in the hall with `fx.exposure.minimum`. Otherwise the meter lifts the dark room to daylight and the lens has nothing to outshine.
7. Drive the robot from the distance it really moved. [caretaker.hpp](../examples/meridian/caretaker.hpp) turns the wheels, leans the body and lets the head arrive last on top of the [clips](animation-graph.md).
8. Make the lever an event. Roll to the mark, reach, pull, let go. Only the pull starts the rings, and the light comes when they are aligned. Any movement key gives control back at once.
9. Assign [glass and cloth](surfaces.md#glass-cloth-and-brushed-metal) before preparing the Pipeline. Attach [a vertex function](shaders.md) only to the pennants. Press 2 to see the hems lift.

## Cost

Start with [the default glass build](../examples/meridian/README.md#compare-the-tiers) and budget extra GPU time and memory for [floor reflections](reflections.md#cost) on High. The robots, the hall probe and the sky are prepared once at start.

## Limits

The default floor mirrors the baked hall, not the robots. Use `mirror` for that. On the shared reflection path, moving objects outside the view may disappear from the floor. The lens can look different from `glass` when it also reflects the room. The `return` build uses only the supplied surfaces to block indirect light.

The mountains are pictures. They stay at the same distance however far you fly. In `mist` and `return` the grass slopes get no contact shade.

Keep `glass` when the two players must match closely, since floor reflections can differ.

## When it fails

- **A shader set is absent.** Run `node examples/meridian/create.mjs ../meridian mirror --reuse-level` from the renderer root and rebuild. Use `glass` to restore the default.
- **`Meridian needs levels/meridian.glb`** or a missing model. Run the generator again without `--reuse-level`, with `BLENDER` set.
- **Your edits are gone.** The generator replaces files inside a marked destination. Keep your own edits separately.

See [supported combinations](game-api.md#which-features-work-together).

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md#walk-through-meridian)
