// Record the actual viewer at fixed 60 Hz callbacks. This is a pixel test, never a timer.
import assert from 'node:assert/strict';
import { mkdirSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve } from 'node:path';
import { createViewerServer } from '../serve.mjs';

const require = createRequire(import.meta.url);
const usage = 'node examples/model-viewer/review/quality-switch.mjs PLAYER NEW_OUTPUT';
const style = '#stage > :not(canvas), body > :not(main) {visibility:hidden!important} canvas {outline:none!important}';

async function record(browser, url, directory, switchPresets) {
  const page = await browser.newPage({ viewport: { width: 1672, height: 941 } });
  page.setDefaultTimeout(15000);
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  // Leave UI and browser paints on the real clock. Only advance stepFrame on demand.
  await page.addInitScript(() => {
    const next = requestAnimationFrame.bind(window);
    let held = null, tick = 0;
    window.requestAnimationFrame = callback => {
      if (callback.name !== 'stepFrame') return next(callback);
      if (held) throw Error('Two viewer frames scheduled');
      held = callback;
      return 2147483000;
    };
    window.advanceTake = async count => {
      let advanced = 0;
      while (advanced < count && held) {
        const callback = held;
        held = null;
        callback(1000 + tick++ * 1000 / 60);
        ++advanced;
      }
      await new Promise(resolve => next(() => next(resolve)));
      return { advanced, playing: Boolean(held) };
    };
  });

  await page.goto(url + '?stage&rig&shot=35', { waitUntil: 'domcontentloaded' });
  const ready = await page.evaluate(() => window.ready);
  console.log(ready.adapter);
  assert.match(ready.adapter, /RTX 4090/i);
  const step = n => page.evaluate(count => window.advanceTake(count), n);
  const press = async key => {
    await page.locator('#canvas').focus();
    await page.keyboard.press(key);
  };
  const frames = new Map();
  const capture = async (label, preset) => {
    const plan = await page.locator('#quality-spec').textContent();
    assert.equal(plan, preset + ' · 1672 × 941 · 4× stage · 2048 shadow');
    frames.set(label, await page.screenshot({ path: join(directory, label + '.png'), style }));
  };
  await press('3');
  if (await page.locator('#quality-mode-note').textContent() !== 'Studio') await press('y');
  assert.equal(await page.locator('#quality-mode-note').textContent(), 'Studio');
  assert.deepEqual(await step(24), { advanced: 16, playing: false });
  await capture('paused', 'High');
  if (switchPresets) await press('4');
  const first = await step(1);
  await capture('switch', switchPresets ? 'Cinematic' : 'High');
  await step(20);
  if (switchPresets) await press('3');
  await step(20);
  await press('p');
  assert.deepEqual(await step(8), { advanced: 8, playing: true });
  await capture('moving', 'High');
  for (const [key, frame] of [['4', 1], ['3', 5], ['4', 9]]) {
    if (switchPresets) await press(key);
    const count = frame === 1 ? 1 : 4;
    assert.deepEqual(await step(count), { advanced: count, playing: true });
    await capture('moving-' + frame, switchPresets && key === '4' ? 'Cinematic' : 'High');
  }
  assert(!frames.get('moving').equals(frames.get('moving-9')), 'Camera did not move');
  assert.deepEqual([...errors, ...await page.evaluate(() => window.errors)], []);
  await page.close();
  return { frames, first };
}

async function run([player, output, extra]) {
  if (player === '--help') return console.log(usage);
  if (!player || !output || extra) throw Error(usage);
  const { chromium } = require(process.env.VIEWER_PLAYWRIGHT || '@playwright/test');
  mkdirSync(output);
  const server = await createViewerServer(resolve(player), { port: 0 });
  let browser;
  try {
    browser = await chromium.launch({
      headless: true, channel: 'chromium', args: ['--enable-webgpu-developer-features', '--use-angle=d3d11'],
    });
    const take = async name => {
      const dir = join(output, name);
      mkdirSync(dir);
      return record(browser, server.url, dir, name === 'switch');
    };
    const control = await take('high');
    const changed = await take('switch');
    for (const [name, image] of control.frames) {
      assert(image.equals(changed.frames.get(name)), 'Preset changed ' + name + '. Inspect ' + output);
    }
    assert.equal(changed.first.advanced, 0, 'Equivalent presets redrew a settled frame');
    console.log('Six unchanged frames, no paused redraw');
  } finally {
    try { await browser?.close(); } finally { await server.close(); }
  }
}

if (import.meta.main) {
  run(process.argv.slice(2)).catch(error => {
    console.error(error.message);
    process.exitCode = 1;
  });
}
