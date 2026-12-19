// Pure Studio, optics, finish, debug inspector and TAA settle state for the RaySynapse model viewer.
// Zero DOM or browser globals so the module can be tested directly in Node.

export const ALBEDO_MIP_DEBUG = 7;
export const DEBUG_MODES = Object.freeze([
  Object.freeze({ index: 0, id: 'off', label: 'Off' }),
  Object.freeze({ index: 1, id: 'luminance', label: 'Luminance' }),
  Object.freeze({ index: 2, id: 'motion', label: 'Motion' }),
  Object.freeze({ index: 3, id: 'depth', label: 'Depth' }),
  Object.freeze({ index: 4, id: 'history', label: 'History' }),
  Object.freeze({ index: 5, id: 'clipping', label: 'HDR headroom' }),
  Object.freeze({ index: 6, id: 'normals', label: 'Shaded normals' }),
  Object.freeze({ index: ALBEDO_MIP_DEBUG, id: 'albedo-mip', label: 'Albedo mip estimate' }),
]);

export const STUDIO_DEFAULTS = Object.freeze({
  enabled: false,
  focalMm: 31.26,
  sensorHeightMm: 24,
  exposureEV: 0,
  filmic: true,
  temperature: 0,
  contrast: 1,
  saturation: 1,
  bloom: 0.12,
  debug: 0,
});

export const STUDIO_LIMITS = Object.freeze({
  minFocalMm: 14,
  maxFocalMm: 200,
  minSensorHeightMm: 1,
  maxSensorHeightMm: 100,
  minExposureEV: -4,
  maxExposureEV: 4,
  minTemperature: -1,
  maxTemperature: 1,
  minContrast: 0.5,
  maxContrast: 1.8,
  minSaturation: 0,
  maxSaturation: 2,
  minBloom: 0,
  maxBloom: 1,
  minDebug: 0,
  maxDebug: DEBUG_MODES.length - 1,
  taaSettleFrames: 16,
});

function parseFiniteNumber(value) {
  if (typeof value === 'boolean' || value === null || value === undefined || value === '') {
    return null;
  }
  const num = Number(value);
  return Number.isFinite(num) ? num : null;
}

function clampNumber(value, min, max, fallback) {
  const num = parseFiniteNumber(value);
  if (num === null) return fallback;
  return Math.max(min, Math.min(max, num));
}

export function getDebugMode(index) {
  const num = parseFiniteNumber(index);
  if (num !== null && Number.isInteger(num) && num >= 0 && num < DEBUG_MODES.length) {
    return DEBUG_MODES[num];
  }
  return DEBUG_MODES[0];
}

export function createStudioState(overrides = {}) {
  const bloom = clampNumber(
    overrides.bloom,
    STUDIO_LIMITS.minBloom,
    STUDIO_LIMITS.maxBloom,
    STUDIO_DEFAULTS.bloom,
  );
  const rawDebug = parseFiniteNumber(overrides.debug);
  const debug =
    rawDebug !== null &&
    Number.isInteger(rawDebug) &&
    rawDebug >= STUDIO_LIMITS.minDebug &&
    rawDebug <= STUDIO_LIMITS.maxDebug
      ? rawDebug
      : STUDIO_DEFAULTS.debug;

  return {
    enabled: Boolean(overrides.enabled ?? STUDIO_DEFAULTS.enabled),
    focalMm: clampNumber(
      overrides.focalMm,
      STUDIO_LIMITS.minFocalMm,
      STUDIO_LIMITS.maxFocalMm,
      STUDIO_DEFAULTS.focalMm,
    ),
    sensorHeightMm: clampNumber(
      overrides.sensorHeightMm,
      STUDIO_LIMITS.minSensorHeightMm,
      STUDIO_LIMITS.maxSensorHeightMm,
      STUDIO_DEFAULTS.sensorHeightMm,
    ),
    exposureEV: clampNumber(
      overrides.exposureEV,
      STUDIO_LIMITS.minExposureEV,
      STUDIO_LIMITS.maxExposureEV,
      STUDIO_DEFAULTS.exposureEV,
    ),
    filmic: Boolean(overrides.filmic ?? STUDIO_DEFAULTS.filmic),
    temperature: clampNumber(
      overrides.temperature,
      STUDIO_LIMITS.minTemperature,
      STUDIO_LIMITS.maxTemperature,
      STUDIO_DEFAULTS.temperature,
    ),
    contrast: clampNumber(
      overrides.contrast,
      STUDIO_LIMITS.minContrast,
      STUDIO_LIMITS.maxContrast,
      STUDIO_DEFAULTS.contrast,
    ),
    saturation: clampNumber(
      overrides.saturation,
      STUDIO_LIMITS.minSaturation,
      STUDIO_LIMITS.maxSaturation,
      STUDIO_DEFAULTS.saturation,
    ),
    bloom,
    savedBloom: bloom > 0 ? bloom : STUDIO_DEFAULTS.bloom,
    debug,
  };
}

