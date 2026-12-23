// SPDX-License-Identifier: MIT
// Eyes against the CPU references of kit-check --lobes (lobe-eye.hpp). Limits frozen before the first
// run: every eye within MEAN codes on average and 99 of 100 of its values within TAIL, in every step.
// Without lobes in the pipeline all eyes match the stock surface.
// Under a board that shades half of each eye, LID codes on average: the edge of a shadow covers a pixel or
// two. A reference that looks for the shadow of the iris at the pixel and not where its light came in must
// miss by MISSED.
// Controls that must miss by MISSED codes on average: every eye with a cornea against the painted
// reference, and the tilted ones against a texture taken for its mirror image. The painted eye matches both.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const MEAN = 1, TAIL = 6, MISSED = 4, LID = 2;
const LIT = ['eye', 'eye-4x', 'eye-pages', 'eye-cascades', 'eye-lamp', 'eye-spot', 'eye-filtered', 'eye-late'];

function measure(image, reference, mask, names) {
  const errors = names.map(() => []);
  for (let i = 0; i < mask.width * mask.height; ++i)
    if (mask.rgb[i * 3]) for (let c = i * 3; c < i * 3 + 3; ++c) errors[mask.rgb[i * 3] - 1].push(Math.abs(image.rgb[c] - reference.rgb[c]));
  return Object.fromEntries(names.map((name, i) => {
    const e = errors[i].sort((a, b) => a - b);
    assert(e.length > 30000, `${name} is missing from the mask`);
    return [name, { mean: e.reduce((a, b) => a + b, 0) / e.length, tail: e[Math.floor(e.length * 0.99)] }];
  }));
}

export function eyes(read, ref, dir, references) {
  const lines = [], names = JSON.parse(readFileSync(join(references, 'eye-names.json'), 'utf8')), mask = ref('eye.mask');
  const run = (step, reference) => measure(read(step), ref(reference), mask, names);
  const show = (parts) => Object.entries(parts).map(([name, p]) => `${name} ${p.mean.toFixed(2)} (${p.tail})`).join(', ');
  const wrong = [];
  for (const [step, reference] of [...LIT.map((s) => [s, 'eye']), ['eye-even', 'eye-even'], ['eye-off', 'eye-stock']]) {
    const parts = run(step, reference);
    lines.push(`${step}: ${show(parts)}`);
    for (const [name, { mean, tail }] of Object.entries(parts))
      if (mean > MEAN || tail > TAIL) wrong.push(`${step}: ${name} is ${mean.toFixed(2)} codes from the CPU reference, 99 of 100 values within ${tail}`);
  }
  const shaded = (reference) => measure(read('eye-lid'), ref(reference), ref('eye-lid.mask'), names), lid = shaded('eye-lid'), flat = shaded('eye-lid-flat');
  lines.push(`eye-lid: ${show(lid)}`, `control with one shadow for cornea and iris: ${show(flat)}`);
  for (const name of names) {
    if (lid[name].mean > LID) wrong.push(`eye-lid: ${name} is ${lid[name].mean.toFixed(2)} codes from the CPU reference`);
    if (name !== 'painted' && flat[name].mean < MISSED) wrong.push(`Control with one shadow: ${name} is only ${flat[name].mean.toFixed(2)} codes off`);
  }
  for (const [what, reference, miss] of [['without a cornea', 'eye-painted', ['plain', 'turned', 'mirrored', 'flipped', 'wide']], ['with a mirrored texture', 'eye-handed', ['turned', 'mirrored', 'flipped', 'wide']]]) {
    const parts = run('eye', reference);
    lines.push(`control ${what}: ${show(parts)}`);
    for (const name of miss) if (parts[name].mean < MISSED) wrong.push(`Control ${what}: ${name} is only ${parts[name].mean.toFixed(2)} codes off`);
    if (parts.painted.mean > MEAN) wrong.push(`Control ${what}: the painted eye changed`);
  }
  assert(!wrong.length, [...lines, ...wrong].join('\n'));
  return lines;
}

export function checkEyes(dir) {
  const png = (path) => { const { width, height, data } = PNG.sync.read(readFileSync(path)); return { width, height, rgb: Buffer.from(Array.from({ length: width * height * 3 }, (_, i) => data[Math.floor(i / 3) * 4 + (i % 3)])) }; };
  const ppm = (path) => { const b = readFileSync(path), head = /^P6\s+(\d+)\s+(\d+)\s+255\s/.exec(b.subarray(0, 64).toString('latin1')); return { width: +head[1], height: +head[2], rgb: b.subarray(head[0].length) }; };
  console.log(eyes((name) => png(join(dir, `${name}.png`)), (name) => ppm(join(dir, `${name}.ppm`)), dir, dir).join('\n'));
  console.log('eyes: passed');
}
