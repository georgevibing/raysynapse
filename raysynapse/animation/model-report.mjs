// SPDX-License-Identifier: MIT
// What importing a model keeps, changes and refuses, in the words every tool prints. This
// file has no dependencies, so the same answer is shown by a build, a command line and a page.
//   foresee(json)          what the import will do, from the glTF JSON alone
//   report(name, result)   the lines after an import
//   failure(name, error)   the lines after a refusal, ending with what to do

const HELP = [
  [/ENOENT/, 'Check the file name.'],
  [/mirrored or singular/i, 'In Blender select the object, press Ctrl+A and apply All Transforms, then export again.'],
  [/draco/i, 'Export again without Draco compression.'],
  [/different texture mappings/i, 'Connect one Mapping node to every texture of that material, or bake the textures onto one UV layout.'],
  [/texture transform|UV set|TEXCOORD/i, 'Export with one UV map for all the textures of a material.'],
  [/TRIANGLES|triangle/i, 'Export triangle meshes. Points and lines are not supported.'],
  [/ktx2|basis/i, 'Re-export the KTX2 texture with Basis ETC1S or UASTC, or export as PNG or JPEG.'],
  [/webp|image/i, 'Export textures as PNG or JPEG.'],
  [/typed array|Invalid glTF|JSON|magic|glb|bounds of the DataView/i, 'The file is damaged or is not a GLB. Export it again as glTF Binary (.glb).'],
];
export const advise = (message) =>
  HELP.find(([pattern]) => pattern.test(message))?.[1] ?? 'Export a plain triangle mesh as glTF Binary (.glb) and try again.';

export const NOTES = {
  skeleton: 'It has no animation, so it stands in its rest pose. Export its actions with it to play them, or import it with --animated to keep its skeleton.',
  animation: 'Its animation was skipped.',
  shapes: 'Its shape keys were skipped. They need a skeleton, or an animation that moves them.',
  living: 'It has no animation of its own. Its skeleton and shape keys are kept for its face, its loose parts and the clips of another model.',
  occlusion: 'Its occlusion map was skipped. Put it on the same UV map as the other textures, without a texture offset or scale.',
  glow: 'Its glow texture was skipped. Put it on the same UV map as the other textures as a PNG, JPEG or WebP, or give glowing parts their own material with a plain emission colour.',
  glowColour: 'Its glow texture has several colours. The game keeps the pattern and shows it in their average colour. Give each glow colour its own material to keep them apart.',
  manyJoints: 'It stands still because its animation could not be used. Bake to at most eight influences per vertex.',
};


// A problem the developer fixes in a model or in game.json. Printed without a stack.
export class ImportError extends Error {
  constructor(message, ...steps) {
    super(message);
    this.steps = steps;
  }
}


// Features a file can ask for that are read and then left out of the picture.
const LEFT_OUT = {
  KHR_materials_iridescence: 'iridescence', KHR_materials_dispersion: 'dispersion',
  KHR_materials_diffuse_transmission: 'light through thin surfaces', KHR_materials_variants: 'material variants',
  KHR_materials_pbrSpecularGlossiness: 'specular-glossiness materials', KHR_lights_punctual: 'lights',
  EXT_mesh_gpu_instancing: 'instanced copies',
};
// Read by the importer. Anything else a file requires stops the import.
// Material lobes, drawn with gpu::Quality::lobes (raysynapse/assets/lobes.mjs), with their maps on UV0
// without a texture transform. The volume's thickness map and maps on other UV sets are not drawn.
const LOBES = ['KHR_materials_transmission', 'KHR_materials_volume', 'KHR_materials_ior', 'KHR_materials_sheen',
  'KHR_materials_specular', 'KHR_materials_anisotropy', 'KHR_materials_clearcoat'];
const READ = ['KHR_draco_mesh_compression', 'EXT_meshopt_compression', 'KHR_mesh_quantization', 'KHR_texture_transform',
  'EXT_texture_webp', 'EXT_texture_avif', 'KHR_texture_basisu', 'KHR_materials_emissive_strength', 'KHR_materials_unlit', ...LOBES,
  ...Object.keys(LEFT_OUT)];

