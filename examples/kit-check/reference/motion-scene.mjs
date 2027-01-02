// Make the scene of the motion comparison: the driver of Salt Flats from the chest up, standing still,
// and four moves of 120 frames.
//   node motion-scene.mjs <new folder>
// Writes bust.pack for kit-check, one mesh and its textures for each part for Unreal, and scene.json and
// scene.txt with the light, the materials and every pose.
import { spawnSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Document, NodeIO } from '@gltf-transform/core';
import { compressTexture } from '@gltf-transform/functions';
import { open } from '../../worlds/flats/author/pack.mjs';
import { glb } from './mesh.mjs';

const folder = resolve(process.argv[2] ?? '');
if (!process.argv[2]) throw Error('Usage: node motion-scene.mjs <new folder>');
mkdirSync(folder, { recursive: true });
const here = (path) => fileURLToPath(new URL(path, import.meta.url));
const source = await open(here('../../worlds/flats/driver.glb'));
const LOWEST = 1.22, PARTS = ['face', 'limb', 'hair', 'eye', 'lash', 'brow', 'band', 'cloth']; // Metres above the ground.

const times = (m, v, w) => [0, 1, 2].map((r) => m[r] * v[0] + m[r + 4] * v[1] + m[r + 8] * v[2] + m[r + 12] * w);
const unit = (v) => { const l = Math.hypot(...v) || 1; return v.map((x) => x / l); };
const product = (a, b) => Array.from({ length: 16 }, (_, i) => [0, 1, 2, 3].reduce((s, k) => s + a[k * 4 + (i % 4)] * b[(i >> 2) * 4 + k], 0));

// The model stands in its pose at rest, so its skin becomes a plain mesh.
const parts = new Map();
for (const node of source.getRoot().listNodes()) {
  const mesh = node.getMesh(), skin = node.getSkin();
  if (!mesh || !skin) continue;
  const back = skin.getInverseBindMatrices(), bones = skin.listJoints().map((j, i) => product(j.getWorldMatrix(), back.getElement(i, [])));
  for (const p of mesh.listPrimitives()) {
    const material = p.getMaterial(), name = material.getName();
    if (!PARTS.includes(name)) continue;
    const read = (what) => p.getAttribute(what), all = { at: [], normal: [], uv: [] };
    for (let i = 0; i < read('POSITION').getCount(); ++i) {
      const joints = read('JOINTS_0').getElement(i, []), weights = read('WEIGHTS_0').getElement(i, []), total = weights.reduce((a, b) => a + b, 0);
      const at = [0, 0, 0], normal = [0, 0, 0];
      joints.forEach((j, k) => {
        if (!weights[k]) return;
        times(bones[j], read('POSITION').getElement(i, []), 1).forEach((v, c) => { at[c] += v * weights[k] / total; });
        times(bones[j], read('NORMAL').getElement(i, []), 0).forEach((v, c) => { normal[c] += v * weights[k] / total; });
      });
      all.at.push(at); all.normal.push(unit(normal)); all.uv.push(read('TEXCOORD_0').getElement(i, []));
    }
    const corners = [...p.getIndices().getArray()], kept = [];
    for (let i = 0; i < corners.length; i += 3) if (corners.slice(i, i + 3).every((c) => all.at[c][1] > LOWEST)) kept.push(...corners.slice(i, i + 3));
    const used = [...new Set(kept)], place = new Map(used.map((c, i) => [c, i]));
    parts.set(name, { material, at: used.map((c) => all.at[c]), normal: used.map((c) => all.normal[c]), uv: used.map((c) => all.uv[c]), index: kept.map((c) => place.get(c)) });
  }
}
const missing = PARTS.filter((n) => !parts.has(n));
if (missing.length) throw Error(`The driver has no ${missing.join(', ')}. Build the content of Salt Flats again.`);
// The turning point: the middle of the head, over the ground.
const face = parts.get('face').at, middle = (k) => (Math.min(...face.map((p) => p[k])) + Math.max(...face.map((p) => p[k]))) / 2;
const eyes = parts.get('eye').at, look = eyes.reduce((s, p) => s + p[1], 0) / eyes.length, axis = [middle(0), 0, middle(2)];
for (const part of parts.values()) part.at = part.at.map((p) => [p[0] - axis[0], p[1] - look, p[2] - axis[2]]);

