import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import test, { beforeEach } from 'node:test';
import { clusterMesh, clustersReady } from '../raysynapse/assets/clusters.mjs';
import { CLUSTER_WORDS, CORNER_WORDS, GROUP, MESH_WORDS, MOST_JOINTS, NONE, PAGE_WORDS, RECORD_WORDS, SKIN_VERSION, clusterSection, packClusters } from '../raysynapse/assets/cluster-pack.mjs';
import { Skin, WHOLE, nearest, pickPosed, posed, posedBox } from '../raysynapse/assets/cluster-skin.mjs';

await clustersReady;
let seed = 1;
const random = () => (seed = (seed * 48271) % 2147483647) / 2147483647;
beforeEach(() => { seed = 1; }); // So that a test has the same poses when it runs alone.
const less = (a, b) => a.map((x, k) => x - b[k]), cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const dot = (a, b) => a.reduce((n, x, k) => n + x * b[k], 0), unit = (a) => a.map((x) => x / (Math.hypot(...a) || 1));

// A grid of points around an axis, closed at both ends. Its seam gives one place two vertices, as an artist's mesh has.
class Shape {
  vertex = []; index = []; words = [];
  point(at, uv, weights) {
    const own = new Uint32Array(16), real = new Float32Array(own.buffer);
    weights.sort((a, b) => b[1] - a[1]).slice(0, 8).forEach(([joint, w], k, list) => { own[k] = joint; real[8 + k] = w / list.reduce((n, x) => n + x[1], 0); });
    this.words.push(...own);
    return this.vertex.push([...at, 0, 0, 0, ...uv, 1, 0, 0, 1, 1, 1, 1, 1]) - 1;
  }
  tube(rings, sides, at, weights) {
    const first = this.vertex.length, id = (i, j) => first + i * (sides + 1) + j;
    for (let i = 0; i <= rings; ++i) for (let j = 0; j <= sides; ++j) { const p = at(i / rings, (j % sides) / sides); this.point(p, [i / rings, j / sides], weights(p, i / rings)); }
    for (let i = 0; i < rings; ++i) for (let j = 0; j < sides; ++j) this.index.push(id(i, j), id(i, j + 1), id(i + 1, j), id(i + 1, j), id(i, j + 1), id(i + 1, j + 1));
    for (const [end, turn] of [[0, 1], [rings, 0]]) {
      const ring = Array.from({ length: sides }, (_, j) => this.vertex[id(end, j)]), middle = [0, 1, 2].map((k) => ring.reduce((n, p) => n + p[k], 0) / sides), tip = this.point(middle, [end / rings, .5], weights(middle, end / rings));
      for (let j = 0; j < sides; ++j) this.index.push(tip, id(end, j + turn), id(end, j + 1 - turn));
    }
  }
  done() {
    const sum = this.vertex.map(() => [0, 0, 0]), key = (v) => this.vertex[v].slice(0, 3).join(), places = new Map();
    for (let t = 0; t < this.index.length; t += 3) {
      const [a, b, c] = this.index.slice(t, t + 3), p = (v) => this.vertex[v].slice(0, 3), n = cross(less(p(b), p(a)), less(p(c), p(a)));
      for (const v of [a, b, c]) { const all = places.get(key(v)) ?? [0, 0, 0]; places.set(key(v), all.map((x, k) => x + n[k])); }
    }
    sum.forEach((_, v) => { this.vertex[v].splice(3, 3, ...unit(places.get(key(v)))); });
    return { vertex: Float32Array.from(this.vertex.flat()), index: Uint32Array.from(this.index), words: Uint32Array.from(this.words), joints: this.joints };
  }
}
// A trunk with a head, two arms and two legs in one closed surface. Up to eight of 21 joints move a corner.
function body(rings, sides) {
  const limbs = [[0, 1, 0], [.95, .3, .1], [-.95, .3, -.1], [.35, -.93, 0], [-.35, -.93, .05]].map(unit), shape = new Shape();
  shape.joints = [{ at: [0, 0, 0], parent: -1 }];
  for (const l of limbs) for (let k = 0; k < 4; ++k) shape.joints.push({ at: l.map((x) => x * (.25 + .2 * k)), parent: k ? shape.joints.length - 1 : 0 });
  const surface = (u, v) => {
    const a = Math.PI * (.004 + .992 * u), b = 2 * Math.PI * v, d = [Math.sin(a) * Math.cos(b), Math.cos(a), -Math.sin(a) * Math.sin(b)];
    return d.map((x) => x * (.22 + limbs.reduce((n, l) => n + .75 * Math.exp((dot(d, l) - 1) * 24), 0) + .004 * Math.sin(40 * a) * Math.cos(12 * b)));
  };
  shape.tube(rings, sides, surface, (p) => shape.joints.map(({ at }, joint) => [joint, Math.exp(-((Math.hypot(...less(p, at)) / .16) ** 2)) + 1e-9]));
  return shape.done();
}
// Twelve cables one metre long and eight millimetres thick, each on eleven joints of its own. Two of them move a corner.
const CABLES = 12, THICK = .008;
function cables(rings, sides) {
  const shape = new Shape();
  shape.joints = [];
  for (let c = 0; c < CABLES; ++c) {
    const first = shape.joints.length, line = (u) => [u, .03 * Math.sin(5 * u + c) + .025 * (c % 4), .03 * Math.cos(7 * u + 2 * c) + .04 * Math.floor(c / 4)];
    for (let k = 0; k <= 10; ++k) shape.joints.push({ at: line(k / 10), parent: k ? first + k - 1 : -1 });
    shape.tube(rings, sides, (u, v) => { const [x, y, z] = line(u), a = 2 * Math.PI * v; return [x, y + (THICK / 2) * Math.cos(a), z + (THICK / 2) * Math.sin(a)]; },
      (_, u) => { const k = Math.min(9, Math.floor(u * 10)), f = u * 10 - k; return [[first + k, 1 - f], [first + k + 1, f]]; });
  }
  return shape.done();
}

