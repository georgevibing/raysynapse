// Pure camera, flight, light and budget sizing math for the RaySynapse model viewer.
// Zero DOM or browser globals so the module can be tested directly in Node.

export const QUALITY_PROFILES = Object.freeze([
  Object.freeze({
    index: 0,
    id: 'low',
    label: 'Low',
    maxEdge: 960,
    shadowResolution: 512,
    summary: '960 px max edge · 512 shadow',
  }),
  Object.freeze({
    index: 1,
    id: 'standard',
    label: 'Standard',
    maxEdge: 1440,
    shadowResolution: 1024,
    summary: '1440 px max edge · 1024 shadow',
  }),
  Object.freeze({
    index: 2,
    id: 'high',
    label: 'High',
    maxEdge: 2048,
    shadowResolution: 2048,
    summary: '2048 px max edge · 2048 shadow',
  }),
]);

export const DEFAULT_QUALITY_INDEX = 1;

export const DEFAULT_CAMERA = Object.freeze({
  yaw: 0.3,
  pitch: 0.17,
  zoom: 1,
  lightAzimuth: 0.68,
  flightSpeed: 0.85,
});

export const CAMERA_LIMITS = Object.freeze({
  minPitch: -1.48,
  maxPitch: 1.48,
  minZoom: 0.35,
  maxZoom: 8,
  minFlightSpeed: 0.2,
  maxFlightSpeed: 3.5,
  maxStepSeconds: 0.05,
  orbitSensitivity: 0.0065,
  flightLookSensitivity: 0.0032,
  maxFlightPitch: 1.53,
  lightSweepSpeed: 0.52,
});

export const MAX_GLB_BYTES = 32 * 1024 * 1024;
export const GLB_MAGIC_UINT32 = 0x46546c67; // ASCII 'glTF' in little-endian

const TWO_PI = Math.PI * 2;

export function clamp(value, min, max) {
  if (!Number.isFinite(value)) return min;
  return Math.max(min, Math.min(max, value));
}

export function wrapAngle(radians) {
  if (!Number.isFinite(radians)) return 0;
  let wrapped = ((((radians + Math.PI) % TWO_PI) + TWO_PI) % TWO_PI) - Math.PI;
  if (wrapped <= -Math.PI) wrapped += TWO_PI;
  return wrapped;
}

export function wrapPositiveAngle(radians) {
  if (!Number.isFinite(radians)) return 0;
  return ((radians % TWO_PI) + TWO_PI) % TWO_PI;
}

export function radToDeg(radians) {
  return (radians * 180) / Math.PI;
}

export function degToRad(degrees) {
  return (degrees * Math.PI) / 180;
}

export function getQualityProfile(index) {
  const idx = Number(index);
  if (Number.isInteger(idx) && idx >= 0 && idx < QUALITY_PROFILES.length) {
    return QUALITY_PROFILES[idx];
  }
  return QUALITY_PROFILES[DEFAULT_QUALITY_INDEX];
}

export function createCameraState(overrides = {}) {
  return {
    yaw: wrapAngle(overrides.yaw ?? DEFAULT_CAMERA.yaw),
    pitch: clamp(
      overrides.pitch ?? DEFAULT_CAMERA.pitch,
      CAMERA_LIMITS.minPitch,
      CAMERA_LIMITS.maxPitch,
    ),
    zoom: clamp(
      overrides.zoom ?? DEFAULT_CAMERA.zoom,
      CAMERA_LIMITS.minZoom,
      CAMERA_LIMITS.maxZoom,
    ),
    lightAzimuth: wrapPositiveAngle(overrides.lightAzimuth ?? DEFAULT_CAMERA.lightAzimuth),
    lightPlaying: Boolean(overrides.lightPlaying ?? false),
    flying: false,
    flightSpeed: clamp(
      overrides.flightSpeed ?? DEFAULT_CAMERA.flightSpeed,
      CAMERA_LIMITS.minFlightSpeed,
      CAMERA_LIMITS.maxFlightSpeed,
    ),
    savedOrbit: null,
  };
}

// Positive pitch places the eye above the origin; dragging right rotates the front
// surface rightward (decreasing yaw), and dragging down tilts the top toward the viewer.
export function orbitBy(state, dx, dy, sensitivity = CAMERA_LIMITS.orbitSensitivity) {
  if (!Number.isFinite(dx) || !Number.isFinite(dy)) return state;
  state.yaw = wrapAngle(state.yaw - dx * sensitivity);
  state.pitch = clamp(
    state.pitch + dy * sensitivity,
    CAMERA_LIMITS.minPitch,
    CAMERA_LIMITS.maxPitch,
  );
  return state;
}

