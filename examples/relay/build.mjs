// SPDX-License-Identifier: MIT
// Build only local original models. Never regenerate over an editable Blender project.
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { existsSync, lstatSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

function blender() {
  if (process.env.BLENDER) return process.env.BLENDER;
  if (process.platform === 'win32' && process.env.ProgramFiles) {
    const dir = join(process.env.ProgramFiles, 'Blender Foundation', 'Blender 5.1', 'blender.exe');
    if (existsSync(dir)) return dir;
  }
  return 'blender';
}

function run(cmd, ...args) {
  const result = spawnSync(cmd, args, { stdio: 'inherit' });
  if (result.error) throw result.error;
  if (result.status !== 0) throw Error(cmd + ' failed, check the export log above.');
}

const dest = process.argv[2] ?? 'out/relay-models';
const source = join(import.meta.dirname, 'instrument.py');
const compiler = join(import.meta.dirname, '../../raysynapse/animation/compile.mjs');
const hash = createHash('sha256').update(readFileSync(source)).digest('hex');
const stamp = join(dest, 'instrument.sha256');
const rigs = ['relay', 'spare'];
if (existsSync(dest) && (lstatSync(dest).isSymbolicLink() || readdirSync(dest).length)) {
  if (lstatSync(dest).isSymbolicLink() || !existsSync(stamp) || readFileSync(stamp, 'utf8') !== hash ||
      !rigs.every(name => lstatSync(join(dest, name + '.rig'), { throwIfNoEntry: false })?.isFile())) {
    throw Error('Preserving ' + dest + '. Choose a fresh BUILD folder or repair your local rigs.');
  }
  console.log('Reusing the local rig pair in ' + dest + '. Recompile any Blender edits before reloading.');
} else {
  run(blender(), '-b', '--factory-startup', '--python-exit-code', '1', '--python', source, '--', dest);
  for (const name of rigs) {
    run(process.execPath, compiler, join(dest, name + '.glb'), join(dest, name + '.rig'));
  }
  writeFileSync(stamp, hash, { flag: 'wx' });
}
