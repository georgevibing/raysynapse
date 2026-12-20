// SPDX-License-Identifier: MIT
// glTF material lobes (render::MaterialLobes) from extension JSON, and their optional
// LOBE pack chunk. No dependencies, so a browser importer can share the same rules.
//
// Factors, and the lobe textures an importer resolves to pack textures (LOBE_MAPS). The
// thickness texture is not drawn: lobeTextures() names it, and any map an importer could not
// resolve, so an import report can list them.

export const LOBE_EXTENSIONS = [
  'KHR_materials_transmission',
  'KHR_materials_volume',
  'KHR_materials_ior',
  'KHR_materials_sheen',
  'KHR_materials_specular',
  'KHR_materials_anisotropy',
];

// Wire order after the material index, 17 floats. attenuationDistance 0 means infinite.
export const LOBE_FIELDS = [
  'transmission', 'ior', 'thickness', 'attenuationColour', 'attenuationDistance', 'sheenColour',
  'sheenRoughness', 'specular', 'specularColour', 'anisotropy', 'anisotropyRotation',
];
// The optional LOBE chunk of the SCENE002 extension table, version 1 (see lobeSection).
export const LOBE_TAG = 'LOBE';
export const LOBE_VERSION = 1;
export const LOBE_RECORD_BYTES = 4 + 17 * 4 + 6 * 4;
// MaterialLobes map fields, their glTF texture slots and how they are sampled: srgb colour in
// RGB, linear data, or a linear alpha channel that either encoding keeps.
export const LOBE_MAPS = [
  { field: 'transmissionMap', ext: 'KHR_materials_transmission', slot: 'transmissionTexture', kind: 'linear' },
  { field: 'sheenColourMap', ext: 'KHR_materials_sheen', slot: 'sheenColorTexture', kind: 'srgb' },
  { field: 'sheenRoughnessMap', ext: 'KHR_materials_sheen', slot: 'sheenRoughnessTexture', kind: 'alpha' },
  { field: 'anisotropyMap', ext: 'KHR_materials_anisotropy', slot: 'anisotropyTexture', kind: 'linear' },
  { field: 'specularMap', ext: 'KHR_materials_specular', slot: 'specularTexture', kind: 'alpha' },
  { field: 'specularColourMap', ext: 'KHR_materials_specular', slot: 'specularColorTexture', kind: 'srgb' },
];

export function neutralLobes() {
  return {
    transmission: 0, ior: 1.5, thickness: 0, attenuationColour: [1, 1, 1], attenuationDistance: Infinity,
    sheenColour: [0, 0, 0], sheenRoughness: 0, specular: 1, specularColour: [1, 1, 1], anisotropy: 0,
    anisotropyRotation: 0, transmissionMap: -1, sheenColourMap: -1, sheenRoughnessMap: -1, anisotropyMap: -1,
    specularMap: -1, specularColourMap: -1,
  };
}
const mapOf = (l, field) => l[field] ?? -1;

// Mirrors MaterialLobes::active() in engine/render/lobes.hpp.
export function lobesActive(l) {
  return l.transmission > 0 || l.ior !== 1.5 || l.sheenColour.some((x) => x !== 0) || l.specular !== 1 ||
    l.specularColour.some((x) => x !== 1) || l.anisotropy > 0 || mapOf(l, 'specularMap') >= 0 ||
    mapOf(l, 'specularColourMap') >= 0;
}

const unit = (x) => Number.isFinite(x) && x >= 0 && x <= 1;
const isObject = (x) => x !== null && typeof x === 'object' && !Array.isArray(x);

// Mirrors lobes::validate. Throws naming the material and the field.
export function validateLobes(l, material) {
  const fail = (field) => {
    throw new Error(`Material '${material}': invalid MaterialLobes::${field}`);
  };
  if (!unit(l.transmission)) fail('transmission (0-1)');
  if (!(l.ior >= 1 && l.ior <= 5)) fail('ior (1-5)');
  if (!(l.thickness >= 0 && l.thickness <= 1000)) fail('thickness (0-1000 mesh units)');
  if (!l.attenuationColour.every(unit)) fail('attenuationColour (each 0-1)');
  if (!(l.attenuationDistance > 0)) fail('attenuationDistance (> 0 metres)');
  if (!l.sheenColour.every(unit)) fail('sheenColour (each 0-1)');
  if (!unit(l.sheenRoughness)) fail('sheenRoughness (0-1)');
  if (!unit(l.specular)) fail('specular (0-1)');
  if (!l.specularColour.every(unit)) fail('specularColour (each 0-1)');
  if (!unit(l.anisotropy)) fail('anisotropy (0-1)');
  if (!Number.isFinite(l.anisotropyRotation)) fail('anisotropyRotation (finite radians)');
  for (const { field } of LOBE_MAPS) if (!Number.isInteger(mapOf(l, field)) || mapOf(l, field) < -1) fail(`${field} (-1 or a texture)`);
  return l;
}

