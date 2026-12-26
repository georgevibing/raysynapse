import assert from 'node:assert/strict';
import { validateTextureMode } from '../assets/textures.mjs';
import { compileRig } from './gltf.mjs';

const args = process.argv.slice(2);
let requireClip = false, virtualGeometry = 'auto';
let textures;
const positional = [];
for (let i = 0; i < args.length; ++i) {
  if (args[i] === '--require-clip') requireClip = true;
  else if (args[i] === '--virtual-geometry') virtualGeometry = true;
  else if (args[i] === '--no-virtual-geometry') virtualGeometry = false;
  else if (args[i] === '--textures') textures = validateTextureMode(args[++i]);
  else if (args[i].startsWith('--textures=')) textures = validateTextureMode(args[i].slice('--textures='.length));
  else if (args[i].startsWith('--')) assert(false, `Unknown option ${args[i]}`);
  else positional.push(args[i]);
}
const [input, output, basisDirectory, ...extra] = positional;
assert(
  input && output && !extra.length,
  'Usage: node compile.mjs [--require-clip] [--virtual-geometry|--no-virtual-geometry] [--textures fast|compressed] source.glb model.rig [basis-directory]',
);
let result;
try {
  result = await compileRig(input, output, { basisDirectory, requireClip, virtualGeometry, ...(textures ? { textures } : {}) });
} catch (error) {
  if (!requireClip) throw error;
  console.error(`${input}: ${error.message}\nLeft ${output} unchanged.`);
  process.exitCode = 1;
}
if (result) {
  console.log(result);
  if (requireClip) console.log(`Updated ${output}. Press U in the viewer using this rig to reload.`);
}
