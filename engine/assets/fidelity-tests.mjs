import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Document, NodeIO, TextureInfo } from '@gltf-transform/core';
import { ALL_EXTENSIONS, KHRTextureTransform } from '@gltf-transform/extensions';
import { compressTexture } from '@gltf-transform/functions';
import { PNG } from 'pngjs';
import { makeControls } from './fidelity-controls.mjs';
import {
  bilinearProfile,
  compareProfile,
  coverage,
  packed,
  profile,
} from './fidelity-reference.mjs';
import { compileScene } from './gltf.mjs';
import { writePack } from './pack.mjs';
import { checkSurfaceBounds } from './surface-bounds.mjs';

const dir = process.argv[2];
assert(dir, 'Usage: node fidelity-tests.mjs out/control');
await makeControls(dir);
const path = (key) => join(dir, key);
const full = { surfaceFiltering: true };
for (const name of ['panels', 'dial']) {
  await compileScene(path(`${name}.glb`), path(`${name}-control.pack`));
  await compileScene(path(`${name}.glb`), path(`${name}-filtered.pack`), full);
  const baseline = readFileSync(path(`${name}-control.pack`));
  await compileScene(path(`${name}.glb`), path(`${name}-control.pack`), {
    surfaceFiltering: false,
  });
  assert.deepEqual(readFileSync(path(`${name}-control.pack`)), baseline);
}
const control = packed(path('panels-control.pack')),
  candidate = packed(path('panels-filtered.pack'));
assert.equal(candidate.textures.length, 7);
assert.equal(candidate.image('Pores', 1), candidate.image('Glaze', 1));
assert.notEqual(candidate.image('Pores', 2), candidate.image('Glaze', 2));
assert.deepEqual([...candidate.image('Opaque', 0).mips.at(-1)], [188, 38, 82, 255]);
assert.deepEqual([...control.image('Opaque', 0).mips.at(-1)], [5, 44, 114, 128]);
assert.deepEqual([...candidate.image('Roughness green', 2).mips.at(-1)], [255, 240, 30, 255]);
assert.equal(control.image('Roughness green', 2).mips.at(-1)[0], 0);
const blended = candidate.image('Separate occlusion', 2).mips[0];
for (let i = 0; i < 256 * 256; ++i) {
  const expected = Math.round(
    127 *
      (1 + Math.cos(((i % 256) * Math.PI) / 128) * Math.cos((Math.floor(i / 256) * Math.PI) / 128)),
  );
  assert(Math.abs(blended[4 * i] - (255 + 0.85 * (expected - 255))) <= 0.501);
  assert.equal(blended[4 * i + 1], 240);
  assert.equal(blended[4 * i + 2], 30);
}
const mask = (scene, level, n = 31) => coverage(scene.image('Mask', 0), level, 0.57, n);
const target = mask(control, 0);
assert.deepEqual(control.image('Mask', 0).mips[0], candidate.image('Mask', 0).mips[0]);
for (const level of [1, 2, 3]) {
  const raw = mask(control, level),
    corrected = mask(candidate, level);
  console.log('Grille', level, { target, raw, corrected });
  assert(Math.abs(corrected - target) < 0.02);
  assert(Math.abs(corrected - target) < Math.abs(raw - target));
}
for (const finish of ['Pores', 'Glaze']) {
  const ref = profile(control, finish, 0);
  const continuous = bilinearProfile(control, finish);
  for (const level of [1, 3, 7, 9]) {
    const raw = profile(control, finish, level);
    const filtered = profile(candidate, finish, level);
    const a = compareProfile(raw, ref);
    const b = compareProfile(filtered, ref);
    const c = compareProfile(raw, continuous),
      d = compareProfile(filtered, continuous);
    console.log(
      finish,
      level,
      'GGX error',
      a.error,
      b.error,
      'energy',
      b.referenceEnergy,
      b.energy,
      'bilinear error',
      c.error,
      d.error,
      'peak',
      d.referencePeak,
      d.peak,
    );
    assert(b.error < 0.7 * a.error);
    assert(Math.abs(b.energy - b.referenceEnergy) < 0.08);
    assert(d.error < 0.7 * c.error);
    assert(Math.abs(d.peak - d.referencePeak) < 0.2 * d.referencePeak);
  }
}

