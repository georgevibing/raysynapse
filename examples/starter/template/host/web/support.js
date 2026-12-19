// Decide whether this browser can run the game before anything large downloads.
// check() never throws. It returns { ok, adapter, title, steps } and the page shows the rest.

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
  if (!adapter)
    return stop('The browser has WebGPU, but no graphics adapter is available.', 'Turn on graphics acceleration in the browser settings and restart it.',
      'Update the graphics driver.', 'On a remote desktop or virtual machine, open the page on the computer itself.');
  // A software adapter draws correctly but slowly. The game still starts.
  return { ok: true, adapter, slow: adapter.info?.isFallbackAdapter === true, title: '', steps: [] };
}

// Resolution presets, most pixels first. A preset caps the device pixel ratio and the pixel count.
// "full" is the size the page has always drawn, and the scripted ?smoke run keeps it.
export const TIERS = {
  full: { label: 'Full', ratio: 2, pixels: 2560 * 1440 },
  balanced: { label: 'Balanced', ratio: 1.5, pixels: 1920 * 1080 },
  low: { label: 'Low', ratio: 1, pixels: 1280 * 720 },
};

// The canvas size in pixels for a box in CSS pixels. limit is the device's maxTextureDimension2D.
export function renderSize({ width, height, ratio = 1, tier = 'full', limit = 8192 }) {
  const preset = TIERS[tier] ?? TIERS.full;
  const dense = Math.min(ratio > 0 ? ratio : 1, preset.ratio);
  const scale = dense * Math.min(1, Math.sqrt(preset.pixels / Math.max(1, width * height * dense * dense)));
  const side = (length) => Math.max(16, Math.min(limit, Math.round(length * scale) || 0));
  return { width: side(width), height: side(height) };
}

// The preset a new player starts with, from what the device reports. Nothing here reads a
// graphics card or browser name. limits are the adapter's, since a device made without
// requiredLimits reports the defaults. This is a starting point and measures no frame.
export function startTier({ fallback = false, limits, cores = 0, memory = 0, touch = false } = {}) {
  const texture = Number(limits?.maxTextureDimension2D) || 0, buffer = Number(limits?.maxBufferSize) || 0;
  const start = (tier, reason) => ({ tier, reason });
  if (fallback) return start('low', 'software graphics adapter');
  if (texture < 8192) return start('low', 'adapter limits not reported');
  if (cores > 0 && cores <= 2) return start('low', 'two processor cores or fewer');
  if (memory > 0 && memory <= 2) return start('low', '2 GB of memory or less');
  if (touch) return start('balanced', 'touch is the main pointer');
  if (memory > 0 && memory <= 4) return start('balanced', '4 GB of memory or less');
  if (texture >= 16384 && buffer >= 2 ** 30) return start('full', 'adapter reports large texture and buffer limits');
  return start('balanced', 'adapter reports baseline limits');
}

// Which preset applies. query is ?quality=, stored is the player's saved choice, auto is startTier().tier.
// An unknown name is ignored, so an old link or a damaged save still starts the game.
export function pickQuality({ query, stored, auto }) {
  for (const name of [query, stored]) {
    if (name === 'auto') break;
    if (Object.hasOwn(TIERS, name ?? '')) return { mode: 'manual', tier: name };
  }
  return { mode: 'auto', tier: Object.hasOwn(TIERS, auto ?? '') ? auto : 'low' };
}

// What the player reads, for example "Automatic: Balanced, 1920 × 1080".
export function qualityLabel({ mode, tier, width, height }) {
  const who = mode === 'auto' ? 'Automatic' : mode === 'manual' ? 'Manual' : 'Fixed';
  return `${who}: ${(TIERS[tier] ?? TIERS.full).label}, ${width} × ${height}`;
}

// Bits of host::Key in game.hpp that touch can hold.
export const KEY = { w: 1 << 0, a: 1 << 1, s: 1 << 2, d: 1 << 3, space: 1 << 10 };

// Keys for a thumb dx to the right and dy below the middle of a stick of this radius.
// Inside the dead middle nothing is held. Outside, eight directions.
export function stickKeys(dx, dy, radius, dead = 0.25) {
  const length = Math.hypot(dx, dy);
  if (!(radius > 0) || !(length >= radius * dead)) return 0;
  const edge = length * Math.sin(Math.PI / 8);
  return (dy < -edge ? KEY.w : 0) | (dy > edge ? KEY.s : 0) | (dx < -edge ? KEY.a : 0) | (dx > edge ? KEY.d : 0);
}

// Which finger holds the stick and which holds Space. Each control follows the first finger
// that lands on it until that finger lifts or is cancelled. ids are pointer ids.
export function createTouch() {
  let stick = null, button = null, edges = 0;
  return {
    // The stick's middle is (cx, cy). False when another finger already holds it.
    grab(id, x, y, cx, cy, radius) {
      if (stick || id === button) return false;
      stick = { id, x, y, cx, cy, radius };
      return true;
    },
    move(id, x, y) {
      if (stick?.id === id) Object.assign(stick, { x, y });
    },
    press(id) {
      if (button !== null || id === stick?.id) return false;
      button = id;
      edges |= KEY.space;
      return true;
    },
    // Lifted, cancelled or capture lost. Only the control that finger held lets go.
    release(id) {
      if (stick?.id === id) stick = null;
      if (button === id) button = null;
    },
    // The page lost focus or was hidden. No lift will arrive.
    reset() {
      stick = null;
      button = null;
      edges = 0;
    },
    held: () => (stick ? stickKeys(stick.x - stick.cx, stick.y - stick.cy, stick.radius) : 0) | (button !== null ? KEY.space : 0),
    // Presses since the last call.
    take() {
      const pressed = edges;
      edges = 0;
      return pressed;
    },
    // Where to draw the thumb, from -1 to 1 on each axis, or null when the stick is free.
    thumb() {
      if (!stick || !(stick.radius > 0)) return null;
      const x = (stick.x - stick.cx) / stick.radius, y = (stick.y - stick.cy) / stick.radius, over = Math.max(1, Math.hypot(x, y));
      return { x: x / over, y: y / over };
    },
  };
}
