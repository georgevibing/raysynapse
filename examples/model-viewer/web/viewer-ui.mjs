import {
  adjustFlightSpeed,
  computeFlightDisplacement,
  createCameraState,
  DEFAULT_QUALITY_INDEX,
  formatBytes,
  formatCount,
  getQualityProfile,
  hasFlightMotionKey,
  hasGlbHeader,
  lookBy,
  orbitBy,
  radToDeg,
  resetCamera,
  setLightAzimuthDegrees,
  setPitchDegrees,
  setYawDegrees,
  setZoom,
  stepLight,
  stripGlbExtension,
  toggleFlight,
  validateGlbFileMeta,
  zoomByFactor,
  zoomByWheel,
} from './camera.mjs';
import {
  InteractiveViewport,
  readQualityPlan,
  sameQualityOutput,
  selectQuality,
  formatQualitySummary,
  getQualityPresetInfo,
  LIVE_QUALITY_PRESET_COUNT,
  QUALITY_PRESET,
} from './quality.mjs';
import { readUpscale, selectUpscale, techniqueChoices, UpscaleTransition, UPSCALE_QUALITY_MESSAGE } from './upscaling.mjs';
import {
  ALBEDO_MIP_DEBUG,
  applyStudioToModule,
  createStudioState,
  createTaaSettler,
  usesTemporalSampling,
  cycleDebugMode,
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
  setFocalMm,
  setSaturation,
  setTemperature,
  toggleBloom,
  toggleFilmic,
  toggleStudio,
} from './studio.mjs';

const DEFAULT_SCENE_TITLE = 'Rangefinder';

const TOAST_ICONS = {
  info: '<svg viewBox="0 0 16 16" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round"><circle cx="8" cy="8" r="6.5"/><path d="M8 7.2v3.6"/><circle cx="8" cy="5" r=".6" fill="currentColor" stroke="none"/></svg>',
  warn: '<svg viewBox="0 0 16 16" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round"><path d="M8 2.2 14.3 13H1.7z"/><path d="M8 6.2v3.2"/><circle cx="8" cy="11.2" r=".55" fill="currentColor" stroke="none"/></svg>',
  error:
    '<svg viewBox="0 0 16 16" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round"><circle cx="8" cy="8" r="6.5"/><path d="M5.6 5.6l4.8 4.8M10.4 5.6l-4.8 4.8"/></svg>',
  busy: '<svg viewBox="0 0 16 16" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round"><path d="M8 2a6 6 0 1 1-4.24 1.76"/></svg>',
};

class ViewerError extends Error {
  constructor(title, message, steps = []) {
    super(message);
    this.name = 'ViewerError';
    this.title = title;
    this.steps = steps;
  }
}

const el = {
  stage: document.getElementById('stage'),
  canvas: document.getElementById('canvas'),
  sceneTitle: document.getElementById('scene-title'),
  sceneMeta: document.getElementById('scene-meta'),
  assetStats: document.getElementById('asset-stats'),
  cameraModeLabel: document.getElementById('camera-mode-label'),
  importCamera: document.getElementById('btn-file-camera'),
  importHint: document.getElementById('file-camera-info'),
  renderRes: document.getElementById('render-res'),
  qualityTop: document.getElementById('quality-top'),
  qualityPanel: document.getElementById('quality-panel'),
  qualitySpec: document.getElementById('quality-spec'),
  qualityModeNote: document.getElementById('quality-mode-note'),
  btnStudioDock: document.getElementById('btn-studio-dock'),
  btnStudioPanel: document.getElementById('btn-studio-panel'),
  btnBloomPanel: document.getElementById('btn-bloom-panel'),
  btnFilmicPanel: document.getElementById('btn-filmic-panel'),
  selectDebug: document.getElementById('select-debug'),
  outDebug: document.getElementById('out-debug'),
  albedoMipKey: document.getElementById('albedo-mip-key'),
  rangeFocal: document.getElementById('range-focal'),
  outFocal: document.getElementById('out-focal'),
  btnFocalDec: document.getElementById('btn-focal-dec'),
  btnFocalInc: document.getElementById('btn-focal-inc'),
  rangeExposure: document.getElementById('range-exposure'),
  outExposure: document.getElementById('out-exposure'),
  btnExposureDec: document.getElementById('btn-exposure-dec'),
  btnExposureInc: document.getElementById('btn-exposure-inc'),
  rangeTemperature: document.getElementById('range-temperature'),
  outTemperature: document.getElementById('out-temperature'),
  btnTemperatureDec: document.getElementById('btn-temperature-dec'),
  btnTemperatureInc: document.getElementById('btn-temperature-inc'),
  rangeBloom: document.getElementById('range-bloom'),
  outBloom: document.getElementById('out-bloom'),
  rangeContrast: document.getElementById('range-contrast'),
  outContrast: document.getElementById('out-contrast'),
  rangeSaturation: document.getElementById('range-saturation'),
  outSaturation: document.getElementById('out-saturation'),
  btnStudioReset: document.getElementById('btn-studio-reset'),
  flightBanner: document.getElementById('flight-banner'),
  flightSpeed: document.getElementById('flight-speed'),
  btnExitFlight: document.getElementById('btn-exit-flight'),
  toast: document.getElementById('toast'),
  toastIcon: document.getElementById('toast-icon'),
  toastMessage: document.getElementById('toast-message'),
  toastClose: document.getElementById('toast-close'),
  inspector: document.getElementById('inspector'),
  btnInspectorToggle: document.getElementById('btn-inspector-toggle'),
  btnInspectorClose: document.getElementById('btn-inspector-close'),
  btnOpenDock: document.getElementById('btn-open-dock'),
  btnOpenPanel: document.getElementById('btn-open-panel'),
  btnExampleTop: document.getElementById('btn-example-top'),
  btnExamplePanel: document.getElementById('btn-example-panel'),
  btnZoomOut: document.getElementById('btn-zoom-out'),
  btnZoomIn: document.getElementById('btn-zoom-in'),
  btnZoomDec: document.getElementById('btn-zoom-dec'),
  btnZoomInc: document.getElementById('btn-zoom-inc'),
  dockZoom: document.getElementById('dock-zoom'),
  outYaw: document.getElementById('out-yaw'),
  outPitch: document.getElementById('out-pitch'),
  outZoom: document.getElementById('out-zoom'),
  outLight: document.getElementById('out-light'),
  rangeYaw: document.getElementById('range-yaw'),
  rangePitch: document.getElementById('range-pitch'),
  rangeZoom: document.getElementById('range-zoom'),
  rangeLight: document.getElementById('range-light'),
  btnYawDec: document.getElementById('btn-yaw-dec'),
  btnYawInc: document.getElementById('btn-yaw-inc'),
  btnPitchDec: document.getElementById('btn-pitch-dec'),
  btnPitchInc: document.getElementById('btn-pitch-inc'),
  btnLightDec: document.getElementById('btn-light-dec'),
  btnLightInc: document.getElementById('btn-light-inc'),
  btnLightDock: document.getElementById('btn-light-dock'),
  dockLightLabel: document.getElementById('dock-light-label'),
  btnLightPanel: document.getElementById('btn-light-panel'),
  btnFlyDock: document.getElementById('btn-fly-dock'),
  btnResetDock: document.getElementById('btn-reset-dock'),
  btnHelp: document.getElementById('btn-help'),
  btnHelpClose: document.getElementById('btn-help-close'),
  shortcutsDialog: document.getElementById('shortcuts-dialog'),
  dropzone: document.getElementById('dropzone'),
  curtain: document.getElementById('curtain'),
  curtainTitle: document.getElementById('curtain-title'),
  curtainDetail: document.getElementById('curtain-detail'),
  curtainSteps: document.getElementById('curtain-steps'),
  curtainActions: document.getElementById('curtain-actions'),
  btnReload: document.getElementById('btn-reload'),
  glbInput: document.getElementById('glb-input'),
  srStatus: document.getElementById('sr-status'),
};

const state = {
  camera: createCameraState(),
  studio: createStudioState(),
  studioTouched: false,
  activePlan: null,
  viewport: new InteractiveViewport(),
  resizeNotice: null,
  qualityIndex: DEFAULT_QUALITY_INDEX,
  device: null,
  module: null,
  adapterLabel: 'WebGPU',
  maxTextureDimension: 8192,
  fatal: false,
  loadingScene: false,
  lastRenderSize: '',
  lastQualitySpec: '',
  inspectorOpen: window.innerWidth >= 1350,
  scene: {
    isExample: true,
    name: DEFAULT_SCENE_TITLE,
    fileName: 'example.pack',
    fileBytes: null,
    stats: null,
    warnings: [],
  },
};


const heldKeys = new Set();
const activePointers = new Map();
const taaSettler = createTaaSettler();
const usesFrameHistory = () => usesTemporalSampling(state.studio) ||
  Boolean(state.module && !state.studio.debug && state.module._rs_upscale_info(0) && state.module._rs_upscale_choice(0));
let lastPinchDistance = 0;
let skipHoverLook = true;
let lastHover = null;
let dragDepth = 0;
let rafId = 0;
let lastFrameTime = 0;
let packGlbPromise = null;
let dprMediaQuery = null;

window.errors = [];

function announce(message) {
  if (!el.srStatus) return;
  const text = String(message ?? '').trim();
  if (!text) {
    el.srStatus.textContent = '';
    return;
  }
  if (el.srStatus.textContent === text) {
    el.srStatus.textContent = '';
    requestAnimationFrame(() => {
      el.srStatus.textContent = text;
    });
    return;
  }
  el.srStatus.textContent = text;
}

function setCurtain(title, detail, { error = false, steps = [] } = {}) {
  el.curtain.hidden = false;
  el.curtain.classList.toggle('is-error', error);
  el.curtain.setAttribute('role', error ? 'alert' : 'status');
  el.curtain.setAttribute('aria-live', error ? 'assertive' : 'polite');
  el.curtainTitle.textContent = title;
  el.curtainDetail.textContent = detail;
  el.curtainSteps.replaceChildren();
  if (steps.length > 0) {
    for (const step of steps) {
      const li = document.createElement('li');
      li.textContent = step;
      el.curtainSteps.append(li);
    }
    el.curtainSteps.hidden = false;
  } else {
    el.curtainSteps.hidden = true;
  }
  el.curtainActions.hidden = !error;
}