const turned = (axis, a, scale = 1) => { const [x, y, z] = unit(axis), c = Math.cos(a), s = Math.sin(a), t = 1 - c; return [[t * x * x + c, t * x * y - s * z, t * x * z + s * y], [t * x * y + s * z, t * y * y + c, t * y * z - s * x], [t * x * z - s * y, t * y * z + s * x, t * z * z + c]].map((r) => r.map((v) => v * scale)); };
const joined = (a, b) => [0, 1, 2].flatMap((r) => [0, 1, 2, 3].map((c) => [0, 1, 2].reduce((n, k) => n + a[4 * r + k] * b[4 * k + c], c === 3 ? a[4 * r + 3] : 0)));
// Every joint turns by up to `most` about its own place and takes those below it along.
function bend(joints, most) {
  const out = [];
  for (const { at, parent } of joints) {
    const m = turned([random() - .5, random() - .5, random() - .5], most * (2 * random() - 1)), own = m.flatMap((r, k) => [...r, at[k] - dot(r, at)]);
    out.push(parent < 0 ? own : joined(out[parent], own));
  }
  return out;
}
// Any matrices at all, as a simulation or a body that comes apart may give.
const loose = (joints) => joints.map(() => turned([random() - .5, random() - .5, random() - .5], 7 * random(), .5 + random()).flatMap((r) => [...r, 2 * random() - 1]));

