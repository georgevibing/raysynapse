import assert from 'node:assert/strict';
import { NodeIO, Primitive } from '@gltf-transform/core';
import { ALL_EXTENSIONS, EXTMeshoptCompression } from '@gltf-transform/extensions';
import {
  compressTexture,
  dequantize,
  normals,
  tangents,
  unweld,
  weld,
} from '@gltf-transform/functions';
import { MeshoptDecoder } from 'meshoptimizer';
import { generateTangents } from './tangents.mjs';
import { checkSurfaceBounds, checkSurfaceImage, SurfaceMeshopt } from './surface-bounds.mjs';
import { bakeSurfaceUVs, checkSurfaceSource, surfaceImages } from './surface-maps.mjs';
import { basename } from 'node:path';
import { gltfLobes, gltfWetting, MATERIAL_MAPS } from './lobes.mjs';
import { packClusters } from './cluster-pack.mjs';
import { clusterMesh, clustersReady, cutClusters, dense } from './clusters.mjs';
import { LEVEL_LIMIT, simplerLevels, simplifierReady } from './simpler.mjs';
import { orderMeshes, reorder } from './triangle-order.mjs';

const surfaceExtensions = ALL_EXTENSIONS.map((e) =>
  e === EXTMeshoptCompression ? SurfaceMeshopt : e,
);

// glTF Transform accessors of each MATERIAL_MAPS texture: get<Name>Texture and get<Name>TextureInfo.
const LOBE_ACCESSORS = {
  transmissionMap: 'Transmission', sheenColourMap: 'SheenColor', sheenRoughnessMap: 'SheenRoughness',
  anisotropyMap: 'Anisotropy', specularMap: 'Specular', specularColourMap: 'SpecularColor',
  coatMap: 'Clearcoat', coatRoughnessMap: 'ClearcoatRoughness', coatNormalMap: 'ClearcoatNormal',
};
// The lobe extensions of a glTF Transform material as glTF JSON, for gltfLobes.
export function lobeExtensionJson(material) {
  const json = {};
  const ext = (name) => material.getExtension(name);
  const t = ext('KHR_materials_transmission');
  if (t) json.KHR_materials_transmission = { transmissionFactor: t.getTransmissionFactor() };
  const ior = ext('KHR_materials_ior');
  if (ior) json.KHR_materials_ior = { ior: ior.getIOR() };
  const v = ext('KHR_materials_volume');
  if (v)
    json.KHR_materials_volume = { thicknessFactor: v.getThicknessFactor(), attenuationColor: v.getAttenuationColor(),
      attenuationDistance: v.getAttenuationDistance() };
  const s = ext('KHR_materials_sheen');
  if (s) json.KHR_materials_sheen = { sheenColorFactor: s.getSheenColorFactor(), sheenRoughnessFactor: s.getSheenRoughnessFactor() };
  const sp = ext('KHR_materials_specular');
  if (sp) json.KHR_materials_specular = { specularFactor: sp.getSpecularFactor(), specularColorFactor: sp.getSpecularColorFactor() };
  const a = ext('KHR_materials_anisotropy');
  if (a) json.KHR_materials_anisotropy = { anisotropyStrength: a.getAnisotropyStrength(), anisotropyRotation: a.getAnisotropyRotation() };
  const c = ext('KHR_materials_clearcoat');
  if (c) json.KHR_materials_clearcoat = { clearcoatFactor: c.getClearcoatFactor(), clearcoatRoughnessFactor: c.getClearcoatRoughnessFactor() };
  // Each map present, as its texture info, so gltfLobes asks to resolve it.
  for (const map of MATERIAL_MAPS) {
    const info = ext(map.ext)?.[`get${LOBE_ACCESSORS[map.field]}TextureInfo`]?.();
    if (info && ext(map.ext)[`get${LOBE_ACCESSORS[map.field]}Texture`]()) json[map.ext][map.slot] = { texCoord: info.getTexCoord() };
  }
  if (json.KHR_materials_clearcoat?.clearcoatNormalTexture)
    json.KHR_materials_clearcoat.clearcoatNormalTexture.scale = c.getClearcoatNormalScale();
  return json;
}

