// SPDX-License-Identifier: MIT
// Writes the triangles of a model as plain numbers, for set.py.
//
//   node examples/worlds/flats/author/parts.mjs examples/worlds/flats/car.glb OUTPUT/car
import { mkdirSync, writeFileSync } from 'node:fs';
import { open } from './pack.mjs';

const [source, target] = process.argv.slice(2);
if (!target) throw new Error('Usage: node parts.mjs model.glb folder');
mkdirSync(target, { recursive: true });
const parts = [];
for (const node of (await open(source)).getRoot().listNodes()) {
  const m = node.getWorldMatrix();
  const moved = (v, w) => [0, 1, 2].map((r) => m[r] * v[0] + m[r + 4] * v[1] + m[r + 8] * v[2] + m[r + 12] * w);
  for (const part of node.getMesh()?.listPrimitives() ?? []) {
    const place = part.getAttribute('POSITION'), normal = part.getAttribute('NORMAL'), corners = new Float32Array(place.getCount() * 6);
    for (let i = 0; i < place.getCount(); ++i) {
      const n = moved(normal.getElement(i, []), 0), length = Math.hypot(...n) || 1;
      corners.set([...moved(place.getElement(i, []), 1), ...n.map((x) => x / length)], i * 6);
    }
    writeFileSync(`${target}/${parts.length}.corners`, corners);
    writeFileSync(`${target}/${parts.length}.triangles`, new Uint32Array(part.getIndices().getArray()));
    parts.push(part.getMaterial().getName());
  }
}
writeFileSync(`${target}/parts.json`, JSON.stringify(parts));
