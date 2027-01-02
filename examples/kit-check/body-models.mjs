// SPDX-License-Identifier: MIT
// The bodies of kit-check-bodies:
//   node body-models.mjs <folder>
// A trunk of eight joints with a fringe of cut-out leaves (62,000 and 19,000 triangles), a star of sixteen joints
// where up to six of them pull at one corner (82,000), and a stalk that shape keys move as well. The plate is ground.
import { mkdirSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';
import { PNG } from 'pngjs';
import { importModel } from '../../raysynapse/animation/model.mjs';
import { paint } from './reference/mesh.mjs';

const folder = resolve(process.argv[2]), turn = 2 * Math.PI;
const unit = (v) => { const l = Math.hypot(...v) || 1; return v.map((x) => x / l); };
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const mesh = () => ({ at: [], normal: [], uv: [], joints: [], weights: [], index: [] });

// `follow` gives [joint, weight] pairs for a place, any number of them. The largest eight stay and add up to one.
function patch(to, across, down, place, follow) {
  const first = to.at.length / 3, step = 1e-4;
  for (let j = 0; j <= down; ++j) for (let i = 0; i <= across; ++i) {
    const s = i / across, t = j / down, slope = (a, b) => a.map((x, k) => x - b[k]), at = place(s, t);
    to.at.push(...at); to.uv.push(s, t);
    to.normal.push(...unit(cross(slope(place(s, t + step), place(s, t - step)), slope(place(s + step, t), place(s - step, t)))));
    const pairs = follow(at, s, t).filter(([, w]) => w > .002).sort((a, b) => b[1] - a[1]).slice(0, 8), sum = pairs.reduce((n, [, w]) => n + w, 0);
    for (let k = 0; k < 8; ++k) { to.joints.push(pairs[k]?.[0] ?? 0); to.weights.push((pairs[k]?.[1] ?? 0) / sum); }
  }
  for (let j = 0; j < down; ++j) for (let i = 0; i < across; ++i) {
    const a = first + j * (across + 1) + i, b = a + across + 1;
    to.index.push(a, b + 1, a + 1, a, b, b + 1);
  }
  return to;
}

// The four corners that belong to the joints of a chain: [joint, weight] for how far along it a place is.
const along = (x, count, first = 0) => {
  const at = Math.min(count - 1, Math.max(0, x)), low = Math.floor(at), part = at - low, soft = part * part * (3 - 2 * part);
  return [[first + low, 1 - soft], [first + Math.min(count - 1, low + 1), soft]];
};
const JOINTS = 8, HIGH = 2, girth = (a, y) => .2 + .05 * Math.sin(3.1 * y + .4) + .012 * Math.sin(9 * a) * Math.cos(21 * y) + .004 * Math.sin(31 * a + 47 * y);
const trunk = patch(mesh(), 96, 320, (s, t) => {
  const a = turn * s, y = HIGH * t, r = girth(a, y) * Math.min(1, Math.sqrt(Math.max(0, 1 - ((t - .97) / .03) ** 2 * (t > .97 ? 1 : 0)) + 1e-4));
  return [r * Math.cos(a), y, r * Math.sin(a)];
}, ([, y]) => along((y * JOINTS) / HIGH - .5, JOINTS));
const fringe = mesh();
for (let i = 0; i < 1200; ++i) { // Each leaf hangs from the trunk and follows the joints beside its foot.
  const a = 2.39996 * i, y = .25 + 1.65 * ((i * 389) % 1200) / 1200, out = [Math.cos(a), .35 + .5 * Math.sin(5 * i), Math.sin(a)], way = unit(out), side = unit(cross(way, [0, 1, 0])), up = cross(side, way);
  const foot = [Math.cos(a), 0, Math.sin(a)].map((v, k) => (k === 1 ? y : v * girth(a, y))), own = along((y * JOINTS) / HIGH - .5, JOINTS);
  patch(fringe, 2, 4, (s, t) => foot.map((v, k) => v + way[k] * .16 * t + side[k] * .045 * (2 * s - 1) + up[k] * (.02 * Math.abs(2 * s - 1) - .05 * t * t)), () => own);
}
// Five arms of three joints each around one in the middle.
const star = patch(mesh(), 320, 128, (s, t) => {
  const a = turn * s, b = Math.PI * (.003 + .994 * t), reach = .3 + .7 * Math.cos(2.5 * a) ** 2, r = Math.sin(b), wave = 1 + .03 * Math.sin(40 * a) * Math.sin(12 * b) * r;
  return [reach * r * wave * Math.cos(a), 1 + .16 * Math.cos(b) * (1 + .2 * Math.sin(17 * a) * r), reach * r * wave * Math.sin(a)];
}, ([x, , z]) => {
  const far = Math.hypot(x, z), pairs = [[0, Math.max(0, 1 - far / .3) + .01]];
  for (let arm = 0; arm < 5; ++arm) {
    const a = (turn * arm) / 5, toward = x * Math.cos(a) + z * Math.sin(a), beside = Math.abs(z * Math.cos(a) - x * Math.sin(a));
    const pull = Math.max(0, toward / .3) * Math.exp(-beside * 9);
    for (const [joint, w] of along((toward - .3) / .23, 3, 1 + 3 * arm)) pairs.push([joint, w * Math.min(1, pull)]);
  }
  return pairs;
});
const stalk = patch(mesh(), 64, 128, (s, t) => { const a = turn * s, r = .12 + .01 * Math.sin(20 * t + 5 * a); return [r * Math.cos(a), HIGH * t, r * Math.sin(a)]; }, ([, y]) => along((y * JOINTS) / HIGH - .5, JOINTS));
const plate = patch(mesh(), 4, 4, (s, t) => [24 * s - 12, 0, 24 * t - 12], () => [[0, 1]]);

// A leaf with holes: the alpha of its picture cuts it.
const leaf = (() => {
  const side = 256, png = new PNG({ width: side, height: side });
  for (let y = 0, i = 0; y < side; ++y) for (let x = 0; x < side; ++x, i += 4) {
    const u = 2 * (x + .5) / side - 1, v = (y + .5) / side, wide = Math.sin(Math.PI * Math.min(1, v * 1.04)) ** .7 * (.75 + .2 * Math.sin(38 * v)), hole = Math.hypot(((u * 3 + 9) % 1.5) - .75, ((v * 6) % 1.5) - .75) < .3;
    png.data.set([70 + 60 * v, 120 + 40 * Math.abs(u), 40, Math.abs(u) < wide && !hole ? 255 : 0], i);
  }
  return PNG.sync.write(png);
})();

async function write(name, joints, parts, clip) {
  const doc = new Document(), buffer = doc.createBuffer(), accessor = (type, array) => doc.createAccessor().setBuffer(buffer).setType(type).setArray(array);
  const scene = doc.createScene();
  doc.getRoot().setDefaultScene(scene);
  const nodes = joints.map(({ at, up }, k) => doc.createNode(`joint${k}`).setTranslation(up < 0 ? at : at.map((v, i) => v - joints[up].at[i])));
  joints.forEach(({ up }, k) => (up < 0 ? scene : nodes[up]).addChild(nodes[k]));
  const skin = joints.length ? doc.createSkin().setSkeleton(nodes[0]) : null;
  nodes.forEach((node) => skin.addJoint(node));
  skin?.setInverseBindMatrices(accessor('MAT4', Float32Array.from(joints.flatMap(({ at: [x, y, z] }) => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -x, -y, -z, 1]))));
  for (const { made, images, colour = [1, 1, 1, 1], cut, lift } of parts) {
    const picture = (bytes) => (bytes ? doc.createTexture().setImage(bytes).setMimeType('image/png') : null);
    const material = doc.createMaterial().setBaseColorFactor(colour).setRoughnessFactor(images?.orm ? 1 : .6).setMetallicFactor(images?.orm ? 1 : 0)
      .setBaseColorTexture(picture(images?.colour)).setNormalTexture(picture(images?.normal)).setMetallicRoughnessTexture(picture(images?.orm));
    if (cut) material.setAlphaMode('MASK').setAlphaCutoff(.5).setDoubleSided(true);
    const surface = doc.createPrimitive().setMaterial(material).setIndices(accessor('SCALAR', Uint32Array.from(made.index)))
      .setAttribute('POSITION', accessor('VEC3', Float32Array.from(made.at))).setAttribute('NORMAL', accessor('VEC3', Float32Array.from(made.normal))).setAttribute('TEXCOORD_0', accessor('VEC2', Float32Array.from(made.uv)));
    if (skin) for (const set of [0, 1]) {
      const four = (from) => from.filter((_, i) => (i >> 2) % 2 === set);
      surface.setAttribute(`JOINTS_${set}`, accessor('VEC4', Uint8Array.from(four(made.joints)))).setAttribute(`WEIGHTS_${set}`, accessor('VEC4', Float32Array.from(four(made.weights))));
    }
    const node = doc.createNode().setMesh(doc.createMesh().addPrimitive(surface));
    if (lift) surface.addTarget(doc.createPrimitiveTarget('lift').setAttribute('POSITION', accessor('VEC3', Float32Array.from(made.at, (_, i) => (i % 3 === 0 ? lift(made.at[i + 1]) : 0)))));
    scene.addChild(skin ? node.setSkin(skin) : node);
  }
  if (clip) {
    const frames = 31, times = accessor('SCALAR', Float32Array.from({ length: frames }, (_, i) => (2 * i) / (frames - 1))), animation = doc.createAnimation('move');
    nodes.forEach((node, k) => {
      const turns = Array.from({ length: frames }, (_, i) => { const [axis, angle] = clip(k, (2 * i) / (frames - 1)), a = unit(axis), s = Math.sin(angle / 2); return [a[0] * s, a[1] * s, a[2] * s, Math.cos(angle / 2)]; });
      const sampler = doc.createAnimationSampler().setInput(times).setOutput(accessor('VEC4', Float32Array.from(turns.flat())));
      animation.addSampler(sampler).addChannel(doc.createAnimationChannel().setTargetNode(node).setTargetPath('rotation').setSampler(sampler));
    });
  }
  const source = join(folder, `${name}.glb`);
  writeFileSync(source, await new NodeIO().writeBinary(doc));
  await importModel(source, join(folder, `${name}.${skin ? 'rig' : 'pack'}`));
  if (name === 'trunk' || name === 'stump') await importModel(source, join(folder, `${name}-s.${skin ? 'rig' : 'pack'}`), { stream: true });
  rmSync(source);
}

