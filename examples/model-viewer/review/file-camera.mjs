// SPDX-License-Identifier: MIT
// Browser contract for an authored, static perspective shot. The input stays local.
import assert from 'node:assert/strict';
import { mkdirSync, statSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join } from 'node:path';
import { parseArgs } from 'node:util';
import { createViewerServer } from '../serve.mjs';

const usage = 'node examples/model-viewer/review/file-camera.mjs --player out/viewer-web/player --file out/meridian/framed.glb --out out/camera-run';
const { player, file, out, help } = parseArgs({
  options: {
    player: { type: 'string' }, file: { type: 'string' }, out: { type: 'string' },
    help: { type: 'boolean', short: 'h' },
  },
}).values;
if (help) {
  console.log(usage);
} else {
  if (!player || !file || !out) throw Error(usage);
  const input = statSync(file);
  if (!input.isFile() || !input.size || input.size > 32 * 1024 * 1024 || !/\.glb$/i.test(file)) {
    throw Error('Expected a self-contained GLB up to 32 MiB with a static perspective camera. Check ' + file);
  }
  const { chromium } = createRequire(import.meta.url)(process.env.VIEWER_PLAYWRIGHT || '@playwright/test');
  mkdirSync(out);
  const server = await createViewerServer(player, { port: 0 });
  let browser;
  try {
    browser = await chromium.launch({ channel: 'chromium', headless: true, args: ['--use-angle=d3d11'] });
    const page = await browser.newPage({ viewport: { width: 1600, height: 900 }, reducedMotion: 'reduce' });
    const errors = [];
    page.on('pageerror', e => errors.push(e.message));
    await page.goto(server.url);
    const ready = await page.evaluate(() => window.ready);
    const mode = expected => page.waitForFunction(
      name => document.getElementById('camera-mode-label').textContent === name, expected);
    const shot = async name => {
      await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
      await page.screenshot({ path: join(out, name + '.png') });
    };
    const camera = page.locator('#btn-file-camera');
    await page.locator('#glb-input').setInputFiles(file);
    await camera.waitFor({ state: 'visible', timeout: 10000 });
    await mode('Orbit');
    await shot('orbit');
    await camera.click();
    await mode('File');
    assert(await page.locator('#range-yaw').isDisabled());
    assert(await page.locator('#range-focal').isHidden());
    await page.locator('#btn-inspector-close').click();
    await shot('file');
    await page.keyboard.press('Backquote');
    await mode('Flight');
    await shot('flight');
    await page.keyboard.press('Backquote');
    await mode('File');
    await shot('return');
    await page.setViewportSize({ width: 720, height: 900 });
    await page.waitForFunction(() => document.getElementById('canvas').width < 900);
    await shot('portrait');
    await page.keyboard.press('KeyR');
    await mode('Orbit');
    assert(await page.locator('#range-yaw').isEnabled());
    assert(await page.locator('#range-focal').isEnabled());
    assert.deepEqual(errors.concat(await page.evaluate(() => window.errors)), []);
    console.log(ready.adapter, await page.locator('#file-camera-info').textContent(), out);
  } finally {
    await browser?.close();
    await server.close();
  }
}