const made = ({ vertex, index, words }, held = null, Kind = Skin) => clusterMesh(vertex, index, 0, held, new Kind(words));
const at = (mesh, v) => mesh.vertex.subarray(16 * v, 16 * v + 3), corners = (mesh, c) => mesh.index.subarray(c.first, c.first + c.count);
const chosen = (mesh, ids) => Uint32Array.from(ids.flatMap((id) => [...corners(mesh, mesh.clusters[id])]));
const place = (mesh, palette) => { const known = new Map(); return (v) => known.get(v) ?? (known.set(v, posed(palette, mesh.skin.list[v], at(mesh, v))), known.get(v)); };
// Edges that no other triangle meets, where a posed picture would show a gap.
function gaps(index, where) {
  const edges = new Map(), names = new Map(), name = (v) => names.get(v) ?? (names.set(v, where(v).join()), names.get(v));
  for (let t = 0; t < index.length; t += 3) for (let k = 0; k < 3; ++k) {
    const a = name(index[t + k]), b = name(index[t + ((k + 1) % 3)]);
    if (a !== b) edges.set(a < b ? `${a} ${b}` : `${b} ${a}`, (edges.get(a < b ? `${a} ${b}` : `${b} ${a}`) ?? 0) + (a < b ? 1 : -1));
  }
  return [...edges.values()].filter(Boolean).length;
}
// How far some points are from the nearest of the triangles, the farthest last.
function astray(points, index, where) {
  const tri = Array.from({ length: index.length / 3 }, (_, t) => { const p = [0, 1, 2].map((k) => where(index[3 * t + k])), m = [0, 1, 2].map((k) => (p[0][k] + p[1][k] + p[2][k]) / 3); return { p, m, r: Math.max(...p.map((q) => Math.hypot(...less(q, m)))) }; });
  const side = (q, a, b) => { const e = less(b, a), w = less(q, a), t = Math.max(0, Math.min(1, dot(w, e) / (dot(e, e) || 1))); return Math.hypot(...w.map((x, k) => x - t * e[k])); };
  return points.map((q) => {
    let best = Infinity;
    for (const { p: [a, b, c], m, r } of tri) {
      if (Math.hypot(q[0] - m[0], q[1] - m[1], q[2] - m[2]) - r >= best) continue;
      const n = cross(less(b, a), less(c, a)), size = Math.hypot(...n), inside = size > 0 && [[a, b], [b, c], [c, a]].every(([u, v]) => dot(n, cross(less(v, u), less(q, u))) >= 0);
      best = Math.min(best, inside ? Math.abs(dot(n, less(q, a))) / size : Math.min(side(q, a, b), side(q, b, c), side(q, c, a)));
    }
    return best;
  }).sort((a, b) => a - b);
}
// A mesh whose simplifier sees it at rest alone.
class Blind extends Skin { widen(_, extra, weights) { return { wide: 9, extra, weights }; } }
const SHARP = .7; // 40 degrees at every joint.
const shapes = { body: body(160, 120), cables: cables(200, 8) }, meshes = Object.fromEntries(Object.entries(shapes).map(([name, shape]) => [name, made(shape)]));

test('the nearest point on a mesh is found, and of equally near triangles the first one', () => {
  for (const [name, { vertex, index, start }] of Object.entries(meshes)) {
    const at = new Float32Array(vertex.length / 16 * 3), own = Uint32Array.from(index, (i) => i - start), place = (i) => [...at.subarray(3 * i, 3 * i + 3)];
    for (let i = 0; i < at.length / 3; ++i) at.set(vertex.subarray(16 * i, 16 * i + 3), 3 * i);
    const find = nearest(own, at), points = Array.from({ length: 60 }, () => place(Math.floor(random() * at.length / 3)).map((v) => v + .1 * random() - .05));
    const found = points.map((q) => { const p = [0, 0, 0]; for (const [c, share] of find(...q)) place(c).forEach((v, k) => { p[k] += share * v; }); return Math.hypot(...less(p, q)); }).sort((a, b) => a - b);
    astray(points, own, place).forEach((far, i) => assert.ok(Math.abs(far - found[i]) < 1e-6, `${name}: ${far} and not ${found[i]}`));
  }
  const twice = nearest(Uint32Array.of(0, 1, 2, 3, 4, 5, 3, 4, 5), Float32Array.of(9, 0, 0, 10, 0, 0, 9, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0));
  assert.deepEqual(twice(0, 0, 2), [[3, 1]]);
  assert.deepEqual(nearest(Uint32Array.of(3, 4, 5, 0, 1, 2, 5, 4, 3), Float32Array.of(9, 0, 0, 10, 0, 0, 9, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0))(.25, .25, 1).map(([c]) => c), [3, 4, 5]);
});