mkdirSync(folder, { recursive: true });
const chain = Array.from({ length: JOINTS }, (_, k) => ({ at: [0, (HIGH * k) / JOINTS, 0], up: k - 1 }));
const arms = [{ at: [0, 1, 0], up: -1 }];
for (let arm = 0; arm < 5; ++arm) for (let k = 0; k < 3; ++k) {
  const a = (turn * arm) / 5, far = .3 + .23 * k;
  arms.push({ at: [far * Math.cos(a), 1, far * Math.sin(a)], up: k ? arms.length - 1 : 0 });
}
// Every joint swings twice as fast as it would take to go unseen between two frames.
const sway = (k, t) => [[Math.cos(k), .3, Math.sin(k)], k ? .42 * Math.sin(Math.PI * t + .7 * k) : 0];
await write('trunk', chain, [{ made: trunk, images: paint(512, 1, [.5, .34, .22]) }, { made: fringe, images: { colour: leaf }, cut: true }], sway);
await write('star', arms, [{ made: star, images: paint(512, 2, [.55, .2, .14]) }], (k, t) => {
  if (!k) return [[0, 1, 0], .3 * Math.sin(Math.PI * t)];
  const a = (turn * Math.floor((k - 1) / 3)) / 5;
  return [[-Math.sin(a), 0, Math.cos(a)], .5 * Math.sin(Math.PI * t + 1.3 * k)];
});
await write('stalk', chain, [{ made: stalk, colour: [.3, .5, .2, 1], lift: (y) => (y > 1.2 ? .2 * (y - 1.2) : 0) }], sway);
await write('plate', [], [{ made: plate, colour: [.32, .31, .3, 1] }], null);
// Without joints, so its clusters always draw.
await write('stump', [], [{ made: stalk, colour: [.45, .3, .2, 1] }], null);
