import { MeshoptEncoder, MeshoptSimplifier } from 'meshoptimizer';
import { reorder } from './triangle-order.mjs';

export const LEVEL_LIMIT = 6; // Most simpler versions of one draw.
const FEWEST = 64; // Fewest triangles of a version.
const MOST = 0.05; // Largest error of one step, relative to the size of the mesh.

// Each version has at most half the triangles of the previous one. `error` bounds the distance of its surface from the
// original in mesh units. Normals, UVs and colours count as distance too, which preserves creases and seams longer than
// flat parts. `vertex` is interleaved as in geometry.mjs.
// skinned.mjs also passes `moves`, more values per vertex that count as distance, `held`, a flag for each vertex that
// must stay, and `judge`, which measures the error of some triangles that the simplifier cannot evaluate.
export function simplerLevels(vertex, indices, first = 0, { moves = null, held = null, judge = null } = {}) {
  if (indices.length < 6 * FEWEST) return [];
  const wide = 9 + (moves?.wide ?? 0), count = vertex.length / 16, positions = new Float32Array(count * 3), extra = new Float32Array(count * wide);
  for (let i = 0; i < count; ++i) {
    const v = vertex.subarray(i * 16, i * 16 + 16);
    positions.set(v.subarray(0, 3), i * 3);
    extra.set(v.subarray(3, 8), i * wide);
    extra.set(v.subarray(12, 16), i * wide + 5);
    if (moves) extra.set(moves.values.subarray(i * moves.wide, (i + 1) * moves.wide), i * wide + 9);
  }
  const scale = MeshoptSimplifier.getScale(positions, 3), levels = [], weights = Array(9).fill(0.5);
  if (moves) weights.push(...Array(moves.wide).fill(moves.weight / scale));
  let from = Uint32Array.from(indices, (i) => i - first), error = 0;
  while (levels.length < LEVEL_LIMIT && from.length >= 6 * FEWEST) {
    const [next, stray] = MeshoptSimplifier.simplifyWithAttributes(
      from, positions, 3, extra, wide, weights, held, Math.floor(from.length / 6) * 3, judge ? 1e30 : MOST);
    if (!next.length || next.length > 0.85 * from.length) break;
    error += stray * scale; // Each step measures from the previous version.
    if (judge) error = Math.max(error, judge(next));
    if (judge && error > MOST * scale) break;
    from = next;
    levels.push({ index: Uint32Array.from(reorder(next), (i) => i + first), error });
  }
  return levels;
}

export const simplifierReady = Promise.all([MeshoptSimplifier.ready, MeshoptEncoder.ready]); // `reorder` needs the second one.
