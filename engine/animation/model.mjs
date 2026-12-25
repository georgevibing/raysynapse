// SPDX-License-Identifier: MIT
// Import one model for play: .glb, .gltf, .vrm, .fbx, .obj, .usdz, .stl or .ply. A model with animation
// keeps its skeleton and clips and is written as a rig. Any other model is written as a static
// pack. Games and the viewer import through this file, so both show the same model and print the
// same report.
//   node engine/animation/model.mjs hero.glb out/hero
// writes out/model.rig or out/model.pack and says which. Give the extension to choose the name.
import { mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { basename, dirname, extname } from 'node:path';
import { pathToFileURL } from 'node:url';
import { beside, toGlb } from '../assets/convert.mjs';
import { failure, foresee, report } from './model-report.mjs';

export * from './model-report.mjs';

// Nodes of the one scene that is imported.
function shownNodes(doc) {
  const root = doc.getRoot(), shown = new Set();
  (root.getDefaultScene() ?? root.listScenes()[0])?.traverse((node) => shown.add(node));
  return shown;
}

const slots = (material) => [
  ['base', material.getBaseColorTexture(), material.getBaseColorTextureInfo()],
  ['normal', material.getNormalTexture(), material.getNormalTextureInfo()],
  ['surface', material.getMetallicRoughnessTexture(), material.getMetallicRoughnessTextureInfo()],
  ['glow', material.getEmissiveTexture(), material.getEmissiveTextureInfo()],
  ['occlusion', material.getOcclusionTexture(), material.getOcclusionTextureInfo()],
].filter(([, texture]) => texture);

// Offset, rotation, scale and UV map of one texture slot, with KHR_texture_transform applied.
function mapping(info) {
  const moved = info.getExtension('KHR_texture_transform');
  return [...(moved?.getOffset() ?? [0, 0]), moved?.getRotation() ?? 0, ...(moved?.getScale() ?? [1, 1]), moved?.getTexCoord() ?? info.getTexCoord()];
}

// A pack has one UV map per material and no texture transform. Move a transform that the
// colour, normal and surface maps share into the UVs. A glow or occlusion map with its own
// mapping is skipped. Returns the notes for what was skipped.
export function bakeTransforms(doc) {
  const root = doc.getRoot(), dropped = new Set();
  const same = (a, b) => a.every((x, i) => Math.abs(x - b[i]) < 1e-6);
  for (const material of root.listMaterials()) {
    const used = slots(material);
    if (!used.some(([, , info]) => info.getExtension('KHR_texture_transform'))) continue;
    const [, , first] = used[0], shared = mapping(first);
    for (const [slot, , info] of used) {
      if (same(mapping(info), shared)) continue;
      if (slot === 'glow') material.setEmissiveTexture(null).setEmissiveFactor([0, 0, 0]);
      else if (slot === 'occlusion') material.setOcclusionTexture(null);
      else throw new Error(`The textures of ${material.getName() || 'a material'} use different texture mappings`);
      dropped.add(slot);
    }
    const [x, y, turn, sx, sy, set] = shared, cos = Math.cos(turn), sin = Math.sin(turn);
    for (const mesh of root.listMeshes())
      for (const primitive of mesh.listPrimitives()) {
        if (primitive.getMaterial() !== material) continue;
        const source = primitive.getAttribute('TEXCOORD_' + set);
        if (!source) continue; // The compiler reports the missing UV map.
        const values = new Float32Array(source.getCount() * 2);
        for (let i = 0, uv = []; i < source.getCount(); ++i) {
          source.getElement(i, uv);
          values[i * 2] = cos * sx * uv[0] + sin * sy * uv[1] + x;
          values[i * 2 + 1] = -sin * sx * uv[0] + cos * sy * uv[1] + y;
        }
        primitive.setAttribute('TEXCOORD_' + set, source.clone().setNormalized(false).setArray(values));
        primitive.setAttribute('TANGENT', null); // They followed the old UV directions and are rebuilt.
      }
    for (const [, , info] of slots(material)) info.setTexCoord(set).setExtension('KHR_texture_transform', null);
  }
  for (const used of root.listExtensionsUsed()) if (used.extensionName === 'KHR_texture_transform') used.dispose();
  return [...dropped];
}

// The renderer scales a material's emission colour by the alpha of its surface map. Keep the
// pattern of a glow texture there and its colour in the emission factor. Run after
// packOcclusion. Returns 'glow' for a texture that had to be skipped and 'glowColour' for one
// whose colours were averaged.
export async function packGlow(doc, { PNG, decodeJPEG, decodeKTX2 }) {
  const notes = new Set(), done = new Map(), decoded = new Map();
  const linear = Float64Array.from({ length: 256 }, (_, i) => (i <= 10 ? i / 3294.6 : ((i / 255 + 0.055) / 1.055) ** 2.4));
  const pixels = async (texture) => {
    if (!decoded.has(texture)) {
      if (texture.getMimeType() === 'image/ktx2' && decodeKTX2) {
        const rgba = await decodeKTX2(texture);
        decoded.set(texture, rgba ? { width: rgba.width, height: rgba.height, data: rgba.mips[0] } : null);
      } else {
        const copy = doc.createTexture().setImage(texture.getImage()).setMimeType(texture.getMimeType());
        await decodeJPEG(copy);
        decoded.set(texture, copy.getMimeType() === 'image/png' ? PNG.sync.read(Buffer.from(copy.getImage())) : null);
        copy.dispose();
      }
    }
    return decoded.get(texture);
  };
  const sample = (image, u, v, channel) => {
    const x = u * image.width - 0.5, y = v * image.height - 0.5, i = Math.floor(x), j = Math.floor(y);
    const at = (a, b) =>
      image.data[(((b + image.height) % image.height) * image.width + ((a + image.width) % image.width)) * 4 + channel];
    const top = at(i, j) * (i + 1 - x) + at(i + 1, j) * (x - i), low = at(i, j + 1) * (i + 1 - x) + at(i + 1, j + 1) * (x - i);
    return top * (j + 1 - y) + low * (y - j);
  };
  for (const material of doc.getRoot().listMaterials()) {
    const glow = material.getEmissiveTexture();
    if (!glow) continue;
    const skip = () => {
      notes.add('glow'); // Without its texture a glow would cover the whole surface.
      material.setEmissiveTexture(null).setEmissiveFactor([0, 0, 0]);
    };
    const info = material.getEmissiveTextureInfo(), surface = material.getMetallicRoughnessTexture();
    const others = slots(material).filter(([slot]) => slot !== 'glow').map(([, , x]) => x);
    if (others.some((x) => x.getTexCoord() !== info.getTexCoord()) || surface !== material.getOcclusionTexture() && surface && material.getOcclusionTexture()) {
      skip();
      continue;
    }
    const image = await pixels(glow), base = surface ? await pixels(surface) : null;
    if (!image || (surface && !base)) {
      skip(); // A compressed image that cannot be read here.
      continue;
    }
    // The single colour closest to every pixel, and how much of it each pixel shows.
    const sum = [0, 0, 0], count = image.width * image.height;
    for (let i = 0; i < count; ++i) for (let c = 0; c < 3; ++c) sum[c] += linear[image.data[i * 4 + c]];
    const peak = Math.max(...sum);
    if (!peak) {
      material.setEmissiveTexture(null).setEmissiveFactor([0, 0, 0]); // A black texture does not glow.
      continue;
    }
    const colour = sum.map((x) => x / peak), size = colour.reduce((a, x) => a + x * x, 0);
    const amount = new Float32Array(count);
    let most = 0, energy = 0, missed = 0;
    for (let i = 0; i < count; ++i) {
      const rgb = [0, 1, 2].map((c) => linear[image.data[i * 4 + c]]);
      amount[i] = (rgb[0] * colour[0] + rgb[1] * colour[1] + rgb[2] * colour[2]) / size;
      most = Math.max(most, amount[i]);
      for (let c = 0; c < 3; ++c) {
        energy += rgb[c] * rgb[c];
        missed += (rgb[c] - amount[i] * colour[c]) ** 2;
      }
    }
    if (missed > 0.02 * energy) notes.add('glowColour');
    const key = [surface, glow];
    let packed = [...done].find(([k]) => k.every((x, i) => x === key[i]))?.[1];
    if (!packed) {
      const width = Math.max(image.width, base?.width ?? 0), height = Math.max(image.height, base?.height ?? 0);
      const mask = { width: image.width, height: image.height, data: new Float32Array(count * 4) };
      for (let i = 0; i < count; ++i) mask.data[i * 4] = amount[i] / most;
      const out = new PNG({ width, height });
      for (let py = 0; py < height; ++py)
        for (let px = 0; px < width; ++px) {
          const at = (py * width + px) * 4, u = (px + 0.5) / width, v = (py + 0.5) / height;
          for (let c = 0; c < 3; ++c) out.data[at + c] = base ? Math.round(sample(base, u, v, c)) : 255;
          out.data[at + 3] = Math.round(255 * Math.min(1, Math.max(0, sample(mask, u, v, 0))));
        }
      packed = doc.createTexture((surface ?? glow).getName() + ' glow').setMimeType('image/png').setImage(PNG.sync.write(out, { deflateLevel: 1 }));
      done.set(key, packed);
    }
    const factor = material.getEmissiveFactor();
    material.setEmissiveTexture(null).setEmissiveFactor(colour.map((x, c) => x * most * factor[c]));
    material.setMetallicRoughnessTexture(packed).setOcclusionTexture(packed);
    const target = material.getMetallicRoughnessTextureInfo();
    if (!surface) target.setTexCoord(info.getTexCoord()).setWrapS(info.getWrapS()).setWrapT(info.getWrapT());
    material.getOcclusionTextureInfo().setTexCoord(target.getTexCoord());
  }
  for (const texture of doc.getRoot().listTextures())
    if (!texture.listParents().some((parent) => parent.propertyType !== 'Root')) texture.dispose();
  return [...notes];
}

// Keep the clips that move the imported scene, each with its own name. Returns the names.
export function keepClips(doc) {
  const shown = shownNodes(doc), names = [];
  for (const animation of doc.getRoot().listAnimations()) {
    if (!animation.listChannels().some((channel) => shown.has(channel.getTargetNode()))) {
      animation.dispose();
      continue;
    }
    const base = animation.getName() || 'Clip';
    let name = base;
    for (let i = 2; names.includes(name); ++i) name = `${base} ${i}`;
    animation.setName(name);
    names.push(name);
  }
  return names;
}

// Turn the model into a still. Move skinned vertices to the rest pose and drop what a static
// pack cannot hold.
export function settle(doc) {
  const root = doc.getRoot();
  const dropped = new Set();
  const scene = root.getDefaultScene() ?? root.listScenes()[0];
  const shown = shownNodes(doc);
  for (const node of root.listNodes()) {
    if (!shown.has(node)) {
      node.setSkin(null); // Belongs to a scene that is not imported.
      continue;
    }
    const skin = node.getSkin(), mesh = node.getMesh();
    if (!skin || !mesh) continue;
    dropped.add('skeleton');
    const joints = skin.listJoints().map((joint) => joint.getWorldMatrix());
    const inverse = skin.getInverseBindMatrices();
    const matrices = joints.map((world, i) => {
      const bind = inverse ? inverse.getElement(i, []) : [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
      const out = new Array(16).fill(0);
      for (let c = 0; c < 4; ++c)
        for (let r = 0; r < 4; ++r) for (let k = 0; k < 4; ++k) out[c * 4 + r] += world[k * 4 + r] * bind[c * 4 + k];
      return out;
    });
    const posed = mesh.clone();
    for (const primitive of posed.listPrimitives()) {
      const copy = primitive.clone();
      posed.removePrimitive(primitive).addPrimitive(copy);
      for (const [name, w] of [['POSITION', 1], ['NORMAL', 0], ['TANGENT', 0]]) {
        const source = primitive.getAttribute(name);
        if (!source) continue;
        const target = source.clone().setNormalized(false);
        const values = new Float32Array(source.getCount() * source.getElementSize());
        const sets = [0, 1, 2, 3].map((i) => [primitive.getAttribute('JOINTS_' + i), primitive.getAttribute('WEIGHTS_' + i)])
          .filter(([j, weight]) => j && weight);
        for (let v = 0; v < source.getCount(); ++v) {
          const from = source.getElement(v, []), blend = new Array(12).fill(0);
          let total = 0;
          for (const [joint, weight] of sets) {
            const ids = joint.getElement(v, []), weights = weight.getElement(v, []);
            for (let k = 0; k < 4; ++k) {
              const m = matrices[ids[k]];
              if (!weights[k] || !m) continue;
              total += weights[k];
              for (let c = 0; c < 4; ++c) for (let r = 0; r < 3; ++r) blend[c * 3 + r] += weights[k] * m[c * 4 + r];
            }
          }
          const [a, b, c] = [0, 3, 6].map((i) => blend.slice(i, i + 3));
          const cross = (p, q) => [p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]];
          // Normals stay perpendicular under uneven scale through the inverse transpose.
          const facing = Math.sign(a[0] * cross(b, c)[0] + a[1] * cross(b, c)[1] + a[2] * cross(b, c)[2]) || 1;
          const basis = name === 'NORMAL' ? [cross(b, c), cross(c, a), cross(a, b)].map((x) => x.map((y) => y * facing)) : [a, b, c];
          const to = [0, 1, 2].map((r) => basis[0][r] * from[0] + basis[1][r] * from[1] + basis[2][r] * from[2] + w * blend[9 + r]);
          const size = w ? total : Math.hypot(...to);
          const result = size > 0 ? to.map((x) => x / size) : from.slice(0, 3);
          values.set(source.getElementSize() === 4 ? [...result, from[3]] : result, v * source.getElementSize());
        }
        copy.setAttribute(name, target.setArray(values));
      }
      for (let i = 0; i < 4; ++i) copy.setAttribute('JOINTS_' + i, null).setAttribute('WEIGHTS_' + i, null);
    }
    // Joint matrices already include the whole hierarchy, so the mesh moves to the scene root.
    scene.addChild(doc.createNode(node.getName()).setMesh(posed));
    node.setMesh(null).setSkin(null);
  }
  for (const skin of root.listSkins()) skin.dispose();
  for (const animation of root.listAnimations()) {
    dropped.add('animation');
    animation.dispose();
  }
  for (const mesh of root.listMeshes())
    for (const primitive of mesh.listPrimitives())
      for (const target of primitive.listTargets()) {
        dropped.add('shapes');
        primitive.removeTarget(target);
      }
  return [...dropped];
}

// The pack reads occlusion from the red channel of the metallic-roughness map. glTF keeps it
// in its own image and ignores that red channel. Combine them, or write white without one.
// Returns true after skipping occlusion that uses another UV map.
export async function packOcclusion(doc, { PNG, decodeJPEG, decodeKTX2 }) {
  const done = new Map(), decoded = new Map();
  let skipped = false;
  // Bilinear and repeating. Exact when the sizes match.
  const sample = (image, u, v, channel) => {
    const x = u * image.width - 0.5, y = v * image.height - 0.5, i = Math.floor(x), j = Math.floor(y);
    const at = (a, b) =>
      image.data[(((b + image.height) % image.height) * image.width + ((a + image.width) % image.width)) * 4 + channel];
    const top = at(i, j) * (i + 1 - x) + at(i + 1, j) * (x - i), low = at(i, j + 1) * (i + 1 - x) + at(i + 1, j + 1) * (x - i);
    return top * (j + 1 - y) + low * (y - j);
  };
  const pixels = async (texture) => {
    if (!texture) return null;
    if (!decoded.has(texture)) {
      if (texture.getMimeType() === 'image/ktx2' && decodeKTX2) {
        const rgba = await decodeKTX2(texture);
        decoded.set(texture, rgba ? { width: rgba.width, height: rgba.height, data: rgba.mips[0] } : null);
      } else {
        const copy = doc.createTexture().setImage(texture.getImage()).setMimeType(texture.getMimeType());
        await decodeJPEG(copy);
        decoded.set(texture, copy.getMimeType() === 'image/png' ? PNG.sync.read(Buffer.from(copy.getImage())) : null);
        copy.dispose();
      }
    }
    return decoded.get(texture);
  };
  for (const material of doc.getRoot().listMaterials()) {
    const surface = material.getMetallicRoughnessTexture(), shade = material.getOcclusionTexture();
    const strength = material.getOcclusionStrength();
    const info = material.getMetallicRoughnessTextureInfo(), shadeInfo = material.getOcclusionTextureInfo();
    const plain = (x) => !x?.getExtension('KHR_texture_transform');
    // A pack has one UV map per material, so compare with every other map it uses.
    const others = [[surface, info], [material.getBaseColorTexture(), material.getBaseColorTextureInfo()],
      [material.getNormalTexture(), material.getNormalTextureInfo()]].filter(([texture]) => texture).map(([, x]) => x);
    const aligned = shade && plain(shadeInfo) && others.every((x) => plain(x) && x.getTexCoord() === shadeInfo.getTexCoord());
    if (surface === shade && (!shade || (aligned && strength === 1))) continue;
    if (shade && !aligned) {
      skipped = true;
      material.setOcclusionTexture(null);
    }
    const key = [surface, aligned ? shade : null, strength];
    let packed = [...done].find(([k]) => k.every((x, i) => x === key[i]))?.[1];
    if (!packed) {
      const base = await pixels(surface), ao = aligned ? await pixels(shade) : null;
      if (surface && !base) continue; // Compressed source. The compiler decides.
      if (!base && !ao) continue;
      const width = Math.max(base?.width ?? 0, ao?.width ?? 0), height = Math.max(base?.height ?? 0, ao?.height ?? 0);
      const out = new PNG({ width, height });
      for (let y = 0; y < height; ++y)
        for (let x = 0; x < width; ++x) {
          const at = (y * width + x) * 4;
          const u = (x + 0.5) / width, v = (y + 0.5) / height;
          out.data[at] = ao ? Math.round(255 + (sample(ao, u, v, 0) - 255) * strength) : 255;
          out.data[at + 1] = base ? Math.round(sample(base, u, v, 1)) : 255;
          out.data[at + 2] = base ? Math.round(sample(base, u, v, 2)) : 255;
          out.data[at + 3] = 255;
        }
      packed = doc.createTexture((surface ?? shade).getName() + ' packed').setMimeType('image/png').setImage(PNG.sync.write(out, { deflateLevel: 1 }));
      done.set(key, packed);
    }
    material.setMetallicRoughnessTexture(packed).setOcclusionTexture(packed).setOcclusionStrength(1);
    const target = material.getMetallicRoughnessTextureInfo();
    if (!surface) target.setTexCoord(shadeInfo.getTexCoord()).setWrapS(shadeInfo.getWrapS()).setWrapT(shadeInfo.getWrapT());
    material.getOcclusionTextureInfo().setTexCoord(target.getTexCoord());
  }
  for (const texture of doc.getRoot().listTextures())
    if (!texture.listParents().some((parent) => parent.propertyType !== 'Root')) texture.dispose();
  return skipped;
}

const mirrored = (m) =>
  m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]) < 0;