// The glTF Transform texture and info of a MATERIAL_MAPS entry when it can be drawn, else null:
// like the base colour, it must use UV0 without a transform. The import report lists it then.
export function drawableLobeMap(material, map) {
  const ext = material.getExtension(map.ext);
  const name = LOBE_ACCESSORS[map.field];
  const texture = ext?.[`get${name}Texture`]?.();
  const info = ext?.[`get${name}TextureInfo`]?.();
  if (!texture || !info || info.getTexCoord() !== 0 || info.getExtension('KHR_texture_transform')) return null;
  return { texture, info };
}

// The pack texture of a lobe map, or -1 when it cannot be drawn.
function lobeMap(material, textures, map) {
  const found = drawableLobeMap(material, map);
  return found ? textures.indexOf(found.texture) : -1;
}

// Render factors are linear. The caller can tune material values while
// leaving decoding and the wire layout shared between games.
function surface(material, textures, index, adjust, surfaceFiltering, file) {
  const name = material.getName() || `Material${index}`;
  const base = [...material.getBaseColorFactor()];
  const emissiveGain =
    material.getExtension('KHR_materials_emissive_strength')?.getEmissiveStrength() ?? 1;
  const emissive = material.getEmissiveFactor().map((x) => x * emissiveGain);
  for (const info of [
    material.getBaseColorTextureInfo(),
    material.getNormalTextureInfo(),
    material.getMetallicRoughnessTextureInfo(),
  ]) {
    assert(
      surfaceFiltering ||
        !info ||
        (info.getTexCoord() === 0 && !info.getExtension('KHR_texture_transform')),
      'Bake texture transforms and maps to UV0',
    );
  }
  const maps = [
    material.getBaseColorTexture(),
    material.getNormalTexture(),
    material.getMetallicRoughnessTexture(),
  ].map((image) => textures.indexOf(image));
  const rough = material.getRoughnessFactor();
  const metal = material.getMetallicFactor();
  const scale = material.getNormalScale();
  const cutoff = material.getAlphaMode() === 'MASK' ? material.getAlphaCutoff() : 0;
  const blend = material.getAlphaMode() === 'BLEND';
  const both = material.getDoubleSided();

  // Transmission, volume, ior, sheen, specular, anisotropy and clear coat. Null when neutral.
  // Their maps too, except with surface filtering, which bakes its own images.
  const resolve = surfaceFiltering ? undefined : (_, map) => lobeMap(material, textures, map);
  const lobes = gltfLobes(lobeExtensionJson(material), name, file, resolve);
  const wetting = gltfWetting(material.getExtras(), name, file);
  const values = { name, base, emissive, rough, metal, scale, cutoff, maps, blend, both, lobes, wetting };
  adjust?.(values);
  return {
    name,
    factors: [
      ...values.base,
      ...values.emissive,
      values.rough,
      values.metal,
      values.scale,
      values.cutoff,
    ],
    maps: values.maps,
    blend: values.blend,
    both: values.both,
    ...(values.lobes ? { lobes: values.lobes } : {}),
    ...(values.wetting ? { wetting: values.wetting } : {}),
  };
}

// Quantized normals can be slightly non-unit. Restore an orthonormal frame,
// including for degenerate UV triangles and materials with no normal map.
function frame(vertices, offset, normal, tangent, i) {
  const length = Math.hypot(normal[i * 3], normal[i * 3 + 1], normal[i * 3 + 2]);
  assert(length > 0);
  const x = normal[i * 3] / length,
    y = normal[i * 3 + 1] / length,
    z = normal[i * 3 + 2] / length;
  vertices[offset + 3] = x;
  vertices[offset + 4] = y;
  vertices[offset + 5] = z;
  let a = tangent?.[i * 4] ?? 0,
    b = tangent?.[i * 4 + 1] ?? 0,
    c = tangent?.[i * 4 + 2] ?? 0;
  const dot = x * a + y * b + z * c;
  a -= x * dot;
  b -= y * dot;
  c -= z * dot;
  if (a * a + b * b + c * c < 1e-10) {
    // Cross the normal with an axis that isn't parallel to it.
    if (Math.abs(x) < 0.8) {
      a = 0;
      b = z;
      c = -y;
    } else {
      a = -z;
      b = 0;
      c = x;
    }
  }
  const inv = 1 / Math.hypot(a, b, c);
  vertices[offset + 8] = a * inv;
  vertices[offset + 9] = b * inv;
  vertices[offset + 10] = c * inv;
  vertices[offset + 11] = tangent?.[i * 4 + 3] < 0 ? -1 : 1;
}

