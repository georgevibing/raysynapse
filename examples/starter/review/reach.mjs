// SPDX-License-Identifier: MIT
// Open a built web player in each browser Playwright has and report what a player would get:
// the quality the page starts with, the quality box, touch, and the message without WebGPU.
//   node reach.mjs <web player folder> <new folder for pictures> [chromium firefox webkit msedge]
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere. REACH_HEADED=1 opens windows. Touch is emulated in
// Chromium. No phone is involved.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';

const [player, out, ...asked] = process.argv.slice(2);
assert(player && out, 'Usage: node reach.mjs <web player folder> <new folder for pictures> [browsers]');
mkdirSync(out);
const playwright = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const port = await new Promise((done) => {
  const probe = createServer().listen(0, '127.0.0.1', () => {
    const { port } = probe.address();
    probe.close(() => done(port));
  });
});
const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../../website/serve.mjs'), String(port), resolve(player)]);
const address = `http://127.0.0.1:${port}/`;
const KEYS = { w: 1 << 0, a: 1 << 1, s: 1 << 2, d: 1 << 3 };
// A browser without a window may get no graphics card. REACH_HEADED=1 opens windows instead.
const headless = !process.env.REACH_HEADED;

async function launch(name) {
  const chromium = ['--enable-unsafe-webgpu', '--force-high-performance-gpu', ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])];
  if (name === 'chromium' || name === 'chrome') return playwright.chromium.launch({ channel: name, headless, args: chromium });
  if (name === 'msedge') return playwright.chromium.launch({ channel: 'msedge', headless, args: ['--force-high-performance-gpu'] });
  // Firefox keeps WebGPU behind a setting in the build Playwright ships.
  if (name === 'firefox') return playwright.firefox.launch({ headless, firefoxUserPrefs: { 'dom.webgpu.enabled': true } });
  return playwright[name].launch({ headless });
}
async function open(browser, query = '', options = {}) {
  const context = await browser.newContext({ viewport: { width: 1280, height: 720 }, deviceScaleFactor: 1, ...options.context });
  const page = await context.newPage();
  const errors = [];
  page.on('pageerror', (error) => errors.push(error.message));
  if (options.before) await page.addInitScript(options.before);
  for (let tries = 0; ; ++tries) {
    try {
      await page.goto(address + query);
      break;
    } catch (error) {
      if (tries === 20) throw error;
      await new Promise((done) => setTimeout(done, 100));
    }
  }
  await page.waitForFunction((frames) => window.game?.state === 'failed' || window.game?.frames > frames, options.frames ?? 30, { timeout: 90000 });
  return { context, page, errors, game: () => page.evaluate(() => ({ ...window.game })) };
}