// options.read finds the files that a model names. It looks in the folder of the model by default.
export async function importModel(input, output, options = {}) {
  const other = await toGlb(readFileSync(input), basename(input), options.read ?? beside(input));
  if (!other) return importGltf(input, output, options);
  const made = output + '.source.glb';
  mkdirSync(dirname(output), { recursive: true });
  writeFileSync(made, other.glb);
  try {
    return { ...(await importGltf(made, output, options)), converted: other.notes };
  } finally {
    rmSync(made, { force: true });
  }
}

async function importGltf(input, output, options) {
  const { NodeIO } = await import('@gltf-transform/core');
  const { ALL_EXTENSIONS } = await import('@gltf-transform/extensions');
  const { compressTexture, dequantize, normals } = await import('@gltf-transform/functions');
  const { MeshoptDecoder } = await import('meshoptimizer');
  const { PNG } = (await import('pngjs')).default;
  const { compileScene } = await import('../assets/gltf.mjs');
  const { compileRig } = await import('./gltf.mjs');
  const { decodeJPEG, readWithImageFallbacks } = await import('../assets/geometry.mjs');
  const { decodeKtx2ToRgba, transcoder, validateTextureMode } = await import('../assets/textures.mjs');
  const textureMode = validateTextureMode(options.textures ?? 'fast');
  const compileOptions = {
    textures: textureMode,
    ...(options.basisDirectory ? { basisDirectory: options.basisDirectory } : {}),
    ...(options.uncompressedTextures ? { uncompressedTextures: options.uncompressedTextures } : {}),
    ...(options.textureCache ? { textureCache: options.textureCache } : {}),
    ...(options.storeTexture ? { storeTexture: options.storeTexture } : {}),
    ...(options.virtualGeometry === undefined ? {} : { virtualGeometry: options.virtualGeometry }),
    ...(options.virtualCharacters ? { virtualCharacters: true } : {}),
    ...(options.stream ? { stream: true } : {}),
    ...(options.pages ? { pages: options.pages } : {}),
    ...(options.fallback === undefined ? {} : { fallback: options.fallback }),
  };
  await MeshoptDecoder.ready;
  mkdirSync(dirname(output), { recursive: true });
  const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({ 'meshopt.decoder': MeshoptDecoder });
  const { json } = await io.readAsJSON(input);
  const { refused, leftOut: skipped } = foresee(json);
  if (refused.length) throw new Error(refused[0]);
  // Unnamed materials get the name the compilers give them.
  const leftOut = skipped, materials = (json.materials ?? []).map((material, i) => material.name || `Material${i}`);
  const uses = (name) => json.extensionsUsed?.includes(name);
  const adjust = json.skins?.length || json.animations?.length || json.materials?.some((material) =>
    material.emissiveTexture || (material.occlusionTexture?.strength ?? 1) !== 1 ||
    (material.occlusionTexture?.texCoord ?? 0) !== (material.pbrMetallicRoughness?.metallicRoughnessTexture?.texCoord ?? 0) ||
    material.pbrMetallicRoughness?.metallicRoughnessTexture?.index !== material.occlusionTexture?.index) ||
    json.meshes?.some((mesh) => mesh.primitives.some((primitive) => primitive.targets?.length)) ||
    ['KHR_draco_mesh_compression', 'KHR_texture_transform', 'EXT_texture_webp', 'EXT_texture_avif'].some(uses);
  if (!adjust) return { ...(await compileScene(input, output, compileOptions)), dropped: [], clips: [], leftOut, materials };
  if (uses('KHR_draco_mesh_compression')) {
    const draco = (await import('draco3dgltf')).default;
    io.registerDependencies({ 'draco3d.decoder': await draco.createDecoderModule() });
  }
  let basis;
  const decodeKTX2 = async (texture) => {
    basis ??= await transcoder(options.basisDirectory);
    return decodeKtx2ToRgba(basis, texture.getImage(), false);
  };
  const read = async () => {
    const doc = await readWithImageFallbacks(io, input, options.basisDirectory ? 'ktx2' : 'png');
    await doc.transform(dequantize());
    // Already decoded, and no encoder is loaded.
    for (const used of doc.getRoot().listExtensionsUsed())
      if (['EXT_meshopt_compression', 'KHR_draco_mesh_compression'].includes(used.extensionName)) used.dispose();
    // A WebP or AVIF image without a PNG or JPEG copy is decoded here. The compilers read PNG.
    for (const texture of doc.getRoot().listTextures())
      if (['image/webp', 'image/avif'].includes(texture.getMimeType())) await compressTexture(texture, { targetFormat: 'png' });
    for (const used of doc.getRoot().listExtensionsUsed()) if (['EXT_texture_webp', 'EXT_texture_avif'].includes(used.extensionName)) used.dispose();
    return doc;
  };
  // What both kinds of model share. The notes say what was skipped.
  const maps = async (doc) => {
    const dropped = bakeTransforms(doc);
    if (await packOcclusion(doc, { PNG, decodeJPEG, decodeKTX2 })) dropped.push('occlusion');
    return [...new Set([...dropped, ...(await packGlow(doc, { PNG, decodeJPEG, decodeKTX2 }))])];
  };
  let frozen;
  if (json.animations?.length) {
    const doc = await read(), clips = keepClips(doc);
    if (clips.length)
      try {
        for (const node of shownNodes(doc))
          if (node.getMesh() && !node.getSkin() && mirrored(node.getWorldMatrix())) throw new Error(`Bake mirrored transforms on ${node.getName()}`);
        const dropped = await maps(doc);
        if (doc.getRoot().listMeshes().some((mesh) => mesh.listPrimitives().some((p) => !p.getAttribute('NORMAL')))) await doc.transform(normals());
        return { ...(await compileRig(await io.writeBinary(doc), output, compileOptions)), dropped, clips, leftOut, materials };
      } catch (error) {
        frozen = String(error.message || error).split('\n')[0]; // Show the model anyway and say why it stands still.
      }
  }
  const still = output + '.still.glb';
  try {
    const doc = await read();
    const dropped = [...settle(doc), ...(await maps(doc))];
    await io.write(still, doc);
    return { ...(await compileScene(still, output, compileOptions)), dropped, clips: [], frozen, leftOut, materials };
  } finally {
    rmSync(still, { force: true });
  }
}


