import assert from 'node:assert/strict';
import { compileScene } from './gltf.mjs';
import { validateTextureMode } from './textures.mjs';

const args = process.argv.slice(2);
let surfaceFiltering = false;
let textures;
const positional = [];
for (let i = 0; i < args.length; ++i) {
  if (args[i] === '--surface-filtering') surfaceFiltering = true;
  else if (args[i] === '--textures') textures = validateTextureMode(args[++i]);
  else if (args[i].startsWith('--textures=')) textures = validateTextureMode(args[i].slice('--textures='.length));
  else positional.push(args[i]);
}
const [input, output, basisDirectory, ...extra] = positional;
assert(
  input && output && !extra.length,
  'Usage: node compile.mjs source.glb scene.pack [basis-directory] [--textures fast|compressed] [--surface-filtering]',
);
const options = { basisDirectory, surfaceFiltering, ...(textures ? { textures } : {}) };
// This hook also selects the sidecar path in filtered builds. Keep the
// filtered compiler's existing hard rejection of unsupported maps.
if (!surfaceFiltering) {
  let warned = false;
  options.describeMaterial = (material) => {
    if (!warned && material.getEmissiveTexture()) {
      warned = true;
      console.warn('SCENE001 ignores emissiveTexture. Only uniform emission survives. ' +
        'Split glowing regions by material before export to preserve the pattern.');
    }
  };
}
console.log(await compileScene(input, output, options));
