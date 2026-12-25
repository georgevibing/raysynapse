// The arithmetic behind ./dev measure. No player runs here.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { compareRuns, formatMeasureText, judge, judgeBudget, keptFolder, median, outside, readRun, runMeasure } from './measure.mjs';
import { parse } from './run.mjs';

const row = (name, depth, ms, wait) => ({ name, depth, ms, ...(wait ? { wait } : {}) });
const run = (cpu, gpu, parts = {}) => ({ frame: { medianMs: 10, p95Ms: 12, p99Ms: 14 }, cpu: { medianMs: cpu, p95Ms: cpu * 1.2, p99Ms: cpu * 2 }, gpu: gpu && { medianMs: gpu, p95Ms: gpu * 1.2, p99Ms: gpu * 2 }, hitches: 0, parts });

test('a run comes from the table of the profiler, without the first frames', () => {
  const table = 'frame,ms,cpu_ms,gpu_ms,hitch,"Bodies, awake"\n1,90,80,70,1,4\n2,10,2,4,0,4\n3,12,3,,0,4\n4,40,4,6,1,4\n';
  const summary = { game: [row('Update', 0, 1), row('Physics', 1, 0.5), row('Wait', 0, 3, true)], graphics: [row('Shadows', 0, 2)] };
  const got = readRun({ table, summary, warm: 1 });
  assert.equal(got.frames, 3);
  assert.deepEqual(got.cpu, { medianMs: 3, p95Ms: 4, p99Ms: 4 });
  assert.deepEqual(got.gpu, { medianMs: 5, p95Ms: 6, p99Ms: 6 });
  assert.equal(got.hitches, 1);
  assert.deepEqual(got.parts, { 'cpu: Update': 1, 'cpu: Update > Physics': 0.5, 'gpu: Shadows': 2 });
  // A computer that cannot time its graphics card says so and never says 0.
  assert.equal(readRun({ table: 'frame,ms,cpu_ms,gpu_ms,hitch\n1,10,2,,0\n', summary: {}, warm: 0 }).gpu, null);
  assert.throws(() => readRun({ table: 'frame,ms,cpu_ms,gpu_ms,hitch\n1,10,2,,0\n', summary: {}, warm: 5 }), /no frames/);
  assert.throws(() => readRun({ table: 'a,b\n1,2\n', summary: {} }), /unknown table/);
});

test('it is slower only when the whole range is, and by more than the tolerance', () => {
  assert.equal(median([3, 1, 2]), 2);
  assert.equal(median([4, 1, 2, 3]), 2.5);
  // The range of the sign test: all of six, all but the ends of nine and so on.
  assert.deepEqual([3, 5, 6, 8, 9, 12, 15, 20].map(outside), [0, 0, 0, 0, 1, 2, 3, 5]);
  const before = [4, 4.05, 4.1, 4.02, 4.08, 4.03], times = (...by) => before.map((value, i) => value * by[i % by.length]);
  assert.equal(judge(before, times(1.2, 1.15, 1.1)).verdict, 'slower');
  assert.equal(judge(before, times(0.8, 0.85, 0.9)).verdict, 'faster');
  assert.equal(judge(before, times(1.01, 0.99, 1.02)).verdict, 'same');
  assert.equal(judge(before, [...times(1.2).slice(0, 5), 3.9]).verdict, 'cannot tell', 'one pair says otherwise');
  assert.equal(judge(before, times(1.02, 1.03, 1.09)).verdict, 'cannot tell', 'slower, but perhaps by less than the tolerance');
  assert.equal(judge([0.02, 0.021, 0.022], [0.04, 0.041, 0.042]).verdict, 'same', 'twice almost nothing is almost nothing');
  assert.equal(judge(before, times(1.2, 1.15), 50).verdict, 'same', 'a larger tolerance');
  // The computer became warm: both take half as long again at the end. Only the neighbour counts.
  const warm = [1, 1.1, 1.2, 1.3, 1.4, 1.5];
  assert.equal(judge(before.map((value, i) => value * warm[i]), before.map((value, i) => value * warm[i] * 1.01)).verdict, 'same');
  assert.equal(judge(before.map((value, i) => value * warm[i]), before.map((value, i) => value * warm[i] * 1.1)).verdict, 'slower');
});

