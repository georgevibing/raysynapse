// SPDX-License-Identifier: MIT
// node --test tests/vulkan-checks.test.mjs. No GPU, builds or capture folders.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import {FailedCheck, runChecks} from './vulkan-checks.mjs';
import {blendInCodes, compareHdr, half} from './vulkan-hdr.mjs';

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

test('a browser blends over the codes of its HDR canvas, and its raw map parts by one step of a code', () => {
  const blue = [0, 0, 1], green = [0, 1, 0];
  assert.deepEqual(half(blue, green, true), [0, 128, 128]);
  assert.deepEqual(half(blue, green, false), [0, 188, 188]);
  const native = {width: 2, height: 1, data: Uint8Array.of(0, 188, 188, 255, 0, 188, 188, 255), white: 2,
    scRGB: Float32Array.of(0, 1, 1, .5, .5, .5), blends: x => x === 0 && [blue, green]};
  assert.deepEqual([...blendInCodes(native).data], [0, 128, 127, 255, 0, 188, 188, 255]);
  const code = v => 1.055 * v ** (1 / 2.4) - .055, linear = v => ((v + .055) / 1.055) ** 2.4;
  const step = 2 ** -11, held = Math.round(code(.25) / step) * step; // From a half to 1.
  const differ = (at, steps) => {
    const scRGB = native.scRGB.slice();
    scRGB[at] = 2 * linear(held + steps * step);
    compareHdr(new Map([['output-hdr-scene', {scRGB, white: 2}]]), new Map([['output-hdr-scene', native]]), true);
  };
  for (const steps of [-1, 0, 1]) differ(4, steps);
  differ(1, 100); // Blended, so the PNG compares it.
  // The rows of both go from the top down, so a blended first row leaves the second one to the raw map.
  const rows = {width: 1, height: 2, white: 1, scRGB: Float32Array.of(0, 1, 1, .5, .5, .5), blends: (x, y) => y === 0 && [blue, green]};
  const raw = at => {
    const scRGB = rows.scRGB.slice();
    scRGB[at] = .75;
    compareHdr(new Map([['output-hdr-hud', {scRGB, white: 1}]]), new Map([['output-hdr-hud', rows]]), true);
  };
  raw(1);
  assert.throws(() => raw(4), /output-hdr-hud canvas code at RGB index 4 /);
  for (const steps of [-2, 2, NaN])
    assert.throws(() => differ(4, steps), /output-hdr-scene canvas code at RGB index 4 differed by more than 1 FP16 step/);
});
