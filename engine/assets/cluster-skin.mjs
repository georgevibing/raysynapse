// What clusters.mjs keeps for a mesh whose corners follow joints, and what a pose does to it.
//
// A corner has up to eight joints with weights that sum to one, so it stays between the places to which those joints
// would each take it. That holds for any matrices, from a clip, a blend or a simulation. A cluster therefore lies
// among the places that its own joints give its sphere.
//
// An error is judged as it was made, times the largest stretch of the joints, at the nearest of those places. Both only
// grow from a group to the simpler ones above it, so two versions change over together in every pose. The simplifier
// sees the mesh bent in several ways, so its error holds for joints that bend against each other by about 40 degrees.
import { MOST_JOINTS } from './cluster-pack.mjs';

export const WHOLE = 2047; // The sum of the stored weights of a corner. Each takes 11 bits.
const SLOTS = 8, POSES = 7; // The simplifier takes 32 numbers a vertex. Nine have a use, and a pose is three more.
const TILT = .4; // The tangent of half the largest turn about one axis.

// How a joint moves in those poses: seven times three rows, a turn less no turn, and a shift in parts of a length. They
// are random, the same in every run and on every machine, and alike for the same joint everywhere in a mesh. A joint
// turns by about 45 degrees. DeCoro and Rusinkiewicz (2005) sum the error over sampled poses in the same way.
function trials(joint) {
  let seed = (joint * 7919 + 1) % 2147483647;
  const next = () => (seed = (seed * 48271) % 2147483647) / 2147483647 - .5;
  next(); next();
  return Array.from({ length: POSES }).flatMap(() => {
    const [x, y, z] = [next(), next(), next()].map((n) => 2 * TILT * n), s = 2 / (1 + x * x + y * y + z * z);
    return [[-s * (y * y + z * z), s * (x * y - z), s * (x * z + y), next()], [s * (x * y + z), -s * (x * x + z * z), s * (y * z - x), next()], [s * (x * z - y), s * (y * z + x), -s * (x * x + y * y), next()]];
  });
}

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

