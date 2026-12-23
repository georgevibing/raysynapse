// SPDX-License-Identifier: MIT
// Tidal Relay browser host. Owns WebGPU startup, the canvas, input and pacing.
// Rules and rendering run in orbit.wasm.
const $ = id => document.getElementById(id)
const params = new URLSearchParams(location.search)
const canvas = $("view")

// Read by automated checks. A successful automated run ends in smoke-done
// or soak-done. game mirrors the status object that orbit.exe --smoke prints.
const status = window.tidalRelay = {state: "loading", adapter: "", error: "", frames: 0, game: null, smoke: null, soak: null,
    quality: null}

// Same bits as host::Press in main.cpp.
const DASH = 1, START = 2, RESTART = 4, PAUSE = 8, FLY = 16, STEER = 32, TOUCH = 64
const EDGES = {Space: DASH | START, Enter: START, NumpadEnter: START, KeyR: RESTART, KeyP: PAUSE, Backquote: FLY}
const HELD = new Set(["KeyW", "KeyA", "KeyS", "KeyD", "KeyQ", "KeyE", "ArrowUp", "ArrowLeft", "ArrowDown", "ArrowRight"])

let runtime = null, device = null, stopped = false, limit = 8192
let kit = null // orbit.js, which also carries pace.mjs and the starter's support.js
const held = new Set()
let touch = matchMedia("(pointer: coarse)").matches // The words on screen follow the last device.
let edges = 0, pointer = null, look = [0, 0], cursor = [.5, .5]

class PlayerError extends Error {
    constructor(title, detail) {
        super(detail)
        this.title = title
    }
}
function fail(title, detail) {
    if (stopped) return
    stopped = true
    status.state = "failed"
    status.error = title + ". " + detail
    try { runtime?._stopOrbit() } catch { /* The runtime may already have aborted. */ }
    $("loading").hidden = true
    $("failure-title").textContent = title
    $("failure-detail").textContent = detail
    $("failure").hidden = false
    $("reload").focus()
    console.error(status.error)
}
const message = address => address ? runtime.UTF8ToString(address) : ""
const readGame = () => { status.game = JSON.parse(message(runtime._orbitStatus())) }

function checkWebGPU() {
    if (!window.isSecureContext)
        throw new PlayerError("WebGPU needs a secure page", "Open the game from http://127.0.0.1 or an https address.")
    if (!navigator.gpu)
        throw new PlayerError("WebGPU is unavailable", "Use a current desktop Chrome or Edge with hardware acceleration enabled.")
}
async function openDevice() {
    const adapter = await navigator.gpu.requestAdapter({powerPreference: "high-performance"})
    if (!adapter)
        throw new PlayerError("No graphics adapter", "Enable hardware acceleration and update the graphics driver.")
    // A first guess only. The measurement in pace.mjs moves on from it.
    const {vendor = "", isFallbackAdapter: fallback = false} = adapter.info ?? {}
    const {tier} = kit.startTier({fallback, limits: adapter.limits, cores: navigator.hardwareConcurrency, memory: navigator.deviceMemory, touch})
    const shared = /^(apple|intel|qualcomm|arm|img)/.test(vendor) // These share memory with the processor.
    budget = tier === "high" ? shared ? kit.TIERS.medium.pixels : Infinity : kit.TIERS[tier].pixels
    const opened = await adapter.requestDevice({label: "Tidal Relay"})
    opened.lost.then(lost => {
        if (lost.reason !== "destroyed")
            fail("Graphics device lost", (lost.message || "The driver reset the GPU") + ". Reload to start again.")
    })
    opened.addEventListener("uncapturederror", event =>
        fail("Graphics error", event.error?.message || "The GPU rejected a command"))
    return opened
}

// Fits the canvas to the window. The page stretches fewer pixels over the same area, so a step
// changes neither the view nor the place of anything on it.
let budget = Infinity, pace = null, steps = [], full = 0, scale = 1, reason = "full size"
function fullSize() {
    const {width, height} = canvas.getBoundingClientRect()
    return kit.renderSize({width, height, ratio: window.devicePixelRatio || 1, limit})
}
function fitCanvas() {
    const size = fullSize(), pixels = size.width * size.height
    if (pace && Math.abs(pixels - full) > full * .02) {
        steps = kit.ladder(full = pixels)
        pace.resize(steps)
    }
    const share = pace ? Math.min(1, Math.sqrt(steps[pace.step] / pixels)) : scale
    const width = Math.max(16, Math.round(size.width * share)), height = Math.max(16, Math.round(size.height * share))
    if (canvas.width !== width || canvas.height !== height) Object.assign(canvas, {width, height})
    status.quality = {mode: pace ? "auto" : "fixed", step: pace?.step ?? 0, steps: pace ? steps.length : 1,
        scale: +share.toFixed(3), width, height, reason}
}
// Automatic resolution starts with the first guess for this device.
function startPace() {
    const size = fullSize()
    steps = kit.ladder(full = size.width * size.height)
    pace = kit.pacer({tuner: kit.tuner, steps, step: kit.firstStep(steps, budget)})
    reason = "first guess for this device"
}
const REASONS = {
    slow: "frames came late",
    room: "the graphics card has room",
    limited: "fewer pixels did not help, so something else sets the pace"
}
let waiting = false, wait = 0
function measure(interval) {
    const change = pace.frame(interval, wait)
    wait = 0
    if (change) reason = REASONS[change.reason]
    if (waiting) return
    waiting = true
    const sent = performance.now()
    device.queue.onSubmittedWorkDone().then(() => { wait = performance.now() - sent; waiting = false }, () => {})
}

