// SPDX-License-Identifier: MIT
// Models that follow joints, with their simpler versions and clusters, and read again, without a GPU. Runs in make portable
// through CTest, which passes the C++ reader (raysynapse-body-tests) as RAYSYNAPSE_BODY_TESTS. Outside CTest the test
// looks for it in out/portable.
//   node --test raysynapse/animation/body-tests.mjs
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test, { after } from 'node:test';
import { Document, NodeIO } from '@gltf-transform/core';
import { Skin, WHOLE, posed } from '../assets/cluster-skin.mjs';
import { skinnedDetail } from '../assets/skinned.mjs';
import { compileRig } from './gltf.mjs';

const ROOT = resolve(import.meta.dirname, '../..');
const reader = (() => {
  if (process.env.RAYSYNAPSE_BODY_TESTS) return process.env.RAYSYNAPSE_BODY_TESTS;
  for (const name of ['raysynapse-body-tests.exe', 'raysynapse-body-tests']) {
    const path = join(ROOT, 'out/portable/raysynapse/stage', name);
    if (existsSync(path)) return path;
  }
  return null;
})();
const dir = mkdtempSync(join(tmpdir(), 'rs-body-'));
after(() => rmSync(dir, { recursive: true, force: true }));

// A circle from sums and products alone, so every machine starts from the same bytes.
function circle(turn) {
  const quarter = Math.floor(4 * turn) % 4, t = (4 * turn) % 1, d = 1 + t * t;
  let [x, y] = [(1 - t * t) / d, (2 * t) / d];
  for (let k = 0; k < quarter; ++k) [x, y] = [-y, x];
  return [x, y];
}
// The rows `from` to `to` of a sleeve of 96 sides around the y axis, two metres high in 256 rows. The joints sit
// half a metre apart, and every corner follows the two that are nearest. `aside` moves it out of the way of another.
function sleeve(from, to, aside = 0) {
  const out = { position: [], normal: [], tangent: [], uv: [], joints: [], weights: [], index: [] };
  for (let i = from; i <= to; ++i)
    for (let j = 0; j <= 96; ++j) {
      const [x, z] = circle((j % 96) / 96), y = i / 128, bulge = .15 + ((i * 7) % 16) / 4000, at = Math.min(3, Math.floor(2 * y)), part = 2 * y - at;
      out.position.push(aside + bulge * x, y, bulge * z);
      out.normal.push(x, 0, z);
      out.tangent.push(-z, 0, x, 1);
      out.uv.push(j / 96, i / 256);
      out.joints.push(at, Math.min(3, at + 1), 0, 0);
      out.weights.push(at === 3 ? 1 : 1 - part, at === 3 ? 0 : part, 0, 0);
    }
  for (let i = 0; i < to - from; ++i) for (let j = 0; j < 96; ++j) { const a = i * 97 + j, b = a + 97; out.index.push(a, b, a + 1, a + 1, b, b + 1); }
  return out;
}
// Loose strips along the same joints, as hair has them. Each piece of a strip follows one joint alone.
function strips(count) {
  const out = { position: [], normal: [], tangent: [], uv: [], joints: [], weights: [], index: [] };
  for (let s = 0; s < count; ++s) {
    const x = ((s * 389) % 1000) / 1000 - .5, z = ((s * 727) % 1000) / 1000 - .5, first = out.position.length / 3;
    for (let i = 0; i <= 16; ++i)
      for (const side of [0, 1]) {
        const y = i / 8, at = Math.min(3, i >> 2);
        out.position.push(x + side / 64, y, z);
        out.normal.push(0, 0, 1);
        out.tangent.push(1, 0, 0, 1);
        out.uv.push(side, i / 16);
        out.joints.push(at, 0, 0, 0);
        out.weights.push(1, 0, 0, 0);
      }
    for (let i = 0; i < 16; ++i) { const a = first + 2 * i; out.index.push(a, a + 1, a + 2, a + 2, a + 1, a + 3); }
  }
  return out;
}
// A model of these parts on a chain of four joints with one clip that bends it. The first joint can `grow` them all.
async function model(name, meshes, grow = 1) {
  const doc = new Document(), buffer = doc.createBuffer(), accessor = (type, array) => doc.createAccessor().setBuffer(buffer).setType(type).setArray(array);
  const nodes = [0, 1, 2, 3].map((k) => doc.createNode(`joint${k}`).setTranslation([0, k ? .5 : 0, 0]));
  nodes.forEach((node, k) => k && nodes[k - 1].addChild(node));
  nodes[0].setScale([grow, grow, grow]);
  const skin = doc.createSkin().setSkeleton(nodes[0]);
  nodes.forEach((node) => skin.addJoint(node));
  skin.setInverseBindMatrices(accessor('MAT4', Float32Array.from([0, 1, 2, 3].flatMap((k) => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -k / 2, 0, 1]))));
  const scene = doc.createScene().addChild(nodes[0]);
  doc.getRoot().setDefaultScene(scene);
  meshes.forEach((parts, m) => {
    const mesh = doc.createMesh(`${name}${m}`);
    for (const { blend, lift, ...part } of parts) {
      const surface = doc.createPrimitive().setMaterial(doc.createMaterial(`${name}${m}paint`).setAlphaMode(blend ? 'BLEND' : 'OPAQUE'))
        .setIndices(accessor('SCALAR', Uint32Array.from(part.index)))
        .setAttribute('POSITION', accessor('VEC3', Float32Array.from(part.position))).setAttribute('NORMAL', accessor('VEC3', Float32Array.from(part.normal)))
        .setAttribute('TANGENT', accessor('VEC4', Float32Array.from(part.tangent))).setAttribute('TEXCOORD_0', accessor('VEC2', Float32Array.from(part.uv)))
        .setAttribute('JOINTS_0', accessor('VEC4', Uint8Array.from(part.joints))).setAttribute('WEIGHTS_0', accessor('VEC4', Float32Array.from(part.weights)));
      if (lift) surface.addTarget(doc.createPrimitiveTarget('lift').setAttribute('POSITION', accessor('VEC3', Float32Array.from(part.position, (_, i) => (i % 3 === 0 && part.position[i + 1] < .25 ? .125 : 0)))));
      mesh.addPrimitive(surface);
    }
    scene.addChild(doc.createNode(`${name}${m}`).setMesh(mesh).setSkin(skin));
  });
  const input = accessor('SCALAR', Float32Array.from([0, 1])), output = accessor('VEC4', Float32Array.from([0, 0, 0, 1, .28, 0, 0, .96]));
  const sampler = doc.createAnimationSampler().setInput(input).setOutput(output);
  doc.createAnimation('bend').addSampler(sampler).addChannel(doc.createAnimationChannel().setTargetNode(nodes[2]).setTargetPath('rotation').setSampler(sampler));
  return new NodeIO().writeBinary(doc);
}
// Two parts that meet at one row of corners, one that is seen through, and one that a blend shape moves.
const body = await model('body', [[sleeve(0, 128), sleeve(128, 256)], [{ ...sleeve(0, 32, 1), blend: true }], [{ ...sleeve(0, 64, 2), lift: true }]]);
const hair = await model('hair', [[strips(400)]]);
const small = await model('small', [[strips(2)]]);
const large = await model('large', [[sleeve(0, 128)]], 4);
const write = async (source, name, options = {}) => { const file = join(dir, name); await compileRig(source, file, { toolRevision: 'test', ...options }); return readFileSync(file); };

