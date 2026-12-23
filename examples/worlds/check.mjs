// SPDX-License-Identifier: MIT
// Runs the browser player of one world on real graphics hardware. From the repository root:
//   node examples/worlds/check.mjs --player out/worlds-web/player --world choir --out out/check
//   ... --shot "time=9.7&quality=low" --name cue   saves one picture and stops
//   ... --smoke 600 --size 1920x1080               times frames without waiting for the display
import { strict as assert } from 'node:assert';
import { once } from 'node:events';
import { createReadStream, mkdirSync, statSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { extname, join, normalize, resolve } from 'node:path';
import { parseArgs } from 'node:util';

const { values } = parseArgs({ options: {
  player: { type: 'string', default: 'out/worlds-web/player' }, world: { type: 'string', default: 'choir' },
  out: { type: 'string', default: 'out/worlds-check' }, size: { type: 'string', default: '1280x720' },
  shot: { type: 'string' }, name: { type: 'string', default: 'shot' }, smoke: { type: 'string' }, query: { type: 'string', default: '' },
} });
const root = resolve(values.player), out = resolve(values.out);
const types = { '.html': 'text/html', '.wasm': 'application/wasm', '.js': 'text/javascript', '.mjs': 'text/javascript' };
const asked = new Set();
const server = createServer((request, response) => {
  const file = normalize(new URL(request.url, 'http://127.0.0.1').pathname.slice(1) || 'index.html');
  const path = join(root, file);
  asked.add(file.replaceAll('\\', '/'));
  if (!path.startsWith(root) || !statSync(path, { throwIfNoEntry: false })?.isFile()) return response.writeHead(404).end();
  response.writeHead(200, { 'Content-Type': types[extname(path)] ?? 'application/octet-stream' });
  createReadStream(path).pipe(response);
});
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const [width, height] = values.size.split('x').map(Number);
mkdirSync(out, { recursive: true });
server.listen(0, '127.0.0.1');
await once(server, 'listening');
const address = 'http://127.0.0.1:' + server.address().port + '/?world=' + values.world + '&size=' + values.size;
const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
  '--disable-background-timer-throttling', ...(values.smoke ? ['--disable-gpu-vsync', '--disable-frame-rate-limit'] : []),
  ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])] });
const errors = [];
try {
  const page = await browser.newPage({ viewport: { width, height } });
  page.on('pageerror', error => errors.push(error.message));
  page.on('console', message => { if (message.type() === 'error') errors.push(message.text()); });
  const open = async (query, state) => {
    await page.goto(address + '&' + query + (values.query ? '&' + values.query : ''));
    await page.waitForFunction(end => [end, 'failed'].includes(window.worldStatus?.state), state, { timeout: 120000 });
    const status = await page.evaluate(() => window.worldStatus);
    assert.equal(status.state, state, status.error);
    // A world that stores its light refuses it when the program places things differently here.
    assert.notEqual(status.scene?.lightBaked, false, 'The stored light does not fit this scene');
    return status;
  };
  if (values.smoke) {
    console.log(JSON.stringify(await open('smoke=' + values.smoke + '&quality=high', 'smoke-done')));
  } else if (values.shot !== undefined) {
    const status = await open(values.shot + '&pause', 'ready');
    // The player gathers fine detail for a moment after the time stops.
    await page.waitForFunction(() => window.scene.state().settling === 0, null, { timeout: 30000 });
    await page.waitForTimeout(100);
    await page.screenshot({ path: join(out, values.name + '.png') });
    console.log(JSON.stringify(status.scene));
  } else {
    // The loop closes, every tier draws, the automatic quality reports itself and closing gives the device back.
    for (const quality of ['high', 'medium', 'low']) {
      const { scene } = await open('time=0&pause&quality=' + quality, 'ready');
      assert.equal(scene.quality, quality);
      await page.screenshot({ path: join(out, values.world + '-' + quality + '.png') });
    }
    await open('time=0', 'playing');
    await page.waitForFunction(() => window.worldStatus.scene?.auto && window.worldStatus.scene.drawn > 100, null, { timeout: 30000 });
    const end = await page.evaluate(async () => {
      const at = [0, 18].map(t => window.scene.camera(t, 16 / 9));
      const lost = window.scene.device.lost;
      window.worldStatus.state = 'closing';
      window.scene.close();
      return { at, reason: (await lost).reason };
    });
    assert.equal(end.reason, 'destroyed');
    for (const key of ['eye', 'target']) end.at[0][key].forEach((v, i) => assert.ok(Math.abs(v - end.at[1][key][i]) < 1e-4));
    assert.ok(![...asked].some(file => file.includes('/') && !file.startsWith(values.world + '/')), 'Another world was downloaded');
    console.log('World', values.world, 'passed');
  }
  assert.deepEqual(errors, []);
} finally {
  await browser.close();
  server.close();
}
