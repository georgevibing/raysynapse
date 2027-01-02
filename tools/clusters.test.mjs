import assert from 'node:assert/strict';
import test from 'node:test';
import { CLUSTER_TRIANGLES, clusterMesh, clustersReady, cutClusters, pickClusters } from '../raysynapse/assets/clusters.mjs';
import { AWAY, CLUSTER_WORDS, GROUP, MESH_WORDS, NONE, PAGE_WORDS, PAGES_MAGIC, RECORD_WORDS, checksum, clusterSection, packClusters, pagesHead } from '../raysynapse/assets/cluster-pack.mjs';

await clustersReady;

// A closed ring with bumps. Its UV seams give one place two vertices, as an artist's mesh has.
function ring(n, m, bump = 0.02) {
  const vertex = new Float32Array((n + 1) * (m + 1) * 16), index = [];
  for (let i = 0; i <= n; ++i)
    for (let j = 0; j <= m; ++j) {
      const a = ((i % n) / n) * 2 * Math.PI, b = ((j % m) / m) * 2 * Math.PI, r = 0.35 + bump * Math.sin(9 * a) * Math.cos(5 * b);
      const normal = [Math.cos(b) * Math.cos(a), Math.sin(b), Math.cos(b) * Math.sin(a)];
      vertex.set([(1 + r * Math.cos(b)) * Math.cos(a), r * Math.sin(b), (1 + r * Math.cos(b)) * Math.sin(a), ...normal, i / n, j / m, 1, 0, 0, 1, 1, 1, 1, 1],
        (i * (m + 1) + j) * 16);
    }
  for (let i = 0; i < n; ++i)
    for (let j = 0; j < m; ++j) {
      const a = i * (m + 1) + j, b = a + m + 1;
      index.push(a, a + 1, b, b, a + 1, b + 1);
    }
  return { vertex, index: Uint32Array.from(index) };
}
// An open sheet of hills.
function sheet(n) {
  const vertex = new Float32Array((n + 1) ** 2 * 16), index = [];
  for (let i = 0; i <= n; ++i)
    for (let j = 0; j <= n; ++j)
      vertex.set([i / n, 0.05 * Math.sin((13 * i) / n) * Math.cos((9 * j) / n), j / n, 0, 1, 0, i / n, j / n, 1, 0, 0, 1, 1, 1, 1, 1], (i * (n + 1) + j) * 16);
  for (let i = 0; i < n; ++i)
    for (let j = 0; j < n; ++j) index.push(i * (n + 1) + j, i * (n + 1) + j + 1, (i + 1) * (n + 1) + j, (i + 1) * (n + 1) + j, i * (n + 1) + j + 1, (i + 1) * (n + 1) + j + 1);
  return { vertex, index: Uint32Array.from(index) };
}
const place = ({ vertex }) => {
  const ids = new Map(), out = new Uint32Array(vertex.length / 16);
  for (let i = 0; i < out.length; ++i) {
    const key = vertex.subarray(16 * i, 16 * i + 3).join();
    out[i] = ids.get(key) ?? (ids.set(key, ids.size), ids.size - 1);
  }
  return out;
};
// Edges between places that are not matched by the same edge in the other direction.
function open(index, at) {
  const edges = new Map();
  for (let t = 0; t < index.length; t += 3)
    for (let k = 0; k < 3; ++k) {
      const a = at[index[t + k]], b = at[index[t + ((k + 1) % 3)]];
      if (a === b) continue;
      const key = a < b ? `${a},${b}` : `${b},${a}`;
      edges.set(key, (edges.get(key) ?? 0) + (a < b ? 1 : -1));
    }
  return [...edges].filter(([, n]) => n).map(([key]) => key).sort();
}
const middle = (mesh, at, edge) => {
  const [a, b] = edge.split(',').map((id) => at.indexOf(Number(id)));
  return [0, 1, 2].map((k) => (mesh.vertex[16 * a + k] + mesh.vertex[16 * b + k]) / 2);
};
const triangles = (index) => {
  const out = [];
  for (let t = 0; t < index.length; t += 3) {
    const v = [...index.subarray(t, t + 3)], low = v.indexOf(Math.min(...v));
    out.push([v[low], v[(low + 1) % 3], v[(low + 2) % 3]].join());
  }
  return out.sort();
};
const chosen = (mesh, list) => Uint32Array.from(list.flatMap((id) => [...mesh.index.subarray(mesh.clusters[id].first, mesh.clusters[id].first + mesh.clusters[id].count)]));

