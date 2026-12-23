// SPDX-License-Identifier: MIT
// Light under the surface of skin against the CPU references of kit-check --lobes (lobe-scatter.hpp).
// Limits frozen before the first run. With the blur: an evenly lit panel and a thin one lit from
// behind within EVEN codes on average, a panel with a step of light within STEP codes on average and
// 99 of 100 of its values within TAIL, the light of every panel kept within KEPT, and no value of the
// dark skin behind a lit strip more than CROSS codes off. Skin leaves every pixel without skin as it
// is, to the byte. In fog the blur is as much weaker as the fog is thick. The lit strip is narrower
// than the glow and got its own limit, STRIP, after the first run: a pixel at its rim mixes with the
// dark skin behind, which costs 1% of its light. STEP went from 1.5 down to 1 then, because a glow
// half as wide again came to 1.5. Without the blur each panel matches the reference that has none,
// and Pipeline says which of the two it drew. Upscaled from two thirds, every panel stays within
// UPSCALED codes.
// Controls that must miss: the step without a blur, with one and a half times the distance and with
// red and green of the map swapped; the panel in the shade of a board against one in the light.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const EVEN = 0.5, STEP = 1, TAIL = 8, KEPT = 0.02, CROSS = 2, UPSCALED = 3, MISSED = 3, STRIP = 1, FOG = Math.exp(-0.1 * 4);
const BLURRED = ['scatter', 'scatter-4x', 'scatter-pages', 'scatter-cascades', 'scatter-lamp', 'scatter-spot', 'scatter-late', 'scatter-resized', 'scatter-filtered', 'scatter-edited', 'scatter-target', 'scatter-target-4x', 'scatter-glass'];
const SHARP = ['scatter-edge', 'scatter-unreserved', 'scatter-blended', 'scatter-full'];
const STEPS = ['across', 'down', 'mapped'];
const linear = (code) => { const c = code / 255, y = c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4; return y / Math.max(1 - y, 1e-6); };

// By panel: the mean error, the 99th percentile and the largest one in codes, and the light over the reference's.
function measure(image, reference, mask, names) {
  const parts = new Map(names.map((name) => [name, { errors: [], light: 0, whole: 0 }]));
  for (let i = 0; i < mask.width * mask.height; ++i) {
    if (!mask.rgb[i * 3]) continue;
    const part = parts.get(names[mask.rgb[i * 3] - 1]);
    for (let c = i * 3; c < i * 3 + 3; ++c) {
      part.errors.push(Math.abs(image.rgb[c] - reference.rgb[c]));
      part.light += linear(image.rgb[c]);
      part.whole += linear(reference.rgb[c]);
    }
  }
  const out = {};
  for (const [name, { errors, light, whole }] of parts) {
    if (!errors.length) continue;
    errors.sort((a, b) => a - b);
    out[name] = { mean: errors.reduce((a, b) => a + b, 0) / errors.length, tail: errors[Math.floor(errors.length * 0.99)], worst: errors.at(-1), kept: light / whole };
  }
  return out;
}

