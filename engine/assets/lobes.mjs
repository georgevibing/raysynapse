// SPDX-License-Identifier: MIT
// glTF material lobes (render::MaterialLobes) from extension JSON, and their optional
// pack section. No dependencies, so a browser importer can share the same rules.
//
// Factors only. The lobe textures (transmissionTexture, thicknessTexture, sheenColorTexture,
// sheenRoughnessTexture, specularTexture, specularColorTexture, anisotropyTexture) are not
// drawn: lobeTextures() names them so an import report can list them.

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
export const LOBES_MAGIC = 'LOBES001';

export function neutralLobes() {
  return {
    transmission: 0, ior: 1.5, thickness: 0, attenuationColour: [1, 1, 1], attenuationDistance: Infinity,
    sheenColour: [0, 0, 0], sheenRoughness: 0, specular: 1, specularColour: [1, 1, 1], anisotropy: 0,
    anisotropyRotation: 0,
  };
}

// Mirrors MaterialLobes::active() in engine/render/lobes.hpp.
export function lobesActive(l) {
  return l.transmission > 0 || l.ior !== 1.5 || l.sheenColour.some((x) => x !== 0) || l.specular !== 1 ||
    l.specularColour.some((x) => x !== 1) || l.anisotropy > 0;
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
  return l;
}

// glTF material extensions to lobes, or null when every lobe is neutral. Invalid values
// throw naming the file when given, the material and the glTF property.
export function gltfLobes(extensions, material, file) {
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
  return any && lobesActive(l) ? validateLobes(l, material) : null;
}

// The lobe texture slots a material sets, as 'extension.property' names.
export function lobeTextures(extensions) {
  const slots = {
    KHR_materials_transmission: ['transmissionTexture'],
    KHR_materials_volume: ['thicknessTexture'],
    KHR_materials_sheen: ['sheenColorTexture', 'sheenRoughnessTexture'],
    KHR_materials_specular: ['specularTexture', 'specularColorTexture'],
    KHR_materials_anisotropy: ['anisotropyTexture'],
  };
  if (!isObject(extensions)) return [];
  const out = [];
  for (const [ext, names] of Object.entries(slots))
    for (const name of names) if (isObject(extensions[ext]) && extensions[ext][name] !== undefined) out.push(`${ext}.${name}`);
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

// The optional trailing section: magic, record count, then per record the material index
// and 17 floats. Empty when no material has lobes, so older packs stay byte-identical.
export function lobeSection(materials) {
  const records = materials.flatMap((m, i) => (m.lobes ? [[i, validateLobes(m.lobes, m.name)]] : []));
  if (!records.length) return new Uint8Array(0);
  const bytes = new Uint8Array(12 + records.length * (4 + 17 * 4));
  const view = new DataView(bytes.buffer);
  for (let i = 0; i < 8; ++i) bytes[i] = LOBES_MAGIC.charCodeAt(i);
  view.setUint32(8, records.length, true);
  let at = 12;
  for (const [index, l] of records) {
    view.setUint32(at, index, true);
    at += 4;
    for (const x of lobeFloats(l)) {
      view.setFloat32(at, x, true);
      at += 4;
    }
  }
  return bytes;
}