function release() {
    held.clear()
    pointer = null
    look = [0, 0]
}
function leave() {
    release()
    pace?.pause()
    if (status.state !== "playing" || stopped) return
    readGame()
    if (["play", "clear"].includes(status.game.phase) && !status.game.paused && !status.game.flying) edges |= PAUSE
}
function place(event) {
    const box = canvas.getBoundingClientRect()
    cursor = [(event.clientX - box.left) / Math.max(1, box.width), (event.clientY - box.top) / Math.max(1, box.height)]
}
function wireInput() {
    window.addEventListener("keydown", event => {
        if (status.state !== "playing" || event.ctrlKey || event.metaKey || event.altKey) return
        const edge = EDGES[event.code]
        if (!edge && !HELD.has(event.code)) return
        event.preventDefault()
        held.add(event.code)
        touch = false
        if (edge && !event.repeat) edges |= edge
    })
    window.addEventListener("keyup", event => held.delete(event.code))
    canvas.addEventListener("pointerdown", event => {
        canvas.focus({preventScroll: true})
        touch = event.pointerType === "touch"
        if (pointer) { // A second finger springs forward while the first one steers.
            edges |= DASH
            return
        }
        if (event.button !== 0) return
        place(event)
        pointer = {id: event.pointerId, x: event.clientX, y: event.clientY}
        readGame()
        edges |= touch && status.game.paused ? PAUSE : START // A phone has no P key.
        try { canvas.setPointerCapture(event.pointerId) } catch { /* Movement still arrives over the canvas. */ }
    })
    canvas.addEventListener("pointermove", event => {
        if (pointer?.id !== event.pointerId) return
        look[0] += (event.clientX - pointer.x) * .004
        look[1] -= (event.clientY - pointer.y) * .004
        Object.assign(pointer, {x: event.clientX, y: event.clientY})
        place(event)
    })
    for (const type of ["pointerup", "pointercancel", "lostpointercapture"])
        canvas.addEventListener(type, event => { if (pointer?.id === event.pointerId) pointer = null })
    canvas.addEventListener("contextmenu", event => event.preventDefault())
    window.addEventListener("blur", leave)
    document.addEventListener("visibilitychange", () => { if (document.hidden) leave() })
}
const axis = (plus, minus) =>
    Number(plus.some(key => held.has(key))) - Number(minus.some(key => held.has(key)))

let last = 0
function frame(now) {
    if (stopped) return
    const interval = last ? Math.max(0, now - last) : 0, dt = Math.min(.1, interval / 1000)
    last = now
    try {
        fitCanvas()
        const code = runtime._stepOrbit(dt, canvas.width, canvas.height,
            axis(["KeyD", "ArrowRight"], ["KeyA", "ArrowLeft"]), axis(["KeyS", "ArrowDown"], ["KeyW", "ArrowUp"]),
            axis(["KeyE"], ["KeyQ"]), look[0], look[1], cursor[0], cursor[1], edges | (pointer ? STEER : 0) | (touch ? TOUCH : 0))
        edges = 0
        look = [0, 0]
        if (code < 0) return fail("Rendering stopped", message(runtime._orbitFailure()) || "Unknown failure")
        if (pace && interval) measure(interval)
        if (++status.frames % 10 === 1) readGame()
    } catch (error) {
        return fail("Rendering stopped", error?.message || String(error))
    }
    requestAnimationFrame(frame)
}

