import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';
import { PNG } from 'pngjs';
import { basisTestSkipReason } from '../assets/basis.mjs';
import { alternateTextureGlbs, jpegPair } from '../assets/gltf-test-images.mjs';
import { checkUVSelection } from '../assets/gltf-test-uvs.mjs';
import { compileRig } from './gltf.mjs';

// Exercise the exporter path separately from the dependency-free studio fixture.
const output = process.argv[2];
mkdirSync(output, { recursive: true });
const doc = new Document();
const buffer = doc.createBuffer();
const accessor = (type, array) =>
  doc.createAccessor().setBuffer(buffer).setType(type).setArray(array);
const corners = [-0.65, 0, 0.65].flatMap((y) => [-0.27, 0.27].map((x) => [x, y, 0.3]));
const attribute = (type, get) =>
  accessor(type, Float32Array.from(corners.flatMap((_, i) => get(i))));
const joints = Uint8Array.from(corners.flatMap((_, i) => [Number(i >= 4), 0, 0, 0]));
const target = doc.createPrimitiveTarget('stretch').setAttribute(
  'POSITION',
  attribute('VEC3', (i) => [0, i >= 4 ? 0.12 : 0, 0]),
);
const white = doc
  .createTexture()
  .setMimeType('image/png')
  .setImage(PNG.sync.write({ width: 2, height: 2, data: Buffer.alloc(16, 255) }));
const material = doc
  .createMaterial('Green')
  .setBaseColorTexture(white)
  .setBaseColorFactor([0.015, 1, 0.025, 1])
  .setRoughnessFactor(0.72)
  .setMetallicFactor(0)
  .setDoubleSided(true);
const surface = doc
  .createPrimitive()
  .setMaterial(material)
  .setIndices(accessor('SCALAR', new Uint16Array([0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5])))
  .setAttribute(
    'POSITION',
    attribute('VEC3', (i) => corners[i]),
  )
  .setAttribute(
    'NORMAL',
    attribute('VEC3', () => [0, 0, 1]),
  )
  .setAttribute(
    'TANGENT',
    attribute('VEC4', () => [1, 0, 0, 1]),
  )
  .setAttribute(
    'TEXCOORD_0',
    attribute('VEC2', (i) => [i % 2, Math.floor(i / 2) / 2]),
  )
  .setAttribute('JOINTS_0', accessor('VEC4', joints))
  .setAttribute(
    'WEIGHTS_0',
    attribute('VEC4', () => [1, 0, 0, 0]),
  )
  .addTarget(target);
const tip = doc.createNode('tip');
const base = doc.createNode('base').addChild(tip);
const skin = doc.createSkin().setSkeleton(base).addJoint(base).addJoint(tip);
const ribbon = doc
  .createNode('Ribbon')
  .setSkin(skin)
  .setMesh(doc.createMesh().addPrimitive(surface).setWeights([0]));
doc.getRoot().setDefaultScene(doc.createScene().addChild(base).addChild(ribbon));
const animation = doc.createAnimation('bend');
const times = accessor('SCALAR', new Float32Array([0, 1, 2]));
function channel(node, path, interpolation, type, values) {
  const sampler = doc
    .createAnimationSampler()
    .setInterpolation(interpolation)
    .setInput(times)
    .setOutput(accessor(type, Float32Array.from(values)));
  animation
    .addSampler(sampler)
    .addChannel(
      doc.createAnimationChannel().setTargetNode(node).setTargetPath(path).setSampler(sampler),
    );
}
channel(tip, 'translation', 'LINEAR', 'VEC3', [0, 0, 0, 0.84, 0, 0, 0, 0, 0]);
channel(ribbon, 'weights', 'CUBICSPLINE', 'SCALAR', [0, 0, 0, 0, 1, 0, 0, 0, 0]);

const io = new NodeIO();
const glb = join(output, 'ribbon.glb');
const packed = join(output, 'compiled.rig');
await io.write(glb, doc);
const result = await compileRig(glb, packed);
assert.equal(result.vertexCount, 6);
assert.equal(result.bindings, 2);
assert.equal(result.morphs, 1);
assert.equal(result.clips, 1);
assert.equal(result.maps, 1);
const binary = readFileSync(packed);

// Re-exporting with Animation disabled is valid for a static rig, but must
// not silently replace the working animation in an open preview.
const cli = (...args) =>
  spawnSync(process.execPath, [join(import.meta.dirname, 'compile.mjs'), ...args], { encoding: 'utf8' });
