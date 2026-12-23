// Draw the clear coat comparison with an installed Unreal Engine 5.9:
//   node coat-unreal.mjs <Unreal folder> <folder of coat-scene.mjs> [--legacy]
// Writes unreal-<shot>.f32, or legacy-<shot>.f32. A new Unreal project uses Substrate, which returns
// the light that a rough metal loses. --legacy turns that off.
import { draw } from './unreal.mjs';

const legacy = process.argv.includes('--legacy');
draw(process.argv[2], process.argv[3], {
  script: 'coat-unreal.py', name: legacy ? 'legacy' : 'unreal', shots: ['sun', 'studio', 'panelsun', 'panelstudio'],
  settings: [`r.Substrate=${legacy ? 'False' : 'True'}`, 'r.ClearCoatNormal=True'],
});
