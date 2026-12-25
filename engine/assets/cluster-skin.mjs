// What clusters.mjs keeps for a mesh whose corners follow joints, and what a pose does to it.
//
// A corner has up to eight joints with weights that sum to one, so it stays between the places to which those joints
// would each take it. That holds for any matrices, from a clip, a blend or a simulation. A cluster therefore lies
// among the places that its own joints give its sphere.
//
// An error is judged as it was made, times the largest stretch of the joints, at the nearest of those places. Both only
// grow from a group to the simpler ones above it, so two versions change over together in every pose. A change of
// weight counts in the simplifier as the distance it can move a corner, about the size of the group.
import { MOST_JOINTS } from './cluster-pack.mjs';

export const WHOLE = 2047; // The sum of the stored weights of a corner. Each takes 11 bits.
const SLOTS = 8, CHANNELS = 23; // The simplifier takes 32 numbers a vertex, and nine have a use.

// Up to eight [joint, weight] with whole weights that sum to WHOLE, always in the same order. Corners at one place
// with the same joints then stay together to the last bit.
function settle(entries) {
  const joined = new Map();
  for (const [joint, weight] of entries) if (weight > 0) joined.set(joint, (joined.get(joint) ?? 0) + weight);
  const list = [...joined].sort((a, b) => b[1] - a[1] || a[0] - b[0]).slice(0, SLOTS), sum = list.reduce((n, [, w]) => n + w, 0);
  if (!(sum > 0 && sum < Infinity)) throw Error('A vertex of a skinned mesh has no weight');
  const parts = list.map(([joint, w]) => ({ joint, whole: Math.floor((w / sum) * WHOLE), rest: ((w / sum) * WHOLE) % 1 }));
  let left = WHOLE - parts.reduce((n, p) => n + p.whole, 0);
  for (const p of parts.toSorted((a, b) => b.rest - a.rest || a.joint - b.joint)) if (left > 0) { ++p.whole; --left; }
  return parts.filter((p) => p.whole).map((p) => [p.joint, p.whole]).sort((a, b) => b[1] - a[1] || a[0] - b[0]);
}

// The joints of the vertices of one mesh, for one call of clusterMesh, which adds those of new ones. `words` has 16 for each vertex as the rig importer writes
// them: eight joints as uint32, then their weights as float32.
export class Skin {
  constructor(words) {
    const real = new Float32Array(words.buffer, words.byteOffset, words.length);
    this.list = Array.from({ length: words.length / 16 }, (_, v) => settle(Array.from({ length: SLOTS }, (_, k) => [words[16 * v + k], real[16 * v + SLOTS + k]])));
  }
  add(entries) { this.list.push(entries); }
  same(v, entries) { return this.list[v].length === entries.length && this.list[v].every(([joint, w], k) => entries[k][0] === joint && entries[k][1] === w); }
  // The triangles of a cluster, apart where they follow too many joints for one. A triangle has at most 24.
  fit(index) {
    if (this.joints(index).size <= MOST_JOINTS) return [index];
    const parts = [];
    for (let t = 0; t < index.length; t += 3) {
      const own = index.subarray(t, t + 3), joints = this.joints(own);
      let part = parts.find((p) => p.joints.union(joints).size <= MOST_JOINTS);
      if (!part) parts.push(part = { joints: new Set(), list: [] });
      part.joints = part.joints.union(joints);
      part.list.push(...own);
    }
    return parts.map((p) => Uint32Array.from(p.list));
  }
  joints(index) {
    const out = new Set();
    for (const v of new Set(index)) for (const [joint] of this.list[v]) out.add(joint);
    return out;
  }
  // What the simplifier sees: the nine numbers a vertex in `extra`, and its weights. The strongest joints of the group
  // have a number each, and weaker ones share those.
  widen(vertices, extra, weights, reach) {
    const total = new Map();
    for (const v of vertices) for (const [joint, w] of this.list[v]) total.set(joint, (total.get(joint) ?? 0) + w);
    const own = [...total].sort((a, b) => b[1] - a[1] || a[0] - b[0]), slot = new Map(own.map(([joint], k) => [joint, 9 + (k % CHANNELS)]));
    if (own.length < 2) return { wide: 9, extra, weights };
    const wide = 9 + Math.min(own.length, CHANNELS), out = new Float32Array(vertices.length * wide);
    vertices.forEach((v, i) => {
      out.set(extra.subarray(9 * i, 9 * i + 9), wide * i);
      for (const [joint, w] of this.list[v]) out[wide * i + slot.get(joint)] += w / WHOLE;
    });
    return { wide, extra: out, weights: [...weights, ...Array(wide - 9).fill(reach)] };
  }
  // The joints of corners that the simplifier moved, as a function of `i` and the new positions: those of the nearest
  // point on the triangles before. They depend on the place alone, so corners that meet stay together.
  weave(vertices, local, before) {
    const first = this.list[vertices[0]];
    if (vertices.every((v) => this.same(v, first))) return () => first;
    const near = nearest(local, before), places = new Map();
    return (i, positions) => {
      const at = positions.subarray(3 * i, 3 * i + 3), key = at.join();
      if (!places.has(key)) places.set(key, settle(near(...at).flatMap(([c, share]) => this.list[vertices[c]].map(([joint, w]) => [joint, w * share]))));
      return places.get(key);
    };
  }
}