// The joints of the vertices of one mesh, for one call of clusterMesh, which adds those of new ones. `words` has 16 for
// each vertex as the rig importer writes them: eight joints as uint32, then their weights as float32.
export class Skin {
  constructor(words) {
    const real = new Float32Array(words.buffer, words.byteOffset, words.length);
    this.list = Array.from({ length: words.length / 16 }, (_, v) => settle(Array.from({ length: SLOTS }, (_, k) => [words[16 * v + k], real[16 * v + SLOTS + k]])));
  }
  add(entries) { this.list.push(entries); }
  // The same sixteen words a vertex with the weights as they are stored here.
  words() {
    const out = new Uint32Array(this.list.length * 2 * SLOTS), real = new Float32Array(out.buffer);
    this.list.forEach((entries, v) => entries.forEach(([joint, w], k) => { out[2 * SLOTS * v + k] = joint; real[2 * SLOTS * v + SLOTS + k] = w / WHOLE; }));
    return out;
  }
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
  // What the simplifier sees: the nine numbers a vertex in `extra`, and its place in some poses. In one pose alone a long
  // edge across a joint costs nothing, and it is a chord of the curve once the joint bends. `reach` is about the size of
  // the group, and `scale` what the simplifier divides places by.
  widen(vertices, extra, weights, positions, reach, scale) {
    const joints = this.joints(vertices), moves = new Map([...joints].map((joint) => [joint, trials(joint)]));
    if (joints.size < 2) return { wide: 9, extra, weights };
    const wide = 9 + 3 * POSES, out = new Float32Array(vertices.length * wide), middle = [0, 1, 2].map((k) => {
      let low = Infinity, high = -Infinity;
      for (let i = k; i < positions.length; i += 3) low = Math.min(low, positions[i]), high = Math.max(high, positions[i]);
      return (low + high) / 2;
    });
    vertices.forEach((v, i) => {
      out.set(extra.subarray(9 * i, 9 * i + 9), wide * i);
      const at = middle.map((m, k) => positions[3 * i + k] - m);
      for (const [joint, w] of this.list[v])
        moves.get(joint).forEach((m, k) => { out[wide * i + 9 + k] += (w / WHOLE) * (m[0] * at[0] + m[1] * at[1] + m[2] * at[2] + m[3] * reach); });
    });
    return { wide, extra: out, weights: [...weights, ...Array(3 * POSES).fill(1 / Math.sqrt(POSES) / scale)] };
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

// Finds the nearest point on some triangles, as three corners and their shares. Of triangles that are equally near it
// takes the first one. The triangles lie in a tree of boxes, sorted along a curve that keeps neighbours together.
const LEAF = 4;
export function nearest(index, positions) {
  const count = index.length / 3, low = [Infinity, Infinity, Infinity], high = low.map((v) => -v);
  for (const c of index) for (let k = 0; k < 3; ++k) { const v = positions[3 * c + k]; if (v < low[k]) low[k] = v; if (v > high[k]) high[k] = v; }
  const cell = 1023 / (Math.max(high[0] - low[0], high[1] - low[1], high[2] - low[2]) || 1), keys = new Float64Array(count);
  const spread = (v) => { v = (v | (v << 16)) & 0x30000ff; v = (v | (v << 8)) & 0x300f00f; v = (v | (v << 4)) & 0x30c30c3; return (v | (v << 2)) & 0x9249249; };
  for (let t = 0; t < count; ++t) {
    let key = 0;
    for (let k = 0; k < 3; ++k) key += spread(((positions[3 * index[3 * t] + k] + positions[3 * index[3 * t + 1] + k] + positions[3 * index[3 * t + 2] + k]) / 3 - low[k]) * cell) * 2 ** k;
    keys[t] = key * 2 ** 22 + t; // 30 bits of the curve, and the triangle.
  }
  keys.sort();
  const order = Uint32Array.from(keys, (key) => key % 2 ** 22), leaves = 2 ** Math.ceil(Math.log2(Math.max(1, count / LEAF))), box = new Float64Array(12 * leaves).fill(Infinity);
  // Node i has the nodes 2i and 2i + 1 below it. The high side is stored with its sign turned.
  for (let i = 0; i < count; ++i) for (let c = 0, at = 6 * (leaves + Math.floor(i / LEAF)); c < 3; ++c) for (let k = 0; k < 3; ++k) {
    const v = positions[3 * index[3 * order[i] + c] + k];
    if (v < box[at + k]) box[at + k] = v;
    if (-v < box[at + k + 3]) box[at + k + 3] = -v;
  }
  for (let i = leaves - 1; i > 0; --i) for (let k = 0; k < 6; ++k) box[6 * i + k] = Math.min(box[12 * i + k], box[12 * i + 6 + k]);
  const away = (node, x, y, z) => {
    const at = 6 * node, dx = Math.max(box[at] - x, x + box[at + 3], 0), dy = Math.max(box[at + 1] - y, y + box[at + 4], 0), dz = Math.max(box[at + 2] - z, z + box[at + 5], 0);
    return (dx * dx + dy * dy + dz * dz) * (1 - 1e-9);
  };
  const nodes = new Uint32Array(64), far = new Float64Array(64), found = [0, 0, 0, 0];
  return (x, y, z) => {
    let best = Infinity, first = 0, one = 1, two = 0, three = 0, top = 1;
    nodes[0] = 1, far[0] = 0;
    while (top) {
      const node = nodes[--top];
      if (far[top] > best) continue;
      if (node >= leaves) {
        for (let i = (node - leaves) * LEAF, end = Math.min(count, i + LEAF); i < end; ++i) {
          const t = 3 * order[i];
          onTriangle(positions, 3 * index[t], 3 * index[t + 1], 3 * index[t + 2], x, y, z, found);
          if (found[0] < best || (found[0] === best && t < first)) best = found[0], first = t, one = found[1], two = found[2], three = found[3];
        }
        continue;
      }
      let near = 2 * node, other = near + 1, a = away(near, x, y, z), b = away(other, x, y, z);
      if (b < a) { [near, other] = [other, near]; [a, b] = [b, a]; }
      if (b <= best) nodes[top] = other, far[top++] = b;
      if (a <= best) nodes[top] = near, far[top++] = a;
    }
    return [one, two, three].map((share, k) => [index[first + k], share]).filter(([, share]) => share > 0);
  };
}
// Writes the square of the distance to the nearest point of a triangle, and the shares of its corners there.
function onTriangle(p, a, b, c, x, y, z, out) {
  const ax = p[a], ay = p[a + 1], az = p[a + 2], bx = p[b], by = p[b + 1], bz = p[b + 2], cx = p[c], cy = p[c + 1], cz = p[c + 2];
  const ux = bx - ax, uy = by - ay, uz = bz - az, vx = cx - ax, vy = cy - ay, vz = cz - az;
  const d1 = ux * (x - ax) + uy * (y - ay) + uz * (z - az), d2 = vx * (x - ax) + vy * (y - ay) + vz * (z - az);
  const d3 = ux * (x - bx) + uy * (y - by) + uz * (z - bz), d4 = vx * (x - bx) + vy * (y - by) + vz * (z - bz);
  const d5 = ux * (x - cx) + uy * (y - cy) + uz * (z - cz), d6 = vx * (x - cx) + vy * (y - cy) + vz * (z - cz);
  const va = d3 * d6 - d5 * d4, vb = d5 * d2 - d1 * d6, vc = d1 * d4 - d3 * d2;
  let v = 0, w = 0;
  if (d1 <= 0 && d2 <= 0) ;
  else if (d3 >= 0 && d4 <= d3) v = 1;
  else if (d6 >= 0 && d5 <= d6) w = 1;
  else if (vc <= 0 && d1 >= 0 && d3 <= 0) v = d1 / (d1 - d3 || 1);
  else if (vb <= 0 && d2 >= 0 && d6 <= 0) w = d2 / (d2 - d6 || 1);
  else if (va <= 0 && d4 >= d3 && d5 >= d6) w = (d4 - d3) / (d4 - d3 + (d5 - d6) || 1), v = 1 - w;
  else v = vb / (va + vb + vc), w = vc / (va + vb + vc);
  const dx = ax + v * ux + w * vx - x, dy = ay + v * uy + w * vy - y, dz = az + v * uz + w * vz - z;
  out[0] = dx * dx + dy * dy + dz * dz, out[1] = 1 - v - w, out[2] = v, out[3] = w;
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
