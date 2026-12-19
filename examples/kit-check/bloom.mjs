// SPDX-License-Identifier: MIT
// check.mjs --bloom: the bloom pyramid on the GPU, from the frames of kit-check --bloom.
// Limits chosen before the first run:
//  - the pyramid's halo energy at each of the 32 sub-pixel phases is within 3% of its mean
//    (the frozen energy limit of docs/qualification.md, applied to a moving point);
//  - a flat card is within 1 code of the card without bloom (constant-field response);
//  - the black field more than 400 pixels from the emitter stays at code 0 (no dark leakage);
//  - every refused combination names both options.
// The original local filter is measured on the same pan and reported, not limited.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const FRAMES = 32;
// Inverse of the display curve with Finish{.bloom} alone: per-channel Reinhard, then sRGB.
const decode = (code) => {
  const v = code / 255, s = v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4;
  return s / (1 - s);
};
const LUMA = [0.2126, 0.7152, 0.0722];

export function haloSeries(dir, step, off) {
  const series = [];
  for (let f = 0; f < FRAMES; ++f) {
    const on = PNG.sync.read(readFileSync(join(dir, `${step}-${f}.png`)));
    const base = PNG.sync.read(readFileSync(join(dir, `${off}-${f}.png`)));
    // Light the filter put outside the emitter's own pixels, in linear units. The emitter
    // itself saturates the display, so its pixels are left out of both.
    let energy = 0;
    for (let y = 150; y < 330; ++y)
      for (let x = 150; x < 340; ++x) {
        const at = (y * on.width + x) * 4;
        if ([0, 1, 2].some((c) => base.data[at + c] > 0)) continue;
        for (let c = 0; c < 3; ++c) if (on.data[at + c] < 255) energy += LUMA[c] * decode(on.data[at + c]);
      }
    series.push(energy);
  }
  const mean = series.reduce((a, b) => a + b, 0) / series.length;
  const worst = Math.max(...series.map((e) => Math.abs(e - mean) / mean));
  return { series, mean, worst, peakToPeak: (Math.max(...series) - Math.min(...series)) / mean };
}

function far(dir, step) {
  let worst = 0;
  for (let f = 0; f < FRAMES; f += 8) {
    const image = PNG.sync.read(readFileSync(join(dir, `${step}-${f}.png`)));
    for (let y = 0; y < image.height; ++y)
      for (let x = 640; x < image.width; ++x)
        for (let c = 0; c < 3; ++c) worst = Math.max(worst, image.data[(y * image.width + x) * 4 + c]);
  }
  return worst;
}

export function checkBloom(dir) {
  const results = [];
  const { steps } = JSON.parse(readFileSync(join(dir, 'bloom.json'), 'utf8'));
  const names = steps.map((s) => s.name);
  const pans = [['1x', 'pan-1x-off'], ['4x', 'pan-4x-off'], ['sky', 'pan-sky-off'], ['sky4', 'pan-sky4-off']];
  const table = [];
  for (const [label, off] of pans) {
    for (const suffix of ['local', 'pyramid', 'pyramid-auto', 'pyramid-hdr', 'pyramid-target']) {
      const step = `pan-${label}-${suffix}`;
      if (!names.includes(step)) continue;
      const base = suffix === 'pyramid-target' ? `pan-${label}-off-target` : off;
      const halo = haloSeries(dir, step, base);
      table.push({ step, ...halo });
      results.push(`${step}: halo ${halo.mean.toFixed(4)}, worst phase ${(100 * halo.worst).toFixed(2)}% from the mean, peak to peak ${(100 * halo.peakToPeak).toFixed(2)}%`);
      if (suffix.startsWith('pyramid')) {
        assert(halo.mean > 0.05, `${step} shows no halo`);
        assert(halo.worst <= 0.03, `${step}: a phase is ${(100 * halo.worst).toFixed(2)}% from the mean halo energy`);
        const leak = far(dir, step);
        assert.equal(leak, 0, `${step}: code ${leak} more than 400 pixels from the emitter`);
      }
    }
  }
  const auto = steps.filter((s) => s.name.endsWith('-auto'));
  for (const s of auto) assert(Math.abs(s.output.gain - 1) < 1e-3, `${s.name} gain ${s.output.gain}`);
  for (const s of steps.filter((s) => s.name.endsWith('-hdr'))) assert(s.output.hdr, `${s.name} used no HDR output`);
  // Rasterized squares of other sizes with the same light: the pyramid keeps what the raster
  // covers, so a square that misses samples at some phases pulses. Reported, not limited.
  for (const size of ['0.375', '2']) for (const samples of ['1x', '4x']) {
    const step = `size${size}-${samples}-pyramid`;
    if (!names.includes(step)) continue;
    const halo = haloSeries(dir, step, `size${size}-${samples}-off`);
    table.push({ step, ...halo });
    results.push(`${step}: halo ${halo.mean.toFixed(4)}, worst phase ${(100 * halo.worst).toFixed(2)}% from the mean, ` +
      `peak to peak ${(100 * halo.peakToPeak).toFixed(2)}%${halo.worst > 0.03 ? ' (over 3%: the raster misses the square at some phases)' : ''}`);
  }
  // Constant field: the energy-conserving mix leaves a flat card as it was.
  {
    const a = PNG.sync.read(readFileSync(join(dir, 'flat-off-2.png'))), b = PNG.sync.read(readFileSync(join(dir, 'flat-pyramid-2.png')));
    let worst = 0;
    for (let i = 0; i < a.data.length; i += 4) for (let c = 0; c < 3; ++c) worst = Math.max(worst, Math.abs(a.data[i + c] - b.data[i + c]));
    results.push(`flat card: largest difference ${worst} codes with the pyramid`);
    assert(worst <= 1, `The pyramid changes a flat card by ${worst} codes`);
  }
  // Reserving the pyramid leaves the other filters as they were.
  for (const [plain, reserved] of [['plain-off', 'pan-1x-off'], ['plain-local', 'pan-1x-local']])
    for (let f = 0; f < FRAMES; ++f)
      assert(readFileSync(join(dir, `${plain}-${f}.png`)).equals(readFileSync(join(dir, `${reserved}-${f}.png`))),
        `${plain} frame ${f} differs from ${reserved}: Quality::bloomPyramid changed the image`);
  results.push('plain-off and plain-local: byte for byte the frames of pan-1x-off and pan-1x-local');
  // Metering reads the image before bloom.
  const gain = (name) => steps.find((s) => s.name === name).output.gain;
  const ev = (name) => Math.log2(gain('meter-off') / gain(name));
  results.push(`metered gain: off ${gain('meter-off')}, pyramid ${gain('meter-pyramid')}, local ${gain('meter-local')} (${ev('meter-local').toFixed(4)} EV)`);
  assert.equal(gain('meter-pyramid'), gain('meter-off'), 'The pyramid changed the metered exposure');
  const refusals = steps.find((s) => s.name === 'refused').refusals;
  for (const expected of ['requires Quality::bloomPyramid', 'Quality::bloomPyramid requires Quality::outputPass',
    'pyramid cannot be combined with Finish::coverageBloom', 'pyramid cannot be combined with Effects::measurement'])
    assert(refusals.includes(expected), `Missing refusal: ${expected}\n${refusals}`);
  results.push('refusals: ' + refusals.trim().split('\n').join('; '));
  return { results, table };
}
