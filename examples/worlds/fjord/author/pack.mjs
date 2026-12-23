// SPDX-License-Identifier: MIT
// Makes the models of the fjord small, in the repository and in the download. The model compiler reads the result.
//   node pack.mjs IN.glb OUT.glb [steps in a metre, 512 when left out] [bits of a normal, 10 when left out]
// Places, texture places and colours become short binary fractions. As 32 bit numbers they end in zeros, and zeros cost
// nothing in a compressed download. Numbers of 8 or 16 bits with a scale would come out of the compiler with noisy ends.
import { statSync } from 'node:fs';
import { NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS, EXTMeshoptCompression } from '@gltf-transform/extensions';
import { quantize, reorder } from '@gltf-transform/functions';
import { MeshoptDecoder, MeshoptEncoder } from 'meshoptimizer';

const [input, output, steps = '512', bits = '10'] = process.argv.slice(2);
if (!output) throw new Error('Usage: node pack.mjs IN.glb OUT.glb [steps in a metre]');
await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready]);
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({ 'meshopt.decoder': MeshoptDecoder, 'meshopt.encoder': MeshoptEncoder });
const doc = await io.read(input);
const short = (attribute, unit) => {
  if (!attribute) return;
  const out = new Float32Array(attribute.getCount() * attribute.getElementSize()), row = [];
  for (let i = 0; i < attribute.getCount(); ++i) attribute.getElement(i, row).forEach((x, k) => (out[i * row.length + k] = Math.round(x * unit) / unit));
  attribute.setArray(out).setNormalized(false);
};
for (const mesh of doc.getRoot().listMeshes())
  for (const part of mesh.listPrimitives()) {
    short(part.getAttribute('POSITION'), Number(steps));
    short(part.getAttribute('COLOR_0'), 256);
    const uv = part.getAttribute('TEXCOORD_0');
    short(uv, uv && Math.max(...uv.getMax([0, 0]).map(Math.abs), ...uv.getMin([0, 0]).map(Math.abs)) > 1.01 ? 512 : 8192);
  }
await doc.transform(
  reorder({ encoder: MeshoptEncoder, target: 'size' }),
  quantize({ pattern: /^(NORMAL|JOINTS|WEIGHTS)/, quantizeNormal: Number(bits), quantizeWeight: 8 }),
);
doc.createExtension(EXTMeshoptCompression).setRequired(true).setEncoderOptions({ method: EXTMeshoptCompression.EncoderMethod.QUANTIZE });
await io.write(output, doc);
console.log(`${output}: ${(statSync(input).size / 1e6).toFixed(1)} to ${(statSync(output).size / 1e6).toFixed(1)} MB`);