const target = new Document(), buffer = target.createBuffer(), scene = target.createScene(), described = {};
for (const [name, part] of parts) {
  const from = part.material, to = target.createMaterial(name), maps = {};
  for (const [slot, get] of [['colour', 'BaseColorTexture'], ['normal', 'NormalTexture'], ['orm', 'MetallicRoughnessTexture']]) {
    const texture = from[`get${get}`]();
    if (!texture) continue;
    await compressTexture(texture, { targetFormat: 'png' });
    maps[slot] = `${name}-${slot}.png`;
    writeFileSync(join(folder, maps[slot]), texture.getImage());
    const copy = target.createTexture(`${name}-${slot}`).setImage(texture.getImage()).setMimeType('image/png');
    to[`set${get}`](copy);
    if (slot === 'orm') to.setOcclusionTexture(copy);
  }
  to.setBaseColorFactor(from.getBaseColorFactor()).setRoughnessFactor(from.getRoughnessFactor()).setMetallicFactor(from.getMetallicFactor())
    .setAlphaMode(from.getAlphaMode()).setAlphaCutoff(from.getAlphaCutoff()).setDoubleSided(from.getDoubleSided());
  described[name] = { base: from.getBaseColorFactor(), roughness: from.getRoughnessFactor(), alpha: from.getAlphaMode(), cutoff: from.getAlphaCutoff(), twoSided: from.getDoubleSided(), maps };
  const values = (type, rows) => target.createAccessor().setType(type).setArray(Float32Array.from(rows.flat())).setBuffer(buffer);
  const shape = target.createPrimitive().setMaterial(to).setAttribute('POSITION', values('VEC3', part.at)).setAttribute('NORMAL', values('VEC3', part.normal))
    .setAttribute('TEXCOORD_0', values('VEC2', part.uv)).setIndices(target.createAccessor().setType('SCALAR').setArray(Uint32Array.from(part.index)).setBuffer(buffer));
  scene.addChild(target.createNode(name).setMesh(target.createMesh(name).addPrimitive(shape)));
  writeFileSync(join(folder, `${name}.glb`), glb(part));
  console.log(name, part.index.length / 3, 'triangles', Object.values(maps).join(' '));
}
await new NodeIO().write(join(folder, 'bust.glb'), target);
const made = spawnSync(process.execPath, [here('../../../raysynapse/animation/model.mjs'), join(folder, 'bust.glb'), join(folder, 'bust.pack')], { encoding: 'utf8' });
if (made.status) throw Error(`The model compiler refused the bust:\n${made.stdout}${made.stderr}`);

const FRAMES = 120, turn = Math.PI * 2, away = .9, moves = [];
const pose = (over) => ({ eye: [0, 0, away], yaw: 0, sun: [.75, .42, .5], ...over });
const move = (name, at) => moves.push({ name, frames: Array.from({ length: FRAMES }, (_, i) => pose(at(i / (FRAMES - 1), i))) });
move('orbit', (t) => { const a = (t - .5) * turn / 6; return { eye: [away * Math.sin(a), .04, away * Math.cos(a)] }; });
move('turn', (_, i) => ({ yaw: turn / 12 * Math.sin(turn * i / FRAMES) }));
move('sun', (_, i) => { const a = turn * i / FRAMES; return { sun: [Math.cos(.44) * Math.sin(a), Math.sin(.44), Math.cos(.44) * Math.cos(a)] }; });
move('away', (t) => ({ eye: [0, 0, .7 * 10 ** t] }));
const data = { width: 1920, height: 1080, fps: 60, fov: .5, sunlight: [5.2, 2.75, 1.25], sky: [.42, .40, .46], distance: [.0011, .0004, .0002],
  hair: { reach: .003, across: .3, along: .3, ior: 1.55 }, materials: described, moves };
writeFileSync(join(folder, 'scene.json'), JSON.stringify(data));
const rows = [[data.width, data.height, data.fps, data.fov, ...data.sunlight, ...data.sky, moves.length, FRAMES]];
for (const m of moves) { rows.push([m.name]); for (const f of m.frames) rows.push([...f.eye, f.yaw, ...unit(f.sun)]); }
writeFileSync(join(folder, 'scene.txt'), rows.map((r) => r.join(' ')).join('\n') + '\n');
