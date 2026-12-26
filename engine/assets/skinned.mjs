// Clusters and simpler versions for the parts of a model that follow joints. The rig importer calls it for every model.
// See docs/engineering/virtual-characters.md.
import assert from 'node:assert/strict';
import { clusterMesh, clustersReady, dense } from './clusters.mjs';
import { packClusters } from './cluster-pack.mjs';
import { Skin, WHOLE, nearest } from './cluster-skin.mjs';
import { simplerLevels, simplifierReady } from './simpler.mjs';

const POSES = 7; // Three numbers each, beside the nine of simpler.mjs. The simplifier takes 32 a vertex.
const POINTS = 2000; // Of a part, to measure its versions at.
const BENT = 8; // Straying in those poses counts so many times as much as at rest. Chosen on two real models.
const TILT = .4; // The tangent of half the largest turn about one axis, about 45 degrees.

// A skeleton in a few poses. Every joint turns at random about its own place and takes along what hangs on it. The
// poses are the same in every run and on every machine. Returns a matrix of three rows of four numbers for each joint
// of `skin` and pose, from the mesh as it was made to where the joint takes it.
export function sway(bones, bindings, skin) {
  const at = new Map(), made = new Map();
  for (let j = skin.first; j < skin.first + (skin.count ?? 1); ++j) if (!at.has(bindings[j].bone)) at.set(bindings[j].bone, j);
  const above = (bone) => { for (let b = bones[bone].parent; b >= 0; b = bones[b].parent) if (at.has(b)) return at.get(b); return -1; };
  const pose = (joint) => {
    if (made.has(joint)) return made.get(joint);
    const { bone, matrix: m } = bindings[joint], parent = above(bone), from = at.get(bone) !== joint ? pose(at.get(bone)) : parent >= 0 ? pose(parent) : null;
    // The place that the inverse bind matrix takes to zero.
    const [a, b, c] = [[m[0], m[4], m[8]], [m[1], m[5], m[9]], [m[2], m[6], m[10]]], t = [-m[12], -m[13], -m[14]];
    const cross = (u, v) => [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]];
    const [p, q, r] = [cross(b, c), cross(c, a), cross(a, b)], size = a[0] * p[0] + a[1] * p[1] + a[2] * p[2];
    const place = [0, 1, 2].map((k) => (t[0] * p[k] + t[1] * q[k] + t[2] * r[k]) / size);
    let seed = (bone * 7919 + 1) % 2147483647;
    const next = () => (seed = (seed * 48271) % 2147483647) / 2147483647 - .5;
    next(); next();
    const out = Array.from({ length: POSES }, (_, n) => {
      const [x, y, z] = [next(), next(), next()].map((v) => 2 * TILT * v), s = 2 / (1 + x * x + y * y + z * z);
      const turn = [[1 - s * (y * y + z * z), s * (x * y - z), s * (x * z + y)], [s * (x * y + z), 1 - s * (x * x + z * z), s * (y * z - x)], [s * (x * z - y), s * (y * z + x), 1 - s * (x * x + y * y)]];
      const own = turn.map((row, k) => [...row, place[k] - row[0] * place[0] - row[1] * place[1] - row[2] * place[2]]);
      if (!from) return own;
      return from[n].map((row) => [0, 1, 2, 3].map((k) => row[0] * own[0][k] + row[1] * own[1][k] + row[2] * own[2][k] + (k === 3 ? row[3] : 0)));
    });
    made.set(joint, out);
    return out;
  };
  for (let j = skin.first; j < skin.first + (skin.count ?? 1); ++j) pose(j);
  return made;
}

// How far each vertex goes in those poses, for the simplifier. In one pose alone a long edge across a joint costs
// nothing, and it cuts the corner once the joint bends.
function moves(vertex, list, poses) {
  const wide = 3 * POSES, out = new Float32Array(list.length * wide);
  list.forEach((entries, v) => {
    const x = vertex[16 * v], y = vertex[16 * v + 1], z = vertex[16 * v + 2];
    for (let n = 0; n < POSES; ++n)
      for (let k = 0; k < 3; ++k) {
        let sum = -vertex[16 * v + k];
        for (const [joint, w] of entries) { const row = poses.get(joint)[n][k]; sum += (w / WHOLE) * (row[0] * x + row[1] * y + row[2] * z + row[3]); }
        out[v * wide + 3 * n + k] = sum;
      }
  });
  return { wide, values: out, weight: BENT / Math.sqrt(POSES) };
}