function hideCurtain() {
  el.curtain.hidden = true;
}

function showToast(message, tone = 'info') {
  el.toast.className = `toast toast--${tone}`;
  el.toast.setAttribute('role', tone === 'error' ? 'alert' : 'status');
  el.toastIcon.innerHTML = TOAST_ICONS[tone] ?? TOAST_ICONS.info;
  el.toastMessage.textContent = message;
  el.toast.hidden = false;
}

function hideToast() {
  el.toast.hidden = true;
  el.toastMessage.textContent = '';
}

function readModuleError(mod) {
  if (!mod || typeof mod._rs_error !== 'function') return '';
  try {
    const ptr = mod._rs_error();
    if (!ptr) return '';
    if (typeof mod.UTF8ToString === 'function') {
      return String(mod.UTF8ToString(ptr) ?? '').trim();
    }
  } catch {
    return '';
  }
  return '';
}

// C++ _rs_fly(0, 0, 0) toggles flight on every call in both directions.
// Call this ONLY when transitioning between orbit and flight.
function toggleNativeFlight() {
  if (state.module && typeof state.module._rs_fly === 'function') {
    state.module._rs_fly(0, 0, 0);
  }
}

function formatSignedDegrees(radians) {
  const deg = Math.round(radToDeg(radians));
  return `${deg > 0 ? '+' : ''}${deg}°`;
}

function formatPositiveDegrees(radians) {
  return `${Math.round(radToDeg(radians)) % 360}°`;
}

function formatAdapterLabel(adapter) {
  const info = adapter?.info;
  if (!info) return 'WebGPU';
  const desc = String(info.description ?? '').trim();
  if (desc) return desc;
  const parts = [info.vendor, info.architecture]
    .map((part) => String(part ?? '').trim())
    .filter(Boolean);
  return parts.length > 0 ? parts.join(' · ') : 'WebGPU';
}

function setInspectorOpen(open) {
  state.inspectorOpen = Boolean(open);
  el.inspector.dataset.open = String(state.inspectorOpen);
  if ('inert' in el.inspector) {
    el.inspector.inert = !state.inspectorOpen;
  }
  el.btnInspectorToggle.setAttribute('aria-expanded', String(state.inspectorOpen));
}

function setShortcutsOpen(open) {
  const show = Boolean(open);
  el.shortcutsDialog.hidden = !show;
  el.btnHelp.setAttribute('aria-expanded', String(show));
  if (show) {
    el.btnHelpClose.focus();
  }
}

const upscaleTransition = new UpscaleTransition();
function syncUpscaleUI() {
  if (!state.module) return;
  const upscale = readUpscale(state.module);
  const mode = document.getElementById('upscale-mode'), technique = document.getElementById('upscale-technique');
  mode.value = String(upscale.mode);
  mode.disabled = technique.disabled = !upscale.eligible;
  if (technique.dataset.mask !== String(upscale.techniqueMask)) {
    technique.replaceChildren();
    for (const { label, value } of techniqueChoices(upscale.techniqueMask)) technique.add(new Option(label, value));
    technique.dataset.mask = String(upscale.techniqueMask);
  }
  technique.value = String(upscale.techniqueMask & (1 << upscale.technique) ? upscale.technique : 0);
  const line = document.getElementById('upscale-status');
  const text = !upscale.eligible ? UPSCALE_QUALITY_MESSAGE : upscale.summary +
    (upscaleTransition.message ? '. ' + upscaleTransition.message : '');
  if (line.textContent !== text) line.textContent = text;
}

function syncQualityUI() {
  const plan = state.activePlan;
  const activeIndex = plan?.requested ?? state.qualityIndex;
  for (const group of [el.qualityTop, el.qualityPanel]) {
    for (const button of group.querySelectorAll('button[data-quality]')) {
      const checked = Number(button.dataset.quality) === activeIndex;
      button.setAttribute('aria-checked', String(checked));
      button.tabIndex = checked ? 0 : -1;
    }
  }
  const summary = formatQualitySummary(plan);
  if (summary !== state.lastQualitySpec) {
    state.lastQualitySpec = summary;
    el.qualitySpec.textContent = summary;
  }
}

function syncSceneUI() {
  const { scene } = state;
  el.sceneTitle.textContent = scene.name;
  el.btnExampleTop.hidden = scene.isExample;
  el.btnExamplePanel.disabled = scene.isExample || state.loadingScene;

  if (scene.isExample) {
    el.sceneMeta.textContent = `Built-in example · ${state.adapterLabel}`;
    el.assetStats.textContent = 'Drop a self-contained .glb anywhere on the viewport.';
  } else {
    const parts = [];
    if (scene.hasTake) {
      parts.push(scene.take
        ? (state.camera.flying ? 'Take held' : state.module._rs_take_playing()
          ? 'Playing take' : `Frame ${Math.floor(state.module._rs_take_frame())}`)
        : 'T camera take');
    }
    if (scene.rig) {
      const mod = state.module;
      const count = mod._rs_clip_count();
      if (count) {
        const name = mod.UTF8ToString(mod._rs_clip_name()).replace(/[\p{Cc}\p{Cf}\p{Zl}\p{Zp}]/gu, ' ');
        el.sceneTitle.textContent = name.trim() ? name : '(unnamed)';
        parts.push(`Clip ${mod._rs_clip_index() + 1}/${count}`);
        if (!scene.take) {
          parts.push(!scene.paused && mod._rs_clip_playing() ? 'Playing' : `Paused at ${mod._rs_clip_time().toFixed(2)} s`);
        }
      } else {
        parts.push('Rest pose');
      }
    }
    if (scene.stats) {
      if (Number.isFinite(scene.stats.triangles)) {
        parts.push(`${formatCount(scene.stats.triangles)} tris`);
      }
      if (Number.isFinite(scene.stats.materials)) {
        const count = scene.stats.materials;
        parts.push(`${formatCount(count)} ${count === 1 ? 'mat' : 'mats'}`);
      }
    }
    if (Number.isFinite(scene.fileBytes)) {
      parts.push(formatBytes(scene.fileBytes));
    }
    const summary = parts.length > 0 ? parts.join(' · ') : scene.fileName;
    el.sceneMeta.textContent = `${summary} · ${state.adapterLabel}`;

    const detail = [];
    if (scene.take) detail.push('T orbit', 'P pause/play', 'J/L step', 'K replay');
    if (!scene.take && scene.rig && state.module._rs_clip_count()) {
      detail.push('P pause/play', 'J/L step', 'K rewind');
    }
    if (scene.rig && state.module._rs_clip_count() > 1) {
      detail.push('N cut', 'M blend (250 ms)', 'Shift for previous');
    }
    if (scene.demo) detail.push('U reload files');
    if (scene.demo && scene.rig && state.module._rs_clip_count()) {
      detail.push(scene.take ? 'Shift+U keep take' : 'Shift+U keep action');
    }
    if (scene.stats) {
      if (Number.isFinite(scene.stats.vertices)) {
        detail.push(`${formatCount(scene.stats.vertices)} vertices`);
      }
      if (Number.isFinite(scene.stats.triangles)) {
        detail.push(`${formatCount(scene.stats.triangles)} triangles`);
      }
      if (Number.isFinite(scene.stats.materials)) {
        detail.push(`${formatCount(scene.stats.materials)} materials`);
      }
    }
    if (Number.isFinite(scene.fileBytes)) {
      detail.push(formatBytes(scene.fileBytes));
    }
    el.assetStats.textContent =
      detail.length > 0 ? detail.join(' · ') : `Loaded locally from ${scene.fileName}`;
  }
}

function syncCameraUI() {
  const { camera } = state;
  const yawDeg = Math.round(radToDeg(camera.yaw));
  const pitchDeg = Math.round(radToDeg(camera.pitch));
  const lightDeg = Math.round(radToDeg(camera.lightAzimuth)) % 360;
  const zoomText = `${camera.zoom.toFixed(2)}×`;

  el.rangeYaw.value = String(yawDeg);
  el.outYaw.value = formatSignedDegrees(camera.yaw);

  el.rangePitch.value = String(pitchDeg);
  el.outPitch.value = formatSignedDegrees(camera.pitch);

  el.rangeZoom.value = camera.zoom.toFixed(2);
  el.outZoom.value = zoomText;
  el.dockZoom.value = zoomText;

  el.rangeLight.value = String(lightDeg);
  el.outLight.value = formatPositiveDegrees(camera.lightAzimuth);

  const playing = camera.lightPlaying;
  el.btnLightDock.setAttribute('aria-pressed', String(playing));
  el.btnLightPanel.setAttribute('aria-pressed', String(playing));
  el.dockLightLabel.textContent = playing ? 'Pause' : 'Light';
  const panelLabel = el.btnLightPanel.querySelector('.inline-toggle-label');
  if (panelLabel) panelLabel.textContent = playing ? 'Pause' : 'Sweep';

  const flying = camera.flying;
  el.stage.classList.toggle('is-flying', flying);
  el.flightBanner.hidden = !flying;
  el.flightSpeed.textContent = `${camera.flightSpeed.toFixed(2)}×`;
  el.btnFlyDock.setAttribute('aria-pressed', String(flying));
  const { importedCamera, cameraHint, usingCamera } = state.scene;
  el.importCamera.hidden = !importedCamera;
  document.getElementById('group-camera').closest('section').classList.toggle('uses-file-camera', Boolean(usingCamera));
  el.importCamera.disabled = flying;
  for (const control of [el.rangeFocal, el.btnFocalDec, el.btnFocalInc]) {
    if (control) control.disabled = Boolean(usingCamera);
  }
  if (el.rangeFocal) el.rangeFocal.closest('.control-row').hidden = Boolean(usingCamera);
  el.importCamera.textContent = usingCamera ? 'Return to orbit' : 'Use file camera';
  el.importCamera.setAttribute('aria-pressed', String(Boolean(usingCamera)));
  el.importHint.hidden = !(importedCamera || cameraHint);
  el.importHint.textContent = importedCamera
    ? importedCamera.name + ' · ' + radToDeg(importedCamera.yfov).toFixed(1) + '° vertical'
    : cameraHint || '';
  el.cameraModeLabel.textContent = flying ? 'Flight' : state.scene.take ? 'Take' : usingCamera ? 'File' : 'Orbit';
  const locked = Boolean(state.scene.take || usingCamera);
  for (const control of [el.rangeYaw, el.btnYawDec, el.btnYawInc, el.rangePitch, el.btnPitchDec,
      el.btnPitchInc, el.rangeZoom, el.btnZoomIn, el.btnZoomInc, el.btnZoomOut, el.btnZoomDec]) {
    control.disabled = locked;
  }
}

