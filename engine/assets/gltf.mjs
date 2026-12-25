import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { pagesBeside } from './cluster-pack.mjs';
import { decodeJPEG, readGeometry, textureName } from './geometry.mjs';
import { MATERIAL_MAPS } from './lobes.mjs';
import { lobeMaps, writePack } from './pack.mjs';
import {
  compressMipsToUastc,
  describeTextureCost,
  encoder,
  texture,
  transcoder,
  validateTextureMode,
} from './textures.mjs';

// Hooks operate on authored inputs. Additional images always follow material maps.
export async function compileScene(input, output, options = {}) {
  // textureCache is a Map a caller shares between files, so an image they have in common is
  // encoded once. storeTexture takes an encoded texture, and whether a lobe shows it, and returns the one the pack holds.
  const { basisDirectory, extraTextures = [], prepareTextures, magic, textureCache, storeTexture = (map) => map } = options;
  const textureMode = validateTextureMode(options.textures ?? 'fast');
  const keepUncompressed = new Set(options.uncompressedTextures ?? []);
  const scene = await readGeometry(input, {
    ...options,
    basisSource: basisDirectory ? 'ktx2' : 'png',
  });
  const originalMimes = scene.textures.map((image) =>
    typeof image.getMimeType === 'function' ? image.getMimeType() : 'image/png',
  );
  if (!options.surfaceFiltering) {
    prepareTextures?.(scene.textures);
    for (const image of scene.textures) await decodeJPEG(image);
  }
  const hasKtx2 =
    !options.surfaceFiltering && scene.textures.some((image) => image.getMimeType() === 'image/ktx2');
  const basis = hasKtx2 || basisDirectory ? await transcoder(basisDirectory) : undefined;
  const basisEncoder = textureMode === 'compressed' ? await encoder() : undefined;
  const legacyBc7 = Boolean(basisDirectory && options.textures === undefined);
  // sRGB: base colour, sheen colour and specular colour maps. Alpha-only lobe maps suit either.
  const albedo = new Set(scene.materials.flatMap((m) => [m.maps[0], m.lobes?.sheenColourMap ?? -1,
    m.lobes?.specularColourMap ?? -1]).filter((i) => i >= 0));
  for (const { maps, lobes, name } of scene.materials) {
    assert(
      !albedo.has(maps[1]) && !albedo.has(maps[2]),
      'Split maps used for linear and sRGB sampling',
    );
    for (const { field } of MATERIAL_MAPS.filter((map) => map.kind === 'linear'))
      assert(!albedo.has(lobes?.[field] ?? -1),
        `Material '${name}': MaterialLobes::${field} shares an image with a colour map. Give it its own image`);
  }
  const lobed = lobeMaps(scene.materials);
  const images = options.surfaceFiltering
    ? scene.textures.map((t, i) => () => {
        const map = t.encode();
        const srgb = map.format === 1;
        const name = map.name ?? `Texture${i}`;
        const effectiveMode = keepUncompressed.has(name) ? 'fast' : textureMode;
        const encoded =
          effectiveMode === 'compressed' ? compressMipsToUastc(basisEncoder, map, srgb, { stream: options.stream }) : map;
        return { ...encoded, sourceFormat: originalMimes[i] === 'image/jpeg' ? 'jpeg' : 'png' };
      })
    : scene.textures.map((source, i) => () => {
        const name = textureName(source, i);
        const effectiveMode = keepUncompressed.has(name) ? 'fast' : textureMode;
        const encode = () => texture(basis, source, albedo.has(i), {
          mode: effectiveMode,
          basisEncoder,
          legacyBc7,
          originalMime: originalMimes[i],
          stream: options.stream,
        });
        if (!textureCache) return storeTexture({ name, ...encode() }, lobed.has(i));
        const key = [createHash('sha256').update(source.getImage()).digest('hex'), source.getMimeType(),
          originalMimes[i], albedo.has(i), effectiveMode, legacyBc7].join();
        if (!textureCache.has(key)) textureCache.set(key, encode());
        return storeTexture({ name, ...textureCache.get(key) }, lobed.has(i));
      });
  const counts = writePack(
    output,
    { ...scene, textures: [...images, ...extraTextures] },
    { magic, ...(options.stream ? { pages: options.pages ?? pagesBeside(output) } : {}) },
  );
  return {
    ...counts,
    textures: counts.textures.map(describeTextureCost),
    nodes: scene.nodes.length,
    draws: scene.draws.length,
    materials: scene.materials.length,
    maps: images.length,
    extraTextures: extraTextures.length,
  };
}
