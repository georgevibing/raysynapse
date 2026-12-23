// SPDX-License-Identifier: MIT
import {strict as assert} from "node:assert"
import {createReadStream} from "node:fs"
import {createServer} from "node:http"
import {once} from "node:events"
import {createRequire} from "node:module"
import {extname, isAbsolute, join} from "node:path"
import {pipeline} from "node:stream"
import {counterVisible} from "./metrics.mjs"

const software = /swiftshader|llvmpipe|lavapipe|basic render|software|\bwarp\b/i
const vendorId = {amd: 0x1002, intel: 0x8086, nvidia: 0x10de}
const types = {".html": "text/html", ".js": "text/javascript", ".mjs": "text/javascript", ".wasm": "application/wasm"}

function chromium() {
    const require = createRequire(import.meta.url)
    const custom = process.env.PLAYWRIGHT_PATH
    if (custom) {
        assert(isAbsolute(custom), "PLAYWRIGHT_PATH must be an absolute module path")
        return require(custom).chromium
    }
    for (const name of ["playwright", "@playwright/test"]) {
        try { return require(name).chromium } catch (e) { if (e.code !== "MODULE_NOT_FOUND") throw e }
    }
    throw Error("Set PLAYWRIGHT_PATH to an installed Playwright module with Chromium")
}

export function confirmAdapter(gpu, info, requested) {
    assert(info && info.isFallbackAdapter === false, "Cannot verify a hardware WebGPU device")
    const vendor = vendorId[info.vendor]
    const cards = gpu.devices.filter(d => d.vendorId === vendor)
    const identities = new Set(cards.map(d => JSON.stringify([d.deviceId, d.deviceString, d.driverVersion])))
    const name = cards[0]?.deviceString
    assert(vendor && identities.size === 1 && name && !software.test(name), "Ambiguous or software WebGPU adapter")
    assert.equal(gpu.featureStatus.webgpu, "enabled", "Chromium hardware WebGPU is disabled")
    assert(name.toLowerCase().includes(requested.toLowerCase()), "Expected " + requested + ", saw " + name)
    return {name, info, devices: gpu.devices, renderer: gpu.auxAttributes?.glRenderer}
}

// Runs in an isolated review page, before the game requests its own device.
// The ordinary timing route observes the adapter only. The optional pass
// probe instruments the actual graphics and compute passes. Each tick resolves
// into its own aligned range and the runner maps one buffer after playback.
export function observe({probe, check, count}) {
    const qa = window.measureShift = {}
    if (!window.GPUAdapter) return
    const original = GPUAdapter.prototype.requestDevice
    GPUAdapter.prototype.requestDevice = async function (descriptor = {}) {
        const {vendor, architecture, description, device: id, isFallbackAdapter} = this.info
        qa.info = {vendor, architecture, description, id, isFallbackAdapter}
        if (probe) {
            if (!this.features.has("timestamp-query")) throw Error("Adapter lacks timestamp-query")
            const features = new Set(descriptor.requiredFeatures)
            features.add("timestamp-query")
            descriptor = {...descriptor, requiredFeatures: [...features]}
        }
        const device = await original.call(this, descriptor)
        qa.device = device
        if (check) {
            const begin = GPUCommandEncoder.prototype.beginRenderPass
            qa.lastPasses = []
            GPUCommandEncoder.prototype.beginRenderPass = function (desc) {
                if (window.nightShift?.frames === count - 1) qa.lastPasses.push([desc.label, 0])
                return begin.call(this, desc)
            }
        }
        if (!probe) return device
        const capacity = 128, stride = capacity * 8, size = count * stride
        const querySet = device.createQuerySet({type: "timestamp", count: capacity})
        const resolved = device.createBuffer({size, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC})
        const staging = device.createBuffer({size, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST})
        const labels = []
        let frame = -1
        function flush() {
            if (frame < 0) return
            const encoder = device.createCommandEncoder()
            encoder.resolveQuerySet(querySet, 0, labels[frame].length * 2, resolved, frame * stride)
            device.queue.submit([encoder.finish()])
        }
        for (const name of ["beginRenderPass", "beginComputePass"]) {
            const begin = GPUCommandEncoder.prototype[name]
            GPUCommandEncoder.prototype[name] = function (desc) {
                if (window.nightShift?.state !== "smoke") return begin.call(this, desc)
                const index = window.nightShift.frames
                if (index !== frame) {
                    if (index !== frame + 1 || index >= count) throw Error("Unexpected pass at " + index)
                    flush()
                    frame = index
                    labels[frame] = []
                }
                const j = labels[frame].length * 2
                if (j >= capacity || desc?.timestampWrites) throw Error("Pass probe conflict at " + index)
                labels[frame].push(desc?.label || name)
                const timestampWrites = {querySet, beginningOfPassWriteIndex: j, endOfPassWriteIndex: j + 1}
                return begin.call(this, {...desc, timestampWrites})
            }
        }
        qa.collect = async () => {
            if (frame + 1 !== count) throw Error("Missing GPU pass samples")
            flush()
            const encoder = device.createCommandEncoder()
            encoder.copyBufferToBuffer(resolved, 0, staging, 0, size)
            device.queue.submit([encoder.finish()])
            await staging.mapAsync(GPUMapMode.READ)
            const values = new BigUint64Array(staging.getMappedRange())
            const rows = labels.map((names, i) => names.map((label, j) => {
                const k = i * capacity + 2 * j
                if (values[k + 1] < values[k]) throw Error("Reversed GPU timestamps on tick " + i)
                return [label, Number(values[k + 1] - values[k]) / 1e6]
            }))
            staging.unmap()
            staging.destroy()
            resolved.destroy()
            querySet.destroy()
            return rows
        }
        return device
    }
}

