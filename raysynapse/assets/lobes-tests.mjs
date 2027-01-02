// SPDX-License-Identifier: MIT
// Material lobe import: one GLB per extension and one with every lobe, through the engine
// compiler (compileScene, compileRig's material path shares lobeExtensionJson) and the browser
// importer (examples/model-viewer/web/pack-glb.mjs). Both must write the same LOBE and COAT chunks.
//   node raysynapse/assets/lobes-tests.mjs <new directory>
// Writes <name>.glb and <name>.pack for each fixture. all.glb is the viewer's glass, cloth and
// brushed metal scene. raysynapse-assets-tests --lobes reads the packs back.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';
import {
  ALL_EXTENSIONS,
  KHRMaterialsAnisotropy,
  KHRMaterialsClearcoat,
  KHRMaterialsIOR,
  KHRMaterialsSheen,
  KHRMaterialsSpecular,
  KHRMaterialsTransmission,
  KHRMaterialsVolume,
} from '@gltf-transform/extensions';
import { drawableLobeMap, readGeometry, selectUVs } from './geometry.mjs';
import { compileScene } from './gltf.mjs';
import {
  COAT_MAPS, coatSection, gltfLobes, gltfWetting, LOBE_MAPS, LOBE_RECORD_BYTES, LOBE_VERSION, lobeFloats, lobeSection, lobeTextures,
  neutralLobes, readCoatChunk, readLobeChunk, readWettingChunk, WETTING_PROPERTY, wettingSection,
} from './lobes.mjs';
import { PNG } from 'pngjs';
import { foresee } from '../animation/model-report.mjs';
import { compileRig } from '../animation/gltf.mjs';

const dir = process.argv[2];
assert(dir, 'Usage: node lobes-tests.mjs <new directory>');
mkdirSync(dir, { recursive: true });
const root = new URL('../../', import.meta.url);
const viewer = new URL('examples/model-viewer/web/', root);
assert.deepEqual(readFileSync(new URL('lobes.mjs', viewer)), readFileSync(new URL('lobes.mjs', import.meta.url)),
  'examples/model-viewer/web/lobes.mjs must be a byte copy of raysynapse/assets/lobes.mjs');
const { packGlb } = await import(new URL('pack-glb.mjs', viewer));
const { inspectGlb } = await import(new URL('import-report.mjs', viewer));
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS);

// A UV sphere with normals and tangents (tangents run around the vertical axis).
function sphere(doc, buffer, radius = 0.5, rows = 24, columns = 48) {
  const p = [], n = [], uv = [], t = [], index = [];
  for (let i = 0; i <= rows; ++i)
    for (let j = 0; j <= columns; ++j) {
      const v = i / rows, u = j / columns, theta = v * Math.PI, phi = u * 2 * Math.PI;
      const x = Math.sin(theta) * Math.cos(phi), y = Math.cos(theta), z = -Math.sin(theta) * Math.sin(phi);
      p.push(x * radius, y * radius, z * radius);
      n.push(x, y, z);
      uv.push(u, v);
      t.push(-Math.sin(phi), 0, -Math.cos(phi), 1);
    }
  for (let i = 0; i < rows; ++i)
    for (let j = 0; j < columns; ++j) {
      const a = i * (columns + 1) + j, b = a + columns + 1;
      if (i > 0) index.push(a, b, a + 1);
      if (i < rows - 1) index.push(a + 1, b, b + 1);
    }
  const field = (type, data, Array = Float32Array) =>
    doc.createAccessor().setBuffer(buffer).setType(type).setArray(new Array(data));
  return doc.createPrimitive()
    .setAttribute('POSITION', field('VEC3', p))
    .setAttribute('NORMAL', field('VEC3', n))
    .setAttribute('TEXCOORD_0', field('VEC2', uv))
    .setAttribute('TANGENT', field('VEC4', t))
    .setIndices(field('SCALAR', index, Uint32Array));
}
function slab(doc, buffer, size = 8) {
  const h = size / 2;
  const field = (type, data, Array = Float32Array) =>
    doc.createAccessor().setBuffer(buffer).setType(type).setArray(new Array(data));
  return doc.createPrimitive()
    .setAttribute('POSITION', field('VEC3', [-h, 0, -h, h, 0, -h, h, 0, h, -h, 0, h]))
    .setAttribute('NORMAL', field('VEC3', [0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0]))
    .setAttribute('TEXCOORD_0', field('VEC2', [0, 0, 1, 0, 1, 1, 0, 1]))
    .setIndices(field('SCALAR', [0, 2, 1, 0, 3, 2], Uint32Array));
}

