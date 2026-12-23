// SPDX-License-Identifier: MIT
// Joins the Blender exports, gives them their maps and packs them into the file that the player is
// built from.
//   node compact.mjs maps-folder ../kit.glb gate.glb props.glb
import {readFile} from "node:fs/promises"
import {statSync} from "node:fs"
import {join} from "node:path"
import {Logger, NodeIO} from "@gltf-transform/core"
import {ALL_EXTENSIONS, EXTTextureWebP} from "@gltf-transform/extensions"
import {dedup, mergeDocuments, meshopt, prune, unpartition, weld} from "@gltf-transform/functions"
import {MeshoptDecoder, MeshoptEncoder} from "meshoptimizer"

const [folder, target, ...sources] = process.argv.slice(2)
if (!sources.length) throw new Error("Usage: node compact.mjs maps-folder ../kit.glb exported.glb ...")
await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready])
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS)
    .registerDependencies({"meshopt.decoder": MeshoptDecoder, "meshopt.encoder": MeshoptEncoder})
const doc = (await io.read(sources[0])).setLogger(new Logger(Logger.Verbosity.ERROR))
for (const source of sources.slice(1)) mergeDocuments(doc, await io.read(source))
// One scene and one material of each name.
const [scene, ...rest] = doc.getRoot().listScenes()
for (const other of rest) { for (const node of other.listChildren()) scene.addChild(node); other.dispose() }
const kept = new Map()
for (const material of doc.getRoot().listMaterials()) if (!kept.has(material.getName())) kept.set(material.getName(), material)
for (const mesh of doc.getRoot().listMeshes()) for (const primitive of mesh.listPrimitives())
    primitive.setMaterial(kept.get(primitive.getMaterial().getName()))
for (const material of doc.getRoot().listMaterials()) if (kept.get(material.getName()) !== material) material.dispose()
doc.createExtension(EXTTextureWebP).setRequired(true)

const maps = {Metal: "metal", Stone: "concrete", Rock: "rock"}, root = doc.getRoot()
const map = async name => doc.createTexture(name).setMimeType("image/webp").setImage(await readFile(join(folder, `${name}.webp`)))
for (const material of root.listMaterials()) {
    material.setMetallicFactor(material.getName() === "Metal" ? 1 : 0).setRoughnessFactor(1).setBaseColorFactor([1, 1, 1, 1]).setEmissiveFactor([0, 0, 0])
    const name = maps[material.getName()]
    if (!name) continue
    const data = await map(`${name}_data`)
    material.setBaseColorTexture(await map(name)).setNormalTexture(await map(`${name}_normal`))
        .setOcclusionTexture(data).setMetallicRoughnessTexture(data)
}
// Maps repeat, so their coordinates stay floats. Round them to a grid that packs well.
for (const mesh of root.listMeshes()) for (const primitive of mesh.listPrimitives()) {
    const uv = primitive.getAttribute("TEXCOORD_0")
    if (uv) uv.setArray(uv.getArray().map(v => Math.round(v * 1024) / 1024))
}
await doc.transform(unpartition(), dedup({keepUniqueNames: true}), weld(), prune({keepAttributes: true, keepLeaves: true}),
    meshopt({encoder: MeshoptEncoder, level: "high", quantizePosition: 15, quantizeNormal: 10, quantizeTexcoord: 14, quantizeColor: 8}))
await io.write(target, doc)
console.log(target, statSync(target).size, "bytes")
