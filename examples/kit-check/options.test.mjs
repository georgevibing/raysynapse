// SPDX-License-Identifier: MIT
// The option check in parts: together they draw and compare what the whole run does.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { PNG } from 'pngjs';
import { capture, check, part, shots } from './options.mjs';

const scratch = t => {
  const dir = mkdtempSync(join(tmpdir(), 'raysynapse-options-'));
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  return dir;
};
const parts = count => Array.from({ length: count }, (_, i) => part(`${i + 1}/${count}`));
const partner = name => name.replace(/-no-\w+$/, '');

test('parts of any count hold every picture once, beside the pictures it is compared with', () => {
  assert.deepEqual(part(), shots);
  assert.equal(new Set(shots).size, shots.length);
  for (const count of [1, 2, 7, 12, 30]) {
    const all = parts(count);
    assert.deepEqual(all.flat().sort(), shots.toSorted(), `${count} parts`);
    for (const own of all) for (const name of own) {
      assert.ok(own.includes(partner(name)), `${name} without its pair`);
      if (name === partner(name)) assert.deepEqual(shots.filter(shot => partner(shot) === name).filter(shot => !own.includes(shot)), []);
    }
    for (const group of [['views-switched', 'views-alone'], ['views-off', 'views-stock'], ['automatic-shadows', 'automatic-unshadowed'],
      shots.filter(name => name.startsWith('diffuse-mode-'))])
      assert.equal(all.filter(own => group.some(name => own.includes(name))).length, 1, group[0]);
  }
  for (const wrong of ['0/12', '13/12', '3', '3/', '1/1000', '-1/2', '1.5/2', 'out']) assert.throws(() => part(wrong), /Name a part/, wrong);
});

test('the browser draws only its part, and twelve parts draw the whole list', async t => {
  const dir = scratch(t), drawn = [];
  t.mock.method(console, 'log', () => {});
  let page;
  const serve = async () => ({ browser: { newPage: async () => page }, open: async () => {}, close: async () => {} });
  page = { evaluate: async (run, value) => run(value), locator: () => ({ screenshot: async () => Buffer.from('picture') }) };
  globalThis.window = { ready: {}, errors: [], optionNames: () => shots, draw: i => drawn.push(shots[i]) };
  t.after(() => { delete globalThis.window; });
  for (let i = 1; i <= 12; ++i) {
    const before = drawn.length, out = join(dir, String(i));
    await capture(serve, 'player', out, `${i}/12`);
    assert.deepEqual(drawn.slice(before), part(`${i}/12`));
    assert.deepEqual(readdirSync(out).sort(), part(`${i}/12`).map(name => name + '.png').sort());
  }
  assert.deepEqual(drawn.sort(), shots.toSorted());
  window.optionNames = () => shots.slice(1);
  await assert.rejects(capture(serve, 'player', join(dir, 'other'), '1/12'));
});

test('twelve parts make every comparison of the whole run, and each kind rejects a wrong picture', t => {
  // A smooth picture, and one that differs everywhere. Every control of an effect gets the second.
  const [lit, plain] = [0, 12].map(step => {
    const png = new PNG({ width: 960, height: 540 });
    for (let i = 0; i < png.data.length; i += 4) png.data.fill(40 + (i >> 2) % 150 + step, i, i + 3), png.data[i + 3] = 255;
    return PNG.sync.write(png, { deflateLevel: 1 });
  });
  const dir = scratch(t), quiet = t.mock.method(console, 'log', () => {}), total = { pairs: 0, views: 0, shadows: 0, modes: 0 };
  const control = name => /-no-|unshadowed$|mode-off$/.test(name);
  const faults = [['fog-occlusion-no-fog', lit, /fog-occlusion missing fog/], ['automatic-unshadowed', lit, /missing local shadows/],
    ['diffuse-mode-off', lit, /shared missing diffuse/], ['views-alone', plain, /views-switched differs/]];
  let rejected = 0;
  for (let i = 1; i <= 12; ++i) {
    const own = part(`${i}/12`), folder = join(dir, String(i));
    mkdirSync(folder);
    for (const name of own) writeFileSync(join(folder, name + '.png'), control(name) ? plain : lit);
    const compared = check(folder, `${i}/12`);
    for (const kind in total) total[kind] += compared[kind];
    for (const [name, wrong, message] of faults.filter(([name]) => own.includes(name))) {
      const file = join(folder, name + '.png');
      writeFileSync(file, wrong);
      assert.throws(() => check(folder, `${i}/12`), message, name);
      rmSync(file);
      assert.throws(() => check(folder, `${i}/12`), /deep-?equal/i, 'a picture that was not drawn');
      ++rejected;
    }
  }
  quiet.mock.restore();
  assert.equal(rejected, faults.length);
  assert.deepEqual(total, { pairs: shots.filter(name => name === partner(name) && shots.some(shot => shot.startsWith(name + '-no-'))).length,
    views: 2, shadows: 1, modes: shots.filter(name => name.startsWith('diffuse-mode-')).length - 1 });
});
