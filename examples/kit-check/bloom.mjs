// SPDX-License-Identifier: MIT
// check.mjs --bloom: the bloom pyramid on the GPU, from the frames of kit-check --bloom.
// Limits chosen before the first run:
//  - the pyramid's halo energy at each of the 32 sub-pixel phases is within 3% of its mean
//    (the frozen energy limit of docs/qualification.md, applied to a moving point);
//  - a flat card is within 1 code of the card without bloom (constant-field response);
//  - the black field more than 400 pixels from the emitter stays at code 0 (no dark leakage);
//  - every refused combination names both options.
// Added in the first review round, before their first run:
//  - the 1x and 4x profiles of Quality::alternateRaster, switched during the pan both ways,
//    keep the same 3% limit across all 32 frames;
//  - after the local filter, a resize and a resize back, the pyramid's next frame is byte for
//    byte the frame of a fresh pyramid (the linear image it was made for is gone);
//  - with the sun in view no pixel the frame without bloom lights turns black (non-finite).
// Sharpening, added with Finish::sharpen before its first run:
//  - each sharpened picture is within 4 codes of the published formula applied here to the
//    picture without it, and 99.9% of its pixels within 2. The 8-bit input alone can move the
//    result by 3.5 codes. Half strength against the formula at full strength must fail;
//  - the same through automatic exposure and a render target, and a flat card within 1 code.
// The original local filter is measured on the same pan and reported, not limited. So are
// squares of 0.375 to 2 pixels and a sphere drawn with render::filterEmissiveSphere.
// Absolute halo energy is gated by the finish probe (docs/engineering/finish-oracle.md), not here.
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
const encode = (light) => {
  const s = light / (1 + light);
  return 255 * (s <= 0.0031308 ? 12.92 * s : 1.055 * s ** (1 / 2.4) - 0.055);
};
// A CPU version of sharpened() in engine/device/shaders/output.slang.
function sharpen(image, strength) {
  const { width, height, data } = image, out = new Float64Array(width * height * 3), plus = new Float64Array(width * height * 3);
  for (let i = 0; i < width * height; ++i) {
    const c = [0, 1, 2].map((k) => decode(data[i * 4 + k])), most = 1 + Math.max(...c);
    for (let k = 0; k < 3; ++k) plus[i * 3 + k] = Math.sqrt(c[k] / most);
  }
  const clamp = (v, most) => Math.min(Math.max(v, 0), most);
  for (let y = 0; y < height; ++y)
    for (let x = 0; x < width; ++x) {
      const at = (u, v) => 3 * (clamp(u, width - 1) + clamp(v, height - 1) * width);
      const e = at(x, y), taps = [at(x, y - 1), at(x - 1, y), at(x + 1, y), at(x, y + 1)];
      let limit = -1, grain = 0, span = 0;
      const sums = [0, 0, 0];
      for (let k = 0; k < 3; ++k) {
        const around = taps.map((t) => plus[t + k]), middle = plus[e + k];
        const low = Math.min(middle, ...around), high = Math.max(middle, ...around), luma = k === 1 ? 0.5 : 0.25;
        limit = Math.max(limit, -low / (4 * Math.max(high, 1e-5)), (1 - high) / Math.min(4 * low - 4, -1e-5));
        sums[k] = around.reduce((a, b) => a + b, 0);
        grain += luma * (sums[k] / 4 - middle);
        span += luma * (high - low);
      }
      const noise = Math.min(1, Math.abs(grain) / Math.max(span, 1e-5));
      const weight = Math.max(-0.1875, Math.min(limit, 0)) * strength * (1 - 0.5 * noise);
      const c = [0, 1, 2].map((k) => clamp((weight * sums[k] + plus[e + k]) / (4 * weight + 1), 1) ** 2);
      const rest = Math.max(1 - Math.max(...c), 1e-5);
      for (let k = 0; k < 3; ++k) out[e + k] = encode(c[k] / rest);
    }
  return out;
}
function sharpenMiss(dir, step, off, strength) {
  const on = PNG.sync.read(readFileSync(join(dir, `${step}-2.png`))), base = PNG.sync.read(readFileSync(join(dir, `${off}-2.png`)));
  const wanted = sharpen(base, strength);
  let worst = 0, over = 0, changed = 0;
  for (let i = 0; i < on.width * on.height; ++i) {
    let miss = 0, moved = 0;
    for (let k = 0; k < 3; ++k) {
      miss = Math.max(miss, Math.abs(on.data[i * 4 + k] - wanted[i * 3 + k]));
      moved = Math.max(moved, Math.abs(on.data[i * 4 + k] - base.data[i * 4 + k]));
    }
    worst = Math.max(worst, miss);
    if (miss > 2) ++over;
    if (moved > 2) ++changed;
  }
  return { worst, over: over / (on.width * on.height), changed };
}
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
  for (const size of ['0.375', '0.5', '0.75', '2']) for (const samples of ['1x', '4x']) {
    const step = `size${size}-${samples}-pyramid`;
    if (!names.includes(step)) continue;
    const halo = haloSeries(dir, step, `size${size}-${samples}-off`);
    table.push({ step, ...halo });
    results.push(`${step}: halo ${halo.mean.toFixed(4)}, worst phase ${(100 * halo.worst).toFixed(2)}% from the mean, ` +
      `peak to peak ${(100 * halo.peakToPeak).toFixed(2)}%${halo.worst > 0.03 ? ' (over 3%: the raster misses the square at some phases)' : ''}`);
  }
  // A sphere drawn with render::filterEmissiveSphere: its coverage keeps the light of every phase.
  for (const samples of ['1x', '4x']) {
    const step = `filtered-${samples}-pyramid`;
    if (!names.includes(step)) continue;
    const halo = haloSeries(dir, step, `filtered-${samples}-off`);
    table.push({ step, ...halo });
    results.push(`${step}: halo ${halo.mean.toFixed(4)}, worst phase ${(100 * halo.worst).toFixed(2)}% from the mean, ` +
      `peak to peak ${(100 * halo.peakToPeak).toFixed(2)}%`);
  }
  // The prepared profiles switched mid-pan: 1x for frames 0-7 and 24-31, 4x for 8-23.
  {
    const halo = haloSeries(dir, 'switch-pyramid', 'switch-off');
    table.push({ step: 'switch-pyramid', ...halo });
    results.push(`switch-pyramid (1x, 4x at frame 8, 1x at 24): halo ${halo.mean.toFixed(4)}, worst frame ` +
      `${(100 * halo.worst).toFixed(2)}% from the mean, peak to peak ${(100 * halo.peakToPeak).toFixed(2)}%`);
    assert(halo.mean > 0.05, 'switch-pyramid shows no halo');
    assert(halo.worst <= 0.03, `switch-pyramid: a frame is ${(100 * halo.worst).toFixed(2)}% from the mean halo energy`);
    const leak = far(dir, 'switch-pyramid');
    assert.equal(leak, 0, `switch-pyramid: code ${leak} more than 400 pixels from the emitter`);
    // The switch happened: each frame is byte for byte the frame of the profile it selected.
    for (let f = 0; f < FRAMES; ++f) {
      const fresh = f >= 8 && f < 24 ? 'pan-4x-pyramid' : 'pan-1x-pyramid';
      assert(readFileSync(join(dir, `switch-pyramid-${f}.png`)).equals(readFileSync(join(dir, `${fresh}-${f}.png`))),
        `switch-pyramid frame ${f} differs from ${fresh} frame ${f}: the profile was not switched`);
    }
    results.push('switch-pyramid: frames 8-23 byte for byte pan-4x-pyramid, the others pan-1x-pyramid');
  }
  // A replaced linear image: frame 4 follows a resize and a resize back with the local filter.
  for (const [frame, fresh] of [[0, 0], [4, 16]])
    assert(readFileSync(join(dir, `lifetime-${frame}.png`)).equals(readFileSync(join(dir, `pan-1x-pyramid-auto-${fresh}.png`))),
      `lifetime frame ${frame} differs from pan-1x-pyramid-auto frame ${fresh}: the pyramid read a replaced image`);
  results.push('lifetime: the pyramid after a resize and back is byte for byte a fresh pyramid');
  // The sun in view: the sky blooms, and nothing turns black.
  {
    const off = PNG.sync.read(readFileSync(join(dir, 'sun-off-2.png'))), on = PNG.sync.read(readFileSync(join(dir, 'sun-pyramid-2.png')));
    let black = 0, lift = 0, peak = 0;
    for (let i = 0; i < off.data.length; i += 4) {
      const lit = off.data[i] + off.data[i + 1] + off.data[i + 2] > 0, dark = on.data[i] + on.data[i + 1] + on.data[i + 2] === 0;
      if (lit && dark) ++black;
      lift += on.data[i + 1] - off.data[i + 1];
      peak = Math.max(peak, off.data[i + 1]);
    }
    results.push(`sun in view: brightest green code ${peak} without bloom, mean green change ${(lift / (off.data.length / 4)).toFixed(2)} codes, ${black} pixels turned black`);
    assert.equal(black, 0, `The pyramid turned ${black} lit pixels black with the sun in view`);
  }
  // Constant field: the energy-conserving mix leaves a flat card as it was.
  {
    const a = PNG.sync.read(readFileSync(join(dir, 'flat-off-2.png'))), b = PNG.sync.read(readFileSync(join(dir, 'flat-pyramid-2.png')));
    let worst = 0;
    for (let i = 0; i < a.data.length; i += 4) for (let c = 0; c < 3; ++c) worst = Math.max(worst, Math.abs(a.data[i + c] - b.data[i + c]));
    results.push(`flat card: largest difference ${worst} codes with the pyramid`);
    assert(worst <= 1, `The pyramid changes a flat card by ${worst} codes`);
  }
  // Sharpening against the formula.
  {
    const fits = (m) => m.worst <= 4 && m.over <= 0.001 && m.changed > 1000;
    for (const [step, off, strength] of [['sharp-half', 'sharp-off', 0.5], ['sharp-full', 'sharp-off', 1],
      ['sharp-auto', 'sharp-off', 1], ['sharp-target', 'sharp-target-off', 1]]) {
      const m = sharpenMiss(dir, step, off, strength);
      results.push(`${step}: at most ${m.worst.toFixed(2)} codes from the formula, ${(100 * m.over).toFixed(3)}% over 2, ${m.changed} pixels changed`);
      assert(fits(m), `${step} does not follow the formula: ${m.worst.toFixed(2)} codes, ${(100 * m.over).toFixed(3)}% over 2, ${m.changed} changed`);
    }
    const control = sharpenMiss(dir, 'sharp-half', 'sharp-off', 1);
    results.push(`sharp-half against full strength: ${control.worst.toFixed(2)} codes, fails as it must`);
    assert(!fits(control), 'The sharpening check cannot tell half from full strength');
    const a = PNG.sync.read(readFileSync(join(dir, 'flat-off-2.png'))), b = PNG.sync.read(readFileSync(join(dir, 'sharp-flat-2.png')));
    const worst = a.data.reduce((most, v, i) => Math.max(most, Math.abs(v - b.data[i])), 0);
    results.push(`sharp-flat: largest difference ${worst} codes on a flat card`);
    assert(worst <= 1, `Sharpening changes a flat card by ${worst} codes`);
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
    'pyramid cannot be combined with Finish::coverageBloom', 'pyramid cannot be combined with Effects::measurement',
    'measurement at bloom 0: accepted', 'Finish::sharpen requires Quality::outputPass',
    'Finish::sharpen cannot be combined with Effects::measurement', 'sharpen 1.5: Invalid display finish'])
    assert(refusals.includes(expected), `Missing refusal: ${expected}\n${refusals}`);
  results.push('refusals: ' + refusals.trim().split('\n').join('; '));
  return { results, table };
}
