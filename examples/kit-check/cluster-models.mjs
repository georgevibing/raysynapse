// The models of kit-check --clusters and --dense-light:
//   node cluster-models.mjs <folder> <folder for pages>
// The ring and the crown are there a second time as ring-s and crown-s, which stream from the second folder.
// A bumpy ring and a crown of loose leaves with enough triangles that the importer makes clusters by itself, and a
// ground plate without. A flat tile of a square metre is for --baked. The board has a colour, a normal and a roughness image of 1024 texels. For --dense-light a rough
// slab, 4 by 3 m and 20 cm thick with 64,000 triangles, and a knobbly ball of 16,000.
import { mkdirSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { importModel } from '../../raysynapse/animation/model.mjs';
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
// Closed: the faces are rough and flat at their edges, where the four narrow sides meet them.
const slab = mesh(), rough = (x, y) => .02 * Math.min(1, 8 * (2 - Math.abs(x)), 8 * (1.5 - Math.abs(y))) * (Math.sin(9 * x + 2 * Math.sin(5 * y)) * Math.cos(8 * y) + .5 * Math.sin(31 * x) * Math.sin(27 * y));
for (const side of [1, -1]) patch(slab, 160, 98, (s, t) => { const x = side * (4 * s - 2), y = 3 * t - 1.5; return [x, y, side * (.1 + rough(x, side * y))]; });
for (const [ux, uy, half, reach] of [[1, 0, 2, 1.5], [0, 1, 1.5, 2], [-1, 0, 2, 1.5], [0, -1, 1.5, 2]])
  patch(slab, 40, 4, (s, t) => { const along = half * (2 * s - 1), out = [uy, -ux].map((v) => v * reach); return [ux * along + out[0], uy * along + out[1], .2 * t - .1]; });
const knob = patch(mesh(), 128, 64, (s, t) => {
  const a = turn * s, b = Math.PI * (.004 + .992 * t), r = 1 + .06 * Math.sin(7 * a) * Math.sin(b) ** 2 * Math.sin(9 * b) + .02 * Math.sin(23 * a + 11 * b) * Math.sin(b) ** 2;
  return [r * Math.sin(b) * Math.cos(-a), -r * Math.cos(b), r * Math.sin(b) * Math.sin(-a)];
});
const tile = patch(mesh(), 32, 32, (s, t) => [s - .5, t - .5, 0]);
tile.uv = tile.uv.map(([u, v]) => [u, 1 - v]); // As render::plane has them.
const plate = patch(mesh(), 4, 4, (s, t) => [12 * s - 6, 0, 6 - 12 * t]), board = patch(mesh(), 4, 4, (s, t) => [2 * s - 1, 2 * t, 0]);
for (const made of [folder, apart]) mkdirSync(made, { recursive: true });
await Promise.all(Object.entries({ ring, crown, plate, board, slab, knob, tile }).map(async ([name, made]) => {
  const source = join(folder, `${name}.glb`);
  writeFileSync(source, glb(made, name === 'board' ? paint(1024, 1, [.45, .3, .2]) : null));
  await importModel(source, join(folder, `${name}.pack`), name === 'tile' ? { virtualGeometry: true } : {});
  if (['ring', 'crown', 'board'].includes(name)) {
    await importModel(source, join(folder, `${name}-s.pack`), { stream: true });
    renameSync(join(folder, `${name}-s.pages`), join(apart, `${name}.pages`));
  }
  rmSync(source);
}));
