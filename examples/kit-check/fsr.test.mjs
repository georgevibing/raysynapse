// SPDX-License-Identifier: MIT
// Validate a saved reference capture without starting a player or changing any image gate.
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';

const sizes = { native: [320, 180], scale67: [215, 121], scale50: [160, 90] };
const frames = { pan: 120, occluder: 40, still: 120, trail: 40, slide: 40, skyline: 40, mirror: 40 };
const mark = 'AMD FSR 2.2.1 DX12';

function verify(steps, log) {
  const rows = new Map(steps.map(step => [step.name, step]));
  assert.equal(rows.size, steps.length, 'Duplicate sequence');
  for (const [mode, size] of Object.entries(sizes)) {
    for (const [event, count] of Object.entries(frames)) {
      if (event === 'mirror' && mode === 'native') continue; // Draws the stock resolve.
      const name = [event, mode, '1x'].join('-');
      const step = rows.get(name);
      assert.equal(step?.reference, mark, name);
      assert.equal(step.technique, 'reference', name);
      assert.deepEqual([step.mode, step.event, step.frames, step.samples, step.route], [mode, event, count, 1, 0]);
      assert.deepEqual(step.internal, size, name);
    }
  }
  const outlines = ['slide', 'skyline', 'mirror'];
  for (const control of ['reference-still-8', 'reference-still-16',
    ...['pan', ...outlines].flatMap(event => [event + '-single-1x', event + '-stock-1x']),
    ...[10, 20, 30, 39].map(tick => 'reference-light-' + tick),
    ...outlines.flatMap(event => [9, 14, 20, 27, 33, 39].map(tick => 'reference-' + event + '-' + tick))]) {
    assert(rows.has(control) && !rows.get(control).reference, control);
  }
  assert.equal(rows.size, 52);
  const expected = steps.filter(s => s.reference).map(s => s.internal.join('x'));
  const dispatches = [...log.matchAll(/FSR 2\.2\.1 DX12 dispatched view=0 (\d+x\d+) -> 320x180 jitter=\S+ ortho=1/g)];
  assert.deepEqual(dispatches.map(m => m[1]), expected, 'Missing or mismatched first dispatch');
  assert.match(log, /temporal NVIDIA GeForce RTX 4090/);
}

const dir = process.env.KIT_CHECK_FSR2_CAPTURE;
test('only marked, dispatched 1x temporal sequences carry the AMD reference label',
  { skip: !dir && 'Set KIT_CHECK_FSR2_CAPTURE to the saved comparison directory' }, () => {
    const { steps } = JSON.parse(readFileSync(join(dir, 'temporal.json'), 'utf8'));
    const log = readFileSync(dir + '.log', 'utf8');
    assert.equal(readFileSync(dir + '.err', 'utf8').trim(), '', 'D3D12 diagnostics');
    verify(steps, log);
    const files = new Set(readdirSync(dir).filter(name => name.endsWith('.png')));
    for (const step of steps)
      for (let i = 0; i < step.frames; i++)
        assert(files.delete(step.name + '-' + i + '.png'), step.name + ' frame ' + i);
    assert.equal(files.size, 0, 'Unexpected frames');
    assert.throws(() => verify(steps, log.replace('dispatched', 'skipped')), /first dispatch/);
    const mislabeled = structuredClone(steps);
    mislabeled.find(s => s.reference).technique = 'shared';
    assert.throws(() => verify(mislabeled, log), /1x/);
    const changed = structuredClone(steps);
    changed.find(s => s.mode === 'stock').reference = mark;
    assert.throws(() => verify(changed, log), /pan-stock-1x/);
    assert.throws(() => verify(steps.filter(s => s.name !== 'trail-scale50-1x'), log), /trail-scale50-1x/);
  });
