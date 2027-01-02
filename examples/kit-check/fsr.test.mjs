// SPDX-License-Identifier: MIT
// Validate the splices of the reference build and a saved capture without starting a player or changing any image gate.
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
    ...outlines.flatMap(event => [9, 14, 20, 27, 33, 39].map(tick => 'reference-' + event + '-' + tick)),
    ...['start', 'leave'].flatMap(event => [15, 17, 19].map(tick => 'reference-' + event + '-' + tick))]) {
    assert(rows.has(control) && !rows.get(control).reference, control);
  }
  assert.equal(rows.size, 58);
  const expected = steps.filter(s => s.reference).map(s => s.internal.join('x'));
  const dispatches = [...log.matchAll(/FSR 2\.2\.1 DX12 dispatched view=0 (\d+x\d+) -> 320x180 jitter=\S+ ortho=1/g)];
  assert.deepEqual(dispatches.map(m => m[1]), expected, 'Missing or mismatched first dispatch');
  assert.match(log, /temporal NVIDIA GeForce RTX 4090/);
}

// fsr.cmake stops when a line that it extends is gone or stands twice, but only a reference build configures it.
function splices(adapter, transport) {
  const lines = [...adapter.matchAll(/^ *kit_fsr_insert\(("(?:[^"\\]|\\.)*")/gm)].map(m => JSON.parse(m[1]));
  assert.equal(lines.length, adapter.match(/^ *kit_fsr_insert\(/gm)?.length, 'Quote the line of every splice');
  for (const line of lines)
    assert.equal(transport.split(line).length - 1, 1, 'Update fsr.cmake. Expected exactly one ' + line);
  return lines;
}

test('every splice of the AMD reference build finds its line in the Direct3D 12 backend', () => {
  const read = path => readFileSync(new URL(path, import.meta.url), 'utf8').replaceAll('\r\n', '\n');
  const adapter = read('fsr.cmake'), transport = read('../../raysynapse/device/d3d12/transport.cpp');
  const lines = splices(adapter, transport);
  assert(lines.some(line => line.startsWith('.frame = ')), 'One splice changes what the resolve reads');
  for (const line of lines) {
    assert.throws(() => splices(adapter, transport.replace(line, 'renamed')), /Update fsr\.cmake/, line);
    assert.throws(() => splices(adapter, transport + line), /Update fsr\.cmake/, line);
  }
});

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