// The chunks at the end of a file, and where they start.
function chunks(bytes) {
  const start = bytes.lastIndexOf('SCENE002'), found = [];
  for (const tag of ['LODS', 'CLUS']) { const at = bytes.indexOf(tag, start); if (at >= 0) found.push({ tag, at, version: bytes.readUInt32LE(at + 4), flags: bytes.readUInt32LE(at + 8), size: bytes.readUInt32LE(at + 12) }); }
  return found;
}

test('without its detail a model is the same file as before models had any', async () => {
  // The sums are of files that the importer of ea0f3220 wrote.
  for (const [source, sum] of [[body, '0a5bec3f48c58cfffdf783b9deb106e4905baa90ff11d76ed76dadabc9823cea'], [hair, 'e07d3cca7def77183aab86e5a85ccfaafb3c0cb6c7020e6042ffcdeae92b202a']]) {
    const bytes = await write(source, 'plain.rig', { detail: false });
    assert.equal(createHash('sha256').update(bytes).digest('hex'), sum);
    assert.deepEqual(chunks(bytes), []);
  }
});

// What else changes is the order of the vertices. The C++ reader below compares every corner.
test('detail adds optional chunks, and a part without versions stays as it is', async () => {
  for (const [source, tags] of [[body, ['LODS', 'CLUS']], [hair, ['LODS', 'CLUS']], [small, []]]) {
    const plain = await write(source, 'plain.rig', { detail: false }), full = await write(source, 'full.rig'), added = chunks(full);
    assert.deepEqual(added.map((c) => c.tag), tags);
    for (const { tag, version, flags } of added) assert.deepEqual([version, flags], [tag === 'CLUS' ? 3 : 1, 0], 'An older reader must be free to skip it');
    // The number of chunks is the last word of a file without any.
    const end = plain.length - 4;
    assert.equal(full.length, plain.length + added.reduce((n, c) => n + 16 + c.size, 0));
    assert.equal(full.readUInt32LE(end), added.length);
    assert.deepEqual(chunks(await write(source, 'none.rig', { virtualGeometry: false })).map((c) => c.tag), tags.slice(0, 1), 'Clusters without being asked');
    if (source === small) assert.equal(Buffer.compare(plain.subarray(0, end), full.subarray(0, end)), 0, 'Whole weights stay as they are');
  }
});

