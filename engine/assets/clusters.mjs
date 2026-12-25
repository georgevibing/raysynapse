import { MeshoptClusterizer, MeshoptEncoder, MeshoptSimplifier } from 'meshoptimizer';

// Split a mesh into clusters of up to 128 triangles that each choose their own detail. Neighbouring
// clusters are simplified in groups whose borders stay as they are, and the result is split again,
// until little is left. A cluster draws while its own error is small enough on screen and that of its
// group, once simplified, is not. All clusters made from a group carry the group's number, so the two
// versions change over together and always meet their neighbours without a gap.
export const CLUSTER_TRIANGLES = 128;
const CORNERS = 128, GROUP = 16, GROUP_LIMIT = 24, SKIN_LIMIT = 20, STUCK = 0.85;
// What else changes counts as distance too. A surface that turns by an angle over the length of a triangle
// ends up that angle times that length away, so directions and colours weigh by the size of the triangles.
// Texture coordinates weigh by the length they cover.
const TURN = 2, SLIDE = 0.5;
// Weight on another joint moves a corner by as much as the joints part, which is about the radius of the group.
const BEND = 1;
// The simplifier reports the mean error of what it moved, and only of its last step. A picture shows the largest,
// and light shows it before the outline does. With this factor one pixel looks as one pixel of the detail levels.
const SEEN = 8;
// A group is leaves rather than a surface when its separate pieces are this small on average, in triangles.
const LEAF = 24, MOST_GROWTH = 2, SEEN_LEAF = 4; // A crowd of leaves hides what each of them loses.

export const clustersReady = Promise.all([MeshoptClusterizer.ready, MeshoptSimplifier.ready, MeshoptEncoder.ready]);

// The vertices of the mesh and those that simplifying adds. `at` has one number for every place.
// Vertices apart only in normal, UV or colour share it. `extra` has the mean normal of what a vertex stands
// for, which is shorter than one on a rough surface, and `normals` the one that draws.
class Vertices {
  constructor(vertex) {
    this.count = 0;
    this.grow(vertex.length / 16);
    for (let i = 0; i < vertex.length / 16; ++i) this.add(vertex.subarray(16 * i, 16 * i + 16));
  }
  grow(room) {
    const wider = (old, width, Kind) => { const out = new Kind(room * width); if (old) out.set(old.subarray(0, this.count * width)); return out; };
    this.positions = wider(this.positions, 3, Float32Array);
    this.extra = wider(this.extra, 9, Float32Array); // Normal, UV and colour.
    this.normals = wider(this.normals, 3, Float32Array);
    this.tangents = wider(this.tangents, 4, Float32Array);
    this.at = wider(this.at, 1, Uint32Array);
    this.room = room;
  }
  add(v, mean = v.subarray(3, 6)) {
    if (this.count === this.room) this.grow(Math.max(64, 2 * this.room));
    const i = this.count++;
    this.positions.set(v.subarray(0, 3), 3 * i);
    this.normals.set(v.subarray(3, 6), 3 * i);
    this.extra.set(mean, 9 * i);
    this.extra.set(v.subarray(6, 8), 9 * i + 3);
    this.extra.set(v.subarray(12, 16), 9 * i + 5);
    this.tangents.set(v.subarray(8, 12), 4 * i);
    const key = `${v[0] + 0},${v[1] + 0},${v[2] + 0}`; // -0 is 0.
    let id = this.ids.get(key);
    if (id === undefined) this.ids.set(key, id = this.ids.size);
    this.at[i] = id;
    return i;
  }
  // Interleaved as in geometry.mjs.
  get(i, out = new Float32Array(16), to = 0) {
    out.set(this.positions.subarray(3 * i, 3 * i + 3), to);
    out.set(this.normals.subarray(3 * i, 3 * i + 3), to + 3);
    out.set(this.extra.subarray(9 * i + 3, 9 * i + 5), to + 6);
    out.set(this.tangents.subarray(4 * i, 4 * i + 4), to + 8);
    out.set(this.extra.subarray(9 * i + 5, 9 * i + 9), to + 12);
    return out;
  }
  ids = new Map();
}

