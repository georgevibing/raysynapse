// SPDX-License-Identifier: MIT
// Capture through kit-check --temporal. The local pipe never carries a history image.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomUUID } from 'node:crypto';
import { once } from 'node:events';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { createServer as createPipe } from 'node:net';
import { join, resolve } from 'node:path';
import { collect, decodeHeader, storeInputs } from './format.mjs';

const [platform, player, destination, selection] = process.argv.slice(2);
if (!['--win', '--web'].includes(platform) || !player || !destination || selection && selection !== '--pilot' ||
    process.argv.length > 6)
  throw Error('Usage: node examples/kit-check/record/capture.mjs --win|--web <player folder> <new directory> [--pilot]');
const out = resolve(destination), pilot = selection === '--pilot';
if (existsSync(out)) throw Error('Choose a new directory instead of ' + out);
const background = storeInputs(out);
let foreground;
const layer = out + '-fg';
const recorder = {
  receive(header, data) {
    if (!header.name.startsWith('fg-')) return background.receive(header, data);
    if (!foreground) {
      mkdirSync(layer);
      foreground = storeInputs(layer);
    }
    foreground.receive({ ...header, name: header.name.slice(3) }, data);
  },
};
const manifest = join(out, 'temporal.json');
if (platform === '--win') await windows();
else await web();
const { steps } = JSON.parse(readFileSync(manifest, 'utf8'));
assert.equal(!!foreground, steps.some(s => s.layer === 'background'), 'Missing foreground pass');
if (foreground) {
  const layers = steps.map(s => ({ ...s, layer: 'foreground' }));
  writeFileSync(join(layer, 'temporal.json'), JSON.stringify({ steps: layers }), { flag: 'wx' });
  foreground.finish(layers);
}
background.finish(steps);
console.log('Complete', steps.length, 'sequences,', steps.reduce((n, s) => n + (s.inputs?.length ?? 0), 0), 'ticks');

async function windows() {
  const pipe = '\\\\.\\pipe\\kit-temporal-' + randomUUID();
  let pending;
  const server = createPipe(socket => {
    assert(!pending, 'Only one kit-check process can record');
    pending = collect(socket, recorder.receive);
    pending.catch(error => { console.error(error); socket.destroy(); });
  });
  server.listen(pipe);
  await once(server, 'listening');
  try {
    const env = { ...process.env, KIT_RECORD_PIPE: pipe };
    if (pilot) env.KIT_RECORD_PILOT = '1';
    else delete env.KIT_RECORD_PILOT;
    const child = spawn(resolve(player, 'kit-check.exe'), [out, '--temporal', '--debug'], { env, stdio: 'inherit' });
    const [exit] = await once(child, 'close');
    assert.equal(exit, 0, 'kit-check failed');
    assert(pending, 'Configure kit-check with KIT_CHECK_RECORD_INPUTS=ON');
    await pending;
  } finally {
    server.close();
  }
}

async function web() {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  mkdirSync(out);
  const files = new Map([['index.html', 'text/html'], ['kit-check.js', 'text/javascript'],
    ['kit-check.wasm', 'application/wasm'], ['kit-check.data', 'application/octet-stream']]);
  const server = createServer((req, res) => {
    const name = req.url.split('?')[0].slice(1) || 'index.html';
    if (!files.has(name)) { res.writeHead(404); res.end(); return; }
    res.setHeader('content-type', files.get(name));
    res.end(readFileSync(join(player, name)));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  let browser;
  try {
    browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu',
      '--force-high-performance-gpu', ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])] });
    const page = await browser.newPage();
    page.on('console', msg => { if (['error', 'warning'].includes(msg.type())) console.log(msg.type(), msg.text()); });
    page.on('pageerror', error => console.error(error));
    if (process.platform === 'win32') {
      const session = await browser.newBrowserCDPSession();
      const { gpu } = await session.send('SystemInfo.getInfo');
      await session.detach();
      console.log('Chromium', browser.version(), JSON.stringify(gpu.devices.map(
        ({ deviceString, deviceId, driverVersion }) => ({ deviceString, deviceId, driverVersion }))));
    }
    await page.addInitScript(flag => { window.kitPilot = flag; }, pilot);
    await page.goto('http://127.0.0.1:' + server.address().port + '/?temporal');
    console.log('WebGPU', JSON.stringify(await page.evaluate(() => window.ready)));
    const steps = [];
    for (let index = 0; ; ++index) {
      const step = await page.evaluate(i => window.temporalStep(i), index);
      if (!step) break;
      for (let tick = 0; tick < step.frames; ++tick) {
        const { png, blobs } = await page.evaluate(async ({ step, tick, index }) => {
          const large = step.event === 'reference';
          const small = step.event === 'resize' && tick >= 20 && tick < 23;
          const width = large ? 344 * step.samples : small ? 240 : 320;
          const height = large ? 180 * step.samples : small ? 135 : 180;
          const need = (large ? 0 : step.route === 2 ? 2 : 1) * (step.layer === 'background' ? 2 : 1);
          const reads = [];
          let timer;
          try {
            const mapped = new Promise((resolve, reject) => {
              if (!need) { resolve(); return; }
              timer = setTimeout(() => reject(Error('Missing WebGPU input readback, check KIT_CHECK_RECORD_INPUTS')), 30000);
              window.kitReadFailed = () => reject(Error('WebGPU input mapping failed'));
              window.kitRead = bytes => {
                const header = bytes.subarray(0, 128).toBase64();
                const data = bytes.subarray(128);
                const plain = new Blob([data.subarray(0, 768), data.subarray(880, -32),
                  data.subarray(768, 880), data.subarray(-32)]);
                const compressed = new Response(plain.stream().pipeThrough(new CompressionStream('gzip')));
                reads.push(compressed.arrayBuffer().then(body => ({ header, gzip: new Uint8Array(body).toBase64() })));
                if (reads.length === need) resolve();
              };
            });
            const submitted = window.temporalFrame(index, tick, width, height);
            const png = document.querySelector('#view').toDataURL('image/png').split(',')[1];
            await Promise.all([submitted, mapped]);
            return { png, blobs: await Promise.all(reads) };
          } finally {
            clearTimeout(timer);
          }
        }, { step, tick, index });
        for (const { header, gzip } of blobs)
          recorder.receive(decodeHeader(Buffer.from(header, 'base64')), Buffer.from(gzip, 'base64'));
        writeFileSync(join(out, step.name + '-' + tick + '.png'), Buffer.from(png, 'base64'), { flag: 'wx' });
      }
      steps.push(await page.evaluate(i => window.temporalStep(i), index));
    }
    assert.deepEqual(await page.evaluate(() => window.errors), []);
    writeFileSync(manifest, JSON.stringify({ steps }), { flag: 'wx' });
  } finally {
    await browser?.close();
    server.close();
  }
}