const source = readFileSync(glb);
const noClip = await io.readBinary(source);
const other = noClip.createNode('Off stage');
noClip.createScene('Other').addChild(other);
const [action] = noClip.getRoot().listAnimations();
const [move, weights] = action.listChannels();
move.setTargetNode(other);
weights.dispose();
await assert.rejects(compileRig(await io.writeBinary(noClip), packed, { requireClip: true }), /No animation clip/);
assert.deepEqual(readFileSync(packed), binary);
action.dispose();
const still = join(output, 'still.glb');
await io.write(still, noClip);
assert.equal((await compileRig(still, join(output, 'still.rig'))).clips, 0);
const refused = cli('--require-clip', still, packed);
assert.equal(refused.status, 1);
assert.match(refused.stderr, /still\.glb: No animation clip/);
assert.match(refused.stderr, /compiled\.rig unchanged/);
// A misplaced switch must not be interpreted as the optional Basis path.
assert.notEqual(cli(still, packed, '--require-clip').status, 0);
assert.deepEqual(readFileSync(packed), binary);
await assert.rejects(compileRig(glb, glb), /different output/);
assert.deepEqual(readFileSync(glb), source);
const preview = join(output, 'live preview.rig');
const accepted = cli('--require-clip', glb, preview);
assert.equal(accepted.status, 0, accepted.stderr);
assert.match(accepted.stdout, /Press U/);
assert.deepEqual(readFileSync(preview), binary);
const bufferPath = join(output, 'external.bin');
writeFileSync(bufferPath, 'owned by the export');
assert.match(cli('--require-clip', glb, bufferPath).stderr, /\.rig destination/);
assert.equal(readFileSync(bufferPath, 'utf8'), 'owned by the export');
// Fail inside the mesh writer, after the rig prefix has been written.
await assert.rejects(compileRig(glb, preview, { requireClip: true, meshSignature: 'bad' }));
assert.deepEqual(readFileSync(preview), binary);

await checkUVSelection(doc, io, compileRig, join(output, 'shared-uv.rig'));
assert.equal(binary.toString('ascii', 0, 8), 'SKIN0001');
const seen = [];
await compileRig(glb, packed, {
  describeMaterial(source, record, textures) {
    assert.equal(source.getName(), 'Green');
    assert.equal(record.name, 'Green');
    assert.deepEqual(record.maps, [0, -1, -1]);
    assert.equal(record.both, true);
    assert.equal(record.blend, false);
    seen.push(textures[0].getName());
  },
});
assert.deepEqual(seen, ['map0']);
assert.deepEqual(readFileSync(packed), binary);
await assert.rejects(compileRig(glb, packed, { meshSignature: 'bad' }));
for await (const { extension, mime, mode, glb: bytes } of alternateTextureGlbs(doc, io)) {
  const file = join(output, `${extension}-${mode}.glb`);
  writeFileSync(file, bytes);
  for (const source of [file, new Uint8Array(bytes)]) {
    // Rig packs include bound maps only. An unused texture may still refer to the alternative.
    if (mode === 'optional' || mode === 'shared') {
      assert.equal((await compileRig(source, packed)).maps, 1);
    } else if (mime === 'image/ktx2') {
      const skip = basisTestSkipReason('transcoder');
      if (skip) {
        console.log(`Skipping KTX2 rig compile check: ${skip}`);
      } else {
        // KTX2 imports out of the box, including when KHR_texture_basisu is required without a PNG fallback.
        const ktxPack = join(output, `${extension}-${mode}.rig`);
        assert((await compileRig(source, ktxPack)).maps >= 1);
      }
    } else {
      await assert.rejects(compileRig(source, packed), /PNG|Basis|WebP/);
    }
    assert.deepEqual(readFileSync(packed), binary);
  }
  if (mode !== 'optional') continue;
  if (mime === 'image/ktx2') {
    const skip = basisTestSkipReason('transcoder');
    if (skip) {
      console.log(`Skipping KTX2 rig passthrough check: ${skip}`);
    } else {
      // A pass-through hook selects the KTX2 map; the built-in Basis transcoder decodes it cleanly.
      const ktxPack = join(output, `${extension}-passthrough.rig`);
      assert.equal((await compileRig(file, ktxPack, { encodeImage: ({ image }) => image })).maps, 1);
      assert.deepEqual(readFileSync(packed), binary);
    }
  }
  const names = [];
  const encoded = [];
  await compileRig(file, join(output, 'custom.rig'), {
    texturePrefix: 'rig/',
    encodeImage({ image }) {
      encoded.push(image.getMimeType());
      return white;
    },
    describeMaterial(source, record, textures) {
      names.push(textures[record.maps[0]].getName());
    },
  });
  assert.deepEqual(names, ['rig/map0']);
  assert.deepEqual(encoded, [mime === 'image/ktx2' ? mime : 'image/png']);
}
const pair = await jpegPair(doc, io);
const photoPack = join(output, 'photo.rig');
await compileRig(pair.png, photoPack);
const control = readFileSync(photoPack);
const formats = [];
await compileRig(pair.jpeg, photoPack, {
  encodeImage({ image }) {
    formats.push([image.getName(), image.getMimeType()]);
    return image;
  },
});
assert.deepEqual(formats, [['paint', 'image/png'], ['linear', 'image/png'], ['linear', 'image/png']]);
assert.deepEqual(readFileSync(photoPack), control);
await assert.rejects(compileRig(pair.truncated, photoPack), /JPEG/);
assert.deepEqual(readFileSync(photoPack), control);
joints[0] = 4;
await assert.rejects(compileRig(await io.writeBinary(doc), packed), /Invalid skin weight or joint/);
assert.deepEqual(readFileSync(packed), binary);
