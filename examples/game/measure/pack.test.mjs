// SPDX-License-Identifier: MIT
import {strict as assert} from "node:assert"
import {mkdtempSync, readFileSync, rmdirSync, unlinkSync} from "node:fs"
import {tmpdir} from "node:os"
import {join} from "node:path"
import {test} from "node:test"
import {writePack} from "../../../engine/assets/pack.mjs"
import {bakeSurfaces} from "../bake-surfaces.mjs"

const palette = readFileSync(new URL("../surfaces.bin", import.meta.url))

// Serialize through the public writer. Two names match game finishes, but the
// second texture is shared as a data map and must stay byte-for-byte unchanged.
function pack(t, shared) {
    const dir = mkdtempSync(join(tmpdir(), "night-shift-"))
    const file = join(dir, "test.pack")
    const materials = ["Walnut", "Green marble"].map((name, id) => ({
        name, factors: Array(11).fill(1), maps: [id, 1, shared ? 0 : -1]
    }))
    const textures = materials.map(({name}, id) => ({
        name, width: 2, height: 2, format: id, mips: [Buffer.alloc(16, 77), Buffer.alloc(4, 33)]
    }))
    t.after(() => {
        unlinkSync(file)
        rmdirSync(dir)
    })
    writePack(file, {
        nodes: [{name: "mesh", parent: -1, matrix: Array.from({length: 16}, (_, i) => Number(i % 5 === 0))}],
        draws: [{node: 0, material: 0, first: 0, count: 3, min: [0, 0, 0], max: [1, 1, 1]}],
        vertices: [new Float32Array(48)], indices: [Uint32Array.of(0, 1, 2)], materials, textures
    })
    return readFileSync(file)
}

test("bake changes only a dedicated colour map, including the coarsest mip", t => {
    const source = pack(t, false)
    const snapshot = Buffer.from(source)
    const result = bakeSurfaces(source, palette)
    const start = source.lastIndexOf("Walnut") + "Walnut".length
    assert.deepEqual(source, snapshot)
    assert.deepEqual(result.subarray(0, start), source.subarray(0, start))
    assert.deepEqual([0, 4, 8, 12].map(i => result.readUInt32LE(start + i)), [256, 256, 1, 9])
    const count = 87381, walnut = 2 * (768 + count)
    for (const i of [0, 65535, 65536, count - 1]) {
        const color = walnut + 3 * palette[walnut + 768 + i]
        const index = start + 16 + 4 * i
        assert.deepEqual([...result.subarray(index, index + 4)], [...palette.subarray(color, color + 3), 255])
    }
    assert.deepEqual(result.subarray(start + 16 + count * 4), source.subarray(start + 36))
    assert.deepEqual(bakeSurfaces(result, palette), result)
})

test("shared inputs survive, malformed staging inputs fail", t => {
    const source = pack(t, true)
    assert.deepEqual(bakeSurfaces(source, palette), source)
    assert.throws(() => bakeSurfaces(source.subarray(0, -1), palette), /Truncated/)
    assert.throws(() => bakeSurfaces(source, palette.subarray(1)), /swatch/)
    assert.throws(() => bakeSurfaces(Buffer.concat([source, Buffer.alloc(4)]), palette), /Unexpected/)
    source[0] |= 0x80
    assert.throws(() => bakeSurfaces(source, palette), /SCENE001/)
})
