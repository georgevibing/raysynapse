// SPDX-License-Identifier: MIT
// Rebuild template/models/robot.glb from the numbers below.
//   node examples/starter/author.mjs [output.glb]
import { join } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';

const doc = new Document();
const buffer = doc.createBuffer();
const scene = doc.createScene('Robot');

function material(name, color, rough, metal = 0, glow) {
  const m = doc.createMaterial(name).setBaseColorFactor([...color, 1]).setRoughnessFactor(rough).setMetallicFactor(metal);
  return glow ? m.setEmissiveFactor(glow) : m;
}
const shell = material('Shell', [0.86, 0.42, 0.12], 0.35);
const cream = material('Cream', [0.82, 0.78, 0.68], 0.5);
const dark = material('Dark', [0.05, 0.06, 0.08], 0.4);
const rubber = material('Rubber', [0.03, 0.03, 0.035], 0.85);
const eye = material('Eye', [0.1, 0.5, 0.6], 0.3, 0, [0.15, 0.85, 1]);

// Sweep a [radius, height] outline around Y. Slopes are averaged below 50 degrees and kept sharp above.
function turned(name, outline, finish, { position = [0, 0, 0], rotation = [0, 0, 0, 1], scale = [1, 1, 1], sides = 40 } = {}) {
  const points = [], normals = [], indices = [];
  const slope = (i) => {
    const [a, b] = [outline[i], outline[i + 1]];
    const length = Math.hypot(b[0] - a[0], b[1] - a[1]);
    return [(b[1] - a[1]) / length, (a[0] - b[0]) / length];
  };
  for (let i = 0; i + 1 < outline.length; ++i) {
    const own = slope(i), first = points.length / 3;
    for (const end of [0, 1]) {
      const near = outline[i + end + (end ? 1 : -1)] && slope(end ? i + 1 : i - 1);
      const soft = near && own[0] * near[0] + own[1] * near[1] > 0.64;
      let n = soft ? [own[0] + near[0], own[1] + near[1]] : own;
      const size = Math.hypot(...n);
      n = n.map((x) => x / size);
      for (let s = 0; s <= sides; ++s) {
        const angle = (s % sides) / sides * 2 * Math.PI, [r, y] = outline[i + end];
        points.push(r * Math.sin(angle), y, r * Math.cos(angle));
        normals.push(n[0] * Math.sin(angle), n[1], n[0] * Math.cos(angle));
      }
    }
    for (let s = 0; s < sides; ++s) {
      const a = first + s, b = a + sides + 1;
      if (outline[i][0] > 0) indices.push(a, a + 1, b + 1);
      if (outline[i + 1][0] > 0) indices.push(a, b + 1, b);
    }
  }
  const accessor = (type, data) => doc.createAccessor().setType(type).setArray(data).setBuffer(buffer);
  const primitive = doc.createPrimitive().setMaterial(finish)
    .setAttribute('POSITION', accessor('VEC3', new Float32Array(points)))
    .setAttribute('NORMAL', accessor('VEC3', new Float32Array(normals)))
    .setIndices(accessor('SCALAR', new Uint16Array(indices)));
  scene.addChild(doc.createNode(name).setMesh(doc.createMesh(name).addPrimitive(primitive))
    .setTranslation(position).setRotation(rotation).setScale(scale));
}
// Quarter circles joined into a pill with the given radius and flat middle.
const pill = (radius, flat, steps = 10) => [
  ...Array.from({ length: steps + 1 }, (_, i) => i / steps * Math.PI / 2 - Math.PI / 2).map((a) => [radius * Math.cos(a), -flat / 2 + radius * Math.sin(a)]),
  ...Array.from({ length: steps + 1 }, (_, i) => i / steps * Math.PI / 2).map((a) => [radius * Math.cos(a), flat / 2 + radius * Math.sin(a)]),
].map(([r, y], i, all) => [i === 0 || i === all.length - 1 ? 0 : r, y]);
const side = [0, 0, Math.SQRT1_2, Math.SQRT1_2]; // Y to X.
const front = [Math.SQRT1_2, 0, 0, Math.SQRT1_2]; // Y to Z.

turned('Body', pill(0.42, 0.2), shell, { position: [0, 0.72, 0], scale: [1, 1, 0.92] });
turned('Belt', [[0.425, -0.05], [0.445, -0.03], [0.445, 0.03], [0.425, 0.05]], cream, { position: [0, 0.66, 0], scale: [1, 1, 0.92] });
turned('Neck', [[0.16, 0], [0.16, 0.14]], dark, { position: [0, 1.18, 0] });
turned('Head', pill(0.27, 0.34), cream, { position: [0, 1.5, 0], rotation: side });
turned('Visor', pill(0.2, 0.3), dark, { position: [0, 1.5, 0.13], rotation: side });
for (const x of [-0.15, 0.15]) {
  turned('Eye', [[0, 0.02], [0.055, 0.02]].reverse().concat([]), eye, { position: [x, 1.52, 0.315], rotation: front, sides: 24 });
  turned('Wheel', [[0, -0.09], [0.2, -0.09], [0.26, -0.05], [0.26, 0.05], [0.2, 0.09], [0, 0.09]], rubber,
    { position: [x * 2.7, 0.26, 0], rotation: side });
  turned('Hub', [[0, -0.1], [0.1, -0.1], [0.1, 0.1], [0, 0.1]], cream, { position: [x * 2.7, 0.26, 0], rotation: side, sides: 24 });
  turned('Arm', pill(0.08, 0.34), shell, { position: [x * 3.3, 0.84, 0.04], rotation: [0.13, 0, Math.sign(x) * 0.12, 0.984] });
}
turned('Antenna', [[0.015, 0], [0.015, 0.26]], dark, { position: [0.1, 1.74, 0], sides: 12 });
turned('Beacon', pill(0.05, 0.001, 8), eye, { position: [0.1, 2.02, 0], sides: 20 });

const output = process.argv[2] ?? join(import.meta.dirname, 'template/models/robot.glb');
await new NodeIO().write(output, doc);
console.log(output);
