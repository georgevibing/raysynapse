// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';
import { modes } from './indirect-modes.mjs';

const features = ['fog', 'occlusion', 'reflections', 'indirect', 'cascades', 'terrain', 'lobes', 'volumes', 'behind'];
const settings = ['fogTile', 'ambientOcclusion', 'screenReflections', 'indirectSurfaces', 'shadowPages', 'shaders', 'lobes', 'volumes'];
const rules = readFileSync(new URL('../../raysynapse/device/raster-options.def', import.meta.url), 'utf8');
const excluded = [];
for (const [, left, right] of rules.matchAll(/^RS_CONFLICT\(Quality_(\w+), Quality_(\w+)\)$/gm)) {
  const i = settings.indexOf(left), j = settings.indexOf(right);
  if (i >= 0 && j >= 0) excluded.push(features[Math.min(i, j)] + '-' + features[Math.max(i, j)]);
}
const names = features.flatMap((a, i) => features.slice(i + 1).map(b => a + '-' + b))
  .filter(name => !excluded.includes(name));
for (const feature of features) if (feature !== 'indirect') {
  const offset = names.findIndex(name => features.indexOf(name.split('-')[0]) > features.indexOf(feature));
  names.splice(offset < 0 ? names.length : offset, 0, feature + '-diffuse');
}
for (const feature of ['cloth', 'brush', 'host', 'vertex', 'skin']) names.push('diffuse-' + feature);
// Each group holds the pictures that the check compares with each other.
const groups = names.map(name => [name, ...name.split('-').map(f => name + '-no-' + f)]);
groups.push(['cascades-prepared'], ['views-switched', 'views-alone'], ['views-off', 'views-stock'], ['automatic-shadows', 'automatic-unshadowed']);
groups.push(modes.map(mode => 'diffuse-mode-' + mode));
export const shots = groups.flat();
// The whole set holds the graphics card for minutes. '3/12' is the third of twelve parts. The groups are dealt out in
// turn, because neighbours cost about the same.
export function part(text = '1/1') {
  const [, n, count] = (/^([1-9]\d*)\/([1-9]\d*)$/.exec(text) ?? []).map(Number);
  if (!(n <= count && count <= groups.length)) throw Error(`Name a part as 1/12, with at most ${groups.length} parts, not ${text}`);
  return groups.filter((_, i) => i % count === n - 1).flat();
}

// Matched eight-frame controls. Count RGB changes above two codes in the
// receiving region. Leave the named partner on throughout both histories.
const gates = {
  fog:         [0, 0, 960, 540, 100000],
  occlusion:   [0, 200, 960, 540, 100],
  reflections: [0, 200, 960, 540, 1000],
  indirect:    [0, 0, 960, 540, 100000],
  cascades:    [0, 0, 960, 540, 100],
  terrain:     [0, 250, 960, 540, 50000],
  lobes:       [0, 0, 600, 540, 5000],
  volumes:     [0, 0, 960, 540, 2000],
  behind:      [240, 150, 720, 540, 100],
  diffuse:     [0, 0, 960, 540, 10000],
  cloth:       [240, 150, 720, 540, 100],
  brush:       [240, 150, 720, 540, 100],
  host:        [240, 150, 720, 540, 100],
  vertex:      [240, 150, 720, 540, 100],
  skin:        [240, 0, 960, 540, 100]
};
export function effect(name, feature, on, off) {
  const [x0, y0, x1, y1, minimum] = gates[feature];
  let changed = 0;
  for (let y = y0; y < y1; ++y) for (let x = x0; x < x1; ++x) {
    const n = (960 * y + x) * 4;
    if (Math.max(Math.abs(on[n] - off[n]), Math.abs(on[n+1] - off[n+1]), Math.abs(on[n+2] - off[n+2])) > 2)
      ++changed;
  }
  assert(changed >= minimum, name + ' missing ' + feature + ', changed ' + changed + ' pixels, expected >= ' + minimum);
  return changed;
}

