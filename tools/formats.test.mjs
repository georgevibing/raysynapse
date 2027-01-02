// SPDX-License-Identifier: MIT
// Models and skies that are not glTF. format-fixtures.mjs writes every file here.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { Document, getBounds, NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS } from '@gltf-transform/extensions';
import { PNG } from 'pngjs';
import { readSky } from 'raysynapse-readers';
import { importModel } from '../raysynapse/animation/model.mjs';
import { failure, glbJson, report } from '../raysynapse/animation/model-report.mjs';
import { beside, isModel, modelKind, places, toGlb, writeGlb } from '../raysynapse/assets/convert.mjs';
import { writeHdr } from '../raysynapse/assets/exr.mjs';
import { pictureType, readBmp, readTga } from '../raysynapse/assets/pictures.mjs';
import { generateTangents } from '../raysynapse/assets/tangents.mjs';
import { decodeRigPack } from './pack-decode.mjs';
import { corners, exr, fbx, ply, png, quad, text, usda, usdz } from './format-fixtures.mjs';

const nothing = async () => null;
const among = (files) => async (path) => files[path] ?? null;
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS);
const close = (a, b, within = 1e-5) => assert.ok(a.length === b.length && a.every((x, i) => Math.abs(x - b[i]) < within), `${a} is not ${b}`);
const pixelsOf = (texture) => PNG.sync.read(Buffer.from(texture.getImage())).data;
async function made(bytes, name, read = nothing) {
  const { glb, notes } = await toGlb(bytes, name, read);
  return { doc: await io.readBinary(glb), json: glbJson(glb), notes };
}
function folder(t) {
  const dir = mkdtempSync(join(tmpdir(), 'raysynapse-formats-'));
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  return dir;
}

test('a format is known by its content, and by its name where the content does not say', () => {
  assert.equal(modelKind(fbx(), 'wrong.obj'), 'fbx');
  assert.equal(modelKind(text('ply\nformat ascii 1.0\n')), 'ply');
  assert.equal(modelKind(text('solid a\nfacet normal 0 0 1\n')), 'stl');
  assert.equal(modelKind(text('# made here\n\nmtllib a.mtl\nv 0 0 0\n')), 'obj');
  assert.equal(modelKind(text('{"asset":{}}'), 'a'), 'gltf');
  assert.equal(modelKind(text('nothing'), 'A.STL'), 'stl');
  assert.equal(modelKind(text('nothing'), 'a.txt'), null);
  assert.ok(isModel('Tree.FBX') && isModel('a.b.glb') && !isModel('a.png') && !isModel('fbx'));
});

test('a picture is looked for beside the model first, whatever computer the file came from', () => {
  assert.deepEqual(places(['..\\maps\\bark.png', 'C:\\work\\bark.png', '/home/me/bark.png'], 'trees/oak.fbx'),
    ['../maps/bark.png', 'bark.png', 'textures/bark.png', 'oak.fbm/bark.png', '../textures/bark.png']);
});

test('FBX keeps its size in metres, its up axis and its colour', async () => {
  const { doc, json, notes } = await made(fbx(), 'leaf.fbx');
  const primitive = doc.getRoot().listMeshes()[0].listPrimitives()[0];
  close(primitive.getAttribute('POSITION').getMax([]), [1, 1, 0]);
  close(primitive.getAttribute('TEXCOORD_0').getElement(0, []), [0, 1]); // V goes down in glTF.
  close(json.materials[0].pbrMetallicRoughness.baseColorFactor, [0.21404, 0.21404, 0.21404, 1]);
  assert.deepEqual([json.materials[0].name, json.nodes[0].name, notes.length], ['Paint', 'Leaf', 0]);
  // The same numbers in a file where Z is up.
  const lying = getBounds((await made(fbx({ up: 2 }), 'leaf.fbx')).doc.getRoot().getDefaultScene());
  close(lying.min, [0, 0, -1]);
  close(lying.max, [1, 0, 0]);
});

test('an animated FBX character becomes a rig with its clip', async (t) => {
  const { doc } = await made(fbx({ walk: true }), 'wave.fbx'), root = doc.getRoot(), [clip] = root.listAnimations(), [skin] = root.listSkins();
  assert.equal(clip.getName(), 'Wave');
  assert.deepEqual(skin.listJoints().map((joint) => joint.getName()), ['Arm']);
  close(skin.getInverseBindMatrices().getElement(0, []).slice(12), [0, -0.5, 0, 1]);
  const turn = clip.listChannels().find((channel) => channel.getTargetPath() === 'rotation').getSampler(), last = turn.getInput().getCount() - 1;
  assert.equal(turn.getInput().getScalar(last), 1);
  close(turn.getOutput().getElement(last, []), [0, 0, Math.SQRT1_2, Math.SQRT1_2]);
  const dir = folder(t), file = join(dir, 'wave.fbx');
  writeFileSync(file, fbx({ walk: true }));
  const result = await importModel(file, join(dir, 'wave.rig'));
  assert.deepEqual([result.clips, result.frozen, result.converted], [['Wave'], undefined, []]);
  assert.equal(readFileSync(join(dir, 'wave.rig')).toString('latin1', 0, 8), 'SKIN0002');
});

