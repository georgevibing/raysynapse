// SPDX-License-Identifier: MIT
// Gives the Blender export its maps and packs it into the file the player builds from. Packs the light too.
//   node compact.mjs out/choir/pieces.glb examples/worlds/choir/pieces.glb
//   node compact.mjs out/choir/light.bin examples/worlds/choir/light.bin.gz
import {readFileSync, statSync, writeFileSync} from "node:fs"
import {readFile} from "node:fs/promises"
import {dirname, join} from "node:path"
import {fileURLToPath} from "node:url"
import {gzipSync} from "node:zlib"
import {Logger, NodeIO} from "@gltf-transform/core"
import {ALL_EXTENSIONS, EXTTextureWebP} from "@gltf-transform/extensions"
import {dedup, meshopt, prune, weld} from "@gltf-transform/functions"
import {MeshoptDecoder, MeshoptEncoder} from "meshoptimizer"

const [source, target] = process.argv.slice(2)
if (!source || !target) throw new Error("Usage: node compact.mjs exported.glb pieces.glb")
if (target.endsWith(".gz")) {
    writeFileSync(target, gzipSync(readFileSync(source), {level: 9}))
    console.log(target, statSync(target).size, "bytes")
    process.exit()
}
const folder = join(dirname(fileURLToPath(import.meta.url)), "..", "..", "..", "..", "out", "choir-textures")
await Promise.all([MeshoptDecoder.ready, MeshoptEncoder.ready])
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS)
    .registerDependencies({"meshopt.decoder": MeshoptDecoder, "meshopt.encoder": MeshoptEncoder})
const doc = (await io.read(source)).setLogger(new Logger(Logger.Verbosity.ERROR))
doc.createExtension(EXTTextureWebP).setRequired(true)
// Colour and normal map of each material. The alpha of a colour map holds one more value for the shader:
// where moss holds on stone, how rough brass is, and the lines of the engraving.
const maps = {
    Stone: ["limestone", "limestone-normal"], Ashlar: ["ashlar", "ashlar-normal"],
    Glass: ["glass", null], Wood: ["wood", null], Brass: ["gilt", "gilt-normal"],
    Engraved: ["engraved", "engraved-normal"], Ocean: ["ocean", null], Leaf: ["leaves", null], Water: [null, "ripple"],
}
const textures = new Map()
async function map(name) {
    if (!name) return null
    if (!textures.has(name))
        textures.set(name, doc.createTexture(name).setMimeType("image/webp").setImage(await readFile(join(folder, `${name}.webp`))))
    return textures.get(name)
}
for (const material of doc.getRoot().listMaterials()) {
    const names = maps[material.getName()]
    if (!names) continue
    const [colour, normal] = names
    material.setBaseColorTexture(await map(colour)).setNormalTexture(await map(normal)).setMetallicRoughnessTexture(null)
        .setOcclusionTexture(null).setMetallicFactor(["Brass", "Engraved"].includes(material.getName()) ? 1 : 0)
        .setRoughnessFactor({Stone: .87, Ashlar: .86, Wood: .74, Brass: .4, Engraved: .4}[material.getName()] ?? material.getRoughnessFactor())
}
for (const mesh of doc.getRoot().listMeshes()) for (const primitive of mesh.listPrimitives()) {
    const uv = primitive.getAttribute("TEXCOORD_0")
    if (uv) uv.setArray(uv.getArray().map(v => Math.round(v * 2048) / 2048))
}
await doc.transform(dedup({keepUniqueNames: true}), weld(), prune({keepAttributes: true, keepLeaves: true}),
    meshopt({encoder: MeshoptEncoder, level: "high", quantizePosition: 14, quantizeNormal: 10, quantizeTexcoord: 14, quantizeColor: 8}))
await io.write(target, doc)
console.log(target, statSync(target).size, "bytes")
