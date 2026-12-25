// How much a renderer of the dense comparison changes its picture to be fast:
//   node dense-compare.mjs <folder> <name> <name of the same renderer with every triangle> [folder of the second]
//   node dense-compare.mjs out/scan clusters full
//   node dense-compare.mjs out/scan unreal unreal-every
//   node dense-compare.mjs out/scan-film unreal-film unreal-every-film
// Prints the share of blocks of 8 x 8 pixels whose mean differs by more than 2 of 255 in any colour. Linear light, in
// .f32 or .exr, becomes a picture as ours does, with the curve x / (1 + x) and then sRGB. It is first scaled until the light in the
// lower half of all its pictures is that of full-*.png. Another curve or scale would show or hide differences.
// Of a film, 60 frames of each path, it also prints the largest change of a block from one frame to the next that the
// second renderer does not make, and the share of blocks where that is more than 4.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import { readSky } from 'raysynapse-readers';

const [, , folder, name, reference, other = folder] = process.argv;
if (!reference) throw Error('Usage: node dense-compare.mjs <folder> <name> <reference name> [folder of the reference]');
const { width, height } = JSON.parse(readFileSync(join(resolve(folder), 'scene.json'), 'utf8')), size = 3 * width * height, B = 8;
const linear = (c) => { const x = c / 255; return x <= .04045 ? x / 12.92 : ((x + .055) / 1.055) ** 2.4; };
const unbent = (c) => { const y = linear(c); return y / Math.max(1 - y, 1e-3); };
const code = (x) => { const y = x > 0 ? x / (1 + x) : 0; return 255 * (y <= .0031308 ? 12.92 * y : 1.055 * y ** (1 / 2.4) - .055); };
const png = (file) => { const { data } = PNG.sync.read(readFileSync(file)); return Float32Array.from({ length: size }, (_, i) => data[Math.floor(i / 3) * 4 + (i % 3)]); };
// Linear light. Unreal writes a film in half the size, as .exr.
const light = async (file) => {
  if (!existsSync(`${file}.f32`)) return (await readSky(readFileSync(`${file}.exr`))).data;
  const b = readFileSync(`${file}.f32`);
  return new Float32Array(b.buffer.slice(b.byteOffset, b.byteOffset + 4 * size));
};
const lower = (list, of = (x) => x) => { let sum = 0; for (let i = size / 2; i < size; ++i) sum += of(list[i]); return sum / (size / 2); };
const ends = ['.png', '.exr'], there = (from, which) => ends.some((e) => existsSync(join(resolve(from), which + e)));
const shots = readdirSync(resolve(folder)).filter((f) => f.startsWith(`${name}-`) && ends.includes(f.slice(-4))).map((f) => f.slice(name.length + 1, -4)).filter((s) => /^\w+-\d+$/.test(s) && there(other, `${reference}-${s}`));
if (!shots.length) throw Error(`No pictures ${name}-* and ${reference}-* of the same places.`);
const raw = ['.f32', '.exr'].some((e) => existsSync(join(resolve(folder), `${name}-${shots[0]}${e}`))), film = shots.some((s) => s.endsWith('-1'));
let scale = 1;
if (raw) {
  let ours = 0, theirs = 0;
  for (const s of film ? shots.filter((s) => s.endsWith('0')) : shots) {
    ours += lower(png(join(resolve(folder), `full-${s}.png`)), unbent);
    theirs += lower(await light(join(resolve(other), `${reference}-${s}`)));
  }
  scale = ours / theirs;
}
const read = async (from, which) => (raw ? (await light(join(resolve(from), which))).map((x) => code(x * scale)) : png(join(resolve(from), `${which}.png`)));
const blocks = (list) => {
  const wide = Math.floor(width / B), high = Math.floor(height / B), out = new Float64Array(3 * wide * high);
  for (let y = 0; y < high * B; ++y) for (let x = 0; x < wide * B; ++x) for (let k = 0; k < 3; ++k) out[3 * (Math.floor(y / B) * wide + Math.floor(x / B)) + k] += list[3 * (y * width + x) + k] / (B * B);
  return out;
};
const both = async (s) => [blocks(await read(other, `${reference}-${s}`)), blocks(await read(folder, `${name}-${s}`))];
const about = `${name} against ${reference}${raw ? `, light times ${scale.toFixed(3)}` : ''}`;
if (film) {
  console.log(`${about}: largest change from one frame to the next that only the first makes, blocks where it is more than 4 and 2, blocks that differ`);
  for (const shot of new Set(shots.map((s) => s.split('-')[0]))) {
    let last = null, most = 0, where = '', four = 0, two = 0, apart = 0, all = 0, frames = 0;
    for (; there(folder, `${name}-${shot}-${frames}`) && there(other, `${reference}-${shot}-${frames}`); ++frames) {
      const [a, b] = await both(`${shot}-${frames}`);
      for (let i = 0; i < a.length; i += 3) {
        let step = 0, off = 0;
        for (let k = i; k < i + 3; ++k) {
          off = Math.max(off, Math.abs(b[k] - a[k]));
          if (last) step = Math.max(step, Math.abs(b[k] - last[1][k] - a[k] + last[0][k]));
        }
        ++all; apart += off > 2; four += step > 4; two += step > 2;
        if (step > most) { most = step; where = `frame ${frames}, pixel ${B * ((i / 3) % Math.floor(width / B))} ${B * Math.floor(i / 3 / Math.floor(width / B))}`; }
      }
      last = [a, b];
    }
    const share = (n, of) => `${((100 * n) / of).toFixed(3)}%`, steps = all - all / frames;
    console.log(`  ${shot.padEnd(7)} ${most.toFixed(1).padStart(5)}  ${share(four, steps)}  ${share(two, steps)}  ${share(apart, all)}  (${frames} frames, largest at ${where})`);
  }
} else {
  console.log(`${about}: changed blocks, those that are darker, mean difference, brightness`);
  for (const s of shots.sort()) {
    const [a, b] = await both(s), n = a.length / 3;
    let changed = 0, darker = 0, mean = 0, bright = 0;
    for (let i = 0; i < n; ++i) {
      const d = [0, 1, 2].map((k) => b[3 * i + k] - a[3 * i + k]), m = (d[0] + d[1] + d[2]) / 3;
      mean += m; bright += (a[3 * i] + a[3 * i + 1] + a[3 * i + 2]) / 3;
      if (Math.max(...d.map(Math.abs)) > 2) { ++changed; darker += m < 0; }
    }
    console.log(`  ${s.padEnd(12)} ${((100 * changed) / n).toFixed(2)}%  ${((100 * darker) / n).toFixed(2)}%  ${(mean / n).toFixed(3)}  ${(bright / n).toFixed(0)}`);
  }
}
