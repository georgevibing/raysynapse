import assert from 'node:assert/strict';
import test from 'node:test';
import { measureBloomPoint, bloomExtract } from './finish-oracle.mjs';
import {
  W, EXPOSURES, MSAA4_OFFSETS, ambiguityWitness, sizeSweep, compareEnergy,
  evaluateScene, luma, runCoverageProbe, sampleScene,
} from './coverage-probe.mjs';

const close = (a, b, tol = 1e-12) => assert.ok(Math.abs(a - b) < tol, `${a} != ${b}`);

test('reproduces frozen 56/15 target, 16.88% failure, and exact-area vs 4x-quadrature split', () => {
  const report = runCoverageProbe();
  assert.equal(report.mode, 'cpu-research-probe');
  assert.equal(report.hardwarePassed, false);
  assert.equal(report.qualifyingTest, false);
  assert.equal(report.gpuFixClaimed, false);
  close(report.canonical.frozenTarget, 56 / 15);
  close(report.canonical.measuredExactTarget, 56 / 15);

  const sweep = report.sweeps.find((s) => s.id === 'square_1x1_horizontal_exp1');
  for (const row of sweep.rows) {
    const oracle = measureBloomPoint(6 + row.phase / 8, 8, [8, 8, 8]);
    close(row.nonlinear.exactTarget.energy, oracle.supersampledEnergy);
    close(row.nonlinear.afterExactArea.measured, oracle.gridEnergy);
  }

  // Half-pixel horizontal shift: both post-integration paths hit 48/11 (+13/77 ~= +16.88%).
  const p4 = sweep.rows[4].nonlinear;
  close(p4.afterExactArea.measured, 48 / 11);
  close(p4.postAverage4x.measured, 48 / 11);
  close(p4.afterExactArea.relError, 13 / 77);
  close(p4.perSample4x.measured, 56 / 15);
  close(p4.perSample4x.absError, 0);

  // Eighth-pixel shift separates exact fractional area (24/7 + 8/65) from 4x MSAA quadrature.
  const p1 = sweep.rows[1].nonlinear;
  close(p1.afterExactArea.measured, 24 / 7 + 8 / 65);
  close(p1.postAverage4x.measured, 56 / 15);
  close(p1.postAverage4x.centroid[0], 6);
  close(p1.postAverage4x.centroidErrorPx, 0.125);
});

test('generates unequal 4x MSAA subpixel radiance lanes at actual sample point positions', () => {
  const scene = sampleScene([{ cx: 6.25, cy: 8, size: 1, rgb: [8, 8, 8] }]);
  assert.equal(scene.unequalPixels, 2);
  const px6 = scene.lanes[8 * W + 6], px7 = scene.lanes[8 * W + 7];
  for (let k = 0; k < 4; k++) {
    assert.deepEqual(px6[k].pos, [6 + MSAA4_OFFSETS[k][0], 8 + MSAA4_OFFSETS[k][1]]);
  }
  assert.equal(px6.filter((s) => s.rgb[0] === 8).length, 3);
  assert.equal(px6.filter((s) => s.rgb[0] === 0).length, 1);
  assert.equal(px7.filter((s) => s.rgb[0] === 8).length, 1);
  assert.equal(px7.filter((s) => s.rgb[0] === 0).length, 3);

  const res = evaluateScene([{ cx: 6.25, cy: 8, size: 1, rgb: [8, 8, 8] }], 1);
  close(res.nonlinear.postAverage4x.measured, 40 / 13 + 8 / 9);
  close(res.nonlinear.perSample4x.measured, 56 / 15);
});

test('linear scatter control commutes with integration and 4x averaging across all sweeps', () => {
  const report = runCoverageProbe();
  for (const group of [...report.sweeps, ...report.mixedColour]) {
    assert.ok(group.summary.linearControl.afterExactArea.maxAbsError < 1e-12, group.id);
    assert.ok(group.summary.linearControl.maxCommutationDiffAbs < 1e-12, group.id);
    for (const row of group.rows) {
      for (const op of ['nonlinear', 'linearControl']) {
        for (const m of ['afterExactArea', 'postAverage4x', 'perSample4x']) {
          const s = row[op][m];
          assert.ok(Number.isFinite(s.measured) && Number.isFinite(s.absError));
          if (s.expected === 0) {
            assert.equal(s.relError, null);
            assert.equal(s.errorKind, 'absolute');
          } else {
            assert.ok(Number.isFinite(s.relError));
            assert.equal(s.errorKind, 'relative');
          }
        }
      }
    }
  }
});

