import assert from 'node:assert/strict';
import test from 'node:test';
import { Document } from '@gltf-transform/core';
import { orderMeshes, orderTriangles, transformed } from './triangle-order.mjs';

// A grid of quads with its triangles in a scattered order.
function grid(side, step) {
  const triangles = [];
  for (let y = 0; y < side; ++y)
    for (let x = 0; x < side; ++x) {
      const a = y * (side + 1) + x, b = a + 1, c = a + side + 1, d = c + 1;
      triangles.push([a, b, d], [a, d, c]);
    }
  const count = triangles.length;
  return Uint32Array.from(Array.from({ length: count }, (_, i) => triangles[(i * step) % count]).flat());
}
// Each triangle from its smallest corner on, which keeps its winding, in sorted order.
const contents = (indices) => {
  const rows = [];
  for (let i = 0; i < indices.length; i += 3) {
    const t = [...indices.slice(i, i + 3)], first = t.indexOf(Math.min(...t));
    rows.push([0, 1, 2].map((k) => t[(first + k) % 3]).join());
  }
  return rows.sort();
};

test('reuses vertices and keeps every triangle with its winding', async () => {
  const scattered = grid(40, 1009), ordered = await orderTriangles(scattered);
  assert.deepEqual(contents(ordered), contents(scattered));
  assert(transformed(ordered) < 0.5 * transformed(scattered));
});

test('returns a list that cannot get better, and an empty one', async () => {
  const once = await orderTriangles(grid(12, 1));
  assert.equal(await orderTriangles(once), once);
  for (const short of [new Uint32Array(0), Uint32Array.of(4, 2, 7)]) assert.equal(await orderTriangles(short), short);
});

test('a blended surface keeps the order of its file, also when it shares the list', async () => {
  const doc = new Document(), buffer = doc.createBuffer(), source = Uint16Array.from(grid(10, 37));
  const list = () => doc.createAccessor().setType('SCALAR').setArray(source.slice()).setBuffer(buffer);
  const [solid, glass, shared] = [list(), list(), list()];
  const primitive = (indices, mode) =>
    doc.createPrimitive().setIndices(indices).setMaterial(doc.createMaterial().setAlphaMode(mode));
  await orderMeshes([primitive(solid, 'MASK'), primitive(glass, 'BLEND'), primitive(shared, 'OPAQUE'),
    primitive(shared, 'BLEND'), doc.createPrimitive()]);
  assert.notDeepEqual(solid.getArray(), source);
  assert(solid.getArray() instanceof Uint16Array);
  assert.deepEqual(contents(solid.getArray()), contents(source));
  assert.deepEqual(glass.getArray(), source);
  assert.deepEqual(shared.getArray(), source);
});
