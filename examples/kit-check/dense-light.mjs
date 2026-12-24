// SPDX-License-Identifier: MIT
// check.mjs --dense-light: probe light among detailed models by kit-check --dense-light (dense-light.hpp), against
// the same places built of plain boxes. The numbers are the brightness of green at each pixel in the scene's units,
// from Measurement::exposed. Limits chosen before the first run:
//  - behind a wall of detailed models a room stays as dark as behind a box, below a thousandth of the lit one;
//  - the lit room keeps within 10% of its brightness with boxes, wherever the simpler versions come from;
//  - without any the walls do not fit. The lamp then goes out and says so, and no light comes through;
//  - with Quality::diffuseDraws at 1024 a wall of 480 bricks stops the light, and the floor 18 m below the camera
//    gets the light of its lamp, both within 10% of plain boxes. With 128 both must report what they leave out, and
//    the floor stays dark, or the shot shows nothing.
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

export function checkDenseLight(dir) {
  const { shots, limited } = JSON.parse(readFileSync(join(dir, 'denselight.json'), 'utf8'));
  const word = new DataView(new ArrayBuffer(4)), seen = new Map();
  // The mean without the lamp itself.
  const light = (name) => {
    if (!seen.has(name)) {
      const { data } = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
      let sum = 0, count = 0;
      for (let i = 0; i < data.length; i += 4) {
        word.setUint32(0, ((data[i] << 24) | (data[i + 1] << 16) | (data[i + 2] << 8)) >>> 0);
        const v = word.getFloat32(0);
        if (v < 16) sum += v, ++count;
      }
      seen.set(name, sum / count);
    }
    return seen.get(name);
  };
  const failures = [];
  const expect = (ok, text) => { if (!ok) failures.push(text); };
  const print = (name, truth) => console.log(`${name.padEnd(28)} ${light(name).toFixed(5)}${truth ? ` of ${light(truth).toFixed(5)}` : ''}${limited[name] ? ', limited' : ''}`);
  const near = (name, truth, by) => expect(Math.abs(light(name) / light(truth) - 1) <= by,
    `${name}: ${light(name).toFixed(5)}, not within ${100 * by}% of ${light(truth).toFixed(5)} with ${truth}`);

  const lit = 'rooms-boxes-lit';
  expect(light(lit) > .5, `${lit}: ${light(lit)} is no lit room`);
  for (const name of ['levels', 'style', 'clusters', 'mirrored', 'mirrored-clusters'].map((n) => `rooms-${n}`)) {
    print(`${name}-dark`), print(`${name}-lit`, lit);
    expect(light(`${name}-dark`) < light(lit) / 1000, `${name}-dark: ${light(`${name}-dark`)} comes through the wall`);
    near(`${name}-lit`, lit, .1);
    expect(!limited[`${name}-dark`] && !limited[`${name}-lit`], `${name}: diffuseLimited() though everything fits`);
  }
  print('rooms-full-dark');
  expect(light('rooms-full-dark') < light(lit) / 1000, `rooms-full-dark: ${light('rooms-full-dark')} comes through the wall`);
  expect(limited['rooms-full-dark'], 'rooms-full-dark: diffuseLimited() must tell of the missing walls');
  for (const draws of [128, 1024]) {
    const name = `bricks-${draws}`;
    print(`${name}-dark`), print(`${name}-lit`, 'bricks-boxes-lit'), print(`high-${draws}-dark`, 'high-boxes-dark');
    expect(light(`${name}-dark`) < light(lit) / 1000, `${name}-dark: ${light(`${name}-dark`)} comes through the bricks`);
    for (const shot of [`${name}-dark`, `high-${draws}-dark`]) expect(limited[shot] === (draws === 128), `${shot}: diffuseLimited() is ${limited[shot]}`);
  }
  expect(light('high-boxes-dark') > .01, 'high-boxes-dark: no light on the floor');
  near('bricks-1024-lit', 'bricks-boxes-lit', .1);
  near('high-1024-dark', 'high-boxes-dark', .1);
  expect(light('high-128-dark') < light('high-boxes-dark') / 10, 'high-128-dark: 128 draws are enough, so the floor proves nothing');
  if (failures.length) throw Error(failures.join('\n'));
  console.log(`Dense light: ${shots.length} shots pass`);
}
