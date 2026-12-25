import assert from 'node:assert/strict';

// The optional CLUS chunk of the SCENE002 extension table, version 1. Clusters that a graphics card picks by
// itself, beside the triangles that every reader draws. engine/render/clusters.hpp has the same layout.
//   uint32 draws, draws x uint32 mesh, NONE for a draw without clusters
//   uint32 meshes, meshes x MESH_WORDS
//     float32[3] origin, float32 step      a corner is origin + step x its three whole numbers
//     uint32 record, uint32 roots          the first records of its tree
//     uint32 depth                         steps down the tree at most, 1 when the roots are groups
//     uint32 page, uint32 pages, uint32 clusters, uint32 triangles of the mesh itself, uint32 0
//   uint32 records, records x RECORD_WORDS, a node of the tree or a group of clusters
//     float32[4] bounds                    a sphere around what it draws
//     float32[4] sphere, float32 error     what drawing something simpler would stray, and around what
//     uint32 count                         records below it, or its clusters with GROUP set
//     uint32 to                            the first record below it, or the page of the group, from those of the mesh
//     uint32 at                            the first cluster in that page
//   uint32 pages, pages x uint32 words
//   the pages, one after the other. Clusters x CLUSTER_WORDS first, then their corners and triangles
//     float32[4] bounds, float32[4] sphere, float32 error
//     uint32 triangles | corners << 16
//     uint32 corner, uint32 triangle       words from the start of the page
//     uint32 finer                         the page with the finer version of it, NONE for the mesh itself
//     uint32[3] 0
//   A corner takes CORNER_WORDS: three whole numbers of 21 bits and the sign of the bitangent, the normal and the
//   tangent on an octahedron with 16 bits each, two float32 of UV and a colour of four bytes.
//   A triangle takes one word with three corners of the cluster, 8 bits each.
// Version 2 is for a model that streams. Most of its pages are in a file beside the pack, one after the other behind
// PAGES_MAGIC and a uint64 with the length of that file in words. In `pages x uint32 words` those have AWAY set, and
// after it follow
//   uint32[2] first                      the word of that file where the first of them starts. A level has one for all
//   pages x uint32 checksum, pages x uint32 count, all counts x uint32 page
//     the pages with the coarser versions of what is in each one, from those of the mesh
// Version 3 is for meshes that follow joints (cluster-skin.mjs). It starts with a uint32, 1 or 2, and goes on as that
// version does. The last word of a mesh is then the first of its own below, NONE for a mesh that follows nothing, and
// after the records come
//   uint32 words, words x uint32
//     for each record of a mesh, the first of its joints in words from there | how many << 24. None stands for the whole
//     body. Then the joints, two in a word
// The last three words of a cluster are places in its page, each with a number << 16 in the upper half
//     uint32 skin | numbers a corner       its corners in the same order. A number of 16 bits is a joint of the cluster,
//                                          5 bits, and its weight << 5. Two in a word, and those of a corner sum to WHOLE
//     uint32 own | joints                  the joints of its corners, two in a word. What bounds it follows these
//     uint32 made | joints                 those that its sphere and its error follow. None stands for the whole body
// A reader that skips the chunk loses nothing but detail far away. Writing it needs no installed packages.
export const CLUSTER_TAG = 'CLUS', CLUSTER_VERSION = 1, SKIN_VERSION = 3, PAGES_MAGIC = 'PAGES001', PAGES_WORDS = 4, AWAY = 0x80000000;
export const MESH_WORDS = 12, RECORD_WORDS = 12, CLUSTER_WORDS = 16, CORNER_WORDS = 7, PAGE_WORDS = 32768;
export const GROUP = 0x80000000, NONE = 0xffffffff, FANOUT = 32, FARTHEST = 3.4028234663852886e38;
const CORNER_BITS = 21, MOST_BYTES = 0x7fffffff;
const SLOT_BITS = 5;
export const MOST_JOINTS = 1 << SLOT_BITS; // Of a cluster. A group or a node with more follows every joint of the body.

// Numbers of 16 bits, two in a word.
const pairs = (list) => Array.from({ length: Math.ceil(list.length / 2) }, (_, i) => (list[2 * i] | ((list[2 * i + 1] ?? 0) << 16)) >>> 0);
const few = (joints) => (joints.length <= MOST_JOINTS ? joints : []);

