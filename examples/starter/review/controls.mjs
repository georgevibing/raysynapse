// SPDX-License-Identifier: MIT
// Run against an extracted starter. Real WebGPU, simulated fingers and missing adapters.
import assert from 'node:assert/strict';
import { mkdir } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { join } from 'node:path';
import { serveFolder } from '../package.mjs';

const [, , folder, output, channel = 'chromium'] = process.argv;
if (!folder || !output) throw Error('Run node examples/starter/review/controls.mjs <web folder> <new output folder> [chromium|chrome|msedge]');
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
await mkdir(output);
const browser = await chromium.launch({ channel, headless: true,
  args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu', ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])] });
const server = await serveFolder(folder, 'play/sub', 0);
const url = 'http://127.0.0.1:' + server.address().port + '/play/sub/';
const shot = (page, name) => page.screenshot({path: join(output, name + '.png')});
try {
  const { gpu } = await (await browser.newBrowserCDPSession()).send('SystemInfo.getInfo');
  console.log(channel, browser.version(), gpu.devices[0].deviceString, gpu.featureStatus.webgpu);
  for (const hide of ['webgpu', 'adapter', 'device', '']) {
    const page = await browser.newPage({ viewport: {width: 1280, height: 720} });
    const files = [];
    page.on('request', request => files.push(new URL(request.url()).pathname));
    await page.addInitScript(reason => {
      if (reason) Object.defineProperty(navigator, 'gpu', {value: reason === 'webgpu' ? undefined : { requestAdapter: async () => reason === 'adapter' ? null : { requestDevice: async () => null } }});
      else {
        const original = navigator.gpu.requestAdapter.bind(navigator.gpu);
        navigator.gpu.requestAdapter = async (...args) => {
          const adapter = await original(...args);
          const info = adapter?.info;
          window.card = [info?.vendor, info?.architecture, info?.isFallbackAdapter ?? adapter?.isFallbackAdapter];
          return adapter;
        };
      }
    }, hide);
    await page.goto(url + '?smoke=120');
    await page.waitForFunction(() => ['failed', 'done'].includes(window.game?.state));
    const { state, frames, error, resolution: quality, card } = await page.evaluate(() => ({...window.game, card: window.card}));
    console.log({hide, state, frames, error, quality, card, files});
    await shot(page, hide || 'smoke');
    assert.equal(state, hide ? 'failed' : 'done', error);
    assert.equal(frames, hide ? 0 : 120);
    assert.equal(await page.locator('#quality').isVisible(), false);
    if (hide) {
      assert.match(error, /WebGPU/i);
      assert(!files.some(path => /game\.(data|js|wasm)$/.test(path)));
    } else {
      assert.equal(card[2], false);
      assert.deepEqual([quality.mode, quality.width, quality.height], ['fixed', 1280, 720]);
    }
    await page.close();
  }

  const page = await browser.newPage({ viewport: {width: 390, height: 844}, hasTouch: true, isMobile: true, deviceScaleFactor: 2 });
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  const read = () => page.evaluate(() => window.game.resolution);
  const ready = async () => {
    await page.goto(url);
    await page.waitForFunction(() => window.game?.state === 'playing' && window.game.frames > 3);
    console.log('Start', await read());
  };
  await ready();
  assert.equal((await read()).mode, 'auto');
  assert.equal((await read()).tier, 'low');
  await page.evaluate(() => {
    const runtime = window.game.runtime, step = runtime._stepGame;
    window.heard = [];
    runtime._stepGame = function (...args) {
      const ok = step.apply(this, args);
      window.heard.push(window.game.input);
      return ok;
    };
  });
  const cdp = await page.context().newCDPSession(page);
  const touch = (type, ...touchPoints) => cdp.send('Input.dispatchTouchEvent', {type, touchPoints});
  const point = async (id, name, offset) => {
    const b = await page.locator(name).boundingBox();
    assert(b, name);
    return {id, x: b.x + b.width * offset, y: b.y + b.height * .5};
  };
  const walk = await point(1, '#stick', .85), copy = await point(2, '#space', .5);
  await touch('touchStart', walk);
  await page.waitForFunction(() => window.heard.at(-1)?.move[0] > .5);
  await touch('touchStart', walk, copy);
  await page.waitForFunction(() => window.heard.some((input) => input.move[0] > .5 && input.held === 1024 && input.edges === 1024));
  await shot(page, 'two-fingers');
  await touch('touchCancel');
  await page.waitForFunction(() => window.heard.at(-1).held === 0 && window.heard.at(-1).move[0] === 0);
  assert.equal(await page.evaluate(() => window.heard.filter((input) => input.edges & 1024).length), 1);
  await page.keyboard.press('Digit4');
  await page.waitForFunction(() => window.heard.some((input) => input.edges & (1 << 17)));
  await page.setViewportSize({width: 844, height: 390});
  await page.selectOption('#tier', 'high');
  const before = await page.evaluate(() => window.game.frames);
  await page.waitForFunction(previous => window.game.resolution.width === 1688 && window.game.frames > previous + 3, before);
  await shot(page, 'landscape');
  await page.selectOption('#tier', 'low');
  assert.equal((await read()).width, 844);
  await ready();
  assert.equal((await read()).mode, 'manual');
  assert.equal((await read()).tier, 'low');
  await page.selectOption('#tier', 'auto');
  await ready();
  assert.equal((await read()).mode, 'auto');
  assert.deepEqual(errors, []);
  console.log('Walk, copy, cancel, filter key, rotation, presets and persistence passed.');
} finally {
  await browser.close();
  server.close();
}
