// SPDX-License-Identifier: MIT
// A level from glTF and back, without a GPU. Runs in make portable through CTest, which passes
// the C++ reader that prints what a level holds (raysynapse-level-tests --dump) as
// RAYSYNAPSE_LEVEL_DUMP. Outside CTest the test looks for it in out/portable.
//   node --test raysynapse/animation/level-tests.mjs
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { Document, NodeIO } from '@gltf-transform/core';
import { KHRLightsPunctual } from '@gltf-transform/extensions';
import { AWAY, MESH_WORDS, PAGES_WORDS, RECORD_WORDS, checksum } from '../assets/cluster-pack.mjs';
import { LevelError, decodeLevel, importLevel, levelReport, readProperties, writeLevel } from './level.mjs';
import { shotSection } from './shots.mjs';

const ROOT = resolve(import.meta.dirname, '../..');
const dumper = (() => {
  if (process.env.RAYSYNAPSE_LEVEL_DUMP) return process.env.RAYSYNAPSE_LEVEL_DUMP;
  for (const name of ['raysynapse-level-tests.exe', 'raysynapse-level-tests']) {
    const path = join(ROOT, 'out/portable/raysynapse/stage', name);
    if (existsSync(path)) return path;
  }
  return null;
})();

function folder(t) {
  const dir = mkdtempSync(join(tmpdir(), 'rs-level-'));
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  return dir;
}

// A deterministic stream of numbers, so the level is the same on every run.
function random(seed) {
  let s = seed >>> 0;
  return () => ((s = (s * 1664525 + 1013904223) >>> 0) / 2 ** 32);
}

function quaternion(axis, angle) {
  const n = Math.hypot(...axis), s = Math.sin(angle / 2) / n;
  return [axis[0] * s, axis[1] * s, axis[2] * s, Math.cos(angle / 2)];
}

// A mesh of one material from triangles given as [x, y, z] corners.
function mesh(doc, buffer, name, colour, triangles) {
  const position = new Float32Array(triangles.flat(2)), normal = new Float32Array(position.length);
  for (let i = 0; i < position.length; i += 9) {
    const a = position.subarray(i, i + 3), b = position.subarray(i + 3, i + 6), c = position.subarray(i + 6, i + 9);
    const u = [b[0] - a[0], b[1] - a[1], b[2] - a[2]], v = [c[0] - a[0], c[1] - a[1], c[2] - a[2]];
    const n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]], l = Math.hypot(...n);
    for (let k = 0; k < 3; ++k) normal.set(n.map((x) => x / l), i + k * 3);
  }
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  const material = doc.createMaterial(name + 'Paint').setBaseColorFactor([...colour, 1]).setRoughnessFactor(0.8).setMetallicFactor(0);
  return doc.createMesh(name).addPrimitive(doc.createPrimitive().setMaterial(material)
    .setAttribute('POSITION', accessor('VEC3', position)).setAttribute('NORMAL', accessor('VEC3', normal)));
}
const quad = (a, b, c, d) => [[a, b, c], [a, c, d]];
function box(doc, buffer) {
  const p = (x, y, z) => [x - 0.5, y, z - 0.5];
  return mesh(doc, buffer, 'Box', [0.6, 0.4, 0.2], [
    ...quad(p(0, 0, 1), p(1, 0, 1), p(1, 1, 1), p(0, 1, 1)), ...quad(p(1, 0, 0), p(0, 0, 0), p(0, 1, 0), p(1, 1, 0)),
    ...quad(p(0, 1, 1), p(1, 1, 1), p(1, 1, 0), p(0, 1, 0)), ...quad(p(0, 0, 0), p(1, 0, 0), p(1, 0, 1), p(0, 0, 1)),
    ...quad(p(1, 0, 1), p(1, 0, 0), p(1, 1, 0), p(1, 1, 1)), ...quad(p(0, 0, 0), p(0, 0, 1), p(0, 1, 1), p(0, 1, 0)),
  ]);
}
// Not symmetric, so a mirror image is a different shape.
function ramp(doc, buffer) {
  return mesh(doc, buffer, 'Ramp', [0.3, 0.5, 0.7], [
    ...quad([0, 0, 1], [2, 0, 1], [0, 1, 1], [0, 1, 1]).slice(0, 1), [[2, 0, 0], [0, 0, 0], [0, 1, 0]],
    ...quad([0, 1, 1], [2, 0, 1], [2, 0, 0], [0, 1, 0]), ...quad([0, 0, 0], [2, 0, 0], [2, 0, 1], [0, 0, 1]),
    ...quad([0, 0, 0], [0, 0, 1], [0, 1, 1], [0, 1, 0]),
  ]);
}
function post(doc, buffer) {
  const s = 0.15;
  return mesh(doc, buffer, 'Post', [0.8, 0.8, 0.75], [
    ...quad([-s, 0, s], [s, 0, s], [s, 2, s], [-s, 2, s]), ...quad([s, 0, -s], [-s, 0, -s], [-s, 2, -s], [s, 2, -s]),
    ...quad([s, 0, s], [s, 0, -s], [s, 2, -s], [s, 2, s]), ...quad([-s, 0, -s], [-s, 0, s], [-s, 2, s], [-s, 2, -s]),
  ]);
}