// A sphere around spheres, rounded so that it still holds them as 32-bit numbers.
function around(spheres) {
  const centers = new Float32Array(spheres.length * 3), radii = new Float32Array(spheres.length);
  spheres.forEach(([x, y, z, r], i) => { centers.set([x, y, z], 3 * i); radii[i] = r; });
  const s = MeshoptClusterizer.computeSphereBounds(centers, 3, radii, 1), c = [s.centerX, s.centerY, s.centerZ].map(Math.fround);
  const reach = Math.max(...spheres.map(([x, y, z, r]) => Math.hypot(x - c[0], y - c[1], z - c[2]) + r));
  return [...c, Math.fround(reach * (1 + 2 ** -20))];
}

const sorted = (set) => [...set].sort((a, b) => a - b);
// Half of the largest side of a box around some positions.
const radius = (positions) => Math.max(...[0, 1, 2].map((k) => {
  let low = Infinity, high = -Infinity;
  for (let i = k; i < positions.length; i += 3) low = Math.min(low, positions[i]), high = Math.max(high, positions[i]);
  return (high - low) / 2;
}));

const surface = (index, positions) => {
  let sum = 0;
  for (let t = 0; t < index.length; t += 3) {
    const [a, b, c] = index.subarray(t, t + 3), p = (k) => [positions[3 * b + k] - positions[3 * a + k], positions[3 * c + k] - positions[3 * a + k]], [x, y, z] = [p(0), p(1), p(2)];
    sum += Math.hypot(y[0] * z[1] - z[0] * y[1], z[0] * x[1] - x[0] * z[1], x[0] * y[1] - y[0] * x[1]) / 2;
  }
  return sum;
};

// Which separate piece each vertex belongs to, and how many the triangles make. `at` is a number for every place.
function pieces(index, at) {
  const parent = new Map(), root = (a) => { let r = a; while (parent.get(r) !== r) r = parent.get(r); while (parent.get(a) !== r) { const up = parent.get(a); parent.set(a, r); a = up; } return r; };
  for (const v of index) if (!parent.has(at(v))) parent.set(at(v), at(v));
  for (let t = 0; t < index.length; t += 3) for (const k of [1, 2]) parent.set(root(at(index[t + k])), root(at(index[t])));
  const of = new Map();
  for (const v of index) if (!of.has(v)) of.set(v, root(at(v)));
  return { of, count: new Set(of.values()).size };
}

// Leaves and blades of grass vanish one by one when they are simplified, and a tree would grow thin in the distance.
// Those that stay grow about their middle until they cover as much as before. Returns how far that moved a vertex.
function fill(simpler, moved, lock, at, before) {
  const now = surface(simpler, moved.positions), grow = Math.min(MOST_GROWTH, Math.sqrt(before / now));
  if (!(now > 0) || !(grow > 1.01)) return 0;
  const { of } = pieces(simpler, at), whole = new Map();
  for (const [v, id] of of) {
    if (!whole.has(id)) whole.set(id, { middle: [0, 0, 0], count: 0, held: false });
    const p = whole.get(id);
    for (let k = 0; k < 3; ++k) p.middle[k] += moved.positions[3 * v + k];
    ++p.count;
    p.held ||= lock[v] !== 0;
  }
  let far = 0;
  for (const [v, id] of of) {
    const { middle, count, held } = whole.get(id);
    if (held) continue;
    const step = middle.map((m, k) => (grow - 1) * (moved.positions[3 * v + k] - m / count));
    step.forEach((s, k) => { moved.positions[3 * v + k] += s; });
    far = Math.max(far, Math.hypot(...step));
  }
  return far;
}

// Whether clusters pay for the room they take when nobody asks for them. Below these numbers of triangles the detail
// levels look and cost the same, except for loose leaves and grass, which lose more in them.
const DENSE = 10000, DENSE_LEAVES = 1000;
export function dense(vertex, indices, first = 0) {
  const triangles = indices.length / 3;
  if (triangles >= DENSE || triangles < DENSE_LEAVES) return triangles >= DENSE;
  const ids = new Map(), at = new Map();
  for (const i of indices) {
    if (at.has(i)) continue;
    const p = 16 * (i - first), key = `${vertex[p] + 0},${vertex[p + 1] + 0},${vertex[p + 2] + 0}`;
    if (!ids.has(key)) ids.set(key, ids.size);
    at.set(i, ids.get(key));
  }
  return triangles <= LEAF * pieces(indices, (i) => at.get(i)).count;
}

