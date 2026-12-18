import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
  formatQualitySummary, getQualityPresetInfo, readQualityPlan, selectQuality,
} from './web/quality.mjs';

function fixture() {
  const values = [1, 1, 0, 1440, 810, 1024, 1, 1, 0];
  const mod = {
    _rs_quality_info: n => values[n],
    _rs_quality_reason: () => 101,
    UTF8ToString: p => { assert.equal(p, 101); return 'Render or shadow limit'; },
    _rs_set_quality() { throw new Error('Unexpected switch'); },
  };
  return { mod, values };
}

test('Always report the C++ extent and sample count, including a 4× stage at Balanced', () => {
  const { mod, values } = fixture();
  assert.equal(formatQualitySummary(readQualityPlan(mod)), 'Balanced · 1440 × 810 · 1× raster · 1024 shadow');
  values[3] = 1080;
  values[4] = 607;
  values[6] = 4;
  values[8] = 1;
  assert.equal(formatQualitySummary(readQualityPlan(mod)), 'Balanced · 1080 × 607 · 4× stage · 1024 shadow');
});
test('Use the actual device fallback when requesting Cinematic', () => {
  const { mod, values } = fixture();
  mod._rs_set_quality = index => { values[0] = index; values[2] = 3; return 1; };
  const { ok, plan } = selectQuality(mod, 3);
  assert(ok);
  assert.equal(formatQualitySummary(plan), 'Cinematic → Balanced · 1440 × 810 · 1× raster · 1024 shadow · Render or shadow limit');
});
test('Do not switch to a missing quality level or pretend Reference ran', () => {
  const { mod } = fixture();
  for (const index of [-1, 4, 5, NaN, 1.5]) {
    const { ok, plan } = selectQuality(mod, index);
    assert.equal(ok, false);
    assert.equal(plan.requested, 1);
  }
  assert.equal(getQualityPresetInfo(4).offlineOnly, true);
});
test('Display restored selection after a failed allocation and reject invalid telemetry', () => {
  const { mod, values } = fixture();
  mod._rs_set_quality = () => 0;
  assert.deepEqual(selectQuality(mod, 2), { ok: false, plan: readQualityPlan(mod) });
  values[1] = 4;
  assert.throws(() => readQualityPlan(mod), /Invalid/);
});