// A direction on an octahedron, two signed numbers of 16 bits.
function octahedron(x, y, z) {
  const sum = Math.abs(x) + Math.abs(y) + Math.abs(z);
  if (!(sum > 0)) return 0;
  let u = x / sum, v = y / sum;
  if (z < 0) [u, v] = [(1 - Math.abs(v)) * (u < 0 ? -1 : 1), (1 - Math.abs(u)) * (v < 0 ? -1 : 1)];
  const whole = (a) => Math.round(a * 32767) & 0xffff;
  return (whole(u) | (whole(v) << 16)) >>> 0;
}

// Records in an order that keeps neighbours together.
function along(records) {
  const low = [0, 1, 2].map((k) => Math.min(...records.map((r) => r.bounds[k]))), span = Math.max(...[0, 1, 2].map((k) => Math.max(...records.map((r) => r.bounds[k])) - low[k])) || 1;
  const code = ({ bounds }) => {
    const cell = low.map((l, k) => Math.min(1023, Math.floor(((bounds[k] - l) / span) * 1024)));
    let out = 0;
    for (let bit = 9; bit >= 0; --bit) for (const c of cell) out = out * 2 + ((c >> bit) & 1);
    return out;
  };
  return records.map((r, i) => [code(r), i, r]).sort((a, b) => a[0] - b[0] || a[1] - b[1]).map(([, , r]) => r);
}
// A sphere around spheres. It need not be the smallest.
function around(spheres) {
  const low = [0, 1, 2].map((k) => Math.min(...spheres.map((s) => s[k] - s[3]))), high = [0, 1, 2].map((k) => Math.max(...spheres.map((s) => s[k] + s[3])));
  const c = low.map((l, k) => Math.fround((l + high[k]) / 2));
  return [...c, Math.fround(Math.max(...spheres.map((s) => Math.hypot(s[0] - c[0], s[1] - c[1], s[2] - c[2]) + s[3])) * (1 + 2 ** -20))];
}