// The JSON of a .glb held in an ArrayBuffer or typed array, or null when it is not one.
export function glbJson(bytes) {
  const view = ArrayBuffer.isView(bytes) ? new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength) : new DataView(bytes);
  if (view.byteLength < 20 || view.getUint32(0, true) !== 0x46546c67 || view.getUint32(16, true) !== 0x4e4f534a) return null;
  const length = view.getUint32(12, true);
  if (20 + length > view.byteLength) return null;
  try {
    return JSON.parse(new TextDecoder().decode(new Uint8Array(view.buffer, view.byteOffset + 20, length)));
  } catch {
    return null;
  }
}

// Whether the import keeps the glow texture of a material, by the rules of bakeTransforms,
// packOcclusion and packGlow in model.mjs. A pack has one UV map per material. With a texture
// transform in the material the glow needs the mapping of the first map. Without one it needs
// the UV map of the colour, normal and surface maps, or of an occlusion map that stands alone.
function slotMapping(slot) {
  const moved = slot.extensions?.KHR_texture_transform;
  const set = moved?.texCoord ?? slot.texCoord ?? 0;
  return [...(moved?.offset ?? [0, 0]), moved?.rotation ?? 0, ...(moved?.scale ?? [1, 1]), set];
}

function sameMapping(a, b) {
  return a.every((x, i) => Math.abs(x - b[i]) < 1e-6);
}

function keepsGlow(material) {
  const surface = material.pbrMetallicRoughness ?? {}, glow = material.emissiveTexture, shade = material.occlusionTexture;
  const main = [surface.baseColorTexture, material.normalTexture, surface.metallicRoughnessTexture].filter(Boolean);
  const moved = (slot) => slot.extensions?.KHR_texture_transform;
  const set = (slot) => moved(slot)?.texCoord ?? slot.texCoord ?? 0;
  if ([...main, glow, shade].some((slot) => slot && moved(slot)))
    return sameMapping(slotMapping(glow), slotMapping(main[0] ?? glow));
  return [...main, ...(shade && !main.length ? [shade] : [])].every((slot) => set(slot) === set(glow));
}
const glows = (json) => (json.materials ?? []).filter((material) => material.emissiveTexture);

// Whether a model without clips keeps its skeleton: an avatar does, and what has both joints and shape keys, as a
// character with a face has. Only the scene that is imported counts.
const nodesOf = (json) => {
  const nodes = json.nodes ?? [], shown = new Set();
  const visit = (index) => {
    if (!Number.isInteger(index) || shown.has(index) || !nodes[index]) return;
    shown.add(index);
    for (const child of nodes[index].children ?? []) visit(child);
  };
  for (const root of (json.scenes ?? [])[json.scene ?? 0]?.nodes ?? []) visit(root);
  return shown;
};
export function isLiving(json) {
  const meshes = [...nodesOf(json)].map((index) => json.nodes[index]).filter((node) => Number.isInteger(node.mesh));
  const skinned = meshes.some((node) => Number.isInteger(node.skin));
  return skinned && ((json.extensionsUsed ?? []).some((name) => /^VRM/.test(name)) || !!json.scenes?.[json.scene ?? 0]?.extras?.raysynapseLiving ||
    meshes.some((node) => json.meshes?.[node.mesh]?.primitives?.some((primitive) => primitive.targets?.length)));
}

