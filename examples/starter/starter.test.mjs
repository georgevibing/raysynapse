// SPDX-License-Identifier: MIT
// Project creation, options, messages and model import. No compiler, browser or GPU starts.
import assert from 'node:assert/strict';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { test } from 'node:test';
import { createProject } from './create.mjs';
import { advise, importModel, packOcclusion, settle } from './import.mjs';
import { SLANG, parse } from './run.mjs';
import { publishModels } from './publish.mjs';

const template = join(import.meta.dirname, 'template');
const temporary = (t) => {
  const folder = mkdtempSync(join(tmpdir(), 'starter-'));
  t.after(() => rmSync(folder, { recursive: true, force: true }));
  return folder;
};
// The converter comes from pnpm. Tests that need it skip without it.
const gltf = await import('@gltf-transform/core').catch(() => null);
const png = await import('pngjs').then((m) => m.default.PNG, () => null);
const converter = { skip: (!gltf || !png) && 'Run pnpm install first' };

test('a project is complete, named and points back to the checkout', (t) => {
  const { folder, title } = createProject(join(temporary(t), 'my-first_game'));
  assert.equal(title, 'My first game');
  for (const file of ['main.cpp', 'raster.hpp', 'CMakeLists.txt', 'run.mjs', 'README.md', '.gitignore', 'raysynapse.json',
    'models/robot.glb', 'fonts/NotoSans.ttf', 'fonts/OFL.txt', 'shaders/toon.slang', 'shaders/dissolve.slang'])
    assert(existsSync(join(folder, file)), file);
  const settings = JSON.parse(readFileSync(join(folder, 'raysynapse.json'), 'utf8'));
  assert.equal(resolve(folder, settings.root), resolve(import.meta.dirname, '../..'));
});

test('creation never writes into the checkout or over existing files', (t) => {
  const parent = temporary(t), used = join(parent, 'used');
  mkdirSync(used);
  writeFileSync(join(used, 'save.txt'), 'mine');
  assert.throws(() => createProject(used), /not empty/);
  assert.equal(readFileSync(join(used, 'save.txt'), 'utf8'), 'mine');
  const inside = resolve(import.meta.dirname, '../../never-created');
  assert.throws(() => createProject(inside), /outside the RaySynapse checkout/);
  assert(!existsSync(inside));
  const dots = resolve(import.meta.dirname, '../../..never-created');
  assert.throws(() => createProject(dots), /outside the RaySynapse checkout/);
  assert(!existsSync(dots));
  const link = join(parent, 'link');
  symlinkSync(resolve(import.meta.dirname, '../..'), link, 'junction');
  assert.throws(() => createProject(join(link, 'never-created')), /outside the RaySynapse checkout/);
  assert.throws(() => createProject(join(parent, 'a;b')), /without quotes/);
});

test('the file a developer edits stays short', () => {
  const lines = readFileSync(join(template, 'main.cpp'), 'utf8').split('\n').length;
  assert(lines < 150, `main.cpp has ${lines} lines`);
});

test('options choose a player and pass the rest through', () => {
  const windows = parse(['--', '--smoke', '3'], 'win32');
  assert.equal(windows.web, false);
  assert.deepEqual(windows.extra, ['--smoke', '3']);
  assert.equal(parse(['--web', '--port', '9000'], 'linux').port, 9000);
  assert.throws(() => parse(['--port', '99999'], 'win32'));
  assert.throws(() => parse(['--unknown'], 'win32'));
  for (const [file, hash] of Object.values(SLANG.files)) assert.match(file + ' ' + hash, /^[\w.-]+ [0-9a-f]{64}$/);
});

test('every rejection ends with something to do', () => {
  for (const message of ['Bake mirrored or singular transforms on Body', 'Invalid typed array length: 3000', 'Something new'])
    assert(advise(message).length > 20, message);
});

