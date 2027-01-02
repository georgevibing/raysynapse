// SPDX-License-Identifier: MIT
// Compare the two standalone studios. Serve only the four browser resources,
// verify each device before loading code, and preserve partial runs for review.
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {once} from 'node:events';
import {copyFileSync, mkdirSync, readFileSync, writeFileSync} from 'node:fs';
import {createServer} from 'node:http';
import {createRequire} from 'node:module';
import {isAbsolute, join, resolve} from 'node:path';
import {confirmAdapter, observe} from '../examples/game/measure/webgpu.mjs';

const [nativeBuild, webBuild, directory, hardware, extra] = process.argv.slice(2);
if (!nativeBuild || !webBuild || !directory || !hardware?.trim() || extra) {
  console.error('Use node tests/vulkan-webgpu.mjs <vk-build> <web-build> <fresh-folder> "<adapter name>"');
  process.exit(1);
}
const require = createRequire(import.meta.url);
const pw = process.env.PLAYWRIGHT_PATH;
assert(!pw || isAbsolute(pw), 'Set PLAYWRIGHT_PATH to an absolute Playwright module path');
const {chromium} = require(pw || 'playwright');
const player = resolve(webBuild, 'sample/player');
const native = resolve(nativeBuild, 'sample/player');
const exe = join(native, process.platform === 'win32' ? 'raysynapse-studio.exe' : 'raysynapse-studio');
const out = resolve(directory);
const vk = join(out, 'vulkan'), web = join(out, 'webgpu');
const groups = [
  ['frame', '', 9], ['version', '?versions', 5], ['light', '?advanced', 32],
  ['bend-control-light', '?bend&cpu', 9], ['bend-compute-light', '?bend', 9],
];
const files = ['index.html', 'raysynapse-studio.js', 'raysynapse-studio.wasm', 'raysynapse-studio.data'];
const digest = path => createHash('sha256').update(readFileSync(path)).digest('hex');
const cache = path => readFileSync(join(path, 'CMakeCache.txt'), 'utf8');
assert.match(cache(nativeBuild), /^RAYSYNAPSE_(?:EXPERIMENTAL_)?VULKAN:BOOL=ON\r?$/m, 'Build native studio with RAYSYNAPSE_VULKAN=ON');
assert.match(cache(webBuild), /^EMSCRIPTEN:INTERNAL=1\r?$/m);
for (const path of [nativeBuild, webBuild]) assert.match(cache(path), /^RAYSYNAPSE_MATERIAL_MAPS:BOOL=ON\r?$/m);

function proof() {
  const hashes = Object.fromEntries(files.map(name => [name, digest(join(player, name))]));
  hashes.native = digest(exe);
  for (const [file, name] of [['assets/studio.pack', 'studio.pack'], ['animation/ribbon.rig', 'ribbon.rig']]) {
    hashes[name] = digest(join(webBuild, file));
    assert.equal(hashes[name], digest(join(native, name)), 'Native/browser input mismatch for ' + name);
  }
  return hashes;
}

function serve() {
  const types = ['text/html; charset=utf-8', 'text/javascript', 'application/wasm', 'application/octet-stream'];
  return createServer((req, res) => {
    const key = new URL(req.url, 'http://127.0.0.1').pathname.slice(1) || 'index.html';
    if (key === 'favicon.ico') return res.writeHead(204).end();
    const i = files.indexOf(key);
    if (req.method !== 'GET' || i < 0) return res.writeHead(404).end();
    try {
      const data = readFileSync(join(player, key));
      res.writeHead(200, {'Content-Type': types[i], 'Content-Length': data.length, 'Cache-Control': 'no-store'}).end(data);
    } catch {
      res.writeHead(500).end();
    }
  });
}

function captureVulkan() {
  const all = join(out, 'studio');
  for (const flags of [['--map-versions'], []]) {
    const result = spawnSync(exe, [all, ...flags], {encoding: 'utf8', timeout: 180000});
    const log = result.stdout + result.stderr;
    writeFileSync(join(out, flags.length ? 'versions.log' : 'studio.log'), log);
    if (result.error) throw result.error;
    assert.equal(result.status, 0, log);
    assert(log.split(/\r?\n/).includes('Raster on ' + hardware), 'Unconfirmed Vulkan adapter in ' + log);
    assert(!/software|swiftshader|lavapipe|llvmpipe|\bwarp\b|basic render/i.test(log), 'Software adapter');
  }
  // The native studio can produce additional ray-query views.
  for (const [mode, , count] of groups) {
    for (let i = 0; i < count; ++i) {
      const name = mode + '-' + i + '.png';
      copyFileSync(join(all, name), join(vk, name));
      evidence.native[name] = digest(join(vk, name));
    }
  }
}

