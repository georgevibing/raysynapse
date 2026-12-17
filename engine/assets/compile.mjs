import assert from 'node:assert/strict';
import { compileScene } from './gltf.mjs';

const args = process.argv.slice(2);
const surfaceFiltering = args.at(-1) === '--surface-filtering';
if (surfaceFiltering) args.pop();
const [input, output, basisDirectory, ...extra] = args;
assert(
  input && output && !extra.length,
  'Usage: node compile.mjs source.glb scene.pack [basis-directory] [--surface-filtering]',
);
console.log(await compileScene(input, output, { basisDirectory, surfaceFiltering }));
