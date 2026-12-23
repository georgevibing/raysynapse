# SPDX-License-Identifier: MIT
"""Build the Night Shift models with Blender 5.1.

    blender -b --factory-startup --python examples/game/author/crew.py -- OUT [--cloth]

Writes OUT/props.glb and OUT/clerk.glb. build.mjs compiles them for the player. --cloth simulates
the coat first and stores it in cloth.bin.
"""
from pathlib import Path
import sys
import time

import bpy

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import kit  # noqa: E402

args = sys.argv[sys.argv.index('--') + 1:]
out = Path(args[0]).resolve()
out.mkdir(parents=True, exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
start = time.time()
import clerk  # noqa: E402
import coat  # noqa: E402
import props  # noqa: E402

if '--cloth' in args:
    coat.store()
models = clerk.build(out)
kit.write(out / 'props.glb', [*props.build(), *models])
print(f'Crew ready in {time.time() - start:.0f} s')