test('blend shapes, seen-through surfaces and rims keep their corners', async () => {
  let next = 0;
  const parts = [sleeve(0, 128), sleeve(128, 256), { ...sleeve(0, 32, 1), blends: true }, sleeve(0, 64, 2)].map((s, p) => {
    const start = next, count = s.position.length / 3, vertex = new Float32Array(16 * count), weights = new Uint32Array(16 * count), real = new Float32Array(weights.buffer);
    next += count;
    for (let v = 0; v < count; ++v) {
      vertex.set([...s.position.slice(3 * v, 3 * v + 3), ...s.normal.slice(3 * v, 3 * v + 3), ...s.uv.slice(2 * v, 2 * v + 2), ...s.tangent.slice(4 * v, 4 * v + 4), 1, 1, 1, 1], 16 * v);
      for (let k = 0; k < 2; ++k) { weights[16 * v + k] = s.joints[4 * v + k]; real[16 * v + 8 + k] = s.weights[4 * v + k]; }
    }
    return { vertex, weights, index: Uint32Array.from(s.index, (i) => i + start), start, skin: { first: 0, count: 4 }, blends: !!s.blends, shaped: p === 3 ? Array.from({ length: count }, (_, v) => v + start).filter((v) => vertex[16 * (v - start) + 1] < .25) : [] };
  });
  const bones = [0, 1, 2, 3].map((k) => ({ parent: k - 1 })), bindings = bones.map((_, k) => ({ bone: k, matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -k / 2, 0, 1] }));
  const before = parts.map((p) => ({ vertex: p.vertex.slice(), index: p.index.slice() })), whole = (vertex, v) => vertex.subarray(16 * v, 16 * v + 16).join();
  await skinnedDetail(parts, bones, bindings);
  // Every corner of every triangle is the one that it was. Each version uses the first vertices of its part and no
  // others, but for the part that a blend shape moves, whose vertices keep their places.
  const places = parts.map(({ vertex, index, start: from }, p) => {
    assert(index.every((v, i) => whole(vertex, v - from) === whole(before[p].vertex, before[p].index[i] - from)), 'A triangle has another corner');
    const now = new Map(Array.from({ length: vertex.length / 16 }, (_, v) => [whole(vertex, v), v + from]));
    return (v) => now.get(whole(before[p].vertex, v - from));
  });
  for (const { levels, start: from } of parts.slice(0, 2)) {
    const used = new Set();
    for (const { index } of levels.toReversed()) { index.forEach((v) => used.add(v)); assert.equal(Math.max(...used), from + used.size - 1, 'A version uses a vertex far from the start'); }
  }
  assert.deepEqual(parts[3].vertex, before[3].vertex);
  assert.deepEqual(parts.map((p) => !!p.clusters), [true, true, false, false]);
  assert.deepEqual(parts.map((p) => (p.levels?.length ?? 0) > 0), [true, true, false, true]);
  const row = (p, i) => Array.from({ length: 97 }, (_, j) => parts[p].start + i * 97 + j);
  for (const [p, stays] of [[0, row(0, 128).map(places[0])], [1, row(1, 0).map(places[1])], [3, parts[3].shaped]])
    for (const { index } of parts[p].levels) { const used = new Set(index); assert(stays.every((v) => used.has(v)), 'A corner that has to stay is gone'); }
  for (const { levels = [], index, start: from, vertex } of parts)
    levels.forEach((level, k) => {
      assert(level.index.length < (levels[k - 1]?.index ?? index).length && level.error >= (levels[k - 1]?.error ?? 0) && level.error > 0);
      assert(level.index.every((v) => v >= from && v < from + vertex.length / 16));
    });
  // Every joint bends by up to 40 degrees about any axis, on top of those before it. The importer measured its versions
  // in other poses, so 98 of 100 points stay within one and a half times the error that it found.
  let seed = 5;
  const random = () => (seed = (seed * 48271) % 2147483647) / 2147483647, list = new Skin(parts[0].weights).list;
  for (let round = 0; round < 4; ++round) {
    const palette = [];
    for (let k = 0; k < 4; ++k) {
      const angle = .7 * (2 * random() - 1), axis = [random() - .5, random() - .5, random() - .5], size = Math.hypot(...axis), [x, y, z] = axis.map((n) => n / size), c = Math.cos(angle), s = Math.sin(angle), d = 1 - c;
      const own = [[c + x * x * d, x * y * d - z * s, x * z * d + y * s], [y * x * d + z * s, c + y * y * d, y * z * d - x * s], [z * x * d - y * s, z * y * d + x * s, c + z * z * d]].map((r, i) => [...r, (i === 1 ? k / 2 : 0) - (r[1] * k) / 2]);
      const up = palette.at(-1);
      palette.push(!up ? own.flat() : [0, 1, 2].flatMap((i) => [0, 1, 2, 3].map((j) => [0, 1, 2].reduce((n, q) => n + up[4 * i + q] * own[q][j], j === 3 ? up[4 * i + 3] : 0))));
    }
    const at = (v) => posed(palette, list[v], parts[0].vertex.subarray(16 * v, 16 * v + 3)), points = Array.from({ length: 100 }, (_, k) => at(Math.floor((k * list.length) / 100)));
    for (const { index, error } of parts[0].levels.slice(1, 5)) {
      const far = points.map((p) => distance(p, index, at)).sort((a, b) => a - b);
      assert(far[97] <= 1.5 * error, `${far[97]} from a version with an error of ${error}`);
    }
  }
  assert(parts[0].weights.length === 16 * list.length && list.every((entries) => entries.reduce((n, [, w]) => n + w, 0) === WHOLE));
});

