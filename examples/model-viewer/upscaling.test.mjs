import assert from 'node:assert/strict';
import { readFile, mkdtemp, rm } from 'node:fs/promises';
import { spawnSync } from 'node:child_process';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { runInNewContext } from 'node:vm';
import { test } from 'node:test';
import { readUpscale, selectUpscale, techniqueChoices, UpscaleTransition, UPSCALE_TIMEOUT, UPSCALE_QUALITY_MESSAGE } from './web/upscaling.mjs';
import { check } from '../starter/template/host/web/support.js';

function viewer() {
  let mode = 0, technique = 0, accepted = true;
  return {
    eligible: true, preparing: false, heldLastPicture: false, techniqueMask: 25,
    refuse(value) { accepted = !value; },
    _rs_upscale_choice: field => field ? technique : mode,
    _rs_upscale_info(field) { return [this.eligible, this.preparing, this.heldLastPicture, this.techniqueMask][field]; },
    _rs_upscale_status: () => 1,
    UTF8ToString: () => 'Temporal reconstruction, 1280 x 720 to 1920 x 1080. NVIDIA DLSS is not available here: The graphics device refused memory',
    _rs_set_upscale(nextMode, nextTechnique) {
      if (!accepted) return 0;
      mode = nextMode;
      technique = nextTechnique;
      return 1;
    },
  };
}

test('upscaling menu keeps the request separate from the actual fallback and reports C++ words', () => {
  const mod = viewer();
  const result = selectUpscale(mod, 2, 1);
  assert.equal(result.ok, true);
  assert.equal(result.state.mode, 2);
  assert.equal(result.state.technique, 1);
  assert.match(result.state.summary, /^Temporal reconstruction,.*NVIDIA DLSS is not available here:.*refused memory/);
  mod.refuse(true);
  const refused = selectUpscale(mod, 4, 3);
  assert.equal(refused.ok, false);
  assert.deepEqual(refused.state, result.state);
  assert.match(refused.message, /Choose another mode or reload/);
  mod.refuse(false);
  assert.equal(selectUpscale(mod, 0, 3).state.mode, 0);
});

