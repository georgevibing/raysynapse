// SPDX-License-Identifier: MIT
// node examples/starter/review/tier.mjs <unmodified scratch game> [--compose [--native] [--four] [--screen]]
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

assert(process.argv[2], 'Supply a generated scratch game');
const cwd = resolve(process.argv[2]);
const compose = process.argv[3] === '--compose';
const options = process.argv.slice(4);
assert(compose ? options.every(flag => ['--native', '--four', '--screen'].includes(flag)) : process.argv.length === 3,
  'Expected a generated scratch game and optional --compose [--native] [--four] [--screen]');
const native = options.includes('--native'), four = options.includes('--four'), screen = options.includes('--screen');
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
  if (!compose) return fogged;
  const setup = [
    'q.temporalScale = host::sceneScale;',
    'q.sceneSamples = ' + (four ? 4 : 1) + ';',
    'static const raysynapse::gpu::ReflectionPlane paving[]{{.center = {0, 0, 0}, .normal = {0, 1, 0},',
    '                                                   .tangent = {1, 0, 0}, .halfExtent = {14, 14},',
    '                                                   .maxRoughness = .35f}};',
    'q.reflectionPlanes = paving;',
    'q.reflectionTechnique = raysynapse::gpu::ReflectionTechnique::' + (screen ? 'screen' : 'automatic') + ';',
  ];
  const row = '80, 8, .01f, true, {.enabled = true}}};';
  return fogged.replace(/80, 8, \.01f[^;]*\}\};/, row).replace('q.temporalScale = host::sceneScale;', setup.join('\n    '));
});
if (compose) {
  if (!native) edit('host/resolution.hpp', source => source.replace('{Preset::high, Scale::native,', '{Preset::high, Scale::percent67,'));
  edit('CMakeLists.txt', source => source
    .replace('raysynapse_stage_fog(game)', 'raysynapse_stage_fog(game)\nraysynapse_stage_ambient_occlusion(game)')
    .replaceAll(/raysynapse_stage_material\(game [^)]*\)/g, call => call.slice(0, -1) + ' OCCLUSION)'));
  // Change the real yard materials before prepared() decides whether to reserve glass.
  edit('main.cpp', source => source.replace('return raster::prepared(sky, world->stage.scene());', [
    'auto& materials = world->stage.scene().materials;',
    'const auto floor = std::ranges::find(materials, "Paving", &render::Material::name);',
    'const auto glass = std::ranges::find(materials, "Crate", &render::Material::name);',
    'if (floor == materials.end() || glass == materials.end()) throw std::runtime_error("Expected the starter yard");',
    'floor->roughness = .3f;',
    'glass->roughness = .15f;',
    'glass->lobes.transmission = .86f;',
    'glass->lobes.thickness = .23f;',
    'return raster::prepared(sky, world->stage.scene());',
  ].join('\n        ')).replace('raster::select(*pipeline);', [
    'if (!pipeline->hasLobes() || pipeline->rasterProfile().sceneSamples != ' + (four ? 4 : 1) + ')',
    '    throw std::runtime_error("Expected glass and the requested sample count");',
    'raster::select(*pipeline);',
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
    if (screen) assert.equal(rendering.reflectionTechnique, 'screen');
    else assert(['planar', 'screen'].includes(rendering.reflectionTechnique));
    assert.equal(rendering.reflectionPlane, rendering.reflectionTechnique === 'planar' ? 0 : null);
    assert.equal(rendering.reflectionProbe, false);
    assert.equal(rendering.roughFallback, rendering.reflectionTechnique === 'planar');
    assert.equal(typeof rendering.recovering, 'boolean');
    assert.equal(typeof rendering.solidFallback, 'boolean');
    assert.equal(typeof rendering.splitCoverage, 'boolean');
    assert.equal(typeof rendering.movingMirror, 'boolean');
    assert.equal(typeof rendering.glassFallback, 'boolean');
    assert.equal(typeof rendering.radialCoverage, 'boolean');
    if (four) assert.equal(rendering.splitCoverage, false);
    assert.equal(rendering.receiverHistory, false);
    assert.equal(rendering.temporalCoverage, 'none', 'moving skinned geometry keeps the motion filter');
    assert(['shared', 'supersampled'].includes(rendering.temporal), rendering.temporal);
    assert.deepEqual(rendering.internalSize, native ? renderSize : {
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
