// SPDX-License-Identifier: MIT
// Compress only the WebAssembly preloader payload after Emscripten links it.
// Similar bytes go side by side first (slim.mjs). The page gets the exact bytes back.
import {readFileSync, renameSync, writeFileSync} from "node:fs"
import {gzipSync} from "node:zlib"
import {sort} from "./slim.mjs"
import {decodePackage, maxStationBytes} from "./station.mjs"

const file = process.argv[2]
if (!file?.endsWith("game.data")) throw new Error("Expected the linked player/game.data file")
const source = readFileSync(file)
if (!source.length || source.length > maxStationBytes) throw new Error("Station exceeds the web player limit")
if (source[0] !== 0x1f || source[1] !== 0x8b) {
    const packed = gzipSync(sort(source), {level: 9})
    const decoded = await decodePackage(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.byteLength))
    if (!source.equals(new Uint8Array(decoded))) throw new Error("Station did not round-trip")
    if (packed.length < source.length) {
        writeFileSync(file + ".tmp", packed)
        renameSync(file + ".tmp", file)
        console.log("Night Shift game.data", source.length, "to", packed.length, "bytes")
    }
}