test('a failed replacement keeps the complete last playable model set until recovery', (t) => {
  const root = temporary(t), stage = join(root, 'imports'), output = join(root, 'models');
  mkdirSync(stage);
  const install = () => publishModels(stage, output);
  const read = (file) => readFileSync(join(output, file), 'utf8');
  writeFileSync(join(stage, 'list.txt'), 'a.pack\nb.pack\n');
  writeFileSync(join(stage, 'a.pack'), 'old actor');
  writeFileSync(join(stage, 'b.pack'), 'old prop');
  install();
  writeFileSync(join(output, 'unlisted.pack'), 'unrelated');

  // A changed actor succeeds but the renamed prop has no compiled pack.
  writeFileSync(join(stage, 'a.pack'), 'new actor');
  writeFileSync(join(stage, 'list.txt'), 'a.pack\nz.pack\n');
  assert.throws(install, /z\.pack/);
  assert.equal(read('list.txt'), 'a.pack\nb.pack\n');
  assert.equal(read('a.pack'), 'old actor');
  assert.equal(read('b.pack'), 'old prop');

  writeFileSync(join(stage, 'z.pack'), 'new prop');
  mkdirSync(join(output, 'z.pack')); // A collision after earlier files have moved.
  assert.throws(install, /Cannot replace/);
  assert.equal(read('a.pack'), 'old actor');
  assert.equal(read('b.pack'), 'old prop');
  assert.equal(read('list.txt'), 'a.pack\nb.pack\n');
  rmSync(join(output, 'z.pack'), { recursive: true });
  install();
  assert.equal(read('a.pack'), 'new actor');
  assert.equal(read('z.pack'), 'new prop');
  assert.equal(read('list.txt'), 'a.pack\nz.pack\n');
  assert(!existsSync(join(output, 'b.pack')));
  writeFileSync(join(stage, 'list.txt'), '');
  install();
  assert.equal(read('list.txt'), '');
  assert(!existsSync(join(output, 'a.pack')));
  assert.equal(read('unlisted.pack'), 'unrelated');
});

test('imports the sample model and rejects a damaged one with advice', converter, async (t) => {
  const folder = temporary(t), robot = join(template, 'models/robot.glb');
  const { clips } = await importModel(robot, join(folder, 'robot.pack'));
  assert.deepEqual(clips, ['Idle', 'Walk']); // main.cpp asks for these words.
  assert.equal(readFileSync(join(folder, 'robot.pack')).toString('latin1', 0, 8), 'SKIN0001');
  writeFileSync(join(folder, 'cut.glb'), readFileSync(robot).subarray(0, 3000));
  await assert.rejects(importModel(join(folder, 'cut.glb'), join(folder, 'cut.pack')));
  assert(!existsSync(join(folder, 'cut.pack')));
});

// A triangle without normals on one joint, in a file with awkward but common animation data.
function swinging(sets = 1) {
  const doc = new gltf.Document(), buffer = doc.createBuffer();
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const primitive = doc.createPrimitive().setAttribute('POSITION', accessor('VEC3', new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0])));
  for (let i = 0; i < sets; ++i)
    primitive.setAttribute('JOINTS_' + i, accessor('VEC4', new Uint8Array(12)))
      .setAttribute('WEIGHTS_' + i, accessor('VEC4', new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])));
  const joint = doc.createNode('Hip'), hidden = doc.createNode('Hidden');
  const body = doc.createNode('Body').setMesh(doc.createMesh().addPrimitive(primitive)).setSkin(doc.createSkin().addJoint(joint));
  doc.getRoot().setDefaultScene(doc.createScene().addChild(joint).addChild(body));
  doc.createScene().addChild(hidden);
  const times = accessor('SCALAR', new Float32Array([0, 1])), moves = accessor('VEC3', new Float32Array([0, 0, 0, 0, 2, 0]));
  for (const [name, node] of [['Wave', joint], ['Wave', joint], ['', joint], ['Elsewhere', hidden]]) {
    const sampler = doc.createAnimationSampler().setInput(times).setOutput(moves);
    doc.createAnimation(name).addSampler(sampler)
      .addChannel(doc.createAnimationChannel().setTargetNode(node).setTargetPath('translation').setSampler(sampler));
  }
  return doc;
}

test('clips of the imported scene play under unique names', converter, async (t) => {
  const folder = temporary(t), input = join(folder, 'wave.glb'), output = join(folder, 'wave.pack');
  await new gltf.NodeIO().write(input, swinging());
  const { clips, frozen } = await importModel(input, output);
  assert.equal(frozen, undefined);
  assert.deepEqual(clips, ['Wave', 'Wave 2', 'Clip']);
  assert.equal(readFileSync(output).toString('latin1', 0, 8), 'SKIN0001');
});

test('a model whose animation cannot be used still arrives and says why', converter, async (t) => {
  const folder = temporary(t), input = join(folder, 'wave.glb'), output = join(folder, 'wave.pack');
  await new gltf.NodeIO().write(input, swinging(3));
  const { clips, frozen } = await importModel(input, output);
  assert.match(frozen, /eight influences/);
  assert.deepEqual(clips, []);
  assert.equal(readFileSync(output).toString('latin1', 0, 8), 'SCENE001');
});

