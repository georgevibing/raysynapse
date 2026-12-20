// SPDX-License-Identifier: MIT
// Stage Night Shift's final colour maps before Emscripten computes preload offsets.
// The input SCENE001 stays usable in the viewer, native game and surfaces-off build.
import {strict as assert} from "node:assert"
import {readFileSync, renameSync, statSync, writeFileSync} from "node:fs"
import {resolve} from "node:path"
import {maxStationBytes} from "./station.mjs"

const edge = 256, pixels = (4 * edge * edge - 1) / 3, stride = 768 + pixels

// Match surfaces.hpp. Expand every palette index including all nine authored mips.
function swatch(data, tile) {
    const start = tile * stride
    const result = Buffer.alloc(16 + 4 * pixels, 255)
    for (const [i, value] of [edge, edge, 1, 9].entries()) result.writeUInt32LE(value, 4 * i)
    for (let i = 0; i < pixels; ++i) {
        const rgb = start + 3 * data[start + 768 + i]
        data.copy(result, 16 + 4 * i, rgb, rgb + 3)
    }
    return result
}

const finishes = new Map([["Green marble", 0], ["Walnut", 2], ["Brushed brass", 3],
    ...Array.from({length: 4}, (_, i) => ["Terrazzo " + i, 1])])

// Only rewrite the dedicated albedos the game itself would replace. Keep texture
// names, order and all shared maps. The player still validates the full scene.
export function bakeSurfaces(pack, palette) {
    assert.equal(palette.length, 4 * stride, "Wrong Night Shift swatch size")
    const head = pack.subarray(0, 8)
    const magic = head.equals(Buffer.from("SCENE001")) ? "SCENE001" : head.equals(Buffer.from("SCENE002")) ? "SCENE002" : ""
    assert(pack.length <= maxStationBytes && magic !== "",
        "Expected a Night Line SCENE001/SCENE002 pack within the web size limit")
    let at = 8
    function field(min, max) {
        assert(at + 4 <= pack.length, "Truncated station pack")
        const value = pack.readInt32LE(at)
        at += 4
        assert(value >= min && value <= max, "Invalid pack field at byte " + (at - 4))
        return value
    }
    function skip(bytes) {
        at += bytes
        assert(at <= pack.length, "Truncated station pack")
    }
    function name() {
        const length = field(0, 4096)
        skip(length)
        return pack.toString("utf8", at - length, at)
    }
    if (magic === "SCENE002") {
        assert.equal(field(2, 2), 2, "Unsupported station pack version")
        const reqFeatures = field(0, 3)
        assert.equal(reqFeatures & ~3, 0, "Unsupported station pack requiredFeatures")
        assert.equal(field(0, 0), 0, "Unsupported station pack headerFlags")
        skip(field(0, 128)) // toolRevision
    }
    const nodes = field(1, 65536), draws = field(1, 65536), materials = field(1, 16384)
    const images = field(0, 4096), vertices = field(1, 16e6), indices = field(1, 96e6)
    for (let i = 0; i < nodes; ++i) {
        name()
        skip(68) // parent and transform
    }
    skip(draws * 40)
    const users = new Uint32Array(images), tiles = new Map()
    for (let i = 0; i < materials; ++i) {
        const tile = finishes.get(name())
        skip(44) // material factors
        const base = field(-1, images - 1)
        if (base >= 0 && tile !== undefined) tiles.set(base, tile)
        for (const id of [base, field(-1, images - 1), field(-1, images - 1)])
            if (id >= 0) users[id]++
        skip(8)
    }
    skip(vertices * 64 + indices * 4)
    let begin = 0, length = pack.length
    const parts = [], maps = new Map()
    for (let i = 0; i < images; ++i) {
        name()
        const header = at
        let w = field(1, 16384), h = field(1, 16384)
        const format = field(0, 4), levels = field(1, 1 + Math.floor(Math.log2(Math.max(w, h))))
        for (let level = 0; level < levels; ++level) {
            skip(format >= 3 ? Math.ceil(w / 4) * Math.ceil(h / 4) * 16 : w * h * (format === 2 ? 8 : 4))
            w = Math.max(1, w >> 1)
            h = Math.max(1, h >> 1)
        }
        if (users[i] !== 1 || !tiles.has(i)) continue
        const tile = tiles.get(i)
        if (!maps.has(tile)) maps.set(tile, swatch(palette, tile))
        const image = maps.get(tile)
        length += image.length - (at - header)
        parts.push(pack.subarray(begin, header), image)
        begin = at
    }
    if (magic === "SCENE002") {
        const extCount = field(0, 64)
        for (let e = 0; e < extCount; ++e) {
            assert(at + 16 <= pack.length, "Truncated station pack extension header")
            for (let k = 0; k < 4; ++k) {
                const c = pack[at + k]
                assert(c >= 0x21 && c <= 0x7e, "Invalid extension tag in station pack")
            }
            at += 4
            field(1, 0x7fffffff) // chunk version >= 1
            const flags = field(0, 1)
            assert.equal(flags, 0, "Unsupported required extension in station pack")
            skip(field(0, 64 * 1024 * 1024))
        }
    }
    assert.equal(at, pack.length, "Unexpected bytes after the station maps")
    assert(length <= maxStationBytes, "Baked station exceeds web size limit")
    return parts.length ? Buffer.concat([...parts, pack.subarray(begin)], length) : pack
}

if (process.argv[1] && resolve(process.argv[1]) === import.meta.filename) {
    const [input, swatches, output] = process.argv.slice(2)
    assert(output && resolve(output) !== resolve(input) && resolve(output) !== resolve(swatches),
        "Use bake-surfaces.mjs STATION_PACK SWATCHES NEW_OUTPUT")
    const previous = statSync(output, {bigint: true, throwIfNoEntry: false})
    for (const source of [input, swatches]) {
        const file = statSync(source, {bigint: true})
        assert(file.dev !== previous?.dev || file.ino !== previous.ino, "Output aliases the input")
        assert(file.size <= maxStationBytes, "Oversized station input")
    }
    const result = bakeSurfaces(readFileSync(input), readFileSync(swatches))
    const temp = output + "." + process.pid + ".tmp"
    writeFileSync(temp, result, {flag: "wx"})
    renameSync(temp, output)
}
