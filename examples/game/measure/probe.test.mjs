// SPDX-License-Identifier: MIT
// Test the page observer against recorded WebGPU method arguments, without
// launching a browser or touching the system adapter.
import {strict as assert} from "node:assert"
import {test} from "node:test"
import {runInNewContext} from "node:vm"
import {observe} from "./webgpu.mjs"

function fake({probe = true, check = false, count = 2, timestamps = true} = {}) {
    const ops = []
    let tick = 0n
    class Encoder {
        beginRenderPass(desc) {
            ops.push(["begin", desc])
            if (!desc.timestampWrites) return
            const {querySet, beginningOfPassWriteIndex: i, endOfPassWriteIndex: j} = desc.timestampWrites
            querySet[i] = tick
            tick += 500000n
            querySet[j] = tick
        }
        beginComputePass(desc) { this.beginRenderPass(desc) }
        resolveQuerySet(querySet, start, n, dst, offset) {
            assert.equal(offset % 256, 0)
            ops.push(["resolve", start, n, offset])
            dst.data.set(querySet.slice(start, start + n), offset / 8)
        }
        copyBufferToBuffer(src, a, dst, b, size) {
            assert.deepEqual([a, b, size], [0, 0, dst.data.byteLength])
            dst.data.set(src.data)
        }
        finish() { return {} }
    }
    const device = {
        createCommandEncoder() { return new Encoder() },
        createQuerySet({count}) { return Object.assign(new BigUint64Array(count), {destroy() {}}) },
        createBuffer({size}) {
            return {data: new BigUint64Array(size / 8), mapAsync() {}, getMappedRange() { return this.data.buffer },
                unmap() {}, destroy() {}}
        },
        queue: {submit() { ops.push(["submit"]) }}
    }
    class Adapter {
        info = {vendor: "nvidia", architecture: "lovelace", isFallbackAdapter: false}
        features = new Set(timestamps ? ["timestamp-query"] : [])
        requestDevice(d) { ops.push(["device", ...d.requiredFeatures]); return device }
    }
    const window = {GPUAdapter: Adapter, nightShift: {state: "smoke", frames: 0}}
    const context = {window, GPUAdapter: Adapter, GPUCommandEncoder: Encoder, GPUMapMode: {READ: 1},
        GPUBufferUsage: {QUERY_RESOLVE: 1, COPY_SRC: 2, COPY_DST: 4, MAP_READ: 8}}
    runInNewContext("(" + observe.toString() + ")", context)({probe, check, count})
    return {ops, qa: window.measureShift, status: window.nightShift,
        start: () => new Adapter().requestDevice({requiredFeatures: ["texture-compression-bc"]})}
}

test("time leaves required features and pass descriptors unchanged", async () => {
    const {start, qa, ops} = fake({probe: false})
    const device = await start()
    const desc = {label: "Forward"}
    device.createCommandEncoder().beginRenderPass(desc)
    assert.deepEqual(ops, [["device", "texture-compression-bc"], ["begin", desc]])
    assert.equal(qa.collect, undefined)
})

test("only sample the final render passes in the image check", async () => {
    const {start, qa, status} = fake({probe: false, check: true})
    const encoder = (await start()).createCommandEncoder()
    encoder.beginRenderPass({label: "startup"})
    status.frames = 1
    encoder.beginRenderPass({label: "HUD"})
    assert.deepEqual(structuredClone(qa.lastPasses), [["HUD", 0]])
})

test("resolve all views once per frame before reusing timestamp slots", async () => {
    const {start, qa, ops, status} = fake()
    const device = await start()
    assert.deepEqual(ops[0], ["device", "texture-compression-bc", "timestamp-query"])
    device.createCommandEncoder().beginRenderPass({label: "Display target"})
    device.createCommandEncoder().beginRenderPass({label: "HUD"})
    assert(!ops.some(op => op[0] === "resolve"))
    status.frames = 1
    device.createCommandEncoder().beginRenderPass({label: "Forward"})
    const rows = await qa.collect()
    assert.deepEqual(structuredClone(rows), [[["Display target", .5], ["HUD", .5]], [["Forward", .5]]])
    assert.deepEqual(ops.filter(op => op[0] === "resolve"), [["resolve", 0, 4, 0], ["resolve", 0, 2, 1024]])
})

test("refuse unavailable features, conflicting query writes and incomplete samples", async () => {
    await assert.rejects(fake({timestamps: false}).start(), /timestamp-query/)
    const {start, qa} = fake()
    const encoder = (await start()).createCommandEncoder()
    assert.throws(() => encoder.beginRenderPass({timestampWrites: {}}), /conflict/)
    await assert.rejects(qa.collect(), /Missing GPU pass samples/)
})
