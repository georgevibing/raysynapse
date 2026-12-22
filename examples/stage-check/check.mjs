// SPDX-License-Identifier: MIT
// Compare stage-check frames. With --web, capture them from a served player first and
// then play the steps once per displayed frame.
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

const STEPS = 10;
// The sun map, shadow pages and pages with fitted sun cascades, skinned on the CPU and the GPU.
const MODES = ['sun', 'pages', 'sun-gpu', 'pages-gpu', 'cascades', 'cascades-gpu'];
// Pixels that may differ between a frame posed on the GPU and the same frame posed on the CPU.
const SKIN_PIXELS = 0;
const PHASES = ['empty', ...Array.from({ length: STEPS }, (_, i) => `step${i}`), 'grown-feed', 'grown', 'grown-alt',
  'cleared', 'again', 'fresh', 'fresh-feed', 'fresh-alt', 'history-edit', 'history-plain',
  'some-hidden', 'shown-again', 'shown-settled', 'plain-grown', 'plain-fresh'];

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
    headless: !process.env.STAGE_CHECK_HEADED,
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
  try {
    for (const mode of MODES) {
      for (const play of [false, true]) {
        const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
        let unfitted = 0;
        page.on('console', (message) => {
          const text = message.text();
          if (message.type() === 'warning' && text.includes('Quality::shadowPages reserved but unused')) ++unfitted;
          if (message.type() === 'error' || text.startsWith('step') || text.startsWith('play')) console.log(' ', text);
        });
        for (let tries = 0; ; ++tries) {
          try {
            await page.goto(`http://127.0.0.1:${port}/?${mode.replace('sun', '').replace('-', '&')}`);
            break;
          } catch (error) {
            if (tries === 20) throw error;
            await new Promise((done) => setTimeout(done, 100));
          }
        }
        console.log(mode, play ? 'play' : 'frames', JSON.stringify(await page.evaluate(() => window.ready)));
        if (play) await page.evaluate(() => window.play());
        else
          for (const [i, name] of PHASES.entries()) {
            await page.evaluate((phase) => window.draw(phase), i);
            writeFileSync(join(out, `${mode}-${name}.png`), await page.locator('#view').screenshot());
          }
        // Two direct edit controls intentionally reserve pages without fitting the sun.
        assert.equal(unfitted, !play && mode.startsWith('pages') ? 2 : 0, mode + ' unexpected page warnings');
        await page.close();
      }
    }
  } finally {
    await browser.close();
    server.kill();
  }
}

function check(dir) {
  const read = (mode) => Object.fromEntries(PHASES.map((name) => {
    const png = PNG.sync.read(readFileSync(join(dir, `${mode}-${name}.png`)));
    assert.deepEqual([png.width, png.height], [960, 540]);
    return [name, png.data];
  }));
  for (const mode of MODES) {
    const image = read(mode);
    const count = (one, other) => {
      let count = 0;
      for (let at = 0; at < 960 * 540 * 4; at += 4)
        if (one[at] !== other[at] || one[at + 1] !== other[at + 1] || one[at + 2] !== other[at + 2]) ++count;
      return count;
    };
    const differ = (a, b) => count(image[a], image[b]);
    const same = (a, b) => assert.equal(differ(a, b), 0, `${mode}: ${a} and ${b} differ`);
    same('grown', 'fresh'); // Ten steps of edits look like one upload.
    same('grown-feed', 'fresh-feed'); // Also through a render target, where the mode has one.
    same('grown-alt', 'fresh-alt'); // Also with the second raster profile, where the mode has one.
    same('cleared', 'empty'); // Nothing stays behind, in the view or in a shadow.
    same('again', 'fresh'); // Freed room is used again without a trace of what was there.
    same('history-edit', 'history-plain'); // An edit keeps the frames gathered before it.
    same('shown-settled', 'fresh'); // Copies hidden for a while come back as they were.
    assert(differ('some-hidden', 'fresh') > 500, `${mode}: hidden copies are still there`);
    same('plain-grown', 'plain-fresh'); // The same holds for a scene edited by hand, without the stage.
    assert(differ('plain-grown', 'empty') > 20000, `${mode}: the scene edited by hand is not shown`);
    assert(differ('grown', 'empty') > 100000, `${mode}: the grown scene is not shown`);
    for (let i = 1; i < STEPS; ++i)
      assert(differ(`step${i}`, `step${i - 1}`) > 500, `${mode}: step ${i} changed nothing`);
    assert(differ('history-edit', 'grown') > 1000, `${mode}: no history was gathered`);
    if (mode.endsWith('-gpu')) {
      // Skeletons posed on the GPU draw the picture that vertices posed on the CPU draw.
      const cpu = read(mode.slice(0, -4));
      for (const name of ['step4', 'step7', 'grown', 'grown-feed', 'grown-alt', 'again', 'history-edit', 'some-hidden',
        'shown-settled'])
        assert(count(image[name], cpu[name]) <= SKIN_PIXELS, `${mode}: ${name} differs from the CPU pose`);
      // Motion adds up over several frames here, so the last bit of a colour may round differently.
      assert(image['shown-again'].every((value, at) => Math.abs(value - cpu['shown-again'][at]) <= 1),
        `${mode}: shown-again differs from the CPU pose`);
    }
    console.log(`${mode}: grown, cleared, refilled and history frames passed`);
  }
}

const args = process.argv.slice(2);
if (args[0] === '--web' && args.length === 3) {
  await capture(args[1], args[2]);
  check(args[2]);
} else if (args.length === 1 && !args[0].startsWith('-')) check(args[0]);
else throw Error('Usage: node check.mjs <capture directory> | --web <player folder> <new directory>');