test('the finest clusters hold exactly the triangles of the mesh', () => {
  for (const source of [ring(96, 48), sheet(40)]) {
    const mesh = clusterMesh(source.vertex, source.index);
    const finest = mesh.clusters.map((_, id) => id).filter((id) => id < mesh.levels[0].count);
    assert.deepEqual(triangles(chosen(mesh, finest)), triangles(source.index));
    for (const { count, first } of mesh.clusters) {
      assert(count > 0 && count % 3 === 0 && count <= 3 * CLUSTER_TRIANGLES && first + count <= mesh.index.length);
      assert(new Set(mesh.index.subarray(first, first + count)).size <= 128, 'A mesh shader takes at most 128 corners');
    }
    let next = 0;
    for (const level of mesh.levels) {
      assert.equal(level.first, next);
      next += level.count;
    }
    assert.equal(next, mesh.clusters.length);
  }
});

test('a coarser group never has a smaller error on screen than what it replaces', () => {
  const { clusters, groups } = clusterMesh(...Object.values(ring(128, 64)));
  let joined = 0;
  groups.forEach(({ members }, g) => { for (const id of members) assert.equal(clusters[id].group, g); });
  for (const c of clusters) {
    const group = groups[c.group], made = groups[c.from];
    assert(c.error >= 0 && group.error >= c.error);
    if (made) assert(made.error === c.error && made.sphere.join() === c.sphere.join(), 'Not the number of its group');
    else assert.equal(c.error, 0);
    if (group.error === Infinity) continue;
    ++joined;
    const [x, y, z, r] = c.sphere, [X, Y, Z, R] = group.sphere;
    assert(Math.hypot(x - X, y - Y, z - Z) + r <= R, 'The spheres are not nested');
  }
  assert(joined > 0.9 * clusters.length, 'Few clusters found a simpler group');
});

test('whatever the camera sees, the picked clusters meet without a gap', () => {
  let mixed = 0;
  for (const [source, border] of [[ring(160, 80), 0], [ring(64, 32, 0), 0], [sheet(80), 320]]) {
    const mesh = clusterMesh(source.vertex, source.index), at = place(mesh);
    const whole = open(source.index, at);
    assert.equal(whole.length, border);
    for (let k = 0; k < 40; ++k) {
      const eye = [Math.sin(k * 2.4) * (0.2 + k * 0.3), 0.3 + 0.1 * k, Math.cos(k * 2.4) * (0.2 + k * 0.3)];
      const list = pickClusters(mesh, eye, 1000, 8), picked = chosen(mesh, list);
      const left = open(picked, at);
      if (!border) assert.deepEqual(left, [], `Gaps from ${eye}`);
      else // The rim of an open sheet may become simpler, but only there.
        for (const edge of left) {
          const [x, , z] = middle(mesh, at, edge);
          assert(Math.min(x, z, 1 - x, 1 - z) < 0.03, `Gap from ${eye}`);
        }
      mixed += new Set(list.map((id) => mesh.levels.findIndex(({ first, count }) => id < first + count))).size > 1 ? 1 : 0;
    }
  }
  assert(mixed >= 15, `Only ${mixed} views mixed levels`);
});

test('far away a dense mesh draws few triangles and near by all of them', () => {
  const source = ring(256, 128), mesh = clusterMesh(source.vertex, source.index);
  const count = (distance) => chosen(mesh, pickClusters(mesh, [0, distance, 0], 1000, 8)).length / 3;
  assert.equal(chosen(mesh, pickClusters(mesh, [1.36, 0, 0], 1e6, 8)).length, source.index.length);
  assert(count(5) < source.index.length / 6);
  assert(count(500) <= 4 * CLUSTER_TRIANGLES, `${count(500)} triangles from far away`);
});

