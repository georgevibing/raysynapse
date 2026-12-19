import assert from 'node:assert/strict';
import { mkdirSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { dirname } from 'node:path';
import { pathToFileURL } from 'node:url';
import { lobeExtensionJson, readGeometry, textureName } from '../assets/geometry.mjs';
import { gltfLobes, LOBE_EXTENSIONS, neutralLobes } from '../assets/lobes.mjs';

const supported = new Set([
  'KHR_materials_emissive_strength',
  'KHR_materials_clearcoat',
  'KHR_materials_unlit',
  ...LOBE_EXTENSIONS,
]);
// Library names of the lobe fields other than the brush (anisotropy and rotation).
const LOBE_KEYS = ['transmission', 'ior', 'thickness', 'attenuationColour', 'attenuationDistance', 'sheenColour',
  'sheenRoughness', 'specular', 'specularColour'];
const lobeTextureGetters = ['getTransmissionTexture', 'getThicknessTexture', 'getSheenColorTexture',
  'getSheenRoughnessTexture', 'getSpecularTexture', 'getSpecularColorTexture', 'getAnisotropyTexture'];

function extraFactors(source, name, surfaceFiltering) {
  for (const ext of source.listExtensions()) {
    assert(supported.has(ext.extensionName), `${name}: unsupported ${ext.extensionName}`);
  }
  const coat = source.getExtension('KHR_materials_clearcoat');
  const brush = source.getExtension('KHR_materials_anisotropy');
  assert(
    !coat?.getClearcoatTexture() &&
      !coat?.getClearcoatRoughnessTexture() &&
      !coat?.getClearcoatNormalTexture() &&
      !coat?.getClearcoatRoughnessFactor() &&
      !brush?.getAnisotropyTexture(),
    `${name}: bake to scalar coat strength, anisotropy and rotation`,
  );
  for (const ext of source.listExtensions())
    for (const getter of lobeTextureGetters)
      assert(!ext[getter]?.(), `${name}: ${ext.extensionName} textures are not drawn. Bake them to factors`);
  // Lobe fields that differ from the default. 0 means an infinite attenuation distance.
  const lobes = gltfLobes(lobeExtensionJson(source), name) ?? neutralLobes();
  const neutral = neutralLobes();
  const extraLobes = {};
  for (const key of LOBE_KEYS)
    if (JSON.stringify(lobes[key]) !== JSON.stringify(neutral[key]))
      extraLobes[key] = key === 'attenuationDistance' && lobes[key] === Infinity ? 0 : lobes[key];
  assert(!source.getEmissiveTexture(), `${name}: bake emissive textures to constant radiance`);
  const ao = source.getOcclusionTextureInfo();
  assert(
    surfaceFiltering ||
      !ao ||
      (ao.getTexCoord() === 0 &&
        !ao.getExtension('KHR_texture_transform') &&
        source.getOcclusionTexture() === source.getMetallicRoughnessTexture() &&
        source.getOcclusionStrength() === 1),
    `${name}: pack full-strength occlusion into ORM red on UV0`,
  );
  return {
    coat: coat?.getClearcoatFactor() ?? 0,
    anisotropy: brush?.getAnisotropyStrength() ?? 0,
    rotation: brush?.getAnisotropyRotation() ?? 0,
    unlit: !!source.getExtension('KHR_materials_unlit'),
    ...extraLobes,
  };
}

function uniqueName(name, names) {
  assert(name && Buffer.byteLength(name) <= 4096 && !name.includes('\0'), 'Invalid name');
  assert(!names.has(name), `Duplicate name: ${name}`);
  names.add(name);
  return name;
}

// Create one collector per source. Consume final, adjusted factors and texture
// names without decoding the document a second time or extending the pack ABI.
export function collectMaterials({ project, scene }) {
  for (const key of [project, scene]) {
    assert(
      typeof key === 'string' && /^[a-z][a-z0-9._-]{0,79}$/.test(key) && !key.endsWith('.'),
      'Invalid project or scene ID',
    );
  }
  const names = new Set();
  const records = [];
  let maps;
  function describeMaterial(source, record, textures, { surfaceFiltering = false } = {}) {
    assert(!maps || maps === textures, 'Use one material collector per scene');
    maps = textures;
    uniqueName(record.name, names);
    records.push({ source, record, extra: extraFactors(source, record.name, surfaceFiltering) });
  }

  function serialize() {
    assert(records.length && records.length <= 16384, 'Invalid material count');
    const ids = new Set();
    const images = maps.map((texture, i) => uniqueName(textureName(texture, i), ids));
    const colours = new Set(records.map(({ record }) => record.maps[0]));
    const materials = Object.create(null);
    for (const { source, record, extra } of records) {
      const { name, factors, blend, both } = record;
      const [albedo, normal, orm] = record.maps.map((index, i) => {
        if (index === -1) return '';
        assert(Number.isInteger(index) && images[index], `${name}: invalid map`);
        assert(!i || !colours.has(index), `${name}: split sRGB and linear maps`);
        return images[index];
      });
      const base = factors.slice(0, 4);
      const emissive = factors.slice(4, 7);
      const [roughness, metallic, normalScale, threshold] = factors.slice(7);
      const masked = threshold > 0 || source.getAlphaMode() === 'MASK';
      const cutoff = masked ? threshold : source.getAlphaCutoff();
      const bounded = (x, max = 1) => Number.isFinite(x) && x >= 0 && x <= max;
      assert(
        [...base, roughness, metallic, threshold, cutoff, extra.coat, extra.anisotropy].every((v) =>
          bounded(v),
        ) &&
          bounded(normalScale, 8) &&
          emissive.every((v) => bounded(v, 65504)) &&
          Number.isFinite(Math.fround(extra.rotation)) &&
          typeof both === 'boolean' &&
          typeof blend === 'boolean',
        `${name}: invalid material factors`,
      );
      materials[name] = {
        base,
        emissive,
        roughness,
        metallic,
        normalScale,
        ...extra,
        alpha: blend ? 'blend' : masked ? 'mask' : 'opaque',
        cutoff,
        doubleSided: both,
        albedo,
        normal,
        orm,
      };
    }
    // engine.materials.v2 adds the lobe fields. Without them the library stays v1.
    const lobed = records.some(({ extra }) => LOBE_KEYS.some((key) => key in extra));
    const text = JSON.stringify(
      { format: lobed ? 'engine.materials.v2' : 'engine.materials.v1', project, scene, materials },
      null,
      2,
    );
    assert(Buffer.byteLength(text) <= 1024 * 1024, 'Material library exceeds 1 MiB');
    return text;
  }
  return { describeMaterial, serialize };
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2);
  const mode = args.length === 5 ? args.pop() : undefined;
  const surfaceFiltering = mode === '--surface-filtering';
  const basisSource = mode === '--basis' ? 'ktx2' : mode === '--png' ? 'png' : 'ask';
  const [input, output, project, scene, ...extra] = args;
  assert(
    input && output && scene && !extra.length && (!mode || surfaceFiltering || basisSource !== 'ask'),
    'Usage: node from-gltf.mjs model.glb out/look.materials.json project scene [--surface-filtering|--basis|--png]',
  );
  const library = collectMaterials({ project, scene });
  await readGeometry(input, { ...library, surfaceFiltering, basisSource });
  const text = library.serialize();
  mkdirSync(dirname(output), { recursive: true });
  const temp = `${output}.${process.pid}.tmp`;
  try {
    writeFileSync(temp, text);
    renameSync(temp, output);
  } finally {
    rmSync(temp, { force: true });
  }
}
