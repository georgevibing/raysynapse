// How far each renderer is from Cycles on the hair comparison.
//   node hair-compare.mjs <folder> [renderer ...]     default: every other renderer in the folder
// Prints the mean distance in codes of 255 over the width of the tress, in brackets how much of it is too
// bright (+) or too dark (-), and how many degrees the two highlights lie from their place.
import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { distance, highlights, profile, truth } from './hair-profile.mjs';

const [, , folder, ...named] = process.argv, scene = JSON.parse(readFileSync(join(folder, 'scene.json'), 'utf8'));
const { width: W, height: H, shots } = scene, files = readdirSync(folder), first = shots[0].name;
const renderers = named.length ? named : [...new Set(files.map((f) => new RegExp(`^(\\w+)-${first}\\.(?:png|f32)$`).exec(f)?.[1]).filter((n) => n && n !== 'cycles' && n !== 'cover'))];
for (const name of renderers) {
  const total = {};
  for (const { name: shot, light } of shots) {
    if (!files.some((f) => f === `${name}-${shot}.png` || f === `${name}-${shot}.f32`)) continue;
    const image = profile(folder, `${name}-${shot}`, W, H);
    if (light === 'mark') {
      const { seen, cover } = truth(folder, shot, W, H), right = highlights(scene, folder, shot, seen, cover), here = highlights(scene, folder, shot, image, cover);
      console.log(`${shot}, ${name}: highlights at ${here.map((v) => v.toFixed(1)).join(' and ')} degrees, ${here.map((v, k) => (v - right[k]).toFixed(1)).join(' and ')} from the reference`);
      continue;
    }
    const { off, lean } = distance(scene, folder, shot, image);
    (total[light] ??= []).push(off);
    console.log(`${shot}, ${name}: ${off.toFixed(2)} (${lean < 0 ? '' : '+'}${lean.toFixed(1)})`);
  }
  const mean = (list) => list.reduce((a, b) => a + b, 0) / list.length;
  console.log(`${name}: ${Object.entries(total).map(([light, off]) => `${light} ${mean(off).toFixed(2)}`).join(', ')}, all ${mean(Object.values(total).flat()).toFixed(2)}`);
}
