import { coverageTrial, selectionReport } from './selection.mjs';
import assert from 'node:assert/strict';
import test from 'node:test';
import { captureReference, geometryCapture, makeBloomCases } from './area.mjs';
import { buildBloomField } from './harness.mjs';
import { buildReferenceSuite, bloomExtract, bloomIndex, bloomWeight, measureBloomPoint } from '../finish-oracle.mjs';
import { evaluateScene, sampleScene } from '../coverage-probe.mjs';
import { AREA_GATES, AREA_H, AREA_INTENSITY, AREA_W, areaCases, evaluateArea } from './area-oracle.mjs';

const close = (a, b, tol = 1e-12) => assert.ok(Math.abs(a - b) < tol, `${a} != ${b}`);

// Build a 21x16x3 readback field from coverage-probe's 4x MSAA sample lanes.
function makeField(def, Typed = Float64Array) {
  const { lanes } = sampleScene([{ cx: def.cx, cy: def.cy, size: def.size, rgb: [1, 1, 1], alpha: 1 }]);
  const lum = AREA_INTENSITY * def.opacity, sEx = bloomExtract([lum, lum, lum], 1)[0], n = AREA_W * AREA_H;
  const masks = new Uint8Array(n), post = new Float64Array(n), per = new Float64Array(n), out = new Typed(n * 3);
  for (let i = 0; i < n; i++) {
    let m = 0, k = 0;
    lanes[i].forEach((s, b) => { if (s.rgb[0] > 0) { m |= 1 << b; k++; } });
    const avg = lum * (k / 4);
    masks[i] = m; post[i] = bloomExtract([avg, avg, avg], 1)[0]; per[i] = sEx * (k / 4);
  }
  for (let y = 0; y < AREA_H; y++) for (let x = 0; x < AREA_W; x++) {
    let r = 0, g = 0;
    for (let dy = -2; dy <= 2; dy++) for (let dx = -2; dx <= 2; dx++) {
      const w = bloomWeight(dy) * bloomWeight(dx), s = bloomIndex(y + dy, AREA_H) * AREA_W + bloomIndex(x + dx, AREA_W);
      r += post[s] * w; g += per[s] * w;
    }
    const o = (y * AREA_W + x) * 3;
    out[o] = r; out[o + 1] = g; out[o + 2] = masks[y * AREA_W + x];
  }
  return out;
}

test('areaCases covers default and dense transforms with unique matching IDs', () => {
  const base = areaCases(), dense = areaCases(true);
  assert.deepEqual(base, areaCases(false));
  assert.equal(base.length, 256); assert.equal(new Set(base.map((c) => c.id)).size, 256);
  for (let i = 0; i < base.length; i++) {
    const b = base[i], d = dense[i], s = b.size === 2 ? 4 : 8;
    assert.equal(b.scale, 1); assert.equal(d.id, b.id); assert.equal(d.scale, s);
    assert.equal(d.opacity, b.opacity); assert.equal(d.size, b.size * s);
    close(d.cx, 10 + (b.cx - 6.5) * s); close(d.cy, 7.5 + (b.cy - 8.5) * s);
  }
  assert.throws(() => areaCases(1), RangeError);
});

test('matches binned oracle, coverage-probe and scaled dense evaluation', () => {
  const half = { cx: 6.5, cy: 8, size: 1, opacity: 1 };
  const hRes = evaluateArea(half, makeField(half, Float32Array)), binned = measureBloomPoint(6.5, 8, [8, 8, 8]);
  assert.equal(hRes.coverage, 1); close(hRes.targetEnergy, binned.supersampledEnergy);
  close(hRes.post.energy, binned.gridEnergy, 1e-5); close(hRes.post.relativeError, 13 / 77, 1e-5);
  close(hRes.perSample.energy, 56 / 15, 1e-5); close(hRes.perSample.centroidError, 0, 1e-5);
  assert.ok(hRes.maskResidual <= AREA_GATES.maxMaskResidual);

  const frac = { cx: 6.25, cy: 8.125, size: 2, opacity: 0.5 }, fRes = evaluateArea(frac, makeField(frac));
  const ref = evaluateScene([{ cx: frac.cx, cy: frac.cy, size: frac.size, rgb: [8, 8, 8], alpha: 0.5 }], 1).nonlinear;
  close(fRes.post.energy, ref.postAverage4x.measured); close(fRes.perSample.energy, ref.perSample4x.measured);
  close(fRes.perSample.centroidError, ref.perSample4x.centroidErrorPx); close(fRes.maskResidual, 0);

  const d1 = areaCases(true).find((c) => c.id === 'horiz_s1_o1_p0'), d2 = areaCases(true).find((c) => c.id === 'horiz_s2_o1_p0');
  assert.equal(evaluateArea(d1, makeField(d1)).coverage, 64);
  const dRes = evaluateArea(d2, makeField({ ...d2, cx: d2.cx + 1 }));
  assert.equal(dRes.expectedCoverage, 64); assert.equal(dRes.coverage, 64);
  close(dRes.perSample.relativeError, 0); close(dRes.perSample.centroidError, 1); close(dRes.maskResidual, 0);
});

