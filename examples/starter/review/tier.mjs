// SPDX-License-Identifier: MIT
// node examples/starter/review/tier.mjs <unmodified scratch game> [--compose]
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

assert(process.argv[2], 'Supply a generated scratch game');
const cwd = resolve(process.argv[2]);
const compose = process.argv[3] === '--compose';
assert.equal(process.argv.length, compose ? 4 : 3, 'Expected a generated scratch game and optional --compose');
const changes = [];
function edit(name, transform) {
  const file = join(cwd, name);
  const original = readFileSync(file, 'utf8');
  assert.equal(original.replaceAll('\r\n', '\n'), readFileSync(new URL('../template/' + name, import.meta.url), 'utf8').replaceAll('\r\n', '\n'),
    'Use a fresh scratch game with unmodified ' + name);
  const updated = transform(original);
  assert.notEqual(updated, original, 'Missing recipe in ' + name);
  changes.push({ file, original, updated });
}

edit('raster.hpp', source => {
  const fogged = source.replace('4, 1024, 80, 0, .01f', '4, 1024, 80, 8, .01f');
  return compose ? fogged.replace('80, 8, .01f}', '80, 8, .01f, true, {.enabled = true}}')
    .replace('TemporalScale::off', 'TemporalScale::percent67') : fogged;
});
if (compose) {
  edit('CMakeLists.txt', source => source
    .replace('engine_stage_fog(game)', 'engine_stage_fog(game)\nengine_stage_ambient_occlusion(game)\nengine_stage_reflections(game)')
    .replaceAll(/engine_stage_material\(game [^)]*\)/g, call => call.slice(0, -1) + ' OCCLUSION)'));
  // The yard hides the starter's legacy Ground material. Change its actual paving.
  edit('main.cpp', source => source.replace('world->start(position, heading);', [
    'auto& materials = world->stage.scene().materials;',
    'const auto floor = std::ranges::find(materials, "Paving", &render::Material::name);',
    'if (floor == materials.end()) throw std::runtime_error("Expected the starter yard");',
    'floor->roughness = .3f;',
    'world->start(position, heading);',
  ].join('\n        ')));
}
const saved = [];
try {
  for (const change of changes) {
    writeFileSync(change.file, change.updated);
    saved.push(change);
  }
  const args = ['dev.mjs', 'check', '--json'];
  if (compose) args.push('--all');
  const check = spawnSync(process.execPath, args, { cwd, encoding: 'utf8', stdio: ['ignore', 'pipe', 'inherit'] });
  process.stdout.write(check.stdout);
  assert.equal(check.status, 0);
  const report = JSON.parse(check.stdout);
  assert(report.ok);
  if (compose) assert(report.players.windows?.ok && report.players.web?.ok && !report.players.web.softwareAdapter);
  for (const player of Object.values(report.players)) {
    const { rendering, renderSize } = JSON.parse(readFileSync(player.state, 'utf8'));
    assert.equal(rendering.cascades, 4);
    assert.equal(rendering.fog, true);
    if (!compose) continue;
    assert.equal(rendering.ambientOcclusion, true);
    assert.equal(rendering.screenReflections, true);
    assert.equal(rendering.receiverHistory, false);
    assert(['shared', 'supersampled'].includes(rendering.temporal), rendering.temporal);
    assert.deepEqual(rendering.internalSize, {
      width: Math.ceil(renderSize.width * 67 / 100),
      height: Math.ceil(renderSize.height * 67 / 100),
    });
  }
} finally {
  const changed = [];
  for (const { file, original, updated } of saved) {
    if (readFileSync(file, 'utf8') === updated) writeFileSync(file, original);
    else changed.push(file);
  }
  assert.deepEqual(changed, [], 'Concurrent edits left untouched');
}
