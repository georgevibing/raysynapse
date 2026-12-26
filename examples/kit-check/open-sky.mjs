// SPDX-License-Identifier: MIT
// The open sky (docs/open-sky.md) in the scene of open-sky.cpp.
//   node open-sky.mjs --off <player> <player of the engine before> <new folder>
//     draws each feature without a sky with both web players. Every picture must be the same, byte for byte, and also when
//     the first player draws it twice. Probes gather in the order that the card finishes, so a few pixels differ by one code
//     from run to run. Such a picture may differ as much from the engine before. For the second player build this kit check
//     with -DRAYSYNAPSE_ROOT=<folder of the other engine>
//   node open-sky.mjs --web <player> <new folder> <name>...   draws some shots of the lists below
//   node open-sky.mjs --windows <player.exe> <new folder>
//     draws the sky with Direct3D 12 on the processor (WARP), for a computer without a graphics card, first with the debug
//     layer of Windows. Every picture must show something, and the debug layer must have nothing to say. Takes minutes
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import { lookAt } from '../../tools/draw-windows.mjs';

const lit = 'nosky=1 baked=1 ambient=.2 frames=8 x-step=.02';
// Everything that shares a program or a buffer with the sky, without one.
const off = {
  plain: 'nosky=1 frames=4', lamps: lit, still: `${lit} temporal=0`, many: `${lit} samples=4 temporal=0`, reversed: `${lit} reversed=1`, scaled: `${lit} scale=67`,
  fog: `${lit} fog=1`, 'fog-many': `${lit} fog=1 samples=4 temporal=0 reversed=1`, fire: `${lit} volumes=1`, 'fire-fog': `${lit} volumes=1 fog=1`,
  probes: `${lit} probes=1`, 'probes-fire': `${lit} probes=1 volumes=1 fog=1`, mirrors: `${lit} mirrors=1`, planes: `${lit} planes=1 fog=1`, shade: `${lit} ao=1 contact=1`,
  parallel: `${lit} ortho=20 fog=1`, output: `${lit} output=1 bloom=.3 auto=1`, patches: 'nosky=1 baked=1 patches=1 lobes=0 frames=8', cutouts: `${lit} lobes=0 cutouts=1 samples=4 temporal=0`,
  bare: `${lit} lobes=0 cascades=0`, all: `${lit} fog=1 volumes=1 probes=1 mirrors=1 ao=1 contact=1 scale=67 bloom=.3`,
};

// What Windows draws: all programs of the sky at least once, and those that share buffers with it.
const small = 'width=640 height=360 ev=-.7';
const windows = {
  checked: {
    clear: `${small} sun=35 frames=4`, low: `${small} sun=35 clouds=.4 cirrus=.5 tier=1 frames=6`,
    medium: `${small} sun=20 clouds=.4 cirrus=.4 ripples=.3 tier=2 frames=12`, many: `${small} sun=35 clouds=.4 tier=2 samples=4 temporal=0 reversed=1 frames=6`,
    partners: `${small} sun=20 clouds=.4 cirrus=.4 tier=2 fog=1 volumes=1 probes=1 mirrors=1 ao=1 contact=1 scale=67 bloom=.3 frames=8`,
  },
  plain: {
    dusk: `width=640 height=360 ev=1 sun=4 clouds=.35 cirrus=.6 tier=2 frames=40`, high: `${small} sun=35 clouds=.4 cirrus=.4 tier=3 frames=20`,
    storm: `${small} sun=35 clouds=.1 storm=5000 storm-z=-25000 tier=2 frames=20`, above: `${small} sun=35 clouds=.4 y=3500 pitch=-15 tier=2 frames=20`,
    night: `width=640 height=360 ev=17 sun=-30 moon=40 clouds=.3 tier=2 frames=8`,
  },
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
  const draw = (k) => page.evaluate(([s, k]) => window.draw(s, k), [settings, k]);
  let state = await draw(0);
  for (let tries = 0; state.coming && tries < 2000; ++tries) { // The browser compiles what draws clouds meanwhile.
    await new Promise((done) => setTimeout(done, 16));
    state = await draw(0);
  }
  for (let k = 0; k < frames; ++k) state = await draw(k);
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

async function onWindows(player, out) {
  mkdirSync(out, { recursive: true });
  const runs = await Promise.all(Object.entries(windows).map(async ([name, shots]) => {
    const folder = join(out, name), list = join(out, `${name}.txt`), parts = [], began = Date.now();
    writeFileSync(list, Object.entries(shots).map(([shot, settings]) => `${shot} | ${settings}\n`).join(''));
    const code = await new Promise((done, fail) => {
      const child = spawn(resolve(player), [folder, list, '--software', ...(name === 'checked' ? ['--debug'] : [])], { windowsHide: true, timeout: 1200000 });
      for (const stream of [child.stdout, child.stderr]) stream.on('data', (chunk) => parts.push(chunk));
      child.once('error', fail).once('exit', (value, signal) => done(value ?? signal));
    });
    const output = Buffer.concat(parts).toString(), found = [];
    writeFileSync(join(out, `${name}.log`), output);
    if (code !== 0) found.push(`it ended with ${code}`, ...output.trim().split('\n').slice(-12));
    for (const line of new Set(output.split('\n').filter((text) => /D3D12 \[\d+\]/.test(text)))) found.push(line.trim());
    for (const shot of Object.keys(shots)) {
      let picture;
      try { picture = lookAt(PNG.sync.read(readFileSync(join(folder, `${shot}.png`)))); } catch { found.push(`${shot} was not drawn`); continue; }
      if (picture.colours < 1000 || picture.brightness < 3 || picture.brightness > 95) found.push(`${shot} has ${picture.colours} colours and a brightness of ${picture.brightness}%`);
    }
    console.log(`${found.length ? 'FAILED' : 'ok'}  sky on Windows, ${name}, ${Math.round((Date.now() - began) / 1000)} s`);
    for (const line of new Set(found)) console.log(`  ${line.slice(0, 1500)}`);
    return !found.length;
  }));
  assert(runs.every(Boolean), 'The sky is not right with Direct3D 12');
}

const [way, ...rest] = process.argv.slice(2);
if (way === '--off' && rest.length === 3) await without(...rest);
else if (way === '--windows' && rest.length === 2) await onWindows(...rest);
else if (way === '--web' && rest.length > 2) {
  const [player, out, ...names] = rest;
  mkdirSync(out);
  const all = { ...off, ...windows.checked, ...windows.plain };
  await visit(player, async (page) => {
    for (const name of names) console.log(name, JSON.stringify((await shoot(page, all[name], join(out, `${name}.png`))).state));
  });
} else {
  console.error('Usage: node open-sky.mjs --off <player> <player of the engine before> <new folder> | --web <player> <new folder> <name>... | --windows <player.exe> <new folder>');
  process.exitCode = 2;
}