// One mesh of clusters.mjs as the records and pages of the chunk.
export function packClusters({ vertex, index, clusters, groups, levels, skin }) {
  if (!clusters.length) return null;
  // How many joints the corners of a cluster have at most, those of its corners and those of its error.
  const moves = skin && clusters.map((c) => ({ most: index.subarray(c.first, c.first + c.count).reduce((n, v) => Math.max(n, skin.list[v].length), 0), own: c.joints, made: c.from < 0 ? [] : few(groups[c.from].joints) }));
  assert(!skin || clusters.every((c) => c.joints.length <= MOST_JOINTS), 'A cluster follows too many joints');
  const used = new Set(index), low = [Infinity, Infinity, Infinity], high = low.map((x) => -x);
  for (const v of used) for (let k = 0; k < 3; ++k) { low[k] = Math.min(low[k], vertex[16 * v + k]); high[k] = Math.max(high[k], vertex[16 * v + k]); }
  assert([...low, ...high].every(Number.isFinite), 'Clusters need finite corners');
  // A power of two, so that the place of every corner is exact.
  const step = 2 ** Math.ceil(Math.log2(Math.max(...high.map((h, k) => h - low[k]), 1e-6) / (2 ** CORNER_BITS - 2))), origin = low.map((l) => Math.floor(l / step) * step);
  // Coarse groups first: the first pages are enough for a view from afar.
  const level = (c) => levels.findIndex(({ first, count }) => c < first + count), sorted = levels.map(() => []);
  groups.forEach((g, id) => sorted[level(g.members[0])].push({ id, bounds: around(g.members.map((m) => clusters[m].bounds)), sphere: g.sphere, error: Math.min(g.error, FARTHEST), group: true, joints: g.joints }));
  const lists = sorted.map(along), pageOf = new Uint32Array(groups.length), pages = [];
  let open = [], size = 0;
  const words = (m) => {
    const c = clusters[m], corners = new Set(index.subarray(c.first, c.first + c.count)).size, plain = CLUSTER_WORDS + CORNER_WORDS * corners + c.count / 3;
    return skin ? plain + corners * Math.ceil(moves[m].most / 2) + pairs(moves[m].own).length + pairs(moves[m].made).length : plain;
  };
  for (const list of lists.toReversed())
    for (const record of list) {
      const need = groups[record.id].members.reduce((n, m) => n + words(m), 0);
      assert(need <= PAGE_WORDS, 'A group of clusters does not fit a page');
      if (size + need > PAGE_WORDS) { pages.push(open); open = []; size = 0; }
      pageOf[record.id] = record.to = pages.length;
      record.at = open.length;
      open.push(...groups[record.id].members);
      size += need;
    }
  pages.push(open);
  const data = pages.map((members) => {
    const whole = new Uint32Array(PAGE_WORDS), real = new Float32Array(whole.buffer);
    let next = members.length * CLUSTER_WORDS;
    members.forEach((m, slot) => {
      const c = clusters[m], at = slot * CLUSTER_WORDS, corners = new Map(), own = index.subarray(c.first, c.first + c.count);
      for (const v of own) if (!corners.has(v)) corners.set(v, corners.size);
      assert(corners.size <= 128 && own.length <= 384 && own.length % 3 === 0, 'A cluster is too large');
      real.set(c.bounds, at); real.set(c.sphere, at + 4); real[at + 8] = c.error;
      whole[at + 9] = own.length / 3 | (corners.size << 16);
      whole[at + 10] = next;
      whole[at + 11] = next + corners.size * CORNER_WORDS;
      whole[at + 12] = c.from < 0 ? NONE : pageOf[c.from];
      for (const v of corners.keys()) {
        const f = vertex.subarray(16 * v, 16 * v + 16), [x, y, z] = origin.map((o, k) => Math.round((f[k] - o) / step));
        whole[next] = (x | (y << CORNER_BITS)) >>> 0;
        whole[next + 1] = ((y >>> (32 - CORNER_BITS)) | (z << (2 * CORNER_BITS - 32)) | (f[11] < 0 ? 0x80000000 : 0)) >>> 0;
        whole[next + 2] = octahedron(f[3], f[4], f[5]);
        whole[next + 3] = octahedron(f[8], f[9], f[10]);
        real[next + 4] = f[6]; real[next + 5] = f[7];
        whole[next + 6] = [0, 1, 2, 3].reduce((n, k) => n | (Math.round(255 * Math.min(1, Math.max(0, f[12 + k]))) << (8 * k)), 0) >>> 0;
        next += CORNER_WORDS;
      }
      for (let t = 0; t < own.length; t += 3) whole[next++] = corners.get(own[t]) | (corners.get(own[t + 1]) << 8) | (corners.get(own[t + 2]) << 16);
      if (!skin) return;
      const { most, own: joints, made } = moves[m], put = (list) => { whole.set(list, next); next += list.length; };
      whole[at + 13] = next | (most << 16);
      for (const v of corners.keys()) put(pairs(Array.from({ length: most }, (_, k) => { const [joint, weight] = skin.list[v][k] ?? [joints[0], 0]; return joints.indexOf(joint) | (weight << SLOT_BITS); })));
      whole[at + 14] = next | (joints.length << 16);
      put(pairs(joints));
      whole[at + 15] = next | (made.length << 16);
      put(pairs(made));
    });
    assert(next <= PAGE_WORDS);
    return whole.slice(0, next);
  });
  const above = pages.map(() => new Set());
  pages.forEach((members, page) => { for (const m of members) if (clusters[m].from >= 0 && pageOf[clusters[m].from] !== page) above[pageOf[clusters[m].from]].add(page); });
  // The tree: join records of the longest list until one step holds the rest.
  let depth = 1;
  const total = () => lists.reduce((n, l) => n + l.length, 0);
  while (total() > FANOUT) {
    const k = lists.reduce((best, l, i) => (l.length > lists[best].length ? i : best), 0), list = lists[k], above = [];
    if (list.length === 1) { // Many short lists: join across them.
      lists.push(lists.splice(0).flat());
      continue;
    }
    for (let i = 0; i < list.length; i += FANOUT) {
      const below = list.slice(i, i + FANOUT);
      above.push({ below, bounds: around(below.map((r) => r.bounds)), sphere: around(below.map((r) => r.sphere)), error: Math.max(...below.map((r) => r.error)), joints: skin && [...new Set(below.flatMap((r) => r.joints))].sort((a, b) => a - b) });
    }
    lists[k] = above;
  }
  const records = [], write = (list, down) => {
    depth = Math.max(depth, down);
    const first = records.length;
    records.push(...list);
    for (const r of list) if (r.below) r.to = write(r.below, down + 1), r.at = 0;
    return first;
  };
  const roots = lists.toReversed().flat();
  write(roots, 1);
  const tree = new Uint32Array(records.length * RECORD_WORDS), real = new Float32Array(tree.buffer);
  records.forEach((r, i) => {
    const at = i * RECORD_WORDS;
    real.set(r.bounds, at); real.set(r.sphere, at + 4); real[at + 8] = r.error;
    tree[at + 9] = r.group ? (groups[r.id].members.length | GROUP) >>> 0 : r.below.length;
    tree[at + 10] = r.to; tree[at + 11] = r.at;
  });
  // The joints of every record, and behind them the lists.
  const names = [], first = skin && records.map((r) => { const list = few(r.joints), at = names.length; names.push(...pairs(list)); return (records.length + at) | (list.length << 24); });
  return { ...(skin && { joints: Uint32Array.from([...first, ...names]) }), origin, step, roots: roots.length, depth, records: tree, pages: data, above: above.map((set) => [...set].sort((a, b) => a - b)), clusters: clusters.length, triangles: clusters.reduce((n, c) => n + (c.from < 0 ? c.count / 3 : 0), 0) };
}

