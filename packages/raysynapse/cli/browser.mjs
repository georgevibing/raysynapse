// SPDX-License-Identifier: MIT
// Find a Chromium browser on this computer and drive it over the DevTools protocol, with nothing but Node.
import { spawn, spawnSync } from 'node:child_process';
import { accessSync, constants, existsSync, mkdtempSync, readdirSync, rmSync } from 'node:fs';
import { homedir, tmpdir } from 'node:os';
import { delimiter, join } from 'node:path';

/** A problem that the person or agent at the keyboard can solve. `fix` says how. */
export class Trouble extends Error {
  constructor(message, fix = '') {
    super(message);
    this.fix = fix;
  }
}

const inFolders = (base, match, inside) => {
  if (!existsSync(base)) return [];
  const number = (name) => Number(name.match(/(\d+)/)?.[1] ?? 0);
  return readdirSync(base).filter((name) => match.test(name)).sort((a, b) => number(b) - number(a)).flatMap((name) => inside.map((path) => join(base, name, path)));
};

/** Every place where a browser with WebGPU usually is, best first. */
export function browsers(env = process.env, platform = process.platform, home = homedir()) {
  const named = [env.RAYSYNAPSE_BROWSER, env.CHROME_PATH, env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH, env.PUPPETEER_EXECUTABLE_PATH].filter(Boolean);
  if (platform === 'darwin') {
    const app = (folder, name) => join(folder, `${name}.app/Contents/MacOS/${name}`), names = ['Google Chrome', 'Microsoft Edge', 'Chromium', 'Brave Browser', 'Google Chrome Beta', 'Google Chrome Canary'];
    const testing = 'Google Chrome for Testing.app/Contents/MacOS/Google Chrome for Testing';
    return [...named, ...names.flatMap((name) => [app('/Applications', name), app(join(home, 'Applications'), name)]),
      ...inFolders(env.PLAYWRIGHT_BROWSERS_PATH || join(home, 'Library/Caches/ms-playwright'), /^chromium-\d+$/, ['chrome-mac-arm64/' + testing, 'chrome-mac-x64/' + testing, 'chrome-mac/Chromium.app/Contents/MacOS/Chromium']),
      ...inFolders(join(home, '.cache/puppeteer/chrome'), /^mac/, ['chrome-mac-arm64/' + testing, 'chrome-mac-x64/' + testing])];
  }
  if (platform === 'win32') {
    const roots = [env.PROGRAMFILES, env['PROGRAMFILES(X86)'], env.LOCALAPPDATA].filter(Boolean), names = ['Google/Chrome', 'Microsoft/Edge', 'Chromium', 'BraveSoftware/Brave-Browser'], exe = { 'Microsoft/Edge': 'msedge.exe', 'BraveSoftware/Brave-Browser': 'brave.exe' };
    return [...named, ...names.flatMap((name) => roots.map((root) => join(root, name, 'Application', exe[name] ?? 'chrome.exe'))),
      ...inFolders(env.PLAYWRIGHT_BROWSERS_PATH || join(env.LOCALAPPDATA ?? home, 'ms-playwright'), /^chromium-\d+$/, ['chrome-win64/chrome.exe', 'chrome-win/chrome.exe']),
      ...inFolders(join(home, '.cache/puppeteer/chrome'), /^win/, ['chrome-win64/chrome.exe'])];
  }
  const names = ['google-chrome', 'google-chrome-stable', 'microsoft-edge', 'chromium', 'chromium-browser', 'brave-browser'];
  return [...named, ...names.flatMap((name) => (env.PATH ?? '').split(delimiter).filter(Boolean).map((folder) => join(folder, name))),
    ...inFolders(env.PLAYWRIGHT_BROWSERS_PATH || join(env.XDG_CACHE_HOME || join(home, '.cache'), 'ms-playwright'), /^chromium-\d+$/, ['chrome-linux64/chrome', 'chrome-linux/chrome']),
    ...inFolders(join(home, '.cache/puppeteer/chrome'), /^linux/, ['chrome-linux64/chrome'])];
}

/** Whether Linux gives this user a graphics card. Other systems always have one that a browser can use. */
export function graphicsCard(platform = process.platform, folder = '/dev/dri') {
  if (platform !== 'linux') return true;
  try {
    return readdirSync(folder).some((name) => {
      if (!/^renderD\d+$/.test(name)) return false;
      accessSync(join(folder, name), constants.R_OK | constants.W_OK);
      return true;
    });
  } catch {
    return false;
  }
}