// Ordinary scene and rig packs carry one UV pair per vertex. Resolve each
// primitive before MikkTSpace, without rewriting shared accessors or authored
// tangents. The filtered path has its own transform and material policy.
export function selectUVs(primitives) {
  const remapped = new Map(); // Texture info to its set in the finished mesh.
  for (const primitive of primitives) {
    const m = primitive.getMaterial();
    if (!m) continue;
    const slots = [
      m.getBaseColorTextureInfo(),
      m.getNormalTextureInfo(),
      m.getMetallicRoughnessTextureInfo(),
      m.getOcclusionTexture() === m.getMetallicRoughnessTexture() && m.getOcclusionTextureInfo(),
    ].filter(Boolean);
    if (!slots.length) continue;
    const name = m.getName() || 'Material';
    const set = slots[0].getTexCoord();
    assert(Number.isSafeInteger(set) && set >= 0, `${name}: invalid UV set ${set}`);
    for (const info of slots) {
      assert(!info.getExtension('KHR_texture_transform'), `Bake texture transforms into the mesh for ${name}`);
      const other = info.getTexCoord();
      assert(other === set, `${name}: maps use TEXCOORD_${set} and TEXCOORD_${other}. Bake all maps to one UV set`);
    }
    const key = `TEXCOORD_${set}`;
    const uv = primitive.getAttribute(key);
    assert(
      uv?.getType() === 'VEC2' && uv.getCount() === primitive.getAttribute('POSITION')?.getCount() &&
        uv.getArray()?.every(Number.isFinite),
      `${name}: missing or invalid ${key}. Export one finite UV pair per vertex`,
    );
    assert(!primitive.listTargets().some(t => t.getAttribute(key)),
      `${name}: bake animated ${key} coordinates before export`);
    if (set === 0) continue;
    primitive.setAttribute('TEXCOORD_0', uv);
    for (const attr of primitive.listSemantics())
      if (attr.startsWith('TEXCOORD_') && attr !== 'TEXCOORD_0') primitive.setAttribute(attr, null);
    for (const info of slots) remapped.set(info, 0);
    // A lobe or coat map on the chosen set moves with it. One on another set has lost its
    // coordinates: any set but 0 leaves it undrawn (drawableLobeMap).
    for (const map of MATERIAL_MAPS) {
      const info = m.getExtension(map.ext)?.[`get${LOBE_ACCESSORS[map.field]}TextureInfo`]?.();
      if (info) remapped.set(info, info.getTexCoord() === set ? 0 : Math.max(1, info.getTexCoord()));
    }
  }
  // Another primitive may still need the same material's source index.
  for (const [info, to] of remapped) info.setTexCoord(to);
}

export function interleave(primitive, uvTransform) {
  const p = primitive.getAttribute('POSITION').getArray();
  const n = primitive.getAttribute('NORMAL').getArray();
  const uv = primitive.getAttribute('TEXCOORD_0')?.getArray();
  const t = primitive.getAttribute('TANGENT')?.getArray();
  const color = primitive.getAttribute('COLOR_0');
  const rgba = color?.getArray();
  const stride = color?.getElementSize();
  assert(!uvTransform || uv, 'Missing UV0 for UV transform');
  const [sx, sy, dx, dy] = uvTransform ?? [1, 1, 0, 0];
  const v = new Float32Array((p.length / 3) * 16);
  for (let i = 0, j = 0; j < v.length; ++i, j += 16) {
    v[j] = p[i * 3];
    v[j + 1] = p[i * 3 + 1];
    v[j + 2] = p[i * 3 + 2];
    frame(v, j, n, t, i);
    if (uv) {
      v[j + 6] = uvTransform ? dx + uv[i * 2] * sx : uv[i * 2];
      v[j + 7] = uvTransform ? dy + uv[i * 2 + 1] * sy : uv[i * 2 + 1];
    }
    for (let k = 0; k < 4; k++) v[j + 12 + k] = rgba && k < stride ? rgba[i * stride + k] : 1;
  }
  return v;
}