// What an import will do with this glTF JSON. The pixels and vertices are not read, so the
// import itself can still add a note or refuse.
//   clips    names it will play, as the import names them
//   refused  reasons it cannot be imported, each passing through advise()
//   notes    keys of NOTES that will apply
//   leftOut  features of the file that are not shown
//   animated whether it keeps its skeleton
export function foresee(json) {
  const nodes = json.nodes ?? [], shown = nodesOf(json);
  const clips = [];
  for (const animation of json.animations ?? []) {
    if (!(animation.channels ?? []).some((channel) => shown.has(channel.target?.node))) continue;
    const base = animation.name || 'Clip';
    let name = base;
    for (let i = 2; clips.includes(name); ++i) name = `${base} ${i}`;
    clips.push(name);
  }
  const refused = [], notes = [], used = json.extensionsUsed ?? [], required = json.extensionsRequired ?? [];
  const unknown = required.filter((name) => !READ.includes(name));
  if (unknown.length) refused.push(`It requires ${unknown.join(', ')}, which cannot be read`);
  const primitives = (json.meshes ?? []).flatMap((mesh) => mesh.primitives ?? []);
  if (primitives.some((primitive) => (primitive.mode ?? 4) !== 4)) refused.push('It has points, lines or triangle strips. Export TRIANGLES');
  for (const material of json.materials ?? []) {
    const surface = material.pbrMetallicRoughness ?? {};
    const main = [surface.baseColorTexture, material.normalTexture, surface.metallicRoughnessTexture].filter(Boolean);
    if (main.length < 2) continue;
    const first = slotMapping(main[0]);
    const mismatch = main.find((slot) => !sameMapping(slotMapping(slot), first));
    if (!mismatch) continue;
    const hasTransform = main.some((slot) => slot.extensions?.KHR_texture_transform);
    if (hasTransform)
      refused.push(`The textures of ${material.name || 'a material'} use different texture mappings`);
    else
      refused.push(`${material.name || 'Material'}: maps use TEXCOORD_${first[5]} and TEXCOORD_${slotMapping(mismatch)[5]}. Bake all maps to one UV set`);
    break;
  }
  const meshes = [...shown].filter((index) => Number.isInteger(nodes[index].mesh));
  const shownPrimitives = meshes.flatMap((index) => json.meshes?.[nodes[index].mesh]?.primitives ?? []);
  const tooManyJoints = shownPrimitives.some((primitive) =>
    Object.keys(primitive.attributes ?? {}).some((attr) => /^(JOINTS|WEIGHTS)_[2-9]\d*$/.test(attr)),
  );
  const living = !tooManyJoints && isLiving(json);
  if (clips.length && tooManyJoints) {
    clips.length = 0;
    notes.push('manyJoints');
  }
  if (!clips.length && living) {
    notes.push('living');
  } else if (!clips.length) {
    if (meshes.some((index) => Number.isInteger(nodes[index].skin))) notes.push('skeleton');
    if ((json.animations ?? []).length) notes.push('animation');
    if (primitives.some((primitive) => primitive.targets?.length)) notes.push('shapes');
  }
  if (glows(json).some((material) => !keepsGlow(material))) notes.push('glow');
  const hasExtraUv = shownPrimitives.some((primitive) =>
    Object.keys(primitive.attributes ?? {}).filter((attr) => /^TEXCOORD_\d+$/.test(attr)).length > 1,
  );
  const leftOut = used
    .filter((name) => LEFT_OUT[name] || (!READ.includes(name) && !required.includes(name)))
    .map((name) => LEFT_OUT[name] ?? name);
  if (hasExtraUv) leftOut.push('extra UV maps');
  // Lobe textures the import cannot draw, by name, e.g. KHR_materials_sheen.sheenColorTexture
  // on another UV set than the base colour. Their factors are drawn.
  const baseSet = (m) => (m.pbrMetallicRoughness?.baseColorTexture ?? m.normalTexture ??
    m.pbrMetallicRoughness?.metallicRoughnessTexture)?.texCoord ?? 0;
  const drawable = (key, value, set) => key !== 'thicknessTexture' && (value?.texCoord ?? 0) === set &&
    !value?.extensions?.KHR_texture_transform;
  const slots = new Set();
  for (const material of json.materials ?? [])
    for (const name of LOBES)
      for (const [key, value] of Object.entries(material.extensions?.[name] ?? {}))
        if (key.endsWith('Texture') && value !== undefined && !drawable(key, value, baseSet(material))) slots.add(`${name}.${key}`);
  if (slots.size) leftOut.push(`the textures ${[...slots].join(', ')}`);
  if (meshes.length && [...shown].some((index) => Number.isInteger(nodes[index].camera))) leftOut.push('cameras');
  return { clips, refused, notes, leftOut, animated: clips.length > 0 || living };
}

const leftOutLine = (leftOut) => `It also asks for ${leftOut.join(', ')}. ${leftOut.length === 1 ? 'That is' : 'Those are'} not shown.`;

// The lines a page shows before or without importing. The same sentences as report() and failure().
export function foreseeLines(name, json) {
  const { clips, refused, notes, leftOut, animated } = foresee(json);
  if (refused.length) return [`${name} cannot be imported. ${refused[0]}.`, advise(refused[0])];
  const lines = [clips.length ? `${name} plays ${clips.join(', ')}` : animated ? `${name} keeps its skeleton` : `${name} stands still`];
  for (const note of notes) lines.push(`${name}: ${NOTES[note]}`);
  if (glows(json).some(keepsGlow))
    lines.push(`${name}: Its glow texture is kept as a pattern in one colour.`);
  if (leftOut.length) lines.push(`${name}: ${leftOutLine(leftOut)}`);
  return lines;
}

