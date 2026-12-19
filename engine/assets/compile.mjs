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
const options = { basisDirectory, surfaceFiltering };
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
