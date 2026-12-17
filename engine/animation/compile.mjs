import assert from 'node:assert/strict';
import { compileRig } from './gltf.mjs';

const [input, output, basisDirectory, ...extra] = process.argv.slice(2);
assert(
  input && output && !extra.length,
  'Usage: node compile.mjs source.glb model.rig [basis-directory]',
);
console.log(await compileRig(input, output, { basisDirectory }));
