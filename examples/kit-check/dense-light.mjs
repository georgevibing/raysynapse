// SPDX-License-Identifier: MIT
// check.mjs --dense-light: probe light among detailed models by kit-check --dense-light (dense-light.hpp), against
// the same places built of plain boxes. The numbers are the brightness of green at each pixel in the scene's units,
// from Measurement::exposed. Limits chosen before the first run:
//  - behind a wall of detailed models a room stays as dark as behind a box, below a thousandth of the lit one;
//  - the lit room keeps within 10% of its brightness with boxes, wherever the simpler versions come from;
//  - without any the walls do not fit. The lamp then goes out and says so, and no light comes through;
//  - with Quality::diffuseDraws at 1024 a wall of 480 bricks stops the light, and the floor 18 m below the camera
//    gets the light of its lamp, both within 10% of plain boxes. With 128 both must report what they leave out, and
//    the floor stays dark, or the shot shows nothing;
//  - with DrawStyle::bounces off a wall lets the light through and is lit like before, and a lamp gives none, with
//    probes, the surface grid and DXR. Small things without it leave their places to the others: 512 draws are then
//    enough, and the light stays within 1%;
//  - traced contact shadows leave no black spots where a simpler mesh lies in front of the detailed one.
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

export function checkDenseLight(dir) {
  const { shots, limited, traced } = JSON.parse(readFileSync(join(dir, 'denselight.json'), 'utf8'));
  const word = new DataView(new ArrayBuffer(4)), seen = new Map();
  const value = (data, i) => {
    word.setUint32(0, ((data[i] << 24) | (data[i + 1] << 16) | (data[i + 2] << 8)) >>> 0);
    return word.getFloat32(0);
  };
  // The share of the picture below a tenth of its median.
  const black = (name) => {
    const { data } = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
    const all = new Float32Array(data.length / 4);
    for (let i = 0; i < all.length; ++i) all[i] = value(data, 4 * i);
    const middle = all.toSorted()[all.length >> 1];
    return all.filter((v) => v < middle / 10).length / all.length;
  };
  // The mean without the lamp itself. With `wall` of the middle of the picture, where the wall between the rooms is.
  const light = (name, wall = false) => {
    const key = `${name} ${wall}`;
    if (!seen.has(key)) {
      const { data, width, height } = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
      let sum = 0, count = 0;
      for (let i = 0; i < data.length; i += 4) {
        const x = (i / 4) % width / width, y = Math.floor(i / 4 / width) / height;
        if (wall && !(x > .25 && x < .55 && y > .25 && y < .65)) continue;
        const v = value(data, i);
        if (v < 16) sum += v, ++count;
      }
      seen.set(key, sum / count);
    }
    return seen.get(key);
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
  for (const [kind, all] of [['', 'levels'], ['shared-', 'shared-all'], ['enhanced-', 'enhanced-all']]) {
    const before = `rooms-${all}`, open = `rooms-${kind}open`, out = `rooms-${kind}out`;
    print(`${before}-dark`), print(`${open}-dark`), print(`${open}-lit`, `${before}-lit`), print(`${out}-lit`, `${before}-lit`);
    expect(light(`${before}-dark`) < light(lit) / 1000, `${before}-dark: ${light(`${before}-dark`)} comes through the wall`);
    expect(light(`${open}-dark`) > light(lit) / 20, `${open}-dark: the wall still stops the light`);
    const [is, was] = [light(`${open}-lit`, true), light(`${before}-lit`, true)];
    expect(is > .6 * was, `${open}-lit: the wall itself gets ${is.toFixed(5)}, not ${was.toFixed(5)}`);
    for (const room of ['dark', 'lit']) expect(light(`${out}-${room}`) < light(lit) / 1000, `${out}-${room}: the lamp still gives ${light(`${out}-${room}`)}`);
  }
  // Contact rays start on the detailed mesh, which can lie behind its simpler version.
  for (const name of ['rooms-contact', 'rooms-contact-clusters']) {
    const share = black(`${name}-lit`);
    console.log(`${`${name}-lit`.padEnd(28)} ${(100 * share).toFixed(3)}% black`);
    near(`${name}-lit`, 'rooms-contact-boxes-lit', .1);
    expect(share < .002, `${name}-lit: ${(100 * share).toFixed(2)}% of the lit room is black`);
  }
  print('bricks-512-lit', 'bricks-1024-lit'), print('bricks-512-quiet-lit', 'bricks-1024-lit');
  expect(limited['bricks-512-lit'] && !limited['bricks-512-quiet-lit'], 'bricks-512: only without the small things may everything fit');
  near('bricks-512-quiet-lit', 'bricks-1024-lit', .01);
  console.log(`DXR drew ${traced.length} shots`);
  if (failures.length) throw Error(failures.join('\n'));
  console.log(`Dense light: ${shots.length} shots pass`);
}
