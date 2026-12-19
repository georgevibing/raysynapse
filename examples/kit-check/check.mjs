// SPDX-License-Identifier: MIT
// Compare kit-check frames. With --web, capture them from a served player first.
//   node check.mjs <capture directory>
//   node check.mjs --web <player folder> <new directory>
// --web needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import { reach } from './reach.mjs';

const FRAMES = ['whole', 'half', 'gone', 'hidden', 'stock', 'toon', 'text', 'late', 'flood', 'after', 'feed', 'device'];
const PANEL = [10, 10, 440, 310]; // Opaque HUD panel that holds the multilingual text.
// The sun map, nested shadow pages and camera-fitted sun cascades.
const MODES = ['sun', 'pages', 'cascades'];
const REACH = ['reach', 'motion']; // Cascade reach sets, drawn by reach.mjs's rules.

async function capture(player, out) {
  mkdirSync(out);
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../website/serve.mjs'), String(port), player]);
  const browser = await chromium.launch({
    channel: 'chromium',
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
  try {
    const open = async (query, width, height) => {
      const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
      for (let tries = 0; ; ++tries) {
        try {
          await page.goto(`http://127.0.0.1:${port}/${query}`);
          break;
        } catch (error) {
          if (tries === 20) throw error;
          await new Promise((done) => setTimeout(done, 100));
        }
      }
      return page;
    };
    for (const mode of MODES) {
      const page = await open(mode === 'sun' ? '' : `?${mode}`, 960, 540);
      console.log(mode, JSON.stringify(await page.evaluate(() => window.ready)));
      for (const [i, name] of FRAMES.entries()) {
        await page.evaluate((frame) => window.draw(frame), i);
        writeFileSync(join(out, `${mode}-${name}.png`), await page.locator('#view').screenshot());
      }
      await page.close();
    }
    for (const [set, name] of REACH.entries()) {
      const page = await open(`?reach=${set}`, 3840, 2160);
      console.log(name, JSON.stringify(await page.evaluate(() => window.ready)));
      const meta = await page.evaluate(() => window.frames);
      writeFileSync(join(out, `${name}.json`), JSON.stringify(meta));
      for (const [i, frame] of meta.frames.entries()) {
        await page.evaluate((index) => window.draw(index), i);
        writeFileSync(join(out, `${frame.name}.png`), await page.locator('#view').screenshot());
      }
      await page.close();
    }
  } finally {
    await browser.close();
    server.kill();
  }
}

function check(dir) {
  for (const mode of MODES) {
    const image = Object.fromEntries(FRAMES.map((name) => {
      const png = PNG.sync.read(readFileSync(join(dir, `${mode}-${name}.png`)));
      assert.deepEqual([png.width, png.height], [960, 540]);
      return [name, png.data];
    }));
    // Pixels that differ inside a rectangle, the whole image by default.
    const differ = (a, b, [x0, y0, x1, y1] = [0, 0, 960, 540]) => {
      let count = 0;
      for (let y = y0; y < y1; ++y)
        for (let x = x0; x < x1; ++x) {
          const at = (y * 960 + x) * 4;
          if ([0, 1, 2].some((c) => image[a][at + c] !== image[b][at + c])) ++count;
        }
      return count;
    };
    const same = (a, b, box) => assert.equal(differ(a, b, box), 0, `${mode}: ${a} and ${b} differ`);
    same('whole', 'stock'); // An inactive host shader is the stock surface.
    same('gone', 'hidden'); // Nothing left behind in the view or in any shadow.
    assert(differ('half', 'whole') > 5000 && differ('half', 'gone') > 2000, `${mode}: dissolve`);
    assert(differ('toon', 'stock') > 10000, `${mode}: toon`);
    for (const other of ['late', 'after', 'feed', 'device']) same('text', other, PANEL);
    let lit = 0;
    for (let y = 20; y < 240; ++y)
      for (let x = 24; x < 300; ++x) if (image.text[(y * 960 + x) * 4] > 128) ++lit;
    assert(lit > 3000 && lit < 20000, `${mode}: ${lit} text pixels`);
    console.log(`${mode}: dissolve, toon and text passed (${lit} text pixels)`);
  }
  reach(dir);
}

const args = process.argv.slice(2);
if (args[0] === '--web' && args.length === 3) {
  await capture(args[1], args[2]);
  check(args[2]);
} else if (args.length === 1 && !args[0].startsWith('-')) check(args[0]);
else throw Error('Usage: node check.mjs <capture directory> | --web <player folder> <new directory>');
