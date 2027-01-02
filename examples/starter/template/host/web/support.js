// Checks whether this browser can run the game before anything large downloads. check() never throws. It returns
// { ok, adapter, device, title, steps } for the page to display.

const BROWSERS = 'a current Chrome or Edge on a desktop computer';

function family(agent) {
  if (/iPhone|iPad|iPod/.test(agent)) return 'ios';
  if (/Firefox\//.test(agent)) return 'firefox';
  if (/Edg\//.test(agent)) return 'edge';
  if (/Chrome\//.test(agent)) return /Android/.test(agent) ? 'android' : /Linux/.test(agent) ? 'linux' : 'chrome';
  if (/Safari\//.test(agent)) return 'safari';
  return 'other';
}

// What to do when navigator.gpu is missing, by browser. The first step is the tested route.
// The second names the version in which that browser gained WebGPU.
const OPEN = `Open this page in ${BROWSERS}.`;
const MISSING = {
  ios: [OPEN, 'On this device WebGPU arrives with iOS or iPadOS 26, in every browser.'],
  safari: [OPEN, 'Safari has WebGPU from version 26.'],
  firefox: [OPEN, 'Firefox has WebGPU from version 141 on Windows and from later versions on macOS.'],
  android: [OPEN, 'Chrome on Android has WebGPU from version 121 on Android 12 or newer.'],
  linux: ['Open chrome://flags/#enable-unsafe-webgpu, choose Enabled and restart the browser.', 'Or open this page on Windows or macOS.'],
  chrome: ['Update the browser, then check that Settings > System > Use graphics acceleration is on.'],
  edge: ['Update the browser, then check that Settings > System > Use graphics acceleration is on.'],
  other: [OPEN],
};

// Initial quality preset from what the browser reports about the device, without a measurement. The player can
// override it. device is { adapter, agent, memory, cores, touch }: the adapter from check(),
// navigator.userAgent, the result of computer() and whether the main pointer is touch.
export function suggest(device) {
  const info = device.adapter?.info ?? {};
  const kind = family(device.agent ?? '');
  const limits = device.adapter?.limits;
  const touch = device.touch || kind === 'ios' || kind === 'android';
  const start = startTier({ fallback: info.isFallbackAdapter, limits, touch, cores: device.cores, memory: device.memory });
  // Guess from the vendor name only when the adapter reports no texture limit.
  if (!start.unknown) return { preset: start.tier, reason: start.reason + '.' };
  const maker = `${info.vendor ?? ''} ${info.description ?? ''}`.toLowerCase();
  if (/nvidia|geforce|rtx|amd|radeon/.test(maker)) return { preset: 'high', reason: 'The browser reports NVIDIA or AMD graphics.' };
  return { preset: 'medium', reason: 'The browser does not report the adapter limits.' };
}

// requiredLimits for large scenes and images: what the adapter has, up to what the renderer accepts. The WebGPU defaults
// are 256 MB for a buffer, 128 MB for a storage buffer binding and 8192 pixels for each side of a texture. A limit does not
// allocate memory.
const LARGEST = { maxBufferSize: Infinity, maxStorageBufferBindingSize: Infinity, maxTextureDimension2D: 16384 };
export function largeLimits(limits) {
  const wanted = {};
  for (const [name, largest] of Object.entries(LARGEST))
    if (limits?.[name] > 0) wanted[name] = Math.min(limits[name], largest);
  return wanted;
}

// env is { gpu, secure, agent }. The page passes navigator.gpu, isSecureContext and navigator.userAgent.
export async function check(env) {
  const stop = (title, ...steps) => ({ ok: false, adapter: null, title, steps });
  if (!env.gpu) {
    // Browsers expose WebGPU only in a secure context: https or localhost.
    if (!env.secure) return stop('This page needs a secure address.', 'Open it with https:// at the start of the address.', 'If this is your site, turn on HTTPS at your web host.');
    return stop('This browser cannot show 3D graphics with WebGPU, which the game needs.', ...MISSING[family(env.agent ?? '')]);
  }
  let adapter = null;
  try {
    adapter = await env.gpu.requestAdapter({ powerPreference: 'high-performance' });
  } catch {
    // Treated as no adapter.
  }
  if (!adapter) {
    try {
      // Headless Linux containers and software WebGPU adapters require forceFallbackAdapter.
      adapter = await env.gpu.requestAdapter({ forceFallbackAdapter: true });
    } catch {
      // Treated as no adapter.
    }
  }
  if (!adapter)
    return stop('The browser has WebGPU, but no graphics adapter is available.', 'Turn on graphics acceleration in the browser settings and restart it.',
      'Update the graphics driver.', 'On a remote desktop or virtual machine, open the page on the computer itself.');
  // Request the compressed texture formats that the adapter supports and the limits for large scenes and images,
  // without requiring either. Without the formats, universal textures are transcoded to RGBA8. Without the
  // limits, the device uses the WebGPU defaults. Timestamp queries give a profiler GPU times.
  const requiredFeatures = ['texture-compression-bc', 'texture-compression-astc', 'texture-compression-etc2', 'timestamp-query', 'texture-formats-tier1']
    .filter((feature) => adapter.features?.has?.(feature));
  let device = null;
  for (const wanted of [{ requiredFeatures, requiredLimits: largeLimits(adapter.limits) }, { requiredFeatures }, {}]) {
    try {
      device = await adapter.requestDevice(wanted);
    } catch {
      // The next attempt asks for less. After the last attempt the device counts as unavailable.
    }
    if (device) break;
  }
  if (!device)
    return stop('The browser has WebGPU, but its graphics device did not start.', 'Close other tabs and programs that use the graphics card, then reload this page.',
      'Update the graphics driver.');
  // A software adapter draws correctly but slowly, so the game still starts.
  return { ok: true, adapter, device, slow: adapter.info?.isFallbackAdapter === true, title: '', steps: [] };
}

// Decides from measured frame times whether to lower the quality. The target is 60 frames a second: at most
// `share` of the frames may take longer than `slow` milliseconds, 1.5 refresh intervals of a 60 Hz display. Pass
// frame() the milliseconds between two frames. After the first `warm` frames it evaluates groups of `count`
// frames and returns { preset, median, late } when the preset misses the target: at once when the median is
// slow, or after two consecutive groups with too many late frames. Once a preset has held, three consecutive
// groups must miss, so that a short load spike has no effect. It never raises the quality, which rules out
// oscillation.
export function tuner(preset, { warm = 45, count = 90, slow = 25, share = 0.05 } = {}) {
  const order = ['low', 'medium', 'high'];
  let skip = warm, times = [], missed = 0, held = false, done = order.indexOf(preset) <= 0;
  return {
    frame(milliseconds) {
      if (done) return null;
      if (milliseconds > 250) {
        // The tab was hidden or the renderer restarted. Restart the warm-up.
        skip = warm;
        times = [];
        missed = 0;
        return null;
      }
      if (skip > 0) return --skip, null;
      if (times.push(milliseconds) < count) return null;
      const median = times.sort((a, b) => a - b)[count >> 1];
      const late = times.filter((ms) => ms > slow).length / count;
      times = [];
      if (late <= share) return (missed = 0), (held = true), null;
      if (++missed < (held ? 3 : median > slow ? 1 : 2)) return null;
      preset = order[order.indexOf(preset) - 1];
      done = preset === 'low';
      skip = warm;
      missed = 0;
      held = false;
      return { preset, median, late };
    },
    stop() {
      done = true;
    },
    get done() {
      return done;
    },
  };
}

// Resolution presets in descending order. Each caps the device pixel ratio and the pixel count. The scripted
// ?smoke run uses "high".
export const TIERS = {
  high: { label: 'High', ratio: 2, pixels: 2560 * 1440 },
  medium: { label: 'Medium', ratio: 1.5, pixels: 1920 * 1080 },
  low: { label: 'Low', ratio: 1, pixels: 1280 * 720 },
};

// Whether to keep waiting for work in the background. count is the number of unfinished parts. True while it changes,
// and for `patience` ms after the last change.
export function progress(patience = 10000) {
  let left = 0, since = 0;
  return (count, now) => {
    if (count !== left) [left, since] = [count, now];
    return left > 0 && now - since < patience;
  };
}

// The canvas size in pixels for a box in CSS pixels. limit is the device's maxTextureDimension2D.
export function renderSize({ width, height, ratio = 1, tier = 'high', limit = 8192 }) {
  const preset = TIERS[tier] ?? TIERS.high;
  const dense = Math.min(ratio > 0 ? ratio : 1, preset.ratio);
  const scale = dense * Math.min(1, Math.sqrt(preset.pixels / Math.max(1, width * height * dense * dense)));
  const side = (length) => Math.max(16, Math.min(limit, Math.round(length * scale) || 0));
  return { width: side(width), height: side(height) };
}

// Memory and core count as startTier() and suggest() take them. Brave randomises both values to prevent
// fingerprinting, so they count as unknown there.
export const computer = (navigator) => (navigator.brave ? {} : { memory: navigator.deviceMemory, cores: navigator.hardwareConcurrency });

// Initial preset from what the device reports, without reading a graphics card or browser name. limits are those
// of the adapter, because a device reports only what was requested. No frame is measured.
export function startTier({ fallback = false, limits, cores = 0, memory = 0, touch = false } = {}) {
  const texture = Number(limits?.maxTextureDimension2D) || 0, buffer = Number(limits?.maxBufferSize) || 0;
  const start = (tier, reason) => ({ tier, reason });
  if (fallback) return start('low', 'software graphics adapter');
  if (cores > 0 && cores <= 2) return start('low', 'two processor cores or fewer');
  if (memory > 0 && memory <= 4) return start('low', '4 GB of memory or less');
  if (touch) return start('low', 'mobile device or touch as the main pointer');
  if (!texture) return { ...start('low', 'adapter limits not reported'), unknown: true };
  if (texture < 8192) return start('low', 'limited texture dimensions');
  if (texture >= 16384 && buffer >= 2 ** 30) return start('high', 'adapter reports large texture and buffer limits');
  return start('medium', 'adapter reports baseline limits');
}

// Selects the preset. query is ?quality=, stored is the saved choice and auto is startTier().tier. Unknown names
// are ignored, so an outdated link or a damaged save still starts the game.
export function pickQuality({ query, stored, auto, slow, smoke = false }) {
  for (const value of [query, smoke ? null : stored]) {
    const name = value === 'full' ? 'high' : value === 'balanced' ? 'medium' : value;
    if (name === 'auto') break;
    if (Object.hasOwn(TIERS, name ?? '')) return { mode: 'manual', tier: name };
  }
  if (smoke) return { mode: 'fixed', tier: 'high' };
  const tier = Object.hasOwn(TIERS, auto ?? '') ? auto : 'low';
  if (query !== 'auto' && Object.hasOwn(TIERS, slow ?? '') && TIERS[slow].pixels < TIERS[tier].pixels)
    return { mode: 'auto', tier: slow };
  return { mode: 'auto', tier };
}

// Label for the player, for example "Automatic: Medium, 1920 × 1080".
export function qualityLabel({ mode, tier, width, height }) {
  const who = mode === 'auto' ? 'Automatic' : mode === 'manual' ? 'Manual' : 'Fixed';
  return `${who}: ${(TIERS[tier] ?? TIERS.high).label}, ${width} × ${height}`;
}