function syncStudioUI() {
  const { studio } = state;
  el.btnStudioDock?.setAttribute('aria-pressed', String(studio.enabled));
  el.btnStudioPanel?.setAttribute('aria-pressed', String(studio.enabled));
  const studioPanelLabel = el.btnStudioPanel?.querySelector('.inline-toggle-label');
  if (studioPanelLabel) studioPanelLabel.textContent = studio.enabled ? 'On' : 'Off';

  el.btnBloomPanel?.setAttribute('aria-pressed', String(studio.bloom > 0));
  el.btnFilmicPanel?.setAttribute('aria-pressed', String(studio.filmic));

  const debugMode = getDebugMode(studio.debug);
  if (el.selectDebug) el.selectDebug.value = String(debugMode.index);
  if (el.outDebug) el.outDebug.value = debugMode.label;
  if (el.albedoMipKey) el.albedoMipKey.hidden = !studio.enabled || debugMode.index !== ALBEDO_MIP_DEBUG;

  if (el.rangeFocal) el.rangeFocal.value = String(studio.focalMm);
  if (el.outFocal) el.outFocal.value = formatFocalMm(studio.focalMm);

  if (el.rangeExposure) el.rangeExposure.value = studio.exposureEV.toFixed(1);
  if (el.outExposure) el.outExposure.value = formatExposureEV(studio.exposureEV);

  if (el.rangeTemperature) el.rangeTemperature.value = studio.temperature.toFixed(2);
  if (el.outTemperature) el.outTemperature.value = formatTemperature(studio.temperature);

  if (el.rangeBloom) el.rangeBloom.value = studio.bloom.toFixed(2);
  if (el.outBloom) el.outBloom.value = formatBloom(studio.bloom);

  if (el.rangeContrast) el.rangeContrast.value = studio.contrast.toFixed(2);
  if (el.outContrast) el.outContrast.value = formatFactor(studio.contrast);

  if (el.rangeSaturation) el.rangeSaturation.value = studio.saturation.toFixed(2);
  if (el.outSaturation) el.outSaturation.value = formatFactor(studio.saturation);

  if (el.qualityModeNote) {
    el.qualityModeNote.textContent = studio.enabled ? 'Studio' : 'Direct';
  }
}

function clearTransientInput() {
  heldKeys.clear();
  for (const pointerId of activePointers.keys()) {
    try {
      if (el.canvas.hasPointerCapture?.(pointerId)) {
        el.canvas.releasePointerCapture(pointerId);
      }
    } catch {
      // Ignore already-released pointer captures.
    }
  }
  activePointers.clear();
  lastPinchDistance = 0;
  skipHoverLook = true;
  lastHover = null;
  lastFrameTime = 0;
  if (document.pointerLockElement === el.canvas) {
    document.exitPointerLock?.();
  }
}

function handleFatalError(title, message, steps = []) {
  state.fatal = true;
  state.camera.lightPlaying = false;
  clearTransientInput();
  if (rafId) {
    cancelAnimationFrame(rafId);
    rafId = 0;
  }
  if (!window.errors.includes(message)) {
    window.errors.push(message);
  }
  setCurtain(title, message, { error: true, steps });
  announce(`${title}. ${message}`);
}

function drawNow() {
  if (state.fatal || !state.module || !state.device) return false;
  const rect = el.stage.getBoundingClientRect();
  if (!Number.isFinite(rect.width) || !Number.isFinite(rect.height) || rect.width <= 0 || rect.height <= 0) {
    return false;
  }
  const dpr = Math.max(
    1,
    Math.min(4, Number.isFinite(window.devicePixelRatio) && window.devicePixelRatio > 0 ? window.devicePixelRatio : 1),
  );
  const rawWidth = Math.max(1, Math.round(rect.width * dpr));
  const rawHeight = Math.max(1, Math.round(rect.height * dpr));
  let ok;
  try {
    // Returning to the original viewport after recovery can leave the GPU
    // extent unchanged. Start the same sequence as a successful resize back.
    if (state.viewport.rejected && state.viewport.width === rawWidth && state.viewport.height === rawHeight) {
      resetModuleHistory(state.module);
    }
    ok = state.viewport.draw(state.module, rawWidth, rawHeight, state.camera, state.qualityIndex, readModuleError);
  } catch (error) {
    handleFatalError('Renderer Stopped', error instanceof Error ? error.message : String(error), [
      'Reload the page to reinitialize WebGPU and WebAssembly.',
    ]);
    return false;
  }

  if (!ok) {
    const reason = readModuleError(state.module) || 'Frame submission failed.';
    handleFatalError('Renderer Stopped', reason, [
      'Try a smaller window and reload the page to reinitialize WebGPU.',
    ]);
    return false;
  }

  state.activePlan = readQualityPlan(state.module);
  state.qualityIndex = state.activePlan.requested;
  syncUpscaleUI();
  const sizeChanged = state.viewport.changed;
  const sizeLabel = `${state.activePlan.extent.width} × ${state.activePlan.extent.height}`;
  if (sizeChanged) {
    taaSettler.arm(usesFrameHistory());
    const rejected = state.viewport.rejected;
    el.canvas.classList.toggle('is-resize-fallback', Boolean(rejected));
    if (rejected) {
      state.resizeNotice = `Resize failed. Playing at ${sizeLabel}. Resize again to retry. ${rejected.reason}`.trim();
      showToast(state.resizeNotice, 'warn');
      announce(state.resizeNotice);
    } else if (state.resizeNotice) {
      if (el.toastMessage.textContent === state.resizeNotice) hideToast();
      state.resizeNotice = null;
    }
  }
  if (sizeLabel !== state.lastRenderSize) {
    state.lastRenderSize = sizeLabel;
    el.renderRes.value = sizeLabel;
  }
  if (sizeChanged || state.lastQualitySpec !== formatQualitySummary(state.activePlan)) syncQualityUI();
  return true;
}

function requestDraw({ resetHistory = false } = {}) {
  if (state.fatal || !state.module) return;
  if (resetHistory) {
    resetModuleHistory(state.module);
  }
  taaSettler.arm(usesFrameHistory());
  if (!rafId) {
    rafId = requestAnimationFrame(stepFrame);
  }
}

function stepFrame(now) {
  rafId = 0;
  if (state.fatal || !state.module) return;

  const dt = lastFrameTime > 0 ? (now - lastFrameTime) / 1000 : 0;
  let keepRunning = false;

  const playing = state.scene.stagePose ? !state.scene.paused : state.scene.rig && state.module._rs_clip_playing();
  if (state.scene.take) {
    if (!state.camera.flying && state.module._rs_take_playing()) {
      // Hold the frame while fetching an edit, just as the native file read does.
      if (!state.loadingScene) state.module._rs_take_advance(dt);
      keepRunning = Boolean(state.module._rs_take_playing());
      if (!keepRunning) {
        syncSceneUI();
        taaSettler.arm(usesFrameHistory());
      }
    }
  } else if (playing) {
    state.scene.seconds += Math.min(Math.max(dt, 0), 0.1);
    state.module._rs_time(state.scene.seconds);
    keepRunning = true;
  }

  if (state.camera.flying) {
    const move = computeFlightDisplacement(heldKeys, dt, state.camera.flightSpeed);
    if (move) {
      if (typeof state.module._rs_fly === 'function') {
        state.module._rs_fly(move.dx, move.dy, move.dz);
      }
      keepRunning = true;
    } else if (hasFlightMotionKey(heldKeys)) {
      keepRunning = true;
    }
  }

  if (state.camera.lightPlaying) {
    stepLight(state.camera, dt);
    syncCameraUI();
    keepRunning = true;
  }

  const drew = drawNow();
  // Returning from a camera take resamples the clip inside the draw. Read the
  // paused orbit time after that submission, not from the last take frame.
  if (drew && state.scene.refreshClipTime) {
    state.scene.refreshClipTime = false;
    syncSceneUI();
  }
  const settling = drew && !state.fatal && taaSettler.consumeFrame(usesFrameHistory());
  const changingUpscale = drew && !state.fatal && upscaleTransition.afterFrame(readUpscale(state.module));
  if (drew) syncUpscaleUI();
  if (drew && (keepRunning || settling || changingUpscale) && !state.fatal) {
    lastFrameTime = keepRunning ? now : 0;
    rafId = requestAnimationFrame(stepFrame);
  } else {
    if (!drew) taaSettler.clear();
    lastFrameTime = 0;
  }
}

function commitStudioChange({ resetHistory = false, activate = true } = {}) {
  if (activate && !state.studio.enabled) {
    state.studio.enabled = true;
    resetHistory = true;
  }
  state.studioTouched = true;
  syncStudioUI();
  applyStudioToModule(state.module, state.studio);
  // A paused take should settle to the same sequence as seeking directly to that frame.
  const pausedTake = state.scene.take && !state.module._rs_take_playing() && !state.camera.flying;
  requestDraw({ resetHistory: resetHistory || pausedTake });
}

function handleToggleStudio() {
  if (!state.module || state.fatal) return;
  const result = toggleStudio(state.studio);
  commitStudioChange({ resetHistory: result.shouldResetHistory, activate: false });
  announce(result.enabled ? 'Studio look enabled' : 'Studio look disabled');
}