test('a mesh without joints comes out as before they were known, to the last byte', () => {
  // Whole numbers in, so that every machine starts from the same bytes. The sums are from ea0f3220.
  const wave = (i, n) => { const t = (i % n) / n; return t < .5 ? 16 * t * (.5 - t) : -16 * (t - .5) * (1 - t); };
  const hills = (n) => {
    const v = new Float32Array((n + 1) ** 2 * 16), x = [];
    for (let i = 0; i <= n; ++i) for (let j = 0; j <= n; ++j) v.set([i / n, .06 * wave(3 * i, n) * wave(2 * j, n), j / n, 0, 1, 0, i / n, j / n, 1, 0, 0, 1, i / n, 1, j / n, 1], (i * (n + 1) + j) * 16);
    for (let i = 0; i < n; ++i) for (let j = 0; j < n; ++j) { const a = i * (n + 1) + j, b = a + n + 1; x.push(a, a + 1, b, b, a + 1, b + 1); }
    return [v, Uint32Array.from(x)];
  };
  const leaves = (n) => {
    const v = new Float32Array(n * 4 * 16), x = [];
    for (let i = 0; i < n; ++i) {
      const p = [(i * 7919 % 1000) / 500 - 1, (i * 104729 % 1000) / 500 - 1, (i * 1299709 % 1000) / 500 - 1];
      for (let k = 0; k < 4; ++k) v.set([p[0] + (k & 1) * .04, p[1] + (k >> 1) * .04, p[2] + (k & 1) * .02, 0, 0, 1, k & 1, k >> 1, 1, 0, 0, -1, 1, 1, 1, 1], (4 * i + k) * 16);
      x.push(4 * i, 4 * i + 1, 4 * i + 2, 4 * i + 2, 4 * i + 1, 4 * i + 3);
    }
    return [v, Uint32Array.from(x)];
  };
  const sum = (...parts) => { const h = createHash('sha256'); for (const p of parts) h.update(typeof p === 'string' ? p : new Uint8Array(p.buffer, p.byteOffset, p.byteLength)); return h.digest('hex').slice(0, 16); };
  for (const [source, mesh, whole, apart] of [[hills(96), 'e38b9afe689c22af', 'cab8648dcb87dc5a', 'f8595d87ab67127c'], [leaves(3000), '3bfa7e197b04d139', '9fe2ec2affe683c1', '9fe2ec2affe683c1']]) {
    const m = clusterMesh(...source), pieces = packClusters(m), one = clusterSection([{ clusters: pieces }]), two = clusterSection([{ clusters: pieces }], { apart: true });
    assert.deepEqual(Object.keys(m), ['vertex', 'index', 'clusters', 'groups', 'levels']);
    assert.equal(sum(m.vertex, m.index, JSON.stringify(m.clusters), JSON.stringify(m.groups), JSON.stringify(m.levels)), mesh);
    assert.equal(sum(one.bytes), whole);
    assert.equal(sum(two.bytes, ...(two.apart ?? [])), apart);
  }
});

test('joints and weights survive in every version of a mesh', () => {
  for (const [name, mesh] of Object.entries(meshes)) {
    const source = shapes[name], used = new Set(mesh.index), places = new Map();
    assert(mesh.levels.length >= 4 && mesh.vertex.length > source.vertex.length, 'Nothing became simpler');
    assert.equal(mesh.skin.list.length, mesh.vertex.length / 16);
    for (const v of used) {
      const list = mesh.skin.list[v], key = at(mesh, v).join();
      assert.equal(list.reduce((n, [, w]) => n + w, 0), WHOLE);
      assert(list.length >= 1 && list.length <= 8 && list.every(([joint, w]) => w > 0 && joint < source.joints.length));
      assert.deepEqual(places.get(key) ?? list, list, 'Corners at one place would part in a pose');
      places.set(key, list);
    }
    const real = new Float32Array(source.words.buffer); // Those of the mesh itself are as they came, but for rounding.
    for (let v = 0; v < source.vertex.length / 16; ++v) for (let k = 0; k < 8; ++k) {
      const own = mesh.skin.list[v].find(([joint]) => joint === source.words[16 * v + k]);
      if (real[16 * v + 8 + k] > 0) assert(Math.abs((own?.[1] ?? 0) / WHOLE - real[16 * v + 8 + k]) <= 1 / WHOLE);
    }
    for (const c of mesh.clusters) {
      const group = mesh.groups[c.group].joints;
      assert.deepEqual([...new Set([...corners(mesh, c)].flatMap((v) => mesh.skin.list[v].map(([joint]) => joint)))].sort((a, b) => a - b), c.joints);
      assert([...c.joints, ...(mesh.groups[c.from]?.joints ?? [])].every((joint) => group.includes(joint)), 'A simpler version follows fewer joints');
    }
  }
  for (const mesh of Object.values(meshes)) assert(mesh.clusters.every((c) => c.joints.length <= MOST_JOINTS));
  assert(meshes.cables.groups.some((g) => g.joints.length > MOST_JOINTS), 'No group follows the whole body');
});