test('a crown of leaves covers as much from far away, and a surface keeps its shape', () => {
  const leaves = 4000, vertex = new Float32Array(leaves * 6 * 16), index = [], turn = 2.39996;
  for (let i = 0; i < leaves; ++i) { // Two by one quads around a ball, each its own piece.
    const y = 1 - (2 * i + 1) / leaves, r = Math.sqrt(1 - y * y), [x, z] = [r * Math.cos(turn * i), r * Math.sin(turn * i)], a = [Math.cos(i), 0, Math.sin(i)], b = [-a[2] * 0.6, 0.8, a[0] * 0.6];
    for (let k = 0; k < 6; ++k) {
      const s = ((k >> 1) - 1) * 0.04, t = ((k & 1) - 0.5) * 0.04;
      vertex.set([3 * x + a[0] * s + b[0] * t, 3 * y + a[1] * s + b[1] * t, 3 * z + a[2] * s + b[2] * t, 0, 1, 0, (k >> 1) / 2, k & 1, 1, 0, 0, 1, 1, 1, 1, 1], (6 * i + k) * 16);
    }
    for (const k of [0, 2]) index.push(6 * i + k, 6 * i + k + 1, 6 * i + k + 2, 6 * i + k + 2, 6 * i + k + 1, 6 * i + k + 3);
  }
  const area = ({ vertex }, list) => {
    let sum = 0;
    for (let t = 0; t < list.length; t += 3) {
      const p = (k, c) => vertex[16 * list[t + k] + c] - vertex[16 * list[t] + c];
      sum += Math.hypot(p(1, 1) * p(2, 2) - p(1, 2) * p(2, 1), p(1, 2) * p(2, 0) - p(1, 0) * p(2, 2), p(1, 0) * p(2, 1) - p(1, 1) * p(2, 0)) / 2;
    }
    return sum;
  };
  const crown = clusterMesh(vertex, Uint32Array.from(index)), whole = area(crown, Uint32Array.from(index));
  let fewest = Infinity;
  for (const distance of [20, 60, 200]) {
    const picked = chosen(crown, pickClusters(crown, [0, distance, 0], 1000, 1)), share = area(crown, picked) / whole;
    assert(share > 0.9 && share < 1.1, `${share} of the leaves are left at ${distance}`);
    fewest = Math.min(fewest, picked.length / index.length);
  }
  assert(fewest < 0.2, `${fewest} of the triangles are left`);
});

test('new vertices are sound and held ones stay', () => {
  const source = sheet(60), held = new Uint8Array(source.vertex.length / 16);
  for (let i = 0; i <= 60; ++i) held[i * 61] = 1; // One side meets something else.
  const mesh = clusterMesh(source.vertex, source.index, 0, held), added = mesh.vertex.length / 16;
  assert(added > held.length, 'No corner moved');
  assert.deepEqual(mesh.vertex.subarray(0, source.vertex.length), source.vertex, 'The mesh itself changed');
  for (let i = held.length; i < added; ++i) {
    const v = mesh.vertex.subarray(16 * i, 16 * i + 16);
    assert(v.every(Number.isFinite) && Math.abs(Math.hypot(v[3], v[4], v[5]) - 1) < 1e-5 && Math.abs(v[3] * v[8] + v[4] * v[9] + v[5] * v[10]) < 1e-5);
  }
  for (const { first, count, error } of mesh.clusters)
    for (const i of mesh.index.subarray(first, first + count)) {
      const [x, y, z] = mesh.vertex.subarray(16 * i, 16 * i + 3), away = Math.abs(y - 0.05 * Math.sin(13 * x) * Math.cos(9 * z));
      assert(away <= error + 1e-6 && Math.max(-x, -z, x - 1, z - 1) <= error + 1e-6, 'A corner strays more than its cluster says');
    }
  const last = mesh.levels.at(-1), used = new Set(Array.from({ length: last.count }, (_, k) => mesh.clusters[last.first + k]).flatMap(({ first, count }) => [...mesh.index.subarray(first, first + count)]));
  const at = place(mesh), left = new Set([...used].map((i) => at[i]));
  const level = mesh.levels.findIndex(({ first, count }) => Array.from({ length: count }, (_, k) => mesh.groups[mesh.clusters[first + k].group].error).some((e) => e === Infinity));
  assert(level >= 0);
  for (let i = 0; i <= 60; ++i) assert(left.has(at[i * 61]) || level < mesh.levels.length - 1, 'A held corner went away');
});

