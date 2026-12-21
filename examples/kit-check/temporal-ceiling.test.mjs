// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import test from 'node:test';
import { PNG } from 'pngjs';
import { assemble, displayFrame } from './temporal-ceiling.mjs';

test('spatial ceiling averages exposed samples before display and keeps neighbouring pixels separate', () => {
  const scale = 8;
  const image = new PNG({ width: 2 * scale, height: scale });
  for (let y = 0; y < scale; ++y)
    for (let x = 0; x < image.width; ++x) {
      const p = 4 * (y * image.width + x);
      image.data.writeFloatBE(x >= scale ? 1 : (x + y) % 2 ? 2 : 0, p);
      image.data[p + 3] = 255;
    }
  // Both mean 1 in linear light. Reinhard maps to 0.5, or sRGB 188.
  assert.deepEqual([...displayFrame(image, 2, 1, scale).data], [188, 188, 188, 255, 188, 188, 188, 255]);
  assert.throws(() => displayFrame(image, 1, 1, scale), assert.AssertionError);
  image.data.writeFloatBE(Number.NaN, 0);
  assert.throws(() => displayFrame(image, 2, 1, scale), /Invalid exposed sample/);
});

test('256-sample target boundaries join without an interpolated column', () => {
  const half = () => new PNG({ width: 16, height: 16 });
  const a = half(), b = half();
  for (let p = 0; p < a.data.length; p += 4) {
    a.data.writeFloatBE(1, p);
    b.data.writeFloatBE(0, p);
  }
  assert.deepEqual([...assemble([a, b], 2, 1, 16).data], [188, 188, 188, 255, 0, 0, 0, 255]);
  assert.throws(() => assemble([a], 2, 1, 16), assert.AssertionError);
});

const dir = process.env.KIT_CHECK_TEMPORAL_CEILING_CAPTURE;
test('every native tick has its own display image and the walk history control remains independent',
  { skip: !dir && 'Set KIT_CHECK_TEMPORAL_CEILING_CAPTURE to the filtered reference directory' }, () => {
    const load = name => JSON.parse(readFileSync(join(dir, name + '.json'), 'utf8'));
    const { steps } = load('temporal');
    const files = new Set(readdirSync(dir).filter(name => name.endsWith('.png')));
    const { table, stillVsStart, ratio4 } = load('ceiling');
    const ceiling = steps.filter(s => s.spatialScale);
    assert.equal(ceiling.length, 14);
    assert(ceiling.every(s => s.spatialScale === ceiling[0].spatialScale && [8, 16].includes(s.spatialScale)));
    for (const step of steps)
      for (let i = 0; i < step.frames; ++i)
        assert(files.delete(step.name + '-' + i + '.png'), step.name + ' frame ' + i);
    for (let i = 0; i < 30; ++i) assert(files.delete('walk-ceiling-1x-' + i + '.png'));
    assert.equal(files.size, 0);
    assert.equal(steps.find(s => s.event === 'walk').name, 'walk-native-1x');
    assert.equal(table['walk-ceiling-1x'], undefined);
    const gains = steps.find(s => s.name === 'automatic-ceiling-1x').gains;
    for (let i = 0; i < 40; ++i) {
      assert.equal(gains[i][0], i);
      assert(Math.abs(gains[i][1] - (i < 20 ? 1 : 2)) < 0.001);
    }
    assert.equal(stillVsStart, 0);
    assert.equal(ratio4, table['pan-ceiling-1x'].rms / table['pan-single-4x'].rms);
    assert.equal(table['pan-ceiling-1x-isolation'].crossTalk, 0);
  });
