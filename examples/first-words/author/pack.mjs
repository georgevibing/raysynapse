// SPDX-License-Identifier: MIT
// Puts the parts, joints, clips and pictures of the speaker into one model. Every part loses the triangles that neither
// its shape at rest nor its shape keys need, so a lip keeps its points and a forehead does not.
//
//   node pack.mjs WORK speaker.glb [plain.glb]
//
// WORK is the output of body.py, eyes.py and motion.py. plain.glb is the same model without packed vertices, for tools
// that cannot read them, such as Blender.
import { existsSync, readFileSync, renameSync, statSync } from 'node:fs';
import { join } from 'node:path';
import { Document, Logger, NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS, EXTTextureWebP } from '@gltf-transform/extensions';
import { compressTexture, meshopt, prune, resample } from '@gltf-transform/functions';
import { MeshoptDecoder, MeshoptEncoder, MeshoptSimplifier } from 'meshoptimizer';

const [work, target, plain] = process.argv.slice(2);
if (!target) throw new Error('Usage: node pack.mjs WORK speaker.glb [plain.glb]');
await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready, MeshoptSimplifier.ready]);

// The parts: file, material, triangles to keep at most, and how far the surface may move, in millimetres.
const PARTS = [
  ['face-cut', 'face', 11800, .15], ['lids', 'lids', 5000, .05], ['mouth', 'mouth', 900, .6], ['neck', 'limb', 900, .45], ['hand.L', 'limb', 1600, .6], ['hand.R', 'limb', 1600, .6], ['wrist.L', 'limb', 240, .4], ['wrist.R', 'limb', 240, .4],
  ['eye', 'eye'], ['shade', 'shade'], ['lash', 'lash'], ['brows', 'brow'], ['teeth', 'teeth', 0, 0], ['tongue', 'tongue', 500, .4],
  ['hair', 'hair'], ['band', 'band'], ['sweater', 'cloth', 3200, 1.6], ['jeans', 'denim', 2100, 1.5], ['shoes', 'shoe', 1500, 1.6]];
// Pictures of each material, their largest side and what the material sets beside them.
const LOOKS = {
  face: { base: ['face-albedo', 2048], normal: ['face-normal', 2048], orm: ['face-orm', 1024] },
  lids: { base: ['lids-albedo', 1024], normal: ['lids-normal', 1024], orm: ['lids-orm', 512] },
  mouth: { base: ['mouth-albedo', 256], orm: ['mouth-orm', 256] },
  limb: { base: ['limb-albedo', 1024], normal: ['limb-normal', 1024], orm: ['limb-orm', 512] },
  eye: { base: ['eye-albedo', 1024], normal: ['eye-normal', 512], rough: .09 },
  shade: { base: ['shade', 32], blend: true, rough: 1 },
  lash: { colour: [.009, .006, .0045, 1], rough: .7 },
  brow: { base: ['brow-albedo', 512], blend: true, rough: .6, both: true },
  teeth: { base: ['teeth-albedo', 512], orm: ['teeth-orm', 256] },
  tongue: { base: ['tongue-albedo', 256], normal: ['tongue-normal', 256], orm: ['tongue-orm', 256] },
  hair: { base: ['hair-albedo', 1024], normal: ['hair-normal', 512], orm: ['hair-orm', 256], cutoff: .4, both: true },
  band: { colour: [.03, .03, .035, 1], rough: .8 },
  cloth: { base: ['cloth-albedo', 1024], normal: ['cloth-normal', 1024], orm: ['cloth-orm', 512], both: true },
  denim: { base: ['denim-albedo', 512], normal: ['denim-normal', 512], orm: ['denim-orm', 256], both: true },
  shoe: { base: ['shoe-albedo', 256], rough: .6 },
};

