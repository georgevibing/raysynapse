// SPDX-License-Identifier: MIT
// The open sky (docs/open-sky.md) in the scene of open-sky.cpp.
//   node open-sky.mjs --off <player> <player of the engine before> <new folder>
//     draws each feature without a sky with both web players. Every picture must be the same, byte for byte, and also when
//     the first player draws it twice. Probes gather in the order that the card finishes, so a few pixels differ by one code
//     from run to run. Such a picture may differ as much from the engine before. For the second player build this kit check
//     with -DRAYSYNAPSE_ROOT=<folder of the other engine>
//   node open-sky.mjs --web <player> <new folder> <name>...   draws some shots of the lists below
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';

const lit = 'nosky=1 baked=1 ambient=.2 frames=8 x-step=.02';
// Everything that shares a program or a buffer with the sky, without one.
const off = {
  plain: 'nosky=1 frames=4', lamps: lit, still: `${lit} temporal=0`, many: `${lit} samples=4 temporal=0`, reversed: `${lit} reversed=1`, scaled: `${lit} scale=67`,
  fog: `${lit} fog=1`, 'fog-many': `${lit} fog=1 samples=4 temporal=0 reversed=1`, fire: `${lit} volumes=1`, 'fire-fog': `${lit} volumes=1 fog=1`,
  probes: `${lit} probes=1`, 'probes-fire': `${lit} probes=1 volumes=1 fog=1`, mirrors: `${lit} mirrors=1`, planes: `${lit} planes=1 fog=1`, shade: `${lit} ao=1 contact=1`,
  parallel: `${lit} ortho=20 fog=1`, output: `${lit} output=1 bloom=.3 auto=1`, patches: 'nosky=1 baked=1 patches=1 lobes=0 frames=8', cutouts: `${lit} lobes=0 cutouts=1 samples=4 temporal=0`,
  bare: `${lit} lobes=0 cascades=0`, all: `${lit} fog=1 volumes=1 probes=1 mirrors=1 ao=1 contact=1 scale=67 bloom=.3`,
};

// Opens a player in a browser and hands its page to `use`.
async function visit(player, use) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => { const { port } = probe.address(); probe.close(() => done(port)); });
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), player]);
  const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : process.platform === 'darwin' ? ['--use-angle=metal'] : [])] });
  try {
    const page = await browser.newPage({ viewport: { width: 1000, height: 600 }, deviceScaleFactor: 1 });
    page.on('console', (message) => message.text().trim() && console.log(message.text().slice(0, 600)));
    for (let tries = 0; ; ++tries) {
      try { await page.goto(`http://127.0.0.1:${port}/`); break; } catch (error) {
        if (tries === 30) throw error;
        await new Promise((done) => setTimeout(done, 100));
      }
    }
    console.log('open sky', JSON.stringify(await page.evaluate(() => window.ready)));
    await use(page);
  } finally {
    await browser.close();
    server.kill();
  }
}
// Draws a shot and gives its last picture and state.
async function shoot(page, settings, file) {
  const frames = Number(/frames=(\d+)/.exec(settings)?.[1] ?? 24);
  let state;
  for (let k = 0; k < frames; ++k) state = await page.evaluate(([s, k]) => window.draw(s, k), [settings, k]);
  const bytes = await page.locator('#view').screenshot();
  if (file) writeFileSync(file, bytes);
  return { state, picture: PNG.sync.read(bytes) };
}

const differ = (a, b) => {
  let pixels = 0, most = 0;
  for (let i = 0; i < a.length; i += 4) {
    const d = Math.max(Math.abs(a[i] - b[i]), Math.abs(a[i + 1] - b[i + 1]), Math.abs(a[i + 2] - b[i + 2]));
    pixels += d > 0;
    most = Math.max(most, d);
  }
  return { pixels, most };
};
async function without(player, before, out) {
  mkdirSync(out);
  const made = {};
  for (const [folder, each] of Object.entries({ now: player, again: player, before })) {
    mkdirSync(join(out, folder));
    await visit(each, async (page) => {
      for (const [name, settings] of Object.entries(off)) (made[name] ??= {})[folder] = (await shoot(page, settings, join(out, folder, `${name}.png`))).picture.data;
    });
  }
  let changed = 0;
  for (const [name, { now, again, before }] of Object.entries(made)) {
    assert(new Set(now).size > 40, `${name} shows nothing`); // It would agree with anything.
    const own = differ(now, again), old = differ(now, before), good = old.most <= own.most && old.pixels <= 4 * own.pixels;
    console.log(`off ${name.padEnd(12)} ${old.pixels ? `${old.pixels} pixels differ by up to ${old.most} codes, and ${own.pixels} by up to ${own.most} from run to run` : 'same'}${good ? '' : ' LIMIT NOT MET'}`);
    changed += !good;
  }
  assert.equal(changed, 0, `${changed} pictures without a sky are not those of the engine before`);
}

const [way, ...rest] = process.argv.slice(2);
if (way === '--off' && rest.length === 3) await without(...rest);
else if (way === '--web' && rest.length > 2) {
  const [player, out, ...names] = rest;
  mkdirSync(out);
  await visit(player, async (page) => {
    for (const name of names) console.log(name, JSON.stringify((await shoot(page, off[name], join(out, `${name}.png`))).state));
  });
} else {
  console.error('Usage: node open-sky.mjs --off <player> <player of the engine before> <new folder> | --web <player> <new folder> <name>...');
  process.exitCode = 2;
}