test('a picture takes the place of the colour, and a missing one is named', async () => {
  const red = png(2, 2, () => [255, 0, 0, 255]), options = { picture: 'bark.png' };
  const found = await made(fbx(options), 'leaf.fbx', among({ 'textures/bark.png': red }));
  close(found.json.materials[0].pbrMetallicRoughness.baseColorFactor, [1, 1, 1, 1]);
  assert.deepEqual(new Uint8Array(found.doc.getRoot().listTextures()[0].getImage()), red);
  const missing = await made(fbx(options), 'leaf.fbx');
  assert.equal(missing.json.images, undefined);
  close(missing.json.materials[0].pbrMetallicRoughness.baseColorFactor, [0.21404, 0.21404, 0.21404, 1]);
  assert.deepEqual(missing.notes, ['The picture bark.png is missing. Put it in the same folder as the model.']);
  assert.match((await made(fbx({ picture: 'a.psd' }), 'leaf.fbx', among({ 'a.psd': text('8BPS....') }))).notes[0], /a\.psd cannot be read\. Save it as PNG/);
});

test('transparency follows the program that wrote the file', async () => {
  const clear = (x) => `   P: "TransparentColor", "Color", "", "A",${x},${x},${x}\n   P: "TransparencyFactor", "Number", "", "A",1`;
  const glass = (await made(fbx({ properties: clear(0.25) }), 'a.fbx')).json.materials[0];
  assert.deepEqual([glass.alphaMode, glass.pbrMetallicRoughness.baseColorFactor[3]], ['BLEND', 0.75]);
  assert.equal((await made(fbx({ properties: clear(1) }), 'a.fbx')).json.materials[0].alphaMode, undefined, 'all clear means not set');
  const half = png(4, 4, (x, y) => (y < 2 ? [255, 255, 255, 255] : [0, 0, 0, 255])), options = { picture: 'mask.png', slot: 'TransparentColor', properties: clear(1) };
  for (const [application, first] of [['Maya', 0], ['3ds Max', 255]]) {
    const { doc, json } = await made(fbx({ ...options, application }), 'a.fbx', among({ 'mask.png': half })), data = pixelsOf(doc.getRoot().listTextures()[0]);
    assert.deepEqual([json.materials[0].alphaMode, data[3], data.at(-1)], ['MASK', first, 255 - first], application);
  }
});

test('OBJ takes its materials, joins its maps and reads TGA', async () => {
  // Two by two, packed, bottom row first: blue below, green above.
  const tga = Uint8Array.from([0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 24, 0, 0x81, 255, 0, 0, 0x81, 0, 255, 0]);
  const files = {
    'a.mtl': text('newmtl Leaf\nKd 0.8 0.8 0.8\nmap_Kd C:\\art\\leaf map.tga\nmap_d mask.png\nnewmtl Steel\nKd 0.5 0.5 0.5\nmap_Pr rough.png\nmap_Pm metal.png\n'),
    'leaf map.tga': tga, 'mask.png': png(2, 2, (x) => (x ? [255, 255, 255, 255] : [0, 0, 0, 255])),
    'rough.png': png(1, 1, () => [64, 64, 64, 255]), 'metal.png': png(1, 1, () => [255, 255, 255, 255]),
  };
  const { doc, json, notes } = await made(text(`mtllib a.mtl\n${quad}usemtl Leaf\nf 1/1 2/2 3/3 4/4\nusemtl Steel\nf 1/1 2/2 3/3\n`), 'a.obj', among(files));
  assert.deepEqual(notes, []);
  const [leaf, steel] = doc.getRoot().listMaterials();
  assert.equal(leaf.getAlphaMode(), 'MASK');
  assert.deepEqual([...pixelsOf(leaf.getBaseColorTexture())], [0, 255, 0, 0, 0, 255, 0, 255, 0, 0, 255, 0, 0, 0, 255, 255]);
  assert.deepEqual([...pixelsOf(steel.getMetallicRoughnessTexture())], [255, 64, 255, 255]);
  assert.deepEqual([steel.getRoughnessFactor(), steel.getMetallicFactor()], [1, 1]);
  close(json.materials[1].pbrMetallicRoughness.baseColorFactor, [0.21404, 0.21404, 0.21404, 1]);
  // Blender says so and writes linear colours.
  const blender = await made(text(`mtllib a.mtl\n${quad}usemtl Flat\nf 1/1 2/2 3/3\n`), 'a.obj', among({ 'a.mtl': text('# Blender 5.1 MTL File\nnewmtl Flat\nKd 0.5 0.5 0.5\n') }));
  close(blender.json.materials[0].pbrMetallicRoughness.baseColorFactor, [0.5, 0.5, 0.5, 1]);
  assert.match((await made(text(`mtllib a.mtl\n${quad}f 1/1 2/2 3/3\n`), 'a.obj')).notes[0], /a\.mtl is missing/);
});