// The frozen fixture of acceptance check 1: 3 meshes, 50 placements with a mirrored one, a
// non-uniformly scaled one and a three-level hierarchy, 1 sun, 2 spots, 1 point light,
// 2 cameras and typed extras.
async function frozenLevel(file) {
  const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene('Yard');
  const next = random(17);
  const meshes = { Box: box(doc, buffer), Ramp: ramp(doc, buffer), Post: post(doc, buffer) };
  const add = (node, parent = scene) => (parent.addChild(node), node);
  let placed = 0;
  const place = (name, kind, parent, at, turn, scale) => {
    ++placed;
    return add(doc.createNode(name).setMesh(meshes[kind]).setTranslation(at).setRotation(quaternion([0, 1, 0], turn)).setScale(scale ?? [1, 1, 1]), parent);
  };
  for (let i = 0; i < 27; ++i) place(`Box.${i}`, 'Box', scene, [next() * 30 - 15, 0, next() * 30 - 15], next() * 6.28);
  place('Box.wide', 'Box', scene, [4, 0, -6], 0.4, [2, 0.5, 1.25]); // Non-uniform scale.
  for (let i = 0; i < 12; ++i) place(`Ramp.${i}`, 'Ramp', scene, [next() * 20 - 10, 0, next() * 20 - 10], next() * 6.28);
  place('Ramp.mirrored', 'Ramp', scene, [-6, 0, 5], 0.7, [-1, 1, 1]); // Mirrored.
  // Three levels: Grounds > Row > Post, each turned and moved, the row scaled.
  const grounds = add(doc.createNode('Grounds').setTranslation([3, 0.25, 2]).setRotation(quaternion([0, 1, 0], 0.5)));
  const row = add(doc.createNode('Row').setTranslation([1, 0, -2]).setRotation(quaternion([0, 1, 0.2], -0.3)).setScale([1.5, 1, 0.8]), grounds);
  for (let i = 0; i < 9; ++i) place(`Post.${i}`, 'Post', row, [i * 1.2 - 5, 0, 0.5 * Math.sin(i)], i * 0.25);
  assert.equal(placed, 50);

  const lights = doc.createExtension(KHRLightsPunctual);
  const light = (name, type, colour, intensity, options = {}) => {
    const l = lights.createLight(name).setType(type).setColor(colour).setIntensity(intensity);
    if (options.range) l.setRange(options.range);
    if (options.inner !== undefined) l.setInnerConeAngle(options.inner);
    if (options.outer !== undefined) l.setOuterConeAngle(options.outer);
    return l;
  };
  add(doc.createNode('Sun').setRotation(quaternion([1, 0.3, 0], -1.1)).setExtension('KHR_lights_punctual', light('Daylight', 'directional', [1, 0.95, 0.9], 3)));
  add(doc.createNode('Spot.gate').setTranslation([6, 4, -6]).setRotation(quaternion([1, 0, 0], -1.2))
    .setExtension('KHR_lights_punctual', light('Gate lamp', 'spot', [1, 0.9, 0.7], 500, { range: 20, inner: 0.2, outer: 0.6 })));
  // A spot with the defaults of the extension (inner 0, outer pi/4) under the scaled row.
  add(doc.createNode('Spot.row').setTranslation([0, 3, 0]).setRotation(quaternion([1, 0, 0], -1.5707963))
    .setExtension('KHR_lights_punctual', lights.createLight('Row lamp').setType('spot').setColor([0.9, 0.8, 1]).setIntensity(1200)), row);
  add(doc.createNode('Lamp').setTranslation([-2, 2.5, 1]).setExtension('KHR_lights_punctual', light('Porch', 'point', [1, 0.7, 0.4], 60)));

  add(doc.createNode('Overview').setTranslation([0, 12, 18]).setRotation(quaternion([1, 0, 0], -0.6))
    .setCamera(doc.createCamera('Wide').setType('perspective').setYFov(0.8).setAspectRatio(1.5).setZNear(0.1).setZFar(300)));
  add(doc.createNode('Plan').setTranslation([0, 30, 0]).setRotation(quaternion([1, 0, 0], -1.5707963))
    .setCamera(doc.createCamera('Map').setType('orthographic').setXMag(10).setYMag(6).setZNear(0.01).setZFar(100)));

  add(doc.createNode('Spawn').setTranslation([1, 0, 3]).setExtras({ spawn: 'player' }));
  add(doc.createNode('GateTrigger').setTranslation([6, 0, -6]).setExtras({
    trigger: 'gate', radius: 2.5, count: 3, enabled: false, tint: [0.2, 0.4, 0.6], collider: { shape: 'box', size: [1, 2, 3] }, note: null,
  }));
  await new NodeIO().registerExtensions([KHRLightsPunctual]).write(file, doc);
  return doc;
}

// The lines raysynapse-level-tests --dump prints.
function readDump(text) {
  const out = { nodes: new Map(), properties: new Map(), lights: new Map(), cameras: new Map(), sun: null };
  for (const line of text.replaceAll('\r', '').split('\n').filter(Boolean)) {
    const part = line.split('\t'), numbers = (s) => s.trim().split(' ').map(Number);
    if (line.startsWith('models ')) out.models = Number(line.slice(7));
    else if (line.startsWith('objects ')) out.objects = Number(line.slice(8));
    else if (part[0] === 'node') out.nodes.set(part[1], { model: Number(part[3]), light: Number(part[4]), camera: Number(part[5]), world: numbers(part[6]) });
    else if (part[0] === 'property') out.properties.set(`${part[1]}/${part[2]}`, { type: part[3], value: part[3] === 'numbers' ? numbers(part[4]) : part[3] === 'number' ? Number(part[4]) : part[3] === 'flag' ? part[4] === 'true' : part[4] });
    else if (part[0] === 'light') out.lights.set(part[1], { intensity: numbers(part[2]), position: numbers(part[3]), direction: numbers(part[4]), range: Number(part[5]), inner: Number(part[6]), outer: Number(part[7]) });
    else if (part[0] === 'sun') out.sun = { light: numbers(part[1]), toward: numbers(part[2]) };
    else if (part[0] === 'camera') out.cameras.set(part[1], { name: part[2], type: part[3], yfov: Number(part[4]), aspect: Number(part[5]), znear: Number(part[6]), zfar: Number(part[7]), xmag: Number(part[8]), ymag: Number(part[9]), valid: part[10] === 'valid' });
  }
  return out;
}

const axis = (m, v) => {
  const r = [0, 1, 2].map((i) => m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2]), l = Math.hypot(...r);
  return r.map((x) => x / l);
};