// The part of the mesh that some triangles use, with vertices of its own.
function part(mesh, index) {
  const own = new Map(), vertices = [];
  const local = Uint32Array.from(index, (i) => {
    let id = own.get(i);
    if (id === undefined) own.set(i, id = vertices.push(i) - 1);
    return id;
  });
  const positions = new Float32Array(vertices.length * 3), extra = new Float32Array(vertices.length * 9);
  vertices.forEach((v, i) => {
    positions.set(mesh.positions.subarray(3 * v, 3 * v + 3), 3 * i);
    extra.set(mesh.extra.subarray(9 * v, 9 * v + 9), 9 * i);
  });
  return { vertices, local, positions, extra };
}

// The length of a usual triangle, and how far a step of one in UV goes on the surface.
function spread(index, positions, extra) {
  let area = 0, flat = 0;
  for (let t = 0; t < index.length; t += 3) {
    const [a, b, c] = index.subarray(t, t + 3), p = (k) => [positions[3 * b + k] - positions[3 * a + k], positions[3 * c + k] - positions[3 * a + k]];
    const [x, y, z] = [p(0), p(1), p(2)], u = (k) => [extra[9 * b + 3 + k] - extra[9 * a + 3 + k], extra[9 * c + 3 + k] - extra[9 * a + 3 + k]], [s, v] = [u(0), u(1)];
    area += Math.hypot(y[0] * z[1] - z[0] * y[1], z[0] * x[1] - x[0] * z[1], x[0] * y[1] - y[0] * x[1]) / 2;
    flat += Math.abs(s[0] * v[1] - s[1] * v[0]) / 2;
  }
  return { size: Math.sqrt((2 * area) / (index.length / 3)), texture: flat > 0 ? Math.sqrt(area / flat) : 0 };
}

// Triangles as clusters, each a list of vertex numbers of the whole mesh.
function split(mesh, index, skin) {
  const { vertices, local, positions } = part(mesh, index);
  const buffers = MeshoptClusterizer.buildMeshletsFlex(local, positions, 3, CORNERS, 40, CLUSTER_TRIANGLES, 0, 2), out = [];
  for (let i = 0; i < buffers.meshletCount; ++i) {
    const { vertices: corners, triangles } = MeshoptClusterizer.extractMeshlet(buffers, i);
    // In an order that reuses the corners a GPU has just transformed.
    const own = Uint32Array.from(triangles), [remap] = MeshoptEncoder.reorderMesh(own, true, false), from = new Uint32Array(remap.length);
    remap.forEach((to, old) => { if (to < from.length) from[to] = old; });
    const made = Uint32Array.from(own, (corner) => vertices[corners[from[corner]]]);
    out.push(...(skin?.fit(made) ?? [made]));
  }
  return out;
}

