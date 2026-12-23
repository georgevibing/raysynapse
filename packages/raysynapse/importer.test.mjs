// The importer in the package gives the same bytes as the one of the command line, for the models
// of this repository and for every compressed form it reads. Pictures in JPEG and WebP are left
// out: the browser decodes those, and may round a pixel differently.
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { basename, join, resolve } from 'node:path';
import { after, before, test } from 'node:test';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS } from '@gltf-transform/extensions';
import { draco, meshopt } from '@gltf-transform/functions';
import draco3d from 'draco3dgltf';
import { MeshoptEncoder } from 'meshoptimizer';
import { PNG } from 'pngjs';
import { importModel } from '../../engine/animation/model.mjs';
import { basisTestSkipReason, encodeKtx2, ensureBasisEncoder } from '../../engine/assets/basis.mjs';
import { bundleImporter } from './importer/bundle.mjs';

const root = resolve(import.meta.dirname, '../..'), folder = mkdtempSync(join(tmpdir(), 'raysynapse-importer-'));
const models = ['examples/starter/template/models/robot.glb', 'examples/starter/template/levels/yard.glb', 'examples/light-room/room.glb', 'examples/worlds/fjord/boat.glb'];
let importGlb;
const realFetch = globalThis.fetch;

before(async () => {
  // A browser fetches the decoders. Node has no fetch for files.
  globalThis.fetch = async (url) => (String(url).startsWith('file:') ? new Response(readFileSync(fileURLToPath(url))) : realFetch(url));
  await bundleImporter(folder);
  ({ importGlb } = await import(pathToFileURL(join(folder, 'gltf.js')).href));
});
after(() => {
  globalThis.fetch = realFetch;
  rmSync(folder, { recursive: true, force: true });
});

async function compare(file) {
  const output = join(folder, 'expected.pack'), expected = await importModel(file, output);
  const { bytes, notes } = await importGlb(new Uint8Array(readFileSync(file)), basename(file));
  assert.ok(Buffer.from(bytes).equals(readFileSync(output)), `${basename(file)} differs from the engine import`);
  return { expected, notes };
}

for (const model of models) test(`${basename(model)} imports to the same bytes`, async () => { await compare(join(root, model)); });

test('models compressed with Meshopt and Draco import to the same bytes', async () => {
  await MeshoptEncoder.ready;
  const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({ 'meshopt.encoder': MeshoptEncoder, 'draco3d.encoder': await draco3d.createEncoderModule() });
  for (const [name, change] of [['meshopt', meshopt({ encoder: MeshoptEncoder })], ['draco', draco()]]) {
    const doc = await io.read(join(root, models[0]));
    await doc.transform(change);
    const file = join(folder, name + '.glb');
    writeFileSync(file, await io.writeBinary(doc));
    const { expected } = await compare(file);
    assert.ok(expected.clips.includes('Walk'), name + ' keeps its clips');
  }
});

// Colour, surface, occlusion and glow pictures of different sizes, so that every step that joins them runs.
async function painted(image, mimeType) {
  const io = new NodeIO().registerExtensions(ALL_EXTENSIONS), doc = await io.read(join(root, 'examples/light-room/room.glb'));
  const material = doc.getRoot().listMaterials()[0];
  if (mimeType === 'image/ktx2') doc.createExtension(ALL_EXTENSIONS.find((e) => e.EXTENSION_NAME === 'KHR_texture_basisu')).setRequired(true);
  const picture = (name, size, srgb) => doc.createTexture(name).setMimeType(mimeType).setImage(image(size, srgb));
  material.setBaseColorTexture(picture('colour', 16, true)).setMetallicRoughnessTexture(picture('surface', 8, false));
  if (mimeType === 'image/png') material.setOcclusionTexture(picture('shade', 32, false)).setOcclusionStrength(0.7).setEmissiveTexture(picture('glow', 20, true)).setEmissiveFactor([1, 0.8, 0.6]);
  for (const mesh of doc.getRoot().listMeshes())
    for (const primitive of mesh.listPrimitives()) {
      if (primitive.getMaterial() !== material || primitive.getAttribute('TEXCOORD_0')) continue;
      const position = primitive.getAttribute('POSITION'), uv = new Float32Array(position.getCount() * 2);
      for (let i = 0, p = []; i < position.getCount(); ++i) uv.set(position.getElement(i, p).slice(0, 2), i * 2);
      primitive.setAttribute('TEXCOORD_0', position.clone().setType('VEC2').setArray(uv));
    }
  const file = join(folder, mimeType.replace('/', '-') + '.glb');
  writeFileSync(file, await io.writeBinary(doc));
  return file;
}
const speckles = (size) => Uint8Array.from({ length: size * size * 4 }, (_, i) => (i % 4 === 3 ? 255 - (i % 60) : (i * 7919 + size * 31) % 256));

test('PNG pictures are joined to the same bytes', async () => {
  await compare(await painted((size) => {
    const png = new PNG({ width: size, height: size });
    png.data.set(speckles(size));
    return PNG.sync.write(png);
  }, 'image/png'));
});

test('KTX2 pictures are decoded to the same bytes', { skip: basisTestSkipReason('all') ?? false }, async () => {
  const encoder = await ensureBasisEncoder();
  await compare(await painted((size, srgb) => encodeKtx2(encoder, speckles(size), size, size, { srgb }), 'image/ktx2'));
});

test('a damaged file says what to do', async () => {
  const bytes = new Uint8Array(readFileSync(join(root, models[0])));
  await assert.rejects(importGlb(bytes.slice(0, 400), 'half.glb'), /half\.glb could not be imported.+Export it again/s);
  await assert.rejects(importGlb(new Uint8Array(40), 'empty.glb'), /empty\.glb could not be imported/);
  // The next import still works.
  assert.ok((await importGlb(bytes, 'robot.glb')).bytes.length > 1000);
});