// Every way a dump can differ from the glTF document, by the KHR_lights_punctual formulas:
// point and spot intensity is candela times colour, a directional light is lux times colour,
// lights shine along -Z of their node, cameras look along -Z.
function compare(doc, dump) {
  const wrong = [], root = doc.getRoot(), json = (n) => n;
  const close = (a, b, tolerance, what) => {
    if (a.length !== b.length || a.some((x, i) => !(Math.abs(x - b[i]) <= tolerance))) wrong.push(`${what}: ${a} against ${b}`);
  };
  const relative = (a, b, share, what) => {
    if (a.some((x, i) => !(Math.abs(x - b[i]) <= share * Math.abs(b[i]) + 1e-9))) wrong.push(`${what}: ${a} against ${b}`);
  };
  if (dump.models !== 3) wrong.push(`models: ${dump.models}`);
  if (dump.objects !== 50) wrong.push(`objects: ${dump.objects}`);
  for (const node of root.listNodes()) {
    const seen = dump.nodes.get(node.getName());
    if (!seen) {
      wrong.push(`node ${node.getName()} is missing`);
      continue;
    }
    close(seen.world, node.getWorldMatrix(), 1e-5, `world transform of ${node.getName()}`);
    if (!!node.getMesh() !== seen.model >= 0) wrong.push(`${node.getName()}: mesh`);
    const light = node.getExtension('KHR_lights_punctual');
    if (light) {
      const world = node.getWorldMatrix(), colour = light.getColor(), intensity = light.getIntensity();
      const expected = colour.map((c) => c * intensity);
      if (light.getType() === 'directional') {
        if (!dump.sun) wrong.push('the sun is missing');
        else {
          relative(dump.sun.light, expected, 0.01, `lux of ${node.getName()}`);
          close(dump.sun.toward, axis(world, [0, 0, 1]), 1e-5, `direction of ${node.getName()}`);
        }
      } else {
        const seenLight = dump.lights.get(node.getName());
        if (!seenLight) {
          wrong.push(`light ${node.getName()} is missing`);
          continue;
        }
        relative(seenLight.intensity, expected, 0.01, `candela of ${node.getName()}`);
        close(seenLight.position, world.slice(12, 15), 1e-5, `position of ${node.getName()}`);
        close(seenLight.direction, axis(world, [0, 0, -1]), 1e-5, `direction of ${node.getName()}`);
        close([seenLight.range], [light.getRange() ?? 0], 1e-6, `range of ${node.getName()}`);
        const spot = light.getType() === 'spot';
        close([seenLight.inner, seenLight.outer], spot ? [light.getInnerConeAngle(), light.getOuterConeAngle()] : [0, 0], 1e-6, `cone of ${node.getName()}`);
      }
    }
    const camera = node.getCamera();
    if (camera) {
      const seenCamera = dump.cameras.get(node.getName());
      if (!seenCamera) wrong.push(`camera ${node.getName()} is missing`);
      else {
        if (seenCamera.name !== camera.getName() || seenCamera.type !== camera.getType() || !seenCamera.valid) wrong.push(`camera ${node.getName()}`);
        const want = camera.getType() === 'perspective'
          ? [camera.getYFov(), camera.getAspectRatio() ?? 0, camera.getZNear(), camera.getZFar() ?? 0, 0, 0]
          : [0, 0, camera.getZNear(), camera.getZFar(), camera.getXMag(), camera.getYMag()];
        close([seenCamera.yfov, seenCamera.aspect, seenCamera.znear, seenCamera.zfar, seenCamera.xmag, seenCamera.ymag], want, 1e-6, `lens of ${node.getName()}`);
      }
    }
    const extras = json(node.getExtras());
    const flat = readProperties(extras).kept;
    for (const p of flat) {
      const seenProperty = dump.properties.get(`${node.getName()}/${p.key}`);
      if (!seenProperty || seenProperty.type !== p.type || JSON.stringify(seenProperty.value) !== JSON.stringify(p.value))
        wrong.push(`property ${p.key} of ${node.getName()}: ${JSON.stringify(seenProperty)} against ${JSON.stringify(p)}`);
    }
  }
  const expectedProperties = root.listNodes().reduce((sum, node) => sum + readProperties(node.getExtras()).kept.length, 0);
  if (dump.properties.size !== expectedProperties) wrong.push(`${dump.properties.size} properties instead of ${expectedProperties}`);
  return wrong;
}

test('acceptance 1: a glTF scene round trips through the level file and the C++ reader', async (t) => {
  if (!dumper) return t.skip('Build raysynapse-level-tests first: make portable, which runs this test through CTest');
  assert.ok(existsSync(dumper), `RAYSYNAPSE_LEVEL_DUMP names ${dumper}, which does not exist`);
  const dir = folder(t), glb = join(dir, 'yard.glb'), out = join(dir, 'yard.level');
  const doc = await frozenLevel(glb);
  const result = await importLevel(glb, out);
  assert.deepEqual(result.models.map((m) => [m.name, m.placements, m.mirrored]), [['Box', 28, 0], ['Ramp', 13, 1], ['Post', 9, 0]]);
  assert.equal(result.lights.length, 4);
  assert.equal(result.cameras.length, 2);
  // The property that cannot be kept is named, not dropped.
  assert.ok(result.skipped.some((line) => line.includes('"GateTrigger"') && line.includes('"note"')), result.skipped.join('\n'));
  const text = levelReport('levels/yard.glb', result);
  assert.match(text[0], /3 models, 50 placements, 4 lights, 2 cameras/);
  assert.ok(text.some((line) => line.includes('Ramp: 13 placements (1 mirrored)')));
  const dump = readDump(execFileSync(dumper, ['--dump', out], { encoding: 'utf8' }));
  assert.deepEqual(compare(doc, dump), []);

  // Controls: the comparison catches a dropped mirror, lights in the wrong unit and a retyped property.
  const unmirrored = structuredClone(dump);
  unmirrored.nodes = new Map([...dump.nodes].map(([k, v]) => [k, k === 'Ramp.mirrored' ? { ...v, world: v.world.map((x, i) => (i < 3 ? -x : x)) } : v]));
  assert.ok(compare(doc, unmirrored).some((line) => line.includes('Ramp.mirrored')), 'A lost mirror must be caught');
  const watts = structuredClone(dump);
  watts.lights = new Map([...dump.lights].map(([k, v]) => [k, { ...v, intensity: v.intensity.map((x) => x * 1.02) }]));
  assert.ok(compare(doc, watts).some((line) => line.startsWith('candela of')), 'A light 2% off must be caught');
  const retyped = structuredClone(dump);
  retyped.properties.set('GateTrigger/count', { type: 'text', value: '3' });
  assert.ok(compare(doc, retyped).some((line) => line.includes('count')), 'A retyped property must be caught');
  const lost = structuredClone(dump);
  lost.models = 50;
  assert.ok(compare(doc, lost).some((line) => line.startsWith('models')), 'Fifty loads instead of three must be caught');
});

// A .glb whose JSON was changed after writing, for files gltf-transform would not write.
async function patched(file, doc, change) {
  const bytes = Buffer.from(await new NodeIO().registerExtensions([KHRLightsPunctual]).writeBinary(doc));
  const length = bytes.readUInt32LE(12), json = JSON.parse(bytes.toString('utf8', 20, 20 + length));
  change(json);
  let text = JSON.stringify(json);
  while (Buffer.byteLength(text) % 4) text += ' ';
  const head = Buffer.alloc(20), body = Buffer.from(text), rest = bytes.subarray(20 + length);
  head.write('glTF', 0, 'ascii');
  head.writeUInt32LE(2, 4);
  head.writeUInt32LE(20 + body.length + rest.length, 8);
  head.writeUInt32LE(body.length, 12);
  head.writeUInt32LE(0x4e4f534a, 16);
  writeFileSync(file, Buffer.concat([head, body, rest]));
}
function small() {
  const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene('Small');
  const shape = box(doc, buffer);
  scene.addChild(doc.createNode('Crate').setMesh(shape));
  scene.addChild(doc.createNode('Crate.001').setMesh(shape).setTranslation([2, 0, 0]));
  const lamp = doc.createExtension(KHRLightsPunctual).createLight('Spot').setType('spot').setIntensity(100).setInnerConeAngle(0.2).setOuterConeAngle(0.5);
  scene.addChild(doc.createNode('Lamp').setTranslation([0, 3, 0]).setExtension('KHR_lights_punctual', lamp));
  return doc;
}
async function refusal(file, reason, needle) {
  const error = await importLevel(file, file + '.level').then(() => null, (e) => e);
  assert.ok(error instanceof LevelError, `Expected a LevelError, got ${error}`);
  assert.equal(error.reason, reason, error.message);
  assert.match(error.message, needle);
  assert.ok(!existsSync(file + '.level'), 'A refused level writes nothing');
}

