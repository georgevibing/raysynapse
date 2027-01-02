// SPDX-License-Identifier: MIT
// Compare what the starter loads, not just the input JSON, with the dimensions used by kit-check.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync, rmdirSync, unlinkSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';
import { decodeLevel, importLevel } from '../../raysynapse/animation/level.mjs';
import { decodeScenePack } from '../../tools/import-matrix.mjs';
import { compileScript, loadScript } from '../starter/script.mjs';

const here = import.meta.dirname;
const room = JSON.parse(readFileSync(join(here, 'room.json'), 'utf8'));
const near = (a, b) => {
  assert.equal(a.length, b.length);
  assert.ok(a.every((x, i) => Math.abs(x - b[i]) < 0.00001), `Got [${a}], expected [${b}]`);
};

test('the compiled Blender level matches the frozen camera, surface and movement contract', async (t) => {
  const parent = join(here, '../../out');
  mkdirSync(parent, { recursive: true });
  const dir = mkdtempSync(join(parent, 'light-room-'));
  const output = join(dir, 'room.level');
  await importLevel(join(here, 'room.glb'), output);
  t.after(() => {
    unlinkSync(output);
    rmdirSync(dir);
  });
  const level = decodeLevel(readFileSync(output));
  assert.equal(level.models.length, 17);
  assert.equal(level.lights.length, 0);
  const node = (name) => level.nodes.find(n => n.name === name);
  const part = (name) => decodeScenePack(level.models[node(name).model].pack);
  for (const [name, shade, center, size, angle = 0] of room.boxes) {
    const { world } = node(name);
    const yaw = angle * Math.PI / 180;
    near(world.slice(12, 15), center);
    near(world.slice(0, 3), [Math.cos(yaw) * size[0], 0, -Math.sin(yaw) * size[0]]);
    near(world.slice(4, 7), [0, size[1], 0]);
    near(world.slice(8, 11), [Math.sin(yaw) * size[2], 0, Math.cos(yaw) * size[2]]);
    const { draws, materials } = part(name);
    near(draws[0].min, [-0.5, -0.5, -0.5]);
    near(draws[0].max, [0.5, 0.5, 0.5]);
    assert.equal(materials[0].name, shade);
    near(materials[0].base, [...room.materials[shade], 1]);
    near(materials[0].emissive, [0, 0, 0]);
  }
  near(node('Sphere').world.slice(12, 15), room.sphere.center);
  near(part('Sphere').draws[0].max, Array(3).fill(room.sphere.radius));
  const panel = part('Panel');
  const { world } = node('Panel');
  near(world.slice(12, 15), room.panel.center);
  near(world.slice(0, 3), [room.panel.size[0], 0, 0]);
  near(world.slice(4, 7), [0, -1, 0]);
  near(world.slice(8, 11), [0, 0, -room.panel.size[1]]);
  assert.equal(panel.draws[0].indexCount, 6);
  for (const v of panel.vertices) near(v.normal, [0, 1, 0]);
  assert.equal(panel.materials[0].doubleSided, false);
  near(panel.materials[0].emissive, Array(3).fill(room.panel.radiance));
  const delta = name => node(name).properties.find(p => p.key === 'delta').value;
  near(delta('Short'), room.controls.blockDelta);
  near(delta('Panel'), room.controls.lightDelta);

  const cameras = level.nodes.filter(n => n.camera >= 0);
  assert.equal(cameras.length, room.cameras.length);
  room.cameras.forEach(([name, eye, target, fov], i) => {
    const { world, camera } = cameras[i];
    assert.equal(cameras[i].name, name);
    near(world.slice(12, 15), eye);
    const direction = target.map((x, j) => x - eye[j]);
    near(world.slice(8, 11), direction.map(x => -x / Math.hypot(...direction)));
    near([level.cameras[camera].yfov], [fov * Math.PI / 180]);
  });
});

test('the starter replay takes each technique at every camera at full resolution', () => {
  const script = compileScript(loadScript(join(here, 'shots.json')).data);
  assert.deepEqual([script.width, script.height, script.fps, script.quality], [1920, 1080, 60, 'high']);
  for (const [name] of room.cameras)
    for (const mode of ['off', 'shared', 'auto', 'enhanced'])
      assert.ok(script.shotNames.includes(`${name}-${mode}`));
});

test('the probe replay toggles twice on the same view at the same quality', () => {
  const script = compileScript(loadScript(join(here, 'probes.json')).data);
  assert.deepEqual([script.width, script.height, script.fps, script.quality], [640, 360, 60, 'high']);
  assert.deepEqual(script.shotNames, ['prefer', 'software']);
  const toggle = compileScript([{ press: ['shift', 'digit6'] }]).frames[0].edges;
  assert.equal(script.frames.length, 120);
  for (const [i, frame] of script.frames.entries()) {
    assert.equal(frame.edges, i % 60 === 0 ? toggle : 0);
    assert.deepEqual(frame.shots, i % 60 === 59 ? [script.shotNames[Math.floor(i / 60)]] : []);
  }
});
