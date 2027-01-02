// SPDX-License-Identifier: MIT
// glTF material lobes (render::MaterialLobes) and clear coat from extension JSON, how a material gets wet from its custom
// properties, and their optional LOBE, COAT and WETS pack chunks. No dependencies, so a browser importer can share the
// rules.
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
  'KHR_materials_clearcoat',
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
// The optional COAT chunk, version 1: the clear coat of materials that have one. Three floats after
// the material index (Material::coat, MaterialLobes::coatRoughness and coatNormalScale), then
// the three COAT_MAPS. A reader without it draws the material uncoated.
export const COAT_TAG = 'COAT';
export const COAT_VERSION = 1;
export const COAT_MAPS = [
  { field: 'coatMap', ext: 'KHR_materials_clearcoat', slot: 'clearcoatTexture', kind: 'linear' },
  { field: 'coatRoughnessMap', ext: 'KHR_materials_clearcoat', slot: 'clearcoatRoughnessTexture', kind: 'linear' },
  { field: 'coatNormalMap', ext: 'KHR_materials_clearcoat', slot: 'clearcoatNormalTexture', kind: 'linear' },
];
export const COAT_RECORD_BYTES = 4 + 3 * 4 + 3 * 4;
// The optional WETS chunk, version 1: the materials with a render::Wetting other than the first. A reader without it
// draws them as `automatic`.
export const WETTING_TAG = 'WETS';
export const WETTING_VERSION = 1;
export const WETTING_RECORD_BYTES = 8;
export const WETTING_PROPERTY = 'raysynapseWetting'; // The custom property, in the extras of a glTF material.
export const WETTINGS = ['automatic', 'sealed', 'porous', 'foliage']; // In the order of render::Wetting.
// Every map an importer resolves for a material.
export const MATERIAL_MAPS = [...LOBE_MAPS, ...COAT_MAPS];

export function neutralLobes() {
  return {
    transmission: 0, ior: 1.5, thickness: 0, attenuationColour: [1, 1, 1], attenuationDistance: Infinity,
    sheenColour: [0, 0, 0], sheenRoughness: 0, specular: 1, specularColour: [1, 1, 1], anisotropy: 0,
    anisotropyRotation: 0, transmissionMap: -1, sheenColourMap: -1, sheenRoughnessMap: -1, anisotropyMap: -1,
    specularMap: -1, specularColourMap: -1,
  };
}
const mapOf = (l, field) => l[field] ?? -1;

// A lobe record carries a clear coat as coat (0-1), coatRoughness, coatNormalScale and its maps,
// only when the material has one.
export const coatActive = (l) => (l?.coat ?? 0) > 0;
// Mirrors MaterialLobes::active() in raysynapse/render/lobes.hpp, without the coat.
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
  return coatActive(l) ? validateCoat(l, material) : l;
}
export function validateCoat(l, material) {
  const fail = (field) => {
    throw new Error(`Material '${material}': invalid ${field}`);
  };
  if (!unit(l.coat) || l.coat === 0) fail('Material::coat (above 0, at most 1)');
  if (!unit(l.coatRoughness)) fail('MaterialLobes::coatRoughness (0-1)');
  if (!(Math.abs(l.coatNormalScale) <= 1000)) fail('MaterialLobes::coatNormalScale (-1000 to 1000)');
  for (const { field } of COAT_MAPS)
    if (!Number.isInteger(mapOf(l, field)) || mapOf(l, field) < -1) fail(`MaterialLobes::${field} (-1 or a texture)`);
  return l;
}

