// SPDX-License-Identifier: MIT
// The wait for a page's programs without a browser: it ends when the page is quiet, and both faults end it too.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { PREPARATION, preparationWait } from './preparation.mjs';

const seconds = 1000;
// A page that builds two programs at a time and asks for the next when one arrives. A length of
// Infinity never arrives. later asks for one more program at that time.
function page(lengths, later = Infinity) {
  let now = 0, next = 0;
  const calls = [], queue = lengths[Symbol.iterator](), building = new Map();
  const ask = (at, ms) => {
    const call = { k: 'createRenderPipelineAsync', label: `program-${next++}`, at, ends: at + ms };
    calls.push(call);
    building.set(call, call.label);
  };
  const fill = at => { while (building.size < 2) { const { value, done } = queue.next(); if (done) break; ask(at, value); } };
  const advance = ms => {
    for (const until = now + ms; ;) {
      const first = [...building.keys()].filter(call => call.ends <= until).toSorted((a, b) => a.ends - b.ends)[0];
      if (later <= Math.min(until, first?.ends ?? Infinity)) { ask(later, seconds); later = Infinity; continue; }
      if (!first) { now = until; return; }
      first.done = first.ends - first.at;
      building.delete(first);
      fill(first.ends);
    }
  };
  fill(0);
  const window = { calls, building, get compiling() { return building.size; }, proof: { get compilations() { return calls.length; } },
    device: { queue: { onSubmittedWorkDone: async () => {} } },
    runtime: { _stepScriptGame: () => { advance(8); return 1; } } };
  return { window, performance: { now: () => now }, waitForTimeout: async ms => advance(ms), evaluate: async (run, value) => run(value) };
}
// The function of a script, with the page's own window and clock.
function own(script, name) {
  const source = readFileSync(new URL(script, import.meta.url), 'utf8').replaceAll('\r\n', '\n');
  const start = source.indexOf(`async function ${name}(`), end = source.indexOf('\n}\n', start);
  assert.ok(start >= 0 && end > start, `${script} has no ${name}`);
  return (at, limits) => new Function('preparationWait', 'window', 'performance', 'setTimeout', `${source.slice(start, end + 2)}\nreturn ${name};`)(
    () => preparationWait(limits), at.window, at.performance, done => done())(at);
}
const steady = own('./switch.mjs', 'steadyCreatesAfter'), prepared = own('./diagnostic.mjs', 'prepared');
const endless = function* () { for (;;) yield 9 * seconds; };

test('the limits leave room above a page that nobody has built before', () => {
  assert.ok(PREPARATION.mostMs >= 2 * 113 * seconds);
  assert.ok(PREPARATION.stuckMs >= 2 * 21 * seconds && PREPARATION.stuckMs < PREPARATION.mostMs);
});

for (const [name, run, length] of [['switch', steady, result => result.waitedMs], ['absent', prepared, result => result]]) {
  test(`${name}: waits for the last program, however long the queue is within its limit`, async () => {
    const quick = length(await run(page([])));
    assert.ok(quick < seconds, `an idle page waited ${quick} ms`);
    const at = page(Array(40).fill(10 * seconds)), waited = length(await run(at));
    assert.ok(waited >= 200 * seconds && waited < 202 * seconds, `waited ${waited} ms`);
    assert.equal(at.window.calls.length, 40);
    assert.ok(at.window.calls.every(call => call.done > 0));
  });
  test(`${name}: a program that never arrives fails by name`, async () => {
    await assert.rejects(run(page([seconds, 2 * seconds, Infinity, seconds])), /no program arrived for 60 s, still open: program-2$/);
  });
  test(`${name}: a queue that never ends fails and names what is open`, async () => {
    const at = page(endless());
    await assert.rejects(run(at), /still arriving after 240 s, still open: program-\d+, program-\d+$/);
    assert.ok(at.performance.now() < 242 * seconds);
  });
}

test('an answer may take as long as its programs, and a page at rest has its number of frames', async () => {
  const source = readFileSync(new URL('./diagnostic.mjs', import.meta.url), 'utf8').replaceAll('\r\n', '\n');
  const start = source.indexOf('async function within('), end = source.indexOf('\n}\n', start);
  assert.ok(start >= 0 && end > start);
  const run = (at, done) => {
    const drawn = [];
    const faultFrame = async (_, frame) => { drawn.push(frame); await at.waitForTimeout(12); return { frame, state: { built: at.window.building.size } }; };
    const within = new Function('preparationWait', 'faultFrame', 'window', 'performance', `${source.slice(start, end + 2)}\nreturn within;`)(
      preparationWait, faultFrame, at.window, at.performance);
    return within(at, 100, 80, done(at), 'the answer').then(row => ({ row, drawn }), error => ({ error, drawn }));
  };
  const late = await run(page(Array(6).fill(9 * seconds)), at => () => at.window.building.size === 0);
  assert.equal(late.row.state.built, 0);
  assert.ok(late.drawn.length > 2000 && Math.max(...late.drawn) === 179);
  const never = await run(page([]), () => () => false);
  assert.match(never.error.message, /^the answer: {"built":0}$/);
  assert.ok(never.drawn.length <= 82, `${never.drawn.length} frames`);
  const stuck = await run(page([Infinity]), () => () => false);
  assert.match(stuck.error.message, /still open: program-0$/);
});

test('a program in the second after the wait is still reported', async () => {
  assert.deepEqual((await steady(page([seconds]))).names, []);
  assert.deepEqual((await steady(page([seconds], 2.2 * seconds))).names, ['createRenderPipelineAsync program-1']);
});