// numpy's .npz is a ZIP without compression, each entry an array with a short header.
function npz(file) {
  const b = readFileSync(file), out = {};
  let end = b.length - 22;
  while (b.readUInt32LE(end) !== 0x06054b50) --end;
  for (let i = 0, at = b.readUInt32LE(end + 16); i < b.readUInt16LE(end + 10); ++i) {
    const long = [28, 30, 32].map((k) => b.readUInt16LE(at + k)), name = b.toString('utf8', at + 46, at + 46 + long[0]).replace(/\.npy$/, '');
    let head = b.readUInt32LE(at + 42);
    head += 30 + b.readUInt16LE(head + 26) + b.readUInt16LE(head + 28);
    const wide = b[head + 6] > 1, start = head + (wide ? 12 : 10), size = wide ? b.readUInt32LE(head + 8) : b.readUInt16LE(head + 8);
    const text = b.toString('latin1', start, start + size), type = /'descr': '(.*?)'/.exec(text)[1], shape = /'shape': \((.*?)\)/.exec(text)[1].split(',').filter((x) => x.trim()).map(Number);
    if (/'fortran_order': True/.test(text)) throw new Error(`${file}: ${name} runs by columns`);
    const count = shape.reduce((a, x) => a * x, 1), data = start + size, letters = Number(type.slice(2));
    const copy = (Type, bytes) => new Type(new Uint8Array(b.subarray(data, data + count * bytes)).buffer);
    out[name] = Object.assign(type[1] === 'U' ? Array.from({ length: count }, (_, k) => String.fromCodePoint(...copy(Uint32Array, letters * 4).subarray(k * letters, (k + 1) * letters)).replace(/\0+$/, ''))
      : { '<f8': () => Float32Array.from(copy(Float64Array, 8)), '<f4': () => copy(Float32Array, 4), '<i8': () => Uint32Array.from(copy(BigInt64Array, 8), Number), '<i4': () => Uint32Array.from(copy(Int32Array, 4)) }[type](), { shape });
    at += 46 + long[0] + long[1] + long[2];
  }
  return out;
}

const sub = (a, i, j) => [a[i * 3] - a[j * 3], a[i * 3 + 1] - a[j * 3 + 1], a[i * 3 + 2] - a[j * 3 + 2]];
// The direction of growing u at each point, square to the normal, and the side on which v grows.
function tangents(P, N, UV, T) {
  const s = new Float64Array(P.length), t = new Float64Array(P.length), out = new Float32Array(P.length / 3 * 4);
  for (let k = 0; k < T.length; k += 3) {
    const [a, b, c] = T.subarray(k, k + 3), e = sub(P, b, a), f = sub(P, c, a);
    const [u1, v1, u2, v2] = [UV[b * 2] - UV[a * 2], UV[b * 2 + 1] - UV[a * 2 + 1], UV[c * 2] - UV[a * 2], UV[c * 2 + 1] - UV[a * 2 + 1]], d = u1 * v2 - u2 * v1;
    if (Math.abs(d) < 1e-14) continue;
    const way = Math.sign(d);
    for (let q = 0; q < 3; ++q) for (const i of [a, b, c]) s[i * 3 + q] += way * (e[q] * v2 - f[q] * v1), t[i * 3 + q] += way * (f[q] * u1 - e[q] * u2);
  }
  for (let i = 0; i < P.length / 3; ++i) {
    const n = N.subarray(i * 3, i * 3 + 3), v = [...s.subarray(i * 3, i * 3 + 3)], side = n[0] * v[0] + n[1] * v[1] + n[2] * v[2];
    let q = v.map((x, k) => x - n[k] * side), long = Math.hypot(...q);
    if (long < 1e-12) q = Math.abs(n[0]) < .9 ? [1 - n[0] * n[0], -n[0] * n[1], -n[0] * n[2]] : [-n[1] * n[0], 1 - n[1] * n[1], -n[1] * n[2]], long = Math.hypot(...q);
    q = q.map((x) => x / long);
    const turn = [n[1] * q[2] - n[2] * q[1], n[2] * q[0] - n[0] * q[2], n[0] * q[1] - n[1] * q[0]];
    // glTF counts v from the top of a picture and its green from the bottom.
    out.set([...q, turn[0] * t[i * 3] + turn[1] * t[i * 3 + 1] + turn[2] * t[i * 3 + 2] > 0 ? -1 : 1], i * 4);
  }
  return out;
}