test('small meshes and offsets', () => {
  const small = ring(6, 5), mesh = clusterMesh(small.vertex, small.index);
  assert.equal(mesh.clusters.length, 1);
  assert.equal(mesh.groups[0].error, Infinity);
  const shifted = clusterMesh(small.vertex, small.index.map((i) => i + 100), 100);
  assert.deepEqual(shifted, mesh);
  assert.deepEqual(clusterMesh(small.vertex, new Uint32Array(0)).clusters, []);
});

test('the same mesh gives the same clusters', () => {
  const source = ring(96, 48);
  assert.deepEqual(clusterMesh(source.vertex, source.index), clusterMesh(source.vertex, source.index));
});

// The chunk read back: the tree walked as the graphics card does.
function walk(pack, eye, focal, limit) {
  const f = new Float32Array(pack.records.buffer), picked = [];
  let queue = [[0, pack.roots]], steps = 0;
  const fits = (real, at, error) => {
    if (error === 0) return true;
    const near = Math.hypot(real[at] - eye[0], real[at + 1] - eye[1], real[at + 2] - eye[2]) - real[at + 3];
    return near > 0 && (error * focal) / near <= limit;
  };
  while (queue.length) {
    ++steps;
    const next = [];
    for (const [first, count] of queue)
      for (let r = first; r < first + count; ++r) {
        const at = r * RECORD_WORDS, below = pack.records[at + 9], to = pack.records[at + 10];
        if (fits(f, at + 4, f[at + 8])) continue;
        if (!(below & GROUP)) { next.push([to, below]); continue; }
        const page = pack.pages[to], real = new Float32Array(page.buffer);
        for (let c = pack.records[at + 11]; c < pack.records[at + 11] + (below & 0xff); ++c)
          if (fits(real, c * CLUSTER_WORDS + 4, real[c * CLUSTER_WORDS + 8])) picked.push([to, c]);
      }
    queue = next;
  }
  assert(steps <= pack.depth, `${steps} steps in a tree of ${pack.depth}`);
  return picked;
}

test('the packed tree picks the same clusters and gives back their corners', () => {
  for (const source of [ring(200, 100), sheet(150), ring(6, 5)]) {
    const mesh = clusterMesh(source.vertex, source.index), pack = packClusters(mesh);
    assert.equal(pack.clusters, mesh.clusters.length);
    const seen = new Set();
    for (const page of pack.pages) assert(page.length <= PAGE_WORDS);
    for (let k = 0; k < 24; ++k) {
      const eye = [Math.sin(k * 2.4) * (0.1 + k * 0.5), 0.3 + 0.1 * k, Math.cos(k * 2.4) * (0.1 + k * 0.5)];
      const want = pickClusters(mesh, eye, 1000, 8), got = walk(pack, eye, 1000, 8);
      assert.equal(got.length, want.length, `A tree of ${pack.depth} steps from ${eye}`);
      const bounds = (list) => list.map((b) => [...b].join()).sort();
      assert.deepEqual(bounds(got.map(([p, c]) => new Float32Array(pack.pages[p].buffer, c * CLUSTER_WORDS * 4, 4))), bounds(want.map((id) => mesh.clusters[id].bounds)));
      got.forEach(([p, c]) => seen.add(`${p},${c}`));
    }
    // Every corner of every cluster lands within half a step, and the order of the triangles is kept.
    const all = pack.pages.flatMap((page) => {
      const real = new Float32Array(page.buffer), out = [];
      for (let at = 0; at < page[10]; at += CLUSTER_WORDS) {
        const count = page[at + 9] & 0xffff, corners = page[at + 9] >>> 16, places = [];
        for (let i = 0; i < corners; ++i) {
          const w = page.subarray(page[at + 10] + 7 * i, page[at + 10] + 7 * i + 7), n = [w[0] & 0x1fffff, (w[0] >>> 21) | ((w[1] & 0x3ff) << 11), (w[1] >>> 10) & 0x1fffff];
          places.push(n.map((x, k) => pack.origin[k] + pack.step * x));
        }
        const own = [];
        for (let t = 0; t < count; ++t) { const w = page[page[at + 11] + t]; own.push(places[w & 0xff], places[(w >>> 8) & 0xff], places[(w >>> 16) & 0xff]); }
        out.push([[...real.subarray(at, at + 4)].join(), own]);
      }
      return out;
    });
    const by = new Map(all);
    for (const c of mesh.clusters) {
      const own = by.get([...c.bounds].join());
      assert.equal(own.length, c.count);
      own.forEach((p, i) => p.forEach((x, k) => assert(Math.abs(x - mesh.vertex[16 * mesh.index[c.first + i] + k]) <= pack.step * 0.51)));
    }
  }
});