test('a mesh without a UV map keeps the colour of its material', async () => {
  const files = { 'a.mtl': text('newmtl Leaf\nKd 1 0 0\nmap_Kd a.png\n'), 'a.png': png(1, 1, () => [9, 9, 9, 255]) };
  const { json, notes } = await made(text(`mtllib a.mtl\n${quad}usemtl Leaf\no A\nf 1/1 2/2 3/3\no B\nf 1 2 3\n`), 'a.obj', among(files));
  const used = json.meshes.flatMap((mesh) => mesh.primitives).map(({ attributes, material }) => [attributes.TEXCOORD_0 !== undefined, !!json.materials[material].pbrMetallicRoughness.baseColorTexture]);
  assert.ok(used.every(([uv, shown]) => uv === shown) && used.length === 2, JSON.stringify(used));
  assert.match(notes[0], /Leaf: Some of its surfaces have no UV map/);
});

test('STL as text and as bytes gives the same flat triangles', async () => {
  const bytes = Buffer.alloc(134);
  bytes.writeUInt32LE(1, 80);
  corners.flat().forEach((x, i) => bytes.writeFloatLE(x, 96 + i * 4));
  bytes.write('solid not text'); // Many programs start a binary file like a text one.
  for (const file of [new Uint8Array(bytes), text(`solid a\nfacet normal 0 0 0\nouter loop\n${corners.map((p) => 'vertex ' + p.join(' ')).join('\n')}\nendloop\nendfacet\nendsolid a\n`)]) {
    const [primitive] = (await made(file, 'part.stl')).doc.getRoot().listMeshes()[0].listPrimitives();
    close(primitive.getAttribute('POSITION').getMax([]), [2, 3, 0]);
    close(primitive.getAttribute('NORMAL').getElement(2, []), [0, 0, 1]);
  }
  await assert.rejects(toGlb(text('solid a\nendsolid a\n'), 'a.stl', nothing), /no triangles/);
});

test('PLY in its three encodings keeps vertex colours and gets smooth normals', async () => {
  for (const format of ['ascii', 'binary_little_endian', 'binary_big_endian']) {
    const [primitive] = (await made(ply(format), 'scan.ply')).doc.getRoot().listMeshes()[0].listPrimitives();
    close(primitive.getAttribute('POSITION').getMax([]), [2, 3, 0]);
    close(primitive.getAttribute('NORMAL').getElement(1, []), [0, 0, 1]);
    close(primitive.getAttribute('COLOR_0').getElement(0, []), [1, 0, 0.50289, 1]);
  }
  await assert.rejects(toGlb(ply('binary_little_endian', { faces: '' }), 'a.ply', nothing), /cloud of points/);
  await assert.rejects(toGlb(ply('ascii', { faces: '3 0 1 7' }), 'a.ply', nothing), /vertex that is not there/);
  await assert.rejects(toGlb(ply('binary_little_endian').subarray(0, -20), 'a.ply', nothing), /ends too early/);
});

test('a VRM avatar of either version faces the same way', async () => {
  const { glb } = await toGlb(fbx(), 'a.fbx', nothing);
  const avatar = async (name, extensions) => {
    const { json, resources } = await io.binaryToJSON(glb);
    Object.assign(json, { extensionsUsed: [name], extensions });
    return made(writeGlb(json, Object.values(resources)), 'me.vrm');
  };
  const old = await avatar('VRM', { VRM: {} }), current = await avatar('VRMC_vrm', { VRMC_vrm: { specVersion: '1.0' } });
  close(old.doc.getRoot().getDefaultScene().listChildren()[0].getRotation(), [0, 1, 0, 0]);
  close(current.doc.getRoot().getDefaultScene().listChildren()[0].getRotation(), [0, 0, 0, 1]);
  assert.match(old.notes[0], /toon shading/);
  assert.deepEqual([old.json.extensionsUsed, current.json.extensionsUsed], [undefined, undefined]);
});

