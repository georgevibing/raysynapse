// SPDX-License-Identifier: MIT
// Gives the driver eyes for a close shot. The body it comes from has a large ball behind a slot, a flat iris and
// lashes on cards. eyes.py makes a ball of the right size, lids that curve over it, single lashes, a tear duct
// and an iris made of strands. This puts them into the model and adds the joints that move them. For each eye "lid"
// shuts the upper lid, "fold" turns half as far, "lash" turns the lashes further, "under" lifts the lower lid and "brow" the brow.
// Run it once on a new driver.glb, after tidy.mjs. PYTHON names another Python than python3.
//
//   node examples/worlds/flats/author/eyes.mjs examples/worlds/flats/driver.glb [changed.glb]
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { dequantize, meshopt, prune } from '@gltf-transform/functions';
import { MeshoptEncoder } from 'meshoptimizer';
import { io, open } from './pack.mjs';

const [file, target = file] = process.argv.slice(2);
if (!file) throw new Error('Usage: node eyes.mjs driver.glb [changed.glb]');
const deep = 1.8, shut = 38, raise = 2.5; // Millimetres and degrees. scene.hpp turns the joints by the same two angles.
const document = await open(file), root = document.getRoot(), buffer = root.listBuffers()[0];
const named = (name) => root.listNodes().find((node) => node.getName() === name);
if (named('fold.L')) throw new Error(`${file} has these eyes already`);
await document.transform(dequantize());

// The eyes turn about the middle of the new ball. The joints here have no turn and no scale of their own.
const from = Object.fromEntries(['L', 'R'].map((side) => [side, named(`lid.${side}`).getWorldTranslation()]));
const moved = ['eye.L', 'eye.R', 'lid.L', 'lid.R'].map(named), back = (skin, joint) => skin.getInverseBindMatrices().getElement(skin.listJoints().indexOf(joint), []);
const added = ['fold', 'lash', 'under', 'brow'].flatMap((name) => ['L', 'R'].map((side) => {
  const like = named(`lid.${side}`), node = document.createNode(`${name}.${side}`);
  like.getParentNode().addChild(node);
  return { node, like };
}));
for (const node of moved) node.setTranslation(node.getTranslation().map((x, i) => x + (i === 2 ? deep / 1000 : 0)));
for (const { node, like } of added) node.setTranslation(like.getTranslation());
const seen = new Set();
for (const skin of root.listSkins()) {
  const matrices = skin.getInverseBindMatrices();
  if (seen.has(matrices)) throw new Error('Two skins share their matrices');
  seen.add(matrices);
  const all = skin.listJoints().map((joint) => { const m = back(skin, joint); if (moved.includes(joint)) m[14] -= deep / 1000; return m; });
  for (const { node, like } of added) all.push(all[skin.listJoints().indexOf(like)]), skin.addJoint(node);
  matrices.setArray(new Float32Array(all.flat()));
}

const by = (m, v, w) => [0, 1, 2].map((r) => m[r] * v[0] + m[r + 4] * v[1] + m[r + 8] * v[2] + m[r + 12] * w);
const curve = (a, b, x) => { const t = Math.min(1, Math.max(0, (x - a) / (b - a))); return t * t * (3 - 2 * t); };
const lift = (x, y) => curve(-24, -10, x) * curve(30, 12, x) * curve(7, 17, y) * curve(48, 25, y); // As in eyes.py.
const parts = root.listNodes().filter((node) => node.getSkin()).flatMap((node) => node.getMesh().listPrimitives().map((part) => ({ node, part, name: part.getMaterial().getName() })));
const atRest = ({ node, part }) => {
  const skin = node.getSkin(), joints = skin.listJoints(), world = joints.map((joint) => joint.getWorldMatrix()), matrix = joints.map((joint) => back(skin, joint));
  const [place, normal, uv, joint, weight] = ['POSITION', 'NORMAL', 'TEXCOORD_0', 'JOINTS_0', 'WEIGHTS_0'].map((key) => part.getAttribute(key));
  return Array.from({ length: place.getCount() }, (_, i) => {
    const p = [0, 0, 0], n = [0, 0, 0], v = place.getElement(i, []), q = normal.getElement(i, []), j = joint.getElement(i, []);
    weight.getElement(i, []).forEach((w, k) => { if (w) by(world[j[k]], by(matrix[j[k]], v, 1), 1).forEach((x, r) => { p[r] += w * x; }), by(world[j[k]], by(matrix[j[k]], q, 0), 0).forEach((x, r) => { n[r] += w * x; }); });
    const long = Math.hypot(...n) || 1;
    return { p, n: n.map((x) => x / long), uv: uv.getElement(i, []), joints: j, weights: weight.getElement(i, []) };
  });
};