export function checksum(words) {
  let sum = 2166136261;
  for (const w of words) sum = Math.imul(sum ^ w, 16777619);
  return sum >>> 0;
}
// `draws` as in level packs: what packClusters returned, or nothing. Draws that share a mesh share its clusters.
// With `apart` the section also has `apart`, the pages that a view can do without for a moment. They go into another
// file, from its word `first` on.
export function clusterSection(draws, { apart = false, first = PAGES_WORDS } = {}) {
  const meshes = [], number = new Map(), of = draws.map(({ clusters }) => {
    if (!clusters) return NONE;
    if (!number.has(clusters)) number.set(clusters, meshes.push(clusters) - 1);
    return number.get(clusters);
  });
  if (!meshes.length) return null;
  const records = meshes.reduce((n, m) => n + m.records.length, 0), pages = meshes.flatMap((m) => m.pages), above = meshes.flatMap((m) => m.above);
  const away = above.map((list) => apart && list.length > 0), split = away.includes(true), inside = pages.filter((_, i) => !away[i]);
  const links = split ? 2 + 2 * pages.length + above.reduce((n, list) => n + list.length, 0) : 0;
  const joints = meshes.reduce((n, m) => n + (m.joints?.length ?? 0), 0), skinned = joints ? 2 + joints : 0;
  const bytes = 4 * (4 + skinned + of.length + meshes.length * MESH_WORDS + records + pages.length + links) + inside.reduce((n, p) => n + p.byteLength, 0);
  assert(bytes <= MOST_BYTES, 'The clusters of one file take more than 2 GB. Split the model');
  const out = new Uint32Array(bytes / 4), real = new Float32Array(out.buffer);
  let o = 0, record = 0, page = 0, names = 0;
  const put = (...words) => { out.set(words, o); o += words.length; };
  if (skinned) put(split ? 2 : CLUSTER_VERSION);
  put(of.length); for (const m of of) out[o++] = m;
  put(meshes.length);
  for (const m of meshes) {
    real.set([...m.origin, m.step], o); o += 4;
    put(record / RECORD_WORDS, m.roots, m.depth, page, m.pages.length, m.clusters, m.triangles, !skinned ? 0 : m.joints ? names : NONE);
    names += m.joints?.length ?? 0;
    record += m.records.length; page += m.pages.length;
  }
  put(records / RECORD_WORDS);
  for (const m of meshes) { out.set(m.records, o); o += m.records.length; }
  if (skinned) {
    put(joints);
    for (const m of meshes) if (m.joints) { out.set(m.joints, o); o += m.joints.length; }
  }
  put(pages.length);
  pages.forEach((p, i) => { out[o++] = away[i] ? (p.length | AWAY) >>> 0 : p.length; });
  if (split) {
    put(first % 2 ** 32, Math.floor(first / 2 ** 32));
    for (const p of pages) out[o++] = checksum(p);
    for (const list of above) out[o++] = list.length;
    for (const list of above) for (const page of list) out[o++] = page;
  }
  for (const p of inside) { out.set(p, o); o += p.length; }
  assert.equal(o, out.length);
  const section = { tag: CLUSTER_TAG, version: skinned ? SKIN_VERSION : CLUSTER_VERSION, flags: 0, bytes: new Uint8Array(out.buffer) };
  if (!split) return section;
  return { ...section, version: skinned ? SKIN_VERSION : 2, apart: pages.filter((_, i) => away[i]) };
}
// town.pack keeps the detail that streams in town.pages, and town.level in town.level.pages.
export const pagesBeside = (file) => (/\.level$/i.test(file) ? file : file.replace(/\.[^./\\]+$/, '')) + '.pages';
// The start of a file with that many words of pages behind it.
export function pagesHead(words) {
  const head = Buffer.alloc(4 * PAGES_WORDS);
  head.write(PAGES_MAGIC, 'ascii');
  head.writeBigUInt64LE(BigInt(PAGES_WORDS + words), 8);
  return head;
}