// Join clusters that share edges into groups of about GROUP. What touches nothing joins what is near.
function gather(clusters, at, limit) {
  const edges = new Map(), touching = clusters.map(() => new Map());
  clusters.forEach(({ index }, id) => {
    for (let t = 0; t < index.length; t += 3)
      for (let k = 0; k < 3; ++k) {
        const a = at[index[t + k]], b = at[index[t + ((k + 1) % 3)]], key = a < b ? a * 0x4000000 + b : b * 0x4000000 + a;
        const users = edges.get(key);
        if (!users) edges.set(key, [id]);
        else if (!users.includes(id)) users.push(id);
      }
  });
  for (const users of edges.values())
    for (const a of users) for (const b of users) if (a !== b) touching[a].set(b, (touching[a].get(b) ?? 0) + 1);
  const groups = clusters.map((_, id) => ({ members: [id], near: touching[id] })), home = clusters.map((_, id) => id);
  const waiting = Array.from({ length: GROUP }, () => []); // By size, so the smallest always grows first.
  groups.forEach((_, id) => waiting[1].push(id));
  const done = [];
  for (let size = 1; size < GROUP;) {
    const id = waiting[size].shift();
    if (id === undefined) { ++size; continue; }
    const group = groups[id];
    if (!group || group.members.length !== size) continue;
    let best = -1, most = 0;
    for (const [other, shared] of group.near) {
      const length = groups[other].members.length;
      if (length + size > limit) continue;
      const score = shared / Math.sqrt(length);
      if (score > most || (score === most && other < best)) most = score, best = other;
    }
    if (best < 0) { done.push(id); continue; }
    const into = groups[best];
    for (const [other, shared] of group.near) {
      const back = groups[other].near;
      back.delete(id);
      if (other === best) continue;
      into.near.set(other, (into.near.get(other) ?? 0) + shared);
      back.set(best, into.near.get(other));
    }
    into.members.push(...group.members);
    for (const member of group.members) home[member] = best;
    groups[id] = null;
    const length = into.members.length;
    if (length < GROUP) {
      waiting[length].push(best);
      size = Math.min(size, length);
    }
  }
  // Loose pieces: walk them along a curve through space and fill groups in that order.
  const loose = done.filter((id) => groups[id] && groups[id].members.length < GROUP / 2);
  if (loose.length > 1) {
    const middle = (id) => clusters[groups[id].members[0]].sphere, low = [0, 1, 2].map((k) => Math.min(...loose.map((id) => middle(id)[k])));
    const span = Math.max(...[0, 1, 2].map((k) => Math.max(...loose.map((id) => middle(id)[k])) - low[k])) || 1;
    const code = (id) => {
      const cell = [0, 1, 2].map((k) => Math.min(1023, Math.floor(((middle(id)[k] - low[k]) / span) * 1024)));
      let out = 0;
      for (let bit = 9; bit >= 0; --bit) for (const c of cell) out = out * 2 + ((c >> bit) & 1);
      return out;
    };
    const order = loose.map((id) => [code(id), id]).sort((a, b) => a[0] - b[0] || a[1] - b[1]);
    let open = null;
    for (const [, id] of order) {
      if (open !== null && groups[open].members.length + groups[id].members.length <= limit) {
        groups[open].members.push(...groups[id].members);
        groups[id] = null;
      } else open = id;
    }
  }
  return groups.filter(Boolean).map(({ members }) => members.sort((a, b) => a - b));
}

// How far each vertex faces which way, from the triangles around it.
function facing(index, positions) {
  const out = new Float64Array(positions.length);
  for (let t = 0; t < index.length; t += 3) {
    const [a, b, c] = index.subarray(t, t + 3), [x, y, z] = [0, 1, 2].map((k) => [positions[3 * b + k] - positions[3 * a + k], positions[3 * c + k] - positions[3 * a + k]]);
    const n = [y[0] * z[1] - z[0] * y[1], z[0] * x[1] - x[0] * z[1], x[0] * y[1] - y[0] * x[1]];
    for (const v of [a, b, c]) for (let k = 0; k < 3; ++k) out[3 * v + k] += n[k];
  }
  return out;
}

// A vertex that moved: a unit normal, a tangent across it and a colour in range. Where a surface is rough the
// mean of its normals is short. Made longer as it is, it would lean more than the surface does on average, and
// fine relief would gain contrast in the distance. What it lacks is added along the surface it lies on instead.
function mend(v, face) {
  const length = Math.hypot(v[3], v[4], v[5]), reach = Math.hypot(...face);
  if (length < 1 && reach > 0) {
    const g = [...face].map((x) => x / reach), along = v[3] * g[0] + v[4] * g[1] + v[5] * g[2];
    const more = Math.sqrt(along * along + 1 - length * length) - along;
    for (let k = 0; k < 3; ++k) v[3 + k] += more * g[k];
  } else if (length > 1e-12) for (let k = 3; k < 6; ++k) v[k] /= length;
  const along = v[3] * v[8] + v[4] * v[9] + v[5] * v[10], t = [8, 9, 10].map((k, i) => v[k] - along * v[3 + i]), size = Math.hypot(...t);
  if (size > 1e-6) t.forEach((x, i) => { v[8 + i] = x / size; });
  for (let k = 12; k < 16; ++k) v[k] = Math.min(1, Math.max(0, v[k]));
  return v;
}

