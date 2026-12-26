// Decide whether this browser can run the game before anything large downloads.
// check() never throws. It returns { ok, adapter, device, title, steps } and the page shows the rest.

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

// Which quality to start with, from what the browser reports about the device. Nothing is
// measured here, so the page also lets the player choose. device is { adapter, agent, memory,
// cores, touch }: the adapter from check(), navigator.userAgent, what computer() found
// and whether the main pointer is a finger.
export function suggest(device) {
  const info = device.adapter?.info ?? {};
  const kind = family(device.agent ?? '');
  const limits = device.adapter?.limits;
  const touch = device.touch || kind === 'ios' || kind === 'android';
  const start = startTier({ fallback: info.isFallbackAdapter, limits, touch, cores: device.cores, memory: device.memory });
  // Only fall back to the original vendor guess when texture limits are unavailable.
  if (!start.unknown) return { preset: start.tier, reason: start.reason + '.' };
  const maker = `${info.vendor ?? ''} ${info.description ?? ''}`.toLowerCase();
  if (/nvidia|geforce|rtx|amd|radeon/.test(maker)) return { preset: 'high', reason: 'The browser reports NVIDIA or AMD graphics.' };
  return { preset: 'medium', reason: 'The browser does not report the adapter limits.' };
}

// The requiredLimits for a large scene: what the adapter has, up to 1 GB. Without them every device
// gets 256 MB for a buffer and 128 MB for one that a shader reads. A limit takes no memory by itself.
export function largeBuffers(limits) {
  const wanted = {};
  for (const name of ['maxBufferSize', 'maxStorageBufferBindingSize'])
    if (limits?.[name] > 0) wanted[name] = Math.min(limits[name], 2 ** 30);
  return wanted;
}

// env is { gpu, secure, agent }. The page passes navigator.gpu, isSecureContext and navigator.userAgent.
export async function check(env) {
  const stop = (title, ...steps) => ({ ok: false, adapter: null, title, steps });
  if (!env.gpu) {
    // Browsers hide WebGPU on plain http, except on this computer.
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
  // Ask for whichever compressed texture formats the adapter supports and for the buffers of a
  // large scene, without requiring either. A device without the formats transcodes universal
  // textures to RGBA8. One that refuses the buffers starts with the smallest ones of WebGPU. Time stamps
  // let a profiler see how long the graphics card takes.
  const requiredFeatures = ['texture-compression-bc', 'texture-compression-astc', 'texture-compression-etc2', 'timestamp-query']
    .filter((feature) => adapter.features?.has?.(feature));
  let device = null;
  for (const wanted of [{ requiredFeatures, requiredLimits: largeBuffers(adapter.limits) }, { requiredFeatures }, {}]) {
    try {
      device = await adapter.requestDevice(wanted);
    } catch {
      // The next one asks for less. After the last this counts as no device.
    }
    if (device) break;
  }
  if (!device)
    return stop('The browser has WebGPU, but its graphics device did not start.', 'Close other tabs and programs that use the graphics card, then reload this page.',
      'Update the graphics driver.');
  // A software adapter draws correctly but slowly. The game still starts.
  return { ok: true, adapter, device, slow: adapter.info?.isFallbackAdapter === true, title: '', steps: [] };
}

// Decide from measured frame times whether to lower the quality. The aim is 60 frames a second:
// at most `share` of the frames may take longer than `slow` milliseconds, one and a half refreshes
// of a 60 Hz display. Give frame() the milliseconds between two frames. After the first `warm`
// frames it judges `count` at a time and answers { preset, median, late } when the preset misses:
// at once when the middle frame is slow, and when two groups in a row have too many late frames.
// Once a preset has held, three groups in a row must miss, so one busy moment changes nothing but
// a crowd that stays or a device that grows warm does. It never raises the quality, so it cannot
// go back and forth.
export function tuner(preset, { warm = 45, count = 90, slow = 25, share = 0.05 } = {}) {
  const order = ['low', 'medium', 'high'];
  let skip = warm, times = [], missed = 0, held = false, done = order.indexOf(preset) <= 0;
  return {
    frame(milliseconds) {
      if (done) return null;
      if (milliseconds > 250) {
        // The tab was hidden or the renderer restarted. Start the count again.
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

// Resolution presets, most pixels first. A preset caps the device pixel ratio and the pixel count.
// "high" is the size the page has always drawn, and the scripted ?smoke run keeps it.
export const TIERS = {
  high: { label: 'High', ratio: 2, pixels: 2560 * 1440 },
  medium: { label: 'Medium', ratio: 1.5, pixels: 1920 * 1080 },
  low: { label: 'Low', ratio: 1, pixels: 1280 * 720 },
};

// The canvas size in pixels for a box in CSS pixels. limit is the device's maxTextureDimension2D.
export function renderSize({ width, height, ratio = 1, tier = 'high', limit = 8192 }) {
  const preset = TIERS[tier] ?? TIERS.high;
  const dense = Math.min(ratio > 0 ? ratio : 1, preset.ratio);
  const scale = dense * Math.min(1, Math.sqrt(preset.pixels / Math.max(1, width * height * dense * dense)));
  const side = (length) => Math.max(16, Math.min(limit, Math.round(length * scale) || 0));
  return { width: side(width), height: side(height) };
}

// What the browser says about the computer, as startTier() and suggest() take it. Brave hands out random numbers
// for both, so that nobody is tracked by them. A fast computer would start low, so there they count as unknown.
export const computer = (navigator) => (navigator.brave ? {} : { memory: navigator.deviceMemory, cores: navigator.hardwareConcurrency });

// The preset a new player starts with, from what the device reports. Nothing here reads a
// graphics card or browser name. limits are the adapter's, since a device
// reports only what the page asked for. This is a starting point and measures no frame.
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

// Which preset applies. query is ?quality=, stored is the player's saved choice, auto is startTier().tier.
// An unknown name is ignored, so an old link or a damaged save still starts the game.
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

// What the player reads, for example "Automatic: Medium, 1920 × 1080".
export function qualityLabel({ mode, tier, width, height }) {
  const who = mode === 'auto' ? 'Automatic' : mode === 'manual' ? 'Manual' : 'Fixed';
  return `${who}: ${(TIERS[tier] ?? TIERS.high).label}, ${width} × ${height}`;
}
