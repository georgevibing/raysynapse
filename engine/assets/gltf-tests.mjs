// No checked-in artwork. Construct a plain glTF and verify the same card layout
// as studio.mjs after geometry processing, mip generation and binary loading.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';
import { compressTexture } from '@gltf-transform/functions';
import { PNG } from 'pngjs';
import { basisTestSkipReason } from './basis.mjs';
import { alternateTextureGlbs, jpegPair } from './gltf-test-images.mjs';
import { checkUVSelection } from './gltf-test-uvs.mjs';
import { readGeometry } from './geometry.mjs';
import { compileScene } from './gltf.mjs';
import { texture } from './textures.mjs';

// A zero data label must retain the normal and roughness in RGB. On a
// colour cutout the same zero means transparent and contributes no colour.
const pixels = Buffer.from([118, 148, 128, 0, 138, 108, 128, 0, 0, 60, 120, 255, 0, 60, 120, 255]);
const packed = {
  getMimeType: () => 'image/png',
  getImage: () => PNG.sync.write({ width: 4, height: 1, data: pixels }),
};
const dataMips = texture(null, packed, false).mips;
assert.deepEqual([...dataMips[1]], [128, 128, 128, 0, 0, 60, 120, 255]);
assert.deepEqual([...dataMips[2]], [64, 94, 124, 128]);
assert.deepEqual([...texture(null, packed, true).mips[2]], [0, 60, 120, 128]);

const dir = process.argv[2];
mkdirSync(dir, { recursive: true });
const io = new NodeIO();
const d = new Document();
const scene = d.createScene();
const buffer = d.createBuffer();
const field = (type, data) =>
  d.createAccessor().setBuffer(buffer).setType(type).setArray(new Float32Array(data));
const positions = field(
  'VEC3',
  [-0.5, -0.6, 0, 0.5, -0.6, 0, 0.5, 0.6, 0, -0.5, -0.6, 0, 0.5, 0.6, 0, -0.5, 0.6, 0],
);
const normals = field('VEC3', Array(6).fill([0, 0, 1]).flat());
const uv = field('VEC2', [0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0]);
const data = Buffer.alloc(64, 255);
for (let row = 0; row < 4; ++row) data.fill(128, row * 16, row * 16 + 3);
const image = d
  .createTexture()
  .setMimeType('image/png')
  .setImage(PNG.sync.write({ width: 4, height: 4, data }));
for (const x of [-0.65, 0.65]) {
  const pigment = d
    .createMaterial()
    .setDoubleSided(true)
    .setBaseColorTexture(image)
    .setBaseColorFactor(x < 0 ? [1, 0.025, 0.01, 1] : [0.01, 0.025, 1, 1]);
  const prim = d
    .createPrimitive()
    .setMaterial(pigment)
    .setAttribute('POSITION', positions)
    .setAttribute('NORMAL', normals)
    .setAttribute('TEXCOORD_0', uv);
  scene.addChild(
    d.createNode().setMesh(d.createMesh().addPrimitive(prim)).setTranslation([x, 0, 0]),
  );
}
const file = join(dir, 'cards.glb');
const target = join(dir, 'studio.pack');
await io.write(file, d);
const stats = await compileScene(file, target);
assert.equal(stats.nodes, 2);
assert.equal(stats.maps, 1);
assert.equal(stats.extraTextures, 0);
const previous = readFileSync(target);
await checkUVSelection(d, io, compileScene, join(dir, 'shared-uv.pack'));
for await (const { extension, mime, mode, glb } of alternateTextureGlbs(d, io)) {
  const dual = join(dir, `${extension}-${mode}.glb`);
  writeFileSync(dual, glb);
  if (mode === 'optional') {
    assert.equal((await compileScene(dual, target)).maps, 1);
    assert.deepEqual(readFileSync(target), previous);
    await assert.rejects(compileScene(dual, target, { surfaceFiltering: true }));
    const custom = await readGeometry(dual, { prepareTextures() {} });
    assert.deepEqual(custom.textures.map(t => t.getMimeType()), ['image/png', mime]);
    if (mime === 'image/ktx2') {
      const original = await readGeometry(dual, { basisDirectory: 'supplied' });
      assert.equal(original.materials[0].maps[0], 1);
      assert.equal(original.textures[1].getMimeType(), mime);
      await assert.rejects(readGeometry(dual, { basisSource: 'ask' }), /Match the scene pack/);
    }
  } else if (mime === 'image/ktx2') {
    const skip = basisTestSkipReason('transcoder');
    if (skip) {
      console.log(`Skipping KTX2 scene compile check: ${skip}`);
    } else {
      // KTX2 imports out of the box, including when KHR_texture_basisu is required without a PNG/JPEG fallback.
      const ktxTarget = join(dir, `${extension}-${mode}.pack`);
      const compiled = await compileScene(dual, ktxTarget);
      assert(compiled.maps >= 1);
    }
  } else {
    await assert.rejects(compileScene(dual, target), /WebP|PNG|Basis/);
  }
  assert.deepEqual(readFileSync(target), previous);
}

