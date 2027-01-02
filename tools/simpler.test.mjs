import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { Document, NodeIO } from '@gltf-transform/core';
import { importModel } from '../raysynapse/animation/model.mjs';
import { levelSection } from '../raysynapse/assets/levels.mjs';
import { LEVEL_LIMIT, simplerLevels, simplifierReady } from '../raysynapse/assets/simpler.mjs';

// A square sheet with gentle waves, interleaved like geometry.mjs: position, normal, uv, tangent, colour.
function sheet(side, height = 0.02) {
  const vertex = new Float32Array((side + 1) ** 2 * 16), index = [];
  for (let y = 0; y <= side; ++y)
    for (let x = 0; x <= side; ++x) {
      const u = x / side, v = y / side, n = [-3 * height * Math.cos(3 * u), 0, 1], l = Math.hypot(...n);
      vertex.set([u, v, height * Math.sin(3 * u), ...n.map((c) => c / l), u, v, 1, 0, 0, 1, 1, 1, 1, 1], (y * (side + 1) + x) * 16);
      if (x < side && y < side) {
        const a = y * (side + 1) + x, b = a + 1, c = a + side + 1;
        index.push(a, b, c + 1, a, c + 1, c);
      }
    }
  return { vertex, index: Uint32Array.from(index) };
}
await simplifierReady;

test('each simpler version halves the triangles over the same vertices', () => {
  const { vertex, index } = sheet(64), levels = simplerLevels(vertex, index);
  assert(levels.length >= 3 && levels.length <= LEVEL_LIMIT);
  let before = { index, error: 0 };
  for (const level of levels) {
    assert(level.index.length % 3 === 0 && level.index.length <= 0.85 * before.index.length);
    assert(level.error >= before.error && level.error < 0.05, 'The error grows and stays small on a nearly flat sheet');
    assert(level.index.every((i) => i < vertex.length / 16));
    before = level;
  }
  // The outline survives: the area over the ground plane is still one.
  const { index: last } = levels.at(-1);
  let area = 0;
  for (let i = 0; i < last.length; i += 3) {
    const [a, b, c] = [0, 1, 2].map((k) => vertex.subarray(last[i + k] * 16, last[i + k] * 16 + 2));
    area += ((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])) / 2;
  }
  assert(Math.abs(area - 1) < 1e-3, `Outline changed: ${area}`);
});

test('scene indices count from the first vertex of the mesh', () => {
  const { vertex, index } = sheet(32), local = simplerLevels(vertex, index), placed = simplerLevels(vertex, index.map((i) => i + 500), 500);
  assert.equal(placed.length, local.length);
  for (const [i, level] of placed.entries()) {
    assert.deepEqual(level.index, local[i].index.map((v) => v + 500));
    assert.equal(level.error, local[i].error);
  }
});

test('a small mesh has no simpler version', () => {
  const { vertex, index } = sheet(4);
  assert.deepEqual(simplerLevels(vertex, index), []);
  assert.equal(levelSection([{ levels: [] }, {}]), null);
});

test('draws of one mesh share its triangles in the file', () => {
  const { vertex, index } = sheet(32), levels = simplerLevels(vertex, index), section = levelSection([{ levels }, {}, { levels }]);
  assert.deepEqual([section.tag, section.version, section.flags], ['LODS', 1, 0]);
  const view = new DataView(section.bytes.buffer), uint = (i) => view.getUint32(i * 4, true);
  assert.equal(uint(0), 2 * levels.length);
  for (let i = 0; i < 2 * levels.length; ++i) {
    const level = levels[i % levels.length];
    assert.equal(uint(1 + i * 4), i < levels.length ? 0 : 2);
    assert.equal(uint(3 + i * 4), level.index.length);
    assert.equal(view.getFloat32((4 + i * 4) * 4, true), Math.fround(level.error));
    const first = 2 + 8 * levels.length + uint(2 + i * 4);
    assert.deepEqual([...level.index.slice(0, 6)], [0, 1, 2, 3, 4, 5].map((k) => uint(first + k)));
  }
  const total = levels.reduce((n, l) => n + l.index.length, 0);
  assert.equal(uint(1 + 8 * levels.length), total);
  assert.equal(section.bytes.length, 8 + 32 * levels.length + 4 * total);
});

// A model whose sheet is solid, blended or on a moving node, through the importer that games use.
async function imported(folder, name, { alpha = 'OPAQUE', moving = false, ...options } = {}) {
  const { vertex, index } = sheet(32), doc = new Document(), buffer = doc.createBuffer(), n = vertex.length / 16;
  const part = (from, size) => Float32Array.from({ length: n * size }, (_, i) => vertex[Math.floor(i / size) * 16 + from + (i % size)]);
  const attribute = (type, data) => doc.createAccessor().setType(type).setArray(data).setBuffer(buffer);
  const primitive = doc.createPrimitive().setIndices(attribute('SCALAR', index)).setAttribute('POSITION', attribute('VEC3', part(0, 3)))
    .setAttribute('NORMAL', attribute('VEC3', part(3, 3))).setAttribute('TEXCOORD_0', attribute('VEC2', part(6, 2)))
    .setMaterial(doc.createMaterial('Sheet').setAlphaMode(alpha));
  const node = doc.createNode('Sheet').setMesh(doc.createMesh('Sheet').addPrimitive(primitive));
  doc.createScene('Scene').addChild(node);
  if (moving) {
    const sampler = doc.createAnimationSampler().setInput(attribute('SCALAR', Float32Array.of(0, 1))).setOutput(attribute('VEC3', Float32Array.of(0, 0, 0, 0, 1, 0)));
    doc.createAnimation('Lift').addSampler(sampler).addChannel(doc.createAnimationChannel().setTargetNode(node).setTargetPath('translation').setSampler(sampler));
  }
  const input = join(folder, name + '.glb'), output = join(folder, name + '.pack');
  await new NodeIO().write(input, doc);
  await importModel(input, output, options);
  return readFileSync(output).includes(Buffer.from([...Buffer.from('LODS'), 1, 0, 0, 0, 0, 0, 0, 0]));
}

test('an imported model has simpler versions, a blended one has none', async () => {
  const folder = mkdtempSync(join(tmpdir(), 'simpler-'));
  try {
    assert(await imported(folder, 'solid'));
    assert(await imported(folder, 'leaf', { alpha: 'MASK' }));
    assert(!(await imported(folder, 'glass', { alpha: 'BLEND' })));
    assert(await imported(folder, 'lift', { moving: true }));
    // Asked to stay small, still and moving models hold their own triangles alone, even where clusters are asked for.
    for (const moving of [false, true]) {
      const name = `small-${moving}`;
      assert(!(await imported(folder, name, { moving, detail: false, virtualGeometry: true })));
      assert(!readFileSync(join(folder, name + '.pack')).includes('CLUS'));
    }
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test('simpler versions wait for the whole library, also when one part of it loads late', () => {
  const late = `const { instantiate } = WebAssembly;
    WebAssembly.instantiate = async (...given) => {
      const made = await instantiate(...given);
      if (made.instance?.exports.meshopt_encodeVertexBuffer) await new Promise((done) => setTimeout(done, 100));
      return made;
    };
    const { simplerLevels, simplifierReady } = await import(${JSON.stringify(new URL('../raysynapse/assets/simpler.mjs', import.meta.url).href)});
    await simplifierReady;
    const { vertex, index } = (${sheet})(40);
    console.log(simplerLevels(vertex, index).length);`;
  assert(Number(execFileSync(process.execPath, ['--input-type=module', '--eval', late], { encoding: 'utf8' })) > 0);
});