const folder = mkdtempSync(join(tmpdir(), 'eyes-')), [give, take] = ['in', 'out'].map((name) => join(folder, name));
try {
  mkdirSync(give), mkdirSync(take);
  const skin = parts.find(({ name }) => name === 'face'), points = atRest(skin), corners = [...skin.part.getIndices().getArray()];
  writeFileSync(join(give, 'face.json'), JSON.stringify({ deep, shut, raise }));
  for (const [side, sign] of [['L', 1], ['R', -1]]) {
    const at = from[side];
    writeFileSync(join(give, `face.${side}.v`), new Float32Array(points.flatMap(({ p, n, uv }) => [sign * (p[0] - at[0]) * 1000, (p[1] - at[1]) * 1000, (p[2] - at[2]) * 1000, sign * n[0], n[1], n[2], ...uv])));
    writeFileSync(join(give, `face.${side}.i`), new Uint32Array(sign > 0 ? corners : corners.map((_, i) => corners[i - (i % 3) + 2 - (i % 3)])));
  }
  for (const texture of root.listTextures()) if (/^face-(albedo|orm)$/.test(texture.getName())) writeFileSync(join(give, `${texture.getName()}.webp`), texture.getImage());
  const run = spawnSync(process.env.PYTHON ?? 'python3', [fileURLToPath(new URL('eyes.py', import.meta.url)), give, take], { stdio: 'inherit' });
  if (run.status !== 0) throw new Error('eyes.py failed');

  // The skin that stays: without the old lids, and the forehead follows the brows.
  const gone = new Set(['L', 'R'].flatMap((side) => [...new Uint32Array(new Uint8Array(readFileSync(join(take, `gone.${side}`))).buffer)]));
  skin.part.getIndices().setArray(new Uint32Array(corners.filter((_, i) => !gone.has(Math.floor(i / 3)))));
  const middle = (from.L[0] + from.R[0]) / 2;
  for (const one of parts.filter(({ name }) => ['face', 'limb', 'brow'].includes(name))) {
    const joints = one.node.getSkin().listJoints(), index = (name) => joints.findIndex((joint) => joint.getName() === name);
    const [joint, weight] = ['JOINTS_0', 'WEIGHTS_0'].map((key) => one.part.getAttribute(key));
    atRest(one).forEach(({ p, joints: j, weights: w }, i) => {
      if (!j.every((k, q) => !w[q] || /^(head|lid|eye)/.test(joints[k].getName()))) return; // Not the neck.
      const side = p[0] > middle ? 'L' : 'R', x = (p[0] - from[side][0]) * (side === 'L' ? 1000 : -1000), y = (p[1] - from[side][1]) * 1000;
      const share = (p[2] - from[side][2]) * 1000 > 2 ? Math.round(lift(x, y) * 255) / 255 : 0;
      joint.setElement(i, [index('head'), index(`brow.${side}`), 0, 0]), weight.setElement(i, [1 - share, share, 0, 0]);
    });
  }

  // The new parts lie in the space of the model at rest, in metres.
  const list = JSON.parse(readFileSync(join(take, 'parts.json'), 'utf8')), like = skin.node.getSkin(), bones = like.listJoints();
  const image = (name, type = 'webp') => document.createTexture(name).setMimeType(`image/${type}`).setImage(new Uint8Array(readFileSync(join(take, `${name}.${type}`))));
  const material = (name) => root.listMaterials().find((m) => m.getName() === name) ?? document.createMaterial(name);
  const lids = image('lids-orm');
  material('lids').setBaseColorTexture(image('lids-albedo')).setNormalTexture(image('lids-normal')).setMetallicRoughnessTexture(lids).setOcclusionTexture(lids).setRoughnessFactor(1).setMetallicFactor(1);
  material('eye').setBaseColorTexture(image('eye-albedo')).setNormalTexture(image('eye-normal')).setMetallicRoughnessTexture(null).setOcclusionTexture(null).setRoughnessFactor(.09).setMetallicFactor(0);
  material('shade').setBaseColorTexture(image('shade', 'png')).setAlphaMode('BLEND').setRoughnessFactor(1).setMetallicFactor(0);
  material('lash').setBaseColorTexture(null).setBaseColorFactor([.007, .005, .004, 1]).setAlphaMode('OPAQUE').setRoughnessFactor(.7);
  for (const { node, name } of parts) if (['eye', 'lash'].includes(name)) node.dispose();
  for (const name of new Set(Object.values(list.parts).map(({ part }) => part))) {
    const [place, normal, uv, joint, weight, index] = [[], [], [], [], [], []];
    for (const [key, { side }] of Object.entries(list.parts).filter(([, { part }]) => part === name)) {
      const read = (end, Type) => new Type(new Uint8Array(readFileSync(join(take, `${key}.${end}`))).buffer), v = read('v', Float32Array), wide = 8 + list.joints.length, start = place.length / 3;
      for (let i = 0; i < v.length; i += wide) {
        place.push(...[0, 1, 2].map((k) => from[side][k] + v[i + k] / 1000)), normal.push(v[i + 3], v[i + 4], v[i + 5]), uv.push(v[i + 6], v[i + 7]);
        const shares = list.joints.map((bone, k) => [bones.findIndex((b) => b.getName() === (bone === 'head' ? bone : `${bone}.${side}`)), Math.round(v[i + 8 + k] * 255)]).filter(([, w]) => w > 0).sort((a, b) => b[1] - a[1]).slice(0, 4);
        shares[0][1] += 255 - shares.reduce((sum, [, w]) => sum + w, 0);
        while (shares.length < 4) shares.push([0, 0]);
        joint.push(...shares.map(([j]) => j)), weight.push(...shares.map(([, w]) => w / 255));
      }
      for (const i of read('i', Uint32Array)) index.push(start + i);
    }
    const accessor = (type, array) => document.createAccessor().setType(type).setArray(array).setBuffer(buffer);
    const part = document.createPrimitive().setMaterial(material(name)).setIndices(accessor('SCALAR', new Uint32Array(index)))
      .setAttribute('POSITION', accessor('VEC3', new Float32Array(place))).setAttribute('NORMAL', accessor('VEC3', new Float32Array(normal))).setAttribute('TEXCOORD_0', accessor('VEC2', new Float32Array(uv)))
      .setAttribute('JOINTS_0', accessor('VEC4', new Uint8Array(joint))).setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array(weight)));
    const inverse = accessor('MAT4', new Float32Array(bones.flatMap((bone) => { const t = bone.getWorldTranslation(); return [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -t[0], -t[1], -t[2], 1]; })));
    const pose = document.createSkin(name).setInverseBindMatrices(inverse);
    for (const bone of bones) pose.addJoint(bone);
    skin.node.getParentNode().addChild(document.createNode(name).setMesh(document.createMesh(name).addPrimitive(part)).setSkin(pose));
  }
} finally {
  if (process.env.KEEP) console.log(folder);
  else rmSync(folder, { recursive: true });
}
await document.transform(prune({ keepAttributes: true, keepLeaves: true }), meshopt({ encoder: MeshoptEncoder, level: 'high', quantizePosition: 16, quantizeNormal: 12, quantizeTexcoord: 14 }));
await io.write(target, document);
console.log(`${target}: ${(statSync(target).size / 1e6).toFixed(1)} MB`);