export function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes < 0) return '0 B';
  if (bytes < 1024) return `${Math.round(bytes)} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
}

// Compute totals across per-texture cost entries produced by the compiler or browser packer.
export function textureCostTotals(textures = []) {
  const totals = { count: textures.length, storedBytes: 0, gpuBytes: { bc: 0, astc: 0, etc2: 0, uncompressed: 0 } };
  for (const t of textures) {
    totals.storedBytes += t.storedBytes ?? 0;
    totals.gpuBytes.bc += t.gpuBytes?.bc ?? t.storedBytes ?? 0;
    totals.gpuBytes.astc += t.gpuBytes?.astc ?? t.storedBytes ?? 0;
    totals.gpuBytes.etc2 += t.gpuBytes?.etc2 ?? t.storedBytes ?? 0;
    totals.gpuBytes.uncompressed += t.gpuBytes?.uncompressed ?? t.storedBytes ?? 0;
  }
  return totals;
}

// Shared per-texture cost report lines used by both the CLI model importer and the browser viewer.
export function formatTextureCosts(textures = []) {
  if (!textures.length) return [];
  const totals = textureCostTotals(textures);
  const lines = [`Textures (${totals.count}):`];
  for (const t of textures) {
    const dim = t.width && t.height ? ` (${t.width}x${t.height}${t.levels ? `, ${t.levels} mips` : ''})` : '';
    const stored = Array.isArray(t.storedFormats) ? t.storedFormats.join('/') : (t.storedFormat ?? 'unknown');
    lines.push(
      `  ${t.name || 'Texture'}${dim}: source=${t.sourceFormat ?? 'unknown'}, stored=${stored} (${formatBytes(t.storedBytes)}), ` +
      `GPU BC=${formatBytes(t.gpuBytes?.bc ?? t.storedBytes)}, ASTC=${formatBytes(t.gpuBytes?.astc ?? t.storedBytes)}, ` +
      `uncompressed=${formatBytes(t.gpuBytes?.uncompressed ?? t.storedBytes)}`,
    );
  }
  lines.push(
    `  Total: stored=${formatBytes(totals.storedBytes)}, GPU BC=${formatBytes(totals.gpuBytes.bc)}, ` +
    `ASTC=${formatBytes(totals.gpuBytes.astc)}, uncompressed=${formatBytes(totals.gpuBytes.uncompressed)}`,
  );
  return lines;
}

export const pagesLine = ({ file, bytes }) => `${(bytes / 2 ** 20).toFixed(1)} MiB of its detail load while the game plays, from ${file.replace(/^.*[/\\]/, '')}`;

// What every tool prints after an import. name is the path shown to the developer.
export function report(name, { draws, dropped = [], clips = [], frozen, actions, leftOut = [], textures = [], converted = [], pages, expressions = 0, swinging = 0 }) {
  const count = (n, one) => (n ? `, ${n} ${one}${n === 1 ? '' : 's'}` : '');
  const plays = (clips.length ? `, plays ${clips.join(', ')}` : '') + count(expressions, 'expression') + count(swinging, 'swinging part');
  const lines = [`${name} imported, ${draws} ${draws === 1 ? 'draw' : 'draws'}${plays}`];
  const bound = Object.keys(actions ?? {});
  if (bound.length) lines.push(`${name}: The player. ${bound.map((action) => `${action} plays ${clips[actions[action]]}`).join(', ')}`);
  else if (actions) lines.push(`${name}: The player. It stands still.`);
  if (frozen) lines.push(`${name}: It stands still because its animation could not be used. ${frozen}`);
  for (const note of converted) lines.push(`${name}: ${note}`);
  for (const note of dropped) lines.push(`${name}: ${NOTES[note]}`);
  if (leftOut.length) lines.push(`${name}: ${leftOutLine(leftOut)}`);
  for (const line of formatTextureCosts(textures)) lines.push(`${name}: ${line}`);
  if (pages) lines.push(`${name}: ${pagesLine(pages)}`);
  return lines;
}

// The same text for a failure, ending with what to do.
export function failure(name, error) {
  if (error instanceof ImportError) return [`${name} was not imported. ${error.message}`, ...error.steps];
  if (error.code === 'ERR_MODULE_NOT_FOUND') return [`${name} could not be imported. ${String(error.message).split('\n')[0]}`, 'Run pnpm install --frozen-lockfile in the RaySynapse folder.'];
  const reason = String(error.message || error).split('\n')[0];
  return [`${name} could not be imported. ${reason}.`.replace(/\.\.$/, '.'), advise(reason)];
}