test('acceptance 3: a required unknown extension, a skinned mesh, an invalid spot cone and a missing mesh stop by name', async (t) => {
  const dir = folder(t), good = join(dir, 'good.glb');
  await patched(good, small(), () => {});
  const fine = await importLevel(good, join(dir, 'good.level'));
  assert.equal(fine.models.length, 1, 'Control: the unchanged file imports');
  assert.equal(fine.models[0].placements, 2);

  const required = join(dir, 'required.glb');
  await patched(required, small(), (json) => {
    json.extensionsUsed = [...(json.extensionsUsed ?? []), 'VENDOR_level_magic'];
    json.extensionsRequired = ['VENDOR_level_magic'];
  });
  await refusal(required, 'extension', /VENDOR_level_magic/);

  const skinned = join(dir, 'skinned.glb');
  {
    const doc = small(), joint = doc.createNode('Bone');
    doc.getRoot().listScenes()[0].addChild(joint);
    const skin = doc.createSkin('Rig').addJoint(joint);
    doc.getRoot().listNodes().find((node) => node.getName() === 'Crate.001').setSkin(skin);
    await patched(skinned, doc, () => {});
  }
  await refusal(skinned, 'skinned', /"Crate\.001" is a skinned mesh/);

  const cone = join(dir, 'cone.glb');
  await patched(cone, small(), (json) => { json.extensions.KHR_lights_punctual.lights[0].spot = { innerConeAngle: 0.7, outerConeAngle: 0.5 }; });
  await refusal(cone, 'spotCone', /spot "Spot" has an inner cone of 0\.7 and an outer cone of 0\.5/);
  const wide = join(dir, 'wide.glb');
  await patched(wide, small(), (json) => { json.extensions.KHR_lights_punctual.lights[0].spot = { outerConeAngle: 2 }; });
  await refusal(wide, 'spotCone', /outer cone of 2 radians/);

  const missing = join(dir, 'missing.glb');
  await patched(missing, small(), (json) => { json.nodes[1].mesh = 9; });
  await refusal(missing, 'missing', /"Crate\.001" uses mesh 9, which the file does not have/);
});

// Meshes of one stone material: the image is in the file and on the stage once, whatever the count.
async function stones(file, meshes, side = 64) {
  const { PNG } = (await import('pngjs')).default;
  const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene('Stones'), next = random(7);
  const image = (seed) => {
    const png = new PNG({ width: side, height: side });
    for (let i = 0; i < png.data.length; ++i) png.data[i] = i % 4 === 3 ? 255 : (next() * 255 + seed) & 255;
    return new Uint8Array(PNG.sync.write(png));
  };
  const texture = (name, seed) => doc.createTexture(name).setImage(image(seed)).setMimeType('image/png');
  const material = doc.createMaterial('Stone').setBaseColorTexture(texture('StoneColour', 1)).setNormalTexture(texture('StoneNormal', 2));
  for (let i = 0; i < meshes; ++i) {
    const at = (type, array) => doc.createAccessor().setType(type).setArray(new Float32Array(array)).setBuffer(buffer);
    const shape = doc.createMesh(`Block${i}`).addPrimitive(doc.createPrimitive().setMaterial(material)
      .setAttribute('POSITION', at('VEC3', [0, 0, 0, 1 + i, 0, 0, 0, 1, 0])).setAttribute('NORMAL', at('VEC3', [0, 0, 1, 0, 0, 1, 0, 0, 1]))
      .setAttribute('TEXCOORD_0', at('VEC2', [0, 0, 1, 0, 0, 1])));
    scene.addChild(doc.createNode(`Block${i}`).setMesh(shape));
  }
  await new NodeIO().write(file, doc);
}

test('textures that meshes share are stored once', async (t) => {
  const dir = folder(t), sizes = [];
  let full = 0;
  for (const meshes of [1, 8]) {
    const glb = join(dir, `${meshes}.glb`), out = join(dir, `${meshes}.level`);
    await stones(glb, meshes);
    const result = await importLevel(glb, out), level = decodeLevel(readFileSync(out), out);
    sizes.push(result.bytes);
    assert.deepEqual(result.textures.map((x) => x.name), ['StoneColour', 'StoneNormal']);
    assert.deepEqual([level.requiredFeatures, level.textures.length, level.models.length], [1, 2, meshes]);
    for (const model of level.models) assert.deepEqual(model.textures, [0, 1]);
    full = result.textures.reduce((sum, x) => sum + x.bytes, 0);
    assert.ok(result.bytes > full, 'The images are in the file at full size');
    assert.match(levelReport('levels/x.glb', result).join('\n'), /2 textures, 0\.0 MiB/);
    assert.deepEqual(writeLevel(level, { toolRevision: level.toolRevision }), readFileSync(out));
    if (dumper) {
      const dump = execFileSync(dumper, ['--dump', out], { encoding: 'utf8' });
      assert.match(dump, new RegExp(`^models ${meshes}\r?$`, 'm'));
      assert.match(dump, new RegExp(`^textureBytes ${full}\r?$`, 'm'), 'The stage holds each image once');
    }
  }
  assert.ok(sizes[1] - sizes[0] < full / 2, `Seven more meshes add ${sizes[1] - sizes[0]} bytes, less than one copy of the ${full} bytes of images`);

  const bytes = readFileSync(join(dir, '8.level')), level = decodeLevel(bytes);
  assert.throws(() => decodeLevel(bytes.subarray(0, bytes.length - 4000), 'x.level'), LevelError);
  const outside = structuredClone(level.models.map(({ name, textures }) => ({ name, textures })));
  outside[3].textures[0] = 9;
  assert.throws(() => writeLevel({ ...level, models: level.models.map((m, i) => ({ ...m, textures: outside[i].textures })) }), /uses a texture the level does not have/);
  const square = { ...level, textures: level.textures.map((x, i) => (i ? x : { ...x, width: 65 })) };
  assert.throws(() => decodeLevel(writeLevel(square), 'x.level'), /StoneColour has an invalid size, format or byte count/);
  if (dumper) {
    writeFileSync(join(dir, 'bad.level'), writeLevel(square));
    const run = () => execFileSync(dumper, ['--dump', join(dir, 'bad.level')], { encoding: 'utf8', stdio: 'pipe' });
    assert.throws(run, (e) => /StoneColour has an invalid size, format or byte count/.test(e.stderr));
  }
});