function handleDebug({ index, backwards = false }) {
  if (!state.module || state.fatal) return;
  if (index === undefined) {
    cycleDebugMode(state.studio, backwards);
  } else {
    // A direct shortcut can restore a selected inspection view after Studio was switched off.
    const restore = index > 0 && index === state.studio.debug && !state.studio.enabled;
    if (!setDebugMode(state.studio, index) && !restore) {
      syncStudioUI();
      return;
    }
  }
  const mode = getDebugMode(state.studio.debug);
  commitStudioChange({ activate: mode.index !== 0 });
  announce(`Debug inspector: ${mode.label}`);
}

function handleToggleBloom() {
  if (!state.module || state.fatal) return;
  if (!state.studio.enabled) state.studio.bloom = 0;
  const result = toggleBloom(state.studio);
  commitStudioChange();
  announce(result.enabled ? `Bloom enabled (${formatBloom(result.bloom)})` : 'Bloom disabled');
}

function handleToggleFilmic() {
  if (!state.module || state.fatal) return;
  const { shouldResetHistory } = toggleFilmic(state.studio);
  commitStudioChange({ resetHistory: shouldResetHistory, activate: false });
  announce(state.studio.filmic ? 'Filmic tone curve enabled' : 'Filmic tone curve disabled');
}

function handleResetStudio() {
  if (!state.module || state.fatal) return;
  resetStudioSettings(state.studio);
  commitStudioChange({ resetHistory: true });
  announce('Studio optics and finish reset');
}

function setQuality(index) {
  if (state.fatal) return;
  const presetInfo = getQualityPresetInfo(index);
  if (!presetInfo) return;
  if (presetInfo.offlineOnly || presetInfo.index === QUALITY_PRESET.REFERENCE) {
    const notice =
      'Reference is offline-only and unavailable in the live viewer (no scene-linear capture or convergence).';
    showToast(notice, 'warn');
    announce(notice);
    return;
  }
  if (presetInfo.index === state.qualityIndex) return;

  if (!state.module) return;
  const previous = state.activePlan;
  const { ok, plan } = selectQuality(state.module, presetInfo.index);
  state.activePlan = plan;
  state.qualityIndex = plan.requested;
  syncQualityUI();
  if (!ok) {
    const error = readModuleError(state.module) || 'Quality change rejected.';
    showToast(error, 'error');
    announce(error);
  } else {
    announce(formatQualitySummary(plan));
  }
  // An equivalent preset needs only the new label. Leave a paused frame
  // untouched and let an active take keep its existing animation callback.
  const retrySize = ok && state.viewport.rejected !== null;
  if (retrySize) state.viewport.rejected = null;
  if (!ok || retrySize || !sameQualityOutput(previous, plan)) requestDraw({ resetHistory: true });
}

function handleToggleLight() {
  state.camera.lightPlaying = !state.camera.lightPlaying;
  lastFrameTime = 0;
  syncCameraUI();
  announce(state.camera.lightPlaying ? 'Key light sweep playing' : 'Key light sweep paused');
  requestDraw();
}

function toggleImportedCamera() {
  const { module: mod, scene, camera } = state;
  if (!mod || state.fatal || camera.flying || !scene.importedCamera) return;
  const c = scene.importedCamera;
  const ok = scene.usingCamera ? mod._rs_clear_import_camera()
    : mod._rs_set_import_camera(...c.eye, ...c.forward, ...c.up, c.yfov, c.aspect ?? 0, c.znear, c.zfar ?? 0);
  if (!ok) {
    showToast(readModuleError(mod) || 'Cannot use this camera. The previous view is still active.', 'error');
    return;
  }
  scene.usingCamera = !scene.usingCamera;
  clearTransientInput();
  syncCameraUI();
  announce(scene.usingCamera ? 'Using camera ' + c.name : 'Returned to orbit camera.');
  requestDraw({ resetHistory: true });
}

function handleToggleFlight() {
  if (!state.module || state.fatal) return;
  const result = toggleFlight(state.camera);
  clearTransientInput();
  if (result.shouldToggleFly) {
    toggleNativeFlight();
  }
  if (state.scene.take || state.scene.usingCamera) {
    if (result.flying) {
      state.camera.yaw = state.module._rs_flight_yaw();
      state.camera.pitch = state.module._rs_flight_pitch();
    }
    syncSceneUI();
  }
  syncCameraUI();
  announce(
    result.flying
      ? 'Free flight enabled. Move mouse to look and use W A S D to move.'
      : state.scene.take ? 'Returned to camera take.' : state.scene.usingCamera ? 'Returned to file camera.' : 'Returned to orbit camera.',
  );
  requestDraw({ resetHistory: !result.flying });
}

function handleExitFlight() {
  if (!state.module || state.fatal || !state.camera.flying) return;
  handleToggleFlight();
}

function handleResetView() {
  if (!state.module || state.fatal) return;
  const result = resetCamera(state.camera);
  if (state.scene.stagePose) Object.assign(state.camera, state.scene.stagePose);
  clearTransientInput();
  if (result.shouldToggleFly) {
    toggleNativeFlight();
  }
  if (state.scene.usingCamera && state.module._rs_clear_import_camera()) state.scene.usingCamera = false;
  if (state.scene.take) {
    state.module._rs_take_key('T'.charCodeAt(0));
    state.scene.take = false;
    state.scene.refreshClipTime = state.scene.rig && state.scene.paused;
    syncSceneUI();
  }
  syncCameraUI();
  announce('Camera and lighting reset');
  requestDraw({ resetHistory: true });
}

async function getPackGlb() {
  if (!packGlbPromise) {
    packGlbPromise = import('./pack-glb.mjs').then((mod) => {
      const fn = typeof mod.packGlb === 'function' ? mod.packGlb : mod.default;
      if (typeof fn !== 'function') {
        throw new Error('pack-glb.mjs does not export packGlb.');
      }
      return { packGlb: fn, format: mod.formatImportReportText };
    });
  }
  try {
    return await packGlbPromise;
  } catch (error) {
    packGlbPromise = null;
    throw error;
  }
}

// What a game import does with the same file. It keeps clips, which this page's quick
// preview leaves out, so say so in the importer's own words. Empty when the shared report
// is missing from an older copy of the page.
async function gameImportText(name, buffer) {
  try {
    const { foreseeLines, glbJson } = await import('./model-report.mjs');
    const json = glbJson(buffer);
    if (!json) return '';
    const lines = foreseeLines(name, json);
    return ['In a game', ...lines.map((line) => '  ' + line),
      '  This page previews the rest pose. A game, or node raysynapse/animation/model.mjs with the',
      '  Windows viewer, imports the file as described here.'].join('\n');
  } catch {
    return '';
  }
}

// All strings in the report can originate from the dropped file.
function showImportReport(report, format, failure = '', game = '') {
  const panel = document.getElementById('import-report');
  panel.hidden = !report && !failure;
  panel.open = Boolean(failure);
  panel.querySelector('summary').textContent = failure
    ? 'Last import failed'
    : 'Import report' + (report ? ' - ' + report.summary.badge : '');
  panel.querySelector('pre').textContent = [failure, game, report && format(report)].filter(Boolean).join('\n\n');
  const save = panel.querySelector('button');
  save.hidden = !report;
  save.onclick = report ? () => {
    const link = document.createElement('a');
    link.href = URL.createObjectURL(new Blob([JSON.stringify({ report, failure }, null, 2)], {
      type: 'application/json',
    }));
    link.download = 'import-report.json';
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 1000);
  } : null;
}

async function loadGlbFile(file) {
  if (state.loadingScene || state.fatal || !state.module) return;
  const meta = validateGlbFileMeta(file?.name, file?.size);
  if (!meta.ok) {
    showImportReport(null, null, meta.error);
    showToast(meta.error, 'error');
    return;
  }

  state.loadingScene = true;
  syncSceneUI();
  showToast(`Packing "${file.name}" locally…`, 'busy');

  let wroteInputPack = false;
  let inspection, format, game = '';
  try {
    const buffer = await file.arrayBuffer();
    if (!hasGlbHeader(buffer)) {
      throw new Error(
        `"${file.name}" does not start with a valid binary glTF (.glb) header. Previous scene preserved.`,
      );
    }

    game = await gameImportText(file.name, buffer);
    const tools = await getPackGlb();
    format = tools.format;
    const packed = await tools.packGlb(buffer, { fileName: file.name, camera: true });
    inspection = packed.report;
    if (!(packed?.bytes instanceof Uint8Array) || packed.bytes.byteLength === 0) {
      throw new Error('GLB packer produced empty scene data. Previous scene preserved.');
    }

    if (!state.module.FS || typeof state.module.FS.writeFile !== 'function') {
      throw new Error('Emscripten virtual filesystem is unavailable in viewer.js.');
    }

    state.module.FS.writeFile('/input.pack', packed.bytes);
    wroteInputPack = true;
    const loaded = state.module._rs_load(0, 0);
    if (!loaded) {
      const detail = readModuleError(state.module) || 'Renderer rejected the packed model.';
      throw new Error(
        `Could not load "${file.name}": ${detail} Reload the page if the previous scene does not recover.`,
      );
    }

    // Successful _rs_load resets C++ to orbit with flight offset cleared.
    resetCamera(state.camera);
    clearTransientInput();

    // The pack still omits camera nodes, but the viewer can apply one directly.
    // Keep diagnostics in the saved report. Don't obscure a usable shot with a warning.
    const cameras = inspection?.features?.approximated?.find(item => item.code === 'scene.cameras_omitted');
    const handled = packed.camera && cameras?.count === 1 ? cameras.detail : null;
    const warnings = Array.isArray(packed.warnings)
      ? packed.warnings.map((w) => String(w).trim()).filter(w => w && w !== handled)
      : [];

    state.scene = {
      isExample: false,
      name: stripGlbExtension(file.name),
      fileName: file.name,
      fileBytes: file.size,
      stats: packed.stats ?? null,
      importedCamera: packed.camera,
      cameraHint: cameras ? packed.cameraHint : '',
      warnings,
    };

    syncCameraUI();
    syncSceneUI();
    state.viewport.rejected = null;
    state.activePlan = readQualityPlan(state.module);
    syncQualityUI();
    if (warnings.length > 0) {
      const preview = warnings.slice(0, 2).join(' · ');
      const extra = warnings.length > 2 ? ` (+${warnings.length - 2} more)` : '';
      showToast(`Loaded "${file.name}" with warnings: ${preview}${extra}`, 'warn');
    } else {
      hideToast();
    }
    showImportReport(inspection, format, '', game);
    announce(`Loaded ${state.scene.name}`);
    if (state.studioTouched) applyStudioToModule(state.module, state.studio);
    requestDraw({ resetHistory: true });
  } catch (error) {
    const message = error instanceof Error ? error.message : String(error);
    showImportReport(error?.report ?? inspection, format, message, game);
    showToast(message, 'error');
    requestDraw();
  } finally {
    if (wroteInputPack && typeof state.module?.FS?.unlink === 'function') {
      try {
        state.module.FS.unlink('/input.pack');
      } catch {
        // Ignore cleanup failure; keep the rendered scene and any load error intact.
      }
    }
    state.loadingScene = false;
    syncSceneUI();
  }
}

