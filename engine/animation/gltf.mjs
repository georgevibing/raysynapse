// Offline conversion of a default glTF scene to a rig and shared mesh payload.
import assert from 'node:assert/strict';
import { statSync } from 'node:fs';
import { basename } from 'node:path';
import { NodeIO, Primitive } from '@gltf-transform/core';
import { ALL_EXTENSIONS } from '@gltf-transform/extensions';
import { dequantize, tangents, unweld, weld } from '@gltf-transform/functions';
import { MeshoptDecoder } from 'meshoptimizer';
import { generateTangents } from '../assets/tangents.mjs';
import { decodeJPEG, drawableLobeMap, interleave, lobeExtensionJson, readWithImageFallbacks, selectUVs } from '../assets/geometry.mjs';
import { LIVING } from '../assets/convert.mjs';
import { gltfLobes, gltfWetting } from '../assets/lobes.mjs';
import { orderMeshes } from '../assets/triangle-order.mjs';
import {
  compressMipsToUastc,
  describeTextureCost,
  encoder,
  sourceFormatLabel,
  texture,
  transcoder,
  validateTextureMode,
} from '../assets/textures.mjs';
import { IDENTITY, writeRig } from './pack.mjs';
import { pagesBeside } from '../assets/cluster-pack.mjs';
import { skinnedDetail } from '../assets/skinned.mjs';

function hierarchy(scene) {
  const bones = [],
    ids = new Map();
  function visit(node, parent) {
    assert(!ids.has(node), 'Expected a tree of nodes');
    const id = bones.length;
    ids.set(node, id);
    bones.push({ node, parent });
    for (const child of node.listChildren()) visit(child, id);
  }
  for (const node of scene.listChildren()) visit(node, -1);
  return { bones, ids };
}

// Up to eight binding slots, sorted and normalized once at build time.
// Each skin has its own inverse bind space, even with shared bones.
function skinWeights(prim, count, skin) {
  const bytes = new Uint32Array(count * 16);
  const weights = new Float32Array(bytes.buffer);
  const sets = [];
  if (skin.rigid) {
    for (let i = 0; i < bytes.length; i += 16) {
      bytes[i] = skin.first;
      weights[i + 8] = 1;
    }
    return bytes;
  }
  for (let n = 0; n < 2; n++) {
    const j = prim.getAttribute(`JOINTS_${n}`),
      w = prim.getAttribute(`WEIGHTS_${n}`);
    if (!j && !w && n === 1) break;
    assert(
      j &&
        w &&
        j.getType() === 'VEC4' &&
        w.getType() === 'VEC4' &&
        j.getCount() === count &&
        w.getCount() === count,
      `Missing or invalid joint and weight set ${n}`,
    );
    sets.push([j.getArray(), w.getArray()]);
  }
  assert(
    !prim
      .listSemantics()
      .some(
        (name) => /^(JOINTS|WEIGHTS)_/.test(name) && !name.endsWith('_0') && !name.endsWith('_1'),
      ),
    'Bake to at most eight influences per vertex',
  );
  for (let i = 0; i < count; i++) {
    const slots = [];
    let sum = 0;
    for (const [j, w] of sets) {
      for (let k = i * 4; k < i * 4 + 4; k++) {
        if (w[k] === 0) continue;
        assert(
          Number.isFinite(w[k]) &&
            w[k] > 0 &&
            Number.isInteger(j[k]) &&
            j[k] >= 0 &&
            j[k] < skin.count,
          'Invalid skin weight or joint',
        );
        sum += w[k];
        slots.push([skin.first + j[k], w[k]]);
      }
    }
    assert(Number.isFinite(sum) && sum > 0, `Unweighted vertex at ${i}`);
    slots.sort((a, b) => b[1] - a[1]);
    for (const [k, [binding, weight]] of slots.entries()) {
      bytes[i * 16 + k] = binding;
      weights[i * 16 + 8 + k] = weight / sum;
    }
  }
  return bytes;
}

