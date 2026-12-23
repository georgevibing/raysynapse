// SPDX-License-Identifier: MIT
// A smaller download for the web page. slim.mjs IN OUT writes a copy of a scene or rig pack whose
// numbers keep only the digits a player can see. sort() then puts similar bytes of the long lists
// and pictures side by side, which gzip packs far better. The page puts them back in order
// (station.mjs). The Windows player and the viewer read the originals.
import {strict as assert} from "node:assert"
import {readFileSync, renameSync, writeFileSync} from "node:fs"
import {resolve} from "node:path"
import {gzipSync} from "node:zlib"
import {SORTED} from "./station.mjs"

// Steps per unit. The loader asks for unit normals and tangents at right angles within a
// thousandth, so those keep 1/4096. Positions keep 1/16 of a millimetre.
const POSITION = 2 ** 14, DIRECTION = 2 ** 12, UV = 2 ** 13, COLOUR = 255
const VERTEX = [POSITION, POSITION, POSITION, DIRECTION, DIRECTION, DIRECTION, UV, UV,
    DIRECTION, DIRECTION, DIRECTION, 1, COLOUR, COLOUR, COLOUR, COLOUR]
const DELTA = [0, ...Array(3).fill(2 ** 16), ...Array(6).fill(DIRECTION)]

// Read one pack from data at byte offset at. Calls see(kind, start, count, width) for every long
// list and picture and returns the offset after the pack.
function walk(data, at, see) {
    const int = (min = 0, max = 0x7fffffff) => {
        assert(at + 4 <= data.length, "Truncated pack")
        const value = data.readInt32LE(at)
        assert(value >= min && value <= max, "Invalid pack field at byte " + at)
        at += 4
        return value
    }
    const skip = bytes => {
        at += bytes
        assert(at <= data.length, "Truncated pack")
    }
    const name = () => skip(int(0, 4096))
    const list = (kind, count, size) => {
        if (count) see(kind, at, count)
        skip(count * size)
    }
    const extensions = () => {
        for (let left = int(0, 64); left; --left) {
            skip(12) // Tag, version and flags
            skip(int())
        }
    }
    // True for the second version, which adds a header and extensions.
    const header = kind => {
        const magic = data.toString("latin1", at, at + 8)
        assert(magic === kind + "1" || magic === kind + "2", "Expected a scene or rig pack at byte " + at)
        skip(8)
        if (magic.endsWith("1")) return false
        int(2, 2)
        skip(8) // Features and flags
        name() // Tool revision
        return true
    }
    if (data.toString("latin1", at, at + 4) === "SKIN") {
        const extended = header("SKIN000")
        const [bones, bindings, vertices, morphs, clips] = Array.from({length: 5}, () => int())
        for (let i = 0; i < bones; ++i) {
            name()
            skip(44)
        }
        skip(bindings * 68)
        list("influence", vertices, 64)
        for (let i = 0; i < morphs; ++i) {
            name()
            skip(4)
            list("delta", int(), 40)
        }
        for (let i = 0; i < clips; ++i) {
            name()
            skip(4)
            for (let left = int(); left; --left) {
                skip(8)
                const values = int(0, 2) === 2 ? 48 : 16
                skip(int() * (4 + values))
            }
        }
        if (extended) extensions()
    }
    const extended = header("SCENE00")
    const [nodes, draws, materials, images, vertices, indices] = Array.from({length: 6}, () => int())
    for (let i = 0; i < nodes; ++i) {
        name()
        skip(68)
    }
    skip(draws * 40)
    for (let i = 0; i < materials; ++i) {
        name()
        skip(64)
    }
    list("vertex", vertices, 64)
    list("index", indices, 4)
    for (let i = 0; i < images; ++i) {
        name()
        let w = int(1, 16384), h = int(1, 16384)
        const format = int(0, 10)
        for (let left = int(1, 15); left; --left) {
            const bytes = format >= 3 ? Math.ceil(w / 4) * Math.ceil(h / 4) * 16 : w * h * (format === 2 ? 8 : 4)
            if (format < 2) see("image", at, w * h, w)
            skip(bytes)
            w = Math.max(1, w >> 1)
            h = Math.max(1, h >> 1)
        }
    }
    if (extended) extensions()
    return at
}