test('a level takes the texture setting of models', async (t) => {
  const { basisTestSkipReason } = await import('../assets/basis.mjs');
  const skip = basisTestSkipReason('encoder');
  if (skip) return t.skip(skip);
  const dir = folder(t), glb = join(dir, 'a.glb'), out = join(dir, 'a.level');
  await stones(glb, 2);
  const fast = await importLevel(glb, out, { textures: 'fast' }), small = await importLevel(glb, out, { textures: 'compressed' });
  assert.deepEqual(small.textures.map((x) => x.format), [10, 9], 'sRGB colour and linear normals, compressed');
  assert.ok(small.textures[0].bytes < fast.textures[0].bytes / 3.5);
  await assert.rejects(importLevel(glb, out, { textures: 'tiny' }), /tiny/);
});

test('the models of a level that streams share one file', async (t) => {
  const dir = folder(t), glb = join(dir, 'a.glb'), out = join(dir, 'a.level'), doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene();
  // Two hills with 20,000 triangles each and a plate with two.
  for (const [k, n] of [[1, 100], [2, 1], [3, 100]]) {
    const at = (x, z) => [x / n, .1 * Math.sin(k * 9 * x / n) * Math.cos(7 * z / n), z / n], sheet = [];
    for (let x = 0; x < n; ++x) for (let z = 0; z < n; ++z) sheet.push(...quad(at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x + 1, z)));
    scene.addChild(doc.createNode(`N${k}`).setMesh(mesh(doc, buffer, `M${k}`, [1, 1, 1], sheet)));
  }
  await new NodeIO().write(glb, doc);
  const whole = await importLevel(glb, out), usual = readFileSync(out);
  assert.equal(whole.pages, undefined);
  const result = await importLevel(glb, out, { stream: true }), file = readFileSync(out + '.pages');
  assert.deepEqual(result.pages, { file: out + '.pages', bytes: file.length });
  assert.match(levelReport('a.glb', result).join('\n'), /MiB of its detail load while the game plays, from a\.level\.pages/);
  assert.equal(Number(file.readBigUInt64LE(8)) * 4, file.length);
  assert(readFileSync(out).length < usual.length / 2);
  let next = PAGES_WORDS, streams = 0;
  for (const { pack } of decodeLevel(readFileSync(out), 'a.level').models) {
    const chunk = Buffer.from(pack), tag = chunk.lastIndexOf('CLUS');
    if (tag < 0) continue;
    assert.equal(chunk.readUInt32LE(tag + 4), 2);
    const words = new Uint32Array(chunk.buffer.slice(chunk.byteOffset + tag + 16, chunk.byteOffset + tag + 16 + chunk.readUInt32LE(tag + 12)));
    let o = 1 + words[0];
    o += 1 + words[o] * MESH_WORDS;
    o += 1 + words[o] * RECORD_WORDS;
    const count = words[o++], sizes = words.subarray(o, o += count);
    assert.equal(words[o] + words[o + 1] * 2 ** 32, next, 'One model after the other');
    const sums = words.subarray(o + 2, o + 2 + count);
    sizes.forEach((size, i) => {
      if (!(size & AWAY)) return;
      const length = size & ~AWAY, page = new Uint32Array(file.buffer.slice(file.byteOffset + 4 * next, file.byteOffset + 4 * (next += length)));
      assert.equal(checksum(page), sums[i]);
    });
    ++streams;
  }
  assert(streams === 2 && next * 4 === file.length);
  // A level that cannot be imported leaves what is there.
  const before = readdirSync(dir).sort();
  writeFileSync(glb, 'nothing');
  await assert.rejects(importLevel(glb, out, { stream: true }));
  assert.deepEqual(readdirSync(dir).sort(), before);
  assert.deepEqual(readFileSync(out + '.pages'), file);
});

test('the images of a level that streams leave their large levels in its file once', async (t) => {
  const dir = folder(t), glb = join(dir, 'a.glb'), out = join(dir, 'a.level');
  await stones(glb, 3, 512);
  const whole = await importLevel(glb, out), split = await importLevel(glb, out, { stream: true }), bytes = readFileSync(out);
  assert.equal(split.pages.bytes, 4 * PAGES_WORDS + 2 * 4 * (512 ** 2 + 256 ** 2), 'Two images for three models');
  assert.deepEqual(split.textures, whole.textures, 'The report names whole images');
  const level = decodeLevel(bytes, out);
  assert.deepEqual(level.textures.map((x) => [x.width, x.height, x.mips.length]), [[128, 128, 8], [128, 128, 8]]);
  assert.deepEqual(level.extensions.map(({ tag, version, flags }) => [tag, version, flags]), [['MIPS', 1, 1]]);
  assert.deepEqual(writeLevel(level, { toolRevision: level.toolRevision }), bytes);
  if (dumper) {
    assert.throws(() => execFileSync(dumper, ['--dump', out], { encoding: 'utf8', stdio: 'pipe' }), (e) => /openPages\(\)/.test(e.stderr), 'A reader without the file says so');
  }
});

test('only the length of a level file limits its records', () => {
  const name = 'n'.repeat(300), still = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
  const { kept, skipped } = readProperties({ [name]: 't'.repeat(5000), list: Array.from({ length: 20 }, (_, i) => i), ...Object.fromEntries(Array.from({ length: 300 }, (_, i) => [`p${i}`, i])) });
  assert.deepEqual([kept.length, skipped], [302, []]);
  const level = {
    name, models: [], lights: [],
    cameras: Array.from({ length: 4097 }, () => ({ name, type: 'perspective', yfov: 1, znear: 0.5 })),
    nodes: [{ name, parent: -1, local: still, world: still, model: -1, light: -1, camera: 4096, properties: kept }],
  };
  const back = decodeLevel(writeLevel(level), 'large.level');
  assert.deepEqual([back.cameras.length, back.nodes[0].camera, back.nodes[0].name], [4097, 4096, name]);
  assert.deepEqual(back.nodes[0].properties, kept);
});

