// Draw and time the dense comparison with an installed Unreal Engine 5.9:
//   node dense-unreal.mjs <Unreal folder> <folder of dense-scene.mjs> [unreal | unreal-rays | unreal-lods | unreal-full | unreal-lods-full | unreal-every][-film]
// `unreal` has the settings of a new project: Nanite and virtual shadow maps. `unreal-lods` has neither, and
// switches detail levels that Unreal makes, with sun cascades. Both leave out what ours leaves out: bounce
// light, reflections and ambient occlusion. `unreal-full` asks Nanite for the finest detail it gives, which is not every
// triangle of `scan`. `unreal-every` draws all of them without Nanite, with the same shadows. `unreal-rays` traces
// the shadows of the sun and of lamps, against what Nanite makes for rays, and needs a card that can.
// With -film, as in unreal-film, it only writes the first 60 frames of each path, <name>-<shot>-<frame>.exr.
// Otherwise it writes <name>-<shot>-<frame>.png, the same as linear light in .f32 for dense-compare.mjs, and the profile into <name>.log.
// A folder that holds <name>-done.f32 already is only read again.
import { existsSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { exit } from 'node:process';
import { draw } from './unreal.mjs';

const [, , engine, folder, name = 'unreal'] = process.argv, film = name.endsWith('-film');
const kind = film ? name.slice(0, -5) : name, nanite = !kind.includes('lods'), full = kind.endsWith('full'), every = kind.endsWith('every'), rays = kind.endsWith('rays');
if (!existsSync(join(resolve(folder), `${name}-done.f32`))) draw(engine, folder, {
  script: 'dense-unreal.py', name, shots: ['done'], options: { nanite, full, every, rays, film }, frames: 60,
  settings: ['r.AntiAliasingMethod=4', `r.Nanite.ProjectEnabled=${nanite}`, ...(full ? ['r.Nanite.MaxPixelsPerEdge=0.05'] : []), `r.Shadow.Virtual.Enable=${nanite ? 1 : 0}`, 'r.Substrate=True', ...(rays ? ['r.RayTracing=True', 'r.SkinCache.CompileShaders=True', 'r.RayTracing.Shadows=1', 'r.RayTracing.Nanite.Mode=1'] : [])],
});
if (film) exit();

// Every sample profiles a few pictures. A row of the profile ends with the time of the pass with all it holds,
// and its name, where three spaces are one level. The passes stand below "Scene" on the graphics queue.
const log = readFileSync(join(resolve(folder), `${name}.log`), 'utf8').split(/\r?\n/), shots = {};
let shot = '', level = 0, inside = Infinity, queue = false, picture = null, traced = false;
for (const line of log) {
  const sample = /DENSE sample (\w+)/.exec(line);
  if (sample) { shot = sample[1]; shots[shot] ??= []; queue = false; continue; }
  if (line.includes('Graphics Pipe') || line.includes('Compute Pipe')) queue = false;
  const row = /([\d.]+) ms ┃([^┃│]*)┃?\s*$/u.exec(line);
  if (!shot || !row) continue;
  const label = row[2].trim(), at = (row[2].length - row[2].trimStart().length - 1) / 3, time = Number(row[1]);
  if (label === '<root>') queue = false;
  if (label === 'WorldTick') queue = true; // Only the graphics queue has it.
  if (label === 'SceneRender' && queue) shots[shot].push(picture = { all: time, shadows: 0, scene: 0, resolve: 0 });
  if (label === 'Scene') { level = at + 1; inside = Infinity; continue; }
  if (!picture || !queue || at < level) continue;
  traced ||= label.startsWith('RayTracedShadow');
  if (at === level) picture[label === 'PostProcessing' ? 'resolve' : 'scene'] += time;
  // Shadows are filtered and traced inside the passes of the lights as well. Each pass counts once, with all it holds.
  if (at <= inside) inside = Infinity;
  if (inside === Infinity && /Shadow|RayTrac|Denois/.test(label)) { inside = at; picture.shadows += time; picture.scene -= time; }
}
if (rays && !traced) throw Error('Unreal traced no shadows. Look for RayTracedShadow in ' + name + '.log.');
console.log(`${name}, graphics card, median and highest of the pictures, ms: shadows, scene, resolve, all`);
for (const [which, pictures] of Object.entries(shots)) {
  if (pictures.length < 12) throw Error(`Only ${pictures.length} profiles of ${which} in ${name}.log.`);
  const at = (key) => { const t = pictures.map((p) => p[key]).sort((a, b) => a - b); return `${t[t.length >> 1].toFixed(2)} ${t.at(-1).toFixed(2)}`; };
  console.log(`  ${which.padEnd(7)}  ${['shadows', 'scene', 'resolve', 'all'].map(at).join('  ')}  (${pictures.length} pictures)`);
}