// Shape keys that decide which triangles matter, by what they move together.
const GUIDES = [['jawOpen'], ['mouthSmileLeft', 'mouthSmileRight'], ['mouthFunnel'], ['mouthPucker'], ['mouthClose'], ['mouthRollLower', 'mouthRollUpper'], ['mouthUpperUpLeft', 'mouthUpperUpRight', 'mouthLowerDownLeft', 'mouthLowerDownRight'],
  ['eyeBlinkLeft', 'eyeBlinkRight', 'browInnerUp', 'noseSneerLeft', 'noseSneerRight']];
const both = (n, w) => [[`${n}Left`, w], [`${n}Right`, w]];
const POSES = [[['jawOpen', .4], ...both('mouthSmile', .6)], [['mouthFunnel', 1], ['jawOpen', .3]], [['jawOpen', 1], ['mouthClose', 1]], [...both('mouthSmile', 1), ...both('cheekSquint', 1), ...both('eyeBlink', 1)], [['mouthPucker', 1], ['jawOpen', .3]]];
function thin(part, most, far) {
  const count = part.P.length / 3, low = [0, 1, 2].map((k) => Infinity), high = low.map(() => -Infinity);
  for (let i = 0; i < part.P.length; ++i) low[i % 3] = Math.min(low[i % 3], part.P[i]), high[i % 3] = Math.max(high[i % 3], part.P[i]);
  const extent = Math.max(...high.map((x, k) => x - low[k])), names = part.shapes ?? [];
  const guides = GUIDES.map((g) => g.filter((n) => names.includes(n)).map((n) => names.indexOf(n))).filter((g) => g.length), wide = 3 + guides.length * 3;
  const extra = new Float32Array(count * wide);
  for (let i = 0; i < count; ++i) {
    for (let q = 0; q < 3; ++q) extra[i * wide + q] = part.N[i * 3 + q];
    guides.forEach((g, k) => { for (let q = 0; q < 3; ++q) for (const s of g) extra[i * wide + 3 + k * 3 + q] += part.D[(s * count + i) * 3 + q]; });
  }
  const weights = [...[0, 1, 2].map(() => .004 / extent), ...guides.flatMap(() => [.7, .7, .7].map((x) => x / extent))];
  // A shape key can turn a long thin triangle over. Look for such triangles in every pose and keep all detail around them.
  const locked = new Uint8Array(count), poses = names.length ? [...names.filter((n) => !n.endsWith('Right')).map((n) => [[n, 1], [n.replace(/Left$/, 'Right'), 1]]), ...POSES].map((pose) =>
    [...new Map(pose)].map(([n, w]) => [names.indexOf(n), w]).filter(([s]) => s >= 0)).filter((pose) => pose.length) : [];
  const flags = part.shell ? [] : ['LockBorder'];
  // Corners of triangles that show their back in a pose, larger than a tenth of a square millimetre.
  const turned = (list, least, pose) => {
    const found = new Set(), P = new Float64Array(part.P), N = new Float64Array(part.N);
    for (const [s, w] of pose) for (let i = 0; i < P.length; ++i) P[i] += w * part.D[s * P.length + i], N[i] += w * part.DN[s * P.length + i];
    for (let k = 0; k < list.length; k += 3) {
      const [a, b, c] = [list[k] * 3, list[k + 1] * 3, list[k + 2] * 3], e = [P[b] - P[a], P[b + 1] - P[a + 1], P[b + 2] - P[a + 2]], f = [P[c] - P[a], P[c + 1] - P[a + 1], P[c + 2] - P[a + 2]];
      const n = [e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0]], size = Math.hypot(...n);
      if (size > least * 2e-6 && n[0] * (N[a] + N[b] + N[c]) + n[1] * (N[a + 1] + N[b + 1] + N[c + 1]) + n[2] * (N[a + 2] + N[b + 2] + N[c + 2]) < 0) for (const x of [a, b, c]) found.add(x / 3);
    }
    return found;
  };
  const excused = poses.map((pose) => turned(part.T, .002, pose));  // Where the full mesh folds too.
  let kept, error, bad = 0;
  for (let turn = 0; turn < 12; ++turn) {
    [kept, error] = MeshoptSimplifier.simplifyWithAttributes(new Uint32Array(part.T), part.P, 3, extra, wide, weights, locked, most * 3, far / 1000 / extent, flags);
    const wrong = new Set(), always = turned(kept, .1, []);  // Those that stand so at rest lie inside the nostrils.
    poses.forEach((pose, k) => { for (const i of turned(kept, .1, pose)) if (!excused[k].has(i) && !always.has(i)) wrong.add(i); });
    bad = wrong.size;
    if (!bad) break;
    for (let i = 0; i < count; ++i) for (const j of wrong) if ((part.P[i * 3] - part.P[j * 3]) ** 2 + (part.P[i * 3 + 1] - part.P[j * 3 + 1]) ** 2 + (part.P[i * 3 + 2] - part.P[j * 3 + 2]) ** 2 < .0008 ** 2) { locked[i] = 1; break; }
  }
  if (poses.length) console.log(`  ${bad} corners of turned triangles left, ${locked.reduce((a, x) => a + x, 0)} points kept as they were`);
  return { kept, error: error * extent * 1000 };
}

