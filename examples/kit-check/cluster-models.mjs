// The models of kit-check --clusters:
//   node cluster-models.mjs <folder> <folder for pages>
// The ring and the crown are there a second time as ring-s and crown-s, which stream from the second folder.
// A bumpy ring and a crown of loose leaves with enough triangles that the importer makes clusters by itself, and a
// ground plate without. The board has a colour, a normal and a roughness image of 1024 texels.
import { mkdirSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { importModel } from '../../engine/animation/model.mjs';
import { glb, paint } from './reference/mesh.mjs';

const folder = resolve(process.argv[2]), apart = resolve(process.argv[3]), turn = 2 * Math.PI;
const unit = (v) => { const l = Math.hypot(...v); return v.map((x) => x / l); };
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const mesh = () => ({ at: [], normal: [], uv: [], index: [] });
function patch(to, across, down, place) {
  const first = to.at.length, step = 1e-4;
  for (let j = 0; j <= down; ++j) for (let i = 0; i <= across; ++i) {
    const s = i / across, t = j / down, slope = (a, b) => a.map((x, k) => x - b[k]);
    to.at.push(place(s, t)); to.uv.push([s, t]);
    to.normal.push(unit(cross(slope(place(s + step, t), place(s - step, t)), slope(place(s, t + step), place(s, t - step)))));
  }
  for (let j = 0; j < down; ++j) for (let i = 0; i < across; ++i) {
    const a = first + j * (across + 1) + i, b = a + across + 1;
    to.index.push(a, a + 1, b + 1, a, b + 1, b);
  }
  return to;
}
const ring = patch(mesh(), 320, 96, (s, t) => {
  const a = turn * s, b = turn * t, r = .34 + .02 * Math.sin(24 * a) * Math.cos(5 * b) + .006 * Math.sin(70 * a + 9 * b);
  return [(1 + r * Math.cos(b)) * Math.cos(a), r * Math.sin(b), (1 + r * Math.cos(b)) * Math.sin(a)];
});
const crown = mesh();
for (let i = 0; i < 1500; ++i) { // Each leaf grows out of a ball and folds along its middle.
  const y = 1 - (2 * i + 1) / 1500, a = 2.39996 * i, r = Math.sqrt(1 - y * y), way = [r * Math.cos(a), y, r * Math.sin(a)], lean = unit([Math.cos(7 * i), .4 + Math.sin(5 * i), Math.sin(3 * i)]);
  const side = unit(cross(way, lean)), up = cross(side, way), foot = .75 + .2 * Math.sin(11 * i);
  patch(crown, 2, 3, (s, t) => way.map((w, k) => w * (foot + .3 * t) + side[k] * .07 * (2 * s - 1) * Math.max(.12, Math.sin(Math.PI * t)) + up[k] * .03 * Math.abs(2 * s - 1) + (k === 1 ? 1.1 : 0)));
}
const plate = patch(mesh(), 4, 4, (s, t) => [12 * s - 6, 0, 6 - 12 * t]), board = patch(mesh(), 4, 4, (s, t) => [2 * s - 1, 2 * t, 0]);
for (const made of [folder, apart]) mkdirSync(made, { recursive: true });
await Promise.all(Object.entries({ ring, crown, plate, board }).map(async ([name, made]) => {
  const source = join(folder, `${name}.glb`);
  writeFileSync(source, glb(made, name === 'board' ? paint(1024, 1, [.45, .3, .2]) : null));
  await importModel(source, join(folder, `${name}.pack`));
  if (name !== 'plate') {
    await importModel(source, join(folder, `${name}-s.pack`), { stream: true });
    renameSync(join(folder, `${name}-s.pages`), join(apart, `${name}.pages`));
  }
  rmSync(source);
}));