export function passTimes(passes, renderer, split) {
    let light = 0, scene = 0, resolve = 0, gpu = 0
    const counts = {}
    for (const [label, ms] of passes) {
        assert(Number.isFinite(ms) && ms >= 0)
        counts[label] = (counts[label] ?? 0) + 1
        gpu += ms
        if (["Reflective shadow map", "Shadow page"].includes(label)) light += ms
        if (["Opaque and transparent", "Display target", "Forward"].includes(label)) scene += ms
        if (["Temporal resolve", "HUD"].includes(label)) resolve += ms
    }
    // The monitor draws every third frame. The other frames have one view less.
    const views = split ? 3 : 2
    const required = renderer === "pipeline"
        ? ["Reflective shadow map", "Opaque and transparent", "Temporal resolve"] : ["Display target"]
    const drawn = counts[required[0]]
    assert(drawn === views || drawn === views - 1, "Missing or extra " + required[0] + " passes")
    for (const name of required) assert.equal(counts[name], drawn, "Missing or extra " + name + " passes")
    assert.equal(counts.HUD, 1, "Missing or extra composite")
    return [light, scene, resolve, gpu, null]
}

export function playerQuery({count, renderer, switchScale, keepSplit, localShadows, lowPower, grade, ticket, layers, noEmitterFilter}) {
    return "?measure" + (switchScale ? "=switch" : "") + "&smoke=" + count + "&" + renderer +
        (keepSplit ? "&keep-split" : "") + (localShadows ? "&" + localShadows + "-shadows" : "") + (lowPower ? "&low-power" : "") +
        (grade ? "&" + new URLSearchParams(grade) : "") +
        (ticket ? "&ticket-run" : "") + (ticket === "gloss" ? "&varnish" : "") + (layers ? "&layers" : "") +
        (noEmitterFilter ? "&no-emitter-filter" : "")
}

export function browserLayers(status, runtimeValue) {
    return status.layers === true && runtimeValue === 1
}