test('the level file refuses newer versions, unknown features and damage by name, and round trips exactly', () => {
  const level = {
    name: 'Tiny', models: [{ name: 'M', pack: Buffer.from('SCENE002 not read here') }],
    lights: [{ name: 'L', type: 'spot', colour: [1, 1, 1], intensity: 5, range: 0, inner: 0.1, outer: 0.4 }],
    cameras: [{ name: 'C', type: 'orthographic', yfov: 0, aspect: 0, znear: 0.1, zfar: 10, xmag: 2, ymag: 1 }],
    nodes: [{ name: 'N', parent: -1, local: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1], world: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1], model: 0, light: 0, camera: 0,
      properties: [{ key: 'a', type: 'flag', value: true }, { key: 'b', type: 'number', value: 0.1 }, { key: 'c', type: 'text', value: 'x' }, { key: 'd', type: 'numbers', value: [1, 2] }] }],
  };
  const bytes = writeLevel(level), back = decodeLevel(bytes, 'tiny.level');
  assert.equal(back.toolRevision.length > 0, true);
  assert.deepEqual(back.nodes[0].properties, level.nodes[0].properties);
  assert.deepEqual(writeLevel({ ...back, models: back.models.map((m) => ({ ...m, pack: Buffer.from(m.pack) })) }, { toolRevision: back.toolRevision }), bytes);
  const change = (at, value) => {
    const copy = Buffer.from(bytes);
    copy.writeUInt32LE(value, at);
    return copy;
  };
  const newer = Buffer.from(bytes);
  newer.write('LEVEL002', 0, 'latin1');
  assert.throws(() => decodeLevel(newer, 'tiny.level'), /tiny\.level: level file v2 is not supported \(reader supports v1\.\.v1\)/);
  assert.throws(() => decodeLevel(change(12, 8), 'tiny.level'), /unsupported feature bits 0x00000008/);
  assert.throws(() => decodeLevel(change(16, 1), 'tiny.level'), /headerFlags 0x00000001/);
  for (let n = 0; n < bytes.length; ++n) assert.throws(() => decodeLevel(bytes.subarray(0, n), 'tiny.level'), LevelError, `truncated at ${n}`);
  const models = 24 + bytes.readUInt32LE(20) + 4 + 4; // After the header, the tool revision and the name.
  assert.equal(bytes.readUInt32LE(models), 1);
  for (const place of [20, models - 8, models, models + 4, models + 9])
    for (const value of [0xffffffff, 0x7fffffff]) assert.throws(() => decodeLevel(change(place, value), 'tiny.level'), /truncated/, `the count at ${place}`);
  assert.throws(() => decodeLevel(Buffer.concat([bytes, Buffer.alloc(1)]), 'tiny.level'), /bytes after its last section/);
});

// A .glb of cameras from plain numbers. moves lists { target, times, values, mode, name } in the terms of glTF.
function writeCameras(file, { nodes, cameras, moves }) {
  const chunks = [], accessors = [], bufferViews = [];
  let size = 0;
  const accessor = (rows, type) => {
    const bytes = Buffer.from(new Float32Array(rows.flat()).buffer);
    bufferViews.push({ buffer: 0, byteOffset: size, byteLength: bytes.length });
    chunks.push(bytes);
    size += bytes.length;
    const flat = type === 'SCALAR' ? { min: [Math.min(...rows.flat())], max: [Math.max(...rows.flat())] } : {};
    return accessors.push({ bufferView: bufferViews.length - 1, componentType: 5126, count: rows.length, type, ...flat }) - 1;
  };
  const animations = moves.map(({ target, times, values, mode = 'LINEAR', name }) => ({
    name, channels: [{ sampler: 0, target }],
    samplers: [{ input: accessor(times.map((t) => [t]), 'SCALAR'), output: accessor(values, { 1: 'SCALAR', 3: 'VEC3', 4: 'VEC4' }[values[0].length]), interpolation: mode }],
  }));
  const inside = new Set(nodes.flatMap((n) => n.children ?? []));
  const json = JSON.stringify({ asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: nodes.map((_, i) => i).filter((i) => !inside.has(i)) }], nodes, cameras, animations, accessors, bufferViews,
    buffers: [{ byteLength: size }], extensionsUsed: ['KHR_animation_pointer'] });
  const text = Buffer.from(json.padEnd(Math.ceil(Buffer.byteLength(json) / 4) * 4)), head = Buffer.alloc(20), next = Buffer.alloc(8);
  for (const [at, v] of [0x46546c67, 2, 28 + text.length + size, text.length, 0x4e4f534a].entries()) head.writeUInt32LE(v, at * 4);
  next.writeUInt32LE(size, 0), next.writeUInt32LE(0x004e4942, 4);
  writeFileSync(file, Buffer.concat([head, text, next, ...chunks]));
}
const rotate = ([x, y, z, w], v) => {
  const c = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]], t = c([x, y, z], v).map((k) => 2 * k), u = c([x, y, z], t);
  return v.map((k, i) => k + w * t[i] + u[i]);
};
const times = (a, b) => [ // The quaternion a after b.
  a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]];

