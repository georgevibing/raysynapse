// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { collectMaterials } from '../materials/from-gltf.mjs';

// The card needs generated tangents. The skinned ribbon already has a frame,
// a morph and a clip. Both must keep their original packed representation.
export async function checkUVSelection(source, io, compile, output) {
  const doc = await io.readBinary(await io.writeBinary(source));
  const mesh = doc.getRoot().listMeshes()[0];
  const [first] = mesh.listPrimitives();
  const second = first.clone();
  if (first.listTargets().length) mesh.addPrimitive(second);
  else doc.getRoot().listMeshes()[1].addPrimitive(second);
  const material = first.getMaterial();
  const normal = material.getBaseColorTexture().clone().setName('normal');
  const data = normal.clone().setName('orm');
  material.setNormalTexture(normal).setMetallicRoughnessTexture(data).setOcclusionTexture(data);
  const slots = [
    material.getBaseColorTextureInfo(), material.getNormalTextureInfo(),
    material.getMetallicRoughnessTextureInfo(), material.getOcclusionTextureInfo(),
  ];
  const original = first.getAttribute('TEXCOORD_0');
  const good = original.clone().setArray(Uint16Array.from(original.getArray(), x => Math.round(x * 65535)))
    .setNormalized(true);
  const mirror = original.clone().setArray(original.getArray().map((x, i) => i % 2 ? x : 1 - x));
  const run = async () => {
    const library = collectMaterials({ project: 'demo', scene: 'test' });
    await compile(await io.writeBinary(doc), output, library);
    return library.serialize();
  };
  for (const p of [first, second]) p.setAttribute('TEXCOORD_0', good);
  const sidecar = await run();
  const expected = readFileSync(output);

  for (const p of [first, second]) p.setAttribute('TEXCOORD_0', mirror).setAttribute('TEXCOORD_1', good);
  await run();
  assert.notDeepEqual(readFileSync(output), expected);
  for (const info of slots) info.setTexCoord(1);
  assert.equal(await run(), sidecar);
  assert.deepEqual(readFileSync(output), expected);
  for (const info of slots.slice(1)) {
    info.setTexCoord(0);
    await assert.rejects(run(), /TEXCOORD_1 and TEXCOORD_0/);
    info.setTexCoord(1);
  }
  for (const bad of [null, original.clone().setArray(original.getArray().slice(2)), first.getAttribute('NORMAL')]) {
    second.setAttribute('TEXCOORD_1', bad);
    await assert.rejects(run(), /missing or invalid TEXCOORD_1/);
  }
  assert.deepEqual(readFileSync(output), expected);
}
