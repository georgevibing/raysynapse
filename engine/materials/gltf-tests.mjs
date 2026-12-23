import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Document, NodeIO } from '@gltf-transform/core';
import {
  ALL_EXTENSIONS,
  KHRMaterialsAnisotropy,
  KHRMaterialsClearcoat,
  KHRMaterialsEmissiveStrength,
  KHRMaterialsUnlit,
} from '@gltf-transform/extensions';
import { PNG } from 'pngjs';
import { compileScene } from '../assets/gltf.mjs';
import { collectMaterials } from './from-gltf.mjs';

const dir = process.argv[2];
mkdirSync(dir, { recursive: true });
const input = join(dir, 'look.glb');
const output = join(dir, 'look.pack');
const json = join(dir, 'look.json');
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS);
const doc = new Document();
const scene = doc.createScene();
const buffer = doc.createBuffer();
const field = (type, data) =>
  doc.createAccessor().setBuffer(buffer).setType(type).setArray(new Float32Array(data));
const image = () =>
  doc
    .createTexture()
    .setMimeType('image/png')
    .setImage(PNG.sync.write({ width: 2, height: 2, data: Buffer.alloc(16, 255) }));
const brush = doc
  .createExtension(KHRMaterialsAnisotropy)
  .createAnisotropy()
  .setAnisotropyStrength(0.25)
  .setAnisotropyRotation(0.75);
const coat = doc.createExtension(KHRMaterialsClearcoat).createClearcoat().setClearcoatFactor(0.5);
const strength = doc
  .createExtension(KHRMaterialsEmissiveStrength)
  .createEmissiveStrength()
  .setEmissiveStrength(4);
const orm = image().setName('Weave');
const cover = doc
  .createMaterial('Cover')
  .setBaseColorTexture(image())
  .setNormalTexture(image().setName('Grain'))
  .setNormalScale(0.75)
  .setMetallicRoughnessTexture(orm)
  .setOcclusionTexture(orm)
  .setEmissiveFactor([0.5, 0, 0.25])
  .setAlphaMode('MASK')
  .setAlphaCutoff(0)
  .setExtension('KHR_materials_clearcoat', coat)
  .setExtension('KHR_materials_anisotropy', brush)
  .setExtension('KHR_materials_emissive_strength', strength);
const paper = doc
  .createMaterial('Paper')
  .setExtension('KHR_materials_unlit', doc.createExtension(KHRMaterialsUnlit).createUnlit());
for (const material of [cover, paper]) {
  const shape = doc
    .createPrimitive()
    .setMaterial(material)
    .setAttribute('POSITION', field('VEC3', [0, 0, 0, 1, 0, 0, 1, 1, 0]))
    .setAttribute('TEXCOORD_0', field('VEC2', [0, 0, 1, 0, 1, 1]));
  scene.addChild(doc.createNode().setMesh(doc.createMesh().addPrimitive(shape)));
}
await io.write(input, doc);
const scope = { project: 'designer', scene: 'paper' };
const cli = () =>
  execFileSync(
    process.execPath,
    [
      fileURLToPath(new URL('./from-gltf.mjs', import.meta.url)),
      input,
      json,
      scope.project,
      scope.scene,
    ],
    { stdio: 'pipe' },
  );
cli();
const plain = readFileSync(json, 'utf8');
const { Cover, Paper } = JSON.parse(plain).materials;
assert.equal(Cover.anisotropy, 0.25);
assert.equal(Cover.rotation, 0.75);
assert.equal(Cover.coat, 0.5);
assert.equal(Cover.alpha, 'mask');
assert.equal(Cover.cutoff, 0);
assert.deepEqual(Cover.emissive, [2, 0, 1]);
assert.equal(Cover.normal, 'Grain');
assert.equal(Cover.orm, 'Weave');
assert.match(Cover.albedo, /^Texture\d+$/);
assert.equal(Paper.unlit, true);
await compileScene(input, output);
const bytes = readFileSync(output);
const library = collectMaterials(scope);
await compileScene(input, output, library);
assert.equal(library.serialize(), plain);
assert.deepEqual(readFileSync(output), bytes);
// The sidecar follows the packed UV pair, including occlusion in ORM red.
{
  const copy = await io.read(input);
  const p = copy.getRoot().listMeshes()[0].listPrimitives()[0];
  const m = p.getMaterial();
  p.setAttribute('TEXCOORD_1', p.getAttribute('TEXCOORD_0'));
  p.setAttribute('TEXCOORD_0', p.getAttribute('TEXCOORD_1').clone().setArray(new Float32Array(6)));
  for (const info of [
    m.getBaseColorTextureInfo(), m.getNormalTextureInfo(),
    m.getMetallicRoughnessTextureInfo(), m.getOcclusionTextureInfo(),
  ]) info.setTexCoord(1);
  const second = collectMaterials(scope);
  await compileScene(await io.writeBinary(copy), output, second);
  assert.equal(second.serialize(), plain);
  assert.deepEqual(readFileSync(output), bytes);
  m.getOcclusionTextureInfo().setTexCoord(0);
  await assert.rejects(compileScene(await io.writeBinary(copy), output, collectMaterials(scope)),
    /TEXCOORD_1 and TEXCOORD_0/);
  assert.deepEqual(readFileSync(output), bytes);
}