const flags = (platform = process.platform) => [
  '--headless=new', '--remote-debugging-port=0', '--no-first-run', '--no-default-browser-check', '--disable-extensions', '--disable-background-networking', '--disable-sync', '--mute-audio', '--hide-scrollbars',
  '--use-mock-keychain', '--password-store=basic', '--disable-background-timer-throttling', '--disable-renderer-backgrounding', '--disable-backgrounding-occluded-windows', '--autoplay-policy=no-user-gesture-required',
  '--enable-unsafe-webgpu', '--force-high-performance-gpu', '--force-color-profile=srgb', '--lang=en-US',
  ...(platform === 'linux' ? ['--enable-features=Vulkan', '--ignore-gpu-blocklist', ...(graphicsCard() ? [] : ['--use-vulkan=swiftshader', '--enable-unsafe-swiftshader', '--disable-gpu-sandbox']), ...(process.getuid?.() === 0 ? ['--no-sandbox'] : [])] : []),
  ...(process.env.RAYSYNAPSE_BROWSER_ARGS ?? '').split(/\s+/).filter(Boolean),
];

async function open(program, milliseconds) {
  const profile = mkdtempSync(join(tmpdir(), 'raysynapse-browser-'));
  const child = spawn(program, [...flags(), `--user-data-dir=${profile}`, 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'], windowsHide: true });
  const gone = new Promise((done) => child.once('exit', done));
  const stop = async () => {
    if (child.exitCode === null && child.signalCode === null) {
      if (process.platform === 'win32') spawnSync('taskkill', ['/pid', String(child.pid), '/t', '/f'], { stdio: 'ignore', windowsHide: true });
      else child.kill('SIGKILL');
    }
    await Promise.race([gone, new Promise((done) => setTimeout(done, 2000))]);
    try { rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch { /* The system empties this folder. */ }
  };
  try {
    const address = await new Promise((found, failed) => {
      let said = '';
      const timer = setTimeout(() => failed(Error(`${program} did not start in ${milliseconds / 1000} s`)), milliseconds);
      child.stderr.on('data', (data) => {
        said += data;
        const at = said.match(/DevTools listening on (ws:\S+)/);
        if (at) { clearTimeout(timer); found(at[1]); }
      });
      child.once('error', failed);
      child.once('exit', (code) => failed(Error(`${program} closed at once with code ${code}. ${said.trim().split('\n').at(-1) ?? ''}`)));
    });
    return { address, stop };
  } catch (error) {
    await stop();
    throw error;
  }
}

/** Start a browser without a window. `close` ends it and deletes its profile. */
export async function launch({ timeout = 20000 } = {}) {
  if (typeof WebSocket === 'undefined') throw new Trouble(`Node ${process.versions.node} is too old for this command.`, 'Use Node 22 or newer.');
  const found = browsers().filter((path) => existsSync(path)), failures = [];
  if (!found.length) throw new Trouble('No Chrome, Edge or Chromium is on this computer.', 'Run `npx playwright install chromium`, or set RAYSYNAPSE_BROWSER to the program of a Chromium browser.');
  let started = null, program = '';
  const end = Date.now() + timeout;
  for (program of found) {
    if (failures.length && Date.now() > end - 2000) break;
    try {
      started = await open(program, end - Date.now());
      break;
    } catch (error) {
      failures.push(error.message);
    }
  }
  if (!started) throw new Trouble(`No browser started. ${failures[0]}`, 'Set RAYSYNAPSE_BROWSER to the program of a Chromium browser that starts here. A sandbox can forbid it: allow the command to run outside of it.');
  const socket = new WebSocket(started.address), answers = new Map(), listeners = new Set();
  await new Promise((done, failed) => { socket.addEventListener('open', done, { once: true }); socket.addEventListener('error', () => failed(new Trouble('The browser does not answer.')), { once: true }); });
  socket.addEventListener('message', ({ data }) => {
    const message = JSON.parse(data);
    if (!message.id) return listeners.forEach((listener) => listener(message));
    const waiting = answers.get(message.id);
    answers.delete(message.id);
    if (message.error) waiting?.failed(Error(`${waiting.method}: ${message.error.message}`));
    else waiting?.done(message.result);
  });
  socket.addEventListener('close', () => { for (const { failed } of answers.values()) failed(Error('The browser closed')); answers.clear(); });
  let last = 0;
  const send = (method, params = {}, sessionId = undefined) => new Promise((done, failed) => {
    if (socket.readyState !== WebSocket.OPEN) return failed(Error('The browser closed'));
    answers.set(++last, { done, failed, method });
    socket.send(JSON.stringify({ id: last, method, params, sessionId }));
  });
  const close = async () => {
    await Promise.race([send('Browser.close').catch(() => {}), new Promise((done) => setTimeout(done, 1500))]);
    socket.close();
    await started.stop();
  };
  return { program, close, page: (options) => page({ send, listeners }, options) };
}

/** What an error says and the line of the project it comes from, without the frames inside of libraries. */
function short(description, place = '') {
  const lines = description.split('\n'), frame = lines.find((line) => /^\s*at .*https?:/.test(line) && !/node_modules|\/@vite\//.test(line)), at = frame?.match(/https?:\/\/[^/]+\/([^\s)]+)/)?.[1] ?? (place && !/node_modules/.test(place) ? place : '');
  return lines.filter((line) => !/^\s*at /.test(line)).slice(0, 3).join(' ').replace(/^(?:RaySynapseError: )/, '') + (at ? ` (${at.replace(/\?[^:]*/, '')})` : '');
}

/** A tab. `script` runs in it before the page does. */
async function page({ send, listeners }, { width, height, script = '' }) {
  const { targetId } = await send('Target.createTarget', { url: 'about:blank' }), { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
  const call = (method, params) => send(method, params, sessionId), handlers = new Map(), wrong = [], said = [], addresses = new Map();
  const note = (list, line) => { const text = String(line).trim().slice(0, 600); if (text && list.length < 200 && !list.includes(text)) list.push(text); };
  handlers.set('Runtime.exceptionThrown', ({ exceptionDetails: { exception, text, url, lineNumber } }) => note(wrong, short(exception?.description ?? text, url && `${url}:${lineNumber + 1}`)));
  handlers.set('Runtime.consoleAPICalled', ({ type, args }) => {
    const text = args.map((arg) => arg.value ?? (arg.subtype === 'error' ? short(arg.description) : arg.description) ?? arg.preview?.description ?? arg.type).join(' ');
    note(type === 'error' || type === 'assert' ? wrong : said, type === 'warning' ? `warning: ${text}` : text);
  });
  handlers.set('Log.entryAdded', ({ entry }) => { if (entry.level === 'error' && entry.source !== 'network') note(wrong, entry.text); });
  handlers.set('Network.requestWillBeSent', ({ requestId, request }) => addresses.set(requestId, request.url));
  handlers.set('Network.responseReceived', ({ response }) => { if (response.status >= 400 && !/favicon\.ico/.test(response.url)) note(wrong, `${response.status} for ${response.url}`); });
  handlers.set('Network.loadingFailed', ({ requestId, errorText, canceled }) => { if (!canceled && errorText !== 'net::ERR_ABORTED') note(wrong, `${errorText} for ${addresses.get(requestId) ?? 'a file'}`); });
  handlers.set('Inspector.targetCrashed', () => note(wrong, 'The page crashed'));
  // A dialog stops the page. Nobody is here to answer it.
  handlers.set('Page.javascriptDialogOpening', ({ message }) => { note(said, `dialog: ${message}`); void call('Page.handleJavaScriptDialog', { accept: true }).catch(() => {}); });
  listeners.add((message) => { if (message.sessionId === sessionId) handlers.get(message.method)?.(message.params); });
  await Promise.all(['Page.enable', 'Runtime.enable', 'Log.enable', 'Network.enable'].map((method) => call(method)));
  await call('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false });
  if (script) await call('Page.addScriptToEvaluateOnNewDocument', { source: script });
  const run = async (expression, { user = false } = {}) => {
    const { result, exceptionDetails } = await call('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture: user });
    if (exceptionDetails) throw Error((exceptionDetails.exception?.description ?? exceptionDetails.text).split('\n')[0]);
    return result.value;
  };
  return {
    call, run, wrong, said,
    async go(url) {
      const { errorText } = await call('Page.navigate', { url });
      if (errorText) throw new Trouble(`${url} does not open: ${errorText}.`, 'Start your server first, or give a folder and this command serves it.');
    },
    picture: async () => Buffer.from((await call('Page.captureScreenshot', { format: 'png' })).data, 'base64'),
  };
}
