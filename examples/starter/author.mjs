// SPDX-License-Identifier: MIT
// Rebuild template/models/robot.glb and its Idle, Walk and Turn clips from the numbers below.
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
function turned(name, outline, finish, { position = [0, 0, 0], rotation = [0, 0, 0, 1], scale = [1, 1, 1], sides = 40, on } = {}) {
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
  // Positions are given in the robot's space. Hang the part on its joint.
  const joint = on?.getWorldTranslation() ?? [0, 0, 0];
  (on ?? scene).addChild(doc.createNode(name).setMesh(doc.createMesh(name).addPrimitive(primitive))
    .setTranslation(position.map((x, i) => x - joint[i])).setRotation(rotation).setScale(scale));
}
function joint(name, position, on) {
  const from = on?.getWorldTranslation() ?? [0, 0, 0];
  const node = doc.createNode(name).setTranslation(position.map((x, i) => x - from[i]));
  (on ?? scene).addChild(node);
  return node;
}
// Quarter circles joined into a pill with the given radius and flat middle.
const pill = (radius, flat, steps = 10) => [
  ...Array.from({ length: steps + 1 }, (_, i) => i / steps * Math.PI / 2 - Math.PI / 2).map((a) => [radius * Math.cos(a), -flat / 2 + radius * Math.sin(a)]),
  ...Array.from({ length: steps + 1 }, (_, i) => i / steps * Math.PI / 2).map((a) => [radius * Math.cos(a), flat / 2 + radius * Math.sin(a)]),
].map(([r, y], i, all) => [i === 0 || i === all.length - 1 ? 0 : r, y]);
const side = [0, 0, Math.SQRT1_2, Math.SQRT1_2]; // Y to X.
const front = [Math.SQRT1_2, 0, 0, Math.SQRT1_2]; // Y to Z.

const torso = joint('Torso', [0, 0.36, 0]);
const head = joint('HeadJoint', [0, 1.24, 0], torso);
turned('Body', pill(0.42, 0.2), shell, { position: [0, 0.72, 0], scale: [1, 1, 0.92], on: torso });
turned('Belt', [[0.425, -0.05], [0.445, -0.03], [0.445, 0.03], [0.425, 0.05]], cream, { position: [0, 0.66, 0], scale: [1, 1, 0.92], on: torso });
turned('Neck', [[0.16, 0], [0.16, 0.14]], dark, { position: [0, 1.18, 0], on: torso });
turned('Head', pill(0.27, 0.34), cream, { position: [0, 1.5, 0], rotation: side, on: head });
turned('Visor', pill(0.2, 0.3), dark, { position: [0, 1.5, 0.13], rotation: side, on: head });
const arms = [], wheels = [];
for (const x of [-0.15, 0.15]) {
  turned('Eye', [[0, 0.02], [0.055, 0.02]].reverse().concat([]), eye, { position: [x, 1.52, 0.315], rotation: front, sides: 24, on: head });
  const wheel = joint('WheelJoint', [x * 2.7, 0.26, 0]), arm = joint('ArmJoint', [x * 3.1, 1.02, 0.02], torso);
  wheels.push(wheel);
  arms.push(arm);
  turned('Wheel', [[0, -0.09], [0.2, -0.09], [0.26, -0.05], [0.26, 0.05], [0.2, 0.09], [0, 0.09]], rubber, { position: [x * 2.7, 0.26, 0], rotation: side, on: wheel });
  turned('Hub', [[0, -0.1], [0.1, -0.1], [0.1, 0.1], [0, 0.1]], cream, { position: [x * 2.7, 0.26, 0], rotation: side, sides: 24, on: wheel });
  turned('Spoke', pill(0.025, 0.32, 5), cream, { position: [x * 2.7 + Math.sign(x) * 0.08, 0.26, 0], sides: 12, on: wheel });
  turned('Arm', pill(0.08, 0.34), shell, { position: [x * 3.3, 0.84, 0.04], rotation: [0.13, 0, Math.sign(x) * 0.12, 0.984], on: arm });
}
turned('Antenna', [[0.015, 0], [0.015, 0.26]], dark, { position: [0.1, 1.74, 0], sides: 12, on: head });
turned('Beacon', pill(0.05, 0.001, 8), eye, { position: [0.1, 2.02, 0], sides: 20, on: head });

// Sample a curve over a loop. Both ends match, so the clip repeats without a jump.
const about = (axis) => (angle) => [0, 1, 2].map((i) => axis === i ? Math.sin(angle / 2) : 0).concat(Math.cos(angle / 2));
const [pitch, yaw, roll] = [0, 1, 2].map(about);
function clip(name, seconds, keys, tracks) {
  const animation = doc.createAnimation(name);
  const times = doc.createAccessor().setType('SCALAR').setBuffer(buffer)
    .setArray(Float32Array.from({ length: keys + 1 }, (_, i) => i / keys * seconds));
  for (const [node, path, curve] of tracks) {
    const values = Array.from({ length: keys + 1 }, (_, i) => curve(i / keys * 2 * Math.PI)).flat();
    const output = doc.createAccessor().setType(path === 'rotation' ? 'VEC4' : 'VEC3').setBuffer(buffer).setArray(new Float32Array(values));
    const sampler = doc.createAnimationSampler().setInput(times).setOutput(output);
    animation.addSampler(sampler).addChannel(doc.createAnimationChannel().setTargetNode(node).setTargetPath(path).setSampler(sampler));
  }
}
const lift = (height) => (a) => [0, 0.36 + height(a), 0];
clip('Idle', 3, 24, [
  [torso, 'translation', lift((a) => 0.012 * Math.sin(2 * a))],
  [torso, 'rotation', () => pitch(0)],
  [head, 'rotation', (a) => yaw(0.45 * Math.sin(a))],
  ...arms.map((arm, i) => [arm, 'rotation', (a) => roll((i ? 1 : -1) * (0.05 + 0.04 * Math.sin(a)))]),
  ...wheels.map((wheel) => [wheel, 'rotation', () => pitch(0)]),
]);
clip('Walk', 0.8, 16, [
  [torso, 'translation', lift((a) => 0.025 * Math.sin(2 * a))],
  [torso, 'rotation', () => pitch(0.14)],
  [head, 'rotation', (a) => pitch(-0.1 + 0.04 * Math.sin(2 * a))],
  ...arms.map((arm, i) => [arm, 'rotation', (a) => pitch((i ? 1 : -1) * 0.7 * Math.sin(a))]),
  ...wheels.map((wheel) => [wheel, 'rotation', (a) => pitch(a)]),
]);
// Turning left on the spot: the right wheel rolls forward and the left one back. Played
// backward it turns right. Added last, so Idle and Walk keep their clip numbers.
clip('Turn', 1, 16, [
  [torso, 'translation', lift((a) => 0.008 * Math.sin(2 * a))],
  [torso, 'rotation', () => pitch(0.04)],
  [head, 'rotation', () => yaw(0)],
  ...arms.map((arm, i) => [arm, 'rotation', (a) => roll((i ? 1 : -1) * (0.08 + 0.03 * Math.sin(2 * a)))]),
  ...wheels.map((wheel, i) => [wheel, 'rotation', (a) => pitch(i ? -a : a)]),
]);

const output = process.argv[2] ?? join(import.meta.dirname, 'template/models/robot.glb');
await new NodeIO().write(output, doc);
console.log(output);