test('a posed cluster stays inside the box of its joints, whatever the matrices are', () => {
  let outside = 0;
  for (const [name, mesh] of Object.entries(meshes)) for (let n = 0; n < 6; ++n) {
    const { joints } = shapes[name], palette = n % 2 ? loose(joints) : bend(joints, 1.5), where = place(mesh, palette);
    // What a record of the tree has: a sphere around those of its clusters, and the joints of its group.
    const records = mesh.groups.map(({ members, joints: own }) => {
      const balls = members.map((id) => mesh.clusters[id].bounds), middle = balls[0].slice(0, 3);
      return posedBox(palette, own, [...middle, Math.max(...balls.map((b) => Math.hypot(...less(middle, b)) + b[3]))]);
    });
    for (const c of mesh.clusters) {
      const boxes = [posedBox(palette, c.joints, c.bounds), records[c.group]], one = posedBox(palette, c.joints.slice(0, 1), c.bounds);
      const holds = ({ low, high }, p) => p.every((x, k) => x >= low[k] - 1e-6 && x <= high[k] + 1e-6);
      for (const v of new Set(corners(mesh, c))) {
        assert(boxes.every((box) => holds(box, where(v))), `A corner of ${name} leaves its box`);
        outside += !holds(one, where(v));
      }
    }
  }
  assert(outside > 1000, 'One joint would have done, so this test shows nothing');
});

// The error is an estimate, as it is for meshes that stand still: 99 of 100 points stay below what is allowed.
test('picked clusters of a bent mesh meet without a gap and hardly stray', () => {
  let mixed = 0;
  for (const [name, mesh] of Object.entries(meshes)) {
    let careful = 0, blind = 0;
    const other = made(shapes[name], null, Blind), whole = shapes[name].index.length;
    for (let n = 0; n < 8; ++n) {
      const palette = bend(shapes[name].joints, SHARP), away = [1.6, 3, 8, 25][n % 4], view = [...unit([random() - .5, random() - .5, random() - .5]), away];
      const where = place(mesh, palette), ids = pickPosed(mesh, palette, view, 1000, 1), picked = chosen(mesh, ids);
      assert.equal(gaps(picked, where), 0, `Gaps in ${name} from ${away} m`);
      const apart = loose(shapes[name].joints);
      assert.equal(gaps(chosen(mesh, pickPosed(mesh, apart, view, 1000, 1)), place(mesh, apart)), 0, `Gaps in ${name} with any matrices`);
      const levels = new Set(ids.map((id) => mesh.levels.findIndex(({ first, count }) => id < first + count)));
      mixed += levels.size > 1;
      if (away === 25) assert(picked.length < whole / 4, `${name} keeps ${picked.length / 3} triangles far away`);
      const points = Array.from({ length: 200 }, (_, k) => where(Math.floor((k * shapes[name].vertex.length) / 16 / 200)));
      const pixels = (index, find) => astray(points, index, find).map((x) => (1000 * x) / away);
      const far = pixels(picked, where), without = place(other, palette);
      assert(far[197] < 1 && far[199] < 2, `${name} strays ${far[197]} and ${far[199]} pixels from ${away} m`);
      careful += far[199];
      blind += pixels(chosen(other, pickPosed(other, palette, view, 1000, 1)), without)[199];
    }
    if (name === 'body') assert(blind > 1.3 * careful, `${blind} for a simplifier that sees no pose and ${careful} for this one`);
  }
  assert(mixed >= 4, `Only ${mixed} views mixed levels`); // Those of the body from 8 and 25 m.
});