// View direction faces opposite the spherical offset, so turning right decreases yaw
// and looking down increases pitch.
export function lookBy(state, dx, dy, sensitivity = CAMERA_LIMITS.flightLookSensitivity) {
  if (!Number.isFinite(dx) || !Number.isFinite(dy)) return state;
  state.yaw = wrapAngle(state.yaw - dx * sensitivity);
  state.pitch = clamp(
    state.pitch + dy * sensitivity,
    -CAMERA_LIMITS.maxFlightPitch,
    CAMERA_LIMITS.maxFlightPitch,
  );
  return state;
}

export function setYawDegrees(state, degrees) {
  if (!Number.isFinite(degrees)) return state;
  state.yaw = wrapAngle(degToRad(degrees));
  return state;
}

export function setPitchDegrees(state, degrees) {
  state.pitch = clamp(degToRad(degrees), CAMERA_LIMITS.minPitch, CAMERA_LIMITS.maxPitch);
  return state;
}

export function setZoom(state, zoom) {
  state.zoom = clamp(zoom, CAMERA_LIMITS.minZoom, CAMERA_LIMITS.maxZoom);
  return state;
}

export function zoomByFactor(state, factor) {
  if (!Number.isFinite(factor) || factor <= 0) return state;
  state.zoom = clamp(state.zoom * factor, CAMERA_LIMITS.minZoom, CAMERA_LIMITS.maxZoom);
  return state;
}

export function normalizeWheelDelta(deltaY, deltaMode = 0) {
  if (!Number.isFinite(deltaY)) return 0;
  const scale = deltaMode === 0 ? 100 : deltaMode === 1 ? 3 : 1;
  return clamp(deltaY / scale, -6, 6);
}

// Larger zoomFactor zooms IN; scrolling up (negative deltaY) zooms in.
export function zoomByWheel(state, deltaY, deltaMode = 0) {
  const step = normalizeWheelDelta(deltaY, deltaMode);
  if (step === 0) return state;
  return zoomByFactor(state, Math.exp(-step * 0.15));
}

export function adjustFlightSpeed(state, deltaY, deltaMode = 0) {
  const step = normalizeWheelDelta(deltaY, deltaMode);
  if (step === 0) return state;
  state.flightSpeed = clamp(
    state.flightSpeed * Math.exp(-step * 0.14),
    CAMERA_LIMITS.minFlightSpeed,
    CAMERA_LIMITS.maxFlightSpeed,
  );
  return state;
}

export function setLightAzimuthDegrees(state, degrees) {
  state.lightAzimuth = wrapPositiveAngle(degToRad(degrees));
  return state;
}

export function stepLight(state, dtSeconds) {
  if (!state.lightPlaying) return false;
  const dt = clamp(dtSeconds, 0, CAMERA_LIMITS.maxStepSeconds);
  if (dt <= 0) return false;
  state.lightAzimuth = wrapPositiveAngle(state.lightAzimuth + dt * CAMERA_LIMITS.lightSweepSpeed);
  return true;
}

export function enterFlight(state) {
  if (state.flying) return false;
  state.savedOrbit = {
    yaw: state.yaw,
    pitch: state.pitch,
    zoom: state.zoom,
  };
  state.flying = true;
  return true;
}

export function exitFlight(state, { restoreOrbit = true } = {}) {
  if (!state.flying) return false;
  state.flying = false;
  if (restoreOrbit && state.savedOrbit) {
    state.yaw = state.savedOrbit.yaw;
    state.pitch = state.savedOrbit.pitch;
    state.zoom = state.savedOrbit.zoom;
  }
  state.savedOrbit = null;
  return true;
}

export function toggleFlight(state) {
  if (state.flying) {
    exitFlight(state, { restoreOrbit: true });
    return { flying: false, shouldToggleFly: true };
  }
  enterFlight(state);
  return { flying: true, shouldToggleFly: true };
}

export function resetCamera(state) {
  const wasFlying = state.flying;
  state.yaw = DEFAULT_CAMERA.yaw;
  state.pitch = DEFAULT_CAMERA.pitch;
  state.zoom = DEFAULT_CAMERA.zoom;
  state.lightAzimuth = DEFAULT_CAMERA.lightAzimuth;
  state.lightPlaying = false;
  state.flying = false;
  state.flightSpeed = DEFAULT_CAMERA.flightSpeed;
  state.savedOrbit = null;
  return { wasFlying, shouldToggleFly: wasFlying };
}

