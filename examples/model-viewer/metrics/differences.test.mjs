import test from 'node:test';
import assert from 'node:assert/strict';
import { createComparison } from './differences.mjs';

function frame(w, h, pixels = []) {
  const buf = new Uint8Array(w * h * 4);
  for (const [x, y, r, g, b, a = 255] of pixels) buf.set([r, g, b, a], (y * w + x) * 4);
  return buf;
}

test('identical frames, -0 tick, exact RMS, strict >2/>64 counts and alpha exclusion', () => {
  const same = createComparison(2, 2);
  const f1 = frame(2, 2, [[0, 0, 12, 34, 56, 0], [1, 1, 200, 100, 50, 17]]);
  const f2 = frame(2, 2, [[0, 0, 12, 34, 56, 255], [1, 1, 200, 100, 50, 200]]);
  same.push(-0, f1, f2); same.push(1, f1, f2);
  const r0 = same.report();
  assert.deepEqual(r0, { width: 2, height: 2, frames: 2, peak: 0, rms: 0, over2: 0, over64: 0, worst: [] });
  assert.equal(JSON.stringify(r0), JSON.stringify(same.report()));
  assert.equal('accepted' in r0 || 'pass' in r0, false);

  const cmp = createComparison(2, 2);
  const a = new Uint8Array([10, 20, 30, 0, 10, 20, 30, 10, 100, 100, 100, 20, 200, 10, 200, 30]);
  const b = new Uint8Array([12, 18, 32, 255, 7, 20, 30, 200, 36, 164, 36, 150, 200, 75, 135, 100]);
  cmp.push(0, a, b);
  assert.deepEqual(cmp.report(), {
    width: 2, height: 2, frames: 1, peak: 65, rms: Math.sqrt(20759 / 12), over2: 3, over64: 1,
    worst: [{ tick: 0, x: 1, y: 1, peak: 65, a: [200, 10, 200], b: [200, 75, 135] }],
  });
});

test('first row-major peak, worst cap, earlier-tick tie-break and isolated spike', () => {
  const cmp = createComparison(3, 2, 2), z = frame(3, 2);
  [
    z, frame(3, 2, [[2, 0, 40, 0, 0], [0, 1, 0, 40, 0], [1, 1, 0, 0, 40]]),
    frame(3, 2, [[1, 1, 0, 40, 0]]), frame(3, 2, [[0, 0, 0, 0, 40]]),
    frame(3, 2, [[1, 0, 0, 90, 0], [2, 0, 90, 0, 0]]), frame(3, 2, [[0, 1, 90, 0, 0]]),
    frame(3, 2, [[0, 0, 10, 0, 0]]),
  ].forEach((f, t) => cmp.push(t, z, f));
  assert.deepEqual(cmp.report(), {
    width: 3, height: 2, frames: 7, peak: 90, rms: Math.sqrt(32400 / 126), over2: 9, over64: 3,
    worst: [
      { tick: 4, x: 1, y: 0, peak: 90, a: [0, 0, 0], b: [0, 90, 0] },
      { tick: 5, x: 0, y: 1, peak: 90, a: [0, 0, 0], b: [90, 0, 0] },
    ],
  });

  const spike = createComparison(16, 16, 4);
  spike.push(0, frame(16, 16), frame(16, 16, [[11, 7, 209, 0, 0]]));
  const sr = spike.report();
  assert(sr.rms < 10 && sr.peak === 209 && sr.over64 === 1);
  assert.deepEqual(sr.worst, [{ tick: 0, x: 11, y: 7, peak: 209, a: [0, 0, 0], b: [209, 0, 0] }]);
});

test('RGBA subarrays, overlapping views, aliasing and report mutation isolation', () => {
  const backing = new Uint8Array(64).fill(0xee);
  const sa = backing.subarray(7, 23).fill(0), sb = backing.subarray(29, 45).fill(0);
  sa.set([10, 20, 30, 0], 12); sb.set([10, 20, 100, 255], 12);
  const sub = createComparison(2, 2);
  sub.push(0, sa, sb);
  assert.deepEqual(sub.report().worst, [{ tick: 0, x: 1, y: 1, peak: 70, a: [10, 20, 30], b: [10, 20, 100] }]);

  const shared = new Uint8Array(20); shared[4] = 5;
  const ov = createComparison(2, 2);
  ov.push(0, shared.subarray(0, 16), shared.subarray(4, 20));
  assert.equal(ov.report().peak, 5); assert.equal(ov.report().over2, 2);

  const cmp = createComparison(2, 2, 2);
  const a = frame(2, 2, [[1, 0, 10, 20, 30]]), b = frame(2, 2, [[1, 0, 130, 20, 30]]);
  cmp.push(0, a, a); cmp.push(1, a, b); a.fill(0); b.fill(0); cmp.push(2, a, b);
  const first = cmp.report();
  first.worst[0].a[0] = 255;
  first.worst.push({ tick: 99, x: 0, y: 0, peak: 255, a: [0, 0, 0], b: [255, 0, 0] });
  assert.deepEqual(cmp.report().worst, [{ tick: 1, x: 1, y: 0, peak: 120, a: [10, 20, 30], b: [130, 20, 30] }]);
});

test('invalid inputs, safe sum-of-squares pixel bound and 3600-frame bound without mutation', () => {
  for (const [w, h] of [[0, 2], [2, 0], [-1, 2], [1.5, 2], [NaN, 2], ['2', 2], [4096, 4096], [12825836, 1]])
    assert.throws(() => createComparison(w, h), RangeError);
  for (const limit of [0, -1, 1.5, NaN, Infinity, 1025, '8', null])
    assert.throws(() => createComparison(2, 2, limit), RangeError);
  assert.doesNotThrow(() => createComparison(12825835, 1));

  const cmp = createComparison(2, 2), ok = new Uint8Array(16);
  assert.throws(() => cmp.report(), RangeError);
  for (const bad of [1, -1, 0.5, NaN, '0', null, undefined]) assert.throws(() => cmp.push(bad, ok, ok), RangeError);
  for (const buf of [null, [], new ArrayBuffer(16), new Uint8ClampedArray(16), new Uint16Array(16)]) {
    assert.throws(() => cmp.push(0, buf, ok), TypeError);
    assert.throws(() => cmp.push(0, ok, buf), TypeError);
  }
  assert.throws(() => cmp.push(0, new Uint8Array(12), ok), RangeError);
  assert.throws(() => cmp.push(0, ok, new Uint8Array(20)), RangeError);
  cmp.push(-0, ok, ok);
  for (const [t, buf] of [[0, ok], [2, ok], [1, new Uint8Array(15)]])
    assert.throws(() => cmp.push(t, buf, ok), RangeError);
  cmp.push(1, ok, ok);
  assert.equal(cmp.report().frames, 2);

  const max = createComparison(1, 1), px = new Uint8Array(4);
  for (let t = 0; t < 3600; t++) max.push(t, px, px);
  assert.throws(() => max.push(3600, px, px), RangeError);
  assert.equal(max.report().frames, 3600);
});
