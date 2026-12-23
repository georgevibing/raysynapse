// The hair comparison, described once for every renderer: two tresses as thick as a thumb, one with its
// strands along it and one with its strands around it, two colours and four lights.
//   node hair-scene.mjs <new folder>
// Writes scene.json, along.glb, around.glb and the same as .mesh with scene.txt for kit-check --hair-scene.
// A game draws the outside of a tress. Its texture runs along the strands with V, as on hair cards. The
// renderer that traces light grows the strands themselves, evenly through the whole tress.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { glb, plain } from './mesh.mjs';

const unit = (v) => { const l = Math.hypot(...v); return v.map((x) => x / l); };
// Metres. Straight light falls to 1/e on `reach` of hair, so 1 / (2 strand reach) strands cross a square metre.
export const tress = { radius: 0.02, length: 0.1, strand: 35e-6, reach: 0.004 };
function shell(around, across = 256) {
  const m = { at: [], normal: [], uv: [], index: [] }, { radius, length } = tress, rows = 32;
  for (let y = 0; y <= rows; ++y)
    for (let x = 0; x <= across; ++x) {
      const turn = x / across, a = 2 * Math.PI * turn, n = [Math.sin(a), 0, Math.cos(a)], up = y / rows;
      m.at.push([radius * n[0], (up - 0.5) * length, radius * n[2]]); m.normal.push(n);
      // glTF counts V down.
      m.uv.push(around ? [up, turn] : [turn, 1 - up]);
      if (y < rows && x < across) { const i = y * (across + 1) + x, j = i + across + 1; m.index.push(i, i + 1, j, i + 1, j + 1, j); }
    }
  return m;
}
const eye = [0, 0, 0.5], fov = 2 * Math.atan(0.0225 / 0.5), colours = { brown: [0.12, 0.055, 0.025], blonde: [0.62, 0.42, 0.2] };
const lights = { front: [-0.35, 0.3, 1], side: [-1, 0.25, 0.2], behind: [0.4, 0.3, -1], even: null };
const shots = [];
for (const strands of ['along', 'around'])
  for (const [hair, colour] of Object.entries(colours))
    for (const [light, sun] of Object.entries(lights))
      shots.push({ name: `${strands}-${hair}-${light}`, strands, colour, light, sun: sun ? unit(sun) : [0, 1, 0], irradiance: sun ? 6 : 0, even: sun ? 0 : 1, roughness: 0.3 });
// Where the highlights lie. No blue gets through this hair, so blue shows the first highlight alone and
// red less blue shows what went through a strand.
for (const degrees of [0, 30, 60]) {
  const a = (degrees * Math.PI) / 180;
  shots.push({ name: `mark-${degrees}`, strands: 'around', colour: [0.4, 0.4, 1e-6], light: 'mark', sun: [-Math.sin(a), 0, Math.cos(a)], irradiance: 6, even: 0, roughness: 0.2 });
}
export const scene = { width: 480, height: 480, tress, tresses: 6, eye, target: [0, 0, 0], fov, across: 0.3, tilt: (2 * Math.PI) / 180, ior: 1.55, shots };

const folder = process.argv[2];
if (!folder) throw new Error('node hair-scene.mjs <new folder>');
mkdirSync(folder, { recursive: true });
writeFileSync(join(folder, 'scene.json'), JSON.stringify(scene, null, 1));
for (const name of ['along', 'around']) {
  const mesh = shell(name === 'around');
  writeFileSync(join(folder, `${name}.glb`), glb(mesh));
  writeFileSync(join(folder, `${name}.mesh`), plain(mesh));
}
writeFileSync(join(folder, 'scene.txt'), [
  `${scene.width} ${scene.height} ${shots.length} ${tress.reach} ${scene.across} ${scene.tilt} ${scene.ior}`, `${eye.join(' ')} ${scene.target.join(' ')} ${fov}`,
  ...shots.map((s) => [s.name, s.strands, ...s.colour, s.roughness, ...s.sun, s.irradiance, s.even].join(' '))].join('\n') + '\n');
