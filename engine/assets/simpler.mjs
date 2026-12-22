import { MeshoptSimplifier } from 'meshoptimizer';
import { reorder } from './triangle-order.mjs';

export const LEVEL_LIMIT = 6; // Simpler versions of one draw.
const FEWEST = 64; // Triangles worth keeping apart.

// Each version has at most half the triangles of the one before. `error` bounds how far its surface
// strays from the original in mesh units. Normals, UVs and colours count as distance too, so a crease
// or a seam lasts longer than a flat part. `vertex` is interleaved as in geometry.mjs.
export function simplerLevels(vertex, indices, first = 0) {
  if (indices.length < 6 * FEWEST) return [];
  const count = vertex.length / 16, positions = new Float32Array(count * 3), extra = new Float32Array(count * 9);
  for (let i = 0; i < count; ++i) {
    const v = vertex.subarray(i * 16, i * 16 + 16);
    positions.set(v.subarray(0, 3), i * 3);
    extra.set(v.subarray(3, 8), i * 9);
    extra.set(v.subarray(12, 16), i * 9 + 5);
  }
  const scale = MeshoptSimplifier.getScale(positions, 3), levels = [];
  let from = Uint32Array.from(indices, (i) => i - first), error = 0;
  while (levels.length < LEVEL_LIMIT && from.length >= 6 * FEWEST) {
    const [next, stray] = MeshoptSimplifier.simplifyWithAttributes(
      from, positions, 3, extra, 9, [0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5], null, Math.floor(from.length / 6) * 3, 0.05);
    if (!next.length || next.length > 0.85 * from.length) break;
    error += stray * scale; // Each step measures from the version before it.
    from = next;
    levels.push({ index: Uint32Array.from(reorder(next), (i) => i + first), error });
  }
  return levels;
}

export const simplifierReady = MeshoptSimplifier.ready;