// Each fixture: materials as [name, base, roughness, metallic, set(material, doc)] on spheres in a row.
const lobe = {
  transmission: (m, d) => m.setExtension('KHR_materials_transmission',
    d.createExtension(KHRMaterialsTransmission).createTransmission().setTransmissionFactor(1)),
  volume: (m, d) => m.setExtension('KHR_materials_volume', d.createExtension(KHRMaterialsVolume).createVolume()
    .setThicknessFactor(0.5).setAttenuationColor([0.9, 0.5, 0.2]).setAttenuationDistance(0.4)),
  ior: (m, d) => m.setExtension('KHR_materials_ior', d.createExtension(KHRMaterialsIOR).createIOR().setIOR(1.33)),
  sheen: (m, d) => m.setExtension('KHR_materials_sheen', d.createExtension(KHRMaterialsSheen).createSheen()
    .setSheenColorFactor([0.9, 0.3, 0.5]).setSheenRoughnessFactor(0.6)),
  specular: (m, d) => m.setExtension('KHR_materials_specular', d.createExtension(KHRMaterialsSpecular).createSpecular()
    .setSpecularFactor(0.6).setSpecularColorFactor([1, 0.7, 0.4])),
  anisotropy: (m, d) => m.setExtension('KHR_materials_anisotropy', d.createExtension(KHRMaterialsAnisotropy)
    .createAnisotropy().setAnisotropyStrength(0.8).setAnisotropyRotation(0.5)),
  clearcoat: (m, d) => m.setExtension('KHR_materials_clearcoat', d.createExtension(KHRMaterialsClearcoat)
    .createClearcoat().setClearcoatFactor(0.75).setClearcoatRoughnessFactor(0.125)),
};
const fixtures = {
  transmission: [['Thin glass', [0.95, 0.97, 1, 1], 0.05, 0, [lobe.transmission]]],
  volume: [['Amber', [1, 1, 1, 1], 0.1, 0, [lobe.transmission, lobe.volume]]],
  ior: [['Water', [1, 1, 1, 1], 0.05, 0, [lobe.transmission, lobe.ior]]],
  sheen: [['Velvet', [0.3, 0.05, 0.1, 1], 0.8, 0, [lobe.sheen]]],
  specular: [['Lacquer', [0.1, 0.2, 0.6, 1], 0.3, 0, [lobe.specular]]],
  anisotropy: [['Brushed steel', [0.9, 0.9, 0.92, 1], 0.35, 1, [lobe.anisotropy]]],
  // The viewer scene: glass, cloth and brushed metal over a stock floor, and one with every lobe.
  all: [
    ['Glass', [0.95, 0.98, 1, 1], 0.02, 0, [lobe.transmission, lobe.volume, lobe.ior]],
    ['Cloth', [0.25, 0.04, 0.08, 1], 0.9, 0, [lobe.sheen]],
    ['Brushed metal', [0.85, 0.86, 0.9, 1], 0.3, 1, [lobe.anisotropy]],
    ['Every lobe', [0.8, 0.9, 1, 1], 0.2, 0, Object.values(lobe)],
  ],
};

async function write(name, materials) {
  const doc = new Document();
  const buffer = doc.createBuffer();
  const scene = doc.createScene();
  const mesh = (primitive) => doc.createMesh().addPrimitive(primitive);
  for (const [i, [label, base, rough, metal, sets]] of materials.entries()) {
    const m = doc.createMaterial(label).setBaseColorFactor(base).setRoughnessFactor(rough).setMetallicFactor(metal);
    for (const set of sets) set(m, doc);
    scene.addChild(doc.createNode(label).setMesh(mesh(sphere(doc, buffer).setMaterial(m)))
      .setTranslation([(i - (materials.length - 1) / 2) * 1.25, 0.5, 0]));
  }
  if (name === 'all') {
    const floor = doc.createMaterial('Floor').setBaseColorFactor([0.5, 0.5, 0.5, 1]).setRoughnessFactor(0.8)
      .setMetallicFactor(0);
    scene.addChild(doc.createNode('Floor').setMesh(mesh(slab(doc, buffer).setMaterial(floor))));
  }
  const glb = join(dir, `${name}.glb`);
  await io.write(glb, doc);
  return glb;
}

// The payload of a pack's LOBE chunk (tag, version 1, flags 0, length), or null. The header
// is found by its bytes: no fixture name contains them.
function section(bytes, tag = 'LOBE') {
  const header = Buffer.from([...Buffer.from(tag), LOBE_VERSION, 0, 0, 0, 0, 0, 0, 0]);
  const at = bytes.indexOf(header);
  if (at < 0) return null;
  assert.equal(bytes.indexOf(header, at + 1), -1, `One ${tag} chunk`);
  const length = bytes.readUInt32LE(at + 12);
  assert(at + 16 + length <= bytes.length, `The ${tag} chunk fits the file`);
  return bytes.subarray(at + 16, at + 16 + length);
}
// The map indices of each record of a LOBE payload.
const recordMaps = (tail) =>
  Array.from({ length: tail.readUInt32LE(0) }, (_, r) => {
    const at = 4 + r * LOBE_RECORD_BYTES;
    return { material: tail.readUInt32LE(at), maps: LOBE_MAPS.map((_, k) => tail.readInt32LE(at + 4 + 17 * 4 + k * 4)) };
  });