test('a skinned character lands in its posed position', converter, () => {
  const doc = new gltf.Document(), buffer = doc.createBuffer();
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const primitive = doc.createPrimitive()
    .setAttribute('POSITION', accessor('VEC3', new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0])))
    .setAttribute('JOINTS_0', accessor('VEC4', new Uint8Array(12)))
    .setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])));
  const joint = doc.createNode('Hip').setTranslation([0, 5, 0]);
  const body = doc.createNode('Body').setMesh(doc.createMesh().addPrimitive(primitive)).setSkin(doc.createSkin().addJoint(joint));
  doc.createScene().addChild(joint).addChild(body);
  assert.deepEqual(settle(doc), ['skeleton']);
  const still = doc.getRoot().listNodes().filter((node) => node.getMesh());
  assert.equal(still.length, 1);
  assert.equal(still[0].getSkin(), null);
  const position = still[0].getMesh().listPrimitives()[0].getAttribute('POSITION');
  assert.deepEqual([...position.getElement(1, [])], [1, 5, 0]);
});

test('posed normals stay perpendicular and other scenes stay out', converter, () => {
  const doc = new gltf.Document(), buffer = doc.createBuffer();
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const half = Math.SQRT1_2;
  const mesh = () => doc.createMesh().addPrimitive(doc.createPrimitive()
    .setAttribute('POSITION', accessor('VEC3', new Float32Array([0, 0, 0, 1, -1, 0, 0, 0, 1])))
    .setAttribute('NORMAL', accessor('VEC3', new Float32Array([half, half, 0, half, half, 0, half, half, 0])))
    .setAttribute('JOINTS_0', accessor('VEC4', new Uint8Array(12)))
    .setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0]))));
  const joint = doc.createNode('Hip').setScale([2, 1, 1]), skin = doc.createSkin().addJoint(joint);
  const shown = doc.createScene().addChild(joint).addChild(doc.createNode('Body').setMesh(mesh()).setSkin(skin));
  doc.createScene().addChild(doc.createNode('Hidden').setMesh(mesh()).setSkin(skin));
  doc.getRoot().setDefaultScene(shown);
  settle(doc);
  const meshes = [];
  shown.traverse((node) => node.getMesh() && meshes.push(node));
  assert.deepEqual(meshes.map((node) => node.getName()), ['Body']);
  const normal = meshes[0].getMesh().listPrimitives()[0].getAttribute('NORMAL').getElement(0, []);
  for (const [i, value] of [0.4472136, 0.8944272, 0].entries()) assert(Math.abs(normal[i] - value) < 1e-5, String(normal));
});

test('a Meshopt file with separate occlusion imports', converter, async (t) => {
  const { EXTMeshoptCompression } = await import('@gltf-transform/extensions');
  const { MeshoptDecoder, MeshoptEncoder } = await import('meshoptimizer');
  const { PNG } = (await import('pngjs')).default;
  await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready]);
  const folder = temporary(t);
  const io = new gltf.NodeIO().registerExtensions([EXTMeshoptCompression])
    .registerDependencies({ 'meshopt.decoder': MeshoptDecoder, 'meshopt.encoder': MeshoptEncoder });
  const doc = await io.read(join(template, 'models/robot.glb'));
  doc.createExtension(EXTMeshoptCompression).setRequired(true);
  const texture = doc.createTexture('shade').setMimeType('image/png').setImage(PNG.sync.write(new PNG({ width: 2, height: 2 })));
  for (const mesh of doc.getRoot().listMeshes())
    for (const primitive of mesh.listPrimitives())
      if (!primitive.getAttribute('TEXCOORD_0'))
        primitive.setAttribute('TEXCOORD_0', doc.createAccessor().setType('VEC2').setBuffer(doc.getRoot().listBuffers()[0])
          .setArray(new Float32Array(primitive.getAttribute('POSITION').getCount() * 2)));
  doc.getRoot().listMaterials()[0].setOcclusionTexture(texture);
  const file = join(folder, 'packed.glb');
  await io.write(file, doc);
  assert.match(readFileSync(file).toString('latin1'), /EXT_meshopt_compression/);
  assert((await importModel(file, join(folder, 'packed.pack'))).draws > 0);
});

