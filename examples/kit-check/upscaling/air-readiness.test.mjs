// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';

const read = file => readFileSync(join(import.meta.dirname, file), 'utf8').replaceAll('\r\n', '\n');
const air = read('effects-air.hpp'), cpp = read('diagnostic.cpp'), launcher = read('diagnostic.mjs');
function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  const open = source.indexOf('{', start + signature.length);
  let depth = 1;
  for (let at = open + 1; at < source.length; ++at) {
    if (source[at] === '{') ++depth;
    if (source[at] === '}' && --depth === 0) return source.slice(open + 1, at);
  }
  assert.fail(`Unclosed ${signature}`);
}
function readiness(source) {
  const text = body(source, 'bool diagnosticReady()');
  assert.match(text, /if\(!pipeline\) return false;/);
  const expression = [...text.matchAll(/return ([^;]+);/g)].at(-1)?.[1];
  assert.ok(expression);
  return new Function('compiling', 'preparing', 'heldLastPicture', 'cloudsComing', `return ${expression
    .replaceAll('pipeline->compiling()', 'compiling').replaceAll('state.', '')
    .replaceAll('pipeline->openSkyState().', '')};`);
}
function checkReadiness(source) {
  const ready = readiness(source);
  for (let bits = 0; bits < 16; ++bits) {
    const values = [1, 2, 4, 8].map(bit => Boolean(bits & bit));
    assert.equal(ready(...values), bits === 0, `readiness flags ${bits}`);
  }
}
test('shared readiness rejects cloud preparation independently of camera/provider preparation', () => {
  checkReadiness(cpp);
  assert.throws(() => checkReadiness(cpp.replace('&&\n           !pipeline->openSkyState().cloudsComing', '')));
  const report = body(cpp, 'const char* diagnosticReport()');
  for (const term of ['diagnosticReady()', 'pipeline->openSkyState().cloudsComing', 'pipeline->openSkyState().reason'])
    assert.ok(report.includes(term), term);
});

test('cloud scenes require FSR and separately exercise camera turn and tenfold cloud motion', () => {
  for (const prefix of ['clouds', 'high-clouds']) {
    const high = prefix === 'high-clouds';
    const calls = new Map([
      ['', `clouds(f, ${high});`], ['-slow-turn', `clouds(f, ${high}, .0025f);`],
      ['-fast-turn', `clouds(f, ${high}, .025f);`], ['-fast-drift', `clouds(f, ${high}, 0, 10);`],
    ]);
    for (const [suffix, call] of calls) {
      const signature = `{.name = "${prefix}${suffix}"`;
      const start = air.indexOf(signature);
      assert.ok(start >= 0, signature);
      const end = air.indexOf('\n        {.name', start + signature.length);
      const scene = air.slice(start, end < 0 ? undefined : end);
      assert.ok(scene.includes(call), call);
      assert.doesNotMatch(scene, /\.fallback\s*=/);
    }
  }
});

function cloudClock(source) {
  const text = body(source, 'inline void clouds(');
  const expression = name => {
    const value = text.match(new RegExp(`${name} = ([^;]+);`))?.[1];
    assert.ok(value, name);
    return value.replaceAll('f.frame', 'frame').replace(/double\(/g, 'Number(');
  };
  const step = new Function('frame', `return ${expression('step')};`);
  const elapsed = new Function('step', `return ${expression('elapsed')};`);
  const sample = new Function('elapsed', 'speed', `return [${['sky.time', 'sky.driftX', 'sky.driftZ'].map(expression).join(',')}];`);
  return (frame, speed) => sample(elapsed(step(frame)), speed);
}
test('warmup and captured cloud clocks never rewind; tenfold speed keeps the same first picture', () => {
  const clock = cloudClock(air);
  assert.deepEqual(clock(0, 1), clock(1, 1));
  assert.deepEqual(clock(1, 1), clock(1, 10));
  assert.deepEqual(clock(1, 1), [20, 240, 60]);
  for (const speed of [1, 10]) {
    let prior = clock(1, speed);
    for (const frame of [...Array(400).fill(1), ...Array.from({ length: 40 }, (_, i) => i + 1)]) {
      const current = clock(frame, speed);
      current.forEach((value, i) => assert.ok(value >= prior[i]));
      prior = current;
    }
  }
  const first = clock(1, 1), ordinary = clock(40, 1), fast = clock(40, 10);
  first.forEach((value, i) => assert.ok(Math.abs((fast[i] - value) - 10 * (ordinary[i] - value)) < 1e-10));
});

function effectRunner(source) {
  const marker = 'const row=rows[kind]=await page.evaluate(async({index,mode,technique,kind,reflection,captures})=>';
  const code = body(source, marker);
  const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;
  return new AsyncFunction('window', 'document', 'setTimeout', 'performance', '{index,mode,technique,kind,reflection,captures}', code);
}
async function runEffect({ cloudsUntil = 20, cloudAgain = 0, compilingUntil = 0 } = {}) {
  const calls = [], captures = [];
  let count = 0, measured = false, current, clock = 0;
  const runtime = {
    _diagnosticEffect: () => 1, _diagnosticBegin: () => 1, _diagnosticError: () => 'mock failure',
    UTF8ToString: value => value,
    _diagnosticFrame(frame, width, height, flags) {
      if (count && flags === 1) measured = true;
      ++count; calls.push({ frame, flags, measured });
      const cloudsComing = !measured ? count <= cloudsUntil : frame === cloudAgain;
      current = { ready: !cloudsComing, cloudsComing, cloudReason: '', state: { heldLastPicture: false } };
      return 1;
    },
    _diagnosticReport: () => JSON.stringify(current),
    _diagnosticCompiling: () => Number(count <= compilingUntil),
  };
  const window = { runtime, sheets: {}, proof: { compilations: 3 }, device: { queue: { onSubmittedWorkDone: async () => {} } } };
  const document = {
    querySelector: () => ({}),
    createElement: () => ({ getContext: () => ({ drawImage: () => captures.push(calls.at(-1).frame) }) }),
  };
  const result = await effectRunner(launcher)(window, document, done => done(), { now: () => clock += 100 },
    { index: 0, mode: 2, technique: 3, kind: 'fsr', reflection: false, captures: [8, 24, 40] });
  return { result, calls, captures };
}
test('effect counting waits for cloud readiness and twelve quiet frames without advancing its clock', async () => {
  const { result, calls, captures } = await runEffect();
  assert.equal(result.warm, 32);
  assert.deepEqual(calls.slice(0, 32).map(call => call.frame), Array(32).fill(1));
  assert.deepEqual(calls.slice(32).map(call => call.frame), Array.from({ length: 40 }, (_, i) => i + 1));
  assert.deepEqual(captures, [8, 24, 40]);
  assert.equal(result.cloudsComing, false);
});
test('missing clouds cannot time out into counted pictures, and later preparation fails visibly', async () => {
  await assert.rejects(runEffect({ cloudsUntil: 1000 }), /did not become ready within 60 seconds/);
  await assert.rejects(runEffect({ cloudAgain: 8 }), /stopped being ready at frame 8/);
});
test('effect counting waits for programs that the browser still builds in the background', async () => {
  const { result, calls } = await runEffect({ compilingUntil: 50 });
  assert.equal(result.warm, 62);
  assert.ok(calls.slice(0, 62).every(call => call.frame === 1));
});
