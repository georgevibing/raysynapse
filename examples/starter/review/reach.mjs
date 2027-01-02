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
const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../../tools/serve.mjs'), String(port), resolve(player)]);
const address = `http://127.0.0.1:${port}/`;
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

    // The address can name a quality. Each one keeps the pixels of the display and the lower ones draw a smaller scene.
    const wide = { context: { viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 2 } };
    const drawn = {};
    for (const quality of ['low', 'medium', 'high']) {
      const run = await open(browser, `?quality=${quality}`, wide);
      assert.equal((await run.game()).quality, quality);
      const { width, height, scene } = (await run.game()).resolution;
      assert.deepEqual([width, height], [3840, 2160], `${quality} keeps the pixels of the display`);
      const { rendering } = await run.page.evaluate(() => window.game.snapshot());
      assert.equal(rendering.internalSize.width, Math.ceil(width * scene / 100), `${quality} draws the scene at ${scene}%`);
      drawn[quality] = scene;
      await run.context.close();
    }
    assert(drawn.low < drawn.medium && drawn.medium < drawn.high, `Lower presets draw a smaller scene: ${JSON.stringify(drawn)}`);
    console.log(`${name}: in a 1920 by 1080 window at two pixels a point, low draws the scene at ${drawn.low}%, medium at ${drawn.medium}% and high at ${drawn.high}%.`);

    // Without WebGPU: a clear message before anything large downloads.
    const none = await open(browser, '', { before: () => Object.defineProperty(Navigator.prototype, 'gpu', { get: () => undefined }) });
    const refused = await none.game();
    const large = await none.page.evaluate(() => performance.getEntriesByType('resource').some((entry) => /game\.(data|wasm|js)/.test(entry.name)));
    assert(refused.state === 'failed' && /WebGPU/.test(refused.error) && !large, 'Without WebGPU the page explains itself before downloading');
    await none.page.screenshot({ path: join(out, `${name}-no-webgpu.png`) });
    await none.context.close();
    console.log(`${name}: without WebGPU the page says "${refused.error}"`);

    // Touch, emulated. A finger on the left half steers. A tap leaves a copy.
    if (name !== 'chromium' && name !== 'chrome' && name !== 'msedge') continue;
    const touch = await open(browser, '?quality=high', { context: { viewport: { width: 844, height: 390 }, deviceScaleFactor: 1, hasTouch: true, isMobile: true } });
    const finger = await touch.context.newCDPSession(touch.page);
    const send = (type, points) => finger.send('Input.dispatchTouchEvent', { type, touchPoints: points.map(([x, y]) => ({ x, y, id: 1 })) });
    const heard = () => touch.page.evaluate(() => window.game.input);
    const move = async (x, y, why) => {
      await touch.page.waitForTimeout(150);
      const [right, forward] = (await heard()).move;
      assert(Math.sign(Math.round(right * 2)) === x && Math.sign(Math.round(forward * 2)) === y, `${why}: ${right} ${forward}`);
    };
    // The boxes beside the character stand still until it walks.
    const boxes = async () => PNG.sync.read(await touch.page.screenshot({ clip: { x: 230, y: 100, width: 120, height: 80 } })).data;
    const change = (a, b) => a.reduce((sum, value, i) => sum + Math.abs(value - b[i]), 0) / a.length;
    const still = await boxes();
    await touch.page.waitForTimeout(300);
    const idle = change(still, await boxes());
    await send('touchStart', [[150, 250]]);
    await send('touchMove', [[150, 190]]);
    await move(0, 1, 'Pushing up walks forwards');
    await touch.page.waitForTimeout(500);
    const walking = change(still, await boxes());
    assert(idle < 1 && walking > 4, `The boxes should stand still, then come closer: ${idle.toFixed(2)} and ${walking.toFixed(2)} levels`);
    assert(await touch.page.locator('#stick').isVisible(), 'The stick shows under the finger');
    await touch.page.screenshot({ path: join(out, `${name}-touch.png`) });
    await send('touchMove', [[210, 190]]);
    await move(1, 1, 'Up and right');
    await send('touchMove', [[90, 250]]);
    await move(-1, 0, 'Left turns or walks left');
    await send('touchMove', [[152, 252]]);
    await move(0, 0, 'Near the start nothing moves');
    await send('touchMove', [[150, 310]]);
    await move(0, -1, 'Down');
    await send('touchEnd', []);
    await move(0, 0, 'Lifting the finger stops');
    assert(await touch.page.locator('#stick.down').isHidden(), 'Lifting releases the stick');
    assert(await touch.page.locator('#stick').isVisible(), 'The fixed stick returns to the corner');
    // A short tap outside the stick leaves a copy of the robot behind in the starter.
    const copies = async () => (await heard()).taps;
    const start = await copies();
    await send('touchStart', [[700, 200]]);
    await send('touchEnd', []);
    await touch.page.waitForTimeout(150);
    assert.equal(await copies(), start + 1, 'A tap counts once');
    assert.equal((await touch.game()).state, 'playing');
    await touch.context.close();
    console.log(`${name}: emulated touch moves, stops and taps. The boxes changed by ${idle.toFixed(2)} levels at rest and ${walking.toFixed(2)} while walking. No real phone was tried.`);
  } catch (error) {
    failed = true;
    console.log(`${name}: FAILED. ${error.message}`);
  } finally {
    await browser.close();
  }
}
server.kill();
process.exit(failed ? 1 : 0);
