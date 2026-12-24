// SPDX-License-Identifier: MIT
// Play Hills' scripted walk and its fixed views, save the frames and check what the game reports.
//   node check.mjs <player folder> <new folder for the frames>          Windows, D3D12
//   node check.mjs --web <player folder> <new folder for the frames>    Chromium, WebGPU
// --web needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';

const web = process.argv[2] === '--web';
const [player, out] = process.argv.slice(web ? 3 : 2).map((path) => resolve(path));
assert(player && out, 'Usage: node check.mjs [--web] <player folder> <new folder for the frames>');
mkdirSync(out);
const WIDTH = 1280, HEIGHT = 720, FRAMES = 301;
const PIXEL_ERROR = 2;   // TerrainSettings::pixelError in main.cpp.
const DRAWS = 256;       // TerrainSettings::chunks in main.cpp: the most chunk draws.
const CONTACT = .02;     // Metres a wheel sample may sit off the plane the robot stands on.

let browser, port, server;
async function open() {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
  server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), player]);
  browser = await chromium.launch({
    channel: 'chromium',
    headless: true,
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
}

// Play the walk or a fixed view and save its last frame. Returns what the game printed.
async function play(view, quality = 'high') {
  const picture = join(out, `${view.replaceAll(',', '-')}${quality === 'high' ? '' : `-${quality}`}.png`);
  if (!web) {
    const run = spawnSync(join(player, 'hills.exe'), ['--debug', '--smoke', String(FRAMES), '--quality', quality, '--capture', picture],
      { env: { ...process.env, HILLS: view }, encoding: 'utf8' });
    assert.equal(run.status, 0, `hills.exe ${view} failed\n${run.stdout}${run.stderr}`);
    return run.stdout.split(/\r?\n/);
  }
  const page = await browser.newPage({ viewport: { width: WIDTH, height: HEIGHT }, deviceScaleFactor: 1 });
  const lines = [];
  page.on('console', (message) => lines.push(message.text()));
  page.on('pageerror', (error) => lines.push(`page error ${error.message}`));
  for (let tries = 0; ; ++tries) {
    try {
      await page.goto(`http://127.0.0.1:${port}/?smoke=${FRAMES}&quality=${quality}&hills=${view}`);
      break;
    } catch (error) {
      if (tries === 20) throw error;
      await new Promise((done) => setTimeout(done, 100));
    }
  }
  await page.waitForFunction(() => ['done', 'failed'].includes(window.game?.state), null, { timeout: 120000 });
  const state = await page.evaluate(() => window.game);
  assert.equal(state.state, 'done', `The page stopped. ${state.error}\n${lines.join('\n')}`);
  writeFileSync(picture, await page.locator('#view').screenshot());
  await page.close();
  assert.deepEqual(lines.filter((line) => /error|uncaptured/i.test(line)), [], 'The browser reported errors');
  return lines;
}
const fields = (line) => Object.fromEntries([...line.matchAll(/(\w+)=([^\s,]+)/g)].map(([, k, v]) => [k, Number(v)]));

if (web) await open();
try {
  let painted = 0;
  for (const view of ['walk', 'slope', 'ridge', 'far']) {
    const reports = (await play(view)).filter((line) => line.startsWith('hills frame=')).map(fields);
    assert(reports.length >= 5, `${view}: the game reported ${reports.length} frames`);
    for (const r of reports) {
      assert(r.worst <= PIXEL_ERROR && !r.limited, `${view} frame ${r.frame}: error ${r.worst} px, limited ${r.limited}`);
      assert(r.shown <= DRAWS, `${view} frame ${r.frame}: ${r.shown} chunks`);
      assert(r.contact <= CONTACT, `${view} frame ${r.frame}: a wheel is ${r.contact} m off the ground plane`);
      assert(r.layers > 0, `${view} frame ${r.frame}: no terrain layers were sent`);
    }
    if (view === 'walk') painted = reports.reduce((sum, r) => sum + r.painted, 0);
    const last = reports.at(-1);
    console.log(`${view}: ${last.shown} chunks, ${last.triangles} triangles, worst ${last.worst} px, ` +
      `wheel gap at most ${Math.max(...reports.map((r) => r.contact)).toFixed(4)} m, terrain built in ${last.build} ms, ` +
      `layers ${(last.layers / 1048576).toFixed(2)} MiB`);
  }
  assert(painted > 0, 'The walk painted no tracks');
  // The ram beside the path: gpu::ScatterMode says how its skin drew. The starter's settings choose it. The walk
  // passes the ram, and then no skin draws. The ram without material lobes is the control.
  const names = ['none', 'edge', 'blur'];
  for (const [view, quality, first, last = first] of [['ram', 'high', 'blur', 'none'], ['ram,close', 'high', 'blur'],
    ['ram,close', 'low', 'edge'], ['ram,close,stock', 'high', 'none']]) {
    const modes = (await play(view, quality)).filter((line) => line.startsWith('hills frame=')).map((line) => names[fields(line).scatter]);
    assert(modes.length >= 5, `${view}: the game reported ${modes.length} frames`);
    assert(modes[2] === first && modes.at(-1) === last, `${view} at ${quality}: skin drew as ${modes}, not ${first} to ${last}`);
    console.log(`${view} at ${quality}: skin drew as ${[...new Set(modes)].join(', then ')}`);
  }
  console.log(`hills: ${web ? 'WebGPU' : 'D3D12'} walk, slope, ridge, far and ram views passed; tracks rewrote ${painted} ` +
    'chunks on the sampled frames');
} finally {
  await browser?.close();
  server?.kill();
}
