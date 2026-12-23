// SPDX-License-Identifier: MIT
// Gives the Blender export its maps and packs it into the file the game builds from.
//   node examples/orbit/author/compact.mjs out/lagoon.glb out/lagoon-maps examples/orbit/lagoon.glb
import {readFile} from "node:fs/promises"
import {statSync} from "node:fs"
import {join} from "node:path"
import {Logger, NodeIO} from "@gltf-transform/core"
import {ALL_EXTENSIONS, EXTTextureWebP} from "@gltf-transform/extensions"
import {dedup, meshopt, prune, weld} from "@gltf-transform/functions"
import {MeshoptDecoder, MeshoptEncoder} from "meshoptimizer"

const [source, folder, target] = process.argv.slice(2)
if (!source || !folder || !target) throw new Error("Usage: node compact.mjs exported.glb maps-folder lagoon.glb")
await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready])
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS)
    .registerDependencies({"meshopt.decoder": MeshoptDecoder, "meshopt.encoder": MeshoptEncoder})
const doc = (await io.read(source)).setLogger(new Logger(Logger.Verbosity.ERROR))
doc.createExtension(EXTTextureWebP).setRequired(true)

// Colour, normal and data maps of each material. Data holds occlusion, roughness and, for rock,
// sand and water, the caustic pattern in blue. Metal comes from the factor there.
const maps = {
    Paint: ["paint", "paint_normal", "paint_data"], Brass: [null, "paint_normal", "paint_data"],
    Rubber: [null, "paint_normal", null], Rock: ["rock", "rock_normal", "rock_data"],
    Coral: ["coral", "coral_normal", null], Deck: ["deck", "deck_normal", null], Rope: ["rope", "rope_normal", null],
    Sand: ["sand", "sand_normal", "sand_data"], Water: [null, "water_normal", "water_data"],
}
const textures = new Map()
async function map(name) {
    if (!name) return null
    if (!textures.has(name)) {
        textures.set(name, doc.createTexture(name).setMimeType("image/webp").setImage(await readFile(join(folder, `${name}.webp`))))
    }
    return textures.get(name)
}
const root = doc.getRoot()
if (!root.listMaterials().some(m => m.getName() === "Water")) throw new Error("The export has no Water material")
for (const material of root.listMaterials()) {
    const [color, normal, data] = maps[material.getName()] ?? []
    material.setBaseColorTexture(await map(color)).setNormalTexture(await map(normal))
        .setOcclusionTexture(await map(data)).setMetallicRoughnessTexture(await map(data)).setMetallicFactor(0).setRoughnessFactor(1)
        .setBaseColorFactor([1, 1, 1, 1]).setEmissiveFactor([0, 0, 0])
}
// UVs repeat past one, so they stay floats. Round them to a fine grid that packs well.
for (const mesh of root.listMeshes()) for (const primitive of mesh.listPrimitives()) {
    const uv = primitive.getAttribute("TEXCOORD_0")
    if (uv) uv.setArray(uv.getArray().map(v => Math.round(v * 1024) / 1024))
}
// Lamp, glass, skin and leaf have no maps and look alike here. The game tells them apart by name.
await doc.transform(dedup({keepUniqueNames: true}), weld(), prune({keepAttributes: true, keepLeaves: true}),
    meshopt({encoder: MeshoptEncoder, level: "high", quantizePosition: 14, quantizeNormal: 10, quantizeTexcoord: 14,
        quantizeColor: 8}))
await io.write(target, doc)
console.log(target, statSync(target).size, "bytes")
