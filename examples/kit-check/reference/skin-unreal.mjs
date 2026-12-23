// Draw the skin comparison with an installed Unreal Engine 5.9:
//   node skin-unreal.mjs <Unreal folder> <folder of skin-scene.mjs>
// Writes unreal-<shot>.f32. The blur runs at full size, its best setting. Its default is half.
import { draw } from './unreal.mjs';

draw(process.argv[2], process.argv[3], {
  script: 'skin-unreal.py', name: 'unreal', shots: ['edge', 'spheres', 'head', 'thin', 'ear'],
  settings: ['r.Substrate=True', 'r.Shadow.Virtual.Enable=False', 'r.SSS.HalfRes=0', 'r.SSS.Quality=1'],
});