export async function capture(serve, player, out, wanted) {
  const own = part(wanted);
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
    await open(page, '?options');
    console.log('options', JSON.stringify(await page.evaluate(() => window.ready)));
    assert.deepEqual(await page.evaluate(() => window.optionNames()), shots);
    for (const [i, name] of shots.entries()) {
      if (!own.includes(name)) continue;
      await page.evaluate(id => window.draw(id), i);
      writeFileSync(join(out, name + '.png'), await page.locator('#view').screenshot());
    }
    const errors = await page.evaluate(() => window.errors);
    if (errors.length) throw Error(errors.join('\n'));
    console.log('0 WebGPU errors');
  } finally { await close(); }
}

function shadowPixels(on, off) {
  // Same point source in the enclosed room, with the local shadow request changed.
  // Count darkening only, avoiding the ceiling and the visible emitter.
  let darker = 0;
  for (let y = 390; y < 510; ++y) for (let x = 170; x < 790; ++x) {
    const p = (960 * y + x) * 4;
    if (off[p + 1] - on[p + 1] > 2) ++darker;
  }
  assert(darker >= 100, 'missing local shadows, only ' + darker + ' darker pixels');
  return darker;
}

export function check(dir, wanted) {
  const own = part(wanted), compared = { pairs: 0, views: 0, shadows: 0, modes: 0 };
  assert.deepEqual(readdirSync(dir).filter(n => n.endsWith('.png')).sort(), own.map(n => n + '.png').sort());
  const failures = [];
  for (const name of own) {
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
    if (!names.includes(name)) continue;
    ++compared.pairs;
    for (const feature of name.split('-')) {
      const control = PNG.sync.read(readFileSync(join(dir, name + '-no-' + feature + '.png')));
      assert.deepEqual([control.width,control.height],[width,height]);
      // In the review mutation disableLobes=true, reflections=0 and indirect=0
      // still passed. Inject the missing contribution independently for every gate.
      assert.throws(() => effect(name, feature, control.data, control.data), /missing/);
      try { console.log(name, feature, effect(name, feature, data, control.data)); }
      catch (error) { failures.push(error.message); }
    }
  }
  // A pipeline that switched views draws what one built for that profile draws.
  for (const [switched, alone] of [['views-switched', 'views-alone'], ['views-off', 'views-stock']]) {
    if (!own.includes(switched)) continue;
    ++compared.views;
    const [a, b] = [switched, alone].map(name => PNG.sync.read(readFileSync(join(dir, name + '.png'))).data);
    let worst = 0, differing = 0;
    for (let i = 0; i < a.length; i += 4) {
      const step = Math.max(...[0, 1, 2].map(c => Math.abs(a[i + c] - b[i + c])));
      worst = Math.max(worst, step);
      differing += step > 0;
    }
    console.log(switched, 'against', alone, differing, 'pixels differ, at most by', worst);
    if (worst > 1 || differing > 50) failures.push(switched + ' differs from ' + alone);
  }
  if (own.includes('automatic-shadows')) {
    const shadows = PNG.sync.read(readFileSync(join(dir, 'automatic-shadows.png'))).data;
    const clear = PNG.sync.read(readFileSync(join(dir, 'automatic-unshadowed.png'))).data;
    assert.throws(() => shadowPixels(clear, clear), /missing local shadows/);
    console.log('automatic shadows, darker pixels', shadowPixels(shadows, clear));
    ++compared.shadows;
  }
  if (own.includes('diffuse-mode-off')) {
    const frame = mode => PNG.sync.read(readFileSync(join(dir, 'diffuse-mode-' + mode + '.png'))).data;
    const off = frame('off'), shared = frame('shared');
    for (const mode of modes.slice(1)) {
      const active = frame(mode);
      if (mode === 'automatic') assert(active.equals(shared), 'Automatic diffuse differs from shared');
      assert.throws(() => effect(mode, 'diffuse', off, off), /missing/);
      try { console.log('diffuse mode', mode, effect(mode, 'diffuse', active, off)); }
      catch (error) { failures.push(error.message); }
      ++compared.modes;
    }
  }
  assert(!failures.length, failures.join('\n'));
  if (own.length === shots.length) console.log('options:', names.length + 2, 'allowed,', excluded.length, 'refused,', modes.length, 'diffuse modes');
  else console.log('options, part', wanted + ':', own.length, 'of', shots.length, 'pictures,', compared.pairs, 'pairs');
  return compared;
}