test('a comparison names the parts that changed', () => {
  const before = [], now = [];
  for (let i = 0; i < 6; ++i) {
    const heat = 1 + i / 20;
    before.push(run(2 * heat, 6 * heat, { 'gpu: Shadows': heat, 'gpu: Bloom': 0.5, 'cpu: Update': 1 + (i % 2) / 5 }));
    now.push(run(2 * heat, 7 * heat, { 'gpu: Shadows': 2 * heat, 'gpu: Fog': 0.2, 'cpu: Update': 1.1 }));
  }
  const { verdict, metrics, parts } = compareRuns(before, now);
  assert.equal(verdict, 'slower');
  assert.deepEqual(metrics.map((metric) => metric.verdict), ['same', 'same', 'slower', 'slower']);
  assert.deepEqual(parts.map((part) => part.name), ['gpu: Shadows', 'gpu: Bloom', 'gpu: Fog']);
  // Without a clock in the graphics card only the processor is compared.
  assert.equal(compareRuns(before.map((each) => ({ ...each, gpu: null })), now).metrics.length, 2);
  assert.equal(compareRuns(before, before).verdict, 'same');
  // Slow frames that jump about leave the answer alone.
  const jumpy = before.map((each, i) => ({ ...each, cpu: { ...each.cpu, p95Ms: each.cpu.p95Ms * (i % 2 ? 2 : 0.5) } }));
  assert.equal(compareRuns(before, jumpy).metrics[1].verdict, 'cannot tell');
  assert.equal(compareRuns(before, jumpy).verdict, 'same');
});

test('a budget holds for the processor and for the graphics card', () => {
  const runs = [run(2, 6), run(2.1, 6.4), run(2.2, 6.2)];
  assert.deepEqual(judgeBudget(runs, 16), { ms: 16, verdict: 'inside', worstMs: 7.44 });
  assert.equal(judgeBudget(runs, 7).verdict, 'over');
  assert.equal(judgeBudget(runs, 7.4).verdict, 'cannot tell');
});

test('a build that nobody kept is named before anything is built', async (t) => {
  const folder = mkdtempSync(join(tmpdir(), 'rs-measure-'));
  t.after(() => rmSync(folder, { recursive: true, force: true }));
  const none = await runMeasure(folder, {}, { web: true, against: 'before' });
  assert.deepEqual([none.ok, none.stage, none.problems[0].code], [false, 'measure', 'RS-MEASURE-KEPT']);
  assert.match(none.problems[0].message, /None is kept yet/);
  mkdirSync(keptFolder(folder, 'web', 'monday'), { recursive: true });
  assert.match((await runMeasure(folder, {}, { web: true, against: 'before' })).problems[0].message, /Kept: monday/);
  const short = await runMeasure(folder, {}, { web: true, input: '[{"wait":true,"frames":20}]' });
  assert.match(short.problems[0].message, /20 frames.*needs 120|RS-SHOT/);
});

test('the command line knows its options', () => {
  const got = parse(['measure', '--web', '--runs', '7', '--keep', 'a', '--against', 'b.1', '--budget', '16.6', '--tolerance', '3'], 'linux');
  assert.deepEqual([got.command, got.runs, got.keep, got.against, got.budget, got.tolerance], ['measure', 7, 'a', 'b.1', 16.6, 3]);
  assert.throws(() => parse(['measure', '--runs', '2'], 'linux'), /--runs/);
  assert.throws(() => parse(['measure', '--keep', '../x'], 'linux'), /--keep/);
  assert.throws(() => parse(['measure', '--against', 'a', '--runs', '5'], 'linux'), /--runs 6 or more/);
  assert.throws(() => parse(['measure', '--all'], 'linux'), /--all only applies to check/);
});

test('the text says what was not measured', () => {
  const times = { medianMs: 1, p95Ms: 2, p99Ms: 3 };
  const text = formatMeasureText({ runs: 5, frames: 600, width: 1280, height: 720, quality: 'high', adapter: 'apple', cpu: times, gpu: null, frame: times, problems: [], outDir: '/x' });
  assert.match(text, /Graphics card\s+not measured here/);
});
