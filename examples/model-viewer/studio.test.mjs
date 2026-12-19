import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { describe, test } from 'node:test';
import {
  applyStudioToModule,
  computeVerticalFovDegrees,
  createStudioState,
  createTaaSettler,
  usesTemporalSampling,
  cycleDebugMode,
  DEBUG_MODES,
  formatBloom,
  formatExposureEV,
  formatFactor,
  formatFocalMm,
  formatTemperature,
  getDebugMode,
  resetModuleHistory,
  resetStudioSettings,
  setBloom,
  setContrast,
  setDebugMode,
  setExposureEV,
  setFilmic,
  setFocalMm,
  setSaturation,
  setSensorHeightMm,
  setStudioEnabled,
  setTemperature,
  STUDIO_DEFAULTS,
  STUDIO_LIMITS,
  toggleBloom,
  toggleFilmic,
  toggleStudio,
} from './web/studio.mjs';

describe('studio state defaults and optics', () => {
  test('legacy default leaves studio disabled with expected optics and finish', () => {
    const state = createStudioState();
    assert.equal(state.enabled, false);
    assert.equal(state.focalMm, 31.26);
    assert.equal(state.sensorHeightMm, 24);
    assert.equal(state.exposureEV, 0);
    assert.equal(state.filmic, true);
    assert.equal(state.temperature, 0);
    assert.equal(state.contrast, 1);
    assert.equal(state.saturation, 1);
    assert.equal(state.bloom, 0.12);
    assert.equal(state.debug, 0);

    const fovDeg = computeVerticalFovDegrees(state.focalMm, state.sensorHeightMm);
    assert.ok(Math.abs(fovDeg - 42.0) < 0.02, `Expected ~42 deg FOV, got ${fovDeg}`);
  });

  test('toggling studio enables with history reset and disables cleanly', () => {
    const state = createStudioState();
    const on = toggleStudio(state);
    assert.deepEqual(on, { changed: true, enabled: true, shouldResetHistory: true });
    assert.equal(state.enabled, true);

    const off = toggleStudio(state);
    assert.deepEqual(off, { changed: true, enabled: false, shouldResetHistory: false });
    assert.equal(state.enabled, false);

    const noop = setStudioEnabled(state, false);
    assert.deepEqual(noop, { changed: false, enabled: false, shouldResetHistory: false });
  });

  test('debug inspector controls match the public indices and labels', () => {
    const html = readFileSync(new URL('./web/index.html', import.meta.url), 'utf8');
    const select = html.match(/<select id="select-debug"[^>]*>([\s\S]*?)<\/select>/)[1];
    const options = [...select.matchAll(/<option value="(\d+)">([^<]+)<\/option>/g)];
    assert.deepEqual(options.map(([, value, text]) => [Number(value), text]),
      DEBUG_MODES.map(({ index, label }) => [index, index + ' \u00b7 ' + label]));
  });

  test('debug inspector cycles in both directions with stable indices 0..7', () => {
    assert.equal(DEBUG_MODES.length, 8);
    assert.equal(STUDIO_LIMITS.maxDebug, 7);
    assert.deepEqual(
      DEBUG_MODES.map((m) => m.id),
      ['off', 'luminance', 'motion', 'depth', 'history', 'clipping', 'normals', 'albedo-mip'],
    );
    assert.deepEqual(getDebugMode(5), { index: 5, id: 'clipping', label: 'HDR headroom' });
    assert.deepEqual(getDebugMode(6), { index: 6, id: 'normals', label: 'Shaded normals' });

    const state = createStudioState();
    assert.equal(state.debug, 0);
    const seen = [];
    for (let i = 0; i < DEBUG_MODES.length; i++) {
      seen.push(cycleDebugMode(state).index);
    }
    assert.deepEqual(seen, [1, 2, 3, 4, 5, 6, 7, 0]);
    const reverse = DEBUG_MODES.map(() => cycleDebugMode(state, true).index);
    assert.deepEqual(reverse, [7, 6, 5, 4, 3, 2, 1, 0]);

    assert.equal(setDebugMode(state, 5), true);
    assert.equal(getDebugMode(state.debug).id, 'clipping');
    assert.deepEqual(cycleDebugMode(state), { index: 6, id: 'normals', label: 'Shaded normals' });
    assert.deepEqual(cycleDebugMode(state), { index: 7, id: 'albedo-mip', label: 'Albedo mip estimate' });
    assert.deepEqual(cycleDebugMode(state), { index: 0, id: 'off', label: 'Off' });

    assert.equal(getDebugMode(8).index, 0);
    assert.equal(getDebugMode(99).index, 0);
    assert.equal(getDebugMode('bad').index, 0);
  });

  test('bloom toggle remembers nonzero value and falls back to 0.12', () => {
    const state = createStudioState();
    setBloom(state, 0.35);
    assert.equal(state.bloom, 0.35);

    const off = toggleBloom(state);
    assert.deepEqual(off, { enabled: false, bloom: 0 });
    assert.equal(state.bloom, 0);

    const on = toggleBloom(state);
    assert.deepEqual(on, { enabled: true, bloom: 0.35 });
    assert.equal(state.bloom, 0.35);

    const zeroInit = createStudioState({ bloom: 0 });
    assert.equal(zeroInit.bloom, 0);
    const restored = toggleBloom(zeroInit);
    assert.deepEqual(restored, { enabled: true, bloom: STUDIO_DEFAULTS.bloom });
  });

  test('clamps valid ranges and ignores invalid inputs gracefully', () => {
    const state = createStudioState({
      focalMm: NaN,
      exposureEV: Infinity,
      temperature: 'bad',
      bloom: -5,
      debug: 99,
    });
    assert.equal(state.focalMm, STUDIO_DEFAULTS.focalMm);
    assert.equal(state.exposureEV, STUDIO_DEFAULTS.exposureEV);
    assert.equal(state.temperature, STUDIO_DEFAULTS.temperature);
    assert.equal(state.bloom, 0);
    assert.equal(state.debug, 0);

    assert.equal(setFocalMm(state, 500), true);
    assert.equal(state.focalMm, STUDIO_LIMITS.maxFocalMm);
    assert.equal(setFocalMm(state, 2), true);
    assert.equal(state.focalMm, STUDIO_LIMITS.minFocalMm);
    assert.equal(setFocalMm(state, NaN), false);
    assert.equal(setFocalMm(state, ''), false);
    assert.equal(setFocalMm(state, null), false);
    assert.equal(state.focalMm, STUDIO_LIMITS.minFocalMm);

    assert.equal(setSensorHeightMm(state, 0), true);
    assert.equal(state.sensorHeightMm, STUDIO_LIMITS.minSensorHeightMm);
    assert.equal(setSensorHeightMm(state, Infinity), false);

    assert.equal(setExposureEV(state, 9), true);
    assert.equal(state.exposureEV, STUDIO_LIMITS.maxExposureEV);
    assert.equal(setExposureEV(state, -9), true);
    assert.equal(state.exposureEV, STUDIO_LIMITS.minExposureEV);
    assert.equal(setExposureEV(state, undefined), false);

    assert.equal(setTemperature(state, 2), true);
    assert.equal(state.temperature, 1);
    assert.equal(setTemperature(state, -2), true);
    assert.equal(state.temperature, -1);
    assert.equal(setTemperature(state, 'warm'), false);

    assert.equal(setContrast(state, 5), true);
    assert.equal(state.contrast, STUDIO_LIMITS.maxContrast);
    assert.equal(setSaturation(state, -1), true);
    assert.equal(state.saturation, 0);

    assert.equal(setDebugMode(state, 3), true);
    assert.equal(state.debug, 3);
    assert.equal(setDebugMode(state, 6), true);
    assert.equal(state.debug, 6);
    assert.equal(setDebugMode(state, 6), false);
    assert.equal(setDebugMode(state, -1), false);
    assert.equal(setDebugMode(state, 7), true);
    assert.equal(setDebugMode(state, 7), false);
    assert.equal(setDebugMode(state, 8), false);
    assert.equal(setDebugMode(state, 1.5), false);
    assert.equal(setDebugMode(state, '2.5'), false);
    assert.equal(setDebugMode(state, NaN), false);
    assert.equal(setDebugMode(state, null), false);
    assert.equal(setDebugMode(state, ''), false);
    assert.equal(state.debug, 7);
    assert.equal(createStudioState({ debug: 8 }).debug, 0);
    assert.equal(createStudioState({ debug: 7 }).debug, 7);
    assert.equal(createStudioState({ debug: 6 }).debug, 6);
  });

  test('resetStudioSettings restores defaults while preserving enabled state', () => {
    const state = createStudioState({ enabled: true });
    setFocalMm(state, 85);
    setExposureEV(state, 1.5);
    setFilmic(state, false);
    setTemperature(state, -0.4);
    setContrast(state, 1.3);
    setSaturation(state, 0.7);
    setBloom(state, 0.5);
    setDebugMode(state, 4);

    resetStudioSettings(state);
    assert.equal(state.enabled, true);
    assert.equal(state.focalMm, STUDIO_DEFAULTS.focalMm);
    assert.equal(state.sensorHeightMm, STUDIO_DEFAULTS.sensorHeightMm);
    assert.equal(state.exposureEV, 0);
    assert.equal(state.filmic, true);
    assert.equal(state.temperature, 0);
    assert.equal(state.contrast, 1);
    assert.equal(state.saturation, 1);
    assert.equal(state.bloom, 0.12);
    assert.equal(state.debug, 0);
  });
});