function round(data, start, count, steps) {
    const view = new DataView(data.buffer, data.byteOffset + start, count * steps.length * 4)
    for (let i = 0, at = 0; i < count; ++i)
        for (const step of steps) {
            // Adding zero turns a negative zero into a plain one.
            if (step) view.setFloat32(at, Math.round(view.getFloat32(at, true) * step) / step + 0, true)
            at += 4
        }
}

// A copy with rounded numbers. Names, order, counts and size stay the same.
export function slim(pack) {
    const data = Buffer.from(pack)
    const end = walk(data, 0, (kind, start, count) => {
        if (kind === "vertex") round(data, start, count, VERTEX)
        if (kind === "delta") round(data, start, count, DELTA)
        // The last bit of a pixel is noise and most of the download. White and opaque stay exact.
        if (kind === "image")
            for (let i = start; i < start + count * 4; ++i) if (data[i] < 254) data[i] = (data[i] + 1) & 0xfe
    })
    assert.equal(end, data.length, "Unexpected bytes after the pack")
    return data
}

// The bytes of one list of records: all first bytes, then all second bytes and so on. Whole
// numbers can first be replaced by their growth. back > 0 keeps the difference to an earlier byte.
function arrange(source, {count, stride, growing, back}) {
    const part = Buffer.from(source), out = Buffer.alloc(part.length)
    if (growing)
        for (let i = count - 1; i > 0; --i)
            part.writeInt32LE((part.readInt32LE(i * 4) - part.readInt32LE(i * 4 - 4)) | 0, i * 4)
    for (let b = 0; b < stride; ++b)
        for (let i = 0; i < count; ++i)
            out[b * count + i] = part[i * stride + b] - (back && i >= back ? part[(i - back) * stride + b] : 0)
    return out
}

// Rearrange game.data, in which Emscripten joins the packs end to end and the shaders after them.
// Every list and picture takes the order that packs best, or stays. The rest is not touched.
// The result starts with the rules to undo it.
export function sort(data) {
    const out = Buffer.from(data), rules = []
    const stride = {vertex: 64, influence: 64, delta: 40, index: 4, image: 4}
    const isPack = at => /^(SCENE00|SKIN000)[12]$/.test(data.toString("latin1", at, at + 8))
    assert(isPack(0), "Expected the station pack at the start of game.data")
    for (let at = 0; isPack(at);)
        at = walk(data, at, (kind, start, count, width) => {
            const rule = {start, count, stride: stride[kind], growing: Number(kind === "index"), back: 0}
            const source = data.subarray(start, start + count * rule.stride)
            const choices = kind === "image" ? [0, 1, width].map(back => ({...rule, back})) : [rule]
            let best = kind === "image" ? gzipSync(source).length : Infinity, chosen
            for (const choice of choices) {
                const bytes = arrange(source, choice), size = gzipSync(bytes).length
                if (size < best) [best, chosen] = [size, {choice, bytes}]
            }
            if (!chosen) return
            chosen.bytes.copy(out, start)
            const {growing, back} = chosen.choice
            rules.push([start, count, rule.stride, growing, back])
        })
    const head = Buffer.alloc(12 + rules.length * 20)
    head.write(SORTED, "latin1")
    head.writeUInt32LE(rules.length, 8)
    rules.flat().forEach((value, i) => head.writeUInt32LE(value, 12 + i * 4))
    return Buffer.concat([head, out])
}

if (process.argv[1] && resolve(process.argv[1]) === import.meta.filename) {
    const [input, output] = process.argv.slice(2)
    assert(output && resolve(output) !== resolve(input), "Use slim.mjs PACK NEW_OUTPUT")
    const temp = output + "." + process.pid + ".tmp"
    writeFileSync(temp, slim(readFileSync(input)), {flag: "wx"})
    renameSync(temp, output)
}