test('the chunk holds shared meshes once', () => {
  const source = ring(64, 32), clusters = packClusters(clusterMesh(source.vertex, source.index));
  const one = clusterSection([{ clusters }]), two = clusterSection([{ clusters }, {}, { clusters }]);
  assert.equal(two.bytes.length, one.bytes.length + 8);
  assert.deepEqual([...new Uint32Array(two.bytes.buffer, 0, 5)], [3, 0, NONE, 0, 1]);
  assert.equal(clusterSection([{}, {}]), null);
});

test('a mesh that streams keeps its simplest pages in the pack and the others in a file', () => {
  const packs = [ring(256, 128), sheet(150)].map((source) => packClusters(clusterMesh(source.vertex, source.index))), draws = [{ clusters: packs[1] }, {}, { clusters: packs[0] }];
  const whole = clusterSection(draws), split = clusterSection(draws, { apart: true, first: 3 * 2 ** 32 + 5 });
  assert.equal(whole.version, 1);
  assert(!whole.apart && split.version === 2 && split.bytes.length < whole.bytes.length / 4);
  const all = [packs[1], packs[0]], pages = all.flatMap((m) => m.pages), words = new Uint32Array(split.bytes.buffer);
  let o = 1 + draws.length + 1 + 2 * MESH_WORDS;
  o += 1 + words[o] * RECORD_WORDS;
  assert.equal(words[o++], pages.length);
  const sizes = words.subarray(o, o += pages.length);
  assert.deepEqual([...words.subarray(o, o += 2)], [5, 3], 'Where they start in the file');
  const sums = words.subarray(o, o += pages.length), counts = words.subarray(o, o += pages.length);
  const file = Buffer.concat(split.apart.map((part) => Buffer.from(part.buffer, part.byteOffset, part.byteLength)));
  const head = pagesHead(file.length / 4);
  assert.equal(head.toString('ascii', 0, 8), PAGES_MAGIC);
  assert.equal(Number(head.readBigUInt64LE(8)) * 4, head.length + file.length);
  let at = 0, link = o, inside = o + counts.reduce((n, x) => n + x, 0), page = 0;
  for (const mesh of all)
    for (const [i, own] of mesh.pages.entries()) {
      const above = words.subarray(link, link += counts[page]), away = !!(sizes[page] & AWAY);
      assert.equal(away, above.length > 0, 'What has no coarser version stays in the pack');
      assert.equal((sizes[page] & ~AWAY) >>> 0, own.length);
      assert.equal(sums[page], checksum(own));
      // The pages with a cluster whose finer version is in this one.
      const coarser = mesh.pages.flatMap((p, k) => (k === i || !Array.from({ length: p[10] / CLUSTER_WORDS }, (_, c) => p[c * CLUSTER_WORDS + 12]).includes(i) ? [] : [k]));
      assert.deepEqual([...above], coarser);
      assert(coarser.every((k) => k < i), 'Coarse pages come first');
      const read = away ? new Uint32Array(file.buffer.slice(file.byteOffset + at, file.byteOffset + (at += 4 * own.length))) : words.subarray(inside, inside += own.length);
      assert.deepEqual(read, own);
      ++page;
    }
  assert(at === file.length && inside === words.length);
  // One that fits a page has nothing to stream.
  const small = ring(24, 12), one = [{ clusters: packClusters(clusterMesh(small.vertex, small.index)) }];
  assert.equal(clusterSection(one, { apart: true }).version, 1);
});

test('one error everywhere gives a closed mesh with fewer triangles', () => {
  const source = ring(160, 80), mesh = clusterMesh(source.vertex, source.index), at = place(mesh);
  assert.deepEqual(triangles(cutClusters(mesh, 0)), triangles(source.index));
  let last = Infinity;
  for (const error of [...new Set(mesh.groups.map((g) => g.error))].filter(Number.isFinite).sort((a, b) => a - b)) {
    const cut = cutClusters(mesh, error);
    assert(cut.length < last);
    assert.deepEqual(open(cut, at), [], `Gaps with an error of ${error}`);
    last = cut.length;
  }
  assert(last < source.index.length / 20);
});
