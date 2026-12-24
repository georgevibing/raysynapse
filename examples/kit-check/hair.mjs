// SPDX-License-Identifier: MIT
// Hair against the CPU references of kit-check --lobes (lobe-hair.hpp). Limits frozen before the first run:
// every ball, and the card that came later, within MEAN codes on average, in every step. docs/engineering/character-shading.md sets it.
// Without lobes hair is the brushed surface that a game could set by hand, value for value, and
// Effects::disableLobes draws it within SAME codes.
// Controls that must miss by MISSED codes on average: light from behind that hair does not weaken, strands
// a quarter turn away and hair that ignores its occlusion map. The smooth ball matches all of them.
// Past the outline of a head one sees the inner side of the hair. The sky and a lamp still reach it from outside,
// so it is within EDGE codes of the outer side below the same sky, and it keeps half of the lamp's light.
// The control has its normals turned over and stays dark.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const MEAN = 3, MISSED = 4, SAME = 1, EDGE = 4;
const STEPS = {
  hair: ['hair', 'hair-4x', 'hair-pages', 'hair-cascades', 'hair-spot', 'hair-filtered', 'hair-late'],
  'hair-behind': ['hair-behind', 'hair-behind-pages', 'hair-behind-spot'],
  'hair-guess': ['hair-lamp'], 'hair-point': ['hair-point'], 'hair-even': ['hair-even'],
};

function measure(image, reference, mask, names) {
  const errors = names.map(() => []);
  for (let i = 0; i < mask.width * mask.height; ++i)
    if (mask.rgb[i * 3]) for (let c = i * 3; c < i * 3 + 3; ++c) errors[mask.rgb[i * 3] - 1].push(Math.abs(image.rgb[c] - reference.rgb[c]));
  return Object.fromEntries(names.flatMap((name, i) => {
    const e = errors[i].sort((a, b) => a - b);
    if (!e.length && name === 'smooth') return []; // The highlight of an environment is another check's matter.
    assert(e.length > 30000, `${name} is missing from the mask`);
    return [[name, { mean: e.reduce((a, b) => a + b, 0) / e.length, tail: e[Math.floor(e.length * 0.99)] }]];
  }));
}

export function hair(read, ref, dir, references) {
  const lines = [], wrong = [], names = JSON.parse(readFileSync(join(references, 'hair-names.json'), 'utf8')), hairy = names.filter((n) => n !== 'smooth');
  const show = (parts) => Object.entries(parts).map(([name, p]) => `${name} ${p.mean.toFixed(2)} (${p.tail})`).join(', ');
  for (const [reference, steps] of Object.entries(STEPS))
    for (const step of steps) {
      const parts = measure(read(step), ref(reference), ref(`${reference}.mask`), names);
      lines.push(`${step}: ${show(parts)}`);
      for (const [name, { mean }] of Object.entries(parts)) if (mean > MEAN) wrong.push(`${step}: ${name} is ${mean.toFixed(2)} codes from the CPU reference`);
    }
  const mask = ref('hair.mask'), off = read('hair-off');
  for (const [step, most] of [['hair-brushed', 0], ['hair-disabled', SAME]]) {
    const parts = measure(read(step), off, mask, names);
    lines.push(`${step} against hair-off: ${show(parts)}`);
    for (const [name, { mean }] of Object.entries(parts)) if (mean > most) wrong.push(`${step}: ${name} is ${mean.toFixed(2)} codes from a pipeline without lobes`);
  }
  for (const [what, step, reference, miss] of [
    ['light that hair does not weaken', 'hair-behind', ref('hair-thin'), hairy.filter((n) => n !== 'card')], ['strands a quarter turn away', 'hair', ref('hair-across'), hairy],
    ['no occlusion map', 'hair', ref('hair-open'), ['mapped']], ['no hair', 'hair', off, hairy],
  ]) {
    const parts = measure(read(step), reference, step === 'hair' ? mask : ref('hair-behind.mask'), names);
    lines.push(`control with ${what}: ${show(parts)}`);
    for (const name of miss) if (parts[name].mean < MISSED) wrong.push(`Control with ${what}: ${name} is only ${parts[name].mean.toFixed(2)} codes off`);
    if (parts.smooth.mean > MEAN) wrong.push(`Control with ${what}: the smooth ball changed`);
  }
  // Colour of a card in its middle. They hang 0.36 m apart, 4 m away, 0.29 rad from top to bottom.
  const light = (image, card) => {
    const row = Math.round(image.height * (.5 - (.36 - .36 * card) / 4 / Math.tan(.145) / 2)), sum = [0, 0, 0];
    let count = 0;
    for (let y = row - 6; y <= row + 6; ++y) for (let x = Math.round(image.width * .4); x < image.width * .6; ++x, ++count)
      for (let c = 0; c < 3; ++c) sum[c] += image.rgb[(y * image.width + x) * 3 + c];
    return sum.map((v) => v / count);
  };
  for (const step of ['hair-outline', 'hair-outline-lamp']) {
    const [outer, inner, turned] = [0, 1, 2].map((card) => light(read(step), card));
    lines.push(`${step}: outer side ${outer.map((v) => v.toFixed(1))}, inner side ${inner.map((v) => v.toFixed(1))}, turned over ${turned.map((v) => v.toFixed(1))}`);
    if (step === 'hair-outline' && inner.some((v, c) => Math.abs(v - outer[c]) > EDGE)) wrong.push(`${step}: the hair changes where its other side begins to show`);
    if (inner[0] < outer[0] * .5) wrong.push(`${step}: the inner side of the hair is dark`);
    if (turned[0] > outer[0] * .5) wrong.push(`${step}: the control is as bright as hair below the light`);
  }
  assert(!wrong.length, [...lines, ...wrong].join('\n'));
  return lines;
}

export function checkHair(dir) {
  const png = (path) => { const { width, height, data } = PNG.sync.read(readFileSync(path)); return { width, height, rgb: Buffer.from(Array.from({ length: width * height * 3 }, (_, i) => data[Math.floor(i / 3) * 4 + (i % 3)])) }; };
  const ppm = (path) => { const b = readFileSync(path), head = /^P6\s+(\d+)\s+(\d+)\s+255\s/.exec(b.subarray(0, 64).toString('latin1')); return { width: +head[1], height: +head[2], rgb: b.subarray(head[0].length) }; };
  console.log(hair((name) => png(join(dir, `${name}.png`)), (name) => ppm(join(dir, `${name}.ppm`)), dir, dir).join('\n'));
  console.log('hair: passed');
}
