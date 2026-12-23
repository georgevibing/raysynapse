// SPDX-License-Identifier: MIT
// Packs pictures that belong to no model into a GLB: one small triangle for each material.
//   node maps.mjs ../maps.glb folder Name=color,normal,data ...   ("-" leaves a map out)
import {readFile} from "node:fs/promises"
import {statSync} from "node:fs"
import {join} from "node:path"
import {Document, NodeIO} from "@gltf-transform/core"
import {ALL_EXTENSIONS, EXTTextureWebP} from "@gltf-transform/extensions"

const [target, folder, ...entries] = process.argv.slice(2)
if (!entries.length) throw new Error("Usage: node maps.mjs out.glb folder Name=color,normal,data ...")
const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene()
doc.createExtension(EXTTextureWebP).setRequired(true)
const accessor = (type, values) => doc.createAccessor().setType(type).setArray(new Float32Array(values)).setBuffer(buffer)
const position = accessor("VEC3", [0, 0, 0, 1, 0, 0, 0, 1, 0]), normal = accessor("VEC3", [0, 0, 1, 0, 0, 1, 0, 0, 1])
const uv = accessor("VEC2", [0, 0, 1, 0, 0, 1])
for (const entry of entries) {
    const [name, list] = entry.split("="), [color, bump, data] = list.split(",")
    const picture = async file => !file || file === "-" ? null
        : doc.createTexture(file).setMimeType("image/webp").setImage(await readFile(join(folder, `${file}.webp`)))
    const both = await picture(data)
    const material = doc.createMaterial(name).setRoughnessFactor(1).setMetallicFactor(0)
        .setBaseColorTexture(await picture(color)).setNormalTexture(await picture(bump))
        .setOcclusionTexture(both).setMetallicRoughnessTexture(both)
    const primitive = doc.createPrimitive().setMaterial(material)
        .setAttribute("POSITION", position).setAttribute("NORMAL", normal).setAttribute("TEXCOORD_0", uv)
    scene.addChild(doc.createNode(name).setMesh(doc.createMesh(name).addPrimitive(primitive)))
}
await new NodeIO().registerExtensions(ALL_EXTENSIONS).write(target, doc)
console.log(target, statSync(target).size, "bytes")