const document = new Document(), root = document.getRoot(), buffer = document.createBuffer(), scene = document.createScene('speaker');
document.setLogger(new Logger(Logger.Verbosity.ERROR)).createExtension(EXTTextureWebP).setRequired(true);
root.getAsset().copyright = 'MIT. Made from CC0 data of the MakeHuman project and motion capture of ACCAD, The Ohio State University (CC BY 3.0)';
const accessor = (type, array, name = '') => document.createAccessor(name).setType(type).setArray(array).setBuffer(buffer);

const { joints } = JSON.parse(readFileSync(join(work, 'joints.json'))), centres = JSON.parse(readFileSync(join(work, 'eyes.json')));
for (const joint of joints) joint.at = centres[joint.name] ?? joint.at;
const nodes = Object.fromEntries(joints.map((joint) => [joint.name, document.createNode(joint.name)])), place = Object.fromEntries(joints.map((joint) => [joint.name, joint.at]));
const person = document.createNode('speaker');
scene.addChild(person);
for (const { name, parent, at } of joints) (parent ? nodes[parent] : person).addChild(nodes[name].setTranslation(at.map((x, k) => x - (parent ? place[parent][k] : 0))));
const skin = document.createSkin('speaker').setSkeleton(nodes.hips).setInverseBindMatrices(accessor('MAT4', new Float32Array(joints.flatMap(({ at }) => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -at[0], -at[1], -at[2], 1]))));
for (const { name } of joints) skin.addJoint(nodes[name]);

const picture = async ([name, side], colour) => {
  const texture = document.createTexture(name).setMimeType('image/png').setImage(readFileSync(join(work, `${name}.png`)));
  await compressTexture(texture, { targetFormat: 'webp', quality: name.includes('normal') ? 90 : colour ? 90 : 86, resize: [side, side] });
  return texture;
};
const materials = {};
for (const [name, look] of Object.entries(LOOKS)) {
  const m = materials[name] = document.createMaterial(name).setMetallicFactor(look.orm ? 1 : 0).setRoughnessFactor(look.orm ? 1 : look.rough).setDoubleSided(!!look.both);
  if (look.colour) m.setBaseColorFactor(look.colour);
  if (look.base) m.setBaseColorTexture(await picture(look.base, true));
  if (look.normal) m.setNormalTexture(await picture(look.normal));
  if (look.orm) { const t = await picture(look.orm); m.setMetallicRoughnessTexture(t).setOcclusionTexture(t); }
  if (look.blend) m.setAlphaMode('BLEND');
  if (look.cutoff) m.setAlphaMode('MASK').setAlphaCutoff(look.cutoff);
}