function loadExampleScene() {
  if (state.loadingScene || state.fatal || !state.module || state.scene.isExample) return;
  showImportReport();
  const loaded = state.module._rs_load(1, 0);
  if (!loaded) {
    const detail = readModuleError(state.module) || 'Could not reload example.pack.';
    showToast(detail, 'error');
    return;
  }

  // Successful _rs_load resets C++ to orbit with flight offset cleared.
  resetCamera(state.camera);
  clearTransientInput();

  state.scene = {
    isExample: true,
    name: DEFAULT_SCENE_TITLE,
    fileName: 'example.pack',
    fileBytes: null,
    stats: null,
    warnings: [],
  };

  hideToast();
  syncCameraUI();
  syncSceneUI();
  state.viewport.rejected = null;
  state.activePlan = readQualityPlan(state.module);
  syncQualityUI();
  announce('Restored built-in Rangefinder');
  if (state.studioTouched) applyStudioToModule(state.module, state.studio);
  requestDraw({ resetHistory: true });
}

async function initWebGPU() {
  if (typeof WebAssembly !== 'object') {
    throw new ViewerError(
      'WebAssembly Unavailable',
      'This browser cannot run WebAssembly modules required by the renderer.',
      ['Use a modern Chromium, Edge, Firefox, or Safari browser with WebAssembly enabled.'],
    );
  }

  if (!('gpu' in navigator) || !navigator.gpu) {
    const steps = window.isSecureContext
      ? [
          'Use a WebGPU-capable browser such as current Chromium, Chrome, Edge, or Safari.',
          'Confirm hardware graphics acceleration is enabled in browser settings.',
        ]
      : [
          'WebGPU requires a secure context (https://, http://localhost, or http://127.0.0.1).',
          'Serve this folder from a local or HTTPS web server instead of opening file:// directly.',
        ];
    throw new ViewerError(
      'WebGPU Not Available',
      'navigator.gpu is unavailable in this browser session.',
      steps,
    );
  }

  let adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
  if (!adapter) {
    adapter = await navigator.gpu.requestAdapter();
  }
  if (!adapter) {
    throw new ViewerError(
      'No WebGPU Adapter Found',
      'The browser did not return a compatible graphics adapter.',
      [
        'Enable hardware acceleration in browser settings and restart the browser.',
        'Check that your GPU drivers support WebGPU.',
      ],
    );
  }

  const isFallback = adapter.info?.isFallbackAdapter === true || adapter.isFallbackAdapter === true;
  if (isFallback) {
    throw new ViewerError(
      'Hardware WebGPU Required',
      'Only a software fallback WebGPU adapter was detected.',
      [
        'Enable hardware graphics acceleration in your browser.',
        'Open this viewer on a device with a hardware WebGPU driver.',
      ],
    );
  }

  const requiredFeatures = [];
  for (const feature of ['texture-compression-bc', 'texture-compression-astc', 'texture-compression-etc2', 'texture-formats-tier1']) {
    if (adapter.features?.has(feature)) {
      requiredFeatures.push(feature);
    }
  }

  const requiredLimits = {};
  const desiredLimits = {
    maxBufferSize: 512 * 1024 * 1024,
    maxStorageBufferBindingSize: 128 * 1024 * 1024,
    maxTextureDimension2D: 8192,
  };
  if (adapter.limits) {
    for (const [key, ceiling] of Object.entries(desiredLimits)) {
      const available = adapter.limits[key];
      if (typeof available === 'number' && available > 0) {
        requiredLimits[key] = Math.min(available, ceiling);
      }
    }
  }

  let device;
  try {
    device = await adapter.requestDevice({ requiredFeatures, requiredLimits });
  } catch {
    try {
      device = await adapter.requestDevice({ requiredFeatures });
    } catch {
      device = await adapter.requestDevice();
    }
  }

  device.addEventListener('uncapturederror', (event) => {
    const message = event?.error?.message || 'Uncaptured WebGPU validation error.';
    handleFatalError('WebGPU Error', message, [
      'Reload the page to reset the graphics device.',
      'If this happened after opening a custom GLB, try a smaller or lower-resolution asset.',
    ]);
  });

  device.lost.then((info) => {
    if (info?.reason === 'destroyed') return;
    const message = info?.message || 'The WebGPU device was lost.';
    handleFatalError('Graphics Device Lost', message, [
      'Reload the viewer to acquire a fresh WebGPU device.',
    ]);
  });

  return { adapter, device };
}

function wirePointerControls() {
  const { canvas } = el;

  canvas.addEventListener('pointerdown', (e) => {
    if (!el.shortcutsDialog.hidden) {
      setShortcutsOpen(false);
    }

    if (state.camera.flying) {
      if (e.pointerType === 'mouse') {
        if (e.button !== 0) return;
        if (document.pointerLockElement !== canvas) {
          canvas.requestPointerLock?.()?.catch?.(() => {});
        }
        return;
      }
      canvas.setPointerCapture(e.pointerId);
      activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      return;
    }

    if (e.pointerType === 'mouse' && e.button !== 0) return;
    canvas.setPointerCapture(e.pointerId);
    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });

    if (activePointers.size === 2) {
      const [a, b] = Array.from(activePointers.values());
      lastPinchDistance = Math.hypot(b.x - a.x, b.y - a.y);
    }
  });

  canvas.addEventListener('pointermove', (e) => {
    if (state.camera.flying) {
      if (e.pointerType === 'mouse') {
        if (document.pointerLockElement === canvas) return;
        if (skipHoverLook) {
          lastHover = { x: e.clientX, y: e.clientY };
          skipHoverLook = false;
          return;
        }
        const dx = lastHover ? e.clientX - lastHover.x : e.movementX || 0;
        const dy = lastHover ? e.clientY - lastHover.y : e.movementY || 0;
        lastHover = { x: e.clientX, y: e.clientY };
        if (dx !== 0 || dy !== 0) {
          lookBy(state.camera, dx, dy);
          syncCameraUI();
          requestDraw();
        }
        return;
      }

      const prev = activePointers.get(e.pointerId);
      if (!prev) return;
      const dx = e.clientX - prev.x;
      const dy = e.clientY - prev.y;
      activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (dx !== 0 || dy !== 0) {
        lookBy(state.camera, dx, dy);
        syncCameraUI();
        requestDraw();
      }
      return;
    }

    const prev = activePointers.get(e.pointerId);
    if (!prev) return;

    if (state.scene.take || state.scene.usingCamera) return;
    if (activePointers.size === 1) {
      const dx = e.clientX - prev.x;
      const dy = e.clientY - prev.y;
      activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (dx !== 0 || dy !== 0) {
        orbitBy(state.camera, dx, dy);
        syncCameraUI();
        requestDraw();
      }
      return;
    }

    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
    const [a, b] = Array.from(activePointers.values());
    const dist = Math.hypot(b.x - a.x, b.y - a.y);
    if (lastPinchDistance > 0 && dist > 0) {
      zoomByFactor(state.camera, dist / lastPinchDistance);
      syncCameraUI();
      requestDraw();
    }
    lastPinchDistance = dist;
  });

  function releasePointer(e) {
    if (!activePointers.has(e.pointerId)) return;
    activePointers.delete(e.pointerId);
    try {
      if (canvas.hasPointerCapture?.(e.pointerId)) {
        canvas.releasePointerCapture(e.pointerId);
      }
    } catch {
      // Ignore already-released capture.
    }
    if (activePointers.size < 2) {
      lastPinchDistance = 0;
    }
  }

  canvas.addEventListener('pointerup', releasePointer);
  canvas.addEventListener('pointercancel', releasePointer);
  canvas.addEventListener('lostpointercapture', releasePointer);

  canvas.addEventListener('pointerleave', () => {
    skipHoverLook = true;
    lastHover = null;
  });

  // Pointer Lock emits relative deltas via mousemove; ignore pointermove while locked.
  canvas.addEventListener('mousemove', (e) => {
    if (!state.camera.flying || document.pointerLockElement !== canvas) return;
    const dx = e.movementX || 0;
    const dy = e.movementY || 0;
    if (dx !== 0 || dy !== 0) {
      lookBy(state.camera, dx, dy);
      syncCameraUI();
      requestDraw();
    }
  });

  document.addEventListener('pointerlockchange', () => {
    skipHoverLook = true;
    lastHover = null;
  });

  canvas.addEventListener(
    'wheel',
    (e) => {
      e.preventDefault();
      if (state.camera.flying) {
        adjustFlightSpeed(state.camera, e.deltaY, e.deltaMode);
        syncCameraUI();
      } else if (!state.scene.take && !state.scene.usingCamera) {
        zoomByWheel(state.camera, e.deltaY, e.deltaMode);
        syncCameraUI();
        requestDraw();
      }
    },
    { passive: false },
  );
}

