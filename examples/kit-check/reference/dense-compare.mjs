// How much a renderer of the dense comparison changes its picture to be fast:
//   node dense-compare.mjs <folder> <name> <name of the same renderer with every triangle> [folder of the second]
//   node dense-compare.mjs out/scan clusters full
//   node dense-compare.mjs out/scan unreal unreal-every
// Prints the share of blocks of 8 x 8 pixels whose mean differs by more than 2 of 255 in any colour. Linear light, in
// .f32, becomes a picture as ours does, sRGB without a tone curve. It is first scaled until the lower half of all its
// pictures is as bright as that of full-*.png. A picture closer to white or black would hide differences.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';

const [, , folder, name, reference, other = folder] = process.argv;
if (!reference) throw Error('Usage: node dense-compare.mjs <folder> <name> <reference name> [folder of the reference]');
const { width, height } = JSON.parse(readFileSync(join(resolve(folder), 'scene.json'), 'utf8')), size = 3 * width * height, B = 8;
const linear = (c) => { const x = c / 255; return x <= .04045 ? x / 12.92 : ((x + .055) / 1.055) ** 2.4; };
const code = (x) => { const y = Math.min(1, Math.max(0, x)); return 255 * (y <= .0031308 ? 12.92 * y : 1.055 * y ** (1 / 2.4) - .055); };
const png = (file) => { const { data } = PNG.sync.read(readFileSync(file)); return Float32Array.from({ length: size }, (_, i) => data[Math.floor(i / 3) * 4 + (i % 3)]); };
const light = (file) => { const b = readFileSync(file); return new Float32Array(b.buffer.slice(b.byteOffset, b.byteOffset + 4 * size)); };
const lower = (list, of = (x) => x) => { let sum = 0; for (let i = size / 2; i < size; ++i) sum += of(list[i]); return sum / (size / 2); };
const shots = readdirSync(resolve(folder)).filter((f) => f.startsWith(`${name}-`) && f.endsWith('.png')).map((f) => f.slice(name.length + 1, -4)).filter((s) => /^\w+-\d+$/.test(s) && existsSync(join(resolve(other), `${reference}-${s}.png`)));
if (!shots.length) throw Error(`No pictures ${name}-* and ${reference}-* of the same places.`);
const raw = existsSync(join(resolve(folder), `${name}-${shots[0]}.f32`));
let scale = 1;
if (raw) {
  const mean = (list) => list.reduce((a, b) => a + b, 0) / list.length;
  scale = mean(shots.map((s) => lower(png(join(resolve(folder), `full-${s}.png`)), linear))) / mean(shots.map((s) => lower(light(join(resolve(other), `${reference}-${s}.f32`)))));
}
const read = (from, which) => (raw ? light(join(resolve(from), `${which}.f32`)).map((x) => code(x * scale)) : png(join(resolve(from), `${which}.png`)));
const blocks = (list) => {
  const wide = Math.floor(width / B), high = Math.floor(height / B), out = new Float64Array(3 * wide * high);
  for (let y = 0; y < high * B; ++y) for (let x = 0; x < wide * B; ++x) for (let k = 0; k < 3; ++k) out[3 * (Math.floor(y / B) * wide + Math.floor(x / B)) + k] += list[3 * (y * width + x) + k] / (B * B);
  return out;
};
console.log(`${name} against ${reference}${raw ? `, light times ${scale.toFixed(3)}` : ''}: changed blocks, those that are darker, mean difference, brightness`);
for (const s of shots.sort()) {
  const a = blocks(read(other, `${reference}-${s}`)), b = blocks(read(folder, `${name}-${s}`)), n = a.length / 3;
  let changed = 0, darker = 0, mean = 0, bright = 0;
  for (let i = 0; i < n; ++i) {
    const d = [0, 1, 2].map((k) => b[3 * i + k] - a[3 * i + k]), m = (d[0] + d[1] + d[2]) / 3;
    mean += m; bright += (a[3 * i] + a[3 * i + 1] + a[3 * i + 2]) / 3;
    if (Math.max(...d.map(Math.abs)) > 2) { ++changed; darker += m < 0; }
  }
  console.log(`  ${s.padEnd(12)} ${((100 * changed) / n).toFixed(2)}%  ${((100 * darker) / n).toFixed(2)}%  ${(mean / n).toFixed(3)}  ${(bright / n).toFixed(0)}`);
}