function deltas(target, first, count) {
  const arrays = ['POSITION', 'NORMAL', 'TANGENT'].map((s) => target.getAttribute(s)?.getArray());
  for (const a of arrays) if (a) assert.equal(a.length, count * 3, 'Invalid shape key length');
  const storage = new Uint32Array(count * 10);
  const floats = new Float32Array(storage.buffer);
  let length = 0;
  for (let i = 0; i < count; i++) {
    const j = i * 3;
    if (!arrays.some((a) => a && (a[j] !== 0 || a[j + 1] !== 0 || a[j + 2] !== 0))) continue;
    storage[length++] = first + i;
    for (const a of arrays) {
      if (a) floats.set(a.subarray(j, j + 3), length);
      length += 3;
    }
  }
  return storage.slice(0, length);
}

function geometry(root, bones, ids, preserveMaterial, file) {
  const bindings = [],
    morphs = [],
    draws = [],
    surfaces = [],
    images = [];
  const skins = new Map(),
    materials = new Map(),
    shapes = new Map();
  let vertices = 0,
    indices = 0;
  function binding(node) {
    const skin = node.getSkin();
    if (!skin) {
      bindings.push({ bone: ids.get(node), matrix: IDENTITY });
      return { first: bindings.length - 1, rigid: true };
    }
    if (!skins.has(skin)) {
      const joints = skin.listJoints(),
        matrices = skin.getInverseBindMatrices();
      if (matrices) {
        assert.equal(matrices.getCount(), joints.length);
        assert.equal(matrices.getType(), 'MAT4');
      }
      skins.set(skin, { first: bindings.length, count: joints.length });
      for (const [i, joint] of joints.entries()) {
        assert(ids.has(joint), 'Joint outside default scene');
        bindings.push({ bone: ids.get(joint), matrix: matrices?.getElement(i, []) ?? IDENTITY });
      }
    }
    return skins.get(skin);
  }
  function map(image, info, kind, preserve = false, cutout = 0) {
    if (!image) return -1;
    assert(
      info.getTexCoord() === 0 && !info.getExtension('KHR_texture_transform'),
      'Bake texture transforms and maps to UV0',
    );
    const index = images.findIndex(
      (x) => x.image === image && x.kind === kind && x.cutout === cutout,
    );
    if (index >= 0) {
      images[index].preserve ||= preserve;
      return index;
    }
    assert(['image/png', 'image/jpeg', 'image/ktx2'].includes(image.getMimeType()),
      'Use PNG, JPEG or KTX2 maps');
    images.push({ image, kind, preserve, cutout });
    return images.length - 1;
  }
  function material(m) {
    if (materials.has(m)) return materials.get(m);
    assert(!m?.getEmissiveTexture(), 'Bake emission to a constant emissive factor');
    assert(
      !m?.getOcclusionTexture() || m.getOcclusionTexture() === m.getMetallicRoughnessTexture(),
      'Pack AO into the red channel of the metallic-roughness map',
    );
    const name = m?.getName() || `Surface${surfaces.length}`;
    const gain = m?.getExtension('KHR_materials_emissive_strength')?.getEmissiveStrength() ?? 1;
    const factors = [
      ...(m?.getBaseColorFactor() ?? [1, 1, 1, 1]),
      ...(m?.getEmissiveFactor() ?? [0, 0, 0]).map((c) => c * gain),
      m?.getRoughnessFactor() ?? 1,
      m?.getMetallicFactor() ?? 1,
      m?.getNormalScale() ?? 1,
      m?.getAlphaMode() === 'MASK' ? m.getAlphaCutoff() : 0,
    ];
    const fine = preserveMaterial?.(name, m) ?? false;
    if (m?.getOcclusionTexture()) {
      const info = m.getOcclusionTextureInfo();
      assert(
        info.getTexCoord() === 0 && !info.getExtension('KHR_texture_transform'),
        'Bake occlusion to UV0',
      );
    }
    const slots = [
      map(
        m?.getBaseColorTexture(),
        m?.getBaseColorTextureInfo(),
        'base',
        fine || m?.getAlphaMode() !== 'OPAQUE',
        factors[3] > 0 ? factors[10] / factors[3] : 0,
      ),
      map(m?.getNormalTexture(), m?.getNormalTextureInfo(), 'normal', fine),
      map(m?.getMetallicRoughnessTexture(), m?.getMetallicRoughnessTextureInfo(), 'orm', fine),
      Number(m?.getAlphaMode() === 'BLEND'),
      Number(m?.getDoubleSided() ?? false),
    ];
    // Transmission, volume, ior, sheen, specular, anisotropy and clear coat, and their maps on UV0
    // without a transform. Null when neutral. The sheen and specular colours are sRGB images
    // ('base'), the others linear ('orm'). A map on another UV set stays -1 and is listed.
    const resolve = (_, entry) => {
      const found = drawableLobeMap(m, entry);
      return found ? map(found.texture, found.info, entry.kind === 'srgb' ? 'base' : 'orm', fine) : -1;
    };
    const lobes = m ? gltfLobes(lobeExtensionJson(m), name, file, resolve) : null;
    materials.set(m, surfaces.length);
    surfaces.push({ source: m, name, factors, slots, lobes, wetting: gltfWetting(m?.getExtras(), name, file) });
    return surfaces.length - 1;
  }
  for (const { node } of bones) {
    const mesh = node.getMesh();
    if (!mesh) continue;
    const skin = binding(node);
    assert(mesh.listPrimitives().length, 'Mesh has no primitives');
    const rest = node.getWeights().length ? node.getWeights() : mesh.getWeights();
    const targets = mesh.listPrimitives()[0].listTargets();
    assert(!rest.length || rest.length === targets.length, 'Invalid rest weight count');
    const offset = morphs.length;
    shapes.set(node, { offset, count: targets.length });
    for (const [i, target] of targets.entries()) {
      morphs.push({
        name: target.getName() || `Shape${i}`,
        rest: rest[i] ?? 0,
        chunks: [],
      });
    }
    for (const prim of mesh.listPrimitives()) {
      assert.equal(prim.getMode(), Primitive.Mode.TRIANGLES);
      const position = prim.getAttribute('POSITION');
      const count = position.getCount();
      assert.equal(prim.getAttribute('NORMAL')?.getCount(), count, 'Export normals for every mesh');
      assert.equal(prim.listTargets().length, targets.length);
      const shaped = new Set();
      for (const [i, target] of prim.listTargets().entries()) {
        const shape = morphs[offset + i];
        const chunk = deltas(target, vertices, count);
        shape.chunks.push(chunk);
        for (let at = 0; at < chunk.length; at += 10) shaped.add(chunk[at]);
      }
      const vertex = interleave(prim);
      const index = Uint32Array.from(prim.getIndices().getArray(), (i) => {
        assert(i < count, 'Vertex index outside primitive');
        return vertices + i;
      });
      const surface = material(prim.getMaterial());
      if (surfaces[surface].slots.slice(0, 3).some((slot) => slot >= 0))
        assert(prim.getAttribute('TEXCOORD_0'), 'Missing UV0');
      draws.push({
        surface,
        vertex,
        index,
        first: indices,
        min: position.getMin([]),
        max: position.getMax([]),
        weights: skinWeights(prim, count, skin),
        start: vertices,
        skin,
        shaped: [...shaped],
        blends: !!surfaces[surface].slots[3],
      });
      vertices += count;
      indices += index.length;
    }
  }
  assert(draws.length > 0 && vertices > 0 && bindings.length > 0, 'No geometry in default scene');
  const clips = root
    .listAnimations()
    .map((anim, i) => compileClip(anim, i, ids, shapes))
    .filter(Boolean);
  assert.equal(
    new Set(clips.map((clip) => clip.name)).size,
    clips.length,
    'Use unique animation names',
  );
  return { bones, bindings, morphs, draws, surfaces, images, clips, vertices, indices };
}

