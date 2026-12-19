// No checked-in artwork. Construct a plain glTF and verify the same card layout
// as studio.mjs after geometry processing, mip generation and binary loading.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';
import { PNG } from 'pngjs';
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
// Synthetic 4x4 red alternatives. The source PNG has a different pattern.
// ffmpeg -f lavfi -i color=red:s=4x4 -frames:v 1 -c:v libwebp -lossless 1 red.webp
// basisu -ktx2 -uastc -file red.png -output_file red.ktx2
const alternatives = [
  ['EXT_texture_webp', 'image/webp', 'UklGRhwAAABXRUJQVlA4TA8AAAAvA8AAAAcQ9Y/+ByKi/wEA'],
  [
    'KHR_texture_basisu',
    'image/ktx2',
    'q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAAAAAAAAAAAAQAAAAEAAAACAAAAaAAAACwAAACUAAAAJAAAAAAAAAAAAAAAAAAAAAAAAAC4AAAAAAAAABYAAAAAAAAAEAAAAAAAAAAsAAAAAAAAAAIAKACmAQIAAwMAAAAAAAAAAAAAAAB/AAAAAAAAAAAA/////x8AAABLVFh3cml0ZXIAQmFzaXMgVW5pdmVyc2FsIDEuMTYAACi1L/0gEG0AADi3HwDgH3oAAQAFMAI=',
  ],
];
for (const [extension, mime, content] of alternatives) {
  // Write both images, then add the fallback link that the normal exporter omits.
  const alternate = d.createTexture().setMimeType(mime).setImage(Buffer.from(content, 'base64'));
  const bytes = Buffer.from(await io.writeBinary(d));
  alternate.dispose();
  const end = 20 + bytes.readUInt32LE(12);
  for (const mode of ['optional', 'required', 'both-required', 'shared', 'missing']) {
    const gltf = JSON.parse(bytes.toString('utf8', 20, end));
    gltf.extensionsUsed = [extension];
    if (mode.endsWith('required')) gltf.extensionsRequired = [extension];
    for (const texture of gltf.textures) {
      texture.extensions = { [extension]: { source: 1 } };
      if (mode === 'required' || mode === 'missing') delete texture.source;
    }
    if (mode === 'shared') gltf.textures.push({ source: 1 });
    const text = JSON.stringify(gltf);
    const chunk = Buffer.from(text.padEnd(Math.ceil(text.length / 4) * 4));
    const output = Buffer.concat([bytes.subarray(0, 20), chunk, bytes.subarray(end)]);
    output.writeUInt32LE(output.length, 8);
    output.writeUInt32LE(chunk.length, 12);
    const dual = join(dir, `${extension}-${mode}.glb`);
    writeFileSync(dual, output);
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
    } else {
      await assert.rejects(compileScene(dual, target), /WebP|PNG|Basis/);
    }
    assert.deepEqual(readFileSync(target), previous);
  }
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
