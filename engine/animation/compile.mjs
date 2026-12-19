import assert from 'node:assert/strict';
import { compileRig } from './gltf.mjs';

const args = process.argv.slice(2);
const requireClip = args[0] === '--require-clip';
if (requireClip) args.shift();
const [input, output, basisDirectory, ...extra] = args;
assert(
  input && output && !extra.length && !args.some((arg) => arg.startsWith('--')),
  'Usage: node compile.mjs [--require-clip] source.glb model.rig [basis-directory]',
);
let result;
try {
  result = await compileRig(input, output, { basisDirectory, requireClip });
} catch (error) {
  if (!requireClip) throw error;
  console.error(`${input}: ${error.message}\nLeft ${output} unchanged.`);
  process.exitCode = 1;
}
if (result) {
  console.log(result);
  if (requireClip) console.log(`Updated ${output}. Press U in the viewer using this rig to reload.`);
}