export function textureName(source, index) {
  return source.getName() || `Texture${index}`;
}

// Normalize the encoded image once. The existing per-use packing still
// decides whether to filter its channels as colour or as linear data.
export async function decodeJPEG(image) {
  if (image.getMimeType() !== 'image/jpeg') return;
  checkSurfaceImage(image.getImage(), 'image/jpeg');
  await compressTexture(image, { targetFormat: 'png' });
}

// glTF Transform replaces texture.source with the extension source before it
// assigns material maps. Select the core image first when no decoder is active.
export async function readWithImageFallbacks(io, file, basisSource) {
  const input = typeof file === 'string' ? await io.readAsJSON(file) : await io.binaryToJSON(file);
  const { images = [], textures = [], extensionsRequired = [] } = input.json;
  const bypassed = new Set();
  for (const texture of textures) {
    if (!Number.isInteger(texture.source) ||
        !['image/png', 'image/jpeg'].includes(images[texture.source]?.mimeType))
      continue;
    for (const [name, type] of [
      ['EXT_texture_webp', 'image/webp'],
      ['KHR_texture_basisu', 'image/ktx2'],
    ]) {
      const index = texture.extensions?.[name]?.source;
      if (!Number.isInteger(index) || images[index]?.mimeType !== type) continue;
      if (extensionsRequired.includes(name)) continue;
      if (type === 'image/ktx2') {
        assert(basisSource !== 'ask', 'Match the scene pack. Use --basis for KTX2 or --png for its PNG or JPEG fallback.');
        if (basisSource === 'ktx2') continue;
      }
      delete texture.extensions[name];
      bypassed.add(index);
    }
  }
  const doc = await io.readJSON(input);
  if (bypassed.size) {
    // The reader creates one texture per image. Keep unrelated unused images
    // and any alternative still needed elsewhere, preserving their order.
    for (const texture of textures) {
      bypassed.delete(texture.source);
      for (const extension of Object.values(texture.extensions ?? {}))
        bypassed.delete(extension?.source);
    }
    const maps = doc.getRoot().listTextures();
    for (const index of bypassed) maps[index].dispose();
  }
  return doc;
}