test('detects missing coverage, injected residuals, zero target and malformed inputs', () => {
  const misses = areaCases().filter((c) => c.id.startsWith('grid_') && evaluateArea(c, makeField(c)).coverage === 0);
  const miss = evaluateArea(misses[0], makeField(misses[0]));
  assert.equal(misses.length, 30); assert.equal(miss.perSample.relativeError, 1); assert.equal(miss.perSample.centroidError, null);
  const def = { id: 'ok', cx: 6.25, cy: 8, size: 1, opacity: 1 }, base = makeField(def);
  const bad = new Float64Array(base); bad[(8 * AREA_W + 6) * 3 + 1] += 5e-5;
  close(evaluateArea(def, bad).maskResidual, 5e-5);
  const noMask = new Float64Array(base); for (let i = 0; i < AREA_W * AREA_H; i++) noMask[i * 3 + 2] = 0;
  assert.equal(evaluateArea(def, noMask).coverage, 0); assert.ok(evaluateArea(def, noMask).maskResidual > 0.5);
  const z = evaluateArea({ ...def, opacity: 0.0625 }, makeField({ ...def, opacity: 0.0625 }));
  assert.equal(z.targetEnergy, 0); assert.equal(z.perSample.relativeError, null); assert.equal(z.perSample.centroidError, null);
  for (const d of [null, { ...def, id: '' }, { ...def, size: 0 }, { ...def, opacity: 1.5 }, { ...def, cy: 0, size: 2 }]) assert.throws(() => evaluateArea(d, base), RangeError);
  assert.throws(() => evaluateArea(def, new Float32Array(10)), RangeError);
  for (const [o, v] of [[0, NaN], [1, -1], [2, 1.5], [2, 16]]) { const m = new Float64Array(base); m[o] = v; assert.throws(() => evaluateArea(def, m), RangeError); }
});

test('geometry transport distinguishes missed samples, ordinary control and dense reference', () => {
  const ordinary = buildReferenceSuite();
  assert.equal(captureReference(ordinary), ordinary);
  assert.throws(() => captureReference(ordinary, 'typo'));
  for (const mode of ['nominal', 'dense']) {
    const defs = areaCases(mode === 'dense');
    const inputs = makeBloomCases(captureReference(ordinary, mode));
    const bloomReadbacks = inputs.map((row, i) => {
      const { cx, cy, size, opacity } = defs[i];
      assert.deepEqual([...buildBloomField(row).slice(0, 4)], [cx, cy, size, 8 * opacity]);
      return { ...row, linearRGB: [...makeField(defs[i], Float32Array)] };
    });
    const data = geometryCapture({ bloomReadbacks }, mode);
    assert.equal(data.schemaVersion, 'geometry-1');
    assert.equal(data.report.fields, 256);
    assert.equal(data.report.numericPassed, mode === 'dense');
    assert.equal(data.report.sampleFailures.length, mode === 'dense' ? 0 : 128);
    assert.ok(data.report.postFailures.length > 0);
    const first = bloomReadbacks[0];
    assert.throws(() => geometryCapture({ bloomReadbacks: [] }, mode), /Incomplete/);
    bloomReadbacks[0] = bloomReadbacks[1];
    assert.throws(() => geometryCapture({ bloomReadbacks }, mode), /Unexpected emitter/);
    bloomReadbacks[0] = first;
    first.linearRGB[0] = 0.1;
    assert.throws(() => geometryCapture({ bloomReadbacks }, mode), /disagrees/);
    first.linearRGB[0] = null;
    assert.throws(() => geometryCapture({ bloomReadbacks }, mode), /Invalid emitter/);
  }
  assert.equal(makeBloomCases(ordinary).length, 41);
});

test('subpixel selection needs a conservative trigger and off-grid controls', () => {
  const box = { cx: 6, cy: 8, size: .375 };
  const mask = new Uint8Array(AREA_W * AREA_H);
  const lost = coverageTrial(box, 8, mask);
  assert(!lost.passed && lost.energyError === 1 && lost.tests === 0);
  assert.equal(coverageTrial(box, 8).tests, 64);
  assert(coverageTrial(box, 8).passed);
  assert(!coverageTrial({ ...box, size: Math.sqrt(.13) }, 8).passed);
  assert.throws(() => coverageTrial(box, 0), RangeError);
  assert.throws(() => coverageTrial({ cx: 0, cy: 0, size: 1e-180 }, 8), RangeError);
  assert.throws(() => coverageTrial({ ...box, size: -1 }, 8), RangeError);
  assert.throws(() => coverageTrial(box, 8, mask.fill(16)), RangeError);
});

test('selection consumes the original four-bit masks and rejects stale or damaged fields', () => {
  const results = areaCases().map(d => ({ ...d, postSampleMask: Array.from(makeField(d)) }));
  const data = { schemaVersion: 'geometry-1', mode: 'nominal', results };
  const record = selectionReport(data).find(r => r.grid === 8);
  assert.equal(record.fromBounds.failures, 1);
  // A square can preserve energy yet miss the half-pixel centroid target.
  const corner = coverageTrial({ cx: 6.375, cy: 8.375, size: .375 }, 8);
  assert.equal(corner.energyError, 0);
  assert(corner.centroidError > .5 && !corner.passed);
  assert.equal(record.offsetBounds.failures, 32);
  assert(record.fromMask.failures > 0 && record.fromMask.tests < record.fromBounds.tests);
  assert.throws(() => selectionReport({ ...data, mode: 'dense' }), /nominal/);
  assert.throws(() => selectionReport({ ...data, results: results.slice(1) }), /nominal/);
  assert.throws(() => selectionReport({ ...data, results: results.toReversed() }), /Invalid emitter/);
  results[0].postSampleMask[0] += 1;
  assert.throws(() => selectionReport(data), /Inconsistent coverage/);
});
