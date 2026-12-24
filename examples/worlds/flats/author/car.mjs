// SPDX-License-Identifier: MIT
// Makes the car of Salt Flats from "Car Concept" by Eric Chadwick, Darmstadt Graphics Group (CC BY 4.0).
//
//   node examples/worlds/flats/author/car.mjs CarConcept.glb examples/worlds/flats/car.glb
//
// The licence leaves out the logos on the model. This removes the plate, the emblem and the lettering
// on the tyres, keeps the carmine paint and joins parts that share a material.
import { flatten, join } from '@gltf-transform/functions';
import { open, save } from './pack.mjs';

const [source, target] = process.argv.slice(2);
if (!target) throw new Error('Usage: node car.mjs CarConcept.glb car.glb');
const document = await open(source), root = document.getRoot();
for (const node of root.listNodes())
  if (['License Plate', 'InteriorSteeringEmblem'].includes(node.getName())) node.dispose();
for (const extension of root.listExtensionsUsed())
  if (['KHR_materials_variants', 'KHR_materials_iridescence'].includes(extension.extensionName)) extension.dispose();
for (const material of root.listMaterials()) {
  // Most parts point their glow at a black spot in the picture of the plate.
  if (material.getEmissiveTexture() && material.getName() !== 'Dashboard') material.setEmissiveTexture(null).setEmissiveFactor([0, 0, 0]);
  if (!material.getName()) material.setName('Black');
  if (material.getName() === 'Tireside')
    material.setBaseColorTexture(null).setNormalTexture(null).setBaseColorFactor([.012, .012, .013, 1]).setRoughnessFactor(.75);
  material.setName(material.getName().replace(' Carmine', ''));
}
await document.transform(flatten(), join({ keepNamed: false }));
root.getAsset().copyright = 'Car Concept by Eric Chadwick of Darmstadt Graphics Group GmbH, 2024. CC BY 4.0. Changed: logos removed, parts joined.';
await save(document, target, { '': 1024 }, { Black: [.4, .0002], Rim1: [.5, .0002], Brake: [.4, .0005], Rim2: [.5, .0004] });