// Returns nonzero local right/up/forward displacements as fractions of model radius,
// or null when stationary so callers never invoke _rs_fly(0, 0, 0) during active flight.
export function computeFlightDisplacement(
  heldKeys,
  dtSeconds,
  flightSpeed = DEFAULT_CAMERA.flightSpeed,
) {
  if (!heldKeys) return null;
  const dt = clamp(dtSeconds, 0, CAMERA_LIMITS.maxStepSeconds);
  if (dt <= 0) return null;

  const has = typeof heldKeys.has === 'function' ? (code) => heldKeys.has(code) : () => false;
  const right = (has('KeyD') ? 1 : 0) - (has('KeyA') ? 1 : 0);
  const up = (has('KeyE') ? 1 : 0) - (has('KeyQ') ? 1 : 0);
  const forward = (has('KeyW') ? 1 : 0) - (has('KeyS') ? 1 : 0);
  if (right === 0 && up === 0 && forward === 0) return null;

  const length = Math.hypot(right, up, forward);
  const fast = has('ShiftLeft') || has('ShiftRight') ? 2.2 : 1;
  const slow = has('KeyC') ? 0.35 : 1;
  const speed = clamp(flightSpeed, CAMERA_LIMITS.minFlightSpeed, CAMERA_LIMITS.maxFlightSpeed);
  const scale = (speed * fast * slow * dt) / length;

  const dx = right * scale;
  const dy = up * scale;
  const dz = forward * scale;
  if (dx === 0 && dy === 0 && dz === 0) return null;
  return { dx, dy, dz };
}

export function hasFlightMotionKey(heldKeys) {
  if (!heldKeys || typeof heldKeys.has !== 'function') return false;
  return (
    heldKeys.has('KeyW') ||
    heldKeys.has('KeyA') ||
    heldKeys.has('KeyS') ||
    heldKeys.has('KeyD') ||
    heldKeys.has('KeyQ') ||
    heldKeys.has('KeyE')
  );
}

// Preserves viewport aspect ratio while clamping the longer edge to both the selected
// quality profile budget (960 / 1440 / 2048) and the WebGPU device texture limit.
export function computeCanvasDimensions(
  cssWidth,
  cssHeight,
  devicePixelRatio = 1,
  qualityIndex = DEFAULT_QUALITY_INDEX,
  maxTextureDimension = 8192,
) {
  if (
    !Number.isFinite(cssWidth) ||
    !Number.isFinite(cssHeight) ||
    cssWidth <= 0 ||
    cssHeight <= 0
  ) {
    return null;
  }
  const dpr = clamp(
    Number.isFinite(devicePixelRatio) && devicePixelRatio > 0 ? devicePixelRatio : 1,
    1,
    4,
  );
  const profile = getQualityProfile(qualityIndex);
  const deviceLimit =
    Number.isFinite(maxTextureDimension) && maxTextureDimension >= 1
      ? Math.floor(maxTextureDimension)
      : profile.maxEdge;
  const maxEdge = Math.max(1, Math.min(profile.maxEdge, deviceLimit));

  const rawWidth = Math.max(1, Math.round(cssWidth * dpr));
  const rawHeight = Math.max(1, Math.round(cssHeight * dpr));
  const longest = Math.max(rawWidth, rawHeight);

  if (longest <= maxEdge) {
    return { width: rawWidth, height: rawHeight, scale: 1, profile };
  }

  const scale = maxEdge / longest;
  return {
    width: clamp(Math.round(rawWidth * scale), 1, maxEdge),
    height: clamp(Math.round(rawHeight * scale), 1, maxEdge),
    scale,
    profile,
  };
}

export function validateGlbFileMeta(name, size) {
  const fileName = String(name ?? '');
  const lower = fileName.toLowerCase();
  if (lower.endsWith('.gltf')) {
    return {
      ok: false,
      error:
        'External .gltf files cannot be loaded from a single drop. Export a self-contained binary .glb file (up to 32 MiB).',
    };
  }
  if (!lower.endsWith('.glb')) {
    return {
      ok: false,
      error:
        'Unsupported file type. Drop or choose a single self-contained .glb file (up to 32 MiB).',
    };
  }
  if (!Number.isFinite(size) || size <= 0) {
    return { ok: false, error: `"${fileName}" is empty.` };
  }
  if (size > MAX_GLB_BYTES) {
    return {
      ok: false,
      error: `"${fileName}" is ${formatBytes(size)}. Maximum local GLB size is 32 MiB.`,
    };
  }
  return { ok: true, error: null };
}

export function hasGlbHeader(buffer) {
  if (!(buffer instanceof ArrayBuffer) || buffer.byteLength < 12) return false;
  const view = new DataView(buffer);
  return view.getUint32(0, true) === GLB_MAGIC_UINT32;
}

export function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes < 0) return '0 B';
  if (bytes < 1024) return `${Math.round(bytes)} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
}

export function formatCount(value) {
  if (!Number.isFinite(value) || value < 0) return '0';
  return Math.round(value).toLocaleString('en-US');
}

export function stripGlbExtension(fileName) {
  const clean = String(fileName ?? '').trim();
  if (!clean) return 'Imported model';
  return clean.replace(/\.glb$/i, '') || clean;
}
