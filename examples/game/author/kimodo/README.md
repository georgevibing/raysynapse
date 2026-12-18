# Give the clerk a new performance

[Play Night Shift](../../README.md) with the [baked clips](../../clerk-clips.hpp) as shipped. Playing the built game needs no model, Python or Blender. The initial station build uses Blender. This optional recipe recreates the source landmarks for [the Blender rig](../rig.py). Try moving the right wrist at frames 33 and 54 in [`standing`](generate.py) to change the salute.

## Prepare a workspace

The 18 December 2026 run used Windows, Python 3.12.6 and a GeForce RTX 4090. Use a CUDA 12.8 compatible driver, Git, CMake 3.15 or newer and a C++17 compiler for Kimodo's motion correction extension. From the project root in PowerShell, install [NVIDIA Kimodo](https://github.com/nv-tlabs/kimodo/tree/e1c219c99b4b94ba48be1fb6a1cbc64ecee4c954) (Apache-2.0) and fetch [Kimodo-SOMA-RP-v1.2](https://huggingface.co/nvidia/Kimodo-SOMA-RP-v1.2/tree/0e3c89024d896064b6851201373f7834784a386b) under the [NVIDIA Open Model License](https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-open-model-license/). This setup needs a network connection. You can skip it with the same environment and cached snapshot.

```powershell
$kit = (Resolve-Path examples/game/author/kimodo).Path
$work = New-Item -ItemType Directory out/clerk-takes
Set-Location $work
py -3.12 -m venv env
$python = (Resolve-Path env/Scripts/python.exe).Path
& $python -m pip install torch==2.10.0 --index-url https://download.pytorch.org/whl/cu128
& $python -m pip install numpy==1.26.4 scipy==1.17.1 huggingface_hub==1.6.0 "kimodo @ git+https://github.com/nv-tlabs/kimodo.git@e1c219c99b4b94ba48be1fb6a1cbc64ecee4c954"
$env:CHECKPOINT_DIR = "$PWD/checkpoints"
./env/Scripts/hf.exe download nvidia/Kimodo-SOMA-RP-v1.2 --revision 0e3c89024d896064b6851201373f7834784a386b --local-dir checkpoints/Kimodo-SOMA-RP-v1.2
```

Check the SHA-256 of `model.safetensors` against `fdcef624140a12c0a4840192ce0b75cafb4e73228a893da3864b4a990d3e919e`. If loading fails, check that `config.yaml`, `stats/` and the weights are together in `$env:CHECKPOINT_DIR/Kimodo-SOMA-RP-v1.2`.

## Generate offline

Run in the same shell and work directory. Existing files of the same name will be replaced. The first command checks the constraints on CPU. The second runs inference on CUDA. The last compares candidates and selects one per action, numbered from zero. Omit the three indices to just compare.

```powershell
& $python -B "$kit/generate.py" --prepare
& $python -B "$kit/generate.py"
& $python -B "$kit/evaluate.py" 3 0 0
```

The original motion comes from numeric root paths, hand and foot targets, and endpoint poses for standing actions. Two-link inverse kinematics supplies the SOMA 30-joint constraints. The prompt is empty. Generation uses no text encoder or source footage. Each batch produces six takes with 48 denoising steps, separate text and constraint weights of 0 and 2, a 0.012 m root margin and motion correction enabled. Keep the batch size and order to repeat the run. Hardware and library differences can change the hashes.

| File | Seed | Take | Frames | SHA-256 before retargeting |
| --- | ---: | ---: | ---: | --- |
| `walk.json` | 71303 | 3 | 177 | `90f16ce43ec8ca096f55232bd20050bee5063448801500d78bd6fdc6795841d0` |
| `salute.json` | 71304 | 0 | 88 | `fb453c8fa089141ccf5581b8f904f3c5fac90d2fcee6fd59e73bc0dab5108839` |
| `idle.json` | 71305 | 0 | 121 | `15c819c81adb3e731166b553fb48a54f24894df5adb5a904d5825389b7924f79` |

## Inspect and bake

Each 30 Hz frame maps 18 names to world XYZ in metres, with +Y up, +Z forward and the clerk's right at −X. `joints.json` lists the SOMA 77 indices. Hips, Chest, Neck and Head use 0, 3, 4 and 6. Shoulder, Elbow and Wrist use 12–14 on the left and 40–42 on the right, starting at the upper arm. Hip, Knee, Ankle and Toe use 67–70 and 72–75, ending at the toe base.

Pass this directory to `rig.py --takes` using [the game guide](../../README.md). Check the left–right–left contacts at walk frames 88, 104 and 120, the right glove near the brim at salute frames 33–54 and the idle loop at 0 and 120. The rig fits the shorter limbs, plants the boots and blends the loop endpoints. Review the Blender actions before replacing the game header. Keep the checkpoint and generated takes outside the source tree.