// glTF material extensions to lobes, or null when every lobe is neutral. Invalid values
// throw naming the file when given, the material and the glTF property. `resolve(info, map)`
// returns the pack texture of a glTF textureInfo for a LOBE_MAPS entry, or -1 to leave it
// undrawn. Without it no map is resolved.
export function gltfLobes(extensions, material, file, resolve) {
  if (!isObject(extensions)) return null;
  const l = neutralLobes();
  const read = (ext, key, fallback, check) => {
    const value = extensions[ext][key] ?? fallback;
    if (!check(value)) throw new Error(`${file ? `${file}: ` : ''}Material '${material}': invalid ${ext}.${key}`);
    return value;
  };
  const colour = (x) => Array.isArray(x) && x.length === 3 && x.every(unit);
  const number = (x) => typeof x === 'number' && Number.isFinite(x);
  let any = false;
  if (isObject(extensions.KHR_materials_transmission)) {
    l.transmission = read('KHR_materials_transmission', 'transmissionFactor', 0, unit);
    any = true;
  }
  if (isObject(extensions.KHR_materials_ior)) {
    // glTF allows 0 for "infinite" index. Clamp the stored index to the supported 1-5.
    const ior = read('KHR_materials_ior', 'ior', 1.5, (x) => number(x) && (x === 0 || x >= 1));
    l.ior = ior === 0 ? 5 : Math.min(ior, 5);
    any = true;
  }
  if (isObject(extensions.KHR_materials_volume)) {
    l.thickness = Math.min(read('KHR_materials_volume', 'thicknessFactor', 0, (x) => number(x) && x >= 0), 1000);
    l.attenuationColour = [...read('KHR_materials_volume', 'attenuationColor', [1, 1, 1], colour)];
    l.attenuationDistance = read('KHR_materials_volume', 'attenuationDistance', Infinity,
      (x) => x === Infinity || (number(x) && x > 0));
    any = true;
  }
  if (isObject(extensions.KHR_materials_sheen)) {
    l.sheenColour = [...read('KHR_materials_sheen', 'sheenColorFactor', [0, 0, 0], colour)];
    l.sheenRoughness = read('KHR_materials_sheen', 'sheenRoughnessFactor', 0, unit);
    any = true;
  }
  if (isObject(extensions.KHR_materials_specular)) {
    l.specular = read('KHR_materials_specular', 'specularFactor', 1, unit);
    // The glTF colour may exceed 1. F0 is clamped to 1 anyway, so clamp the stored factor.
    const tint = read('KHR_materials_specular', 'specularColorFactor', [1, 1, 1],
      (x) => Array.isArray(x) && x.length === 3 && x.every((c) => number(c) && c >= 0));
    l.specularColour = tint.map((c) => Math.min(c, 1));
    any = true;
  }
  if (isObject(extensions.KHR_materials_anisotropy)) {
    l.anisotropy = read('KHR_materials_anisotropy', 'anisotropyStrength', 0, unit);
    l.anisotropyRotation = read('KHR_materials_anisotropy', 'anisotropyRotation', 0, number);
    any = true;
  }
  if (resolve)
    for (const map of LOBE_MAPS) {
      const info = isObject(extensions[map.ext]) ? extensions[map.ext][map.slot] : undefined;
      if (info !== undefined) l[map.field] = resolve(info, map);
    }
  return any && lobesActive(l) ? validateLobes(l, material) : null;
}
// The glTF slots of the maps a lobe record draws, for an import report.
export function drawnLobeMaps(l) {
  return l ? LOBE_MAPS.filter(({ field }) => mapOf(l, field) >= 0).map(({ ext, slot }) => `${ext}.${slot}`) : [];
}

