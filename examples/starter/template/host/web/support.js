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