// An avatar with a head, eyes and three joints of hair, of which the second has two joints below it.
async function avatarFile(dir, extensions) {
  const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene();
  const add = (name, parent, at) => {
    const node = doc.createNode(name).setTranslation(at);
    parent.addChild(node);
    return node;
  };
  const hips = add('hips', scene, [0, 1, 0]), head = add('head', hips, [0, 0.6, 0]);
  add('left', head, [0.03, 0.08, 0.08]), add('right', head, [-0.03, 0.08, 0.08]);
  const hair = add('hair', head, [0, 0.1, -0.1]), middle = add('middle', hair, [0, -0.1, 0]);
  add('end', middle, [0, -0.2, 0]), add('side', middle, [0.1, 0, 0]);
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const shape = (y) => doc.createPrimitiveTarget().setAttribute('POSITION', accessor('VEC3', new Float32Array([0, y, 0, 0, 0, 0, 0, 0, 0])));
  const primitive = doc.createPrimitive().setAttribute('POSITION', accessor('VEC3', new Float32Array([0, 1, 0, 1, 1, 0, 0, 2, 0])))
    .setAttribute('NORMAL', accessor('VEC3', new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1])))
    .setAttribute('JOINTS_0', accessor('VEC4', new Uint8Array(12))).setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array([1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0])))
    .setIndices(accessor('SCALAR', new Uint16Array([0, 1, 2]))).addTarget(shape(0.1)).addTarget(shape(0.2));
  scene.addChild(doc.createNode('body').setMesh(doc.createMesh('Face').addPrimitive(primitive)).setSkin(doc.createSkin().addJoint(hips).setSkeleton(hips)));
  const { json, resources } = await io.writeJSON(doc, { format: 'GLB' });
  const node = (name) => json.nodes.findIndex((one) => one.name === name);
  for (const mesh of json.meshes) delete mesh.extras; // As a file without names.
  Object.assign(json, { extensions: extensions(node, json.nodes[node('body')].mesh) });
  json.extensionsUsed = Object.keys(json.extensions);
  const file = join(dir, `${json.extensionsUsed[0]}.vrm`);
  writeFileSync(file, writeGlb(json, Object.values(resources)));
  const result = await importModel(file, file + '.rig');
  return { file, result, rig: decodeRigPack(readFileSync(file + '.rig')) };
}

test('a VRM avatar keeps its expressions, its gaze and its springs', async (t) => {
  const dir = folder(t), degrees = (x) => (x * Math.PI) / 180;
  const [old, current] = [await avatarFile(dir, (node, mesh) => ({
    VRM: {
      humanoid: { humanBones: [{ bone: 'head', node: node('head') }, { bone: 'leftEye', node: node('left') }] },
      blendShapeMaster: { blendShapeGroups: [
        { name: 'Joy', presetName: 'joy', binds: [{ mesh, index: 1, weight: 70 }] }, { name: 'Empty', presetName: 'fun', binds: [] },
        { name: 'LookUp', presetName: 'lookup', binds: [{ mesh, index: 0, weight: 100 }] }, { name: 'Wink', presetName: 'unknown', binds: [{ mesh, index: 0, weight: 100 }] },
      ] },
      firstPerson: { lookAtTypeName: 'Bone', lookAtHorizontalInner: { xRange: 90, yRange: 10 }, lookAtHorizontalOuter: { xRange: 80, yRange: 12 } },
      secondaryAnimation: {
        colliderGroups: [{ node: node('head'), colliders: [{ offset: { x: 0, y: 0.1, z: 0.02 }, radius: 0.1 }] }],
        boneGroups: [{ comment: 'Hair', stiffiness: 0.981, gravityPower: 0.1635, gravityDir: { x: 0, y: -1, z: 0 }, dragForce: 0.4, center: -1, hitRadius: 0.02, bones: [node('hair')], colliderGroups: [0] }],
      },
    },
  })), await avatarFile(dir, (node) => ({
    VRMC_vrm: {
      specVersion: '1.0',
      humanoid: { humanBones: { head: { node: node('head') }, leftEye: { node: node('left') } } },
      expressions: { preset: { happy: { morphTargetBinds: [{ node: node('body'), index: 1, weight: 0.7 }], overrideBlink: 'block' } }, custom: { Wink: { morphTargetBinds: [{ node: node('body'), index: 0, weight: 1 }] } } },
      lookAt: { type: 'bone', rangeMapHorizontalInner: { inputMaxValue: 90, outputScale: 10 }, rangeMapHorizontalOuter: { inputMaxValue: 80, outputScale: 12 } },
    },
    VRMC_springBone: {
      specVersion: '1.0',
      colliders: [{ node: node('head'), shape: { capsule: { offset: [0, 0.1, 0], tail: [0, 0.2, 0], radius: 0.1 } } }],
      colliderGroups: [{ colliders: [0] }],
      springs: [
        { name: 'Hair', joints: ['hair', 'middle', 'end'].map((name) => ({ node: node(name), stiffness: 0.981, gravityPower: 0, dragForce: 0.4, hitRadius: 0.02 })), colliderGroups: [0], center: node('hips') },
        { name: 'Again', joints: [{ node: node('middle') }, { node: node('end') }] }, // One joint cannot swing for two.
      ],
    },
  }))];
  for (const { file, result, rig: { living, bones, clips } } of [old, current]) {
    const bone = (name) => bones.findIndex((one) => one.name === name);
    assert.deepEqual([result.animated, result.clips, clips, result.dropped, result.expressions], [true, [], [], ['living'], 2]);
    assert.match(report(file, result)[0], /2 expressions, [12] swinging parts?$/);
    assert.deepEqual(living.expressions.map(({ name }) => name), ['happy', 'Wink']);
    assert.equal(living.expressions[0].shapes[0][0], 'Face 1'); // They had no names.
    close([living.expressions[0].shapes[0][1]], [0.7]);
    assert.deepEqual(living.joints, [['head', bone('head')], ['leftEye', bone('left')]]);
    close(living.gaze.slice(0, 2).flat(), [degrees(90), degrees(10), degrees(80), degrees(12)]);
    assert.equal(living.bodies[0].bone, bone('head'));
    assert.deepEqual(living.chains[0].joints.map((joint) => joint.bone), ['hair', 'middle', 'end'].map(bone));
    close([living.chains[0].joints[0].stiffness, living.chains[0].joints[0].drag], [6, 0.4]);
    assert.deepEqual([living.chains[0].bodies, living.chains[0].shaped], [[0], false]);
  }
  assert.deepEqual(old.rig.living.chains.map(({ name, joints }) => [name, joints.length]), [['Hair', 3], ['Hair', 1]]);
  close(old.rig.living.chains[0].tip, [0, -0.07, 0]);
  close([...old.rig.living.bodies[0].a, old.rig.living.chains[0].joints[0].gravity], [0, 0.1, -0.02, 1]);
  assert.deepEqual([current.rig.living.chains.length, current.rig.living.chains[0].tip, current.rig.living.expressions[0].blink, old.rig.living.expressions[0].blink], [1, [0, 0, 0], 0, 1]);
  close([...current.rig.living.bodies[0].b, current.rig.living.bodies[0].radius], [0, 0.2, 0, 0.1]);
  assert.deepEqual([current.rig.living.chains[0].anchored, old.rig.living.chains[0].anchored], [true, false]);
});