export function scatter(read, ref, dir, references) {
  const lines = [];
  const names = JSON.parse(readFileSync(join(references, 'scatter-panels.json'), 'utf8'));
  const modes = JSON.parse(readFileSync(join(dir, 'scatter.json'), 'utf8'));
  const mask = ref('scatter.mask');
  const run = (step, reference) => measure(read(step), ref(reference), mask, names);
  const show = (parts, key = 'mean') => Object.entries(parts).map(([name, p]) => `${name} ${p[key].toFixed(key === 'mean' ? 2 : 0)}`).join(', ');
  const drawn = run('scatter', 'scatter');
  assert.equal(Object.keys(drawn).length, names.length - 1, 'A panel is missing from the mask'); // The board is not measured.
  for (const step of BLURRED) {
    assert.equal(modes[step], 'blur', `${step}: Pipeline::scatterMode says ${modes[step]}`);
    const parts = run(step, step === 'scatter-lamp' ? step : 'scatter');
    lines.push(`${step}: ${show(parts)}; 99 of 100 values within ${Math.max(...STEPS.map((name) => parts[name].tail))}`);
    for (const [name, { mean, tail, worst, kept }] of Object.entries(parts)) {
      assert(mean <= (STEPS.includes(name) ? STEP : name === 'strip' ? STRIP : EVEN), `${step}: ${name} is ${mean.toFixed(2)} codes from the CPU reference`);
      assert(tail <= TAIL, `${step}: 1 of 100 values of ${name} is more than ${tail} codes off`);
      assert(Math.abs(kept - 1) <= KEPT, `${step}: ${name} has ${kept.toFixed(3)} of its light`);
      if (name === 'behind') assert(worst <= CROSS, `${step}: light crosses to the skin behind the strip, ${worst} codes`);
    }
  }
  for (const step of SHARP) {
    assert.equal(modes[step], 'edge', `${step}: Pipeline::scatterMode says ${modes[step]}`);
    const parts = run(step, 'scatter-edge');
    lines.push(`${step}: ${show(parts)}`);
    for (const [name, { mean }] of Object.entries(parts)) assert(mean <= EVEN, `${step}: ${name} is ${mean.toFixed(2)} codes from the CPU reference`);
  }
  // Only skin changes. A pixel within two of a skin panel's outline may hold both.
  const same = (a, b, where) => {
    const [x, y] = [read(a), read(b)], who = names.indexOf(where) + 1;
    let worst = 0;
    for (let i = 0; i < mask.width * mask.height; ++i)
      if (mask.rgb[i * 3] === who) for (let c = 0; c < 3; ++c) worst = Math.max(worst, Math.abs(x.rgb[i * 3 + c] - y.rgb[i * 3 + c]));
    return worst;
  };
  for (const [a, b] of [['scatter', 'scatter-edge'], ['scatter-fog', 'scatter-fog-edge']]) {
    const stock = same(a, b, 'stock'), flat = same(a, b, 'even');
    lines.push(`${a} against ${b}: stock surface ${stock}, evenly lit skin ${flat} codes at most`);
    assert.equal(stock, 0, `${a}: the blur changes a surface without skin by ${stock} codes`);
    assert(flat <= 1, `${a}: the blur changes evenly lit skin by ${flat} codes`);
  }
  // What the blur changes comes through the fog as every other light: FOG of it, over four metres.
  const change = (a, b) => {
    const [x, y] = [read(a), read(b)];
    let sum = 0;
    for (let i = 0; i < mask.width * mask.height; ++i)
      if (STEPS.includes(names[mask.rgb[i * 3] - 1])) for (let c = i * 3; c < i * 3 + 3; ++c) sum += Math.abs(linear(x.rgb[c]) - linear(y.rgb[c]));
    return sum;
  };
  const through = change('scatter-fog', 'scatter-fog-edge') / change('scatter', 'scatter-edge');
  lines.push(`scatter-fog: ${through.toFixed(3)} of the blur comes through the fog (${FOG.toFixed(3)} by its extinction)`);
  assert(Math.abs(through / FOG - 1) < 0.05, `scatter-fog: ${through.toFixed(3)} of the blur comes through the fog`);
  const small = run('scatter-67', 'scatter');
  lines.push(`scatter-67: ${show(small)}`);
  assert.equal(modes['scatter-67'], 'blur');
  for (const [name, { mean }] of Object.entries(small)) assert(mean <= UPSCALED, `scatter-67: ${name} is ${mean.toFixed(2)} codes from the CPU reference`);
  const controls = [
    ['without a blur', run('scatter', 'scatter-edge'), STEPS, STEP], ['with a wider glow', run('scatter', 'scatter-wider'), ['across', 'down'], STEP],
    ['with a swapped map', run('scatter-swapped', 'scatter'), ['back-mapped'], MISSED], ['with a panel in the light', run('scatter', 'scatter-lamp'), ['blocked'], MISSED],
  ];
  for (const [what, parts, missing, limit] of controls) {
    lines.push(`negative control, ${what}: ${missing.map((name) => `${name} ${parts[name].mean.toFixed(2)}`).join(', ')}`);
    for (const name of missing) assert(parts[name].mean > limit, `negative control passed for ${name}: ${what}`);
  }
  return lines;
}

const png = (path) => { const { width, height, data } = PNG.sync.read(readFileSync(path)); const rgb = new Uint8Array(width * height * 3); for (let i = 0; i < width * height; ++i) rgb.set(data.subarray(i * 4, i * 4 + 3), i * 3); return { width, height, rgb }; };
export function checkScatter(dir) {
  const ppm = (path) => { const bytes = readFileSync(path), start = bytes.subarray(0, 32).toString('latin1').indexOf('255') + 4; return { width: 960, height: 540, rgb: bytes.subarray(start) }; };
  console.log(scatter((name) => png(join(dir, `${name}.png`)), (name) => ppm(join(dir, `${name}.ppm`)), dir, dir).join('\n'));
  console.log('scatter: passed');
}
