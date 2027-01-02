// SPDX-License-Identifier: MIT
// Compile output only: one optional fetch, with the full source notice retained.
import { readFileSync, realpathSync, writeFileSync } from 'node:fs';
import { basename } from 'node:path';
import { fileURLToPath } from 'node:url';

const passes=['clear','prepare-inputs','luma-tile','luma-global','shading-pyramid','shading-change','prepare-reactivity','luma-instability','accumulate'];
// Every group holds these. `webgpu/upscale-load.cpp` keeps the same list in the player.
export const core=new Set([...passes.flatMap(pass=>['narrow','wide'].map(tier=>`fsr31-${pass}-${tier}.wgsl`)),
  'upscale-bridge-vs.wgsl','upscale-finish-ps.wgsl','upscale-finish-linear-ps.wgsl','upscale-compose.wgsl',
  'upscale-snapshot.wgsl','upscale-composite.wgsl','upscale-reactive.wgsl',
  'upscale-reflection-mask.wgsl','upscale-reflection-snapshot.wgsl',
  'upscale-cloud-picture.wgsl','upscale-cloud-mask.wgsl']);
export const known = (name) => core.has(name) || /^upscale-camera-[a-z0-9_-]+[.]wgsl$/.test(name);

function pack(list, notice, output) {
  const files = {};
  for (const file of readFileSync(list, 'utf8').trim().split(/\r?\n/)) {
    const name = basename(file);
    if (!known(name) || Object.hasOwn(files, name)) throw Error(`Invalid upscaling shader: ${name}`);
    files[name] = readFileSync(file, 'utf8');
    if (!files[name].length) throw Error(`Empty upscaling shader: ${name}`);
  }
  if ([...core].some(name=>!Object.hasOwn(files,name))) throw Error('Upscaling group requires all 18 FSR and nine bridge programs');
  writeFileSync(output, JSON.stringify({ format: 1, notice: readFileSync(notice, 'utf8'), files }) + '\n');
}

if (process.argv[1] && realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url))) {
  const [list, notice, output] = process.argv.slice(2);
  if (!list || !notice || !output || process.argv.length !== 5) throw Error('Usage: pack-upscaling.mjs programs.txt NOTICE.txt shaders.json');
  pack(list, notice, output);
}