function compileClip(animation, index, ids, shapes) {
  const tracks = [];
  let duration = 0;
  for (const ch of animation.listChannels()) {
    const node = ch.getTargetNode();
    if (!ids.has(node)) continue;
    const channel = ['translation', 'rotation', 'scale', 'weights'].indexOf(ch.getTargetPath());
    const sampler = ch.getSampler(),
      times = sampler.getInput().getArray(),
      output = sampler.getOutput();
    const interpolation = ['STEP', 'LINEAR', 'CUBICSPLINE'].indexOf(sampler.getInterpolation());
    assert(channel >= 0 && interpolation >= 0, 'Unsupported glTF animation channel');
    const multiple = interpolation === 2 ? 3 : 1;
    const width = channel === 3 ? shapes.get(node)?.count : 1;
    const target = channel === 3 ? shapes.get(node)?.offset : ids.get(node);
    assert(width > 0, 'Weights track has no shape keys');
    assert.equal(output.getCount(), times.length * multiple * width, 'Invalid animation samples');
    assert.equal(output.getElementSize(), [3, 4, 3, 1][channel]);
    duration = Math.max(duration, times.at(-1));
    // Weights are a flat stream of scalars. Split by target, preserving the
    // in/value/out triplet grouping for each key, including cubic splines.
    for (let j = 0; j < width; j++) {
      const values = new Float32Array(times.length * multiple * 4);
      const sample = [];
      for (let k = 0; k < times.length * multiple; k++) {
        output.getElement(k * width + j, sample);
        values.set(sample, 4 * k);
      }
      tracks.push({ channel, target: target + j, interpolation, times, values });
    }
  }
  if (!tracks.length) return null;
  return { name: animation.getName() || `Clip${index}`, duration, tracks };
}