// glTF material extensions to lobes, or null when every lobe is neutral. Invalid values
// throw naming the file when given, the material and the glTF property. `resolve(info, map)`
// returns the pack texture of a glTF textureInfo for a MATERIAL_MAPS entry, or -1 to leave it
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
  if (isObject(extensions.KHR_materials_clearcoat)) {
    const strength = read('KHR_materials_clearcoat', 'clearcoatFactor', 0, unit);
    const roughness = read('KHR_materials_clearcoat', 'clearcoatRoughnessFactor', 0, unit);
    if (strength > 0) {
      const scale = extensions.KHR_materials_clearcoat.clearcoatNormalTexture?.scale ?? 1;
      if (!number(scale) || Math.abs(scale) > 1000)
        throw new Error(`${file ? `${file}: ` : ''}Material '${material}': invalid KHR_materials_clearcoat.clearcoatNormalTexture.scale`);
      Object.assign(l, { coat: strength, coatRoughness: roughness, coatNormalScale: scale });
      for (const { field } of COAT_MAPS) l[field] = -1;
      any = true;
    }
  }
  if (resolve)
    for (const map of coatActive(l) ? MATERIAL_MAPS : LOBE_MAPS) {
      const info = isObject(extensions[map.ext]) ? extensions[map.ext][map.slot] : undefined;
      if (info !== undefined) l[map.field] = resolve(info, map);
    }
  return any && (lobesActive(l) || coatActive(l)) ? validateLobes(l, material) : null;
}
// The glTF slots of the maps a lobe record draws, for an import report.
export function drawnLobeMaps(l) {
  return l ? MATERIAL_MAPS.filter(({ field }) => mapOf(l, field) >= 0).map(({ ext, slot }) => `${ext}.${slot}`) : [];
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
  // A coat of strength 0 draws nothing, with or without its maps.
  if (extensions.KHR_materials_clearcoat?.clearcoatFactor > 0) slots.KHR_materials_clearcoat = COAT_MAPS.map((m) => m.slot);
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
export function lobeSection(materials, textureCount = Infinity) {
  // A material with a coat alone has no record here.
  const records = materials.flatMap((m, i) =>
    (m.lobes && (lobesActive(m.lobes) || !coatActive(m.lobes)) ? [[i, validateLobes(m.lobes, m.name)]] : []));
  if (!records.length) return null;
  const bytes = new Uint8Array(4 + records.length * LOBE_RECORD_BYTES);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, records.length, true);
  let at = 4;
  for (const [index, l] of records) {
    for (const { field } of LOBE_MAPS)
      if (mapOf(l, field) >= textureCount)
        throw new Error(`Material '${materials[index].name}': MaterialLobes::${field} is not a scene texture`);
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

// The COAT extension chunk, or null when no material has a clear coat. Optional like LOBE.
// Payload, version 1: uint32 record count, then per record the uint32 material index, three
// floats (strength, roughness, normal scale) and the three COAT_MAPS texture indices (int32,
// -1 for none).
export function coatSection(materials, textureCount = Infinity) {
  const records = materials.flatMap((m, i) => (coatActive(m.lobes) ? [[i, validateCoat(m.lobes, m.name)]] : []));
  if (!records.length) return null;
  const bytes = new Uint8Array(4 + records.length * COAT_RECORD_BYTES);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, records.length, true);
  records.forEach(([index, l], r) => {
    for (const { field } of COAT_MAPS)
      if (mapOf(l, field) >= textureCount)
        throw new Error(`Material '${materials[index].name}': MaterialLobes::${field} is not a scene texture`);
    const at = 4 + r * COAT_RECORD_BYTES;
    view.setUint32(at, index, true);
    [l.coat, l.coatRoughness, l.coatNormalScale].forEach((x, k) => view.setFloat32(at + 4 + k * 4, x, true));
    COAT_MAPS.forEach(({ field }, k) => view.setInt32(at + 16 + k * 4, mapOf(l, field), true));
  });
  return { tag: COAT_TAG, version: COAT_VERSION, flags: 0, bytes };
}

// What a glTF material says about water: one of WETTINGS, or undefined when it says nothing.
export function gltfWetting(extras, material, file) {
  const stated = extras?.[WETTING_PROPERTY];
  if (stated === undefined || stated === WETTINGS[0]) return undefined;
  if (!WETTINGS.includes(stated))
    throw new Error(`${file ? `${file}: ` : ''}Material '${material}': the custom property ${WETTING_PROPERTY} is ${JSON.stringify(stated)}. Use ${WETTINGS.slice(0, -1).join(', ')} or ${WETTINGS.at(-1)}.`);
  return stated;
}

// The WETS extension chunk from the `wetting` of materials, or null when none has one. Optional (flags 0). Payload,
// version 1: uint32 record count, then per record the uint32 material index and the uint32 render::Wetting, 1 to 3.
export function wettingSection(materials) {
  const records = materials.flatMap(({ name, wetting = WETTINGS[0] }, i) => {
    const value = WETTINGS.indexOf(wetting);
    if (value < 0) throw new Error(`Material '${name}': invalid Material::wetting`);
    return value ? [[i, value]] : [];
  });
  if (!records.length) return null;
  const bytes = new Uint8Array(4 + records.length * WETTING_RECORD_BYTES);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, records.length, true);
  records.flat().forEach((x, i) => view.setUint32(4 + i * 4, x, true));
  return { tag: WETTING_TAG, version: WETTING_VERSION, flags: 0, bytes };
}

// Reads a WETS chunk payload of version 1 into [{ material, wetting }], as the C++ reader does.
export function readWettingChunk(bytes, materialCount) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const fail = (why) => {
    throw new Error(`${WETTING_TAG} v${WETTING_VERSION}: ${why}`);
  };
  if (bytes.byteLength < 4) fail('the chunk is shorter than its record count');
  const count = view.getUint32(0, true);
  if (count < 1 || count > materialCount) fail('invalid record count');
  if (bytes.byteLength !== 4 + count * WETTING_RECORD_BYTES) fail('the chunk length does not match its records');
  const seen = new Set();
  return Array.from({ length: count }, (_, r) => {
    const material = view.getUint32(4 + r * WETTING_RECORD_BYTES, true);
    const value = view.getUint32(8 + r * WETTING_RECORD_BYTES, true);
    if (material >= materialCount) fail('material index past the material count');
    if (seen.has(material)) fail('repeated material');
    seen.add(material);
    if (value < 1 || value >= WETTINGS.length) fail('invalid Material::wetting');
    return { material, wetting: WETTINGS[value] };
  });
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

// Reads a COAT chunk payload of version 1 into [{ material, coat }], as the C++ reader does.
// `coat` holds the fields a lobe record adds for a clear coat.
export function readCoatChunk(bytes, materialCount, textureCount) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const fail = (why) => {
    throw new Error(`COAT v${COAT_VERSION}: ${why}`);
  };
  if (bytes.byteLength < 4) fail('the chunk is shorter than its record count');
  const count = view.getUint32(0, true);
  if (count < 1 || count > materialCount) fail('invalid record count');
  if (bytes.byteLength !== 4 + count * COAT_RECORD_BYTES) fail('the chunk length does not match its records');
  const seen = new Set();
  return Array.from({ length: count }, (_, r) => {
    const at = 4 + r * COAT_RECORD_BYTES;
    const material = view.getUint32(at, true);
    if (material >= materialCount) fail('material index past the material count');
    if (seen.has(material)) fail('repeated material');
    seen.add(material);
    const [coat, coatRoughness, coatNormalScale] = [0, 1, 2].map((k) => view.getFloat32(at + 4 + k * 4, true));
    const l = { coat, coatRoughness, coatNormalScale };
    COAT_MAPS.forEach(({ field }, k) => {
      l[field] = view.getInt32(at + 16 + k * 4, true);
      if (l[field] < -1 || l[field] >= textureCount) fail('coat map index past the texture count');
    });
    return { material, coat: validateCoat(l, String(material)) };
  });
}
