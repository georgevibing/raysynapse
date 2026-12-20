// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const features = ['fog', 'occlusion', 'reflections', 'indirect', 'cascades', 'terrain', 'lobes'];
const settings = ['fogTile', 'ambientOcclusion', 'screenReflections', 'indirectSurfaces', 'shadowPages', 'shaders', 'lobes'];
const rules = readFileSync(new URL('../../engine/device/raster-options.def', import.meta.url), 'utf8');
const excluded = [];
for (const [, left, right] of rules.matchAll(/^RS_CONFLICT\(Quality_(\w+), Quality_(\w+)\)$/gm)) {
  const i = settings.indexOf(left), j = settings.indexOf(right);
  if (i >= 0 && j >= 0) excluded.push(features[Math.min(i, j)] + '-' + features[Math.max(i, j)]);
}
const names = features.flatMap((a, i) => features.slice(i + 1).map(b => a + '-' + b))
  .filter(name => !excluded.includes(name));
names.push('cascades-prepared');

export async function capture(serve, player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
    await open(page, '?options');
    console.log('options', JSON.stringify(await page.evaluate(() => window.ready)));
    assert.deepEqual(await page.evaluate(() => window.optionNames()), names);
    for (const [i, name] of names.entries()) {
      await page.evaluate(id => window.draw(id), i);
      writeFileSync(join(out, name + '.png'), await page.locator('#view').screenshot());
    }
    const errors = await page.evaluate(() => window.errors);
    if (errors.length) throw Error(errors.join('\n'));
    console.log('0 WebGPU errors');
  } finally { await close(); }
}

export function check(dir) {
  assert.deepEqual(readdirSync(dir).filter(n => n.endsWith('.png')).sort(), names.map(n => n + '.png').sort());
  for (const name of names) {
    const { width, height, data } = PNG.sync.read(readFileSync(join(dir, name + '.png')));
    assert.deepEqual([width, height], [960, 540]);
    let dark = 255, bright = 0, lit = 0;
    for (let i = 0; i < data.length; i += 4) {
      const highest = Math.max(data[i], data[i + 1], data[i + 2]);
      dark = Math.min(dark, highest);
      bright = Math.max(bright, highest);
      if (highest > 8) ++lit;
    }
    assert(bright - dark > 16 && lit > width * height / 10, name + ': empty or flat frame');
    console.log(name, 'range', dark, bright, 'lit pixels', lit);
  }
  console.log('options:', names.length, 'allowed,', excluded.length, 'refused');
}