// A different host can map one image to alpha, colour and data samplers. A
// generated ORM must keep its own identity without creating unused textures.
const doc = new Document(),
  io = new NodeIO().registerExtensions(ALL_EXTENSIONS);
const buffer = doc.createBuffer();
const field = (n, values) =>
  doc.createAccessor().setBuffer(buffer).setType(`VEC${n}`).setArray(new Float32Array(values));
function image(name, w, h, pixel) {
  const data = Buffer.from(Array.from({ length: w * h }, (_, i) => pixel(i)).flat());
  return doc
    .createTexture(name)
    .setMimeType('image/png')
    .setImage(PNG.sync.write({ width: w, height: h, data }));
}
const shared = image('Thread', 3, 5, (i) => [i * 12, 56, 198, i % 2 ? 255 : 0]);
const normal = image('Grain', 6, 10, () => [128, 128, 255, 255]);
const material = doc
  .createMaterial('Bronze')
  .setBaseColorTexture(shared)
  .setNormalTexture(normal)
  .setMetallicRoughnessTexture(shared)
  .setOcclusionTexture(shared)
  .setOcclusionStrength(0.75)
  .setRoughnessFactor(0.5);
const stencil = doc.createMaterial('Ink').setAlphaMode('BLEND').setBaseColorTexture(shared);
const standalone = doc
  .createMaterial('Only AO')
  .setOcclusionTexture(shared)
  .setOcclusionStrength(0.5);
const scene = doc.createScene();
const source = field(2, [0, 0, 1, 0, 0, 1]);
const transform = doc
  .createExtension(KHRTextureTransform)
  .createTransform()
  .setTexCoord(1)
  .setScale([2, -1])
  .setOffset([0.25, 0.125])
  .setRotation(Math.PI / 2);
const uv = material.getBaseColorTextureInfo();
for (const slot of [
  uv,
  material.getMetallicRoughnessTextureInfo(),
  material.getNormalTextureInfo(),
  material.getOcclusionTextureInfo(),
])
  slot.setExtension('KHR_texture_transform', transform);
for (const item of [material, stencil, standalone]) {
  const prim = doc
    .createPrimitive()
    .setMaterial(item)
    .setAttribute('POSITION', field(3, [0, 0, 0, 1, 0, 0, 0, 1, 0]))
    .setAttribute('TEXCOORD_0', source)
    .setAttribute('TEXCOORD_1', source);
  scene.addChild(doc.createNode().setMesh(doc.createMesh().addPrimitive(prim)));
}
const input = path('alias.glb'),
  output = path('alias.pack');
await io.write(input, doc);
await assert.rejects(compileScene(input, output), /Bake texture transforms/);
await compileScene(input, output, full);
const alias = packed(output);
assert.equal(alias.textures.length, 5);
assert.equal(new Set(alias.textures.map((t) => t.name)).size, 5);
assert.deepEqual(alias.mesh.slice(6, 12), [0.25, 0.125, 0, 1, 0, 1]);
assert.deepEqual(alias.mesh.slice(22, 24), [0.25, 2.125]);
assert.deepEqual(alias.mesh.slice(38, 40), [1.25, 0.125]);
assert.deepEqual(alias.mesh.slice(54, 56), [0, 0]);
const bronze = alias.image('Bronze', 2);
assert.equal(bronze.format, 0);
assert.equal(bronze.w, 6);
assert.equal(bronze.h, 10);
for (const mip of bronze.mips) {
  assert(
    mip.every((v, i) => i % 4 !== 1 || v === 28),
    'Flat normals changed roughness',
  );
  assert(
    mip.every((v, i) => i % 4 !== 2 || v === 198),
    'Metallic channel changed',
  );
}
const lastAO = alias.image('Only AO', 2).mips.at(-1);
assert(Math.abs(lastAO[0] - 169.5) <= 0.5);
assert.deepEqual([...lastAO.subarray(1)], [255, 255, 255]);
assert.equal(alias.image('Bronze', 0).mips[0][3], 255);
assert.equal(alias.image('Ink', 0).mips[0][3], 0);
assert.notEqual(alias.image('Ink', 0), alias.image('Bronze', 0));
const previous = readFileSync(output);
async function reject(regex) {
  await io.write(input, doc);
  await assert.rejects(compileScene(input, output, full), regex);
  assert.deepEqual(readFileSync(output), previous);
}
uv.setExtension('KHR_texture_transform', null);
await reject(/common UV/);
uv.setExtension('KHR_texture_transform', transform);
transform.setTexCoord(2);
await reject(/TEXCOORD_2/);
transform.setTexCoord(1);
uv.setWrapS(TextureInfo.WrapMode.MIRRORED_REPEAT);
await reject(/repeat wrap/);
uv.setWrapS(TextureInfo.WrapMode.REPEAT);
material.setEmissiveTexture(shared);
await reject(/emissive/);
material.setEmissiveTexture(null);
await io.write(input, doc);
const edited = {
  ...full,
  adjustMaterial(m) {
    m.scale = Infinity;
  },
};
await assert.rejects(compileScene(input, output, edited), /invalid surface factors/);
assert.deepEqual(readFileSync(output), previous);

