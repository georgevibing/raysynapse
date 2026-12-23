# SPDX-License-Identifier: MIT
"""Packs the pictures of sky.py and sea.py into sheets.glb. Each material there carries the maps of one shader.

    python sheets.py PICTURE_FOLDER OUT.glb"""
import os
import sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kit import Glb

folder, target = sys.argv[1:3]
g = Glb()
maps = {name: g.file(os.path.join(folder, name + '.webp')) for name in ('planet', 'rays', 'waves', 'foam', 'drops')}
corner = np.float32([[0, 0, 0], [1, 0, 0], [0, 0, 1]])
for name, more in (('Sky', dict(base=maps['planet'])), ('Aurora', dict(orm=maps['rays'])), ('Water', dict(normal=maps['waves'], orm=maps['foam'])),
                   ('Spray', dict(base=maps['drops'], orm=maps['foam'], blend=True))):
    g.mesh(name, g.material(name, **more), corner, [0, 2, 1], np.float32([[0, 1, 0]] * 3), corner[:, ::2])
g.save(target)