test('a character without clips keeps its skeleton when it has shape keys, or when asked', async (t) => {
  const dir = folder(t), { file, result } = await avatarFile(dir, () => ({}));
  assert.deepEqual([result.animated, result.dropped, result.expressions], [true, ['living'], 0]);
  const { doc } = { doc: await io.readBinary(readFileSync(file)) };
  for (const mesh of doc.getRoot().listMeshes()) for (const primitive of mesh.listPrimitives()) for (const target of primitive.listTargets()) primitive.removeTarget(target);
  const plain = join(dir, 'plain.glb');
  await io.write(plain, doc);
  const still = await importModel(plain, plain + '.pack'), kept = await importModel(plain, plain + '.rig', { animated: true });
  assert.deepEqual([still.animated, still.dropped], [false, ['skeleton']]);
  assert.deepEqual([kept.animated, decodeRigPack(readFileSync(plain + '.rig')).bones.length], [true, 9]);
});

const usd = async (body, { files = {}, head } = {}) => {
  const { glb, notes } = await toGlb(usda(body, head), 'scene.usda', among(files)), doc = await io.readBinary(glb), root = doc.getRoot();
  return { root, notes, bounds: getBounds(root.getDefaultScene()), json: glbJson(glb) };
};
const card = (more = '', name = 'Card') => `def Mesh "${name}"
{
  int[] faceVertexCounts = [4]
  int[] faceVertexIndices = [0, 1, 2, 3]
  point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
  texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] (interpolation = "vertex")
  uniform token subdivisionScheme = "none"
  ${more}
}
`;

test('USD keeps its size in metres, its up axis and its colour', async () => {
  const { bounds, root } = await usd(card('color3f[] primvars:displayColor = [(0.2, 0.4, 0.6)]\n  double3 xformOp:translate = (0, 200, 300)\n  uniform token[] xformOpOrder = ["xformOp:translate"]'), { head: 'metersPerUnit = 0.01\n  upAxis = "Z"' });
  close(bounds.min, [0, 3, -2.01]);
  close(bounds.max, [0.01, 3, -2]);
  close(root.listMaterials()[0].getBaseColorFactor(), [0.2, 0.4, 0.6, 1]);
  close([...root.listMeshes()[0].listPrimitives()[0].getAttribute('TEXCOORD_0').getArray()], [0, 1, 1, 1, 1, 0, 0, 0]);
});

test('USD is composed of files, references and variants', async () => {
  const files = { 'parts/leaf.usda': usda(card(), 'defaultPrim = "Card"\n  metersPerUnit = 1'), 'over.usda': usda('over "Tree"\n{\n  over "A"\n  {\n    double3 xformOp:translate = (9, 0, 0)\n  }\n}\n') };
  const { bounds, notes, root } = await usd(`def Xform "Tree" (
  variants = { string look = "tall" }
  prepend variantSets = "look"
)
{
  def "A" (prepend references = @./parts/leaf.usda@)
  {
    double3 xformOp:translate = (5, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:scale"]
  }
  def "B" (inherits = </_class_leaf>)
  {
  }
  def "Gone" (active = false references = @./parts/leaf.usda@)
  {
  }
  variantSet "look" = {
    "short" {
    }
    "tall" {
      over "A"
      {
        float3 xformOp:scale = (1, 4, 1)
      }
      def "C" (references = @./parts/leaf.usda@)
      {
      }
    }
  }
}
class "_class_leaf" (references = @./parts/leaf.usda@)
{
  double3 xformOp:translate = (1, 2, 3)
  uniform token[] xformOpOrder = ["xformOp:translate"]
}
def "Lost" (references = @lost.usda@)
{
}
`, { files, head: 'metersPerUnit = 1\n  subLayers = [@over.usda@]' });
  // The scene itself moves A by 5, which is stronger than the 9 of the layer below it.
  close(bounds.min, [0, 0, 0]);
  close(bounds.max, [6, 4, 3]);
  assert.equal(root.listNodes().filter((node) => node.getMesh()).length, 3);
  assert.ok(notes.includes('It has the look variants short, tall. tall is used.'), notes.join('\n'));
  assert.ok(notes.some((note) => note.includes('lost.usda is missing')), notes.join('\n'));
});

