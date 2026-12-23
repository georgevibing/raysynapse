// SPDX-License-Identifier: MIT
// Tangents for normal maps, by MikkTSpace. Its library stops when every triangle has two equal
// corners. Tools leave such meshes behind, and nobody sees them, so any direction will do.
import { generateTangents as generate } from 'mikktspace';

export function generateTangents(positions, normals, uvs) {
  const same = (a, b) => positions[a] === positions[b] && positions[a + 1] === positions[b + 1] && positions[a + 2] === positions[b + 2];
  for (let i = 0; i + 8 < positions.length; i += 9)
    if (!same(i, i + 3) && !same(i + 3, i + 6) && !same(i + 6, i)) return generate(positions, normals, uvs);
  return new Float32Array((positions.length / 3) * 4).map((_, i) => Number(i % 4 === 0 || i % 4 === 3));
}