// How far a version strays from the mesh in those poses: 99 of 100 points stay closer in each of them. A point is held
// against the one that was nearest before the joints moved. `values` are those of moves().
function strays(vertex, index, { wide, values }) {
  const count = vertex.length / 16, positions = new Float32Array(3 * count), step = Math.max(1, Math.floor(count / POINTS)), all = Array.from({ length: POSES + 1 }, () => []);
  for (let v = 0; v < count; ++v) positions.set(vertex.subarray(16 * v, 16 * v + 3), 3 * v);
  const near = nearest(index, positions);
  for (let v = 0; v < count; v += step) {
    const at = positions.subarray(3 * v, 3 * v + 3), corners = near(...at), off = [0, 1, 2].map((k) => corners.reduce((n, [c, share]) => n - share * positions[3 * c + k], at[k]));
    all[POSES].push(Math.hypot(...off));
    for (let n = 0; n < POSES; ++n) all[n].push(Math.hypot(...off.map((d, k) => corners.reduce((sum, [c, share]) => sum - share * values[wide * c + 3 * n + k], d + values[wide * v + 3 * n + k]))));
  }
  return Math.max(...all.map((list) => list.sort((a, b) => a - b)[Math.floor(.99 * (list.length - 1))]));
}

// Which vertices of each part share their place with another part.
function meets(parts) {
  const places = new Map(), find = (vertex, i) => { // Text of three numbers as a key would take longer than the rest.
    const [x, y, z] = [vertex[16 * i], vertex[16 * i + 1], vertex[16 * i + 2]], key = x + y * 1013.7 + z * 1000003.3;
    if (!places.has(key)) places.set(key, []);
    const near = places.get(key);
    let place = near.find((p) => p.x === x && p.y === y && p.z === z);
    if (!place) near.push(place = { x, y, z, part: -1, shared: 0 });
    return place;
  };
  const found = parts.map(({ vertex }, part) => Array.from({ length: vertex.length / 16 }, (_, i) => {
    const place = find(vertex, i);
    if (place.part >= 0 && place.part !== part) place.shared = 1;
    place.part = part;
    return place;
  }));
  return found.map((list) => Uint8Array.from(list, (place) => place.shared));
}

// Puts the vertices of the simplest version first, then those that the next one adds, and those of the mesh alone last.
// A device then poses the start of a part for a version of it. The triangles keep their order, so nothing looks
// different, and each part of the list keeps the order that it had. `weights` has sixteen words a vertex.
export function simplestFirst({ vertex, index, start, weights, levels }) {
  const count = vertex.length / 16, rank = new Uint8Array(count);
  levels.forEach(({ index: list }, k) => { for (const i of list) rank[i - start] = k + 1; });
  const order = Uint32Array.from({ length: count }, (_, i) => i).sort((a, b) => rank[b] - rank[a] || a - b), place = new Uint32Array(count);
  order.forEach((from, to) => { place[from] = to; });
  for (const list of [vertex, weights]) {
    const old = list.slice();
    order.forEach((from, to) => list.set(old.subarray(16 * from, 16 * from + 16), 16 * to));
  }
  for (const list of [index, ...levels.map((level) => level.index)]) for (let i = 0; i < list.length; ++i) list[i] = start + place[list[i] - start];
}

// Adds `clusters` and `levels` to every part, as writePack takes them, and rounds its `weights` to those that the
// clusters store, so that all versions of a part follow its joints alike. A model without any keeps its exact weights.
// A part has `vertex` and `index` as interleave() makes them, with indices from `start`, sixteen words of `weights` a
// vertex and its `skin`, the first of its bindings and how many. `blends` marks a surface that is seen through, which
// keeps its order and its triangles. `shaped` lists the vertices that a blend shape moves. They stay as they are, and
// such a part gets no clusters.
// `virtualGeometry` makes clusters for all other parts, for none, or for detailed ones.
export async function skinnedDetail(parts, bones, bindings, virtualGeometry = 'auto') {
  assert(['auto', true, false].includes(virtualGeometry), "Expected virtualGeometry to be 'auto', true or false");
  await Promise.all([clustersReady, simplifierReady]);
  const skeletons = new Map(), held = meets(parts), exact = parts.map((part) => part.weights);
  for (const [p, part] of parts.entries()) {
    const { vertex, index, start, skin, blends, shaped } = part, joints = new Skin(part.weights), list = joints.list.slice();
    part.weights = joints.words();
    if (blends) continue;
    if (!shaped.length && (virtualGeometry === 'auto' ? dense(vertex, index, start) : virtualGeometry)) {
      const made = clusterMesh(vertex, index, start, held[p], joints);
      if (made) part.clusters = packClusters(made);
    }
    if (!skeletons.has(skin.first)) skeletons.set(skin.first, sway(bones, bindings, skin));
    const still = held[p].slice();
    for (const v of shaped) still[v - start] = 1;
    const bent = moves(vertex, list, skeletons.get(skin.first));
    part.levels = simplerLevels(vertex, index, start, { moves: bent, held: still, judge: (simpler) => strays(vertex, simpler, bent) });
    // The entries of a blend shape name their vertices, and a body with shapes is posed whole.
    if (part.levels.length && !shaped.length) simplestFirst(part);
  }
  if (!parts.some((part) => part.clusters || part.levels?.length)) parts.forEach((part, p) => { part.weights = exact[p]; });
}