test('cables near the camera that bend by up to 40 degrees at every joint stay within a pixel', () => {
  const { cables: shape } = shapes, sorts = [meshes.cables, made(shape, null, Blind)], missed = [0, 0], poses = 24;
  for (let n = 0; n < poses; ++n) {
    const palette = bend(shape.joints, SHARP), away = n % 2 ? 1.6 : 3, view = [...unit([random() - .5, random() - .5, random() - .5]), away];
    sorts.forEach((mesh, k) => {
      const where = place(mesh, palette), points = Array.from({ length: 200 }, (_, i) => where(Math.floor((i * shape.vertex.length) / 16 / 200)));
      missed[k] += (1000 * astray(points, chosen(mesh, pickPosed(mesh, palette, view, 1000, 1)), where)[197]) / away >= 1;
    });
  }
  assert.equal(missed[0], 0, `${missed[0]} of ${poses} poses stray by more than a pixel`);
  assert(missed[1] >= 3, `Only ${missed[1]} of ${poses} poses miss for a simplifier that sees no pose, so this test shows little`);
});

test('a cable one or two pixels wide neither breaks nor grows', () => {
  const mesh = meshes.cables, { joints } = shapes.cables, finest = chosen(mesh, mesh.clusters.flatMap((c, id) => (c.from < 0 ? [id] : [])));
  const volumes = (index, where) => { // Of each cable. Its eleven joints name it.
    const out = new Float64Array(CABLES);
    for (let t = 0; t < index.length; t += 3) { const [a, b, c] = [0, 1, 2].map((k) => where(index[t + k])); out[Math.floor(mesh.skin.list[index[t]][0][0] / 11)] += dot(a, cross(b, c)) / 6; }
    return out;
  };
  for (const width of [2, 1]) for (let n = 0; n < 3; ++n) {
    const palette = bend(joints, .3), where = place(mesh, palette), away = (1000 * THICK) / width, picked = chosen(mesh, pickPosed(mesh, palette, [0, 0, 1, away], 1000, 1));
    assert.equal(gaps(picked, where), 0);
    assert(picked.length < .5 * finest.length, `${picked.length / finest.length} of the triangles are left`);
    const now = volumes(picked, where), before = volumes(finest, where);
    before.forEach((v, c) => { const thick = Math.sqrt(now[c] / v); assert(thick > .85 && thick < 1.1, `Cable ${c} is ${thick} times as thick at ${width} pixels`); });
    for (let c = 0; c < CABLES; ++c) { // One piece from end to end.
      const own = [], parent = new Map(), root = (a) => { while (parent.get(a) !== a) a = parent.get(a); return a; }, key = (v) => at(mesh, v).join();
      for (let t = 0; t < picked.length; t += 3) if (Math.floor(mesh.skin.list[picked[t]][0][0] / 11) === c) own.push([0, 1, 2].map((k) => key(picked[t + k])));
      for (const v of own.flat()) parent.set(v, v);
      for (const [a, b, d] of own) { parent.set(root(b), root(a)); parent.set(root(d), root(a)); }
      const ends = [...parent.keys()].map((k) => Number(k.split(',')[0]));
      assert.equal(new Set([...parent.keys()].map(root)).size, 1, `Cable ${c} breaks at ${width} pixels`);
      assert(Math.min(...ends) < away / 1000 && Math.max(...ends) > 1 - away / 1000, `Cable ${c} is shorter at ${width} pixels`);
    }
  }
});