test('handles zero-expected absolute errors, four exposures, 2x2 squares and diagonal shifts', () => {
  assert.deepEqual(EXPOSURES, [0.0625, 0.25, 1, 4]);
  const z0 = compareEnergy(0, 0), z1 = compareEnergy(0.25, 0);
  assert.equal(z0.errorKind, 'absolute'); assert.equal(z0.relError, null); assert.equal(z0.absError, 0);
  assert.equal(z1.errorKind, 'absolute'); assert.equal(z1.relError, null); assert.equal(z1.absError, 0.25);

  // At exp=0.0625, intensity 8 has peak 0.5 -> expected bloom is strictly 0.
  const atZero = evaluateScene([{ cx: 6.5, cy: 8, size: 1, rgb: [8, 8, 8] }], 0.0625).nonlinear;
  assert.equal(atZero.exactTarget.energy, 0);
  assert.equal(atZero.exactTarget.centroid, null);
  assert.equal(atZero.afterExactArea.relError, null);
  assert.equal(atZero.afterExactArea.errorKind, 'absolute');
  assert.equal(atZero.afterExactArea.absError, 0);
  assert.equal(atZero.afterExactArea.centroidErrorPx, null);

  // Knee-suppression (exp=0.25, too low) vs deep-saturation (exp=4, too high).
  const lowExp = evaluateScene([{ cx: 6.5, cy: 8, size: 1, rgb: [8, 8, 8] }], 0.25).nonlinear;
  close(lowExp.exactTarget.energy, 8 / 9);
  close(lowExp.afterExactArea.measured, 16 / 65);
  assert.ok(lowExp.afterExactArea.signedError < 0);

  const highExp = evaluateScene([{ cx: 6.5, cy: 8, size: 1, rgb: [8, 8, 8] }], 4).nonlinear;
  close(highExp.exactTarget.energy, 248 / 39);
  close(highExp.afterExactArea.measured, 240 / 23);
  assert.ok(highExp.afterExactArea.signedError > 0);

  // 2x2 square has 4x the area of 1x1; diagonal half-pixel 1x1 drops below target (32/9 < 56/15).
  const sq2 = evaluateScene([{ cx: 6, cy: 8, size: 2, rgb: [8, 8, 8] }], 1).nonlinear;
  close(sq2.exactTarget.energy, 4 * (56 / 15));
  const diag = evaluateScene([{ cx: 6.5, cy: 8.5, size: 1, rgb: [8, 8, 8] }], 1).nonlinear;
  close(diag.exactTarget.energy, 56 / 15);
  close(diag.afterExactArea.measured, 32 / 9);
  assert.ok(diag.afterExactArea.signedError < 0);
});

test('mixed-colour adjacent emitters create unequal multi-colour MSAA lanes', () => {
  const emitters = [
    { cx: 6.25, cy: 8, size: 1, rgb: [12, 4, 0.5] },
    { cx: 7.25, cy: 8, size: 1, rgb: [0.5, 10, 14] },
  ];
  const scene = sampleScene(emitters);
  const px7 = scene.lanes[8 * W + 7];
  assert.equal(px7.filter((s) => s.rgb[0] === 12).length, 1);
  assert.equal(px7.filter((s) => s.rgb[2] === 14).length, 3);

  const res = evaluateScene(emitters, 1);
  const expected = luma(bloomExtract([12, 4, 0.5], 1)) + luma(bloomExtract([0.5, 10, 14], 1));
  close(res.nonlinear.exactTarget.energy, expected);
  assert.ok(res.nonlinear.commutationDiffAbs > 1e-3);
  assert.ok(res.linearControl.commutationDiffAbs < 1e-12);
});

test('ambiguity witness shows identical averaged input with conflicting nonlinear targets and alpha distinction', () => {
  const w1 = ambiguityWitness(1);
  assert.deepEqual(w1.averagedInput, [4, 4, 4]);
  assert.equal(w1.inputDiff, 0);
  close(w1.postAverageEnergy, 24 / 11);
  close(w1.uniformOrFractionalAlpha.exactTargetEnergy, 24 / 11);
  close(w1.halfCoverageOpaque.exactTargetEnergy, 28 / 15);
  close(w1.conflictVsHalfCoverage.absError, 52 / 165);
  close(w1.conflictVsHalfCoverage.relError, 13 / 77);

  const w0 = ambiguityWitness(0.0625);
  assert.equal(w0.conflictVsHalfCoverage.relError, null);
  assert.equal(w0.conflictVsHalfCoverage.errorKind, 'absolute');
  assert.equal(w0.conflictVsHalfCoverage.absError, 0);

  // Fractional alpha scales linear energy on all 4 lanes, matching uniform [4,4,4] rather than 50% opaque [8,8,8].
  const alphaEmitter = evaluateScene([{ cx: 6, cy: 8, size: 1, rgb: [8, 8, 8], alpha: 0.5 }], 1).nonlinear;
  const dimEmitter = evaluateScene([{ cx: 6, cy: 8, size: 1, rgb: [4, 4, 4], alpha: 1 }], 1).nonlinear;
  close(alphaEmitter.perSample4x.measured, 24 / 11);
  close(alphaEmitter.perSample4x.measured, dimEmitter.perSample4x.measured);
});

test('non-integer emitter widths expose coverage missed by four samples', () => {
  const rows = sizeSweep();
  assert.deepEqual(rows.map((s) => s.failures), [64, 64, 64, 0, 64, 0]);
  assert.deepEqual(rows.map((s) => s.misses), [30, 2, 0, 0, 0, 0]);
  for (const { size } of rows) {
    const point = { cx: 6.125, cy: 8.25, size, rgb: [8, 8, 8] };
    close(evaluateScene([point]).nonlinear.exactTarget.energy, size * size * 56 / 15);
  }
});

test('rejects invalid exposure, broken sources and overlapping area', () => {
  const point = { cx: 6, cy: 8, size: 1, rgb: [8, 8, 8] };
  assert.throws(() => evaluateScene([point], NaN), /exposure/);
  assert.throws(() => sampleScene([point, { ...point, cy: 8.5 }]), /disjoint/);
  for (const change of [{ alpha: null }, { size: 0 }, { cx: Infinity }, { rgb: [-1, 1, 0] }, { alpha: 1.5 }])
    assert.throws(() => sampleScene([{ ...point, ...change }]), /Invalid emitter/);
});