async function unsupported(page, base, kind) {
  const payload = [];
  await page.addInitScript(test => {
    const gpu = test === 'absent' ? undefined : {
      requestAdapter: async () => test === 'null' ? null : {info: {isFallbackAdapter: true}},
    };
    Object.defineProperty(navigator, 'gpu', {value: gpu});
  }, kind);
  await page.route('**/*', async route => {
    const url = new URL(route.request().url());
    if (url.origin === base && ['/', '/favicon.ico'].includes(url.pathname)) return route.continue();
    payload.push(url.href);
    await route.abort();
  });
  await page.goto(base);
  const rejected = await page.evaluate(() => window.ready.then(() => false, () => true));
  const alert = await page.locator('[role=alert]').textContent();
  evidence.rejections[kind] = {simulated: true, rejected, alert, payload};
  assert(rejected && alert.includes('Use hardware WebGPU in desktop Chromium'), 'Missing guidance for ' + kind);
  if (kind !== 'absent') assert(alert.includes('Hardware WebGPU required'), 'Missing hardware rejection');
  assert.deepEqual(payload, [], 'Unsupported browser requested player payload');
}

async function captureWeb(page, base, gpu, [mode, query, count]) {
  await page.addInitScript(observe, {probe: false, check: false, count: 0});
  let ready = false;
  await page.route('**/*', async route => {
    const url = new URL(route.request().url());
    try {
      assert.equal(url.origin, base, 'Nonlocal resource ' + url.href);
      if (url.pathname === '/raysynapse-studio.js') {
        const info = await page.evaluate(() => window.measureShift?.device === window.Module.preinitializedWebGPUDevice
          ? window.measureShift?.info : null);
        evidence.devices[mode] = confirmAdapter(gpu, info, hardware);
        ready = true;
      }
      if (url.pathname.startsWith('/raysynapse-studio.')) assert(ready, 'Payload requested before verified hardware');
      await route.continue();
    } catch (error) {
      evidence.errors.push([mode, error.message]);
      await route.abort().catch(() => {});
    }
  });
  await page.goto(base + query, {waitUntil: 'domcontentloaded'});
  const actual = await page.evaluate(() => window.ready);
  assert(ready, 'Unverified WebGPU device');
  const {vendor, architecture} = evidence.devices[mode].info;
  assert.deepEqual(actual, [vendor, architecture]);
  for (let i = 0; i < count; i++) {
    // The studio draws shot zero on startup. Replaying it here would change the history.
    if (i) await page.evaluate(shot => window.draw(shot), i);
    const name = mode + '-' + i + '.png', path = join(web, name);
    const canvas = page.locator('#proof');
    const {width, height} = await canvas.boundingBox();
    const wide = name === 'frame-5.png' || name === 'light-13.png';
    assert.deepEqual([width, height], wide ? [480, 270] : [360, 240], 'Scaled canvas for ' + name);
    await canvas.screenshot({path});
    assert.deepEqual(await page.evaluate(() => window.errors), []);
    assert.deepEqual(evidence.errors, []);
    evidence.shots[name] = digest(path);
  }
  console.log(mode + ' submitted on ' + evidence.devices[mode].name + ' (' + count + ' shots)');
}

const evidence = {time: new Date().toISOString(), command: process.argv, inputs: proof(), adapter: hardware,
  native: {}, rejections: {}, shots: {}, devices: {}, warnings: [], errors: []};
const save = () => writeFileSync(join(out, 'hardware.json'), JSON.stringify(evidence, null, 2) + '\n');
mkdirSync(out);
mkdirSync(vk);
mkdirSync(web);
const server = serve();
let browser, watchdog;
try {
  captureVulkan();
  save();
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const base = 'http://127.0.0.1:' + server.address().port;
  const args = ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
    '--disable-background-timer-throttling', '--disable-renderer-backgrounding', '--disable-backgrounding-occluded-windows'];
  if (process.platform === 'win32') args.push('--use-angle=d3d11');
  evidence.args = args;
  browser = await chromium.launch({channel: 'chromium', headless: true, args});
  evidence.version = browser.version();
  watchdog = setTimeout(() => void browser.close().catch(() => {}), 180000);
  const cdp = await browser.newBrowserCDPSession();
  const {gpu} = await cdp.send('SystemInfo.getInfo');
  await cdp.detach();
  for (const test of ['absent', 'null', 'software', ...groups]) {
    const mode = typeof test === 'string' ? test : test[0];
    const page = await browser.newPage({viewport: {width: 480, height: 270}, deviceScaleFactor: 1, serviceWorkers: 'block'});
    page.on('pageerror', e => evidence.errors.push([mode, e.message]));
    page.on('console', m => {
      if (m.type() === 'error') evidence.errors.push([mode, m.text()]);
      if (m.type() === 'warning') evidence.warnings.push([mode, m.text()]);
    });
    if (typeof test === 'string') await unsupported(page, base, test);
    else await captureWeb(page, base, gpu, test);
    await page.close();
    assert.deepEqual(evidence.errors, []);
    save();
  }
  assert.deepEqual(proof(), evidence.inputs, 'Player changed during capture');
  const check = spawnSync(process.execPath, [join(import.meta.dirname, 'vulkan-images.mjs'), web, vk, '--browser'], {encoding: 'utf8'});
  writeFileSync(join(out, 'images.log'), check.stdout + check.stderr);
  if (check.error) throw check.error;
  assert.equal(check.status, 0, check.stdout + check.stderr);
  console.log(check.stdout.trim());
  evidence.complete = true;
} catch (error) {
  evidence.errors.push(['capture', error.stack ?? String(error)]);
  throw error;
} finally {
  clearTimeout(watchdog);
  save();
  await browser?.close().catch(() => {});
  server.closeAllConnections();
  server.close();
}
