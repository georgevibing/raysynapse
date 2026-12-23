// Draw the eye comparison with an installed Unreal Engine 5.9 and its MetaHuman Character plugin:
//   node eye-unreal.mjs <Unreal folder> <folder of eye-scene.mjs>
// Run eye-cycles.py first. Writes unreal-<shot>.f32: MF_refractedUVs, the refraction of a MetaHuman eye,
// below Unreal's eye shading model. One picture sets the colour of the iris, so that it is as bright as
// the truth from the front. The free number of the shading model is the one nearest to the truth.
import { copyFileSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { draw } from './unreal.mjs';
import { picture } from './picture.mjs';

const [, , engine, folder] = process.argv;
const { width: W, height: H, shots } = JSON.parse(readFileSync(join(folder, 'scene.json'), 'utf8'));
const names = shots.map((s) => s.name), hollows = [0, 0.25, 0.5, 0.75, 1];
const run = (name, options) => draw(engine, folder, {
  script: 'eye-unreal.py', name, shots: options.shots.flatMap((s) => options.hollows.map((_, i) => `${s}-${i}`)), options, plugins: ['MetaHumanCharacter'],
  settings: ['r.Substrate=False', 'r.Shadow.Virtual.Enable=False', 'r.TextureStreaming=0'],
});
// The middle of the iris from the front, which every light reaches: rings between pupil and rim.
const linear = (name) => { const b = readFileSync(join(folder, `${name}.f32`)); return new Float32Array(b.buffer, b.byteOffset, W * H * 3); };
const middle = (image) => {
  const sum = [0, 0, 0];
  for (let y = 0; y < H; ++y) for (let x = 0; x < W; ++x) {
    const r = Math.hypot(x + 0.5 - W / 2, y + 0.5 - H / 2) / (H / 2 / 12.5) / 5.9;
    if (r > 0.55 && r < 0.8) for (let c = 0; c < 3; ++c) sum[c] += image[(y * W + x) * 3 + c];
  }
  return sum;
};
const truth = middle(linear('cycles-front')), gains = [];
run('gain', { shots: ['front'], hollows, gains: hollows.map(() => [1, 1, 1]) });
for (const i of hollows.keys()) gains.push(middle(linear(`gain-front-${i}`)).map((v, c) => truth[c] / v));
run('eye', { shots: names, hollows, gains });
const off = hollows.map((_, i) => names.reduce((sum, shot) => {
  const a = picture(folder, `cycles-${shot}`, W, H), b = picture(folder, `eye-${shot}-${i}`, W, H);
  return sum + a.reduce((s, v, k) => s + Math.abs(v - b[k]), 0) / a.length;
}, 0));
const best = off.indexOf(Math.min(...off));
hollows.forEach((h, i) => console.log(`iris distance ${h}: gain ${gains[i].map((g) => g.toFixed(3)).join(' ')}, off by ${(off[i] / names.length).toFixed(3)}${i === best ? ', taken' : ''}`));
for (const shot of names) copyFileSync(join(folder, `eye-${shot}-${best}.f32`), join(folder, `unreal-${shot}.f32`));