test('cameras that move become film shots that follow the file between its keys', async (t) => {
  if (!dumper) return t.skip('Build raysynapse-level-tests first: make portable, which runs this test through CTest');
  const dir = folder(t), file = join(dir, 'film.glb'), out = join(dir, 'film.level');
  const wide = { type: 'perspective', perspective: { yfov: 0.6, aspectRatio: 16 / 9, znear: 0.1, zfar: 100 } };
  const tall = { type: 'perspective', perspective: { yfov: 1.1, aspectRatio: 9 / 16, znear: 0.1 } };
  const every = (from, to, step = 1 / 24) => Array.from({ length: Math.round((to - from) / step) + 1 }, (_, i) => from + i * step);
  // The truth: where each camera is and how it is turned, at a time of the timeline.
  const arrive = (s) => ({ eye: [4 * Math.cos(s), 1.5 + 0.3 * s, 4 * Math.sin(s)], turn: times(quaternion([0, 1, 0], 0.4 - 0.5 * s), times(quaternion([1, 0, 0], -0.3 * Math.sin(s)), quaternion([0, 0, 1], 0.2 * s))) });
  const face = (s) => [0.5 * s, 1, -3];
  const seat = { eye: [0, 1.2, 3], turn: quaternion([1, 0, 0], -0.2) };
  const cart = (s) => quaternion([0, 1, 0], 2.9 * Math.min(1, Math.max(0, (s - 3) / 2))); // Two keys, 166 degrees apart.
  const ride = (s) => ({ eye: rotate(cart(s), seat.eye).map((x, i) => x + [2, 0, 0][i]), turn: times(cart(s), seat.turn) });
  const down = (s) => ({ eye: [s, 9, 0], turn: times(quaternion([0, 1, 0], 0.5), quaternion([1, 0, 0], -Math.PI / 2)) });
  const zoom = (s) => 0.6 - 0.2 * (s - 6);
  const still = { eye: [1, 2, 3], turn: quaternion([0, 1, 0], 1) };
  const frames = every(1, 3), pointer = { path: 'pointer', extensions: { KHR_animation_pointer: { pointer: '/cameras/2/perspective/yfov' } } };
  const at = ({ eye, turn }) => ({ translation: eye, rotation: turn });
  writeCameras(file, {
    cameras: [wide, tall, wide, { type: 'orthographic', orthographic: { xmag: 4, ymag: 3, znear: 0.1, zfar: 50 } }],
    nodes: [
      { name: 'Zoom', camera: 2, ...at(still) },
      { name: 'Ride', camera: 1, ...at(seat) },
      { name: 'Cart', translation: [2, 0, 0], children: [1] },
      { name: 'Arrive', camera: 0, ...at(arrive(1)), extras: { stop: 2.8, focus: { name: 'Face', type: 'Object' }, handheld: 0.5 } },
      { name: 'Face', translation: face(1) },
      { name: 'Down', camera: 0, ...at(down(8)) },
      { name: 'Hold', camera: 0, ...at(still), extras: { seconds: 2, stop: 4, focus: 6 } },
      { name: 'Still', camera: 0, ...at(still) },
      { name: 'Map', camera: 3 },
    ],
    moves: [
      { name: 'ArriveAction', target: { node: 3, path: 'translation' }, times: frames, values: frames.map((s) => arrive(s).eye) },
      { name: 'ArriveAction', target: { node: 3, path: 'rotation' }, times: frames, values: frames.map((s) => arrive(s).turn) },
      { name: 'FaceAction', target: { node: 4, path: 'translation' }, times: [0, 10], values: [face(0), face(10)] },
      { name: 'CartAction', target: { node: 2, path: 'rotation' }, times: [3, 5], values: [cart(3), cart(5)] },
      { name: 'ZoomAction', target: pointer, times: [6, 7], values: [[zoom(6)], [zoom(7)]] },
      { name: 'DownAction', target: { node: 5, path: 'translation' }, times: [8, 9], values: [down(8).eye, down(9).eye] },
      { name: 'StillAction', target: { node: 7, path: 'translation' }, times: [0, 1], values: [still.eye, still.eye] }, // Kept by an exporter and still.
      { name: 'MapAction', target: { node: 8, path: 'translation' }, times: [0, 1], values: [[0, 9, 0], [5, 9, 0]] },
    ],
  });
  const result = await importLevel(file, out);
  const level = decodeLevel(readFileSync(out), out);
  assert.deepEqual(level.shots.map((s) => s.name), ['Hold', 'Arrive', 'Ride', 'Zoom', 'Down'], 'In the order they begin');
  assert.equal(level.skippedOptionalExtensions, 0);
  assert.deepEqual(result.notes, ['Animated objects stand where they are in the file: "Map" (MapAction). Export moving things as models and animate them from your game.',
    '"Map" moves and is orthographic. A film shot needs a perspective camera, so it stands still.']);
  const report = levelReport('levels/film.glb', result).join('\n');
  assert.match(report, /shot "Arrive": 2\.0 s, 34\.4° high, f\/2\.8, sharp on "Face"\n/);
  assert.match(report, /shot "Zoom": 1\.0 s, 34\.4° to 22\.9° high\n/);
  assert.match(report, /shot "Hold": 2\.0 s, 34\.4° high, f\/4, sharp at 6 m\n/);
  assert(!result.leftOut.length, String(result.leftOut));

  const truth = {
    Hold: { start: 0, at: () => still, fov: () => 0.6, stop: 4, frame: 16 / 9, seconds: 2 }, Arrive: { start: 1, at: arrive, fov: () => 0.6, stop: 2.8, frame: 16 / 9, seconds: 0 },
    Ride: { start: 3, at: ride, fov: () => 1.1, stop: 0, frame: 9 / 16, seconds: 0 }, Zoom: { start: 6, at: () => still, fov: zoom, stop: 0, frame: 16 / 9, seconds: 0 },
    Down: { start: 8, at: down, fov: () => 0.6, stop: 0, frame: 16 / 9, seconds: 0 },
  };
  const lines = execFileSync(dumper, ['--dump', out], { encoding: 'utf8', maxBuffer: 1 << 26 }).replaceAll('\r', '').split('\n').map((line) => line.split('\t'));
  const list = (s) => s.split(' ').map(Number), apart = (a, b) => Math.hypot(...a.map((x, i) => x - b[i]));
  for (const [, name, node, seconds, handheld, frame] of lines.filter(([kind]) => kind === 'shot')) {
    assert.equal(node, name);
    assert.equal(Number(seconds), truth[name].seconds);
    assert.equal(Number(handheld), name === 'Arrive' ? 0.5 : 0);
    assert(Math.abs(Number(frame) - truth[name].frame) < 1e-6, 'The window opens up until the picture of the file fits');
  }
  const worst = {};
  for (const [, name, time, eye, forward, up, fov, focus, stop] of lines.filter(([kind]) => kind === 'moment')) {
    const want = truth[name], s = want.start + Number(time), { eye: e, turn } = want.at(s), f = rotate(turn, [0, 0, -1]);
    const w = (worst[name] ??= { eye: 0, turn: 0, fov: 0, focus: 0, count: 0 });
    w.eye = Math.max(w.eye, apart(list(eye), e));
    w.turn = Math.max(w.turn, apart(list(forward), f), apart(list(up), rotate(turn, [0, 1, 0])));
    w.fov = Math.max(w.fov, Math.abs(Number(fov) - want.fov(s)));
    if (name === 'Arrive') w.focus = Math.max(w.focus, Math.abs(Number(focus) - face(s).reduce((sum, x, i) => sum + (x - e[i]) * f[i], 0)));
    if (name === 'Hold') w.focus = Math.max(w.focus, Math.abs(Number(focus) - 6));
    assert(Math.abs(Number(stop) - want.stop) < 1e-3);
    ++w.count;
  }
  t.diagnostic(JSON.stringify(worst));
  for (const [name, w] of Object.entries(worst)) {
    assert.equal(w.count, 201);
    assert(w.eye < 0.001, `${name} is ${w.eye} m from its place`); // A millimetre.
    assert(w.turn < 0.0015, `${name} is turned by ${w.turn} rad`); // A pixel of a 4K picture is 0.0005 at most lenses.
    assert(w.fov < 0.0005 && w.focus < 0.005, `${name} has a lens off by ${w.fov} rad and a focus by ${w.focus} m`);
  }
});

