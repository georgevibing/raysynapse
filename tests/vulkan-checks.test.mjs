// SPDX-License-Identifier: MIT
// node --test tests/vulkan-checks.test.mjs. No GPU, builds or capture folders.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import {FailedCheck, runChecks} from './vulkan-checks.mjs';
import {compareHdr} from './vulkan-hdr.mjs';

const pass = name => ({name, check: () => 'ok'});
function fail(name, step, status = 1, signal = null) {
  return {name, check() {
    throw new FailedCheck(step, step + '.log', {status, signal, stderr: 'capture\r\nwrong pixel\r\n'});
  }};
}
const ignore = () => {};

test('default stops at the first failed profile and retains its diagnostic in JSON', () => {
  const result = runChecks([pass('shaders'), fail('sky', 'check-sky'), pass('fog')], false, ignore);
  assert.deepEqual(JSON.parse(JSON.stringify(result)), {
    failed: 1, total: 3, checks: [
      {name: 'shaders', status: 'passed', result: 'ok'},
      {name: 'sky', status: 'failed', result: 'check-sky failed (1). wrong pixel See check-sky.log',
        failure: {step: 'check-sky', log: 'check-sky.log', exitCode: 1, signal: null, detail: 'wrong pixel'}},
    ],
  });
});

test('--keep-going collects independent failures and runs the final diagnostics in order', () => {
  const reported = [];
  const jobs = [pass('shaders'), fail('sky', 'vulkan-sky', null, 'SIGABRT'), pass('fog'),
    fail('scatter', 'check-scatter', 2), pass('timing'), pass('window')];
  const result = runChecks(jobs, true, entry => reported.push(entry));
  assert.equal(result.failed, 2);
  assert.equal(result.total, jobs.length);
  assert.deepEqual(result.checks, reported);
  assert.deepEqual(reported.map(entry => entry.name), jobs.map(job => job.name));
  assert.equal(reported[1].failure.signal, 'SIGABRT');
  assert.equal(reported[3].failure.exitCode, 2);
});

test('--keep-going stops after a failed shared shader check', () => {
  const result = runChecks([{...fail('shaders', 'shaders'), setup: true}, pass('sky')], true, ignore);
  assert.equal(result.failed, 1);
  assert.equal(result.checks.length, 1);
});

test('--keep-going propagates launch, I/O and reporting errors', () => {
  const unexpected = () => assert.fail('should have stopped');
  const error = new Error('could not launch');
  const first = {name: 'sky', check() { throw error; }};
  const last = {name: 'timing', check: unexpected};
  assert.throws(() => runChecks([first, last], true, unexpected), error);
  assert.throws(() => runChecks([pass('sky'), last], true, () => { throw error; }), error);
});

test('passing checks report no failures in either mode', () => {
  for (const keepGoing of [false, true]) {
    const result = runChecks([pass('shaders'), pass('sky')], keepGoing, ignore);
    assert.equal(result.failed, 0);
    assert.equal(result.checks.length, result.total);
  }
});

test('the browser page draws every default profile except the native ones', () => {
  const runner = readFileSync(new URL('./vulkan-run.mjs', import.meta.url), 'utf8');
  const cmake = readFileSync(new URL('../engine/device/CMakeLists.txt', import.meta.url), 'utf8');
  const list = name => [...runner.match(new RegExp(`const ${name} = \\[([^\\]]*)\\]`))[1].matchAll(/'([^']+)'/g)].map(m => m[1]);
  const paged = [...cmake.matchAll(/^\s*_engine_compare_(?:program|pipeline)\((\S+) /gm)].map(m => m[1]);
  assert(paged.includes('compare') && paged.includes('clusters'));
  assert.deepEqual(list('profiles').filter(name => !paged.includes(name)), list('nativeOnly'));
});

test('raw HDR maps of two APIs part by one half-float step, and after the focus blur by two in a few values', () => {
  const step = 2 ** -10; // From 1 to 2.
  const differ = (name, values, steps) => {
    const scRGB = new Float32Array(288 * 192 * 3).fill(1.25), other = scRGB.slice();
    for (let i = 0; i < values; ++i) other[7 * i] += steps * step;
    compareHdr(new Map([[name, {scRGB: other}]]), new Map([[name, {scRGB}]]));
  };
  const scene = 'output-hdr-scene', focus = 'output-hdr-focus';
  differ(focus, 16, 2);
  assert.throws(() => differ(focus, 17, 1), /output-hdr-focus scRGB differed in more than 16 values/);
  assert.throws(() => differ(focus, 1, 3), /output-hdr-focus scRGB at RGB index 0 differed by more than 2 FP16 steps/);
  assert.throws(() => differ(focus, 1, NaN), /more than 2 FP16 steps/);
  differ(scene, 5000, 1);
  assert.throws(() => differ(scene, 1, 2), /output-hdr-scene scRGB at RGB index 0 differed by more than 1 FP16 step/);
});