let checked = 0;
for (const [name, materials] of Object.entries(fixtures)) {
  const glb = await write(name, materials);
  const pack = join(dir, `${name}.pack`);
  await compileScene(glb, pack);
  const engine = readFileSync(pack);
  // The raw glTF JSON is the source of truth for both importers.
  const bytes = readFileSync(glb);
  const raw = JSON.parse(bytes.subarray(20, 20 + bytes.readUInt32LE(12)).toString('utf8'));
  const records = raw.materials.flatMap((m, i) => {
    const l = gltfLobes(m.extensions, m.name);
    return l ? [{ name: m.name, lobes: l, index: i }] : [];
  });
  assert.equal(records.length, materials.length, `${name}: every material has lobes`);
  const tail = section(engine);
  assert(tail, `${name}: the engine pack has a LOBE chunk`);
  assert.equal(tail.readUInt32LE(0), records.length);
  // The engine compiler orders materials by first use, as the browser importer does. Compare by value.
  const floats = [];
  for (let r = 0; r < records.length; ++r) {
    const at = 4 + r * LOBE_RECORD_BYTES;
    floats.push([...new Float32Array(tail.buffer.slice(tail.byteOffset + at + 4, tail.byteOffset + at + 72))]);
  }
  for (const { name: label, lobes } of records)
    assert(floats.some((f) => f.every((x, k) => x === Math.fround(lobeFloats(lobes)[k]))), `${name}: ${label} lobes`);
  const browser = await packGlb(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  const web = section(Buffer.from(browser.bytes));
  assert(web, `${name}: the browser pack has a LOBE chunk`);
  assert.deepEqual(web, tail, `${name}: both importers write the same lobes`);
  const coats = section(engine, 'COAT');
  assert.equal(!!coats, name === 'all', `${name}: a clear coat has its chunk`);
  assert.deepEqual(section(Buffer.from(browser.bytes), 'COAT'), coats, `${name}: both importers write the same coats`);
  if (coats)
    assert.deepEqual(readCoatChunk(coats, 64, 0).map(({ coat }) => coat),
      [{ coat: 0.75, coatRoughness: 0.125, coatNormalScale: 1, coatMap: -1, coatRoughnessMap: -1, coatNormalMap: -1 }]);
  // The JavaScript reader decodes what both wrote.
  assert.equal(readLobeChunk(tail, 64, 0).length, records.length, `${name}: readLobeChunk`);
  // Marked drawn in both reports, not left out.
  const report = inspectGlb(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  const items = JSON.stringify(report);
  for (const ext of raw.extensionsUsed) {
    assert(items.includes(`Material lobe (${ext})`), `${name}: the viewer report marks ${ext} drawn`);
    assert(!JSON.stringify(foresee(raw).leftOut).includes(ext), `${name}: the game report keeps ${ext}`);
  }
  checked += records.length;
}

// Unknown extensions are still listed by name. Lobe textures are listed as not drawn.
{
  const raw = {
    asset: { version: '2.0' }, extensionsUsed: ['KHR_materials_sheen', 'KHR_materials_iridescence'],
    materials: [{ name: 'Silk', extensions: { KHR_materials_sheen: { sheenColorFactor: [1, 1, 1],
      sheenColorTexture: { index: 0, texCoord: 1 } }, KHR_materials_iridescence: {} } }],
  };
  const { leftOut } = foresee(raw);
  // A map on UV1 is listed by the game report. Negative control: on UV0 the rig draws it.
  assert(leftOut.includes('iridescence') && leftOut.some((x) => x.includes('KHR_materials_sheen.sheenColorTexture')),
    `game report: ${leftOut}`);
  raw.materials[0].extensions.KHR_materials_sheen.sheenColorTexture.texCoord = 0;
  assert(!foresee(raw).leftOut.some((x) => x.includes('sheenColorTexture')), 'The game report lists a drawn map');
  assert.deepEqual(lobeTextures(raw.materials[0].extensions), ['KHR_materials_sheen.sheenColorTexture']);
}
// Neutral and empty cases: no chunk, so packs without lobes keep their bytes.
assert.equal(gltfLobes({}, 'Plain'), null);
assert.equal(gltfLobes({ KHR_materials_ior: { ior: 1.5 } }, 'Stock index'), null);
assert.equal(lobeSection([{ name: 'Plain' }]), null);
// Invalid values name the material and the property. Negative control: a valid value passes.
assert.throws(() => gltfLobes({ KHR_materials_transmission: { transmissionFactor: 2 } }, 'Bad'),
  /Material 'Bad': invalid KHR_materials_transmission.transmissionFactor/);
assert.throws(() => gltfLobes({ KHR_materials_volume: { attenuationDistance: -1 } }, 'Bad'), /attenuationDistance/);
// With the file, the message starts with its name.
assert.throws(() => gltfLobes({ KHR_materials_sheen: { sheenRoughnessFactor: 3 } }, 'Cloth', 'sofa.glb'),
  /^Error: sofa\.glb: Material 'Cloth': invalid KHR_materials_sheen\.sheenRoughnessFactor/);
assert(gltfLobes({ KHR_materials_transmission: { transmissionFactor: 1 } }, 'Good'));
// glTF index 0 is the infinite-index convention: stored as the 5 limit.
assert.equal(gltfLobes({ KHR_materials_ior: { ior: 0 } }, 'Mirror').ior, 5);
{
  const plain = await write('plain', [['Paint', [0.5, 0.5, 0.5, 1], 0.5, 0, []]]);
  const pack = join(dir, 'plain.pack');
  await compileScene(plain, pack);
  assert.equal(section(readFileSync(pack)), null, 'A stock model has no LOBE chunk');
}
// Lobe maps: a cloth and a lacquer with every map on UV0, and one map on UV1 that is listed,
// not drawn. Both importers write the LOBE chunk with the five maps, in sRGB for the colour maps,
// uncompressed and as UASTC. raysynapse-assets-tests --lobes reads the maps back.
{
  const png = (rgba) => {
    const image = new PNG({ width: 4, height: 4 });
    for (let i = 0; i < 16; ++i) image.data.set(rgba(i), i * 4);
    return PNG.sync.write(image);
  };
  const doc = new Document();
  const buffer = doc.createBuffer();
  const scene = doc.createScene();
  const texture = (name, rgba) => doc.createTexture(name).setImage(png(rgba)).setMimeType('image/png');
  const pattern = texture('Pattern', (i) => [i * 16, 255 - i * 16, 128, 64 + i * 8]);
  const direction = texture('Direction', (i) => [255, 128 + i, 200, 255]);
  const cloth = doc.createMaterial('Patterned cloth').setBaseColorFactor([0.3, 0.1, 0.1, 1]).setRoughnessFactor(0.8);
  const sheen = doc.createExtension(KHRMaterialsSheen).createSheen().setSheenColorFactor([1, 1, 1])
    .setSheenRoughnessFactor(0.5).setSheenColorTexture(pattern).setSheenRoughnessTexture(pattern);
  cloth.setExtension('KHR_materials_sheen', sheen);
  const transmission = doc.createExtension(KHRMaterialsTransmission).createTransmission().setTransmissionFactor(0.6)
    .setTransmissionTexture(texture('Mask', (i) => [255 - i * 12, 0, 0, 255]));
  cloth.setExtension('KHR_materials_transmission', transmission);
  const lacquer = doc.createMaterial('Patterned lacquer').setBaseColorFactor([0.1, 0.2, 0.6, 1]).setRoughnessFactor(0.3)
    .setMetallicFactor(1);
  const specular = doc.createExtension(KHRMaterialsSpecular).createSpecular().setSpecularFactor(0.8)
    .setSpecularColorFactor([1, 1, 1]).setSpecularTexture(pattern).setSpecularColorTexture(pattern);
  lacquer.setExtension('KHR_materials_specular', specular);
  const anisotropy = doc.createExtension(KHRMaterialsAnisotropy).createAnisotropy().setAnisotropyStrength(0.7)
    .setAnisotropyTexture(direction);
  lacquer.setExtension('KHR_materials_anisotropy', anisotropy);
  for (const [i, m] of [cloth, lacquer].entries())
    scene.addChild(doc.createNode(m.getName()).setMesh(doc.createMesh().addPrimitive(sphere(doc, buffer).setMaterial(m)))
      .setTranslation([i * 1.25, 0.5, 0]));
  // UV1 is not the base colour's UV set: listed, and the factor draws.
  anisotropy.getAnisotropyTextureInfo().setTexCoord(1);
  const glb = join(dir, 'maps.glb');
  await io.write(glb, doc);
  // The engine samples a pack image in one colour space: a linear map sharing a colour map's
  // image is refused by name. The browser importer keeps one copy of each.
  const mask = transmission.getTransmissionTexture();
  transmission.setTransmissionTexture(pattern);
  const shared = join(dir, 'shared.glb');
  await io.write(shared, doc);
  transmission.setTransmissionTexture(mask);
  await assert.rejects(compileScene(shared, join(dir, 'shared.pack')),
    /Material 'Patterned cloth': MaterialLobes::transmissionMap shares an image with a colour map/);
  const bytes = readFileSync(glb);
  const raw = JSON.parse(bytes.subarray(20, 20 + bytes.readUInt32LE(12)).toString('utf8'));
  const drawn = ['transmissionMap', 'sheenColourMap', 'sheenRoughnessMap', 'specularMap', 'specularColourMap'];
  // Records: per material the 17 floats, then six int32 maps.
  const records = (tail) => {
    assert(tail, 'Maps write a LOBE chunk');
    return recordMaps(tail).map(({ maps }) => maps);
  };
  const check = (label, tail, formats) => {
    const maps = records(tail);
    assert.equal(maps.length, 2, `${label}: two lobed materials`);
    for (const record of maps) {
      for (const [k, { field }] of LOBE_MAPS.entries()) {
        if (record[k] < 0) continue;
        assert(drawn.includes(field), `${label}: ${field} is drawn`);
        if (formats) {
          const kind = LOBE_MAPS[k].kind;
          const srgb = /srgb/.test(formats[record[k]]);
          assert(kind === 'srgb' ? srgb : kind === 'linear' ? !srgb : true, `${label}: ${field} is ${formats[record[k]]}`);
        }
      }
    }
    const fields = maps.flatMap((record) => LOBE_MAPS.filter((_, k) => record[k] >= 0).map(({ field }) => field));
    assert.deepEqual(fields.toSorted(), drawn.toSorted(), `${label}: drawn maps ${fields}`);
  };
  for (const textures of ['fast', 'compressed']) {
    const pack = join(dir, `maps-${textures}.pack`);
    const result = await compileScene(glb, pack, { textures });
    const formats = result.textures.map((t) => t.storedFormat);
    if (textures === 'compressed') assert(formats.every((f) => /uastc/.test(f)), `UASTC maps: ${formats}`);
    check(`engine ${textures}`, section(readFileSync(pack)), formats);
  }
  // Node has no image decoder for the browser importer: decode PNG with pngjs.
  globalThis.createImageBitmap = async (blob) => {
    const image = PNG.sync.read(Buffer.from(await blob.arrayBuffer()));
    return { width: image.width, height: image.height, pixels: image.data, close() {} };
  };
  globalThis.OffscreenCanvas = class {
    constructor(width, height) {
      let stored;
      this.width = width;
      this.height = height;
      this.getContext = () => ({
        clearRect() {},
        drawImage: (bitmap) => (stored = new Uint8ClampedArray(bitmap.pixels)),
        getImageData: (x, y, w, h) => ({ width: w, height: h, data: stored }),
      });
    }
  };
  const browser = await packGlb(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  delete globalThis.createImageBitmap;
  delete globalThis.OffscreenCanvas;
  const web = Buffer.from(browser.bytes);
  check('browser', section(web), browser.textures.map((t) => t.storedFormat));
  // The UV1 map is listed by both reports. Negative control: a drawn map is not.
  const items = JSON.stringify(inspectGlb(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength)));
  assert(items.includes('KHR_materials_anisotropy.anisotropyTexture is not drawn'), 'The UV1 map is listed');
  assert(!items.includes('sheenColorTexture is not drawn'), 'A drawn map is listed as not drawn');
  assert.deepEqual(lobeTextures(raw.materials[1].extensions, { anisotropyMap: -1, specularMap: 0, specularColourMap: 0 }),
    ['KHR_materials_anisotropy.anisotropyTexture']);
  // A map index the pack does not hold is refused by the reader (raysynapse-assets-tests).
}
// Clear coat: a painted ball with all three maps, a plain one with roughness 0 and one whose coat
// has strength 0, which draws nothing. A coat alone needs no LOBE record. Both importers agree.
{
  const png = (rgba) => {
    const image = new PNG({ width: 4, height: 4 });
    for (let i = 0; i < 16; ++i) image.data.set(rgba(i), i * 4);
    return PNG.sync.write(image);
  };
  const doc = new Document();
  const buffer = doc.createBuffer();
  const scene = doc.createScene();
  const texture = (name, rgba) => doc.createTexture(name).setImage(png(rgba)).setMimeType('image/png');
  const strength = texture('Coat strength', (i) => [255 - i * 8, 0, 0, 255]);
  const gloss = texture('Coat gloss', (i) => [0, 128 + i * 8, 0, 255]);
  const peel = texture('Orange peel', (i) => [120 + i, 136 - i, 250, 255]);
  const extension = doc.createExtension(KHRMaterialsClearcoat);
  const paint = extension.createClearcoat().setClearcoatFactor(1).setClearcoatRoughnessFactor(0.25)
    .setClearcoatNormalScale(0.5).setClearcoatTexture(strength).setClearcoatRoughnessTexture(gloss)
    .setClearcoatNormalTexture(peel);
  const bare = extension.createClearcoat().setClearcoatFactor(0).setClearcoatTexture(strength);
  const coats = { Paint: paint, Varnish: extension.createClearcoat().setClearcoatFactor(0.5), Bare: bare };
  for (const [i, [name, coat]] of Object.entries(coats).entries()) {
    const m = doc.createMaterial(name).setBaseColorFactor([0.6, 0.05, 0.05, 1]).setRoughnessFactor(0.5)
      .setMetallicFactor(0).setExtension('KHR_materials_clearcoat', coat);
    scene.addChild(doc.createNode(name).setMesh(doc.createMesh().addPrimitive(sphere(doc, buffer).setMaterial(m)))
      .setTranslation([i * 1.25, 0.5, 0]));
  }
  const glb = join(dir, 'paint.glb'), pack = join(dir, 'paint.pack');
  await io.write(glb, doc);
  const result = await compileScene(glb, pack, { textures: 'fast' });
  const engine = readFileSync(pack), bytes = readFileSync(glb);
  assert.equal(section(engine), null, 'A coat alone writes no LOBE chunk');
  const records = readCoatChunk(section(engine, 'COAT'), 3, result.textures.length);
  assert.deepEqual(records.map(({ material }) => material), [0, 1], 'A coat of strength 0 has no record');
  const [painted, varnish] = records.map(({ coat }) => coat);
  assert.deepEqual([painted.coat, painted.coatRoughness, painted.coatNormalScale], [1, 0.25, 0.5]);
  assert.deepEqual([varnish.coat, varnish.coatRoughness, varnish.coatNormalScale, varnish.coatMap], [0.5, 0, 1, -1]);
  assert.equal(new Set(COAT_MAPS.map(({ field }) => painted[field])).size, 3, 'Three maps, three textures');
  for (const { field } of COAT_MAPS)
    assert(!/srgb/.test(result.textures[painted[field]].storedFormat), `${field} is linear`);
  // The browser importer, with pngjs for a decoder. Its texture order may differ, its values may not.
  globalThis.createImageBitmap = async (blob) => {
    const image = PNG.sync.read(Buffer.from(await blob.arrayBuffer()));
    return { width: image.width, height: image.height, pixels: image.data, close() {} };
  };
  globalThis.OffscreenCanvas = class {
    constructor(width, height) {
      let stored;
      this.getContext = () => ({
        clearRect() {},
        drawImage: (bitmap) => (stored = new Uint8ClampedArray(bitmap.pixels)),
        getImageData: () => ({ width, height, data: stored }),
      });
    }
  };
  const browser = await packGlb(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  delete globalThis.createImageBitmap;
  delete globalThis.OffscreenCanvas;
  const web = readCoatChunk(section(Buffer.from(browser.bytes), 'COAT'), 3, browser.textures.length);
  const named = (list, textures) => list.map(({ material, coat }) => ({ material, ...coat,
    ...Object.fromEntries(COAT_MAPS.map(({ field }) => [field, coat[field] < 0 ? null : textures[coat[field]].name])) }));
  assert.deepEqual(named(web, browser.textures), named(records, result.textures));
  assert.equal(section(Buffer.from(browser.bytes)), null);
  // Drawn, so neither report lists it. Control: a coat map on UV1 is listed by both.
  const raw = JSON.parse(bytes.subarray(20, 20 + bytes.readUInt32LE(12)).toString('utf8'));
  const inspect = (b) => JSON.stringify(inspectGlb(b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength)));
  assert(!JSON.stringify(foresee(raw).leftOut).includes('clear') && !inspect(bytes).includes('clearcoatTexture is not drawn'));
  assert(inspect(bytes).includes('Material lobe (KHR_materials_clearcoat)'), 'The viewer report marks the coat drawn');
  paint.getClearcoatNormalTextureInfo().setTexCoord(1);
  const second = join(dir, 'paint-uv1.glb');
  await io.write(second, doc);
  const moved = readFileSync(second);
  assert(inspect(moved).includes('KHR_materials_clearcoat.clearcoatNormalTexture is not drawn'));
  assert(foresee(JSON.parse(moved.subarray(20, 20 + moved.readUInt32LE(12)).toString('utf8'))).leftOut
    .some((x) => x.includes('KHR_materials_clearcoat.clearcoatNormalTexture')));
  // A coat map that shares an image with a colour map is refused by name.
  doc.getRoot().listMaterials()[0].setBaseColorTexture(strength);
  const shared = join(dir, 'paint-shared.glb');
  await io.write(shared, doc);
  await assert.rejects(compileScene(shared, join(dir, 'paint-shared.pack')),
    /Material 'Paint': MaterialLobes::coatMap shares an image with a colour map/);
  // Damaged chunks and invalid values are refused by name.
  const payload = section(engine, 'COAT');
  const damaged = (patch, why) => {
    const copy = Buffer.from(payload);
    patch(copy);
    assert.throws(() => readCoatChunk(copy, 3, result.textures.length), why);
  };
  assert.throws(() => readCoatChunk(payload.subarray(0, 3), 3, 9), /COAT v1: the chunk is shorter/);
  assert.throws(() => readCoatChunk(payload.subarray(0, payload.length - 4), 3, 9), /length does not match/);
  damaged((b) => b.writeUInt32LE(0, 0), /invalid record count/);
  damaged((b) => b.writeUInt32LE(7, 4), /material index/);
  damaged((b) => b.writeUInt32LE(0, 4 + 28), /repeated material/);
  damaged((b) => b.writeFloatLE(0, 8), /Material::coat/);
  damaged((b) => b.writeFloatLE(Number.NaN, 12), /coatRoughness/);
  damaged((b) => b.writeInt32LE(result.textures.length, 20), /past the texture count/);
  assert.throws(() => gltfLobes({ KHR_materials_clearcoat: { clearcoatFactor: 1, clearcoatRoughnessFactor: 2 } }, 'Bad'),
    /Material 'Bad': invalid KHR_materials_clearcoat.clearcoatRoughnessFactor/);
  assert.equal(gltfLobes({ KHR_materials_clearcoat: { clearcoatFactor: 0, clearcoatRoughnessFactor: 1 } }, 'None'), null);
  assert.equal(coatSection([{ name: 'Plain' }]), null);
  // The writer refuses a map that the reader would refuse, and one that would wrap to zero.
  for (const index of [1, 2 ** 32])
    assert.throws(() => coatSection([{ name: 'Lost', lobes: { ...neutralLobes(), coat: 1, coatRoughness: 0.1, coatNormalScale: 1, coatMap: index } }], 1),
      /Material 'Lost': MaterialLobes::coatMap is not a scene texture/);
  assert.throws(() => lobeSection([{ name: 'Lost', lobes: { ...neutralLobes(), transmission: 1, transmissionMap: 1 } }], 1),
    /Material 'Lost': MaterialLobes::transmissionMap is not a scene texture/);
}
// How a material gets wet: both importers read the custom property and write the same WETS chunk. Green grass that says
// nothing is an ordinary material.
{
  const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene();
  const says = { Lawn: 'foliage', Grass: undefined, Cloth: 'porous', Stone: 'automatic', Paint: 'sealed' };
  for (const [name, wetting] of Object.entries(says)) {
    const m = doc.createMaterial(name).setBaseColorFactor([0.1, 0.3, 0.05, 1]).setRoughnessFactor(0.9).setMetallicFactor(0);
    if (wetting) m.setExtras({ [WETTING_PROPERTY]: wetting, note: 'kept by the author' });
    scene.addChild(doc.createNode(name).setMesh(doc.createMesh().addPrimitive(sphere(doc, buffer, 0.5, 4, 8).setMaterial(m))));
  }
  const glb = join(dir, 'garden.glb'), pack = join(dir, 'garden.pack');
  await io.write(glb, doc);
  await compileScene(glb, pack);
  const { materials } = await readGeometry(glb);
  const bytes = readFileSync(glb), browser = await packGlb(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  const payload = section(readFileSync(pack), 'WETS'), records = readWettingChunk(payload, 5);
  assert.deepEqual(Object.fromEntries(records.map(({ material, wetting }) => [materials[material].name, wetting])),
    { Lawn: 'foliage', Cloth: 'porous', Paint: 'sealed' });
  assert.deepEqual(readWettingChunk(section(Buffer.from(browser.bytes), 'WETS'), 5).map(({ wetting }) => wetting), records.map(({ wetting }) => wetting));
  assert.equal(wettingSection([{ name: 'Plain' }, { name: 'Stone', wetting: 'automatic' }]), null, 'A scene that says nothing keeps its bytes');
  assert.throws(() => gltfWetting({ [WETTING_PROPERTY]: 'grass' }, 'Lawn', 'garden.glb'),
    /garden\.glb: Material 'Lawn': the custom property raysynapseWetting is "grass"\. Use automatic, sealed, porous or foliage\./);
  assert.throws(() => wettingSection([{ name: 'Lawn', wetting: 'grass' }]), /Material 'Lawn': invalid Material::wetting/);
  const damaged = (at, value, why) => {
    const copy = Buffer.from(payload);
    copy.writeUInt32LE(value, at);
    assert.throws(() => readWettingChunk(copy, 5), why);
  };
  assert.throws(() => readWettingChunk(payload.subarray(0, 8), 5), /length does not match/);
  damaged(0, 0, /invalid record count/);
  damaged(4, 5, /material index/);
  damaged(12, records[0].material, /repeated material/);
  damaged(8, 4, /invalid Material::wetting/);
}
// The base maps choose the UV set. A coat map on that set moves with it. One on another set has no
// coordinates left, so it is not drawn with the wrong ones.
{
  const doc = new Document(), buffer = doc.createBuffer();
  const attribute = (type, data) => doc.createAccessor().setBuffer(buffer).setType(type).setArray(new Float32Array(data));
  const texture = doc.createTexture('Any').setMimeType('image/png').setImage(PNG.sync.write(new PNG({ width: 1, height: 1 })));
  const coat = doc.createExtension(KHRMaterialsClearcoat).createClearcoat().setClearcoatFactor(1)
    .setClearcoatTexture(texture).setClearcoatNormalTexture(texture).setClearcoatRoughnessTexture(texture);
  const material = doc.createMaterial('Two sets').setBaseColorTexture(texture).setExtension('KHR_materials_clearcoat', coat);
  material.getBaseColorTextureInfo().setTexCoord(1);
  coat.getClearcoatNormalTextureInfo().setTexCoord(1);
  coat.getClearcoatRoughnessTextureInfo().setTexCoord(2);
  const primitive = doc.createPrimitive().setMaterial(material).setAttribute('POSITION', attribute('VEC3', [0, 0, 0, 1, 0, 0, 0, 1, 0]))
    .setAttribute('TEXCOORD_0', attribute('VEC2', [0, 0, 1, 0, 0, 1])).setAttribute('TEXCOORD_1', attribute('VEC2', [0, 0, 2, 0, 0, 2]));
  selectUVs([primitive]);
  const drawn = Object.fromEntries(COAT_MAPS.map((map) => [map.field, !!drawableLobeMap(material, map)]));
  assert.deepEqual(drawn, { coatMap: false, coatRoughnessMap: false, coatNormalMap: true });
}
// Rigs (compileRig, the starter's importer) draw lobe maps on UV0 too: the starter's robot with a
// sheen colour map, a sheen roughness map on UV1 and an anisotropy map. The colour map is sRGB.
{
  const robot = await io.read(new URL('examples/starter/template/models/robot.glb', root).pathname.replace(/^\/([A-Z]:)/, '$1'));
  const png = (rgba) => {
    const p = new PNG({ width: 4, height: 4 });
    for (let i = 0; i < 16; ++i) p.data.set(rgba, 4 * i);
    return PNG.sync.write(p);
  };
  const stripes = robot.createTexture('Stripes').setMimeType('image/png').setImage(png([255, 40, 40, 255]));
  const turn = robot.createTexture('Turn').setMimeType('image/png').setImage(png([128, 255, 255, 255]));
  const sheenExt = robot.createExtension(KHRMaterialsSheen), brushExt = robot.createExtension(KHRMaterialsAnisotropy);
  const [shell, cream] = robot.getRoot().listMaterials();
  const silk = sheenExt.createSheen().setSheenColorFactor([1, 1, 1]).setSheenColorTexture(stripes).setSheenRoughnessFactor(0.4)
    .setSheenRoughnessTexture(turn);
  silk.getSheenRoughnessTextureInfo().setTexCoord(1);
  shell.setExtension('KHR_materials_sheen', silk);
  cream.setExtension('KHR_materials_anisotropy', brushExt.createAnisotropy().setAnisotropyStrength(0.9).setAnisotropyTexture(turn));
  cream.setExtension('KHR_materials_clearcoat', robot.createExtension(KHRMaterialsClearcoat).createClearcoat()
    .setClearcoatFactor(1).setClearcoatRoughnessFactor(0.5).setClearcoatNormalTexture(turn));
  cream.setExtras({ [WETTING_PROPERTY]: 'porous' });
  const glb = join(dir, 'cloth-robot.glb'), rig = join(dir, 'cloth-robot.rig');
  await io.write(glb, robot);
  await compileRig(glb, rig);
  // The rig's embedded SCENE002 carries the LOBE chunk in its extension table.
  const tail = section(readFileSync(rig));
  assert(tail, 'The rig writes a LOBE chunk');
  const maps = recordMaps(tail);
  const field = (name) => LOBE_MAPS.findIndex((m) => m.field === name);
  const silkRecord = maps.find((r) => r.maps[field('sheenColourMap')] >= 0);
  const brushRecord = maps.find((r) => r.maps[field('anisotropyMap')] >= 0);
  assert(silkRecord && brushRecord && silkRecord !== brushRecord, `rig maps: ${JSON.stringify(maps)}`);
  assert.equal(silkRecord.maps[field('sheenRoughnessMap')], -1, 'The UV1 sheen roughness map is not drawn');
  const [varnish] = readCoatChunk(section(readFileSync(rig), 'COAT'), 64, 64);
  assert.equal(varnish.material, brushRecord.material);
  assert.deepEqual(readWettingChunk(section(readFileSync(rig), 'WETS'), 64), [{ material: brushRecord.material, wetting: 'porous' }]);
  assert.deepEqual([varnish.coat.coatRoughness, varnish.coat.coatNormalMap], [0.5, brushRecord.maps[field('anisotropyMap')]]);
  // Negative control: the colour and direction maps are different textures, so the two kinds stay apart.
  assert.notEqual(silkRecord.maps[field('sheenColourMap')], brushRecord.maps[field('anisotropyMap')]);
  assert(foresee(JSON.parse(readFileSync(glb).subarray(20, 20 + readFileSync(glb).readUInt32LE(12)).toString('utf8')))
    .leftOut.some((x) => x === 'the textures KHR_materials_sheen.sheenRoughnessTexture'), 'The UV1 map is listed');
}
writeFileSync(join(dir, 'lobes.json'), JSON.stringify({ fixtures: Object.keys(fixtures), materials: checked }));
console.log(`lobes: ${Object.keys(fixtures).length} fixtures, ${checked} lobed materials, both importers agree; ` +
  'five lobe maps drawn uncompressed and as UASTC, one on UV1 listed; clear coats with their three maps');