test('a camera that cannot be followed says why, and a damaged shot is refused', async (t) => {
  const dir = folder(t), file = join(dir, 'odd.glb'), out = join(dir, 'odd.level');
  const cameras = [{ type: 'perspective', perspective: { yfov: 0.6, znear: 0.1 } }], move = (node, values = [[0, 0, 0], [1, 0, 0]], more = {}) => ({ name: 'Move', target: { node, path: 'translation' }, times: [0, 1], values, ...more });
  writeCameras(file, {
    cameras,
    nodes: [{ name: 'Lost', camera: 0, extras: { stop: 2, focus: 'Nobody' } }, { name: 'Wrong', camera: 0, extras: { stop: 'wide', seconds: -1 } }, { name: 'Twice', camera: 0 },
      { name: 'Jump', camera: 0 }, { name: 'Over', camera: 0 }, { name: 'Past', camera: 0, extras: { focus: 'Lost' } }],
    moves: [move(0), move(1), move(2), move(2, [[5, 0, 0], [6, 0, 0]]), move(3, undefined, { mode: 'STEP' }), move(5, [[0, 0, -9], [1, 0, -9]]),
      { name: 'Turn', target: { node: 4, path: 'rotation' }, times: [0, 1], values: [quaternion([1, 0, 0], 1), quaternion([1, 0, 0], 2)] }],
  });
  const { notes } = await importLevel(file, out);
  for (const wanted of ['"Lost" focuses on "Nobody", which the file does not have.', '"Lost" has a stop and no focus, so it is sharp at 10 m. Add the custom property "focus".',
    '"Wrong": "seconds" is -1. Set it to its length in seconds.', '"Wrong": "stop" is "wide". Set it to an f-number such as 2.8.', '"Twice" is moved by more than one animation. The first one plays.',
    '"Jump" jumps from key to key. Use one camera for each shot, and the film cuts between them.', '"Past" focuses on "Lost", which is behind it for a time.'])
    assert(notes.includes(wanted), `${wanted}\nin ${notes.join('\n')}`);
  assert(notes.some((note) => /^"Over" turns past straight up or down at 0\.[5-6] s/.test(note)), notes.join('\n'));

  // As a baked scene comes: both cameras have keys for the whole timeline, and properties say where to cut.
  const path = (s) => [Math.sin(s), 1, s], all = Array.from({ length: 241 }, (_, i) => i / 24);
  const bake = (one = {}, two = {}) => writeCameras(file, { cameras, nodes: [{ name: 'One', camera: 0, extras: one }, { name: 'Two', camera: 0, extras: two }, { name: 'Crate' }],
    moves: [0, 1, 2].map((i) => ({ name: 'Scene', target: { node: i, path: 'translation' }, times: all, values: all.map((s) => (i < 2 ? path(s + i) : [0, 0, 0])) })) });
  bake();
  assert.deepEqual((await importLevel(file, out)).notes, ['"One", "Two" have keys for the same 10.0 s, so each lasts as long. Add the custom properties "start" and "seconds" to cut them.']);
  bake({ start: 4.5, seconds: 5.5 }, { start: 1, seconds: 3.5 });
  assert.deepEqual((await importLevel(file, out)).notes, []);
  const cut = decodeLevel(readFileSync(out)).shots;
  assert.deepEqual(cut.map((s) => [s.name, s.seconds, s.keys[0].at]), [['Two', 3.5, 0], ['One', 5.5, 0]]);
  for (const [shot, from] of [[cut[0], 2], [cut[1], 4.5]]) {
    assert(Math.abs(shot.keys.at(-1).at - shot.seconds) < 1e-3);
    for (const { at, eye } of shot.keys) assert(Math.hypot(...eye.map((x, i) => x - path(from + at)[i])) < 5e-4);
  }
  bake({ start: 20, seconds: 1 }, { start: 'soon' }); // After the last key it stands, and a wrong start is named.
  assert.deepEqual((await importLevel(file, out)).notes, ['"Two": "start" is "soon". Set it to the second of the timeline where it begins.']);
  assert.deepEqual(decodeLevel(readFileSync(out)).shots.map((s) => [s.name, s.keys.length]), [['Two', 241], ['One', 1]]);

  const node = { name: 'Cam', parent: -1, local: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1], world: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1], model: -1, light: -1, camera: 0, properties: [] };
  const key = (at, more) => ({ at, eye: [0, 0, 0], target: [0, 0, -1], roll: 0, focal: 35, stop: 0, ...more });
  const make = (keys, more, trim = 0) => {
    const [chunk] = shotSection([{ name: 'Cam', node: 0, seconds: 0, handheld: 0, frame: 0, keys, ...more }]);
    return writeLevel({ name: 'L', models: [], lights: [], cameras: [{ name: 'C', type: 'perspective', yfov: 1, znear: 0.1 }], nodes: [node], extensions: [{ ...chunk, payload: chunk.payload.subarray(0, chunk.payload.length - trim) }] });
  };
  const good = make([key(0), key(1)]);
  assert.equal(decodeLevel(good).shots[0].keys.length, 2);
  const read = (bytes) => {
    writeFileSync(out, bytes);
    return execFileSync(dumper, ['--dump', out], { encoding: 'utf8', stdio: 'pipe' });
  };
  if (dumper) assert.match(read(good), /^shot\tCam\tCam\t0\t0\t0\t2$/m);
  for (const [what, bytes] of Object.entries({
    'keys out of order': make([key(0), key(2), key(1)]), 'no key': make([]), 'no length': make([key(0)]), 'a first key after 0': make([key(1), key(2)]), 'no focal length': make([key(0), key(1, { focal: 0 })]),
    'a target at the eye': make([key(0), key(1, { target: [0, 0, 0] })]), 'a number that is none': make([key(0), key(1, { roll: NaN })]), 'a node that is not there': make([key(0), key(1)], { node: 7 }),
    'a file cut short': make([key(0), key(1)], {}, 4) })) {
    assert.throws(() => decodeLevel(bytes, 'odd.level'), (e) => e instanceof LevelError && /film shot/.test(e.message), what);
    if (dumper) assert.throws(() => read(bytes), (e) => /film shot|truncated/.test(e.stderr), `The C++ reader takes ${what}`);
  }
});