function wireKeyboardControls() {
  const flightKeyCodes = new Set([
    'KeyW',
    'KeyA',
    'KeyS',
    'KeyD',
    'KeyQ',
    'KeyE',
    'ShiftLeft',
    'ShiftRight',
    'KeyC',
  ]);

  function isNativeSpaceTarget(target) {
    if (!(target instanceof HTMLElement)) return false;
    const tag = target.tagName;
    if (tag === 'BUTTON' || tag === 'SELECT' || tag === 'A') return true;
    if (tag === 'INPUT' && target.type !== 'range') return true;
    return false;
  }

  function isTextOrSelectTarget(target) {
    if (!(target instanceof HTMLElement)) return false;
    if (target.isContentEditable) return true;
    const tag = target.tagName;
    if (tag === 'SELECT' || tag === 'TEXTAREA') return true;
    if (tag === 'INPUT' && target.type !== 'range') return true;
    return false;
  }

  window.addEventListener('keydown', (e) => {
    if (state.fatal || e.isComposing || e.ctrlKey || e.metaKey || e.altKey) return;

    if (e.code === 'Escape') {
      if (!el.shortcutsDialog.hidden) {
        e.preventDefault();
        setShortcutsOpen(false);
        el.btnHelp.focus();
        return;
      }
      if (document.pointerLockElement === el.canvas) {
        document.exitPointerLock?.();
        return;
      }
      if (window.innerWidth < 960 && state.inspectorOpen) {
        setInspectorOpen(false);
        return;
      }
      return;
    }

    const isBacktick = e.code === 'Backquote' || e.key === '`';
    if (isBacktick) {
      e.preventDefault();
      if (!e.repeat) handleToggleFlight();
      return;
    }

    const isQuestion = e.key === '?' || (e.code === 'Slash' && e.shiftKey);
    if (isQuestion) {
      e.preventDefault();
      if (!e.repeat) setShortcutsOpen(el.shortcutsDialog.hidden);
      return;
    }

    const clipSwitch = e.code === 'KeyN' || e.code === 'KeyM';
    const clipTransport = !state.scene.take &&
      ((!state.scene.stagePose && e.code === 'KeyP') || ['KeyJ', 'KeyL', 'KeyK'].includes(e.code));
    if (state.scene.rig && (clipSwitch || clipTransport) &&
        !isTextOrSelectTarget(e.target)) {
      e.preventDefault();
      if (e.repeat && e.code !== 'KeyJ' && e.code !== 'KeyL') return;
      if (state.module._rs_clip_key(e.code.charCodeAt(3), e.shiftKey ? 1 : 0)) {
        if (state.scene.stagePose && (e.code === 'KeyJ' || e.code === 'KeyL')) state.scene.paused = true;
        syncSceneUI();
        announce(`${el.sceneTitle.textContent} · ${el.sceneMeta.textContent}`);
        requestDraw();
      }
      return;
    }
    if (state.scene.hasTake && !isTextOrSelectTarget(e.target) &&
        (e.code === 'KeyT' || (state.scene.take && ['KeyP', 'KeyJ', 'KeyK', 'KeyL'].includes(e.code)))) {
      e.preventDefault();
      if (state.camera.flying || (e.repeat && !['KeyJ', 'KeyL'].includes(e.code))) return;
      if (state.module._rs_take_key(e.code.charCodeAt(3))) {
        if (e.code === 'KeyT') {
          clearTransientInput();
          state.scene.take = !state.scene.take;
          state.scene.refreshClipTime = !state.scene.take && state.scene.rig && state.scene.paused;
        }
        lastFrameTime = 0;
        syncSceneUI();
        syncCameraUI();
        requestDraw({ resetHistory: e.code === 'KeyP' && !state.module._rs_take_playing() });
      }
      return;
    }
    if (e.code === 'KeyP' && state.scene.stagePose && !isTextOrSelectTarget(e.target)) {
      e.preventDefault();
      if (!e.repeat) {
        state.scene.paused = !state.scene.paused;
        if (state.scene.rig && state.module._rs_clip_count()) {
          if (Boolean(state.module._rs_clip_playing()) === state.scene.paused)
            state.module._rs_clip_key(80, 0);
          syncSceneUI();
        }
        announce(state.scene.paused ? 'Animation paused' : 'Animation playing');
        requestDraw();
      }
      return;
    }
    if (e.code === 'KeyR' && !isTextOrSelectTarget(e.target)) {
      e.preventDefault();
      if (!e.repeat) handleResetView();
      return;
    }
    if (e.code === 'KeyU' && (state.scene.demo || e.shiftKey) && !isTextOrSelectTarget(e.target)) {
      e.preventDefault();
      if (!e.repeat) void reloadDemo(e.shiftKey);
      return;
    }

    if (!isTextOrSelectTarget(e.target)) {
      if (e.code === 'KeyY') {
        e.preventDefault();
        if (!e.repeat) handleToggleStudio();
        return;
      }
      if (e.code === 'KeyI') {
        e.preventDefault();
        if (!e.repeat) handleDebug({ backwards: e.shiftKey });
        return;
      }
      if (!e.shiftKey && (e.code === 'Digit7' || e.code === 'Digit0')) {
        e.preventDefault();
        if (!e.repeat) handleDebug({ index: e.code === 'Digit7' ? ALBEDO_MIP_DEBUG : 0 });
        return;
      }
      if (e.code === 'KeyB') {
        e.preventDefault();
        if (!e.repeat) handleToggleBloom();
        return;
      }
      if (e.code === 'KeyF' && !e.shiftKey) {
        e.preventDefault();
        if (!e.repeat) handleToggleFilmic();
        return;
      }
      if (
        e.code === 'Digit1' ||
        e.code === 'Digit2' ||
        e.code === 'Digit3' ||
        e.code === 'Digit4' ||
        e.code === 'Digit5'
      ) {
        e.preventDefault();
        if (!e.repeat) setQuality(Number(e.code.charAt(5)) - 1);
        return;
      }
    }

    if (e.code === 'Space' && !isNativeSpaceTarget(e.target)) {
      e.preventDefault();
      if (!e.repeat) handleToggleLight();
      return;
    }

    if (state.camera.flying && flightKeyCodes.has(e.code)) {
      e.preventDefault();
      const hadMotion = hasFlightMotionKey(heldKeys);
      heldKeys.add(e.code);
      if (!hadMotion && hasFlightMotionKey(heldKeys)) {
        requestDraw();
      }
      return;
    }

    if (document.activeElement === el.canvas && !state.camera.flying && !state.scene.take && !state.scene.usingCamera) {
      let handled = true;
      if (e.code === 'ArrowLeft') orbitBy(state.camera, 18, 0);
      else if (e.code === 'ArrowRight') orbitBy(state.camera, -18, 0);
      else if (e.code === 'ArrowUp') orbitBy(state.camera, 0, 14);
      else if (e.code === 'ArrowDown') orbitBy(state.camera, 0, -14);
      else if (e.code === 'Equal' || e.code === 'NumpadAdd') zoomByFactor(state.camera, 1.15);
      else if (e.code === 'Minus' || e.code === 'NumpadSubtract')
        zoomByFactor(state.camera, 1 / 1.15);
      else handled = false;

      if (handled) {
        e.preventDefault();
        syncCameraUI();
        requestDraw();
      }
    }
  });

  window.addEventListener('keyup', (e) => {
    heldKeys.delete(e.code);
  });

  window.addEventListener('blur', clearTransientInput);
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) clearTransientInput();
  });
}

function wireFileDropAndPicker() {
  const triggerPicker = () => {
    if (state.loadingScene || state.fatal) return;
    el.glbInput.click();
  };

  el.btnOpenDock.addEventListener('click', triggerPicker);
  el.btnOpenPanel.addEventListener('click', triggerPicker);

  el.glbInput.addEventListener('change', () => {
    const file = el.glbInput.files?.[0];
    el.glbInput.value = '';
    if (file) void loadGlbFile(file);
  });

  const hasFilePayload = (event) => Array.from(event.dataTransfer?.types ?? []).includes('Files');

  window.addEventListener('dragenter', (e) => {
    if (!hasFilePayload(e)) return;
    e.preventDefault();
    dragDepth += 1;
    el.dropzone.hidden = false;
  });

  window.addEventListener('dragover', (e) => {
    if (!hasFilePayload(e)) return;
    e.preventDefault();
    if (e.dataTransfer) {
      e.dataTransfer.dropEffect = 'copy';
    }
  });

  window.addEventListener('dragleave', (e) => {
    if (!hasFilePayload(e)) return;
    e.preventDefault();
    dragDepth = Math.max(0, dragDepth - 1);
    if (dragDepth === 0) {
      el.dropzone.hidden = true;
    }
  });

  window.addEventListener('drop', (e) => {
    if (!hasFilePayload(e)) return;
    e.preventDefault();
    dragDepth = 0;
    el.dropzone.hidden = true;
    const files = e.dataTransfer?.files;
    if (!files || files.length === 0) return;
    if (files.length > 1) {
      showToast('Drop a single .glb file at a time.', 'error');
      return;
    }
    void loadGlbFile(files[0]);
  });
}

