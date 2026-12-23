// SPDX-License-Identifier: MIT
//   node robot-uv.mjs <robot.glb> <out.glb>
// Gives the starter robot texture coordinates for the eye step of kit-check --lobes: a slanted view of each
// part, from 0 to 1. The robot has no textures, so nothing else looks different.
import { NodeIO } from '@gltf-transform/core';

const [, , from, to] = process.argv;
const doc = await new NodeIO().read(from);
for (const mesh of doc.getRoot().listMeshes())
  for (const primitive of mesh.listPrimitives()) {
    const position = primitive.getAttribute('POSITION'), at = [];
    for (let i = 0, p = []; i < position.getCount(); ++i) {
      position.getElement(i, p);
      at.push(p[0] + 0.5 * p[2], p[1] + 0.3 * p[2]);
    }
    const low = [Infinity, Infinity], high = [-Infinity, -Infinity];
    at.forEach((x, i) => { low[i % 2] = Math.min(low[i % 2], x); high[i % 2] = Math.max(high[i % 2], x); });
    const size = Math.max(high[0] - low[0], high[1] - low[1]);
    primitive.setAttribute('TEXCOORD_0', doc.createAccessor().setType('VEC2').setBuffer(position.getBuffer())
      .setArray(Float32Array.from(at, (x, i) => 0.5 + (x - (low[i % 2] + high[i % 2]) / 2) / size)));
  }
await new NodeIO().write(to, doc);