export function setStudioEnabled(state, enabled) {
  const next = Boolean(enabled);
  const changed = state.enabled !== next;
  state.enabled = next;
  return {
    changed,
    enabled: state.enabled,
    shouldResetHistory: changed && next,
  };
}

export function toggleStudio(state) {
  return setStudioEnabled(state, !state.enabled);
}

export function setFocalMm(state, focalMm) {
  const num = parseFiniteNumber(focalMm);
  if (num === null) return false;
  const clamped = Math.max(STUDIO_LIMITS.minFocalMm, Math.min(STUDIO_LIMITS.maxFocalMm, num));
  const changed = state.focalMm !== clamped;
  state.focalMm = clamped;
  return changed;
}

export function setSensorHeightMm(state, sensorHeightMm) {
  const num = parseFiniteNumber(sensorHeightMm);
  if (num === null) return false;
  const clamped = Math.max(
    STUDIO_LIMITS.minSensorHeightMm,
    Math.min(STUDIO_LIMITS.maxSensorHeightMm, num),
  );
  const changed = state.sensorHeightMm !== clamped;
  state.sensorHeightMm = clamped;
  return changed;
}

export function setExposureEV(state, exposureEV) {
  const num = parseFiniteNumber(exposureEV);
  if (num === null) return false;
  const clamped = Math.max(STUDIO_LIMITS.minExposureEV, Math.min(STUDIO_LIMITS.maxExposureEV, num));
  const changed = state.exposureEV !== clamped;
  state.exposureEV = clamped;
  return changed;
}

export function toggleFilmic(state) {
  setFilmic(state, !state.filmic);
  return setStudioEnabled(state, true);
}

export function setFilmic(state, filmic) {
  const next = Boolean(filmic);
  const changed = state.filmic !== next;
  state.filmic = next;
  return changed;
}

export function setTemperature(state, temperature) {
  const num = parseFiniteNumber(temperature);
  if (num === null) return false;
  const clamped = Math.max(
    STUDIO_LIMITS.minTemperature,
    Math.min(STUDIO_LIMITS.maxTemperature, num),
  );
  const changed = state.temperature !== clamped;
  state.temperature = clamped;
  return changed;
}

export function setContrast(state, contrast) {
  const num = parseFiniteNumber(contrast);
  if (num === null) return false;
  const clamped = Math.max(STUDIO_LIMITS.minContrast, Math.min(STUDIO_LIMITS.maxContrast, num));
  const changed = state.contrast !== clamped;
  state.contrast = clamped;
  return changed;
}

export function setSaturation(state, saturation) {
  const num = parseFiniteNumber(saturation);
  if (num === null) return false;
  const clamped = Math.max(STUDIO_LIMITS.minSaturation, Math.min(STUDIO_LIMITS.maxSaturation, num));
  const changed = state.saturation !== clamped;
  state.saturation = clamped;
  return changed;
}

export function setBloom(state, bloom) {
  const num = parseFiniteNumber(bloom);
  if (num === null) return false;
  const clamped = Math.max(STUDIO_LIMITS.minBloom, Math.min(STUDIO_LIMITS.maxBloom, num));
  const changed = state.bloom !== clamped;
  state.bloom = clamped;
  if (clamped > 0) {
    state.savedBloom = clamped;
  }
  return changed;
}

export function toggleBloom(state) {
  if (state.bloom > 0) {
    state.savedBloom = state.bloom;
    state.bloom = 0;
  } else {
    state.bloom = state.savedBloom > 0 ? state.savedBloom : STUDIO_DEFAULTS.bloom;
  }
  return {
    enabled: state.bloom > 0,
    bloom: state.bloom,
  };
}

export function setDebugMode(state, mode) {
  const num = parseFiniteNumber(mode);
  if (
    num === null ||
    !Number.isInteger(num) ||
    num < STUDIO_LIMITS.minDebug ||
    num > STUDIO_LIMITS.maxDebug
  ) {
    return false;
  }
  const changed = state.debug !== num;
  state.debug = num;
  return changed;
}

export function cycleDebugMode(state, backwards = false) {
  const count = DEBUG_MODES.length;
  state.debug = (state.debug + (backwards ? count - 1 : 1)) % count;
  return getDebugMode(state.debug);
}