// The data of a VRM avatar about its face and loose parts, as convert.mjs left it in the scene, with the joints of this rig.
// Leaves out what is not in the scene and chains that no motion can follow. Null when nothing is left.
function livingNotes(scene, bones, morphs) {
  const notes = scene.getExtras()?.[LIVING];
  if (!notes) return null;
  const places = new Map(), shapes = new Set(morphs.map(({ name }) => name)), used = new Set();
  bones.forEach(({ node }, i) => {
    const id = node.getExtras()?.[LIVING];
    if (Number.isInteger(id)) places.set(id, i);
  });
  const below = (bone, above) => {
    for (let i = bones[bone].parent; i >= above; i = bones[i].parent) if (i === above) return true;
    return false;
  };
  const face = {
    ...notes.face,
    expressions: notes.face.expressions.map((one) => ({ ...one, shapes: one.shapes.filter(([shape]) => shapes.has(shape)) })).filter((one) => one.shapes.length),
    joints: notes.face.joints.filter(([, node]) => places.has(node)).map(([name, node]) => [name, places.get(node)]),
  };
  const bodies = [], kept = new Map();
  notes.swing.bodies.forEach(({ node, ...body }, i) => {
    if (places.has(node)) kept.set(i, bodies.push({ ...body, bone: places.get(node) }) - 1);
  });
  const clamp = (x, most) => Math.min(Math.max(x, 0), most);
  const chains = notes.swing.chains.map(({ joints, bodies: near, ...chain }) => ({
    ...chain,
    bodies: [...new Set(near.filter((id) => kept.has(id)).map((id) => kept.get(id)))],
    joints: joints.map(({ node, ...joint }) => ({
      ...joint, bone: places.get(node), stiffness: clamp(joint.stiffness, 1000), drag: clamp(joint.drag, 1), gravity: Math.min(Math.max(joint.gravity, -1000), 1000),
      radius: clamp(joint.radius, 1000), down: Math.hypot(...joint.down) > 1e-6 ? joint.down : [0, -1, 0],
    })),
  })).filter(({ joints, tip }) => {
    const ends = tip.some((x) => x !== 0), ids = joints.map(({ bone }) => bone);
    if (ids.length < (ends ? 1 : 2) || ids.some((bone, i) => bone === undefined || used.has(bone) || (i && !below(bone, ids[i - 1])))) return false;
    for (const bone of ids) used.add(bone);
    return true;
  });
  return face.expressions.length || face.joints.length || chains.length ? { face, swing: { bodies, chains } } : null;
}