describe('TAA settler, formatting and WASM bridge', () => {
  test('TAA settler runs requested settle frames only when studio is enabled', () => {
    const settler = createTaaSettler(4);
    const state = createStudioState({ enabled: true, debug: 5 });
    assert.equal(settler.arm(usesTemporalSampling(state)), 4);
    cycleDebugMode(state);
    assert.equal(settler.arm(usesTemporalSampling(state)), 0);
    const values = [];
    applyStudioToModule({ _rs_set_finish: (...args) => values.push(args.at(-1)) }, state);
    assert.deepEqual(values, [6]);
    cycleDebugMode(state);
    assert.equal(settler.arm(usesTemporalSampling(state)), 0);
    applyStudioToModule({ _rs_set_finish: (...args) => values.push(args.at(-1)) }, state);
    assert.equal(setDebugMode(state, 0), true);
    applyStudioToModule({ _rs_set_finish: (...args) => values.push(args.at(-1)) }, state);
    assert.deepEqual(values, [6, 7, 0]);
    assert.equal(usesTemporalSampling(state), true);
    assert.equal(settler.arm(false), 0);
    assert.equal(settler.consumeFrame(false), false);

    assert.equal(settler.arm(true), 4);
    assert.equal(settler.consumeFrame(true), true);
    assert.equal(settler.remaining(), 3);
    assert.equal(settler.consumeFrame(true), true);
    assert.equal(settler.consumeFrame(true), true);
    assert.equal(settler.consumeFrame(true), false);
    assert.equal(settler.remaining(), 0);

    settler.arm(true);
    assert.equal(settler.consumeFrame(false), false);
    assert.equal(settler.remaining(), 0);
  });

  test('formatting helpers produce stable UI readouts', () => {
    assert.equal(formatFocalMm(31.26), '31.26 mm');
    assert.equal(formatFocalMm(50), '50.0 mm');
    assert.equal(formatExposureEV(0), '0.0 EV');
    assert.equal(formatExposureEV(1.25), '+1.3 EV');
    assert.equal(formatExposureEV(-0.5), '-0.5 EV');
    assert.equal(formatTemperature(0), '0.00');
    assert.equal(formatTemperature(0.25), '+0.25');
    assert.equal(formatTemperature(-0.25), '-0.25');
    assert.equal(formatBloom(0), 'Off');
    assert.equal(formatBloom(0.12), '0.12');
    assert.equal(formatFactor(1.15), '1.15');
    assert.equal(formatFactor('bad', 1), '1.00');
  });

  test('applyStudioToModule and resetModuleHistory call available exports safely', () => {
    const calls = [];
    const mockMod = {
      _rs_set_studio: (v) => calls.push(['studio', v]),
      _rs_set_optics: (f, h, ev) => calls.push(['optics', f, h, ev]),
      _rs_set_finish: (filmic, temp, c, s, b, d) => calls.push(['finish', filmic, temp, c, s, b, d]),
      _rs_reset_history: () => calls.push(['reset']),
    };

    const state = createStudioState({ enabled: true, exposureEV: 0.5, debug: 2 });
    assert.equal(applyStudioToModule(mockMod, state), true);
    assert.equal(resetModuleHistory(mockMod), true);
    assert.deepEqual(calls, [
      ['studio', 1],
      ['optics', 31.26, 24, 0.5],
      ['finish', 1, 0, 1, 1, 0.12, 2],
      ['reset'],
    ]);

    assert.equal(applyStudioToModule(null, state), false);
    assert.equal(resetModuleHistory({}), false);
  });

  test('changing the display curve preserves the shot, finish controls and active history', () => {
    const state = createStudioState({
      enabled: false, filmic: true, focalMm: 85, exposureEV: 0.5,
      temperature: 0.3, contrast: 1.25, saturation: 0.85, bloom: 0, debug: 2,
    });
    const on = { ...state, enabled: true };
    const calls = [];
    const mod = { _rs_set_finish: (...values) => calls.push(values) };
    assert.equal(toggleFilmic(state).shouldResetHistory, true);
    assert.deepEqual(state, { ...on, filmic: false });
    applyStudioToModule(mod, state);
    assert.equal(toggleFilmic(state).shouldResetHistory, false);
    assert.deepEqual(state, on);
    applyStudioToModule(mod, state);
    assert.deepEqual(calls, [[0, 0.3, 1.25, 0.85, 0, 2], [1, 0.3, 1.25, 0.85, 0, 2]]);
  });
});

test('Entering a steep camera take preserves pitch on first horizontal look', async () => {
  const { createCameraState, lookBy } = await import('./web/camera.mjs');
  const state = createCameraState();
  state.pitch = -Math.atan(20);
  lookBy(state, 1, 0);
  assert.equal(state.pitch, -Math.atan(20));
  lookBy(state, 0, 100000);
  assert.equal(state.pitch, 1.53);
});
