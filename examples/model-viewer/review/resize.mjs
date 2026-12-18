// An interactive WebGPU control. Use resize-probe.mjs for the forced failure.
// Advance the public viewer at fixed 60 Hz callbacks. Do not time this test.
import assert from 'node:assert/strict';
import { mkdirSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import { createViewerServer } from '../serve.mjs';
import { controlFrameClock } from './frame-clock.mjs';

const require = createRequire(import.meta.url);
const usage = 'node examples/model-viewer/review/resize.mjs PLAYER NEW_OUTPUT probe|regular';
const style = '#stage > :not(canvas), body > :not(main) {visibility:hidden!important} canvas {outline:none!important}';

async function run([player, output, mode, extra]) {
  if (player === '--help') return console.log(usage);
  if (!player || !output || !['probe', 'regular'].includes(mode) || extra) throw Error(usage);
  const probe = mode === 'probe';
  const { chromium } = require(process.env.VIEWER_PLAYWRIGHT || '@playwright/test');
  mkdirSync(output);
  const server = await createViewerServer(resolve(player), { port: 0 });
  let browser;
  try {
    browser = await chromium.launch({
      headless: true, channel: 'chromium', args: ['--enable-webgpu-developer-features', '--use-angle=d3d11'],
    });
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    page.setDefaultTimeout(15000);
    const errors = [];
    page.on('pageerror', e => errors.push(e.message));
    await controlFrameClock(page);
    await page.goto(server.url + '?stage&rig&shot=35', { waitUntil: 'domcontentloaded' });
    const ready = await page.evaluate(() => window.ready);
    assert.match(ready.adapter, /RTX 4090/i);
    console.log(ready.adapter);
    const shot = (label, clean = true) => page.screenshot({
      path: join(output, label + '.png'), style: clean ? style : '',
    });
    const step = n => page.evaluate(count => window.advanceTake(count), n);
    const press = async key => {
      await page.locator('#canvas').focus();
      await page.keyboard.press(key);
    };
    const resize = async (width, height) => {
      await page.setViewportSize({ width, height });
      await step(0); // Let the browser deliver ResizeObserver.
    };
    const canvas = () => page.locator('#canvas').evaluate(c => [c.width, c.height, getComputedStyle(c).objectFit]);
    const assertPlaying = async n => {
      const result = await step(n);
      assert.deepEqual(result, { advanced: n, playing: true }, 'Take stopped or dropped a callback');
    };

    await press('3');
    if (await page.locator('#quality-mode-note').textContent() !== 'Studio') await press('y');
    await step(24);
    await press('p');
    await assertPlaying(8);
    await shot('original');
    await resize(1184, 840);
    const first = await step(1);
    const message = await page.locator('#toast-message').textContent();
    console.log('First resize', first, await canvas(), message);
    await shot('resize-ui', false);
    await shot('resize');
    assert(first.playing, 'No frame scheduled after resize');
    if (probe) assert.match(message, /Resize probe 1184/);
    const expected = probe ? [1280, 720, 'contain'] : [1184, 840, 'fill'];
    assert.deepEqual(await canvas(), expected);
    await assertPlaying(3);
    const a = await shot('continued');
    await assertPlaying(12);
    assert(!a.equals(await shot('later')), 'Take stalled after the resize');
    assert.deepEqual(await canvas(), expected);
    await resize(900, 1100);
    await assertPlaying(2);
    assert.deepEqual(await canvas(), [900, 1100, 'fill']);
    await shot('portrait');
    await resize(1280, 720);
    await assertPlaying(2);
    assert.deepEqual(await canvas(), [1280, 720, 'fill']);
    await shot('returned');
    await press('p');
    await step(20);
    const paused = await shot('paused');
    await resize(1184, 840);
    await step(20);
    assert.deepEqual(await canvas(), expected);
    await resize(1280, 720);
    await step(20);
    assert(paused.equals(await shot('paused-return')), 'Paused image changed after returning to the original size');
    await press('p');
    await assertPlaying(3);
    await press('1');
    await assertPlaying(1);
    assert.match(await page.locator('#quality-spec').textContent(), /^Performance/);
    await shot('low');
    await press('3');
    await assertPlaying(1);
    assert.match(await page.locator('#quality-spec').textContent(), /^High/);
    await shot('high');
    await assertPlaying(52);
    await shot('after-cut');
    // Hold motion input across another rejected extent. With Studio off an idle
    // flight does not schedule more frames to settle, so a dropped key is observable.
    await press('y');
    assert.equal(await page.locator('#quality-mode-note').textContent(), 'Direct');
    await press('Backquote');
    await page.keyboard.down('w');
    await assertPlaying(2);
    await resize(1184, 840);
    await assertPlaying(2);
    assert.deepEqual(await canvas(), expected);
    const flight = await shot('flight');
    await assertPlaying(6);
    assert(!flight.equals(await shot('flight-moved')), 'Held input was lost');
    await page.keyboard.up('w');
    await resize(1280, 720);
    await step(2);
    await press('Backquote');
    await assertPlaying(2);
    await shot('resumed');
    assert.deepEqual([...errors, ...await page.evaluate(() => window.errors)], []);
    console.log('Passed moving and paused resize, return, Performance, High and continuing playback.');
  } finally {
    try { await browser?.close(); } finally { await server.close(); }
  }
}

if (import.meta.main) {
  run(process.argv.slice(2)).catch(error => {
    console.error(error.stack);
    process.exitCode = 1;
  });
}