// `vertex` is interleaved as in geometry.mjs and `indices` count from `first`. `held` marks vertices that
// must stay, because something outside these triangles meets them. Returns
//   vertex    the vertices of the mesh, and after them those that simplifying made
//   index     the triangles of all clusters in one list, counted from the first vertex
//   levels    where each level of clusters starts, from fine to coarse
//   groups    clusters that are simplified, drawn or left out together, with
//     members              cluster numbers
//     sphere, error        what the group strays from the mesh once it is simplified, and around what.
//                          Infinity for clusters that nothing simpler replaces
//   clusters
//     first, count         its part of `index`
//     bounds               a sphere around its own triangles
//     sphere, error        what the cluster itself strays from the mesh, and around what
//     group                the group it belongs to
//     from                 the group whose simpler version it is part of, -1 for the mesh itself
// `skin` is a Skin of cluster-skin.mjs for a mesh whose vertices follow joints. The result then has it too, with the
// joints of the added vertices, and
//   clusters  joints        those of its own corners
//   groups    joints        those of its clusters, and of all that they were made from
export function clusterMesh(vertex, indices, first = 0, held = null, skin = null) {
  if (!indices.length) return { vertex, index: new Uint32Array(0), clusters: [], groups: [], levels: [], ...(skin && { skin }) };
  const mesh = new Vertices(vertex), clusters = [], groups = [], levels = [], stays = new Set();
  const limit = skin ? SKIN_LIMIT : GROUP_LIMIT; // So that a group with its joints fits a page.
  if (held) for (let i = 0; i < vertex.length / 16; ++i) if (held[i]) stays.add(mesh.at[i]);
  const bounds = (index) => {
    const own = new Float32Array(index.length * 3);
    index.forEach((v, i) => own.set(mesh.positions.subarray(3 * v, 3 * v + 3), 3 * i));
    const s = MeshoptClusterizer.computeSphereBounds(own, 3), c = [s.centerX, s.centerY, s.centerZ].map(Math.fround);
    let reach = 0;
    for (let i = 0; i < own.length; i += 3) reach = Math.max(reach, Math.hypot(own[i] - c[0], own[i + 1] - c[1], own[i + 2] - c[2]));
    return [...c, Math.fround(reach * (1 + 2 ** -20))];
  };
  const add = (index, sphere, error, from) => {
    const own = bounds(index);
    return { index, bounds: own, sphere: sphere ?? own, error, group: -1, from, ...(skin && { joints: skin.joints(index) }) };
  };
  const close = (members, sphere, error) => {
    for (const c of members) c.group = groups.length;
    const joints = skin && new Set(members.flatMap((c) => [...c.joints, ...(groups[c.from]?.joints ?? [])]));
    groups.push({ members: members.map((c) => c.id), sphere, error, ...(skin && { joints }) });
    return groups.length - 1;
  };
  let pending = split(mesh, Uint32Array.from(indices, (i) => i - first), skin).map((index) => add(index, null, 0, -1));
  while (pending.length) {
    levels.push({ first: clusters.length, count: pending.length });
    for (const c of pending) c.id = clusters.push(c) - 1;
    const next = [], ends = [];
    if (pending.length === 1) ends.push(pending);
    else {
      const gathered = gather(pending, mesh.at, limit), used = new Uint32Array(mesh.ids.size), several = 0xffffffff;
      // The group that uses a place, or `several` where groups meet.
      gathered.forEach((members, g) => {
        for (const id of members) for (const v of pending[id].index) used[mesh.at[v]] = used[mesh.at[v]] === 0 || used[mesh.at[v]] === g + 1 ? g + 1 : several;
      });
      for (const members of gathered.map((list) => list.map((id) => pending[id]))) {
        const whole = new Uint32Array(members.reduce((n, c) => n + c.index.length, 0));
        members.reduce((n, c) => (whole.set(c.index, n), n + c.index.length), 0);
        const { vertices, local, positions, extra: own } = part(mesh, whole), lock = Uint8Array.from(vertices, (v) => (used[mesh.at[v]] === several || stays.has(mesh.at[v]) ? 1 : 0));
        const { size, texture } = spread(local, positions, own), scale = MeshoptSimplifier.getScale(positions, 3);
        const turn = (TURN * size) / scale, slide = (SLIDE * texture) / scale, target = Math.floor(whole.length / 6) * 3;
        const plain = { wide: 9, extra: own, weights: [turn, turn, turn, slide, slide, turn, turn, turn, turn] };
        const { wide, extra, weights } = skin?.widen(vertices, own, plain.weights, (BEND * radius(positions)) / scale) ?? plain;
        const place = (v) => mesh.at[vertices[v]], leaves = whole.length / 3 <= LEAF * pieces(local, place).count;
        let simpler, stray, moved;
        for (const flags of [['ErrorAbsolute'], ['ErrorAbsolute', 'Permissive']]) {
          moved = { positions: positions.slice(), extra: extra.slice() };
          const index = local.slice(), [count, error] = MeshoptSimplifier.simplifyWithUpdate(index, moved.positions, 3, moved.extra, wide, weights, lock, target, 1e30, flags);
          simpler = index.subarray(0, count);
          stray = (leaves ? SEEN_LEAF : SEEN) * error;
          if (count && count <= STUCK * whole.length) break;
        }
        if (!simpler.length || simpler.length > STUCK * whole.length) { ends.push(members); continue; }
        if (leaves) stray = Math.max(stray, fill(simpler, moved, lock, place, surface(local, positions)));
        const sphere = around(members.map((c) => c.sphere)), error = Math.fround(Math.max(stray, ...members.map((c) => c.error)));
        const woven = skin?.weave(vertices, local, positions), group = close(members, sphere, error), fresh = new Map(), old = new Float32Array(16), faces = facing(simpler, moved.positions);
        const index = Uint32Array.from(simpler, (i) => {
          let id = fresh.get(i);
          if (id !== undefined) return id;
          mesh.get(vertices[i], old);
          const v = old.slice(), mean = moved.extra.subarray(wide * i, wide * i + 3);
          if (!lock[i]) {
            v.set(moved.positions.subarray(3 * i, 3 * i + 3), 0);
            v.set(moved.extra.subarray(wide * i, wide * i + 5), 3);
            v.set(moved.extra.subarray(wide * i + 5, wide * i + 9), 12);
            mend(v, faces.subarray(3 * i, 3 * i + 3));
          }
          const joints = skin && (lock[i] ? skin.list[vertices[i]] : woven(i, moved.positions)), same = !skin || skin.same(vertices[i], joints);
          fresh.set(i, id = same && v.every((x, k) => x === old[k]) ? vertices[i] : mesh.add(v, mean));
          if (skin && id !== vertices[i]) skin.add(joints);
          return id;
        });
        for (const piece of split(mesh, index, skin)) next.push(add(piece, sphere, error, group));
      }
    }
    // Nothing simpler replaces these.
    const last = ends.flat();
    for (let i = 0; i < last.length; i += limit) {
      const members = last.slice(i, i + limit);
      close(members, around(members.map((c) => c.sphere)), Infinity);
    }
    pending = next;
  }
  const index = new Uint32Array(clusters.reduce((n, c) => n + c.index.length, 0)), all = new Float32Array(mesh.count * 16);
  for (let i = 0; i < mesh.count; ++i) mesh.get(i, all, 16 * i);
  let next = 0;
  const table = clusters.map(({ index: own, bounds, sphere, error, group, from, joints }) => {
    index.set(own, next);
    next += own.length;
    return { first: next - own.length, count: own.length, bounds, sphere, error, group, from, ...(skin && { joints: sorted(joints) }) };
  });
  if (skin) for (const g of groups) g.joints = sorted(g.joints);
  return { vertex: all, index, clusters: table, groups, levels, ...(skin && { skin }) };
}

// The triangles of the mesh with one error everywhere. The whole mesh for 0.
export function cutClusters({ index, clusters, groups }, error) {
  const parts = clusters.filter((c) => c.error <= error && groups[c.group].error > error), out = new Uint32Array(parts.reduce((n, c) => n + c.count, 0));
  let next = 0;
  for (const { first, count } of parts) { out.set(index.subarray(first, first + count), next); next += count; }
  return out;
}

// What the graphics card picks, for tests and tools: the clusters to draw for an eye in the mesh's own
// space, where a unit at distance one covers `focal` pixels and `limit` pixels of error are allowed.
export function pickClusters({ clusters, groups }, eye, focal, limit) {
  const fits = ({ sphere: [x, y, z, r], error }) => {
    if (error === 0) return true;
    const near = Math.hypot(x - eye[0], y - eye[1], z - eye[2]) - r;
    return near > 0 && (error * focal) / near <= limit;
  };
  return clusters.flatMap((c, id) => (fits(c) && !fits(groups[c.group]) ? [id] : []));
}
