// Draw the hair comparison with an installed Unreal Engine 5.9:
//   node hair-unreal.mjs <Unreal folder> <folder of hair-scene.mjs>
// Run hair-cycles.py first. Writes unreal-<shot>.f32: Unreal's hair shading model on the same mesh, with the
// one number of its scattered light, named Scatter, that comes nearest to the truth over all pictures.
import { copyFileSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { draw } from './unreal.mjs';
import { distance, profile } from './hair-profile.mjs';

const [, , engine, folder] = process.argv;
const scene = JSON.parse(readFileSync(join(folder, 'scene.json'), 'utf8')), scatters = [0, 0.25, 0.5, 0.75, 1], names = scene.shots.map((s) => s.name);
draw(engine, folder, {
  script: 'hair-unreal.py', name: 'hair', shots: names.flatMap((s) => scatters.map((_, i) => `${s}-${i}`)), options: { scatters },
  settings: ['r.Substrate=False', 'r.Shadow.Virtual.Enable=False'],
});
const counted = scene.shots.filter((s) => s.light !== 'mark').map((s) => s.name);
const off = scatters.map((_, i) => counted.reduce((sum, shot) => sum + distance(scene, folder, shot, profile(folder, `hair-${shot}-${i}`, scene.width, scene.height)).off, 0) / counted.length);
const best = off.indexOf(Math.min(...off));
scatters.forEach((s, i) => console.log(`scatter ${s}: off by ${off[i].toFixed(2)}${i === best ? ', taken' : ''}`));
for (const shot of names) copyFileSync(join(folder, `hair-${shot}-${best}.f32`), join(folder, `unreal-${shot}.f32`));