if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2);
  let textures = 'fast', basisDirectory, virtualGeometry = 'auto', virtualCharacters = false, stream = false, fallback;
  const uncompressedTextures = [];
  const positional = [];
  for (let i = 0; i < args.length; ++i) {
    if (args[i] === '--textures') textures = args[++i];
    else if (args[i].startsWith('--textures=')) textures = args[i].slice('--textures='.length);
    else if (args[i] === '--uncompressed-texture') uncompressedTextures.push(args[++i]);
    else if (args[i].startsWith('--uncompressed-texture=')) uncompressedTextures.push(args[i].slice('--uncompressed-texture='.length));
    else if (args[i] === '--basis') basisDirectory = args[++i];
    else if (args[i] === '--virtual-geometry') virtualGeometry = true;
    else if (args[i] === '--no-virtual-geometry') virtualGeometry = false;
    else if (args[i] === '--virtual-characters') virtualCharacters = true;
    else if (args[i] === '--stream') stream = true;
    else if (args[i] === '--fallback') fallback = Number(args[++i]);
    else positional.push(args[i]);
  }
  const [input, output, ...extra] = positional;
  if (!input || !output || extra.length) {
    console.error('Usage: node engine/animation/model.mjs <model> out/model [--textures fast|compressed] [--uncompressed-texture <name>] [--virtual-geometry|--no-virtual-geometry] [--virtual-characters] [--stream [--fallback 0.05]]');
    process.exit(2);
  }
  try {
    const named = extname(output) !== '', result = await importModel(input, named ? output : output + '.pack', { textures, basisDirectory, uncompressedTextures, virtualGeometry, virtualCharacters, stream, fallback });
    const file = named || !result.clips.length ? (named ? output : output + '.pack') : output + '.rig';
    if (!named && result.clips.length) renameSync(output + '.pack', file);
    for (const line of report(input, result)) console.log(line);
    console.log(`Wrote ${file}`);
  } catch (error) {
    console.error('\n' + failure(input, error).join('\n') + '\n');
    process.exitCode = 1;
  }
}
