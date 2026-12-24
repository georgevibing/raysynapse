// Draw the motion comparison with an installed Unreal Engine 5.9:
//   node motion-unreal.mjs <Unreal folder> <folder of motion-scene.mjs> [unreal | unreal-cascades | unreal-dither | unreal-cost]
// Writes the pictures into <folder>/<name>, each after the tone curve that both renderers share. `unreal` has the
// settings of a new project without its bounce light and reflections: Temporal Super Resolution at full size and
// virtual shadow maps. The others change one thing: older shadow maps, or hair cut out by a dither that moves.
// `unreal-cost` draws no moves. It prints what the blur of the skin takes with the face filling the view.
import { mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';
import { Worker, isMainThread, workerData } from 'node:worker_threads';
import { PNG } from 'pngjs';
import { readSky } from 'raysynapse-readers';
import { draw } from './unreal.mjs';

if (!isMainThread) {
  const { files, to } = workerData;
  for (const file of files) {
    const { width, height, data } = await readSky(readFileSync(file)), png = new PNG({ width, height, colorType: 2 });
    for (let i = 0; i < width * height; ++i) {
      for (let c = 0; c < 3; ++c) {
        const x = Math.max(0, data[i * 3 + c]), y = x / (1 + x);
        png.data[i * 4 + c] = Math.round(255 * (y <= 0.0031308 ? 12.92 * y : 1.055 * y ** (1 / 2.4) - 0.055));
      }
      png.data[i * 4 + 3] = 255;
    }
    writeFileSync(join(to, `${basename(file, '.exr')}.png`), PNG.sync.write(png, { colorType: 2, deflateLevel: 3 }));
  }
} else {
  const [, , engine, folder, name = 'unreal'] = process.argv, raw = join(resolve(folder), `${name}-raw`), to = join(resolve(folder), name);
  draw(engine, folder, {
    script: 'motion-unreal.py', name, shots: ['done'], options: { dither: name.includes('dither'), cost: name.includes('cost') }, frames: 60,
    settings: ['r.AntiAliasingMethod=4', `r.Shadow.Virtual.Enable=${name.includes('cascades') ? 0 : 1}`, 'r.Substrate=True'],
  });
  mkdirSync(to, { recursive: true });
  const files = readdirSync(raw).filter((f) => f.endsWith('.exr')).map((f) => join(raw, f)), jobs = 4;
  await Promise.all(Array.from({ length: jobs }, (_, j) => new Promise((done, fail) =>
    new Worker(new URL(import.meta.url), { workerData: { files: files.filter((_, i) => i % jobs === j), to } }).once('error', fail).once('exit', done))));
  rmSync(raw, { recursive: true }); // Written by this run. The pictures hold what the comparison needs.
  console.log(`${files.length} pictures in ${to}`);
  if (name.includes('cost')) {
    // A row of the profile ends with the time of the pass, with all it holds, and its name.
    const times = [...readFileSync(join(resolve(folder), `${name}.log`), 'utf8').matchAll(/([\d.]+) ms ┃\s*SubsurfaceScattering\(/gu)]
      .map((r) => Number(r[1])).sort((a, b) => a - b);
    if (times.length < 12) throw Error(`Only ${times.length} profiles of the skin in ${name}.log.`);
    const at = (part) => times[Math.floor(times.length * part)].toFixed(3);
    console.log(`The blur of the skin, ${times.length} pictures: median ${at(.5)} ms, middle half ${at(.25)} to ${at(.75)} ms`);
  }
}
