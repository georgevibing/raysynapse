// SPDX-License-Identifier: MIT
// Model the clerk, Tally and the counter props in Blender and compile them for the game.
//   node examples/game/author/build.mjs --out out/night-shift
// writes night-shift.pack (still models) and clerk.rig (the clerk's uniform and gloves).
// Add --keep to leave props.glb and clerk.glb beside them, which rig.py needs.
// Add --cloth after a change to the coat. It simulates the cloth and stores it in cloth.bin.
// CMake calls this file. It finds Blender 5.1 as examples/night-line/build.mjs does.
import { spawnSync } from 'node:child_process';
import { mkdirSync, rmSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { compileRig } from '../../../raysynapse/animation/gltf.mjs';
import { importModel } from '../../../raysynapse/animation/model.mjs';
import { findBlender } from '../../night-line/build.mjs';

export async function buildModels(folder, { blender = findBlender(), run = spawnSync, keep = false, cloth = false } = {}) {
  const out = resolve(folder), script = join(import.meta.dirname, 'crew.py');
  mkdirSync(out, { recursive: true });
  const made = run(blender, ['-b', '-t', '4', '--factory-startup', '--python-exit-code', '1', '--python', script, '--', out, ...(cloth ? ['--cloth'] : [])], { stdio: ['ignore', 'inherit', 'inherit'], windowsHide: true });
  if (made.error?.code === 'ENOENT') throw new Error(`Blender not found ("${blender}"). Set BLENDER to Blender 5.1 or add it to PATH.`);
  if (made.error || made.status !== 0) throw new Error(`Blender could not build the Night Shift models (${made.error?.message ?? `exit ${made.status}`}).`);
  const props = join(out, 'props.glb'), clerk = join(out, 'clerk.glb');
  await importModel(props, join(out, 'night-shift.pack'));
  await compileRig(clerk, join(out, 'clerk.rig'), {});
  if (!keep) for (const source of [props, clerk]) rmSync(source);
  return { pack: join(out, 'night-shift.pack'), rig: join(out, 'clerk.rig') };
}

if (import.meta.main) {
  const { values } = parseArgs({ options: { out: { type: 'string', short: 'o' }, keep: { type: 'boolean' }, cloth: { type: 'boolean' } } });
  if (!values.out?.trim()) throw new Error('Usage: node examples/game/author/build.mjs --out <folder> [--keep] [--cloth]');
  console.log(await buildModels(values.out, { keep: values.keep, cloth: values.cloth }));
}