test('loose lashes that follow joints cover as much from far away', () => {
  const count = 3000, shape = new Shape();
  shape.joints = [{ at: [-1, 0, 0], parent: -1 }, { at: [1, 0, 0], parent: 0 }];
  for (let i = 0; i < count; ++i) { // Strips of four triangles around a ball.
    const y = 1 - (2 * i + 1) / count, r = Math.sqrt(1 - y * y), [x, z] = [r * Math.cos(2.39996 * i), r * Math.sin(2.39996 * i)], a = [Math.cos(i), 0, Math.sin(i)], b = [-a[2] * .6, .8, a[0] * .6];
    const first = shape.vertex.length;
    for (let k = 0; k < 6; ++k) { const s = ((k >> 1) - 1) * .04, t = ((k & 1) - .5) * .04; shape.point([x + a[0] * s + b[0] * t, y + a[1] * s + b[1] * t, z + a[2] * s + b[2] * t], [(k >> 1) / 2, k & 1], [[0, .5 - x / 2.2], [1, .5 + x / 2.2]]); }
    for (const k of [0, 2]) shape.index.push(first + k, first + k + 1, first + k + 2, first + k + 2, first + k + 1, first + k + 3);
  }
  const lashes = shape.done(), mesh = made(lashes), palette = bend(shape.joints, .5), where = place(mesh, palette);
  const area = (index) => { let sum = 0; for (let t = 0; t < index.length; t += 3) { const [a, b, c] = [0, 1, 2].map((k) => where(index[t + k])); sum += Math.hypot(...cross(less(b, a), less(c, a))) / 2; } return sum; };
  for (const away of [20, 80]) {
    const picked = chosen(mesh, pickPosed(mesh, palette, [0, 0, 1, away], 1000, 1)), share = area(picked) / area(lashes.index);
    assert(share > .9 && share < 1.1 && picked.length <= .5 * lashes.index.length, `${share} of the lashes and ${picked.length / lashes.index.length} of the triangles are left at ${away} m`);
  }
});

test('where two parts of a body meet, held corners keep their joints in every version', () => {
  const { vertex, index, words } = shapes.body, held = Uint8Array.from({ length: vertex.length / 16 }, () => 0), upper = [];
  for (let t = 0; t < index.length; t += 3) if (Math.max(...[0, 1, 2].map((k) => Math.floor(index[t + k] / 121))) <= 80) upper.push(...index.subarray(t, t + 3));
  for (let j = 0; j <= 120; ++j) held[80 * 121 + j] = 1;
  const mesh = made({ vertex, index: Uint32Array.from(upper), words }, held), rim = new Set(Array.from({ length: 120 }, (_, j) => at(mesh, 80 * 121 + j).join()));
  for (const limit of [1, 30]) {
    const picked = chosen(mesh, pickPosed(mesh, bend(shapes.body.joints, .7), [0, 0, 1, 20], 1000, limit)), left = new Map([...picked].map((v) => [at(mesh, v).join(), v]));
    assert(picked.length < upper.length);
    for (const key of rim) assert.deepEqual(mesh.skin.list[left.get(key)], mesh.skin.list[80 * 121 + [...rim].indexOf(key)]);
  }
});

