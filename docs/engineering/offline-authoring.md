# Offline authoring has its own repository

A decision of 1 January 2027 under [ARC-08](../../ARCHITECTURE.md#arc-08--change-the-contract-openly).

**Before.** `tools/mouth` held the training of the network that reads mouth shapes. `examples/game/author/kimodo` held the generation of the clerk's movement with a motion model. Both needed PyTorch, in different versions. No build called them. No rule said where such work belongs, and no check would have seen a build that began to need it.

**Now.** Both are in the [authoring repository](https://github.com/georgevibing/raysynapse-authoring/tree/f52516240edf0ded955fde2ea7125e116af61d77). The finished table, its expected values, the clips, the C++ reader and the Blender script that bakes movement stay here. [What a build needs](../../ARCHITECTURE.md#what-a-build-needs) names five kinds of dependencies, and the architecture test finds a training framework, a checkpoint or a fetch of that repository in what this one imports, declares, installs or downloads.

**Alternatives.**

- A submodule: every checkout would show it, and a build could begin to use it unnoticed.
- The same folders with a rule: no new repository, but the environments and the records of both workflows stay mixed with the tools of a build.
- A download during the build: a build would need the network and a second revision.

**Effect on games.** None on the picture, the sound or a public call. The numbers of the table and the clips are the same. An installed SDK with sound has one more file, `licenses/speech.txt`.

**Proof.** `check.py` of the authoring repository compares the table, the expected values and the clips of a checkout with their records. The first commit there holds the scripts exactly as they were here at [`632a58433`](https://github.com/georgevibing/raysynapse/tree/632a58433f86e6fad17078b7cec69e57c068b89d/tools/mouth).

**The way back.** `git revert` of the commit that removed the folders. No data, format or public call depends on the move.
