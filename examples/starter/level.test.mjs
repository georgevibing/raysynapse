// SPDX-License-Identifier: MIT
// The sun a starter game shows with a level. Builds a project and runs the Windows player, so it
// skips by name where ./dev doctor finds no Windows player, and fails then if RAYSYNAPSE_REQUIRE_GPU=1.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';

import { createProject } from './create.mjs';

const json = (text) => JSON.parse(String(text).replace(/^\uFEFF/, ''));
const near = (a, b, label) => a.forEach((x, i) => assert.ok(Math.abs(x - b[i]) <= 1e-3 * Math.max(1, Math.abs(b[i])), `${label}: got [${a}], expected [${b}]`));
const unit = (v) => v.map((x) => x / Math.hypot(...v));

test('the level sun replaces the game.json sun; a level without a sun and no level keep game.json', async (t) => {
  const project = mkdtempSync(join(tmpdir(), 'starter-sun-'));
  t.after(() => rmSync(project, { recursive: true, force: true, maxRetries: 5 }));
  createProject(project);
  const dev = (...args) => spawnSync(process.execPath, [join(project, 'dev.mjs'), ...args], { cwd: project, encoding: 'utf8', windowsHide: true });
  const doctor = json(dev('doctor', '--json').stdout || '{}');
  if (!doctor.ready?.windows) {
    const reason = `Windows player not ready per ./dev doctor (${(doctor.problems ?? []).map((p) => p.code).join(', ') || 'no report'})`;
    if (/^(1|true|yes)$/i.test(String(process.env.RAYSYNAPSE_REQUIRE_GPU ?? '').trim())) assert.fail(`RAYSYNAPSE_REQUIRE_GPU=1 refuses to skip: ${reason}`);
    t.skip(reason);
    return;
  }
  const { NodeIO } = await import('@gltf-transform/core');
  const { KHRLightsPunctual } = await import('@gltf-transform/extensions');

  // game.json's sun differs from the yard's in direction and colour.
  const ours = { toward: [-1, 1, 0], light: [9, 1, 1] };
  const game = json(readFileSync(join(project, 'game.json'), 'utf8'));
  game.scene.sun = ours;
  // The yard with its sun removed and its lamps kept.
  const io = new NodeIO().registerExtensions([KHRLightsPunctual]);
  const doc = await io.read(join(project, 'levels/yard.glb'));
  let removed = 0;
  for (const node of doc.getRoot().listNodes())
    if (node.getExtension('KHR_lights_punctual')?.getType() === 'directional') node.setExtension('KHR_lights_punctual', null), ++removed;
  assert.equal(removed, 1, 'The yard has one sun');
  await io.write(join(project, 'levels/sunless.glb'), doc);

  const sunOf = (level) => {
    if (level) game.level = level;
    else delete game.level;
    writeFileSync(join(project, 'game.json'), JSON.stringify(game, null, 2) + '\n');
    const run = dev('check', '--windows', '--frames', '3', '--json');
    const report = json(run.stdout || '{}');
    assert.equal(report.ok, true, `${level ?? 'no level'}: ${run.stdout}\n${run.stderr}`);
    const state = json(readFileSync(report.players.windows.state, 'utf8'));
    return { sun: state.lights.sun, level: state.level, local: state.lights.localCount };
  };

  const yard = sunOf('yard.glb');
  assert.equal(yard.level.name, 'yard.level');
  near(yard.sun.radiance, [3.4, 3.094, 2.72], 'The yard sun replaces game.json');
  near(yard.sun.direction, unit([0.5, 1, 0.45]), 'The yard sun direction');
  const sunless = sunOf('sunless.glb');
  assert.equal(sunless.level.name, 'sunless.level');
  assert.equal(sunless.local, 5, 'The sunless yard keeps its lamps');
  near(sunless.sun.radiance, ours.light, 'A level without a sun keeps game.json');
  near(sunless.sun.direction, unit(ours.toward), 'A level without a sun keeps the game.json direction');
  const none = sunOf(null);
  assert.equal(none.level, null);
  near(none.sun.radiance, ours.light, 'No level keeps game.json');
});
