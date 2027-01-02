// SPDX-License-Identifier: MIT
// Shrinks orbit.data for the web after Emscripten links it. The compiled models hold decoded maps
// with every mip, about 50 MB. This keeps the WebP maps of lagoon.glb instead, rounds and
// regroups the vertices so that gzip finds the pattern, and leaves the rest as it is.
// unpack() in web/orbit.mjs puts the same file together again.
//   node compress.mjs player/orbit.data assets/lagoon.pack lagoon.glb
import {readFileSync, renameSync, writeFileSync} from "node:fs"
import {gzipSync} from "node:zlib"
import {NodeIO} from "@gltf-transform/core"
import {ALL_EXTENSIONS} from "@gltf-transform/extensions"
import {compressTexture} from "@gltf-transform/functions"
import {MeshoptDecoder} from "meshoptimizer"
import {decodePNG} from "../../raysynapse/assets/textures.mjs"

const [file, packFile, modelFile] = process.argv.slice(2)
if (!file?.endsWith("orbit.data") || !modelFile) throw new Error("Usage: node compress.mjs orbit.data lagoon.pack lagoon.glb")
const data = readFileSync(file), pack = readFileSync(packFile)
if (data.toString("latin1", 0, 4) === "TIDE") process.exit(0) // Already done
const base = data.indexOf(pack)
if (base < 0) throw new Error("orbit.data does not hold lagoon.pack")

// Every map is found by its own pixels, so nothing here depends on the order in the pack.
await MeshoptDecoder.ready
const io = new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({"meshopt.decoder": MeshoptDecoder})
const images = [], blobs = []
for (const texture of (await io.read(modelFile)).getRoot().listTextures()) {
    const webp = Buffer.from(texture.getImage())
    await compressTexture(texture, {targetFormat: "png"})
    const info = decodePNG(texture), at = data.indexOf(Buffer.from(info.data), base)
    if (at < 0) throw new Error(`Map ${texture.getName()} is not in the pack as decoded`)
    const [width, height, format, mips] = new Int32Array(data.buffer.slice(data.byteOffset + at - 16, data.byteOffset + at))
    if (width !== info.width || height !== info.height || format > 1) throw new Error(`Map ${texture.getName()} has an unexpected record`)
    if (width !== height || width & width - 1 || 1 << mips - 1 !== width) throw new Error(`Map ${texture.getName()} needs a square power of two`)
    images.push({at, width, srgb: format === 1, bytes: webp.length})
    blobs.push(webp)
}
const size = ({width}) => { let sum = 0; for (let w = width; w; w >>= 1) sum += w * w * 4; return sum }
images.forEach((image, i) => { image.blob = i })
images.sort((a, b) => a.at - b.at)

// The counts stand behind the names of the compiler. Vertices and indices end where maps begin.
let cursor = base + 20
cursor += 4 + data.readInt32LE(cursor)
const vertices = data.readInt32LE(cursor + 16), indices = data.readInt32LE(cursor + 20)
const first = images[0].at - 16, name = [...Array(64).keys()].find(n => n && data.readInt32LE(first - n - 4) === n)
const indexAt = first - name - 4 - indices * 4, vertexAt = indexAt - vertices * 64
const floats = new Float32Array(data.buffer.slice(data.byteOffset + vertexAt, data.byteOffset + indexAt))
if (floats.some(v => !Number.isFinite(v) || Math.abs(v) > 1e3)) throw new Error("The pack layout has changed. Update compress.mjs")
const bits = new Uint32Array(floats.buffer)
for (let i = 0; i < floats.length; ++i) {
    const field = i % 16
    if (field < 3) bits[i] = bits[i] + 512 & ~1023 // A position keeps 13 bits, finer than a millimetre here
    else if (field < 6) floats[i] = Math.round(floats[i] * 128) / 128
    else if (field > 7 && field < 12) floats[i] = Math.round(floats[i] * 64) / 64
    else if (field > 11) floats[i] = Math.round(floats[i] * 256) / 256
}
const regroup = (bytes, stride) => {
    const out = Buffer.alloc(bytes.length), count = bytes.length / stride
    for (let s = 0, to = 0; s < stride; ++s) for (let i = 0; i < count; ++i) out[to++] = bytes[i * stride + s]
    return out
}
const steps = new Uint32Array(indices)
for (let i = 0, last = 0; i < indices; ++i) {
    const next = data.readInt32LE(indexAt + i * 4), step = next - last
    steps[i] = step << 1 ^ step >> 31
    last = next
}
const rest = [data.subarray(0, vertexAt)]
let done = indexAt + indices * 4
for (const image of images) {
    rest.push(data.subarray(done, image.at))
    done = image.at + size(image)
}
rest.push(data.subarray(done))
const body = gzipSync(Buffer.concat([regroup(Buffer.from(floats.buffer), 64), regroup(Buffer.from(steps.buffer), 4), ...rest]), {level: 9})
const head = Buffer.from(JSON.stringify({size: data.length, vertexAt, vertices, indexAt, indices, body: body.length, images}))
const start = Buffer.from("TIDE\0\0\0\0", "latin1")
start.writeUInt32LE(head.length, 4)
const out = Buffer.concat([start, head, body, ...blobs])
writeFileSync(file + ".tmp", out)
renameSync(file + ".tmp", file)
console.log("Tidal Relay orbit.data", data.length, "to", out.length, "bytes")