function wireToolbarAndInspector() {
  el.btnExampleTop.addEventListener('click', loadExampleScene);
  el.btnExamplePanel.addEventListener('click', loadExampleScene);

  el.btnLightDock.addEventListener('click', handleToggleLight);
  el.btnLightPanel.addEventListener('click', handleToggleLight);

  el.btnStudioDock?.addEventListener('click', handleToggleStudio);
  el.btnStudioPanel?.addEventListener('click', handleToggleStudio);
  el.btnBloomPanel?.addEventListener('click', handleToggleBloom);
  el.btnFilmicPanel?.addEventListener('click', handleToggleFilmic);
  el.selectDebug?.addEventListener('change', () => {
    handleDebug({ index: Number(el.selectDebug.value) });
  });
  el.rangeFocal?.addEventListener('input', () => {
    if (setFocalMm(state.studio, Number(el.rangeFocal.value))) {
      commitStudioChange();
    }
  });
  el.btnFocalDec?.addEventListener('click', () => {
    if (setFocalMm(state.studio, state.studio.focalMm - 5)) {
      commitStudioChange();
    }
  });
  el.btnFocalInc?.addEventListener('click', () => {
    if (setFocalMm(state.studio, state.studio.focalMm + 5)) {
      commitStudioChange();
    }
  });
  el.rangeExposure?.addEventListener('input', () => {
    if (setExposureEV(state.studio, Number(el.rangeExposure.value))) {
      commitStudioChange();
    }
  });
  el.btnExposureDec?.addEventListener('click', () => {
    if (setExposureEV(state.studio, state.studio.exposureEV - 0.5)) {
      commitStudioChange();
    }
  });
  el.btnExposureInc?.addEventListener('click', () => {
    if (setExposureEV(state.studio, state.studio.exposureEV + 0.5)) {
      commitStudioChange();
    }
  });
  el.rangeTemperature?.addEventListener('input', () => {
    if (setTemperature(state.studio, Number(el.rangeTemperature.value))) {
      commitStudioChange();
    }
  });
  el.btnTemperatureDec?.addEventListener('click', () => {
    if (setTemperature(state.studio, state.studio.temperature - 0.1)) {
      commitStudioChange();
    }
  });
  el.btnTemperatureInc?.addEventListener('click', () => {
    if (setTemperature(state.studio, state.studio.temperature + 0.1)) {
      commitStudioChange();
    }
  });
  el.rangeBloom?.addEventListener('input', () => {
    if (setBloom(state.studio, Number(el.rangeBloom.value))) {
      commitStudioChange();
    }
  });
  el.rangeContrast?.addEventListener('input', () => {
    if (setContrast(state.studio, Number(el.rangeContrast.value))) {
      commitStudioChange();
    }
  });
  el.rangeSaturation?.addEventListener('input', () => {
    if (setSaturation(state.studio, Number(el.rangeSaturation.value))) {
      commitStudioChange();
    }
  });
  el.btnStudioReset?.addEventListener('click', handleResetStudio);

  el.importCamera.addEventListener('click', toggleImportedCamera);
  el.btnFlyDock.addEventListener('click', handleToggleFlight);
  el.btnExitFlight.addEventListener('click', handleExitFlight);
  el.btnResetDock.addEventListener('click', handleResetView);

  el.btnInspectorToggle.addEventListener('click', () => {
    setInspectorOpen(!state.inspectorOpen);
  });
  el.btnInspectorClose.addEventListener('click', () => {
    setInspectorOpen(false);
    el.btnInspectorToggle.focus();
  });

  el.btnHelp.addEventListener('click', () => {
    setShortcutsOpen(el.shortcutsDialog.hidden);
  });
  el.btnHelpClose.addEventListener('click', () => {
    setShortcutsOpen(false);
    el.btnHelp.focus();
  });

  el.toastClose.addEventListener('click', hideToast);
  el.btnReload.addEventListener('click', () => location.reload());

  const zoomIn = () => {
    zoomByFactor(state.camera, 1.2);
    syncCameraUI();
    requestDraw();
  };
  const zoomOut = () => {
    zoomByFactor(state.camera, 1 / 1.2);
    syncCameraUI();
    requestDraw();
  };

  el.btnZoomIn.addEventListener('click', zoomIn);
  el.btnZoomInc.addEventListener('click', zoomIn);
  el.btnZoomOut.addEventListener('click', zoomOut);
  el.btnZoomDec.addEventListener('click', zoomOut);

  el.rangeYaw.addEventListener('input', () => {
    setYawDegrees(state.camera, Number(el.rangeYaw.value));
    syncCameraUI();
    requestDraw();
  });
  el.btnYawDec.addEventListener('click', () => {
    setYawDegrees(state.camera, radToDeg(state.camera.yaw) - 15);
    syncCameraUI();
    requestDraw();
  });
  el.btnYawInc.addEventListener('click', () => {
    setYawDegrees(state.camera, radToDeg(state.camera.yaw) + 15);
    syncCameraUI();
    requestDraw();
  });

  el.rangePitch.addEventListener('input', () => {
    setPitchDegrees(state.camera, Number(el.rangePitch.value));
    syncCameraUI();
    requestDraw();
  });
  el.btnPitchDec.addEventListener('click', () => {
    setPitchDegrees(state.camera, radToDeg(state.camera.pitch) - 10);
    syncCameraUI();
    requestDraw();
  });
  el.btnPitchInc.addEventListener('click', () => {
    setPitchDegrees(state.camera, radToDeg(state.camera.pitch) + 10);
    syncCameraUI();
    requestDraw();
  });

  el.rangeZoom.addEventListener('input', () => {
    setZoom(state.camera, Number(el.rangeZoom.value));
    syncCameraUI();
    requestDraw();
  });

  el.rangeLight.addEventListener('input', () => {
    state.camera.lightPlaying = false;
    setLightAzimuthDegrees(state.camera, Number(el.rangeLight.value));
    syncCameraUI();
    requestDraw();
  });
  el.btnLightDec.addEventListener('click', () => {
    state.camera.lightPlaying = false;
    setLightAzimuthDegrees(state.camera, radToDeg(state.camera.lightAzimuth) - 20);
    syncCameraUI();
    requestDraw();
  });
  el.btnLightInc.addEventListener('click', () => {
    state.camera.lightPlaying = false;
    setLightAzimuthDegrees(state.camera, radToDeg(state.camera.lightAzimuth) + 20);
    syncCameraUI();
    requestDraw();
  });

  for (const group of [el.qualityTop, el.qualityPanel]) {
    group.addEventListener('click', (e) => {
      const button = e.target.closest('button[data-quality]');
      if (!button) return;
      setQuality(Number(button.dataset.quality));
    });

    group.addEventListener('keydown', (e) => {
      if (e.code !== 'ArrowLeft' && e.code !== 'ArrowRight') return;
      e.preventDefault();
      const delta = e.code === 'ArrowRight' ? 1 : -1;
      const next =
        (state.qualityIndex + delta + LIVE_QUALITY_PRESET_COUNT) % LIVE_QUALITY_PRESET_COUNT;
      setQuality(next);
      const nextBtn = group.querySelector(`button[data-quality="${next}"]`);
      nextBtn?.focus();
    });
  }
}

function wireResizeAndPreferences() {
  if (typeof ResizeObserver === 'function') {
    const observer = new ResizeObserver(() => requestDraw());
    observer.observe(el.stage);
  } else {
    window.addEventListener('resize', () => requestDraw());
  }

  function watchDevicePixelRatio() {
    if (dprMediaQuery) {
      dprMediaQuery.removeEventListener?.('change', onDprChange);
    }
    dprMediaQuery = window.matchMedia(`(resolution: ${window.devicePixelRatio}dppx)`);
    dprMediaQuery.addEventListener?.('change', onDprChange, { once: true });
  }

  function onDprChange() {
    requestDraw();
    watchDevicePixelRatio();
  }

  watchDevicePixelRatio();

  const reducedMotion = window.matchMedia('(prefers-reduced-motion: reduce)');
  reducedMotion.addEventListener?.('change', (event) => {
    if (event.matches && state.camera.lightPlaying) {
      state.camera.lightPlaying = false;
      syncCameraUI();
    }
  });
}

// Explicit opt-in to fixed adjacent demo files. Query values never become paths.
async function loadDemo(mod, still, staged, rig, reload = false, keepClip = false) {
  const local = async (name, limit) => {
    const response = await fetch('./' + name, { redirect: 'error', cache: reload ? 'no-store' : 'default' });
    if (!response.ok || Number(response.headers.get('content-length')) > limit)
      throw new Error('Missing or oversized ' + name);
    const bytes = new Uint8Array(await response.arrayBuffer());
    if (!bytes.length || bytes.length > limit) throw new Error('Invalid size for ' + name);
    return bytes;
  };
  const copied = [];
  try {
    let size = 0;
    const maxBytes = 256 * 1024 * 1024;
    const files = staged ? [['demo.stage', 65536], ['demo.pack', maxBytes]] : [];
    if (rig) files.push(['demo.rig', maxBytes]);
    for (const [file, limit] of files) {
      const bytes = await local(file, limit);
      mod.FS.writeFile('/' + file, bytes);
      copied.push('/' + file);
      size += bytes.length;
    }
    const varnish = Number(staged && new URLSearchParams(location.search).has('varnish'));
    const loaded = keepClip ? mod._rs_reload_clip(Number(staged), varnish)
      : mod._rs_load(staged ? (rig ? 4 : 2) : 3, varnish);
    if (!loaded) throw new Error(readModuleError(mod) || (staged ? 'Invalid staged scene.' : 'Invalid rig.'));
    if (!staged) {
      if (still && mod._rs_clip_count() && !mod._rs_clip_seek(0)) throw new Error('Cannot pause clip.');
      state.scene = {
        isExample: false, name: 'Animation', fileName: 'demo.rig', fileBytes: size,
        warnings: [], rig: true, seconds: 0, demo: { staged, rig },
      };
      return;
    }
    // ?stage&rig&still can hold the stage clock while the rig itself is playing.
    // Carry that pause onto the new actor only after the replacement succeeded.
    if (keepClip && !state.scene.take && state.scene.paused && mod._rs_clip_playing()) mod._rs_clip_key(80, 0);
    const stagePose = {
      yaw: mod._rs_view(0),
      pitch: mod._rs_view(1),
      zoom: mod._rs_view(2),
      lightAzimuth: mod._rs_view(3),
    };
    const take = keepClip && Boolean(state.scene.take);
    state.scene = {
      isExample: false, name: 'Night Line', fileName: 'demo.pack', fileBytes: size,
      warnings: [], stagePose, rig, take,
      // T restores the orbit clock, which can be paused independently of a running take.
      seconds: take ? state.scene.seconds : 0,
      paused: take ? state.scene.paused : keepClip ? !mod._rs_clip_playing() : still,
      hasTake: Boolean(mod._rs_has_take()),
      demo: { staged, rig },
    };
    if (reload) return;
    Object.assign(state.camera, stagePose);
    state.studio = createStudioState({ enabled: true });
    state.studioTouched = true;
    applyStudioToModule(mod, state.studio);
    syncStudioUI();
    syncCameraUI();
  } catch (error) {
    if (staged && rig) {
      throw new ViewerError('Stage and Rig Load Failed', error.message, [
        'Install demo.pack, demo.stage and demo.rig beside index.html and reload.',
        'Open ?stage to try the same scene without the actor.',
      ]);
    }
    if (rig) {
      throw new ViewerError('Rig Load Failed', error.message, [
        'Place a compiled demo.rig beside index.html and reload.',
        'Remove ?rig from the address to open the built-in example.',
      ]);
    }
    throw new ViewerError('Stage Load Failed', error.message, [
      'Install demo.pack and demo.stage beside index.html and reload.',
      'Remove ?stage from the address to open the built-in example.',
    ]);
  } finally {
    for (const path of copied) {
      try { mod.FS.unlink(path); } catch { /* Preserve the original load result. */ }
    }
  }
}

