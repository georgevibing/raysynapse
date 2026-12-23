// SPDX-License-Identifier: MIT
// Makes the models of the fjord again. Needs Python 3 with numpy, scipy and Pillow, and the files that ../sources.json
// names, unpacked in one folder: wall.tif, range.tif and acg/NAME/ for each scan. From the repository root:
//   node examples/worlds/fjord/author/build.mjs --raw SOURCES --work FOLDER [land ice whale station sheets]
// Without names it makes them all, which takes about ten minutes. Then bake the light, see surroundings.py.
import { spawnSync } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';

const { values, positionals } = parseArgs({ allowPositionals: true, options: { raw: { type: 'string' }, work: { type: 'string' }, python: { type: 'string', default: 'python' } } });
if (!values.raw || !values.work) throw new Error('Usage: node build.mjs --raw SOURCES --work FOLDER [land ice whale station sheets]');
const here = import.meta.dirname, out = resolve(here, '..'), raw = resolve(values.raw), work = resolve(values.work);
const run = (program, ...args) => {
  const made = spawnSync(program, args, { stdio: 'inherit', windowsHide: true });
  if (made.error || made.status !== 0) throw new Error(`${args[0]} failed: ${made.error?.message ?? `exit ${made.status}`}`);
};
const script = (name, ...args) => run(values.python, join(here, name), ...args);
const pack = (name, steps, bits = 10) => run(process.execPath, join(here, 'pack.mjs'), join(work, `${name}.glb`), join(out, `${name}.glb`), String(steps), String(bits));
const makers = {
  land: () => (script('land.py', raw, work), pack('land', 256)),
  ice: () => (script('ice.py', raw, work), pack('ice', 256, 8)),
  whale: () => (script('whale.py', work), pack('whale', 1024)),
  station: () => (script('station.py', raw, work), ['station', 'rotor', 'boat'].forEach(name => pack(name, 1024))),
  sheets: () => (script('sky.py', work), script('sea.py', work), script('sheets.py', work, join(out, 'sheets.glb'))),
};
mkdirSync(work, { recursive: true });
for (const name of positionals.length ? positionals : Object.keys(makers)) {
  if (!makers[name]) throw new Error(`Unknown model ${name}. Choose from ${Object.keys(makers).join(', ')}`);
  makers[name]();
}
