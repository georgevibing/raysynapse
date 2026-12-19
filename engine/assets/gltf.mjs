import assert from 'node:assert/strict';
import { decodeJPEG, readGeometry, textureName } from './geometry.mjs';
import { writePack } from './pack.mjs';
import { texture, transcoder } from './textures.mjs';

// Hooks operate on authored inputs. Additional images always follow material maps.
export async function compileScene(input, output, options = {}) {
  const { basisDirectory, extraTextures = [], prepareTextures, magic } = options;
  const scene = await readGeometry(input, {
    ...options,
    basisSource: basisDirectory ? 'ktx2' : 'png',
  });
  if (!options.surfaceFiltering) {
    prepareTextures?.(scene.textures);
    for (const image of scene.textures) await decodeJPEG(image);
  }
  const basis = basisDirectory ? await transcoder(basisDirectory) : undefined;
  const albedo = new Set(scene.materials.map((m) => m.maps[0]).filter((i) => i >= 0));
  for (const { maps } of scene.materials) {
    assert(
      !albedo.has(maps[1]) && !albedo.has(maps[2]),
      'Split maps used for linear and sRGB sampling',
    );
  }
  const images = options.surfaceFiltering
    ? scene.textures.map((t) => t.encode)
    : scene.textures.map((source, i) => () => ({
        name: textureName(source, i),
        ...texture(basis, source, albedo.has(i)),
      }));
  const counts = writePack(
    output,
    { ...scene, textures: [...images, ...extraTextures] },
    { magic },
  );
  return {
    ...counts,
    nodes: scene.nodes.length,
    draws: scene.draws.length,
    materials: scene.materials.length,
    maps: images.length,
    extraTextures: extraTextures.length,
  };
}
