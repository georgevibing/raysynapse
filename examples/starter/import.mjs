// SPDX-License-Identifier: MIT
// Import one GLB for a starter project. A model with animation keeps its skeleton and clips.
//   node import.mjs model.glb model.pack
import { mkdirSync, rmSync } from 'node:fs';
import { basename, dirname } from 'node:path';
import { pathToFileURL } from 'node:url';

const HELP = [
  [/ENOENT/, 'Check the file name.'],
  [/mirrored or singular/i, 'In Blender select the object, press Ctrl+A and apply All Transforms, then export again.'],
  [/draco/i, 'Export again without Draco compression. Meshopt compression is supported.'],
  [/texture transform|UV set|TEXCOORD/i, 'Export with one UV map and no texture offset, rotation or scale.'],
  [/TRIANGLES|triangle/i, 'Export triangle meshes. Points and lines are not supported.'],
  [/ktx2|basis|webp|image/i, 'Export textures as PNG or JPEG.'],
  [/typed array|Invalid glTF|JSON|magic|glb|bounds of the DataView/i, 'The file is damaged or is not a GLB. Export it again as glTF Binary (.glb).'],
];
export const advise = (message) =>
  HELP.find(([pattern]) => pattern.test(message))?.[1] ?? 'Export a plain triangle mesh as glTF Binary (.glb) and try again.';

const NOTES = {
  skeleton: 'It has no animation, so it stands in its rest pose. Export its actions with it to play them.',
  animation: 'Its animation was skipped.',
  shapes: 'Its shape keys were skipped. They need an animation that moves them.',
  occlusion: 'Its occlusion map was skipped. Put it on the same UV map as the other textures, without a texture offset or scale.',
  glow: 'Its glow texture was skipped. Give glowing parts their own material with a plain emission colour.',
};

// Nodes of the one scene that is imported.
function shownNodes(doc) {
  const root = doc.getRoot(), shown = new Set();
  (root.getDefaultScene() ?? root.listScenes()[0])?.traverse((node) => shown.add(node));
  return shown;
}

// Without its texture a glow would cover the whole surface. Returns true after removing one.
function dropGlow(doc) {
  let found = false;
  for (const material of doc.getRoot().listMaterials())
    if (material.getEmissiveTexture()) {
      found = true;
      material.setEmissiveTexture(null).setEmissiveFactor([0, 0, 0]);
    }
  return found;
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
  if (dropGlow(doc)) dropped.add('glow');
  return [...dropped];
}

// The pack reads occlusion from the red channel of the metallic-roughness map. glTF keeps it
// in its own image and ignores that red channel. Combine them, or write white without one.
// Returns true after skipping occlusion that uses another UV map.
export async function packOcclusion(doc, { PNG, decodeJPEG }) {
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
      const copy = doc.createTexture().setImage(texture.getImage()).setMimeType(texture.getMimeType());
      await decodeJPEG(copy);
      decoded.set(texture, copy.getMimeType() === 'image/png' ? PNG.sync.read(Buffer.from(copy.getImage())) : null);
      copy.dispose();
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

export async function importModel(input, output) {
  const { NodeIO } = await import('@gltf-transform/core');
  const { ALL_EXTENSIONS } = await import('@gltf-transform/extensions');
  const { dequantize, normals } = await import('@gltf-transform/functions');
  const { MeshoptDecoder } = await import('meshoptimizer');
  const { PNG } = (await import('pngjs')).default;
  const { compileScene } = await import('../../engine/assets/gltf.mjs');
  const { compileRig } = await import('../../engine/animation/gltf.mjs');
  const { decodeJPEG, readWithImageFallbacks } = await import('../../engine/assets/geometry.mjs');
  await MeshoptDecoder.ready;
  mkdirSync(dirname(output), { recursive: true });
  const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({ 'meshopt.decoder': MeshoptDecoder });
  const { json } = await io.readAsJSON(input);
  const adjust = json.skins?.length || json.animations?.length || json.materials?.some((material) =>
    material.emissiveTexture || (material.occlusionTexture?.strength ?? 1) !== 1 ||
    (material.occlusionTexture?.texCoord ?? 0) !== (material.pbrMetallicRoughness?.metallicRoughnessTexture?.texCoord ?? 0) ||
    material.pbrMetallicRoughness?.metallicRoughnessTexture?.index !== material.occlusionTexture?.index) ||
    json.meshes?.some((mesh) => mesh.primitives.some((primitive) => primitive.targets?.length));
  if (!adjust) return { ...(await compileScene(input, output)), dropped: [], clips: [] };
  const read = async () => {
    const doc = await readWithImageFallbacks(io, input, 'png');
    await doc.transform(dequantize());
    // Already decoded, and no encoder is loaded.
    for (const used of doc.getRoot().listExtensionsUsed()) if (used.extensionName === 'EXT_meshopt_compression') used.dispose();
    return doc;
  };
  let frozen;
  if (json.animations?.length) {
    const doc = await read(), clips = keepClips(doc);
    if (clips.length)
      try {
        for (const node of shownNodes(doc))
          if (node.getMesh() && !node.getSkin() && mirrored(node.getWorldMatrix())) throw new Error(`Bake mirrored transforms on ${node.getName()}`);
        const dropped = dropGlow(doc) ? ['glow'] : [];
        if (await packOcclusion(doc, { PNG, decodeJPEG })) dropped.push('occlusion');
        if (doc.getRoot().listMeshes().some((mesh) => mesh.listPrimitives().some((p) => !p.getAttribute('NORMAL')))) await doc.transform(normals());
        return { ...(await compileRig(await io.writeBinary(doc), output)), dropped, clips };
      } catch (error) {
        frozen = String(error.message || error).split('\n')[0]; // Show the model anyway and say why it stands still.
      }
  }
  const still = output + '.still.glb';
  try {
    const doc = await read();
    const dropped = settle(doc);
    if (await packOcclusion(doc, { PNG, decodeJPEG })) dropped.push('occlusion');
    await io.write(still, doc);
    return { ...(await compileScene(still, output)), dropped, clips: [], frozen };
  } finally {
    rmSync(still, { force: true });
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [input, output] = process.argv.slice(2);
  const name = 'models/' + basename(input ?? '');
  try {
    const { draws, dropped, clips, frozen } = await importModel(input, output);
    const plays = clips.length ? `, plays ${clips.join(', ')}` : '';
    console.log(`${name} imported, ${draws} ${draws === 1 ? 'draw' : 'draws'}${plays}`);
    if (frozen) console.log(`${name}: It stands still because its animation could not be used. ${frozen}`);
    for (const note of dropped) console.log(`${name}: ${NOTES[note]}`);
  } catch (error) {
    const missing = error.code === 'ERR_MODULE_NOT_FOUND';
    const reason = String(error.message || error).split('\n')[0];
    console.error(`\n${name} could not be imported. ${reason}`);
    console.error(missing ? 'Run pnpm install --frozen-lockfile in the RaySynapse checkout.' : advise(reason));
    console.error(missing ? '' : 'Or move the file out of models/ to build without it.\n');
    process.exitCode = 1;
  }
}
