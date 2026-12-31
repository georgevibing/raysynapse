// SPDX-License-Identifier: MIT
// Play the scripted views of Fires, save their last frames and check what the game reports.
//   node check.mjs <player folder> <folder for the frames> [view ...]          Windows, D3D12
//   node check.mjs --web <player folder> <folder for the frames> [view ...]    Chromium, WebGPU
// A view is a line of `views` below, or any words of main.cpp. --web needs Playwright. Set PLAYWRIGHT_PATH if it is
// installed elsewhere.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, rmSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';

const web = process.argv[2] === '--web';
const [folder, frames, ...only] = process.argv.slice(web ? 3 : 2);
assert(folder && frames, 'Usage: node check.mjs [--web] <player folder> <folder for the frames> [view ...]');
const player = resolve(folder), out = resolve(frames);
mkdirSync(out, { recursive: true });
const WIDTH = Number(process.env.WIDTH || 1280), HEIGHT = Number(process.env.HEIGHT || 720);
const OFF = 0, REDUCED = 1, FULL = 2; // gpu::VolumeTechnique.

// What each view must report: the technique, the volumes in the list and in sight.
const views = [
  ['logs', { technique: FULL, volumes: 1, drawn: 1 }],
  ['logs,near', { technique: FULL, volumes: 1, drawn: 1 }],
  ['logs,cut', { technique: FULL, volumes: 1, drawn: 1, frames: 421 }],
  ['logs,reduced', { technique: REDUCED, volumes: 1, drawn: 1 }],
  ['logs,off', { technique: OFF, volumes: 0, drawn: 0 }],
  ['yard', { technique: FULL, volumes: 5, drawn: 5 }],
  ['yard,wind,ball', { technique: FULL, volumes: 5, drawn: 5 }],
  ['yard,above', { technique: FULL, volumes: 5, drawn: 5 }],
  ['yard,fog', { technique: FULL, volumes: 5, drawn: 5 }],
  ['yard,pane', { technique: FULL, volumes: 5, drawn: 5 }],
  ['yard,glass', { technique: FULL, volumes: 5, drawn: 5 }],
  ['yard,four,pane', { technique: FULL, volumes: 5, drawn: 5 }],
  ['yard,split', { technique: FULL, volumes: 5, drawn: 3, once: true }],
  ['yard,mistake', { technique: FULL, volumes: 5, drawn: 5, mistake: true }],
  ['tyres', { technique: FULL, volumes: 1, drawn: 1 }],
  ['tyres,paused', { technique: FULL, volumes: 1, drawn: 1, paused: true }],
  ['none', { technique: FULL, volumes: 0, drawn: 0 }],
];

let browser, port, server;
async function open() {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
  server = spawn(process.execPath, [resolve(import.meta.dirname, '../../tools/serve.mjs'), String(port), player]);
  browser = await chromium.launch({
    channel: 'chromium',
    headless: true,
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
}

// Play one view and save its last frame. Returns what the game printed.
async function play(view, count) {
  const picture = join(out, `${view.replaceAll(',', '-')}${web ? '-web' : ''}.png`);
  rmSync(picture, { force: true });
  if (!web) {
    const run = spawnSync(join(player, 'fires.exe'), ['--debug', '--smoke', String(count), '--quality', process.env.QUALITY || 'high',
      '--size', `${WIDTH}x${HEIGHT}`, '--capture', picture], { env: { ...process.env, FIRES: `${view},bare` }, encoding: 'utf8' });
    assert.equal(run.status, 0, `fires.exe ${view} failed\n${run.stdout}${run.stderr}`);
    const complaints = run.stderr.split(/\r?\n/).filter((line) => line.startsWith('D3D12 ['));
    assert.deepEqual(complaints, [], 'The Direct3D debug layer reported something');
    return run.stdout.split(/\r?\n/);
  }
  const page = await browser.newPage({ viewport: { width: WIDTH, height: HEIGHT }, deviceScaleFactor: 1 });
  const lines = [];
  page.on('console', (message) => lines.push(message.text()));
  page.on('pageerror', (error) => lines.push(`page error ${error.message}`));
  for (let tries = 0; ; ++tries) {
    try {
      await page.goto(`http://127.0.0.1:${port}/?smoke=${count}&quality=${process.env.QUALITY || 'high'}&fires=${view},bare`);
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
const read = (line) => {
  const { groups } = /^fires frame=(?<frame>\d+) technique=(?<technique>\d) volumes=(?<volumes>\d+) drawn=(?<drawn>\d+) slowed=(?<slowed>\d+) steps=(?<steps>\d+) .* problem=(?<problem>.*)$/.exec(line);
  return Object.fromEntries(Object.entries(groups).map(([k, v]) => [k, k === 'problem' ? v : Number(v)]));
};

if (web) await open();
try {
  for (const [view, want] of only.length ? only.map((name) => [name, views.find(([v]) => v === name)?.[1] ?? {}]) : views) {
    const lines = await play(view, want.frames ?? Number(process.env.FRAMES || 241));
    const reports = lines.filter((line) => line.startsWith('fires frame=')).map(read);
    assert(reports.length >= 3, `${view}: the game reported ${reports.length} frames`);
    const last = reports.at(-1);
    if (process.env.QUALITY === 'low' && want.technique === FULL) want.technique = REDUCED; // What Low asks for.
    for (const key of ['technique', 'volumes', 'drawn'])
      if (key in want) assert.equal(last[key], want[key], `${view}: ${key}`);
    for (const r of reports) {
      const broken = want.mistake && r.frame > 60 && r.frame < 120;
      if (!broken) assert.equal(r.problem, 'none', `${view} frame ${r.frame}`);
      // The gas starts with several steps, in a browser one frame or more after it was asked for.
      if (want.once && r.frame > (web ? 1 : 0)) assert(r.steps <= r.volumes, `${view} frame ${r.frame}: the gas took a step for each view`);
      if (want.paused && r.frame > 125) assert.equal(r.steps, 0, `${view} frame ${r.frame}: a paused gas took a step`);
    }
    assert(existsSync(join(out, `${view.replaceAll(',', '-')}${web ? '-web' : ''}.png`)), `${view}: no picture`);
    console.log(`${view}: ${reports.length} reports, ${last.volumes} volumes, ${last.drawn} in sight, ${last.slowed} slowed`);
  }
} finally {
  await browser?.close();
  server?.kill();
}