// The lobe texture slots a material sets, as 'extension.property' names. Pass the material's
// lobes to leave out the maps it draws.
export function lobeTextures(extensions, lobes) {
  const slots = {
    KHR_materials_transmission: ['transmissionTexture'],
    KHR_materials_volume: ['thicknessTexture'],
    KHR_materials_sheen: ['sheenColorTexture', 'sheenRoughnessTexture'],
    KHR_materials_specular: ['specularTexture', 'specularColorTexture'],
    KHR_materials_anisotropy: ['anisotropyTexture'],
  };
  if (!isObject(extensions)) return [];
  const out = [];
  const drawn = new Set(drawnLobeMaps(lobes));
  for (const [ext, names] of Object.entries(slots))
    for (const name of names)
      if (isObject(extensions[ext]) && extensions[ext][name] !== undefined && !drawn.has(`${ext}.${name}`))
        out.push(`${ext}.${name}`);
  return out;
}

// The 17 floats of one record.
export function lobeFloats(l) {
  return [
    l.transmission, l.ior, l.thickness, ...l.attenuationColour,
    l.attenuationDistance === Infinity ? 0 : l.attenuationDistance, ...l.sheenColour, l.sheenRoughness, l.specular,
    ...l.specularColour, l.anisotropy, l.anisotropyRotation,
  ];
}

// The LOBE extension chunk, or null when no material has lobes, so packs without lobes keep
// their bytes. Optional (flags 0): a reader that does not know it draws the base material.
// Payload, version 1: uint32 record count, then per record the uint32 material index, the 17
// floats of lobeFloats and the six LOBE_MAPS texture indices (int32, -1 for none).
export function lobeSection(materials) {
  const records = materials.flatMap((m, i) => (m.lobes ? [[i, validateLobes(m.lobes, m.name)]] : []));
  if (!records.length) return null;
  const bytes = new Uint8Array(4 + records.length * LOBE_RECORD_BYTES);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, records.length, true);
  let at = 4;
  for (const [index, l] of records) {
    view.setUint32(at, index, true);
    at += 4;
    for (const x of lobeFloats(l)) {
      view.setFloat32(at, x, true);
      at += 4;
    }
    for (const { field } of LOBE_MAPS) {
      view.setInt32(at, mapOf(l, field), true);
      at += 4;
    }
  }
  return { tag: LOBE_TAG, version: LOBE_VERSION, flags: 0, bytes };
}

// Reads a LOBE chunk payload of version 1 into [{ material, lobes }], validated as the C++
// reader does: exact length, material indices below materialCount without repeats, map
// indices below textureCount and factors within lobes::validate. Throws naming the problem.
export function readLobeChunk(bytes, materialCount, textureCount) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const fail = (why) => {
    throw new Error(`LOBE v${LOBE_VERSION}: ${why}`);
  };
  if (bytes.byteLength < 4) fail('the chunk is shorter than its record count');
  const count = view.getUint32(0, true);
  if (count < 1 || count > materialCount) fail('invalid record count');
  if (bytes.byteLength !== 4 + count * LOBE_RECORD_BYTES) fail('the chunk length does not match its records');
  const seen = new Set();
  const out = [];
  let at = 4;
  const f = () => {
    const x = view.getFloat32(at, true);
    at += 4;
    return x;
  };
  for (let r = 0; r < count; ++r) {
    const material = view.getUint32(at, true);
    at += 4;
    if (material >= materialCount) fail('material index past the material count');
    if (seen.has(material)) fail('repeated material');
    seen.add(material);
    const l = neutralLobes();
    l.transmission = f();
    l.ior = f();
    l.thickness = f();
    l.attenuationColour = [f(), f(), f()];
    const distance = f();
    l.attenuationDistance = distance === 0 ? Infinity : distance;
    l.sheenColour = [f(), f(), f()];
    l.sheenRoughness = f();
    l.specular = f();
    l.specularColour = [f(), f(), f()];
    l.anisotropy = f();
    l.anisotropyRotation = f();
    for (const { field } of LOBE_MAPS) {
      l[field] = view.getInt32(at, true);
      at += 4;
      if (l[field] < -1 || l[field] >= textureCount) fail('lobe map index past the texture count');
    }
    out.push({ material, lobes: validateLobes(l, String(material)) });
  }
  return out;
}