// A filtered mask can erase a fine line or thicken a cutout at distance. Keep
// the same fraction of texel centres above the alpha test at every useful
// level. Pick the nearest attainable coverage, preferring the smallest edit.
function preserveCoverage(mips, cutoff) {
  const threshold = Math.ceil(255 * cutoff);
  if (threshold < 1 || threshold > 255) return;
  const base = mips[0];
  let visible = 0;
  for (let i = 3; i < base.length; i += 4) if (base[i] >= threshold) visible++;
  for (const mip of mips.slice(1)) {
    if (mip.length < 4 * 16) break;
    const histogram = new Uint32Array(256);
    for (let i = 3; i < mip.length; i += 4) histogram[mip[i]]++;
    const goal = (visible * mip.length) / base.length;
    let count = 0,
      best = Number.POSITIVE_INFINITY,
      chosen = threshold;
    for (let k = 255; k >= 1; k--) {
      count += histogram[k];
      const error = Math.abs(count - goal);
      if (
        error < best ||
        (error === best && Math.abs(k - threshold) < Math.abs(chosen - threshold))
      ) {
        best = error;
        chosen = k;
      }
    }
    const scale = Math.max(0.25, Math.min(4, (threshold - 0.5) / (chosen - 0.5)));
    if (scale === 1) continue;
    for (let i = 3; i < mip.length; i += 4) mip[i] = Math.min(255, Math.round(mip[i] * scale));
  }
}