// ?smoke=N plays the same scripted frames as orbit.exe --smoke N.
function smoke(total) {
    const {width, height} = canvas
    let index = 0, cpu = 0
    const tick = async () => {
        if (stopped) return
        try {
            const start = performance.now()
            const code = runtime._smokeOrbit(index, total, width, height)
            cpu += performance.now() - start
            if (code < 0) return fail("Smoke run failed", message(runtime._orbitFailure()) || "Unknown failure")
            status.frames = ++index
            readGame()
            if (index < total) return requestAnimationFrame(tick)
            await device.queue.onSubmittedWorkDone() // Let late validation errors surface first.
            if (stopped) return
            status.smoke = {frames: total, width, height, meanCpuMs: cpu / total, game: status.game}
            status.state = "smoke-done"
            console.log("Smoke", JSON.stringify(status.smoke))
        } catch (error) {
            fail("Smoke run failed", error?.message || String(error))
        }
    }
    requestAnimationFrame(tick)
}

// The C++ clock enforces the same upper rate and duration as the native host.
// Keep a fixed backing size and yield to the event loop for queue retirement.
function soak(seconds, seed) {
    const {width, height} = canvas
    let hidden = document.hidden
    const visibility = () => { hidden ||= document.hidden }
    document.addEventListener("visibilitychange", visibility)
    const tick = async () => {
        if (stopped) return
        try {
            const code = runtime._soakOrbit(seconds, width, height)
            if (code < 0) return fail("Soak failed", message(runtime._orbitFailure()) || "Unknown failure")
            if (code === 1 && ++status.frames % 60 === 1) readGame()
            if (code !== 2) return requestAnimationFrame(tick)
            await device.queue.onSubmittedWorkDone()
            if (stopped) return
            document.removeEventListener("visibilitychange", visibility)
            status.soak = {...JSON.parse(message(runtime._orbitSoakReport())), seed, hidden}
            status.game = status.soak.game
            status.state = "soak-done"
            console.log("Soak", JSON.stringify(status.soak))
        } catch (error) {
            fail("Soak failed", error?.message || String(error))
        }
    }
    requestAnimationFrame(tick)
}

function readCount(name, fallback, maximum) {
    if (!params.has(name)) return fallback
    const value = Number(params.get(name))
    if (!Number.isInteger(value) || value < 1 || value > maximum)
        throw new PlayerError("Invalid " + name, "Use ?" + name + "=N with a whole number from 1 to " + maximum + ".")
    return value
}
// Puts orbit.data together again from what compress.mjs stored: gzipped geometry and WebP maps.
async function unpack(data) {
    const view = new DataView(data), text = (at, size) => new TextDecoder().decode(new Uint8Array(data, at, size))
    if (data.byteLength < 8 || text(0, 4) !== "TIDE") return data
    let at = 8 + view.getUint32(4, true)
    const {size, vertexAt, vertices, indexAt, indices, body, images} = JSON.parse(text(8, at - 8))
    const stream = new Response(new Uint8Array(data, at, body)).body.pipeThrough(new DecompressionStream("gzip"))
    const source = new Uint8Array(await new Response(stream).arrayBuffer()), out = new Uint8Array(size)
    at += body
    for (let s = 0, from = 0; s < 64; ++s) for (let i = 0; i < vertices; ++i) out[vertexAt + i * 64 + s] = source[from++]
    // Rounding bent the frames a little. Make normal and tangent unit length and square again.
    const v = new Float32Array(out.buffer.slice(vertexAt, vertexAt + vertices * 64))
    for (let i = 0; i < v.length; i += 16) {
        const [x, y, z] = v.subarray(i + 3, i + 6), n = Math.hypot(x, y, z)
        const a = x / n, b = y / n, c = z / n, d = a * v[i + 8] + b * v[i + 9] + c * v[i + 10]
        const p = v[i + 8] - a * d, q = v[i + 9] - b * d, r = v[i + 10] - c * d, m = Math.hypot(p, q, r)
        v.set([a, b, c], i + 3)
        v.set([p / m, q / m, r / m, v[i + 11] < 0 ? -1 : 1], i + 8)
    }
    out.set(new Uint8Array(v.buffer), vertexAt)
    let from = vertices * 64
    const index = new DataView(out.buffer, indexAt)
    for (let i = 0, last = 0; i < indices; ++i) {
        const step = source[from + i] | source[from + indices + i] << 8 | source[from + indices * 2 + i] << 16 | source[from + indices * 3 + i] << 24
        last += step >>> 1 ^ -(step & 1)
        index.setInt32(i * 4, last, true)
    }
    from += indices * 4
    const keep = (to, count) => { out.set(source.subarray(from, from + count), to); from += count }
    keep(0, vertexAt)
    let done = indexAt + indices * 4
    const starts = []
    for (const image of [...images].sort((a, b) => a.blob - b.blob)) { starts[image.blob] = at; at += image.bytes }
    const canvas = document.createElement("canvas"), pen = canvas.getContext("2d", {willReadFrequently: true})
    for (const {at: to, width, srgb, bytes, blob} of images) {
        keep(done, to - done)
        const bitmap = await createImageBitmap(new Blob([new Uint8Array(data, starts[blob], bytes)], {type: "image/webp"}),
            {colorSpaceConversion: "none", premultiplyAlpha: "none"})
        if (bitmap.width !== width || bitmap.height !== width) throw new Error("A map has the wrong size")
        canvas.width = canvas.height = width
        pen.drawImage(bitmap, 0, 0)
        bitmap.close()
        done = mips(out, to, pen.getImageData(0, 0, width, width).data, width, srgb)
    }
    keep(done, size - done)
    return out.buffer
}
const linear = Float32Array.from({length: 256}, (_, i) => i <= 10 ? i / 3294.6 : ((i / 255 + .055) / 1.055) ** 2.4)
const encoded = Uint8Array.from({length: 4096}, (_, i) => i < 13 ? i * .8046 + .5 : 255 * (1.055 * (i / 4095) ** (1 / 2.4) - .055) + .5)
// Writes one opaque map and its halvings. Colour is averaged as light.
function mips(out, to, pixels, width, srgb) {
    out.set(pixels, to)
    let above = Float32Array.from(pixels, srgb ? v => linear[v] : v => v)
    to += pixels.length
    for (let w = width >> 1; w; w >>= 1) {
        const level = new Float32Array(w * w * 4), row = w * 8
        for (let y = 0, i = 0; y < w; ++y) for (let x = 0; x < w * 4; ++x, ++i) {
            const a = y * 2 * row + (x >> 2) * 8 + (x & 3)
            level[i] = (above[a] + above[a + 4] + above[a + row] + above[a + row + 4]) / 4
            out[to++] = (x & 3) === 3 ? 255 : srgb ? encoded[Math.round(level[i] * 4095)] : level[i] + .5
        }
        above = level
    }
    return to
}