test('USD materials keep their pictures, whichever channel holds a map', async () => {
  const map = (name, file) => `  def Shader "${name}"\n  {\n    uniform token info:id = "UsdUVTexture"\n    asset inputs:file = @${file}@\n    token inputs:wrapS = "clamp"\n    float2 inputs:st.connect = </M/Uv.outputs:result>\n  }\n`;
  const body = `${card('rel material:binding = </M>')}def Material "M"
{
  token outputs:surface.connect = </M/Old.outputs:surface>
  token outputs:mtlx:surface.connect = </M/S.outputs:surface>
  def Shader "Old" (active = false)
  {
    color3f inputs:diffuseColor = (1, 0, 0)
  }
  def Shader "S"
  {
    uniform token info:id = "UsdPreviewSurface"
    color3f inputs:diffuseColor.connect = </M/Colour.outputs:rgb>
    float inputs:opacity.connect = </M/Colour.outputs:a>
    float inputs:opacityThreshold = 0.4
    float inputs:roughness.connect = </M/Pack.outputs:r>
    float inputs:metallic.connect = </M/Pack.outputs:g>
    float inputs:occlusion.connect = </M/Pack.outputs:b>
    normal3f inputs:normal.connect = </M/Bumps.outputs:rgb>
  }
  def Shader "Uv"
  {
    uniform token info:id = "UsdPrimvarReader_float2"
    token inputs:varname = "st"
  }
${map('Colour', 'colour.png')}${map('Pack', 'pack.png')}${map('Bumps', 'bumps.png')}}
`;
  const files = { 'colour.png': png(2, 1, (x) => [200, 100, 50, x ? 255 : 0]), 'pack.png': png(1, 1, () => [10, 20, 30, 255]), 'bumps.png': png(1, 1, () => [128, 128, 255, 255]) };
  const [m] = (await usd(body, { files })).root.listMaterials();
  assert.deepEqual([m.getAlphaMode(), m.getBaseColorTextureInfo().getWrapS()], ['MASK', 33071]);
  close([m.getAlphaCutoff(), ...m.getBaseColorFactor()], [0.4, 1, 1, 1, 1]);
  assert.deepEqual([...pixelsOf(m.getBaseColorTexture())], [200, 100, 50, 0, 200, 100, 50, 255]);
  assert.deepEqual([...pixelsOf(m.getMetallicRoughnessTexture())], [255, 10, 20, 255]);
  assert.equal(pixelsOf(m.getOcclusionTexture())[0], 30);
  assert.ok(m.getNormalTexture());
});

test('a USD character becomes a rig with its clip, also from a .usdz', async (t) => {
  const scene = usda(`def SkelRoot "Hero"
{
  def Skeleton "Bones" (prepend apiSchemas = ["SkelBindingAPI"])
  {
    uniform token[] joints = ["Hip", "Hip/Head"]
    uniform matrix4d[] bindTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))]
    uniform matrix4d[] restTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))]
    rel skel:animationSource = </Hero/Nod>
  }
  def SkelAnimation "Nod"
  {
    uniform token[] joints = ["Hip/Head"]
    float3[] translations = [(0, 1, 0)]
    half3[] scales = [(1, 1, 1)]
    quatf[] rotations.timeSamples = { 1: [(1, 0, 0, 0)], 25: [(0.70710678, 0, 0, 0.70710678)] }
    uniform token[] blendShapes = ["Smile"]
    float[] blendShapeWeights.timeSamples = { 1: [0], 25: [1] }
  }
  ${card('int[] primvars:skel:jointIndices = [0, 0, 1, 1] (elementSize = 1 interpolation = "vertex")\n  float[] primvars:skel:jointWeights = [1, 1, 1, 1] (elementSize = 1 interpolation = "vertex")\n  rel skel:skeleton = </Hero/Bones>\n  uniform token[] skel:blendShapes = ["Smile"]\n  rel skel:blendShapeTargets = </Hero/Card/Smile>\n  def BlendShape "Smile"\n  {\n    vector3f[] offsets = [(0, 0, 0.5)]\n    int[] pointIndices = [2]\n  }')}
}
`, 'metersPerUnit = 1\n  startTimeCode = 1\n  endTimeCode = 25\n  timeCodesPerSecond = 24');
  const folder = mkdtempSync(join(tmpdir(), 'usd-'));
  t.after(() => rmSync(folder, { recursive: true, force: true }));
  writeFileSync(join(folder, 'hero.usdz'), usdz({ 'hero.usda': scene }));
  const { glb, notes } = await toGlb(new Uint8Array(readFileSync(join(folder, 'hero.usdz'))), 'hero.usdz', nothing), root = (await io.readBinary(glb)).getRoot(), [clip] = root.listAnimations();
  assert.deepEqual([clip.getName(), notes, root.listSkins()[0].listJoints().map((joint) => joint.getName())], ['Nod', [], ['Hip', 'Head']]);
  const track = (path) => clip.listChannels().find((channel) => channel.getTargetPath() === path).getSampler();
  close([...track('rotation').getInput().getArray()], [0, 1]);
  close([...track('rotation').getOutput().getArray()], [0, 0, 0, 1, 0, 0, Math.SQRT1_2, Math.SQRT1_2]);
  close([...track('weights').getOutput().getArray()], [0, 1]);
  close([...root.listMeshes()[0].listPrimitives()[0].listTargets()[0].getAttribute('POSITION').getArray()].filter(Boolean), [0.5]);
  const result = await importModel(join(folder, 'hero.usdz'), join(folder, 'hero.pack'), {});
  assert.match(report('hero.usdz', result).join('\n'), /Nod/);
});

