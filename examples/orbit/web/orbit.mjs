// SPDX-License-Identifier: MIT
// Tidal Relay browser host. Owns WebGPU startup, the canvas, input and pacing.
// Rules and rendering run in orbit.wasm.
const $ = id => document.getElementById(id)
const params = new URLSearchParams(location.search)
const canvas = $("view")
const MAX_PIXELS = 2560 * 1440

// Read by automated checks. A successful automated run ends in smoke-done
// or soak-done. game mirrors the status object that orbit.exe --smoke prints.
const status = window.tidalRelay = {state: "loading", adapter: "", error: "", frames: 0, game: null, smoke: null, soak: null}

// Same bits as host::Press in main.cpp.
const DASH = 1, START = 2, RESTART = 4, PAUSE = 8, FLY = 16, STEER = 32
const EDGES = {Space: DASH | START, Enter: START, NumpadEnter: START, KeyR: RESTART, KeyP: PAUSE, Backquote: FLY}
const HELD = new Set(["KeyW", "KeyA", "KeyS", "KeyD", "KeyQ", "KeyE", "ArrowUp", "ArrowLeft", "ArrowDown", "ArrowRight"])

let runtime = null, device = null, stopped = false, limit = 8192
const held = new Set()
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

async function openDevice() {
    if (!window.isSecureContext)
        throw new PlayerError("WebGPU needs a secure page", "Open the game from http://127.0.0.1 or an https address.")
    if (!navigator.gpu)
        throw new PlayerError("WebGPU is unavailable", "Use a current desktop Chrome or Edge with hardware acceleration enabled.")
    const adapter = await navigator.gpu.requestAdapter({powerPreference: "high-performance"})
    if (!adapter)
        throw new PlayerError("No graphics adapter", "Enable hardware acceleration and update the graphics driver.")
    const opened = await adapter.requestDevice({label: "Tidal Relay"})
    opened.lost.then(lost => {
        if (lost.reason !== "destroyed")
            fail("Graphics device lost", (lost.message || "The driver reset the GPU") + ". Reload to start again.")
    })
    opened.addEventListener("uncapturederror", event =>
        fail("Graphics error", event.error?.message || "The GPU rejected a command"))
    return opened
}

function fitCanvas() {
    const box = canvas.getBoundingClientRect(), ratio = Math.min(window.devicePixelRatio || 1, 2)
    const scale = ratio * Math.min(1, Math.sqrt(MAX_PIXELS / Math.max(1, box.width * box.height * ratio * ratio)))
    const width = Math.max(16, Math.min(limit, Math.round(box.width * scale)))
    const height = Math.max(16, Math.min(limit, Math.round(box.height * scale)))
    if (canvas.width !== width || canvas.height !== height) Object.assign(canvas, {width, height})
}

function release() {
    held.clear()
    pointer = null
    look = [0, 0]
}
function leave() {
    release()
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
        if (edge && !event.repeat) edges |= edge
    })
    window.addEventListener("keyup", event => held.delete(event.code))
    canvas.addEventListener("pointerdown", event => {
        canvas.focus({preventScroll: true})
        if (pointer) { // A second finger springs forward while the first one steers.
            edges |= DASH
            return
        }
        if (event.button !== 0) return
        place(event)
        pointer = {id: event.pointerId, x: event.clientX, y: event.clientY}
        edges |= START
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
    const dt = last ? Math.min(.1, Math.max(0, (now - last) / 1000)) : 0
    last = now
    try {
        fitCanvas()
        const code = runtime._stepOrbit(dt, canvas.width, canvas.height,
            axis(["KeyD", "ArrowRight"], ["KeyA", "ArrowLeft"]), axis(["KeyS", "ArrowDown"], ["KeyW", "ArrowUp"]),
            axis(["KeyE"], ["KeyQ"]), look[0], look[1], cursor[0], cursor[1], edges | (pointer ? STEER : 0))
        edges = 0
        look = [0, 0]
        if (code < 0) return fail("Rendering stopped", message(runtime._orbitFailure()) || "Unknown failure")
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
// The generated preloader leaves its startup dependency pending on a failed
// fetch. Supply the package synchronously after a bounded, checked download.
async function downloadReef() {
    try {
        const response = await fetch(new URL("orbit.data", import.meta.url), {signal: AbortSignal.timeout(30_000)})
        if (!response.ok) throw new Error("HTTP " + response.status)
        const data = await response.arrayBuffer()
        if (!data.byteLength) throw new Error("Empty response")
        return data
    } catch (error) {
        const reason = error.name === "TimeoutError" ? "Download exceeded 30 seconds" : error.message
        throw new PlayerError("Cannot load orbit.data", reason + ". Check the connection and reload.")
    }
}

async function boot() {
    const total = readCount("smoke", 0, 100000), seed = readCount("seed", 0x71de1, 4294967295)
    const seconds = readCount("soak", 0, 1800)
    if (total && seconds) throw new PlayerError("Conflicting tests", "Choose ?soak=1800 or ?smoke=900.")
    device = await openDevice()
    limit = Math.min(8192, device.limits.maxTextureDimension2D)
    let create
    try {
        ({default: create} = await import("./orbit.js"))
    } catch {
        throw new PlayerError("Missing orbit.js", "Rebuild the WebGPU target and serve the whole player folder.")
    }
    let reef = await downloadReef()
    if (stopped) return
    runtime = await create({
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
    fitCanvas()
    if (runtime._startOrbit(canvas.width, canvas.height, seed, +params.has("flex"), +params.has("msaa4")) < 0)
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
