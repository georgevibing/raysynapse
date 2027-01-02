# Give the clerk a new performance

[Play Night Shift](README.md) with the [baked clips](clerk-clips.hpp) as shipped: a walk, a salute and standing idle. Playing the built game needs no motion model, Python or Blender. Building it uses Blender, and no motion model. You can change a clip in Blender, or bake movement of your own from a file of landmarks.

## Change a clip

Follow [Edit the clerk in Blender](README.md#edit-the-clerk-in-blender). It works from the shipped clips.

## Bake your own movement

[rig.py](author/rig.py) fits landmarks to the clerk. Put three files in one folder, as long as the shipped takes were: `walk.json` with 177 frames, `salute.json` with 88 and `idle.json` with 121. The source does not matter. It can be motion capture, a motion model or a script.

Each file is a list of frames at 30 Hz. A frame maps 18 names to world XYZ in metres, with +Y up, +Z forward and the clerk's right at −X:

- `Hips`, `Chest`, `Neck` and `Head`.
- `Shoulder`, `Elbow`, `Wrist`, `Hip`, `Knee`, `Ankle` and `Toe`, each with `.L` and with `.R`.

With Blender 5.1 on PATH, run from the repository root:

```sh
node examples/game/author/build.mjs --out out/crew --keep
blender -b --factory-startup --python-exit-code 1 --python examples/game/author/rig.py -- out/crew out/new-clips.hpp out/new-clerk.blend --takes out/clerk-takes --contact 88
```

`--contact` is the walk frame where the left foot lands. The full step has to follow in the 32 frames after it. Check the contacts at walk frames 88, 104 and 120, the right glove near the brim at salute frames 33–54 and the idle loop at 0 and 120. The rig fits the shorter limbs, plants the boots and blends the ends of the loops. Look at the Blender actions before you copy `out/new-clips.hpp` over the game header.

## Where the shipped clips come from

They were generated on 18 December 2026 with [NVIDIA Kimodo](https://github.com/nv-tlabs/kimodo) from targets that were written for this game: paths of the root, hands and feet, and poses at the ends. The prompt was empty. The [authoring repository](https://github.com/georgevibing/raysynapse-authoring/blob/f52516240edf0ded955fde2ea7125e116af61d77/motion/kimodo/README.md) has the scripts, versions, seeds and checksums, and says how to generate takes again. You only need it for that. The [notices](../../NOTICES.md#night-shift-and-renderer-examples) name the licences.

The shoulders moved 15 mm outwards on 23 December 2026, in the header and in `rig.py`. The clips were not baked again. So the takes of December give slightly other arms with the script of today.