const pair = await jpegPair(d, io);
const photo = join(dir, 'photo.glb');
const photoPack = join(dir, 'photo.pack');
writeFileSync(photo, pair.png);
assert.equal((await compileScene(photo, photoPack)).maps, 2);
const control = readFileSync(photoPack);
writeFileSync(photo, pair.jpeg);
await compileScene(photo, photoPack);
assert.deepEqual(readFileSync(photoPack), control);
writeFileSync(photo, pair.truncated);
await assert.rejects(compileScene(photo, photoPack), /JPEG/);
assert.deepEqual(readFileSync(photoPack), control);
await compileScene(photo, photoPack, {
  prepareTextures([paint]) {
    assert.equal(paint.getMimeType(), 'image/jpeg');
    paint.setImage(pair.bytes);
  },
});
assert.deepEqual(readFileSync(photoPack), control);
writeFileSync(photo, pair.jpeg);
await assert.rejects(compileScene(photo, photoPack, {
  prepareTextures: ([paint]) => paint.setImage(pair.bytes.subarray(0, -2)),
}), /JPEG/);
assert.deepEqual(readFileSync(photoPack), control);

// An optional compressed map may point to a core JPEG as well as a PNG.
const poster = await io.readBinary(await io.writeBinary(d));
await compressTexture(poster.getRoot().listTextures()[0], { targetFormat: 'jpeg' });
await io.write(photo, poster);
await compileScene(photo, photoPack);
const core = readFileSync(photoPack);
for await (const { mode, glb } of alternateTextureGlbs(poster, io)) {
  if (mode !== 'optional') continue;
  writeFileSync(photo, glb);
  await compileScene(photo, photoPack);
  assert.deepEqual(readFileSync(photoPack), core);
}

// A failed texture conversion must leave the last usable pack intact.
await assert.rejects(
  compileScene(file, target, {
    extraTextures: [
      () => {
        throw new Error('test failure');
      },
    ],
  }),
  /test failure/,
);
assert.deepEqual(readFileSync(target), previous);

// Emissive textures keep their original fallback, with one CLI warning
// even when more than one material would lose its pattern.
for (const mat of d.getRoot().listMaterials())
  mat.setEmissiveFactor([1, 0.5, 0]).setEmissiveTexture(image);
const sign = join(dir, 'sign.glb');
const reference = join(dir, 'uniform.pack');
const converted = join(dir, 'warned.pack');
await io.write(sign, d);
await compileScene(sign, reference);
const cli = spawnSync(process.execPath, [join(import.meta.dirname, 'compile.mjs'), sign, converted],
  { encoding: 'utf8' });
assert.equal(cli.status, 0, cli.stderr);
assert.equal(cli.stderr.match(/ignores emissiveTexture/g)?.length, 1);
assert.deepEqual(readFileSync(converted), readFileSync(reference));

// The untextured path accepts bare triangles and generates flat normals.
for (const p of d
  .getRoot()
  .listMeshes()
  .flatMap((mesh) => mesh.listPrimitives())) {
  p.setMaterial(null);
  p.setAttribute('TEXCOORD_0', null);
  p.setAttribute('NORMAL', null);
}
for (const mat of d.getRoot().listMaterials()) mat.dispose();
image.dispose();
scene.listChildren()[0].setTranslation([250, 0, 0]);
const plain = join(dir, 'plain.glb');
await io.write(plain, d);
const untextured = await compileScene(plain, join(dir, 'plain.pack'));
assert.equal(untextured.maps, 0);
assert.equal(untextured.materials, 1);

// A negative scale inherited from a parent reverses the winding of the mesh.
const child = scene.listChildren()[0];
scene.removeChild(child);
scene.addChild(d.createNode().setScale([-1, 1, 1]).addChild(child));
await io.write(plain, d);
await assert.rejects(compileScene(plain, target), /Bake mirrored/);
assert.deepEqual(readFileSync(target), previous);
