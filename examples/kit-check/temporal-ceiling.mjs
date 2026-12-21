// SPDX-License-Identifier: MIT
// Build native display images from kit-check's independently rasterised
// unjittered exposures. The ordinary temporal scorer reads the result.
import assert from 'node:assert/strict';
import { copyFileSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';
import { EVENT, W, H, checkTemporal, peakDifference } from './temporal.mjs';

// Average linear radiance, not display codes. The chart is achromatic.
// Measurement::exposed stores the upper 24 bits of a binary32 number in RGB.
export function displayFrame(image, width, height, scale) {
  assert(scale === 8 || scale === 16);
  assert.equal(image.width, width * scale);
  assert.equal(image.height, height * scale);
  const bytes = image.data, value = new DataView(new ArrayBuffer(4));
  const result = new PNG({ width, height });
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      let sum = 0;
      for (let j = 0; j < scale; ++j) {
        let p = 4 * ((y * scale + j) * image.width + x * scale);
        for (let i = 0; i < scale; ++i, p += 4) {
          value.setUint32(0, bytes[p] << 24 | bytes[p + 1] << 16 | bytes[p + 2] << 8);
          sum += value.getFloat32(0);
        }
      }
      if (!Number.isFinite(sum) || sum < 0) throw Error(`Invalid exposed sample near ${x},${y}`);
      const light = sum / (scale * scale);
      const mapped = light / (1 + light);
      const srgb = mapped <= 0.0031308 ? 12.92 * mapped : 1.055 * mapped ** (1 / 2.4) - 0.055;
      const p = 4 * (y * width + x);
      result.data[p] = result.data[p + 1] = result.data[p + 2] = Math.round(srgb * 255);
      result.data[p + 3] = 255;
    }
  }
  return result;
}

const read = path => PNG.sync.read(readFileSync(path));
// Each boundary falls between complete output pixels. No padding or interpolation.
export function assemble(parts, width, height, scale) {
  const image = new PNG({ width, height }), w = width / parts.length;
  assert(Number.isInteger(w) && w > 0);
  for (const [i, source] of parts.entries()) {
    const tile = displayFrame(source, w, height, scale);
    PNG.bitblt(tile, image, 0, 0, w, height, i * w, 0);
  }
  return image;
}

function prepare(raw, out) {
  const { steps } = JSON.parse(readFileSync(join(raw, 'temporal-samples.json'), 'utf8'));
  const spatial = steps.filter(s => s.mode === 'ceiling');
  const required = ['pan', 'occluder', 'light', 'exposure', 'automatic', 'resize', 'cut', 'still', 'trail',
    'walk', 'cold-exposure', 'cold-resize', 'cold-cut'].map(name => name + '-ceiling-1x');
  required.push('pan-ceiling-1x-target', 'pan-ceiling-1x-targets');
  assert.deepEqual(spatial.map(s => s.name).sort(), required.sort(), 'Missing or duplicate reference sequence');
  const scale = spatial[0].spatialScale;
  mkdirSync(out);
  const graded = [];
  for (const step of steps) {
    const { name, event, frames, columns = 1 } = step;
    const sampled = step.mode === 'ceiling';
    if (sampled) {
      assert.equal(step.spatialScale, scale);
      assert.equal(columns, scale === 16 && step.route ? 2 : 1);
      assert.equal(frames, ['pan', 'still'].includes(event) ? 120 : event === 'walk' ? 30 : event === 'cold' ? 1 : 40);
    }
    for (let i = 0; i < frames; ++i) {
      const file = `${name}-${i}.png`, src = join(raw, file), dest = join(out, file);
      if (!sampled) {
        copyFileSync(src, dest);
        continue;
      }
      const resized = event === 'resize' && i >= EVENT && i < EVENT + 3;
      const parts = Array.from({ length: columns }, (_, j) =>
        read(columns === 1 ? src : join(raw, `${name}-${i}-part${j}.png`)));
      const image = assemble(parts, resized ? W * 3 / 4 : W, resized ? H * 3 / 4 : H, scale);
      writeFileSync(dest, PNG.sync.write(image));
    }
    console.log(name, frames);
    // A grey walk is not a history-weight image. Keep the actual diagnostic
    // in the scorer and the independent spatial walk in the capture manifest.
    if (sampled && event === 'walk') continue;
    // The native still is the anchor for comparisons with lower resolutions.
    graded.push(sampled && event === 'still' ? { ...step, mode: 'native' } : step);
  }
  writeFileSync(join(out, 'temporal.json'), JSON.stringify({ steps: graded }, null, 2));
  const result = checkTemporal(out, { strict: false });
  result.spp = scale * scale;
  const start = read(join(out, 'pan-ceiling-1x-0.png'));
  const stop = read(join(out, 'still-ceiling-1x-119.png'));
  result.stillVsStart = peakDifference(stop, start);
  const t = result.table;
  result.ratio4 = t['pan-ceiling-1x'].rms / t['pan-single-4x'].rms;
  writeFileSync(join(out, 'ceiling.json'), JSON.stringify(result, null, 2));
  console.log(result.results.join('\n'));
  console.log('Still vs start', result.stillVsStart, 'codes. Motion ratio vs 4x control', result.ratio4);
  if (result.failures.length || result.gates.length) process.exitCode = 1;
}

if (import.meta.main) {
  if (process.argv.length !== 4)
    throw Error('Run node examples/kit-check/temporal-ceiling.mjs <raw capture> <new display folder>');
  prepare(...process.argv.slice(2));
}