// Fallback triangles of a streamed mesh where its clusters cannot be drawn: a cut of the same hierarchy, so it stays
// closed, with detail levels of its own. It keeps `share` of the triangles, or 10,000 if that is more.
const FALLBACK_TRIANGLES = 10000;
function lighter(made, triangles, base, share) {
  const change = new Map([[0, 0]]), add = (error, n) => change.set(error, (change.get(error) ?? 0) + n);
  for (const { count, error, group } of made.clusters) {
    add(error, count / 3);
    if (made.groups[group].error < Infinity) add(made.groups[group].error, -count / 3);
  }
  // Triangles that remain at each error. Takes the first level with few enough, then the first with half of those, and
  // so on.
  let left = 0, most = Math.max(FALLBACK_TRIANGLES, share * triangles);
  const steps = [...change].sort((a, b) => a[0] - b[0]).map(([error, n]) => ({ error, left: left += n })), errors = [];
  for (const step of steps)
    if (step.left <= most && errors.length <= LEVEL_LIMIT) { errors.push(step.error); most = step.left / 2; }
  if (!errors.length) errors.push(steps.at(-1).error);
  const versions = errors.map((error) => ({ index: cutClusters(made, error), error }));
  const places = new Map(), rename = (list) => Uint32Array.from(list, (v) => {
    if (!places.has(v)) places.set(v, base + places.size);
    return places.get(v);
  });
  const levels = versions.map(({ index, error }) => ({ index: rename(reorder(index)), error })), vertex = new Float32Array(places.size * 16);
  for (const [v, to] of places) vertex.set(made.vertex.subarray(16 * v, 16 * v + 16), 16 * (to - base));
  return { vertex, index: levels[0].index, levels: levels.slice(1) };
}
export async function readGeometry(
  file,
  {
    adjustMaterial,
    transformUV,
    describeMaterial,
    surfaceFiltering = false,
    prepareTextures,
    basisDirectory,
    basisSource = basisDirectory ? 'ktx2' : 'png',
    detail = true, // Also write simpler versions and clusters. false keeps the file small and draws all triangles at any distance.
    virtualGeometry = 'auto', // Clusters of clusters.mjs: 'auto' for detailed parts, or all or none.
    stream = false, // Stream the clusters. The ordinary triangles are then only the fallback.
    fallback = 0.05, // Share of the triangles in that fallback, at least 10,000.
  } = {},
) {
  assert.equal(typeof surfaceFiltering, 'boolean', 'Expected a surfaceFiltering boolean');
  assert(['auto', true, false].includes(virtualGeometry), "Expected virtualGeometry to be 'auto', true or false");
  assert(fallback > 0 && fallback <= 1, 'Expected a fallback above 0 and up to 1');
  await MeshoptDecoder.ready;
  const io = new NodeIO()
    .registerExtensions(surfaceFiltering ? surfaceExtensions : ALL_EXTENSIONS)
    .registerDependencies({ 'meshopt.decoder': MeshoptDecoder });
  let doc;
  if (surfaceFiltering) {
    const input = await io.readAsJSON(file);
    checkSurfaceSource(input.json);
    checkSurfaceBounds(input, !!prepareTextures);
    doc = await io.readJSON(input);
  } else if (prepareTextures) doc = await io.read(file);
  else doc = await readWithImageFallbacks(io, file, basisSource);
  const root = doc.getRoot();
  assert(
    root.listSkins().length === 0 && root.listAnimations().length === 0,
    'Export a static scene',
  );
  const primitives = root.listMeshes().flatMap((mesh) => mesh.listPrimitives());
  await doc.transform(dequantize());
  if (surfaceFiltering) bakeSurfaceUVs(doc, primitives, !!describeMaterial);
  else selectUVs(primitives);
  for (const primitive of primitives) {
    assert.equal(primitive.getMode(), Primitive.Mode.TRIANGLES);
    assert(!primitive.listTargets().length, 'Bake morph targets first');
    const m = primitive.getMaterial();
    if (m?.getBaseColorTexture() || m?.getNormalTexture() || m?.getMetallicRoughnessTexture())
      assert(primitive.getAttribute('TEXCOORD_0'), 'Missing UV0 for textured mesh');
  }
  // Both normals() and unweld() produce one vertex per triangle corner for
  // MikkTSpace. Reweld only after preserving tangent and colour discontinuities.
  const corners = primitives.some((p) => !p.getAttribute('NORMAL')) ? normals() : unweld();
  const frames = primitives.some((p) => p.getAttribute('TEXCOORD_0') && !p.getAttribute('TANGENT'))
    ? [tangents({ generateTangents })]
    : [];
  await doc.transform(corners, ...frames, weld());
  await orderMeshes(primitives);
  await simplifierReady;
  if (detail && virtualGeometry) await clustersReady;
  const materials = root.listMaterials();
  const textures = root.listTextures();
  const nodes = [],
    draws = [],
    vertices = [],
    indices = [];
  let vertexCount = 0,
    indexCount = 0;
  const cache = new Map();
  let defaultMaterial;

  // Marks vertices that share their position with another part of the same mesh. Clusters keep those fixed.
  function meets(primitive) {
    const mesh = primitive.listParents().find((parent) => parent.propertyType === 'Mesh'), parts = mesh?.listPrimitives() ?? [];
    if (parts.length < 2) return null;
    const key = (at, i) => at.subarray(3 * i, 3 * i + 3).join(), others = new Set();
    for (const part of parts) {
      if (part === primitive) continue;
      const at = part.getAttribute('POSITION').getArray();
      for (let i = 0; i < at.length / 3; ++i) others.add(key(at, i));
    }
    const at = primitive.getAttribute('POSITION').getArray();
    return Uint8Array.from({ length: at.length / 3 }, (_, i) => (others.has(key(at, i)) ? 1 : 0));
  }
  function append(primitive, uvTransform) {
    if (!uvTransform && cache.has(primitive)) return cache.get(primitive);
    const position = primitive.getAttribute('POSITION');
    if (!primitive.getMaterial() && !defaultMaterial) {
      defaultMaterial = doc.createMaterial('Default');
      materials.push(defaultMaterial);
    }
    const material = materials.indexOf(primitive.getMaterial() ?? defaultMaterial);
    let vertex = interleave(primitive, uvTransform);
    let index = Uint32Array.from(primitive.getIndices().getArray(), (i) => {
      assert(i < position.getCount(), 'Vertex index outside primitive');
      return vertexCount + i;
    });
    const blends = primitive.getMaterial()?.getAlphaMode() === 'BLEND';
    const clusters = detail && !blends && (virtualGeometry === 'auto' ? dense(vertex, index, vertexCount) : virtualGeometry);
    // A blended surface draws its triangles over each other in the order of its file.
    const made = clusters && clusterMesh(vertex, index, vertexCount, meets(primitive)), pieces = made ? packClusters(made) : null;
    let levels = [];
    if (stream && pieces?.above.some((list) => list.length)) ({ vertex, index, levels } = lighter(made, index.length / 3, vertexCount, fallback));
    else if (detail && !blends) levels = simplerLevels(vertex, index, vertexCount);
    const draw = {
      material,
      first: indexCount,
      count: index.length,
      min: position.getMin([]),
      max: position.getMax([]),
      levels,
      clusters: pieces,
    };
    vertices.push(vertex);
    indices.push(index);
    vertexCount += vertex.length / 16;
    indexCount += index.length;
    if (!uvTransform) cache.set(primitive, draw);
    return draw;
  }
  function visit(node, parent, orientation) {
    const id = nodes.length;
    const name = node.getName() || `Node${id}`;
    nodes.push({ name, parent, matrix: node.getMatrix() });
    // The forward pipelines use CCW winding and the authored tangent sign.
    const parity = node.getScale().reduce((s, v) => s * Math.sign(v), orientation);
    if (node.getMesh()) assert(parity > 0, `Bake mirrored or singular transforms on ${name}`);
    const uvTransform = transformUV?.(name);
    for (const primitive of node.getMesh()?.listPrimitives() ?? []) {
      draws.push({ node: id, ...append(primitive, uvTransform) });
    }
    return [id, parity];
  }
  const scene = root.getDefaultScene() ?? root.listScenes()[0];
  assert(scene, 'Missing glTF scene');
  const pending = scene
    .listChildren()
    .toReversed()
    .map((node) => [node, -1, 1]);
  while (pending.length) {
    const [node, parent, orientation] = pending.pop();
    const [id, parity] = visit(node, parent, orientation);
    for (const child of node.listChildren().toReversed()) pending.push([child, id, parity]);
  }
  const records = materials.map((m, i) =>
    surface(m, textures, i, adjustMaterial, surfaceFiltering, typeof file === 'string' ? basename(file) : undefined),
  );
  if (surfaceFiltering) {
    prepareTextures?.(textures);
    for (const image of textures) {
      if (image.getMimeType() === 'image/jpeg') await decodeJPEG(image);
      else if (prepareTextures) checkSurfaceImage(image.getImage(), image.getMimeType());
    }
  }
  const images = surfaceFiltering ? surfaceImages(textures, materials, records) : textures;
  for (const [i, record] of records.entries())
    describeMaterial?.(materials[i], record, images, { surfaceFiltering });
  return {
    nodes,
    draws,
    vertices,
    indices,
    vertexCount,
    indexCount,
    textures: images,
    materials: records,
  };
}
