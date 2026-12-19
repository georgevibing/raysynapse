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
// touch }: the adapter from check(), navigator.userAgent, navigator.deviceMemory in gigabytes
// where the browser has it, and whether the main pointer is a finger.
export function suggest(device) {
  const info = device.adapter?.info ?? {};
  const maker = `${info.vendor ?? ''} ${info.description ?? ''}`.toLowerCase();
  const kind = family(device.agent ?? '');
  if (info.isFallbackAdapter) return { preset: 'low', reason: 'The browser draws without a graphics card.' };
  if (kind === 'ios' || kind === 'android' || device.touch) return { preset: 'low', reason: 'This looks like a phone or tablet.' };
  if (device.memory && device.memory <= 4) return { preset: 'low', reason: 'This device reports 4 GB of memory or less.' };
  if (/nvidia|geforce|rtx|amd|radeon/.test(maker)) return { preset: 'high', reason: 'The browser reports NVIDIA or AMD graphics.' };
  if (/apple|intel/.test(maker)) return { preset: 'medium', reason: 'The browser reports Apple or Intel graphics.' };
  return { preset: 'medium', reason: 'The browser does not say which graphics card this is.' };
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
  if (!adapter)
    return stop('The browser has WebGPU, but no graphics adapter is available.', 'Turn on graphics acceleration in the browser settings and restart it.',
      'Update the graphics driver.', 'On a remote desktop or virtual machine, open the page on the computer itself.');
  // The renderer asks for nothing beyond what every WebGPU device provides, so a device that
  // starts is enough. One that does not start is reported here, before the game downloads.
  let device = null;
  try {
    device = await adapter.requestDevice();
  } catch {
    // Treated as no device.
  }
  if (!device)
    return stop('The browser has WebGPU, but its graphics device did not start.', 'Close other tabs and programs that use the graphics card, then reload this page.',
      'Update the graphics driver.');
  // A software adapter draws correctly but slowly. The game still starts.
  return { ok: true, adapter, device, slow: adapter.info?.isFallbackAdapter === true, title: '', steps: [] };
}

// Decide from measured frame times whether to lower the quality. Give frame() the
// milliseconds between two frames. After the first frames it looks at the next `count` and
// answers { preset, median } when the middle one was slower than `slow` milliseconds, then
// measures the lower preset the same way. Once a preset holds, or at low, it stops for good.
// It never raises the quality, so it cannot go back and forth.
export function tuner(preset, { warm = 45, count = 90, slow = 25 } = {}) {
  const order = ['low', 'medium', 'high'];
  let skip = warm, times = [], done = order.indexOf(preset) <= 0;
  return {
    frame(milliseconds) {
      if (done) return null;
      if (milliseconds > 250) {
        // The tab was hidden or the renderer restarted. Start the count again.
        skip = warm;
        times = [];
        return null;
      }
      if (skip > 0) return --skip, null;
      if (times.push(milliseconds) < count) return null;
      const median = times.sort((a, b) => a - b)[count >> 1];
      skip = warm;
      times = [];
      if (median <= slow) return (done = true), null;
      preset = order[order.indexOf(preset) - 1];
      done = preset === 'low';
      return { preset, median };
    },
    stop() {
      done = true;
    },
    get done() {
      return done;
    },
  };
}