// Accept a filesystem path or in-memory binary glTF. Host policies choose
// texture compression, reserved names and the binary format identifiers.
export async function compileRig(input, output, options = {}) {
  const { encodeImage, preserveMaterial, basisDirectory, texturePrefix = '' } = options;
  const textureMode = validateTextureMode(options.textures ?? 'fast');
  if (options.requireClip)
    assert(typeof output === 'string' && /\.rig$/i.test(output), 'Choose a .rig destination for animation preview');
  if (typeof input === 'string') {
    const target = statSync(output, { bigint: true, throwIfNoEntry: false });
    if (target) {
      const source = statSync(input, { bigint: true });
      assert(source.dev !== target.dev || source.ino !== target.ino,
        'Choose a different output file to avoid replacing the source model');
    }
  }
  await MeshoptDecoder.ready;
  const io = new NodeIO()
    .registerExtensions(ALL_EXTENSIONS)
    .registerDependencies({ 'meshopt.decoder': MeshoptDecoder });
  // A custom encoder can consume KTX2 before the packer. WebP isn't a supported rig map.
  const doc = await readWithImageFallbacks(io, input, encodeImage || basisDirectory ? 'ktx2' : 'png');
  const root = doc.getRoot();
  await doc.transform(dequantize());
  const scene = root.getDefaultScene() ?? root.listScenes()[0];
  assert(scene, 'No glTF scene');
  const { bones, ids } = hierarchy(scene);
  const meshes = new Set(bones.map(({ node }) => node.getMesh()).filter(Boolean));
  selectUVs([...meshes].flatMap(mesh => mesh.listPrimitives()));
  // Avoid expanding every morph to triangle corners when Blender already supplied tangents.
  if (
    root
      .listMeshes()
      .some((mesh) =>
        mesh
          .listPrimitives()
          .some((p) => p.getAttribute('TEXCOORD_0') && !p.getAttribute('TANGENT')),
      )
  )
    await doc.transform(unweld(), tangents({ generateTangents }), weld());
  else await doc.transform(weld({ overwrite: false }));
  await orderMeshes([...meshes].flatMap(mesh => mesh.listPrimitives()));

  const { bindings, morphs, draws, surfaces, images, clips } = geometry(
    root,
    bones,
    ids,
    preserveMaterial,
    typeof input === 'string' ? basename(input) : undefined,
  );
  // Only compiled clips count. Source channels may all point outside this scene.
  if (options.requireClip)
    assert(clips.length, 'No animation clip in the selected scene. Export animation on its nodes and retry.');
  // Simpler versions, and the clusters that `virtualGeometry` asks for as it does in readGeometry(). Version 1 of the
  // format has no room for them. `detail: false` leaves them out, for a check that needs the triangles alone.
  if (options.detail !== false && (options.version ?? 2) >= 2)
    await skinnedDetail(draws, bones.map(({ parent }) => ({ parent })), bindings, options.virtualGeometry);
  const originalMimes = images.map(({ image }) => image.getMimeType());
  for (const { image } of images) await decodeJPEG(image);
  const maps = images.map((entry) => (encodeImage ? encodeImage(entry) : entry.image));
  const hasKtx2 = maps.some((entry) => entry.getMimeType() === 'image/ktx2');
  const basis = hasKtx2 || basisDirectory ? await transcoder(basisDirectory) : undefined;
  const basisEncoder = textureMode === 'compressed' ? await encoder() : undefined;
  const legacyBc7 = Boolean(basisDirectory && options.textures === undefined);
  const rig = {
    bones: bones.map(({ node, parent }, i) => ({
      name: node.getName() || `Bone${i}`,
      parent,
      translation: node.getTranslation(),
      rotation: node.getRotation(),
      scale: node.getScale(),
    })),
    bindings,
    influences: draws.map((draw) => draw.weights),
    morphs,
    clips,
    living: livingNotes(scene, bones, morphs),
  };
  const keepUncompressed = new Set(options.uncompressedTextures ?? []);
  const textureNames = images.map(
    ({ image }, index) => `${texturePrefix}${image.getName() || `map${index}`}`,
  );
  const mesh = {
    draws: draws.map((draw) => ({
      node: 0,
      material: draw.surface,
      first: draw.first,
      count: draw.index.length,
      min: draw.min,
      max: draw.max,
      ...(draw.levels?.length ? { levels: draw.levels } : {}),
      ...(draw.clusters ? { clusters: draw.clusters } : {}),
    })),
    materials: surfaces.map(({ name, factors, slots, lobes, wetting }) => ({
      name,
      factors,
      maps: slots.slice(0, 3),
      blend: !!slots[3],
      both: !!slots[4],
      ...(lobes ? { lobes } : {}),
      ...(wetting ? { wetting } : {}),
    })),
    vertices: draws.map((draw) => draw.vertex),
    indices: draws.map((draw) => draw.index),
    textures: images.map(({ kind, cutout }, index) => () => {
      const srgb = kind === 'base';
      const srcFormat = sourceFormatLabel(maps[index], originalMimes[index]);
      const rawName = images[index].image.getName() || `map${index}`;
      const effectiveMode =
        keepUncompressed.has(textureNames[index]) || keepUncompressed.has(rawName)
          ? 'fast'
          : textureMode;
      const baseMap = texture(basis, maps[index], srgb, {
        mode: cutout && effectiveMode === 'compressed' ? 'fast' : effectiveMode,
        basisEncoder,
        legacyBc7,
        originalMime: originalMimes[index],
        stream: options.stream,
      });
      if (cutout && baseMap.format === 1) preserveCoverage(baseMap.mips, cutout);
      const finalMap =
        cutout && effectiveMode === 'compressed' && baseMap.format === 1
          ? compressMipsToUastc(basisEncoder, baseMap, srgb, { stream: options.stream })
          : baseMap;
      return { name: textureNames[index], ...finalMap, sourceFormat: srcFormat };
    }),
  };
  if (options.describeMaterial) {
    // Match the static compiler contract while preserving the name of each
    // packed use of a texture, including colour-space and cutout variants.
    const textures = images.map(({ image }, i) => ({ image, getName: () => textureNames[i] }));
    for (const [i, record] of mesh.materials.entries()) {
      const source = surfaces[i].source ?? doc.createMaterial(record.name);
      options.describeMaterial(source, record, textures);
    }
  }
  const counts = writeRig(output, rig, mesh, { ...options, pages: options.stream ? options.pages ?? pagesBeside(output) : undefined });
  return {
    ...counts,
    textures: counts.textures.map(describeTextureCost),
    draws: draws.length,
    maps: images.length,
    bones: bones.length,
    bindings: bindings.length,
    morphs: morphs.length,
    clips: clips.length,
    expressions: rig.living?.face.expressions.length ?? 0,
    swinging: rig.living?.swing.chains.length ?? 0,
  };
}
