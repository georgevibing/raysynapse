// How far each renderer is from Cycles on the skin comparison.
//   node skin-compare.mjs <folder> [renderer ...]     default: every other renderer in the folder
// Prints the mean distance over the bodies in codes of 255, and in brackets how much of it is too
// bright (+) or too dark (-). Pixels next to the outline are left out, since each renderer places its
// edge pixels differently.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { picture } from './picture.mjs';

const [, , folder, ...named] = process.argv;
const { width: W, height: H, shots } = JSON.parse(readFileSync(join(folder, 'scene.json'), 'utf8'));
const files = readdirSync(folder);
for (const { name: shot } of shots) {
  const truth = picture(folder, `cycles-${shot}`, W, H);
  const names = named.length ? named : [...new Set(files.map((f) => new RegExp(`^(\\w+)-${shot}\\.(?:png|f32)$`).exec(f)?.[1]).filter((n) => n && n !== 'cycles'))];
  // Cycles draws some light on every pixel of a body.
  const body = (x, y) => x >= 0 && y >= 0 && x < W && y < H ? Math.max(...truth.subarray((y * W + x) * 3, (y * W + x) * 3 + 3)) > 0 : true;
  const inside = [];
  for (let y = 0; y < H; ++y) for (let x = 0; x < W; ++x) {
    let all = true;
    for (let v = -2; v <= 2 && all; ++v) for (let u = -2; u <= 2 && all; ++u) all = body(x + u, y + v);
    if (all) inside.push(y * W + x);
  }
  for (const name of names) {
    if (!['png', 'f32'].some((type) => existsSync(join(folder, `${name}-${shot}.${type}`)))) continue;
    const image = picture(folder, `${name}-${shot}`, W, H);
    let off = 0, lean = 0;
    for (const i of inside) for (let c = 0; c < 3; ++c) { const e = image[i * 3 + c] - truth[i * 3 + c]; off += Math.abs(e); lean += e; }
    const n = 3 * inside.length;
    console.log(`${shot}, ${name}: ${(off / n).toFixed(2)} (${lean < 0 ? '' : '+'}${(lean / n).toFixed(1)})`);
  }
}
