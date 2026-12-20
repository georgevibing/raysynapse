// SPDX-License-Identifier: MIT
// A mirrored copy of a normal-mapped mesh must look like the mirror image of its twin.
//   node examples/starter/review/mirror.mjs <new project folder> [--windows|--web]
// It creates a starter project with a level of one plate placed twice, at x = -1.4 and mirrored
// (scale -1, 1, 1) at x = +1.4. The plate's normal map tilts its bumps along v only. The sun
// comes from +Z, which the mirror leaves alone, so the right picture is symmetric about the
// middle column: a copy whose bumps turn the wrong way is lit where its twin is shaded.
// The level camera looks straight down. Limits, fixed before the first run: over the inside of
// the plates, the mean difference between a pixel and its mirror pixel is at most 2 codes and
// 99% of pixels differ by at most 8 codes; the stripes must show (standard deviation at least 5).
import { spawnSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';

import { Document, NodeIO } from '@gltf-transform/core';
import { KHRLightsPunctual } from '@gltf-transform/extensions';
import { createProject } from '../create.mjs';
import { decodePng, encodePng } from '../compare.mjs';

const { values, positionals } = parseArgs({ allowPositionals: true, options: { windows: { type: 'boolean' }, web: { type: 'boolean' } } });
if (positionals.length !== 1) {
  console.error('Usage: node examples/starter/review/mirror.mjs <new project folder> [--windows|--web]');
  process.exit(2);
}
const project = resolve(positionals[0]);
const target = values.web ? '--web' : '--windows';
createProject(project);

const turn = (radians, [x, y, z]) => {
  const s = Math.sin(radians / 2);
  return [x * s, y * s, z * s, Math.cos(radians / 2)];
};
const yfov = 0.9, height = 5, plateY = 0.05;

// A 64x64 normal map: bands 8 rows tilted toward +v, then 4 rows toward -v, by 30 degrees.
const size = 64, map = Buffer.alloc(size * size * 4);
for (let j = 0; j < size; ++j)
  for (let i = 0; i < size; ++i) {
    const tilt = j % 12 < 8 ? 0.5 : -0.5;
    map.set([128, Math.round(127.5 + 127.5 * tilt), Math.round(127.5 + 127.5 * Math.sqrt(1 - tilt * tilt)), 255], (j * size + i) * 4);
  }

const doc = new Document(), buffer = doc.createBuffer();
const array = (type, data) => doc.createAccessor().setType(type).setArray(data).setBuffer(buffer);
const material = doc.createMaterial('Stripes').setBaseColorFactor([0.6, 0.6, 0.6, 1]).setRoughnessFactor(1).setMetallicFactor(0)
  .setNormalTexture(doc.createTexture('bumps').setMimeType('image/png').setImage(encodePng(size, size, map)));
// A 2 m square facing up, u along +X and v along +Z.
const mesh = doc.createMesh('Plate').addPrimitive(doc.createPrimitive().setMaterial(material)
  .setIndices(array('SCALAR', new Uint16Array([0, 2, 1, 0, 3, 2])))
  .setAttribute('POSITION', array('VEC3', new Float32Array([-1, plateY, -1, 1, plateY, -1, 1, plateY, 1, -1, plateY, 1])))
  .setAttribute('NORMAL', array('VEC3', new Float32Array([0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0])))
  .setAttribute('TANGENT', array('VEC4', new Float32Array([1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1])))
  .setAttribute('TEXCOORD_0', array('VEC2', new Float32Array([0, 0, 1, 0, 1, 1, 0, 1]))));
const lights = doc.createExtension(KHRLightsPunctual);
const sun = lights.createLight('Sun').setType('directional').setIntensity(3).setColor([1, 1, 1]);
const camera = doc.createCamera('Top').setType('perspective').setYFov(yfov).setZNear(0.1).setZFar(50);
const scene = doc.createScene();
scene.addChild(doc.createNode('Plate').setMesh(mesh).setTranslation([-1.4, 0, 0]));
scene.addChild(doc.createNode('Plate.mirror').setMesh(mesh).setTranslation([1.4, 0, 0]).setScale([-1, 1, 1]));
// The sun shines along its -Z: turned -45 degrees about X it comes from +Y and +Z.
scene.addChild(doc.createNode('Sun').setRotation(turn(-Math.PI / 4, [1, 0, 0])).setExtension('KHR_lights_punctual', sun));
scene.addChild(doc.createNode('Top').setTranslation([0, height, 0]).setRotation(turn(-Math.PI / 2, [1, 0, 0])).setCamera(camera));
scene.addChild(doc.createNode('Spawn').setTranslation([0, 0, 12]).setExtras({ spawn: 'player' }));
await new NodeIO().registerExtensions([KHRLightsPunctual]).write(join(project, 'levels/mirror.glb'), doc);
const game = JSON.parse(readFileSync(join(project, 'game.json'), 'utf8'));
game.level = 'mirror.glb';
writeFileSync(join(project, 'game.json'), JSON.stringify(game, null, 2) + '\n');

const script = JSON.stringify({ fps: 60, size: [1280, 720], quality: 'high', steps: [{ wait: 0.5 }, { press: 'c' }, { wait: 0.5 }, { shot: 'plates' }] });
const run = spawnSync(process.execPath, [join(project, 'dev.mjs'), 'shot', target, '--input', script, '--json'], { cwd: project, encoding: 'utf8', windowsHide: true });
let result;
try {
  result = JSON.parse(run.stdout);
} catch {
  console.error(run.stdout, run.stderr);
  process.exit(1);
}
if (!result.ok) {
  console.error(JSON.stringify(result.problems, null, 2));
  process.exit(1);
}
const shot = result.shots.find((s) => s.name === 'plates');
const state = JSON.parse(readFileSync(shot.state, 'utf8'));
const image = decodePng(readFileSync(shot.screenshot));
const { width: W, height: H, data } = image;

// The inside of the right plate, 0.2 m in from its edges, in pixels; the left plate is its mirror.
const depth = height - plateY, halfY = depth * Math.tan(yfov / 2), halfX = halfY * (W / H);
const px = (x) => Math.round((x / halfX * 0.5 + 0.5) * W), py = (z) => Math.round((z / halfY * 0.5 + 0.5) * H);
const x0 = px(0.6), x1 = px(2.2), y0 = py(-0.8), y1 = py(0.8);
const diffs = [], values2 = [];
for (let y = y0; y < y1; ++y)
  for (let x = x0; x < x1; ++x) {
    const a = (y * W + x) * 4, b = (y * W + (W - 1 - x)) * 4;
    diffs.push((Math.abs(data[a] - data[b]) + Math.abs(data[a + 1] - data[b + 1]) + Math.abs(data[a + 2] - data[b + 2])) / 3);
    values2.push((data[a] + data[a + 1] + data[a + 2]) / 3);
  }
diffs.sort((p, q) => p - q);
const mean = diffs.reduce((s, d) => s + d, 0) / diffs.length, p99 = diffs[Math.floor(diffs.length * 0.99)];
const average = values2.reduce((s, v) => s + v, 0) / values2.length;
const spread = Math.sqrt(values2.reduce((s, v) => s + (v - average) ** 2, 0) / values2.length);
const failures = [];
if (state.level?.camera !== 'Top') failures.push(`the level camera is ${state.level?.camera}, not Top`);
if (state.level?.placements !== 2 || state.level?.models !== 1) failures.push(`the level has ${state.level?.models} models and ${state.level?.placements} placements, not 1 and 2`);
if (!(spread >= 5)) failures.push(`the stripes do not show: standard deviation ${spread.toFixed(2)} codes`);
if (!(mean <= 2)) failures.push(`mean mirror difference ${mean.toFixed(2)} codes, limit 2`);
if (!(p99 <= 8)) failures.push(`99th percentile mirror difference ${p99.toFixed(2)} codes, limit 8`);
console.log(`${target.slice(2)}: ${diffs.length} pixels, mean ${mean.toFixed(3)} codes, 99% ${p99.toFixed(2)} codes, stripes ${spread.toFixed(2)} codes, ${shot.screenshot}`);
if (failures.length) {
  console.error(failures.map((f) => `FAIL ${f}`).join('\n'));
  process.exit(1);
}
console.log('The mirrored copy matches its twin\'s mirror image.');
