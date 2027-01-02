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
import { importModel } from '../../raysynapse/animation/model.mjs';
import { basisTestSkipReason, encodeKtx2, ensureBasisEncoder } from '../../raysynapse/assets/basis.mjs';
import { exr, fbx, ply, png, quad, text, usda } from '../../tools/format-fixtures.mjs';
import { bundleImporter } from './importer/bundle.mjs';

const root = resolve(import.meta.dirname, '../..'), folder = mkdtempSync(join(tmpdir(), 'raysynapse-importer-'));
const models = ['examples/starter/template/models/robot.glb', 'examples/starter/template/levels/yard.glb', 'examples/light-room/room.glb', 'examples/worlds/fjord/boat.glb'];
let importFile, pictures;
const fetched = []; // The decoders that the importer asked for.
const realFetch = globalThis.fetch;

before(async () => {
  // A browser fetches the decoders. Node has no fetch for files.
  globalThis.fetch = async (url) => {
    fetched.push(basename(String(url)));
    return String(url).startsWith('file:') ? new Response(readFileSync(fileURLToPath(url))) : realFetch(url);
  };
  await bundleImporter(folder);
  fetched.length = 0; // The first build of a checkout downloads the pinned decoder itself.
  ({ importFile } = await import(pathToFileURL(join(folder, 'gltf.js')).href));
  pictures = await import(pathToFileURL(join(folder, 'pictures.js')).href);
});
after(() => {
  globalThis.fetch = realFetch;
  rmSync(folder, { recursive: true, force: true });
});

async function compare(file, options) {
  const output = join(folder, 'expected.pack'), expected = await importModel(file, output, { virtualGeometry: false });
  const { bytes, notes } = await importFile(new Uint8Array(readFileSync(file)), basename(file), options);
  assert.ok(Buffer.from(bytes).equals(readFileSync(output)), `${basename(file)} differs from the engine import`);
  return { expected, notes };
}

