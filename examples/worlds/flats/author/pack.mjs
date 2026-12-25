// SPDX-License-Identifier: MIT
// Makes a model small enough to keep in the repository: WebP pictures at the size they are seen, and
// packed vertices.
//
//   node examples/worlds/flats/author/pack.mjs driver.glb examples/worlds/flats/driver.glb
import { statSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { Logger, NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS, EXTTextureWebP } from '@gltf-transform/extensions';
import { compressTexture, dedup, meshopt, prune, simplifyPrimitive, weld } from '@gltf-transform/functions';
import { MeshoptDecoder, MeshoptEncoder, MeshoptSimplifier } from 'meshoptimizer';

await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready, MeshoptSimplifier.ready]);
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS)
  .registerDependencies({ 'meshopt.decoder': MeshoptDecoder, 'meshopt.encoder': MeshoptEncoder });
export const open = async (source) => (await io.read(source)).setLogger(new Logger(Logger.Verbosity.ERROR));

// Largest side of each picture in pixels, by a part of its name. All others keep their size.
const most = { 'cloth-normal': 1024, 'cloth-albedo': 1024, 'cloth-orm': 512, 'face-orm': 1024, 'hair-orm': 512, 'shoe-albedo': 256,
  'salt-albedo': 1024, 'salt-orm': 1024, 'deck-orm': 1024, 'deck-normal': 1024, 'steel-orm': 512,
  // Wide pictures keep their shape.
  range: [2048, 128], tyre: [2048, 256] };
// Parts that keep the same shape with fewer triangles: the least share of them, and how far a surface may move in shares of its size.
const fewer = { face: [.5, .0002], limb: [.12, .0004], cloth: [.6, .0004] };

export async function save(document, target, sizes = most, parts = fewer) {
  document.createExtension(EXTTextureWebP).setRequired(true);
  for (const texture of document.getRoot().listTextures()) {
    const name = `${texture.getName()} ${texture.getURI()}`;
    const side = Object.entries(sizes).find(([part]) => name.includes(part))?.[1] ?? 2048;
    // A normal map shows the blocks of a lossy picture first.
    await compressTexture(texture, { targetFormat: 'webp', quality: name.includes('normal') ? 92 : 88, resize: [side].flat().length > 1 ? side : [side, side] });
  }
  await document.transform(dedup({ keepUniqueNames: true }), weld());
  for (const mesh of document.getRoot().listMeshes())
    for (const part of mesh.listPrimitives()) {
      const [ratio, error] = parts[part.getMaterial()?.getName()] ?? [];
      if (ratio) simplifyPrimitive(part, { simplifier: MeshoptSimplifier, ratio, error, lockBorder: true });
    }
  await document.transform(prune({ keepAttributes: true, keepLeaves: true }),
    meshopt({ encoder: MeshoptEncoder, level: 'high', quantizePosition: 15, quantizeNormal: 10, quantizeTexcoord: 14 }));
  await io.write(target, document);
  let triangles = 0;
  for (const mesh of document.getRoot().listMeshes())
    for (const part of mesh.listPrimitives()) triangles += part.getIndices().getCount() / 3;
  console.log(`${target}: ${(statSync(target).size / 1e6).toFixed(1)} MB, ${triangles} triangles, ${document.getRoot().listTextures().length} pictures`);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [source, target] = process.argv.slice(2);
  if (!target) throw new Error('Usage: node pack.mjs exported.glb packed.glb');
  await save(await open(source), target);
}