test('occlusion on another UV map is skipped and the model imports', converter, async (t) => {
  const folder = temporary(t), io = new gltf.NodeIO();
  for (const shared of [false, true]) {
    const doc = new gltf.Document(), buffer = doc.createBuffer();
    const accessor = (type, ...values) => doc.createAccessor().setType(type).setArray(new Float32Array(values)).setBuffer(buffer);
    const texture = (name) => doc.createTexture(name).setMimeType('image/png').setImage(png.sync.write(new png({ width: 2, height: 2 })));
    const shade = texture('shade');
    const material = doc.createMaterial('Wall').setBaseColorTexture(texture('paint')).setOcclusionTexture(shade);
    if (shared) material.setMetallicRoughnessTexture(shade);
    material.getOcclusionTextureInfo().setTexCoord(1);
    const primitive = doc.createPrimitive().setMaterial(material)
      .setAttribute('POSITION', accessor('VEC3', 0, 0, 0, 1, 0, 0, 0, 1, 0))
      .setAttribute('NORMAL', accessor('VEC3', 0, 0, 1, 0, 0, 1, 0, 0, 1))
      .setAttribute('TEXCOORD_0', accessor('VEC2', 0, 0, 1, 0, 0, 1))
      .setAttribute('TEXCOORD_1', accessor('VEC2', 0, 0, .5, 0, 0, .5));
    doc.createScene().addChild(doc.createNode('Wall').setMesh(doc.createMesh().addPrimitive(primitive)));
    const file = join(folder, `wall-${shared}.glb`);
    await io.write(file, doc);
    const { draws, dropped } = await importModel(file, join(folder, 'wall.pack'));
    assert.deepEqual([draws, dropped], [1, ['occlusion']]);
  }
});

test('occlusion reaches the packed red channel and a missing map means none', converter, async () => {
  const image = (r, g, b) => {
    const out = new png({ width: 4, height: 4 });
    for (let i = 0; i < 16; ++i) out.data.set([r, g, b, 255], i * 4);
    return png.sync.write(out);
  };
  const doc = new gltf.Document();
  const texture = (name, ...rgb) => doc.createTexture(name).setMimeType('image/png').setImage(image(...rgb));
  const surface = texture('surface', 0, 90, 200), shade = texture('shade', 100, 0, 0);
  const bare = doc.createMaterial('Bare').setMetallicRoughnessTexture(surface);
  const shaded = doc.createMaterial('Shaded').setMetallicRoughnessTexture(surface).setOcclusionTexture(shade).setOcclusionStrength(0.5);
  const joined = doc.createMaterial('Joined').setMetallicRoughnessTexture(shade).setOcclusionTexture(shade);
  const muted = doc.createMaterial('Muted').setMetallicRoughnessTexture(shade).setOcclusionTexture(shade).setOcclusionStrength(0);
  // One roughness texel under an occlusion map with two halves.
  const halves = new png({ width: 4, height: 4 });
  for (let i = 0; i < 16; ++i) halves.data.set([i % 4 < 2 ? 0 : 255, 0, 0, 255], i * 4);
  const single = new png({ width: 1, height: 1 });
  single.data.set([0, 60, 70, 255]);
  const add = (name, data) => doc.createTexture(name).setMimeType('image/png').setImage(png.sync.write(data));
  const mixed = doc.createMaterial('Mixed').setMetallicRoughnessTexture(add('single', single)).setOcclusionTexture(add('halves', halves));
  assert.equal(await packOcclusion(doc, { PNG: png, decodeJPEG: async () => {} }), false);
  const pixel = (material) => [...png.sync.read(Buffer.from(material.getMetallicRoughnessTexture().getImage())).data.subarray(0, 4)];
  assert.deepEqual(pixel(bare), [255, 90, 200, 255]);
  assert.deepEqual(pixel(shaded), [178, 90, 200, 255]);
  assert.equal(joined.getMetallicRoughnessTexture(), shade);
  assert.equal(pixel(muted)[0], 255);
  const both = png.sync.read(Buffer.from(mixed.getMetallicRoughnessTexture().getImage()));
  assert.deepEqual([both.width, both.height, ...both.data.subarray(4, 8)], [4, 4, 0, 60, 70, 255]);
  assert.deepEqual([...both.data.subarray(8, 12)], [255, 60, 70, 255]);
  shaded.setMetallicRoughnessTexture(surface).setOcclusionTexture(shade).getOcclusionTextureInfo().setTexCoord(1);
  assert.equal(await packOcclusion(doc, { PNG: png, decodeJPEG: async () => {} }), true);
});