// The generated preloader leaves its startup dependency pending on a failed
// fetch. Supply the package synchronously after a bounded, checked download.
async function downloadReef() {
    try {
        const response = await fetch(new URL("orbit.data", import.meta.url), {signal: AbortSignal.timeout(30_000)})
        if (!response.ok) throw new Error("HTTP " + response.status)
        const data = await response.arrayBuffer()
        if (!data.byteLength) throw new Error("Empty response")
        return await unpack(data)
    } catch (error) {
        const reason = error.name === "TimeoutError" ? "Download exceeded 30 seconds" : error.message
        throw new PlayerError("Cannot load orbit.data", reason + ". Check the connection and reload.")
    }
}

async function boot() {
    const total = readCount("smoke", 0, 100000), seed = readCount("seed", 0x71de1, 4294967295)
    const seconds = readCount("soak", 0, 1800)
    if (total && seconds) throw new PlayerError("Conflicting tests", "Choose ?soak=1800 or ?smoke=900.")
    if (params.has("scale")) {
        scale = Number(params.get("scale"))
        if (!(scale >= .25 && scale <= 1)) throw new PlayerError("Invalid scale", "Use ?scale=S with S from 0.25 to 1. ?scale=1 always draws at full size.")
        reason = "set in the address"
    }
    checkWebGPU()
    try {
        kit = await import("./orbit.js")
    } catch {
        throw new PlayerError("Missing orbit.js", "Rebuild the WebGPU target and serve the whole player folder.")
    }
    device = await openDevice()
    limit = Math.min(8192, device.limits.maxTextureDimension2D)
    let reef = await downloadReef()
    if (stopped) return
    runtime = await kit.default({
        canvas, preinitializedWebGPUDevice: device, printErr: line => line && console.error(line),
        getPreloadedPackage(_name, size) {
            const data = reef
            reef = null
            if (data.byteLength !== size)
                fail("Incomplete orbit.data", "Reload to download matching player files.")
            return data
        }
    })
    if (stopped) return
    if (!total && !seconds && !params.has("scale")) startPace()
    fitCanvas()
    if (runtime._startOrbit(canvas.width, canvas.height, seed, +params.has("flex"), params.has("msaa1") ? 1 : 4) < 0)
        throw new PlayerError("The game failed to start", message(runtime._orbitFailure()))
    status.adapter = message(runtime._orbitAdapter())
    readGame()
    $("loading").hidden = true
    if (seconds) {
        status.state = "soak"
        return soak(seconds, seed)
    }
    if (total) {
        status.state = "smoke"
        return smoke(total)
    }
    status.state = "playing"
    wireInput()
    canvas.focus({preventScroll: true})
    requestAnimationFrame(frame)
}

$("reload").addEventListener("click", () => location.reload())
boot().catch(error => fail(error instanceof PlayerError ? error.title : "Unexpected failure", error?.message || String(error)))