// Finds the nearest point on some triangles, as three corners and their shares.
function nearest(index, positions) {
  const balls = new Float64Array((index.length / 3) * 4); // One around every triangle, to pass over most of them.
  for (let t = 0, at = 0; t < index.length; t += 3, at += 4) {
    for (let k = 0; k < 3; ++k) balls[at + k] = (positions[3 * index[t] + k] + positions[3 * index[t + 1] + k] + positions[3 * index[t + 2] + k]) / 3;
    for (let c = 0; c < 3; ++c) balls[at + 3] = Math.max(balls[at + 3], Math.hypot(...[0, 1, 2].map((k) => positions[3 * index[t + c] + k] - balls[at + k])));
  }
  return (x, y, z) => {
    let best = Infinity, first = 0, shares = [1, 0, 0];
    for (let t = 0, at = 0; t < index.length; t += 3, at += 4) {
      const reach = Math.sqrt((balls[at] - x) ** 2 + (balls[at + 1] - y) ** 2 + (balls[at + 2] - z) ** 2) - balls[at + 3];
      if (reach > 0 && reach * reach >= best) continue;
      const [far, ...found] = onTriangle(positions, 3 * index[t], 3 * index[t + 1], 3 * index[t + 2], x, y, z);
      if (far < best) best = far, first = t, shares = found;
    }
    return shares.map((share, k) => [index[first + k], share]).filter(([, share]) => share > 0);
  };
}
// The square of the distance to the nearest point of a triangle, and the shares of its corners there.
function onTriangle(p, a, b, c, x, y, z) {
  const ab = [p[b] - p[a], p[b + 1] - p[a + 1], p[b + 2] - p[a + 2]], ac = [p[c] - p[a], p[c + 1] - p[a + 1], p[c + 2] - p[a + 2]];
  const along = (u, q) => u[0] * (x - p[q]) + u[1] * (y - p[q + 1]) + u[2] * (z - p[q + 2]);
  const end = (v, w) => {
    const [dx, dy, dz] = [0, 1, 2].map((k) => p[a + k] + v * ab[k] + w * ac[k]);
    return [(dx - x) ** 2 + (dy - y) ** 2 + (dz - z) ** 2, 1 - v - w, v, w];
  };
  const d1 = along(ab, a), d2 = along(ac, a), d3 = along(ab, b), d4 = along(ac, b), d5 = along(ab, c), d6 = along(ac, c);
  if (d1 <= 0 && d2 <= 0) return end(0, 0);
  if (d3 >= 0 && d4 <= d3) return end(1, 0);
  if (d6 >= 0 && d5 <= d6) return end(0, 1);
  const va = d3 * d6 - d5 * d4, vb = d5 * d2 - d1 * d6, vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) return end(d1 / (d1 - d3 || 1), 0);
  if (vb <= 0 && d2 >= 0 && d6 <= 0) return end(0, d2 / (d2 - d6 || 1));
  if (va <= 0 && d4 >= d3 && d5 >= d6) { const w = (d4 - d3) / (d4 - d3 + (d5 - d6) || 1); return end(1 - w, w); }
  return end(vb / (va + vb + vc), vc / (va + vb + vc));
}

// Poses, for tests and tools. The shader will do the same. `palette` has a matrix of three rows of four numbers for
// each joint, from the mesh as it was made to where the joint takes it now.
const row = (m, k, [x, y, z]) => m[4 * k] * x + m[4 * k + 1] * y + m[4 * k + 2] * z + m[4 * k + 3];
const named = (palette, joints) => (joints.length <= MOST_JOINTS ? joints : palette.map((_, joint) => joint));
export const posed = (palette, entries, at) => [0, 1, 2].map((k) => entries.reduce((n, [joint, w]) => n + (w / WHOLE) * row(palette[joint], k, at), 0));

// A box around everything that these joints can make of a sphere.
export function posedBox(palette, joints, [x, y, z, r]) {
  const low = [Infinity, Infinity, Infinity], high = low.map((v) => -v);
  for (const joint of named(palette, joints))
    for (let k = 0; k < 3; ++k) {
      const m = palette[joint], middle = row(m, k, [x, y, z]), half = r * Math.hypot(m[4 * k], m[4 * k + 1], m[4 * k + 2]);
      low[k] = Math.min(low[k], middle - half);
      high[k] = Math.max(high[k], middle + half);
    }
  return { low, high };
}
// The largest stretch of a matrix, or a little more.
function stretch(m) {
  const dot = (a, b) => [0, 1, 2].reduce((n, k) => n + m[4 * k + a] * m[4 * k + b], 0);
  return Math.sqrt(Math.max(...[0, 1, 2].map((a) => [0, 1, 2].reduce((n, b) => n + Math.abs(dot(a, b)), 0))));
}
// The clusters that the graphics card should pick in a pose. `view` gives the depth of a point as a row of four numbers.
// A unit at depth one covers `focal` pixels and `limit` pixels of error are allowed.
export function pickPosed({ clusters, groups }, palette, view, focal, limit) {
  const fits = groups.map(({ joints, sphere: [x, y, z, r], error }) => {
    let near = Infinity, far = -Infinity, longer = 0;
    for (const joint of named(palette, joints)) {
      const m = palette[joint], middle = [0, 1, 2].reduce((n, k) => n + view[k] * row(m, k, [x, y, z]), view[3]);
      const half = r * Math.hypot(...[0, 1, 2].map((c) => [0, 1, 2].reduce((n, k) => n + view[k] * m[4 * k + c], 0)));
      near = Math.min(near, middle - half);
      far = Math.max(far, middle + half);
      longer = Math.max(longer, stretch(m));
    }
    return error * longer * focal <= limit * (near > 0 ? near : far < 0 ? -far : 0);
  });
  return clusters.flatMap((c, id) => ((c.from < 0 || fits[c.from]) && !fits[c.group] ? [id] : []));
}