// Only serve the staged player files enumerated by the parent. Never resolve a
// URL to an arbitrary path. No compression, cache reuse or network dependency.
export async function browserRun(root, files, options) {
    const {count, renderer, channel, adapter, png, mode, timeout} = options
    const probe = mode === "probe"
    const server = createServer((req, res) => {
        const key = new URL(req.url, "http://127.0.0.1").pathname.slice(1) || "index.html"
        if (req.method !== "GET" || !Object.hasOwn(files, key)) return res.writeHead(404).end()
        const file = join(root, key)
        res.writeHead(200, {
            "Content-Type": types[extname(key)] ?? "application/octet-stream",
            "Content-Length": files[key].bytes, "Cache-Control": "no-store"
        })
        pipeline(createReadStream(file), res, () => {})
    })
    let browser, watchdog
    const errors = [], warnings = []
    try {
        server.listen(0, "127.0.0.1")
        await once(server, "listening")
        browser = await chromium().launch({channel, headless: true, timeout, args: [
            "--enable-unsafe-webgpu", options.lowPower ? "--force-low-power-gpu" : "--force-high-performance-gpu", "--disable-background-timer-throttling",
            "--disable-renderer-backgrounding", "--disable-backgrounding-occluded-windows",
            ...(process.platform === "win32" ? ["--use-angle=d3d11"] : [])
        ]})
        // page.evaluate has no Playwright timeout. A stalled queue or buffer
        // map must also release Chromium and the loopback server unattended.
        watchdog = setTimeout(() => { void browser.close().catch(() => {}) }, timeout)
        const cdp = await browser.newBrowserCDPSession()
        const {gpu} = await cdp.send("SystemInfo.getInfo")
        await cdp.detach()
        const page = await browser.newPage({viewport: {width: 1920, height: 1080}, deviceScaleFactor: 1})
        page.setDefaultTimeout(timeout)
        const rate = 50_000_000 / 8
        if (options.limit50) {
            const session = await page.context().newCDPSession(page)
            await session.send("Network.enable")
            await session.send("Network.setCacheDisabled", {cacheDisabled: true})
            const {ruleIds} = await session.send("Network.emulateNetworkConditionsByRule", {
                offline: false,
                matchedNetworkConditions: [{urlPattern: "", latency: 0, downloadThroughput: rate, uploadThroughput: -1}]
            })
            assert.equal(ruleIds.length, 1, "Could not apply the download limit")
        }
        page.on("pageerror", e => errors.push(e.message))
        page.on("console", m => {
            if (m.type() === "error") errors.push(m.text())
            if (m.type() === "warning") warnings.push(m.text())
        })
        page.on("requestfailed", req => errors.push(req.url() + " failed"))
        await page.addInitScript(observe, {probe, check: mode === "check", count})
        await page.goto("http://127.0.0.1:" + server.address().port + "/" + playerQuery(options),
            {waitUntil: "domcontentloaded"})
        await page.waitForFunction(() => ["smoke-done", "failed"].includes(window.nightShift?.state),
            null, {polling: 250})
        const result = await page.evaluate(async ({graded, ticket, layers}) => {
            const status = window.nightShift
            if (status.error) throw Error(status.error)
            const qa = window.measureShift
            const passes = await qa.collect?.()
            await qa.device.queue.onSubmittedWorkDone()
            const entries = [...performance.getEntriesByType("navigation"), ...performance.getEntriesByType("resource")]
            const resources = entries.filter(e => e.name.startsWith(location.origin + "/")).map(e => ({
                file: new URL(e.name).pathname.slice(1) || "index.html", startMs: e.startTime, endMs: e.responseEnd,
                bytes: e.encodedBodySize, decodedBytes: e.decodedBodySize, transferSize: e.transferSize
            }))
            const m = window.Module
            const targets = m?._gameTargetBytes ? {requested: Boolean(m._gameKeepSplit()),
                ready: Boolean(m._gameSplitReady()), bytes: [0, 1, 2].map(i => m._gameTargetBytes(i))} : null
            const shadowPages = m?._gameShadowPages?.() || undefined
            const gradeEnabled = graded ? m?._gameGradeEnabled?.() === 1 : undefined
            const surface = ticket ? m?._gameTicketSurface?.() : undefined
            const ticketSurface = ticket ? (surface === 1 ? "matte" : surface === 2 ? "gloss" : null) : undefined
            const layerState = layers ? m?._gameLayers?.() : undefined
            return {status, targets, shadowPages, gradeEnabled, ticketSurface, layerState, info: qa.info, resources, passes, lastPasses: qa.lastPasses}
        }, {graded: Boolean(options.grade), ticket: Boolean(options.ticket), layers: options.layers})
        const {status, info, resources, passes} = result
        const card = confirmAdapter(gpu, info, adapter)
        const {samples, width, height} = status.smoke
        assert.equal(status.renderer, renderer, "Unexpected renderer or fallback")
        if (options.grade) assert.deepEqual(status.grade, Object.values(options.grade), "Unexpected browser grade")
        assert.equal(status.frames, count)
        assert.deepEqual([width, height, status.scale], [1920, 1080, options.switchScale && mode === "check" ? .75 : 1])
        if (passes) passes.forEach((list, i) => samples[i].push(...passTimes(list, renderer, counterVisible(i))))
        const first = samples[0][0] + samples[0][1]
        const loaded = resources.filter(r => r.endMs <= first)
        for (const file of ["index.html", "game.mjs", "input.mjs", "station.mjs", "game.js", "game.wasm", "game.data"]) {
            const item = loaded.find(entry => entry.file === file)
            assert(item && item.bytes > 0 && item.bytes === files[file].bytes, "Missing byte count for " + file)
            if (options.limit50 && file === "game.data")
                assert(item.transferSize > 0 && item.endMs - item.startMs >= 0.9 * item.bytes * 1000 / rate,
                    "game.data bypassed the requested download limit")
        }
        if (png) {
            await page.screenshot({path: png})
            passTimes(result.lastPasses, renderer, counterVisible(samples.length - 1))
        }
        assert.deepEqual(errors, [], "Browser errors: " + errors.join(" | "))
        return {
            card, targets: result.targets, shadowPages: result.shadowPages, gradeEnabled: result.gradeEnabled, ticketSurface: result.ticketSurface,
            layersEnabled: options.layers ? browserLayers(status, result.layerState) : undefined,
            emitterFilter: renderer === "pipeline" ? status.emitterFilter : undefined,
            layouts: status.smoke.layouts ?? null,
            browser: browser.version(), notes: status.notes, warnings, lastPasses: result.lastPasses,
            startupBodyBytes: loaded.reduce((n, item) => n + item.bytes, 0), resources, samples, passes
        }
    } finally {
        clearTimeout(watchdog)
        try { await browser?.close() } finally { server.close(); server.closeAllConnections() }
    }
}