// Keep corrupt optional extensions and a child with two parents out of the
// loader. Test the raw glTF path, including external buffer and texture files.
const sideInput = path('hierarchy.gltf');
await io.write(sideInput, doc);
const original = readFileSync(sideInput, 'utf8');
for (const [edit, why] of [
  [
    (j) => {
      j.nodes[0].children = [1];
    },
    /glTF hierarchy/,
  ],
  [
    (j) => {
      j.nodes[0].children = [0];
    },
    /glTF hierarchy/,
  ],
  [
    (j) => {
      j.nodes[0].extensions = { EXT_mesh_gpu_instancing: {} };
    },
    /Expand glTF/,
  ],
  [
    (j) => {
      j.meshes[0].primitives[0].extensions = { KHR_materials_variants: {} };
    },
    /Bake material variants/,
  ],
  [
    (j) => {
      j.materials[0].extensions = { EXT_unknown_paint: {} };
    },
    /surface extension/,
  ],
  [
    (j) => {
      j.materials[0].normalTexture.extensions = { EXT_unknown_uv: {} };
    },
    /surface extension/,
  ],
  [
    (j) => {
      j.textures[0].extensions = { EXT_unknown_image: {} };
    },
    /surface extension/,
  ],
  [
    (j) => {
      j.extensionsUsed = [];
    },
    /surface extension/,
  ],
]) {
  const j = JSON.parse(original);
  edit(j);
  writeFileSync(sideInput, JSON.stringify(j));
  await assert.rejects(compileScene(sideInput, output, full), why);
  assert.deepEqual(readFileSync(output), previous);
}
writeFileSync(sideInput, original);
await compileScene(sideInput, output, full);
assert.deepEqual(readFileSync(output), previous);

const jpeg = image('Matte', 8, 8, () => [133, 133, 133, 255]);
await compressTexture(jpeg, { targetFormat: 'jpeg' });
assert.equal(jpeg.getMimeType(), 'image/jpeg');
stencil.setBaseColorTexture(jpeg);
const jpegSource = path('matte.glb'),
  jpegPack = path('matte.pack');
await io.write(jpegSource, doc);
await compileScene(jpegSource, jpegPack, full);
const jpegPixels = packed(jpegPack).image('Ink', 0).mips[0];
assert(jpegPixels.every((v, i) => (i % 4 === 3 ? v === 255 : Math.abs(v - 133) <= 1)));

// Odd mask and data maps cross the 8/64 quadrature boundary. The first
// mip has thousands of different crossing patches, including cache collisions.
// Compare the encoded channels with the original uncached reduction.
let rng = 278431;
const sample = () => {
  rng = (Math.imul(rng, 1664525) + 1013904223) >>> 0;
  return rng >>> 24;
};
const fleck = image('Fleck', 131, 129, () => [45, 80, 90, sample()]);
stencil.setBaseColorTexture(fleck).setAlphaMode('MASK').setAlphaCutoff(0.47);
// This normal is smaller than the metallic map. It must take the periodic
// resampling path while the same-sized panel textures can decode directly.
const fine = image('Fine', 2, 3, () => [sample(), sample(), 169, 255]);
material.setNormalTexture(fine);
material.getNormalTextureInfo().setExtension('KHR_texture_transform', transform);
const fleckSource = path('fleck.glb'),
  fleckPack = path('fleck.pack');