let total = 0;
for (const [file, material, most, far] of PARTS) {
  const part = npz(join(work, `${file}.npz`)), before = part.T.length / 3, count = part.P.length / 3, names = part.shapes ?? [], bones = joints.length, apart = file === 'mouth' ? /^(eye|brow)/ : file === 'neck' ? /^(eye|brow|nose|mouthRoll)/ : /^$/;
  let index = new Uint32Array(part.T), error = 0;
  part.shell = ['teeth', 'shoes', 'sweater', 'jeans'].includes(file);
  if (most) ({ kept: index, error } = thin(part, most, far));
  const [remap, used] = MeshoptEncoder.reorderMesh(index, true, false), from = new Uint32Array(used);
  remap.forEach((to, i) => { if (to < used) from[to] = i; });
  const pick = (a, n, base = 0) => { const out = new Float32Array(used * n); for (let i = 0; i < used; ++i) for (let k = 0; k < n; ++k) out[i * n + k] = a[(base + from[i]) * n + k]; return out; };
  const P = pick(part.P, 3), N = pick(part.N, 3), UV = pick(part.UV, 2), J = new Uint8Array(used * 4), W = new Float32Array(used * 4);
  for (let i = 0; i < used; ++i) {
    const s = Math.hypot(...N.subarray(i * 3, i * 3 + 3)) || 1;
    for (let k = 0; k < 3; ++k) N[i * 3 + k] /= s;
    const strongest = Array.from({ length: bones }, (_, b) => [b, part.W[from[i] * bones + b]]).filter(([, w]) => w > .004).sort((a, b) => b[1] - a[1]).slice(0, 4), sum = strongest.reduce((a, [, w]) => a + w, 0);
    const bytes = strongest.map(([b, w]) => [b, Math.round(w / sum * 255)]);
    bytes[0][1] += 255 - bytes.reduce((a, [, w]) => a + w, 0);
    bytes.filter(([, w]) => w > 0).forEach(([b, w], k) => { J[i * 4 + k] = b, W[i * 4 + k] = w / 255; });
  }
  const mapped = !!LOOKS[material].normal, G = mapped ? tangents(P, N, UV, index) : null;
  const primitive = document.createPrimitive().setMaterial(materials[material]).setIndices(accessor('SCALAR', used > 65535 ? index : new Uint16Array(index)))
    .setAttribute('POSITION', accessor('VEC3', P)).setAttribute('NORMAL', accessor('VEC3', N)).setAttribute('TEXCOORD_0', accessor('VEC2', UV)).setAttribute('JOINTS_0', accessor('VEC4', J)).setAttribute('WEIGHTS_0', accessor('VEC4', W));
  if (G) primitive.setAttribute('TANGENT', accessor('VEC4', G));
  const shown = [];
  const mesh = document.createMesh(file.replace('-cut', '')).addPrimitive(primitive);
  names.forEach((name, s) => {
    const d = pick(part.D, 3, s * count), n = pick(part.DN, 3, s * count);
    for (let i = 0; i < used * 3; i += 3) {  // Fade out displacements below a few hundredths of a millimetre. They are not visible, and every point costs 40 bytes.
      const t = Math.max(0, Math.min(1, (Math.hypot(d[i], d[i + 1], d[i + 2]) * 1000 - .025) / .065)), much = t * t * (3 - 2 * t);
      for (let k = 0; k < 3; ++k) d[i + k] *= much, n[i + k] *= much;
    }
    if (apart.test(name) || d.every((x) => x === 0)) return;
    shown.push(name);
    const g = mapped ? new Float32Array(used * 3) : null, p = P.map((x, i) => x + d[i]), q = N.map((x, i) => x + n[i]);
    for (let i = 0; i < used * 3; i += 3) { const l = Math.hypot(q[i], q[i + 1], q[i + 2]) || 1; for (let k = 0; k < 3; ++k) q[i + k] /= l; }
    const bent = mapped ? tangents(p, q, UV, index) : null;
    for (let i = 0; i < used; ++i) {
      const still = Math.hypot(...d.subarray(i * 3, i * 3 + 3)) < 1.2e-5 && Math.hypot(...n.subarray(i * 3, i * 3 + 3)) < .006; // A hundredth of a millimetre.
      for (let k = 0; k < 3; ++k) {
        if (still) d[i * 3 + k] = n[i * 3 + k] = 0;
        else {
          n[i * 3 + k] = Math.max(-1, Math.min(1, q[i * 3 + k] - N[i * 3 + k]));
          if (g) g[i * 3 + k] = bent[i * 4 + 3] === G[i * 4 + 3] ? Math.max(-1, Math.min(1, bent[i * 4 + k] - G[i * 4 + k])) : 0;
        }
      }
    }
    const key = document.createPrimitiveTarget(name).setAttribute('POSITION', accessor('VEC3', d)).setAttribute('NORMAL', accessor('VEC3', n));
    if (g) key.setAttribute('TANGENT', accessor('VEC3', g));
    primitive.addTarget(key);
  });
  if (names.length) mesh.setWeights(shown.map(() => 0)).setExtras({ targetNames: shown });
  person.addChild(document.createNode(mesh.getName()).setMesh(mesh).setSkin(skin));
  total += index.length / 3;
  console.log(`${mesh.getName().padEnd(9)} ${material.padEnd(7)} ${String(before).padStart(6)} → ${String(index.length / 3).padStart(5)} triangles, ${String(used).padStart(5)} points, ${shown.length} shapes${most ? `, off by ${error.toFixed(3)} mm` : ''}`);
}