// U: reread the same fixed demo files after a Blender re-export, without a page reload.
async function reloadDemo(keepClip = false) {
  const demo = state.scene.demo;
  if (state.loadingScene || state.fatal || !state.module || !el.curtain.hidden) return;
  if (keepClip && (!demo?.rig || !state.module._rs_clip_count())) {
    showToast('Open an animated demo.rig with ?rig before pressing Shift+U.', 'error');
    return;
  }
  if (!demo) return;
  if (typeof state.module._rs_recoveries !== 'function' || typeof state.module._rs_has_scene !== 'function' ||
      (keepClip && typeof state.module._rs_reload_clip !== 'function')) {
    showToast('Reload needs a matching viewer build. Update all player files together and refresh the page.', 'error');
    return;
  }
  const files = [...(demo.staged ? ['demo.pack', 'demo.stage'] : []), ...(demo.rig ? ['demo.rig'] : [])].join(' + ');
  const recoveries = state.module._rs_recoveries();
  state.loadingScene = true;
  syncSceneUI();
  showToast(`Reloading ${files}…`, 'busy');
  try {
    await loadDemo(state.module, false, demo.staged, demo.rig, true, keepClip);
  } catch (error) {
    const message = String(error instanceof Error ? error.message : error).replace(/\.*$/, '');
    // A failed upload rebuilds the previous pipeline; C++ reports when that also failed.
    if (!state.module._rs_has_scene()) {
      hideToast();
      handleFatalError('Reload Failed', `${message}.`, [
        'Re-export valid demo files beside index.html, then reload the page.',
      ]);
    } else {
      const notice = `Reload refused. ${message}. Fix the files and press ${keepClip ? 'Shift+U' : 'U'} again.`;
      showToast(notice, 'error');
      announce(notice);
      // A paused image must survive a rejected edit without advancing temporal samples.
      if (state.module._rs_recoveries() !== recoveries) requestDraw({ resetHistory: true });
    }
    return;
  } finally {
    state.loadingScene = false;
    lastFrameTime = 0;
    syncSceneUI();
  }
  if (state.fatal) return;

  if (!state.scene.take) {
    resetCamera(state.camera);
    if (state.scene.stagePose) Object.assign(state.camera, state.scene.stagePose);
    clearTransientInput();
  }
  if (state.studioTouched) applyStudioToModule(state.module, state.studio);
  state.viewport.rejected = null;
  state.activePlan = readQualityPlan(state.module);
  syncQualityUI();
  syncCameraUI();
  const action = state.scene.take ? 'Kept camera take' : keepClip ? 'Shift+U keeps this action' : 'U reloads again';
  const done = `Reloaded ${files} · ${action}`;
  showToast(done, 'info');
  announce(done);
  setTimeout(() => {
    if (!el.toast.hidden && el.toastMessage.textContent === done) hideToast();
  }, 3000);
  requestDraw({ resetHistory: true });
}

async function start() {
  for (const id of ['upscale-mode', 'upscale-technique']) document.getElementById(id).addEventListener('change', () => {
    if (!state.module) return;
    const mode = Number(document.getElementById('upscale-mode').value);
    const technique = Number(document.getElementById('upscale-technique').value);
    upscaleTransition.reset();
    const result = selectUpscale(state.module, mode, technique);
    syncUpscaleUI();
    if (!result.ok) {
      console.error(readModuleError(state.module) || result.message);
      showToast(result.message, 'warn');
    }
    else announce(result.state.summary);
    requestDraw();
  });
  setInspectorOpen(state.inspectorOpen);
  syncQualityUI();
  syncCameraUI();
  syncStudioUI();
  syncSceneUI();

  wirePointerControls();
  wireKeyboardControls();
  wireFileDropAndPicker();
  wireToolbarAndInspector();
  wireResizeAndPreferences();

  setCurtain('Preparing WebGPU Viewer', 'Checking hardware WebGPU support…');
  const { adapter, device } = await initWebGPU();
  state.device = device;
  state.adapterLabel = formatAdapterLabel(adapter);
  state.maxTextureDimension = device.limits?.maxTextureDimension2D || 8192;
  syncSceneUI();

  setCurtain('Loading Renderer', 'Importing WebAssembly module…');
  let viewerImport;
  try {
    viewerImport = await import('./viewer.js');
  } catch (error) {
    throw new ViewerError(
      'Missing WebAssembly Build',
      `Could not load ./viewer.js (${error instanceof Error ? error.message : String(error)}).`,
      [
        'Build the Emscripten target so viewer.js, viewer.wasm, and viewer.data sit beside index.html.',
        'Serve the built player directory over a local HTTP server (not file://).',
      ],
    );
  }

  const createViewer =
    typeof viewerImport.default === 'function' ? viewerImport.default : viewerImport.createViewer;
  if (typeof createViewer !== 'function') {
    throw new ViewerError(
      'Invalid Viewer Module',
      'viewer.js did not provide a default createViewer() factory function.',
      ['Rebuild the web target with Emscripten ES module export enabled.'],
    );
  }

  const mod = await createViewer({
    canvas: el.canvas,
    preinitializedWebGPUDevice: device,
    printErr: (text) => {
      if (text) console.error('[viewer]', text);
    },
  });

  if (typeof mod?._rs_load !== 'function' || typeof mod?._rs_draw !== 'function') {
    throw new ViewerError(
      'Incomplete Renderer Exports',
      'viewer.js is missing required _rs_load or _rs_draw exports.',
      ['Verify the Emscripten link flags export _rs_load, _rs_draw, _rs_error, and _rs_fly.'],
    );
  }

  state.module = mod;

  const texLimit = Math.max(32, Math.floor(state.maxTextureDimension || 8192));
  if (!mod._rs_set_quality_limits(texLimit, texLimit)) {
    throw Error(readModuleError(mod) || 'Could not set WebGPU quality limits');
  }

  const query = new URLSearchParams(location.search);
  const orrery = query.has('orrery');
  const staged = query.has('stage');
  const rig = query.has('rig');
  if (query.has('varnish') && !staged) {
    throw new ViewerError('Invalid Model', 'Varnish requires a staged luggage plate.', ['Try ?stage&varnish.']);
  }
  if ((orrery && (staged || rig)) || (!orrery && query.has('single'))) {
    throw new ViewerError('Invalid Model', 'Choose one scene.', ['Try ?orrery or ?orrery&single.']);
  }
  if (query.has('shot') && (!staged || query.getAll('shot').length !== 1)) {
    throw new ViewerError('Invalid Camera Take', 'Use a single shot frame with a stage.', ['Try ?stage&shot=0.']);
  }
  if (staged || rig) {
    if (rig) setCurtain('Loading Animation', 'Reading demo.rig...');
    else setCurtain('Loading Night Line', 'Preparing the railway hall...');
    await loadDemo(mod, query.has('still'), staged, rig);
    if (query.has('shot')) {
      const frame = query.get('shot');
      if (!/^\d{1,6}$/.test(frame) || !mod._rs_take_seek(Number(frame))) {
        throw new ViewerError('Invalid Camera Take', 'No track or frame outside its range.', [
          'Open ?stage without a shot frame to return to orbit.',
        ]);
      }
      state.scene.take = true;
      syncCameraUI();
    }
  } else {
    if (orrery) {
      setCurtain('Building Pocket Cosmos', 'Assembling the brass orbits...');
      state.scene = { isExample: false, name: 'Pocket Cosmos', fileName: 'orrery.hpp', warnings: [] };
    } else setCurtain('Loading Rangefinder', 'Uploading built-in example scene...');
  }
  const source = orrery ? (query.has('single') ? 6 : 5) : 1;
  if (!staged && !rig && !mod._rs_load(source, 0)) {
    const detail = readModuleError(mod) || 'Could not load /example.pack.';
    throw new ViewerError('Scene Load Failed', detail, [
      'Confirm viewer.data (containing example.pack) sits beside index.html from the Emscripten build.',
      'Reload the page after rebuilding the player directory.',
    ]);
  }

  state.activePlan = readQualityPlan(mod);
  syncQualityUI();

  // Render the initial frame before revealing the canvas so startup has no blank flash.
  if (!drawNow()) {
    throw new ViewerError(
      'Initial Frame Failed',
      readModuleError(mod) || 'The renderer failed to draw the first frame.',
      ['Check the browser console for WebGPU diagnostics and reload.'],
    );
  }

  await device.queue.onSubmittedWorkDone();
  if (window.errors.length > 0) {
    throw new ViewerError('WebGPU Validation Error', window.errors[0], [
      'Reload the viewer or inspect the browser console for details.',
    ]);
  }

  hideCurtain();
  syncSceneUI();
  if (staged || rig) {
    requestDraw();
    // A paused seek has already submitted the first of the 16 Studio samples.
    if (state.scene.take) taaSettler.consumeFrame(usesFrameHistory());
  }

  const readyQuality =
    state.qualityIndex === QUALITY_PRESET.CINEMATIC
      ? 'cinematic'
      : getQualityProfile(state.qualityIndex).id;
  return {
    adapter: state.adapterLabel,
    quality: readyQuality,
    preset: getQualityPresetInfo(state.activePlan?.requested)?.id ?? readyQuality,
    effectiveQuality: getQualityPresetInfo(state.activePlan?.effective)?.id ?? readyQuality,
    width: el.canvas.width,
    height: el.canvas.height,
  };
}

const ready = start();
ready.catch((error) => {
  if (error instanceof ViewerError) {
    handleFatalError(error.title, error.message, error.steps);
  } else {
    handleFatalError(
      'Cannot Start Viewer',
      error instanceof Error ? error.message : String(error),
      [
        'Serve this directory over HTTP or HTTPS in a hardware WebGPU browser.',
        'Confirm viewer.js, viewer.wasm, and viewer.data are present beside index.html.',
      ],
    );
  }
});
window.ready = ready;