// From a point to the nearest of some triangles.
function distance(p, index, at) {
  const less = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]], dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2], cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
  const side = (a, b) => { const e = less(b, a), w = less(p, a), t = Math.max(0, Math.min(1, dot(w, e) / (dot(e, e) || 1))); return Math.hypot(...w.map((x, k) => x - t * e[k])); };
  let best = Infinity;
  for (let t = 0; t < index.length; t += 3) {
    const [a, b, c] = [at(index[t]), at(index[t + 1]), at(index[t + 2])], n = cross(less(b, a), less(c, a)), size = Math.hypot(...n);
    const inside = size > 0 && [[a, b], [b, c], [c, a]].every(([u, v]) => dot(n, cross(less(v, u), less(p, u))) >= 0);
    best = Math.min(best, inside ? Math.abs(dot(n, less(p, a))) / size : Math.min(side(a, b), side(b, c), side(c, a)));
  }
  return best;
}

test('a rig of version 1 has the triangles alone', async () => {
  assert.equal(Buffer.compare(await write(hair, 'old.rig', { version: 1 }), await write(hair, 'old.rig', { version: 1, detail: false })), 0);
  await assert.rejects(write(small, 'old.rig', { virtualGeometry: 'some' }), /Expected virtualGeometry/);
});

test('the C++ reader gives a stage the simpler versions and refuses damage by name', async (t) => {
  if (!reader) return t.skip('Build raysynapse-body-tests first: make portable, which runs this test through CTest');
  for (const [name, source] of Object.entries({ body, hair, small })) {
    await write(source, `${name}-plain.rig`, { detail: false });
    await write(source, `${name}.rig`);
  }
  await write(large, 'large.rig');
  await write(body, 'apart.rig', { stream: true });
  const said = execFileSync(reader, [dir], { encoding: 'utf8' });
  assert.match(said, /body tests passed/);
  t.diagnostic(said.trim());
});