const edited = collectMaterials(scope);
await compileScene(input, join(dir, 'tuned.pack'), {
  ...edited,
  adjustMaterial: (value) => {
    value.rough = 0.22;
  },
  prepareTextures: (maps) => {
    maps[0].setName('Twill');
  },
});
const tuned = JSON.parse(edited.serialize()).materials.Cover;
assert.equal(tuned.roughness, 0.22);
assert([tuned.albedo, tuned.normal, tuned.orm].includes('Twill'));
assert.throws(() => collectMaterials({ ...scope, project: 'Invalid ID' }));
// The coat's own roughness follows the coat. A coat map is refused: a material file holds factors.
assert.equal(Cover.coatRoughness, 0);
assert.equal(Paper.coatRoughness, undefined);
coat.setClearcoatRoughnessFactor(0.35);
await io.write(input, doc);
cli();
assert.equal(JSON.parse(readFileSync(json, 'utf8')).materials.Cover.coatRoughness, 0.35);
writeFileSync(json, plain);
coat.setClearcoatRoughnessTexture(orm);
await io.write(input, doc);
assert.throws(cli, /scalar coat/);
assert.equal(readFileSync(json, 'utf8'), plain);
coat.setClearcoatRoughnessTexture(null);
coat.setClearcoatRoughnessFactor(0);
paper.setName('Cover');
await io.write(input, doc);
await assert.rejects(compileScene(input, output, collectMaterials(scope)), /Duplicate name/);
assert.deepEqual(readFileSync(output), bytes);

// One image shared by colour and normal requires two encoded surfaces. A separate
// occlusion image is folded into the roughness map even in a different hierarchy.
paper.setName('Paper');
const sheet = scene.listChildren()[1];
const holder = doc.createNode('Holder').setTranslation([1, 0, 0]).addChild(sheet);
scene.addChild(holder);
holder.addChild(doc.createNode('Copy').setTranslation([0, 2, 0]).setMesh(sheet.getMesh()));
const grain = cover.getNormalTexture();
cover
  .setBaseColorTexture(grain)
  .setRoughnessFactor(0.35)
  .setOcclusionTexture(image().setName('PoreAO'))
  .setOcclusionStrength(0.35);
const filteredInput = join(dir, 'layered.glb');
const filteredOutput = join(dir, 'layered.pack');
const filteredJson = join(dir, 'layered.json');
await io.write(filteredInput, doc);
const filtered = collectMaterials(scope);
const options = { surfaceFiltering: true };
await assert.rejects(compileScene(filteredInput, filteredOutput, options), /sidecar/);
await assert.rejects(
  compileScene(filteredInput, filteredOutput, collectMaterials(scope)),
  /full-strength occlusion/,
);
const stats = await compileScene(filteredInput, filteredOutput, { ...options, ...filtered });
assert.equal(stats.nodes, 4);
assert.equal(stats.draws, 3);
assert.equal(stats.vertexCount, 6);
assert.equal(stats.maps, 3);
const merged = JSON.parse(filtered.serialize()).materials;
assert.equal(merged.Paper.unlit, true);
assert.deepEqual(merged.Cover, { ...Cover, albedo: 'Grain', normal: 'Grain~2', roughness: 1 });
const exportFiltered = () =>
  execFileSync(
    process.execPath,
    [
      fileURLToPath(new URL('./from-gltf.mjs', import.meta.url)),
      filteredInput,
      filteredJson,
      scope.project,
      scope.scene,
      '--surface-filtering',
    ],
    { stdio: 'pipe' },
  );
exportFiltered();
assert.equal(readFileSync(filteredJson, 'utf8'), filtered.serialize());
const saved = readFileSync(filteredOutput);
coat.setClearcoatTexture(grain);
await io.write(filteredInput, doc);
await assert.rejects(
  compileScene(filteredInput, filteredOutput, { ...options, ...collectMaterials(scope) }),
  /bake coat/,
);
assert.throws(exportFiltered, /bake coat/);
assert.deepEqual(readFileSync(filteredOutput), saved);
assert.equal(readFileSync(filteredJson, 'utf8'), filtered.serialize());