test('the stored clusters give back the joints, beside a mesh without any', () => {
  const plain = clusterMesh(shapes.body.vertex, shapes.body.index), packed = Object.values(meshes).map(packClusters), draws = [packed[0], null, packClusters(plain), packed[1], packed[0]].map((clusters) => ({ clusters }));
  for (const apart of [false, true]) {
    const section = clusterSection(draws, { apart }), words = new Uint32Array(section.bytes.buffer), real = new Float32Array(words.buffer);
    assert.equal(section.version, SKIN_VERSION);
    let o = 0;
    const take = (n) => words.subarray(o, o += n), list = (from, first, count) => Array.from({ length: count }, (_, k) => (from[first + (k >> 1)] >>> (16 * (k & 1))) & 0xffff);
    assert.equal(take(1)[0], apart ? 2 : 1);
    assert.deepEqual([...take(take(1)[0])], [0, NONE, 1, 2, 0]);
    const count = take(1)[0], heads = o, records = (o += count * MESH_WORDS, take(1)[0]), tree = o, names = (o += records * RECORD_WORDS, take(1)[0]), table = take(names), sizes = take(take(1)[0]);
    if (apart) { o += 2; take(sizes.length); const above = take(sizes.length).reduce((n, x) => n + x, 0); take(above); }
    const files = [...(section.apart ?? [])], pages = [...sizes].map((size) => (size >>> 31 ? files.shift() : take(size)));
    assert.equal(o, words.length);
    assert(pages.every((p) => p.length <= PAGE_WORDS));
    [meshes.body, plain, meshes.cables].forEach((mesh, m) => {
      const head = words.subarray(heads + m * MESH_WORDS, heads + (m + 1) * MESH_WORDS), origin = real.subarray(heads + m * MESH_WORDS, heads + m * MESH_WORDS + 4), last = m + 1 < count ? words[heads + (m + 1) * MESH_WORDS + 4] : records;
      if (!mesh.skin) { assert.equal(head[11], NONE); return; }
      const made = (c) => { const lod = c.from < 0 ? [] : mesh.groups[c.from].joints; return lod.length > MOST_JOINTS ? [] : lod; };
      const known = new Map(mesh.clusters.map((c) => [`${c.bounds} ${c.count / 3} ${c.error} ${c.joints} ${made(c)}`, c])), below = [];
      let seen = 0;
      for (let i = last - head[4] - 1; i >= 0; --i) {
        const r = words.subarray(tree + (head[4] + i) * RECORD_WORDS, tree + (head[4] + i + 1) * RECORD_WORDS), entry = table[head[11] + i], own = list(table, head[11] + (entry & 0xffffff), entry >>> 24), all = new Set();
        if (!(r[9] & GROUP)) for (let k = 0; k < r[9]; ++k) below[r[10] + k].forEach((joint) => all.add(joint));
        else for (let k = 0; k < (r[9] & ~GROUP); ++k) {
          const page = pages[head[7] + r[10]], numbers = new Float32Array(page.buffer, page.byteOffset, page.length), c = (r[11] + k) * CLUSTER_WORDS, triangles = page[c + 9] & 0xffff, size = page[c + 9] >>> 16;
          const joints = list(page, page[c + 14] & 0xffff, page[c + 14] >>> 16), most = page[c + 13] >>> 16, from = known.get(`${[...numbers.subarray(c, c + 4)]} ${triangles} ${numbers[c + 8]} ${joints} ${list(page, page[c + 15] & 0xffff, page[c + 15] >>> 16)}`);
          assert(from, 'A stored cluster with other joints than it was made with');
          const lod = from.from < 0 ? [] : mesh.groups[from.from].joints;
          const order = [...new Set(corners(mesh, from))];
          assert.equal(size, order.length);
          order.forEach((v, i) => {
            const at = list(page, (page[c + 13] & 0xffff) + i * Math.ceil(most / 2), most).map((n) => [joints[n & 31], n >>> 5]).filter(([, w]) => w);
            assert.deepEqual(at, mesh.skin.list[v]);
            const w = page.subarray(page[c + 10] + i * CORNER_WORDS), x = origin[0] + origin[3] * (w[0] & 0x1fffff);
            assert(Math.abs(x - mesh.vertex[16 * v]) <= origin[3]);
          });
          [...joints, ...lod].forEach((joint) => all.add(joint));
          ++seen;
        }
        below[i] = all;
        assert(own.length ? [...all].every((joint) => own.includes(joint)) : all.size > MOST_JOINTS, 'A record that knows less than what is below it');
      }
      assert.equal(seen, mesh.clusters.length);
    });
  }
});

test('any number of joints fits, a vertex without a weight does not, and an empty mesh is empty', () => {
  const { vertex, index, words } = body(20, 16), none = words.slice(), many = words.slice(), real = new Float32Array(many.buffer);
  none.fill(0, 16 * 7, 16 * 8);
  assert.throws(() => new Skin(none), /no weight/);
  for (let v = 0; v < vertex.length / 16; ++v) { many.fill(0, 16 * v, 16 * v + 16); many[16 * v] = v; real[16 * v + 8] = 1; }
  const crowded = made({ vertex, index, words: many });
  assert(crowded.clusters.every((c) => c.joints.length <= MOST_JOINTS) && packClusters(crowded).pages.length);
  const empty = made({ vertex, index: new Uint32Array(0), words });
  assert.deepEqual(empty.clusters, []);
  assert.equal(packClusters(empty), null);
});
