// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const dir = process.argv[2];
if (!dir || process.argv.length !== 3) throw Error('Usage: node check.mjs <capture directory>');

const colors = new Map([
  [0, [0, 0, 0]], [.5, [21, 25, 41]], [1, [42, 50, 82]], [2, [54, 80, 144]],
  [3, [38, 104, 158]], [4, [14, 130, 160]], [8, [46, 172, 156]], [16, [240, 178, 78]],
  [32, [255, 218, 140]], [64, [255, 250, 242]],
]);

for (const samples of [1, 4]) {
  const [before, layers, after] = ['before', 'layers', 'after'].map(phase => {
    const file = join(dir, samples + '-' + phase + '.png');
    const { width, height, data } = PNG.sync.read(readFileSync(file));
    assert.deepEqual([width, height], [768, 192], file);
    return data;
  });
  function check(x, y, count) {
    const offset = (768 * y + x) * 4;
    const value = [...layers.subarray(offset, offset + 3)];
    const expected = colors.get(count);
    assert.deepEqual(value, expected,
      samples + 'x (' + x + ', ' + y + ') measured ' + value + ', expected ' + expected + ' for ' + count);
  }
  for (const y of [48, 144]) {
    [0, 1, 2, 3, 4, 8, 16, 32, 64, 1, 2, 3].forEach((count, i) => check(32 + 64 * i, y, count));
    check(7, y, 0);
    check(10, y, 1);
    if (samples === 4) check(8, y, .5);
  }
  let changed = false;
  for (let i = 0; i < before.length; ++i) {
    if (i % 4 === 3) continue;
    if (before[i] !== after[i]) throw Error(samples + 'x restore differs at RGBA byte ' + i);
    if (before[i] !== layers[i]) changed = true;
  }
  assert(changed, samples + 'x inspection did not change any pixels');
  console.log(samples + 'x layer counts and RGB restoration passed');
}
