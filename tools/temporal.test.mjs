// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import { W, H, brightTrail, peakDifference, flash, panMetrics, panMisses } from '../examples/kit-check/temporal.mjs';

const image = () => ({ width: W, height: H, data: new Uint8Array(W * H * 4) });
const at = (x, y) => 4 * (y * W + x);

test('a dark wall must really be covered, then clear three frames after the reveal', () => {
  const shots = Array.from({ length: 40 }, image);
  const dark = image();
  assert.throws(() => brightTrail(shots, dark), /bright/);
  for (const [i, shot] of shots.entries())
    for (let y = 154; y < 170; ++y)
      shot.data.fill(220, at(176 + 4 * i, y), at(192 + 4 * i, y));
  // Last covered at 6, uncovered at 7. A stale blue sample at 10 must fail.
  const blue = at(200, 160) + 2;
  shots[9].data[blue] = 220;
  shots[10].data[blue] = 2;
  assert.equal(brightTrail(shots, dark).peak, 2);
  shots[10].data[blue] = shots[6].data[blue];
  assert.equal(brightTrail(shots, dark).peak, 220);
});

test('still comparison catches a three-code error anywhere in RGB at output resolution', () => {
  const a = image(), b = image();
  b.data.fill(255, 3, 4);
  assert.equal(peakDifference(a, b), 0);
  b.data[at(W - 1, H - 1) + 1] = 3;
  assert.equal(peakDifference(a, b), 3);
  assert.throws(() => peakDifference(a, { ...b, width: W / 2 }), /320/);
});

test('dark-card flash checks the first scored pair, border and flat interior separately', () => {
  const shots = Array.from({ length: 64 }, () => new Uint8Array(W * H));
  shots[7][109 * W + 200] = 78;
  shots[63][179 * W + 289] = 4;
  shots[11][160 * W + 220] = 1;
  assert.deepEqual(flash(shots), { top: 78, bottom: 4, inside: 1 });
});

test('the pan uses differences against each chosen reference and rejects disappearing lines', () => {
  const blank = new Uint8Array(W * H), line = blank.slice();
  line[0] = 16;
  const ref = i => i % 2 ? blank : line;
  const test = Array.from({ length: 120 }, (_, i) => ref(i));
  const exact = panMetrics(test, ref);
  assert.deepEqual(exact, { rms: 0, contrast: 1, missing: 0 });
  const lost = panMetrics(test.fill(blank), ref);
  assert.equal(lost.missing, 56);
  assert.equal(lost.contrast, 0);
  assert.equal(lost.rms, 16 / Math.sqrt(W * H));
  assert.deepEqual(panMisses({ ...exact, ratio: .7, contrast: .9 }), []);
  assert.equal(panMisses({ ...lost, ratio: 1 }).length, 3);
});