test('non-photometric quality cannot submit an upscale edit and gives an actionable message', async () => {
  const mod = viewer();
  mod.eligible = false;
  mod._rs_set_upscale = () => { throw Error('Must not rebuild an ineligible pipeline'); };
  for (const mode of [1, 2, 3, 4, 5]) {
    const rejected = selectUpscale(mod, mode, 0);
    assert.equal(rejected.ok, false);
    assert.equal(rejected.message, UPSCALE_QUALITY_MESSAGE);
    assert.equal(rejected.state.mode, 0);
  }
  // The host guard also covers native callers and must precede any pipeline mutation.
  const source = await readFile(new URL('viewer.hpp', import.meta.url), 'utf8');
  const setter = source.slice(source.indexOf('bool setUpscale('), source.indexOf('bool setQualityLimits('));
  assert(setter.indexOf('!upscaleEligible()') >= 0);
  assert(setter.indexOf('!upscaleEligible()') < setter.indexOf('pipeline->setUpscale(request)'));
  assert.match(source, /upscalePrepared && plan\.photometric/);
  const ui = await readFile(new URL('web/viewer-ui.mjs', import.meta.url), 'utf8');
  assert.match(ui, /mode\.disabled = technique\.disabled = !upscale\.eligible/);
  assert.doesNotMatch(ui, /showToast\(readModuleError\(state\.module\).*Upscaling/);
});

test('a paused viewer keeps drawing an Off transition until both preparing and held flags clear', () => {
  const transition = new UpscaleTransition();
  const mod = viewer();
  assert.equal(readUpscale(mod).mode, 0);
  for (const flags of [[true, false], [false, true], [true, true]]) {
    [mod.preparing, mod.heldLastPicture] = flags;
    assert.equal(transition.afterFrame(readUpscale(mod)), true);
  }
  mod.preparing = mod.heldLastPicture = false;
  assert.equal(transition.afterFrame(readUpscale(mod)), false);
  assert.equal(transition.frames, 0);
  assert.equal(transition.message, '');
});

test('a stuck pending change stops automatic redraw after 600 frames and can recover or retry', async () => {
  const transition = new UpscaleTransition();
  const pending = { preparing: true, heldLastPicture: false };
  for (let frame = 1; frame < 600; frame++) assert.equal(transition.afterFrame(pending), true);
  for (let frame = 600; frame < 605; frame++) assert.equal(transition.afterFrame(pending), false);
  assert.equal(transition.message, UPSCALE_TIMEOUT);
  transition.reset();
  assert.equal(transition.afterFrame(pending), true);
  assert.equal(transition.message, '');
  assert.equal(transition.afterFrame({ preparing: false, heldLastPicture: false }), false);
  const ui = await readFile(new URL('web/viewer-ui.mjs', import.meta.url), 'utf8');
  assert.match(ui, /upscaleTransition\.afterFrame\(readUpscale\(state\.module\)\)/);
  assert.match(ui, /keepRunning \|\| settling \|\| changingUpscale/);
});

test('technique menu follows the support mask and preserves public enum values', () => {
  assert.deepEqual(techniqueChoices(25), [
    { value: 0, label: 'Automatic' }, { value: 3, label: 'Built-in FSR' }, { value: 4, label: 'Temporal reconstruction' },
  ]);
  assert.deepEqual(techniqueChoices(1), [{ value: 0, label: 'Automatic' }]);
  assert.deepEqual(techniqueChoices(3), [{ value: 0, label: 'Automatic' }, { value: 1, label: 'NVIDIA DLSS' }]);
});

test('C++ player summary and support filtering regressions', async t => {
  const folder = await mkdtemp(join(tmpdir(), 'rs-upscaling-words-'));
  t.after(() => rm(folder, { recursive: true, force: true }));
  const binary = join(folder, process.platform === 'win32' ? 'words.exe' : 'words');
  const compile = spawnSync(process.env.CXX || 'c++', ['-std=c++23', '-I', resolve(import.meta.dirname, '../..'),
    resolve(import.meta.dirname, 'upscaling-tests.cpp'), '-o', binary], { encoding: 'utf8', timeout: 60000 });
  if (compile.error?.code === 'ENOENT') return t.skip('No portable C++ compiler; the CMake upscaling-tests target covers this host');
  assert.equal(compile.status, 0, compile.stderr);
  const run = spawnSync(binary, [], { encoding: 'utf8', timeout: 60000 });
  assert.equal(run.status, 0, run.stderr);
});

test('invalid menu values do not call the renderer and invalid state is rejected', () => {
  const mod = viewer();
  mod._rs_set_upscale = () => { throw Error('Must not submit'); };
  for (const [mode, technique] of [[-1, 0], [6, 0], [2, 5], [NaN, 0], [1.5, 0]])
    assert.equal(selectUpscale(mod, mode, technique).ok, false);
  mod._rs_upscale_choice = () => 999;
  assert.throws(() => readUpscale(mod), /Invalid viewer upscaling state/);
});

test('starter reports at most four times a second, while a menu edit reports immediately', async () => {
  const source = await readFile(new URL('../starter/template/host/web/host.js', import.meta.url), 'utf8');
  const start = source.includes('let nextUpscaleReport') ? source.indexOf('let nextUpscaleReport') : source.indexOf('function reportUpscale');
  const report = source.slice(start, source.indexOf('// The game finds', start));
  let calls = 0;
  const select = { dataset: {}, replaceChildren() {}, add() {} }, status = {};
  const runtime = { _upscaleMenu: () => 1, _upscaleTechniques: () => 25, _upscaleChoice: () => 0,
    _upscaleStatus() { ++calls; return 0; }, UTF8ToString: () => 'Off' };
  const reportUpscale = runInNewContext(report + '\nreportUpscale;', { runtime,
    document: { getElementById: id => id === 'upscale-status' ? status : select }, Option: class {}, performance: { now: () => 0 } });
  for (let ms = 0; ms < 1000; ms += 10) reportUpscale(ms);
  assert.equal(calls, 4);
  reportUpscale(999, true);
  assert.equal(calls, 5);
  reportUpscale(1000);
  assert.equal(calls, 5);
  assert.equal(status.textContent, 'Off');
});

test('starter requests narrow FSR formats only when WebGPU offers them', async () => {
  for (const available of [false, true]) {
    const calls = [];
    const adapter = { features: new Set(available ? ['texture-formats-tier1'] : []),
      async requestDevice(options) { calls.push(options); return {}; } };
    assert.equal((await check({ gpu: { requestAdapter: async () => adapter }, secure: true })).ok, true);
    assert.deepEqual(calls[0].requiredFeatures, available ? ['texture-formats-tier1'] : []);
  }
  assert.equal((await check({ secure: true })).ok, false);
});

test('default starter does not prepare upscaling and browser menus fill techniques from support', async () => {
  const starter = new URL('../starter/template/', import.meta.url);
  const cmake = await readFile(new URL('CMakeLists.txt', starter), 'utf8');
  assert.match(cmake, /option\(GAME_UPSCALING[^\n]* OFF\)/);
  assert.match(cmake, /if\(GAME_UPSCALING\)[\s\S]*?cmake_language\(DEFER CALL raysynapse_stage_upscaling game\)[\s\S]*?endif\(\)/);
  assert(cmake.indexOf('DEFER CALL raysynapse_stage_upscaling') > cmake.indexOf('DEFER CALL raysynapse_stage_diffuse_grid'));
  const viewerCmake = await readFile(new URL('CMakeLists.txt', import.meta.url), 'utf8');
  assert(viewerCmake.indexOf('raysynapse_stage_upscaling(model-viewer)') > viewerCmake.indexOf('raysynapse_stage_lobes(model-viewer)'));
  const raster = await readFile(new URL('raster.hpp', starter), 'utf8');
  assert.match(raster, /#ifdef GAME_UPSCALING\s+q\.upscale = raysynapse::gpu::Upscale\{\}/);
  for (const file of [new URL('host/web/index.html', starter), new URL('web/index.html', import.meta.url)]) {
    const html = await readFile(file, 'utf8');
    for (const id of ['upscale-mode', 'upscale-technique', 'upscale-status']) assert.match(html, new RegExp(`id="${id}"`));
    assert.match(html, /Native anti-aliasing/);
    assert.doesNotMatch(html, /NVIDIA DLSS|AMD runtime/);
  }
});
