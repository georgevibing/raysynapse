// Join the two extracted Intel glTF scenes in their shared coordinate system.
// No network or external image editor. Run model.mjs on the resulting GLB.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, realpathSync, writeFileSync } from 'node:fs';
import { dirname, extname, isAbsolute, relative, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { getBounds, NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS } from '@gltf-transform/extensions';
import { mergeDocuments, prune, unpartition } from '@gltf-transform/functions';
import { PNG } from 'pngjs';
import { pngMips } from '../../raysynapse/assets/textures.mjs';

const usage = 'node examples/sponza-gi/prepare.mjs <main.gltf> <curtains.gltf> <new.glb> [--max-size 1024]';
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS);

// Each archive is self-contained. Never follow URLs or read beyond its directory.
function local(folder, uri) {
  const name = decodeURIComponent(uri).replaceAll('\\', '/');
  assert(name && !name.includes(':') && !name.startsWith('/') && !name.split('/').includes('..'),
    'Expected a local resource inside the extracted scene: ' + uri);
  const path = realpathSync(resolve(folder, name));
  const child = relative(folder, path);
  assert(!isAbsolute(child) && !child.startsWith('..'), 'Resource escaped its scene: ' + uri);
  return path;
}

// Pick a complete mip from the same filter the scene packer uses. Albedo filters
// in linear light with premultiplied alpha. Normal and ORM channels are data.
function resize(source, srgb, limit) {
  const longest = Math.max(source.readUInt32BE(16), source.readUInt32BE(20));
  if (longest <= limit) return source;
  const { width, height, mips } = pngMips(PNG.sync.read(source), srgb);
  const level = Math.ceil(Math.log2(longest / limit));
  return PNG.sync.write({
    width: Math.max(1, width >> level),
    height: Math.max(1, height >> level),
    data: Buffer.from(mips[level]),
  }, { filterType: 1 });
}

async function layer(file, limit, images) {
  const folder = realpathSync(dirname(file));
  const json = JSON.parse(readFileSync(file, 'utf8').replace(/^\uFEFF/, ''));
  assert(json.scenes?.length === 1 && json.meshes?.length > 0 && !json.skins?.length &&
    !json.animations?.length, 'Expected one static scene in ' + file);
  const resources = Object.create(null);
  for (const { uri } of json.buffers) resources[uri] = readFileSync(local(folder, uri));
  const colour = new Set(json.materials.map(m => json.textures[m.pbrMetallicRoughness?.baseColorTexture?.index]?.source));
  for (const [i, { uri }] of json.images.entries()) {
    assert(extname(uri).toLowerCase() === '.png', 'Expected the original PNG textures: ' + uri);
    const encoded = readFileSync(local(folder, uri));
    const key = colour.has(i) + createHash('sha256').update(encoded).digest('hex');
    if (!images.has(key)) images.set(key, resize(encoded, colour.has(i), limit));
    resources[uri] = images.get(key);
    if ((i + 1) % 8 === 0) console.error(file, 'textures:', i + 1, '/', json.images.length);
  }
  return io.readJSON({ json, resources });
}

async function main() {
  const { values, positionals } = parseArgs({
    options: { 'max-size': { type: 'string', default: '1024' }, help: { type: 'boolean' } },
    allowPositionals: true,
  });
  if (values.help) return console.log(usage);
  const [base, curtains, target] = positionals;
  const limit = Number(values['max-size']);
  assert(positionals.length === 3 && extname(target).toLowerCase() === '.glb', usage);
  assert([256, 512, 1024, 2048].includes(limit), 'Use --max-size 256, 512, 1024 or 2048');
  assert(realpathSync(base) !== realpathSync(curtains), 'Supply both the main and curtains glTF files');
  assert(!existsSync(target), 'Choose a new output file. Already exists: ' + target);
  const images = new Map();
  const doc = await layer(base, limit, images);
  const add = await layer(curtains, limit, images);
  const scene = doc.getRoot().listScenes()[0];
  const overlay = mergeDocuments(doc, add).get(add.getRoot().listScenes()[0]);
  for (const node of overlay.listChildren()) scene.addChild(node);
  overlay.dispose();
  doc.getRoot().setDefaultScene(scene);
  doc.getRoot().getAsset().copyright = 'Intel Sample Library, Sponza (2022), Frank Meinl and Anton Kaplanyan, with the Sponza Addon Package Crew. Adapted for RaySynapse. See CREDITS.md and credits_license.txt.';
  // Intel includes a row of material samples well outside the playable atrium.
  // The benchmark supplies its own camera and light. The exported lights are off.
  for (const node of scene.listChildren()) {
    if (node.getName() === 'master_material') node.dispose();
  }
  for (const camera of doc.getRoot().listCameras()) camera.dispose();
  for (const ext of doc.getRoot().listExtensionsUsed()) {
    if (ext.extensionName === 'KHR_lights_punctual') ext.dispose();
  }
  await doc.transform(prune({ keepSolidTextures: true }), unpartition());
  const bytes = await io.writeBinary(doc);
  mkdirSync(dirname(target), { recursive: true });
  writeFileSync(target, bytes, { flag: 'wx' });
  console.log(JSON.stringify({ file: target, bytes: bytes.length, bounds: getBounds(scene),
    materials: doc.getRoot().listMaterials().length, images: doc.getRoot().listTextures().length, limit }));
}

main().catch(error => {
  console.error('Sponza preparation failed:', error.message);
  process.exitCode = 1;
});