let failed = false;
for (const name of asked.length ? asked : ['chromium', 'firefox', 'webkit']) {
  let browser;
  try {
    browser = await launch(name);
  } catch (error) {
    console.log(`${name}: not installed for Playwright. ${error.message.split('\n')[0]}`);
    continue;
  }
  try {
    const version = browser.version();
    const first = await open(browser);
    const game = await first.game();
    await first.page.screenshot({ path: join(out, `${name}.png`) });
    if (game.state === 'failed') {
      // Without WebGPU the page must say so and say what to do, with nothing large downloaded.
      const steps = await first.page.locator('#steps li').allTextContents();
      const large = await first.page.evaluate(() => performance.getEntriesByType('resource').some((entry) => /game\.(data|wasm|js)/.test(entry.name)));
      assert(game.error && steps.length && !large, `${name} stopped without a clear message, or downloaded the game first`);
      console.log(`${name} ${version}: cannot play. The page says "${game.error}" and gives ${steps.length} steps. Nothing large was downloaded.`);
      await first.context.close();
      continue;
    }
    assert.deepEqual(first.errors, [], `${name} reported errors`);
    assert(await first.page.locator('#cover').isHidden() && await first.page.locator('#quality').isVisible(), 'The cover lifts and the quality box shows');
    const size = () => first.page.evaluate(() => [document.getElementById('view').width, document.getElementById('view').height]);
    const before = await size();
    console.log(`${name} ${version}: plays. Graphics "${game.adapter.vendor} ${game.adapter.architecture}". Starts at ${game.quality}, ${before.join(' by ')} pixels. ${await first.page.locator('#quality').getAttribute('title')}`);

    // The box at the top right offers the other presets and the game goes on.
    await first.page.locator('#quality select').selectOption('low');
    await first.page.waitForFunction((frames) => window.game.frames > frames + 20, game.frames);
    const low = await first.game();
    assert.deepEqual([low.state, low.quality], ['playing', 'low'], 'Choosing low keeps the game playing');
    await first.page.screenshot({ path: join(out, `${name}-low.png`) });
    await first.context.close();

    // The address can name a quality, and a large window draws fewer pixels at the lower ones.
    const wide = { context: { viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 2 } };
    const pixels = {};
    for (const quality of ['low', 'medium', 'high']) {
      const run = await open(browser, `?quality=${quality}`, wide);
      assert.equal((await run.game()).quality, quality);
      pixels[quality] = await run.page.evaluate(() => document.getElementById('view').width * document.getElementById('view').height);
      await run.context.close();
    }
    assert(pixels.low < pixels.medium && pixels.medium < pixels.high, `Lower presets draw fewer pixels: ${JSON.stringify(pixels)}`);
    console.log(`${name}: in a 1920 by 1080 window at two pixels a point, low draws ${pixels.low}, medium ${pixels.medium} and high ${pixels.high} pixels.`);

    // Without WebGPU: a clear message before anything large downloads.
    const none = await open(browser, '', { before: () => Object.defineProperty(Navigator.prototype, 'gpu', { get: () => undefined }) });
    const refused = await none.game();
    const large = await none.page.evaluate(() => performance.getEntriesByType('resource').some((entry) => /game\.(data|wasm|js)/.test(entry.name)));
    assert(refused.state === 'failed' && /WebGPU/.test(refused.error) && !large, 'Without WebGPU the page explains itself before downloading');
    await none.page.screenshot({ path: join(out, `${name}-no-webgpu.png`) });
    await none.context.close();
    console.log(`${name}: without WebGPU the page says "${refused.error}"`);

    // Touch, emulated. A finger on the left half holds the move keys. A tap elsewhere presses Space.
    if (name !== 'chromium' && name !== 'chrome' && name !== 'msedge') continue;
    const touch = await open(browser, '?quality=high', { context: { viewport: { width: 844, height: 390 }, deviceScaleFactor: 1, hasTouch: true, isMobile: true } });
    const finger = await touch.context.newCDPSession(touch.page);
    const send = (type, points) => finger.send('Input.dispatchTouchEvent', { type, touchPoints: points.map(([x, y]) => ({ x, y, id: 1 })) });
    const held = async () => {
      await touch.page.waitForTimeout(150);
      return (await touch.game()).held;
    };
    // The floor in a corner of the picture stands still until the character walks.
    const floor = async () => PNG.sync.read(await touch.page.screenshot({ clip: { x: 184, y: 300, width: 120, height: 90 } })).data;
    const change = (a, b) => a.reduce((sum, value, i) => sum + Math.abs(value - b[i]), 0) / a.length;
    const still = await floor();
    await touch.page.waitForTimeout(300);
    const idle = change(still, await floor());
    await send('touchStart', [[150, 250]]);
    await send('touchMove', [[150, 190]]);
    assert.equal(await held(), KEYS.w, 'Pushing up walks forwards');
    await touch.page.waitForTimeout(500);
    const walking = change(still, await floor());
    assert(idle < 1 && walking > 4, `The floor should stand still, then move past: ${idle.toFixed(2)} and ${walking.toFixed(2)} levels`);
    assert(await touch.page.locator('#stick').isVisible(), 'The stick shows under the finger');
    await touch.page.screenshot({ path: join(out, `${name}-touch.png`) });
    await send('touchMove', [[210, 190]]);
    assert.equal(await held(), KEYS.w | KEYS.d, 'Up and right hold both keys');
    await send('touchMove', [[90, 250]]);
    assert.equal(await held(), KEYS.a, 'Left turns or walks left');
    await send('touchMove', [[152, 252]]);
    assert.equal(await held(), 0, 'Near the start nothing is held');
    await send('touchMove', [[150, 310]]);
    assert.equal(await held(), KEYS.s);
    await send('touchEnd', []);
    assert.equal(await held(), 0, 'Lifting the finger stops');
    assert(await touch.page.locator('#stick.down').isHidden(), 'Lifting releases the stick');
    assert(await touch.page.locator('#stick').isVisible(), 'The fixed stick returns to the corner');
    // A short tap outside the stick presses Space, which leaves a copy of the robot behind in the starter.
    const copies = () => touch.page.evaluate(() => window.game.taps);
    const start = await copies();
    await send('touchStart', [[700, 200]]);
    await send('touchEnd', []);
    await touch.page.waitForTimeout(150);
    assert.equal(await copies(), start + 1, 'A tap presses Space once');
    assert.equal((await touch.game()).state, 'playing');
    await touch.context.close();
    console.log(`${name}: emulated touch moves, stops and taps. The floor changed by ${idle.toFixed(2)} levels at rest and ${walking.toFixed(2)} while walking. No real phone was tried.`);
  } catch (error) {
    failed = true;
    console.log(`${name}: FAILED. ${error.message}`);
  } finally {
    await browser.close();
  }
}
server.kill();
process.exit(failed ? 1 : 0);