await io.write(fleckSource, doc);
await compileScene(fleckSource, fleckPack, full);
const varying = packed(fleckPack);
const alpha = Buffer.concat(varying.image('Ink', 0).mips.slice(1)).filter((_, i) => i % 4 === 3);
assert.equal(
  createHash('sha256').update(alpha).digest('hex'),
  '9bb869f24e8366d16bb72e0416f137c0fefab3e788fc14ae65a96bcb80b17180',
);
assert.deepEqual(
  varying
    .image('Bronze', 2)
    .mips.slice(1)
    .map((m) => [...m]),
  [
    [94, 161, 198, 255, 159, 169, 198, 255],
    [127, 192, 198, 255],
  ],
);

const mesh = {
  nodes: [{ name: 'node', parent: -1, matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1] }],
  draws: [{ node: 0, material: 0, first: 0, count: 3, min: [0, 0, 0], max: [1, 1, 0] }],
  materials: [{ name: 'base', maps: [-1, -1, -1], factors: [1, 1, 1, 1, 0, 0, 0, 0.4, 0.7, 1, 0] }],
  vertices: [new Float32Array(16 * 3)],
  indices: [new Uint32Array([0, 1, 3])],
};
assert.throws(() => writePack(output, mesh), /Vertex index/);
mesh.indices[0][2] = 2;
mesh.nodes[0].matrix[0] = 0;
assert.throws(() => writePack(output, mesh), /node transform/);
mesh.nodes[0].matrix[0] = 1;
mesh.nodes.push({ name: 'nested', parent: 0, matrix: mesh.nodes[0].matrix });
mesh.nodes[0].matrix[0] = 1e-7;
assert.throws(() => writePack(output, mesh), /node transform/);
mesh.nodes[0].matrix[0] = 1;
mesh.draws[0].max[0] = -1;
assert.throws(() => writePack(output, mesh), /mesh bounds/);
mesh.draws[0].max[0] = 1;
for (const k of [3, 6, 9, 13]) {
  mesh.vertices[0][k] = NaN;
  assert.throws(() => writePack(output, mesh), /vertex data/);
  mesh.vertices[0][k] = 0;
}
mesh.materials[0].factors[5] = Number.MAX_VALUE;
assert.throws(() => writePack(output, mesh), /numeric record/);
assert.deepEqual(readFileSync(output), previous);

// Counts end where the stored numbers do, and the length of a file bounds them.
mesh.materials[0].factors[5] = 0;
const wide = path('counts.pack'), matrix = mesh.nodes[0].matrix;
writePack(wide, {
  ...mesh,
  nodes: Array.from({ length: 65537 }, () => ({ name: 'n', parent: -1, matrix })),
  draws: Array.from({ length: 65537 }, (_, i) => ({ ...mesh.draws[0], node: i })),
  materials: Array.from({ length: 16385 }, () => mesh.materials[0]),
});
const counts = readFileSync(wide), countsAt = 24 + counts.readUInt32LE(20);
assert.deepEqual([0, 1, 2, 3, 4, 5].map((i) => counts.readUInt32LE(countsAt + 4 * i)), [65537, 65537, 16385, 0, 3, 3]);
rmSync(wide);
// An image has the size that its mip levels need. The largest one takes 1 GiB.
const pictured = (side, mip) => () => writePack(wide, { ...mesh, textures: [{ name: 'wall', width: side, height: side, format: 1, mips: [mip] }] });
assert.throws(pictured(16384, new Uint8Array(4)), /Mip level 0 of the image wall has 4 bytes\. At 16384 x 16384 pixels it needs 1073741824$/);
assert.throws(pictured(16385, new Uint8Array(4)));
pictured(2, new Uint8Array(16))();
rmSync(wide);
const zeros = (count, stored) => checkSurfaceBounds({
  json: { buffers: [{ uri: 'a.bin', byteLength: stored }], accessors: [{ type: 'SCALAR', componentType: 5121, count }] },
  resources: { 'a.bin': new Uint8Array(stored) },
});
zeros(96_000_001, 100_000);
assert.throws(() => zeros(0xffffffff, 100_000), /exceed the stored data/);
assert.throws(() => zeros(2 ** 32, 2 ** 23), /accessor size/);
console.log('Surface import controls passed');
