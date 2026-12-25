// SPDX-License-Identifier: MIT
// Takes the ends of a few hair cards off the driver. They came through the skin at the parting and showed as a dark speck.
// Run it once on a new driver.glb, after pack.mjs. Its pictures stay as they are.
//
//   node examples/worlds/flats/author/tidy.mjs examples/worlds/flats/driver.glb
import { ALL_EXTENSIONS } from '@gltf-transform/extensions';
import { NodeIO } from '@gltf-transform/core';
import { MeshoptDecoder, MeshoptEncoder } from 'meshoptimizer';

await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready]);
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({ 'meshopt.decoder': MeshoptDecoder, 'meshopt.encoder': MeshoptEncoder });
const file = process.argv[2], document = await io.read(file);
const low = [.008, 1.566, .110], high = [.030, 1.5775, .135]; // Metres, in the pose of the model.
for (const node of document.getRoot().listNodes()) {
  const skin = node.getSkin(), part = node.getMesh()?.listPrimitives()[0];
  if (!skin || part.getMaterial().getName() !== 'hair') continue;
  const back = skin.getInverseBindMatrices(), joints = skin.listJoints().map((joint) => joint.getWorldMatrix());
  const [place, joint, weight] = ['POSITION', 'JOINTS_0', 'WEIGHTS_0'].map((name) => part.getAttribute(name));
  const by = (m, v) => [0, 1, 2].map((r) => m[r] * v[0] + m[r + 4] * v[1] + m[r + 8] * v[2] + m[r + 12]);
  const posed = (i) => {
    const v = place.getElement(i, []), j = joint.getElement(i, []), sum = [0, 0, 0];
    weight.getElement(i, []).forEach((w, k) => { if (w) by(joints[j[k]], by(back.getElement(j[k], []), v)).forEach((x, r) => { sum[r] += w * x; }); });
    return sum;
  };
  const corners = part.getIndices().getArray(), kept = [];
  for (let i = 0; i < corners.length; i += 3) {
    const three = [corners[i], corners[i + 1], corners[i + 2]], middle = [0, 0, 0];
    for (const corner of three) posed(corner).forEach((x, r) => { middle[r] += x / 3; });
    if (!middle.every((x, r) => x > low[r] && x < high[r])) kept.push(...three);
  }
  console.log(`${(corners.length - kept.length) / 3} of ${corners.length / 3} triangles of the hair taken off`);
  part.getIndices().setArray(new corners.constructor(kept));
}
await io.write(file, document);