test('USD moving parts, copies and shapes', async () => {
  const { root, bounds, notes } = await usd(`def Xform "Wheel"
{
  float xformOp:rotateZ.timeSamples = { 0: 0, 24: 360 }
  uniform token[] xformOpOrder = ["xformOp:rotateZ"]
  def Cube "Box"
  {
    double size = 2
  }
}
def PointInstancer "Yard"
{
  int[] protoIndices = [0, 0]
  point3f[] positions = [(10, 0, 0), (20, 0, 0)]
  rel prototypes = </Yard/Ball>
  def Sphere "Ball"
  {
    double radius = 1
  }
}
def Xform "Mirror"
{
  double3 xformOp:scale = (-1, 1, 1)
  double3 xformOp:translate = (30, 0, 0)
  uniform token[] xformOpOrder = ["xformOp:scale", "xformOp:translate"]
  ${card()}
}
def SphereLight "Lamp"
{
}
`);
  const [clip] = root.listAnimations(), [turn] = clip.listChannels(), keys = turn.getSampler().getOutput().getArray();
  assert.ok(keys.length / 4 >= 7, 'A whole turn needs steps, or it would stand still');
  close([...keys.slice(4, 8)].map(Math.abs), [0, 0, Math.sin(Math.PI / 6), Math.cos(Math.PI / 6)]);
  close(bounds.max, [21, 1, 1], 1e-4);
  close([bounds.min[0]], [-31]);
  const card_ = root.listMeshes().find((mesh) => mesh.getName() === 'Card').listPrimitives()[0];
  const facing = [0, 1, 2].map((i) => card_.getAttribute('POSITION').getElement(card_.getIndices().getScalar(i), []));
  assert.ok((facing[1][0] - facing[0][0]) * (facing[2][1] - facing[0][1]) - (facing[1][1] - facing[0][1]) * (facing[2][0] - facing[0][0]) > 0, 'A mirrored mesh keeps its front');
  assert.ok(notes.includes('Its lights and cameras are left out.'));
});

test('a left-handed USD mesh shows its front', async () => {
  for (const more of ['', 'normal3f[] primvars:normals = [(0, 0, -1)] (interpolation = "constant")', 'uniform token subdivisionScheme = "catmullClark"']) {
    const body = card(`uniform token orientation = "leftHanded"\n  ${more}`).replace(more.includes('catmull') ? /  uniform token subdivisionScheme = "none"\n/ : /$^/, '');
    const part = (await usd(body)).root.listMeshes()[0].listPrimitives()[0], [a, b, c] = [0, 1, 2].map((i) => part.getAttribute('POSITION').getElement(part.getIndices().getScalar(i), []));
    close(part.getAttribute('NORMAL').getElement(0, []), [0, 0, -1]);
    assert.ok((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) < 0, 'The triangle turns the way its normal points');
  }
});

test('a mesh of nothing but flat triangles imports', () => {
  const flat = Float32Array.from([0, 0, 0, 0, 0, 0, 0, 1, 0]), up = Float32Array.from([0, 0, 1, 0, 0, 1, 0, 0, 1]), uvs = new Float32Array(6);
  assert.deepEqual([...generateTangents(flat, up, uvs)].slice(0, 4), [1, 0, 0, 1]);
});