export function resetStudioSettings(state) {
  state.focalMm = STUDIO_DEFAULTS.focalMm;
  state.sensorHeightMm = STUDIO_DEFAULTS.sensorHeightMm;
  state.exposureEV = STUDIO_DEFAULTS.exposureEV;
  state.filmic = STUDIO_DEFAULTS.filmic;
  state.temperature = STUDIO_DEFAULTS.temperature;
  state.contrast = STUDIO_DEFAULTS.contrast;
  state.saturation = STUDIO_DEFAULTS.saturation;
  state.bloom = STUDIO_DEFAULTS.bloom;
  state.savedBloom = STUDIO_DEFAULTS.bloom;
  state.debug = STUDIO_DEFAULTS.debug;
  return state;
}

export function computeVerticalFovDegrees(
  focalMm = STUDIO_DEFAULTS.focalMm,
  sensorHeightMm = STUDIO_DEFAULTS.sensorHeightMm,
) {
  const f = clampNumber(
    focalMm,
    STUDIO_LIMITS.minFocalMm,
    STUDIO_LIMITS.maxFocalMm,
    STUDIO_DEFAULTS.focalMm,
  );
  const h = clampNumber(
    sensorHeightMm,
    STUDIO_LIMITS.minSensorHeightMm,
    STUDIO_LIMITS.maxSensorHeightMm,
    STUDIO_DEFAULTS.sensorHeightMm,
  );
  return ((2 * Math.atan(h / (2 * f))) * 180) / Math.PI;
}

export function formatFocalMm(focalMm) {
  const f = clampNumber(
    focalMm,
    STUDIO_LIMITS.minFocalMm,
    STUDIO_LIMITS.maxFocalMm,
    STUDIO_DEFAULTS.focalMm,
  );
  if (Math.abs(f - STUDIO_DEFAULTS.focalMm) < 0.005) {
    return `${STUDIO_DEFAULTS.focalMm.toFixed(2)} mm`;
  }
  return `${f.toFixed(1)} mm`;
}

export function formatExposureEV(exposureEV) {
  const ev = clampNumber(
    exposureEV,
    STUDIO_LIMITS.minExposureEV,
    STUDIO_LIMITS.maxExposureEV,
    STUDIO_DEFAULTS.exposureEV,
  );
  const rounded = Math.abs(ev) < 0.005 ? 0 : ev;
  return `${rounded > 0 ? '+' : ''}${rounded.toFixed(1)} EV`;
}

export function formatTemperature(temperature) {
  const t = clampNumber(
    temperature,
    STUDIO_LIMITS.minTemperature,
    STUDIO_LIMITS.maxTemperature,
    STUDIO_DEFAULTS.temperature,
  );
  const rounded = Math.abs(t) < 0.005 ? 0 : t;
  return `${rounded > 0 ? '+' : ''}${rounded.toFixed(2)}`;
}

export function formatBloom(bloom) {
  const b = clampNumber(
    bloom,
    STUDIO_LIMITS.minBloom,
    STUDIO_LIMITS.maxBloom,
    STUDIO_DEFAULTS.bloom,
  );
  return b <= 0.0005 ? 'Off' : b.toFixed(2);
}

export function formatFactor(value, fallback = 1) {
  const num = parseFiniteNumber(value);
  return (num === null ? fallback : num).toFixed(2);
}

export function usesTemporalSampling(state) {
  return state.enabled && state.debug !== 6 && state.debug !== ALBEDO_MIP_DEBUG;
}

export function createTaaSettler(settleFrames = STUDIO_LIMITS.taaSettleFrames) {
  const target =
    Number.isInteger(settleFrames) && settleFrames > 0
      ? settleFrames
      : STUDIO_LIMITS.taaSettleFrames;
  let framesLeft = 0;

  return {
    arm(studioEnabled) {
      framesLeft = studioEnabled ? target : 0;
      return framesLeft;
    },
    consumeFrame(studioEnabled) {
      if (!studioEnabled) {
        framesLeft = 0;
        return false;
      }
      if (framesLeft > 0) {
        framesLeft -= 1;
      }
      return framesLeft > 0;
    },
    clear() {
      framesLeft = 0;
    },
    remaining() {
      return framesLeft;
    },
  };
}

export function applyStudioToModule(mod, state) {
  if (!mod || !state) return false;
  if (typeof mod._rs_set_studio === 'function') {
    mod._rs_set_studio(state.enabled ? 1 : 0);
  }
  if (typeof mod._rs_set_optics === 'function') {
    mod._rs_set_optics(state.focalMm, state.sensorHeightMm, state.exposureEV);
  }
  if (typeof mod._rs_set_finish === 'function') {
    mod._rs_set_finish(
      state.filmic ? 1 : 0,
      state.temperature,
      state.contrast,
      state.saturation,
      state.bloom,
      state.debug,
    );
  }
  return true;
}

export function resetModuleHistory(mod) {
  if (mod && typeof mod._rs_reset_history === 'function') {
    mod._rs_reset_history();
    return true;
  }
  return false;
}