// First, because each decoder is asked for once.
test('a plain model downloads no decoder, and a hidden normal map is found on the way', async () => {
  await compare(join(root, models[0]));
  assert.deepEqual(fetched, []);
  // An escaped letter hides the map from the quick look at the file, so the importer has to start again.
  const file = await painted(plain, 'image/png', (doc, material, picture) => material.setNormalTexture(picture('bumps', 16, false))), glb = readFileSync(file), size = glb.readUInt32LE(12);
  let json = glb.toString('utf8', 20, 20 + size).replaceAll('"normalTexture"', '"normal\\u0054exture"');
  json += ' '.repeat(-Buffer.byteLength(json) & 3);
  const head = Buffer.from(glb.subarray(0, 20));
  head.writeUInt32LE(Buffer.byteLength(json), 12);
  head.writeUInt32LE(glb.length - size + Buffer.byteLength(json), 8);
  const hidden = join(folder, 'hidden.glb');
  writeFileSync(hidden, Buffer.concat([head, Buffer.from(json), glb.subarray(20 + size)]));
  assert.ok(!readFileSync(hidden).includes('normalTexture'));
  await compare(hidden);
  assert.deepEqual(fetched, ['tangents.wasm']);
});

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
async function painted(image, mimeType, more = () => {}) {
  const io = new NodeIO().registerExtensions(ALL_EXTENSIONS), doc = await io.read(join(root, 'examples/light-room/room.glb'));
  const material = doc.getRoot().listMaterials()[0];
  if (mimeType === 'image/ktx2') doc.createExtension(ALL_EXTENSIONS.find((e) => e.EXTENSION_NAME === 'KHR_texture_basisu')).setRequired(true);
  const picture = (name, size, srgb) => doc.createTexture(name).setMimeType(mimeType).setImage(image(size, srgb));
  material.setBaseColorTexture(picture('colour', 16, true)).setMetallicRoughnessTexture(picture('surface', 8, false));
  if (mimeType === 'image/png') material.setOcclusionTexture(picture('shade', 32, false)).setOcclusionStrength(0.7).setEmissiveTexture(picture('glow', 20, true)).setEmissiveFactor([1, 0.8, 0.6]);
  more(doc, material, picture);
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

const plain = (size) => {
  const png = new PNG({ width: size, height: size });
  png.data.set(speckles(size));
  return PNG.sync.write(png);
};

test('PNG pictures are joined to the same bytes', async () => {
  await compare(await painted(plain, 'image/png'));
});

test('KTX2 pictures are decoded to the same bytes', { skip: basisTestSkipReason('all') ?? false }, async () => {
  const encoder = await ensureBasisEncoder();
  await compare(await painted((size, srgb) => encodeKtx2(encoder, speckles(size), size, size, { srgb }), 'image/ktx2'));
});

// The parts lie in one folder. A page gives them as an address, or as files that a person dropped.
test('models of other programs import to the same bytes, with the files beside them', async () => {
  const place = mkdtempSync(join(folder, 'other-')), parts = {
    'hero.fbx': fbx({ walk: true, picture: 'C:\\art\\bark.png' }), 'part.stl': text('solid a\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nendloop\nendfacet\nendsolid a\n'),
    'scan.ply': ply('binary_big_endian'), 'card.obj': text(`mtllib card.mtl\n${quad}usemtl Leaf\nf 1/1 2/2 3/3 4/4\n`), 'card.mtl': text('newmtl Leaf\nmap_Kd bark.png\nmap_d mask.png\n'),
    'yard.usda': usda('def Xform "Yard"\n{\n  def "Leaf" (references = @./leaf.usda@)\n  {\n  }\n}\n'), 'leaf.usda': usda('def Mesh "Leaf"\n{\n  int[] faceVertexCounts = [3]\n  int[] faceVertexIndices = [0, 1, 2]\n  point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]\n  uniform token subdivisionScheme = "none"\n}\n', 'defaultPrim = "Leaf"'),
    'bark.png': png(4, 4, (x, y) => [x * 60, y * 60, 9, 255]), 'mask.png': png(4, 4, (x) => (x < 2 ? [0, 0, 0, 255] : [255, 255, 255, 255])),
  };
  for (const [name, bytes] of Object.entries(parts)) writeFileSync(join(place, name), bytes);
  const dropped = Object.entries(parts).map(([name, bytes]) => [name, new Blob([bytes])]);
  for (const name of ['hero.fbx', 'part.stl', 'scan.ply', 'card.obj', 'yard.usda'])
    for (const options of [{ address: pathToFileURL(join(place, name)).href }, { files: dropped }]) assert.deepEqual((await compare(join(place, name), options)).expected.converted, [], name);
  const { notes } = await importFile(parts['card.obj'], 'card.obj', {});
  assert.ok(notes.some((note) => /card\.mtl is missing/.test(note)), notes.join('\n'));
});

test('an OpenEXR sky and a TGA picture are read in the page', async () => {
  const { width, height, data } = await pictures.readExr(exr(4, 2, (x, y) => [x, y, 0.5]));
  assert.deepEqual([width, height, ...data.subarray(9, 15)], [4, 2, 3, 0, 0.5, 0, 1, 0.5]);
  const tga = Uint8Array.from([0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 24, 0x20, 10, 20, 30]);
  assert.deepEqual([...pictures.readOther(tga, 'a.tga').data], [30, 20, 10, 255]);
  assert.equal(pictures.readOther(png(1, 1, () => [0, 0, 0, 255]), 'a.png'), null);
});

test('a damaged file says what to do', async () => {
  const bytes = new Uint8Array(readFileSync(join(root, models[0])));
  await assert.rejects(importFile(bytes.slice(0, 400), 'half.glb'), /half\.glb could not be imported.+Export it again/s);
  await assert.rejects(importFile(new Uint8Array(40), 'empty.glb'), /empty\.glb could not be imported/);
  // The next import still works.
  assert.ok((await importFile(bytes, 'robot.glb')).bytes.length > 1000);
});