test('AVIF pictures import', async (t) => {
  // Eight by eight pixels of one red.
  const avif = Buffer.from('AAAAHGZ0eXBhdmlmAAAAAG1pZjFhdmlmbWlhZgAAANZtZXRhAAAAAAAAACFoZGxyAAAAAAAAAABwaWN0AAAAAAAAAAAAAAAAAAAAACJpbG9jAAAAAERAAAEAAQAAAAAA+gABAAAAAAAAACYAAAAjaWluZgAAAAAAAQAAABVpbmZlAgAAAAABAABhdjAxAAAAAA5waXRtAAAAAAABAAAAVmlwcnAAAAA4aXBjbwAAAAxhdjFDgSACAAAAABRpc3BlAAAAAAAAAAgAAAAIAAAAEHBpeGkAAAAAAwgICAAAABZpcG1hAAAAAAAAAAEAAQOBAgMAAAAubWRhdBIACgg4CL9pAQ0GkDIYF4JjBMAAMoAAAABIVDZhrGiI9SsKf1nB', 'base64');
  assert.equal(pictureType(avif), 'image/avif');
  const dir = folder(t), files = { 'a.mtl': 'newmtl Red\nmap_Kd a.avif\n', 'a.obj': `mtllib a.mtl\n${quad}usemtl Red\nf 1/1 2/2 3/3\n`, 'a.avif': avif };
  for (const [name, data] of Object.entries(files)) writeFileSync(join(dir, name), data);
  const result = await importModel(join(dir, 'a.obj'), join(dir, 'a.pack'));
  assert.deepEqual([result.converted, result.leftOut, result.textures?.[0]?.width], [[], [], 8]);
});

test('files are found in any case and folder, and the report names what is missing', async (t) => {
  const dir = folder(t);
  mkdirSync(join(dir, 'Textures'));
  writeFileSync(join(dir, 'Textures/Bark.PNG'), png(1, 1, () => [1, 2, 3, 255]));
  assert.ok(await beside(join(dir, 'a.fbx'))('textures/bark.png'));
  assert.equal(await beside(join(dir, 'a.fbx'))('textures'), null);
  writeFileSync(join(dir, 'a.fbx'), fbx({ picture: 'other.png' }));
  const result = await importModel(join(dir, 'a.fbx'), join(dir, 'a.pack'));
  assert.ok(report('a.fbx', result).includes('a.fbx: The picture other.png is missing. Put it in the same folder as the model.'));
});

test('a file that cannot be used says what to do', async (t) => {
  const dir = folder(t), says = async (name, bytes) => {
    writeFileSync(join(dir, name), bytes);
    return importModel(join(dir, name), join(dir, 'out.pack')).then(() => 'imported', (error) => failure(name, error).join(' '));
  };
  assert.match(await says('a.fbx', fbx().subarray(0, 900)), /a\.fbx was not imported\. .+export it again/);
  assert.match(await says('a.obj', text('v 0 0 0\n')), /no mesh with triangles/);
  assert.match(await says('a.usdc', text('PXR-USDC')), /a\.usdc: It is cut off or damaged/);
  assert.match(await says('a.usda', text('#usda 1.0\ndef Mesh "A"\n{\n  point3f[] points = [(0, 0, 0)\n}\n')), /a\.usda: Line \d+ cannot be read/);
  assert.match(await says('a.usda', text('#usda 1.0\ndef Xform "A"\n{\n}\n')), /It holds no mesh with triangles/);
  assert.match(await says('a.txt', text('hello')), /format is not known/);
});

test('TGA and BMP pictures, whole and damaged', () => {
  const row = [1, 2, 3, 4, 5, 6, 0, 0], bmp = new Uint8Array(54 + 16), view = new DataView(bmp.buffer);
  bmp.set([0x42, 0x4d]);
  [[10, 54], [14, 40], [18, 2], [22, 2]].forEach(([at, value]) => view.setUint32(at, value, true));
  view.setUint16(28, 24, true);
  bmp.set([...row, ...row.map((x) => x * 10)], 54);
  assert.deepEqual([...readBmp(bmp).data.subarray(0, 8)], [30, 20, 10, 255, 60, 50, 40, 255]);
  assert.throws(() => readBmp(bmp.subarray(0, 60)), /damaged/);
  const tga = Uint8Array.from([0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 2, 0, 32, 0x28, 1, 2, 3, 4, 5, 6, 7, 8]);
  assert.deepEqual([...readTga(tga).data], [3, 2, 1, 4, 7, 6, 5, 8]);
  assert.equal(pictureType(tga, 'a.tga'), 'image/x-tga');
  assert.throws(() => readTga(tga.subarray(0, 22)), /damaged/);
});

test('an OpenEXR sky keeps its light, also as a Radiance file', async () => {
  const sky = await readSky(exr(16, 8, (x, y) => (x === 3 && y === 0 ? [Infinity, -1, NaN] : [x, y / 4, 0.125])));
  assert.deepEqual([sky.width, sky.height, sky.data.length], [16, 8, 384]);
  close([...sky.data.subarray(6, 12)], [2, 0, 0.125, 65504, 0, 0]);
  const hdr = writeHdr(sky), head = '#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n';
  assert.equal(hdr.toString('latin1', 0, head.length), head);
  assert.deepEqual([...hdr.subarray(head.length, head.length + 4)], [2, 2, 0, 16]);
  await assert.rejects(readSky(exr(16, 8, () => [1, 1, 1]).subarray(0, 300)));
  await assert.rejects(readSky(text('not a picture')), /not an OpenEXR file/);
});
