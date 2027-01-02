// SPDX-License-Identifier: MIT
// The frozen LEVEL001 fixtures. tests/fixtures/golden/v1-shots.level has two film shots in the optional
// SHOT chunk and no model. The other is tests/fixtures/golden/v1-level.level. It embeds the frozen
// v2-studio.pack twice, so it does not change when the glTF compiler does. tools/golden-v2.test.mjs
// checks that writeLevel still writes these bytes; tests/golden-tests.cpp reads them.
//   node tools/golden-level.mjs tests/fixtures/golden/v1-level.level --tool-revision "<revision>"
//   node tools/golden-level.mjs tests/fixtures/golden/v1-shots.level --tool-revision "<revision>"
import { readFileSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { writeLevel } from '../raysynapse/animation/level.mjs';
import { shotSection } from '../raysynapse/animation/shots.mjs';

const GOLDEN = resolve(import.meta.dirname, '../tests/fixtures/golden');
const at = (x, y, z) => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1];
const mul = (a, b) => {
  const out = new Array(16).fill(0);
  for (let c = 0; c < 4; ++c) for (let r = 0; r < 4; ++r) for (let k = 0; k < 4; ++k) out[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k];
  return out;
};

export function goldenLevel(toolRevision) {
  const pack = readFileSync(resolve(GOLDEN, 'v2-studio.pack'));
  const group = [2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 4, 0, 0, 1];
  const mirror = [-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 3, 0, 0, 1];
  const down = [1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, 4, 0, 1];
  const node = (name, parent, local, world, refs = {}, properties = []) => ({ name, parent, local, world, model: -1, light: -1, camera: -1, ...refs, properties });
  const nodes = [
    node('Group', -1, group, group),
    node('Studio', 0, at(0, 0, 0), group, { model: 0 }),
    node('Studio.mirrored', 0, mirror, mul(group, mirror), { model: 0 }),
    node('Prop', -1, at(-3, 0, 1), at(-3, 0, 1), { model: 1 }, [{ key: 'collider', type: 'text', value: 'box' }]),
    node('Sun', -1, down, down, { light: 0 }),
    node('Lamp', -1, at(0, 2.5, 0), at(0, 2.5, 0), { light: 1 }),
    node('Spot', -1, down, down, { light: 2 }),
    node('Overview', -1, at(0, 2, 8), at(0, 2, 8), { camera: 0 }),
    node('Plan', -1, down, down, { camera: 1 }),
    node('Spawn', -1, at(1, 0, 3), at(1, 0, 3), {}, [
      { key: 'spawn', type: 'text', value: 'player' }, { key: 'enabled', type: 'flag', value: true },
      { key: 'radius', type: 'number', value: 2.5 }, { key: 'tint', type: 'numbers', value: [0.2, 0.4, 0.6] },
    ]),
  ];
  return writeLevel({
    name: 'Golden yard',
    models: [{ name: 'Studio', pack }, { name: 'Prop', pack }],
    lights: [
      { name: 'Daylight', type: 'directional', colour: [1, 0.95, 0.9], intensity: 3, range: 0, inner: 0, outer: 0 },
      { name: 'Porch', type: 'point', colour: [1, 0.7, 0.4], intensity: 40, range: 12, inner: 0, outer: 0 },
      { name: 'Gate', type: 'spot', colour: [1, 1, 1], intensity: 800, range: 0, inner: 0.3, outer: 0.5 },
    ],
    cameras: [
      { name: 'Wide', type: 'perspective', yfov: 0.8, aspect: 0, znear: 0.1, zfar: 0 },
      { name: 'Map', type: 'orthographic', znear: 0.01, zfar: 100, xmag: 10, ymag: 6 },
    ],
    nodes,
  }, { toolRevision });
}

export function goldenShots(toolRevision) {
  const place = at(0, 1.5, 6), node = (name, camera) => ({ name, parent: -1, local: place, world: place, model: -1, light: -1, camera, properties: [] });
  return writeLevel({
    name: 'Golden film', models: [], lights: [], nodes: [node('Arrive', 0), node('Hold', 0)],
    cameras: [{ name: 'Wide', type: 'perspective', yfov: 0.6, aspect: 16 / 9, znear: 0.1, zfar: 100 }],
    extensions: shotSection([
      { name: 'Arrive', node: 0, seconds: 0, handheld: 0.5, frame: 16 / 9, keys: [
        { at: 0, eye: [0, 1.5, 6], target: [0, 1, 0], roll: 0, focal: 35, stop: 0 },
        { at: 1.5, eye: [2, 1.75, 4], target: [0, 1, 0], roll: 0.125, focal: 50, stop: 2.8 },
        { at: 3, eye: [3, 2, 1], target: [0, 1.25, 0], roll: 0.25, focal: 85, stop: 2 }] },
      { name: 'Hold', node: 1, seconds: 2, handheld: 0, frame: 0, keys: [{ at: 0, eye: [0, 1.5, 6], target: [0, 1.5, 0], roll: 0, focal: 24, stop: 4 }] },
    ]),
  }, { toolRevision });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [output, flag, revision] = process.argv.slice(2);
  if (!output || flag !== '--tool-revision' || !revision) {
    console.error('Usage: node tools/golden-level.mjs <out.level> --tool-revision <revision>');
    process.exit(2);
  }
  writeFileSync(output, output.endsWith('v1-shots.level') ? goldenShots(revision) : goldenLevel(revision));
}