if (existsSync(join(work, 'clips.npz'))) {
  const clips = npz(join(work, 'clips.npz'));
  for (const name of Object.keys(clips).filter((k) => k.endsWith('.t')).map((k) => k.slice(0, -2))) {
    const clip = document.createAnimation(name), time = accessor('SCALAR', clips[`${name}.t`]), frames = clips[`${name}.t`].length, turning = clips[`${name}.joints`], q = clips[`${name}.q`];
    const track = (node, path, type, values) => {
      const sampler = document.createAnimationSampler().setInput(time).setOutput(accessor(type, values)).setInterpolation('LINEAR');
      clip.addSampler(sampler).addChannel(document.createAnimationChannel().setTargetNode(node).setTargetPath(path).setSampler(sampler));
    };
    track(nodes.hips, 'translation', 'VEC3', clips[`${name}.p`]);
    turning.forEach((joint, k) => {
      const values = new Float32Array(frames * 4);
      for (let f = 0; f < frames; ++f) for (let c = 0; c < 4; ++c) values[f * 4 + c] = q[(f * turning.length + k) * 4 + c];
      track(nodes[joint], 'rotation', 'VEC4', values);
    });
  }
  await document.transform(resample({ tolerance: 2e-5 }));
}
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({ 'meshopt.decoder': MeshoptDecoder, 'meshopt.encoder': MeshoptEncoder });
await document.transform(prune({ keepAttributes: true, keepLeaves: true }));
if (plain) await io.write(plain, document);
await document.transform(meshopt({ encoder: MeshoptEncoder, level: 'high', quantizePosition: 16, quantizeNormal: 10, quantizeTexcoord: 14 }));
await io.write(`${target}.new.glb`, document);
renameSync(`${target}.new.glb`, target);
console.log(`${target}: ${(statSync(target).size / 1e6).toFixed(2)} MB, ${total} triangles, pictures ${(root.listTextures().reduce((a, t) => a + t.getImage().byteLength, 0) / 1e6).toFixed(2)} MB`);
