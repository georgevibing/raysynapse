// Night Shift browser host. Owns WebGPU startup, the canvas, input and frame
// pacing. Gameplay and rendering run in game.wasm through stepGame.
import {createInput} from "./input.mjs"

const $ = selector => document.querySelector(selector)
const params = new URLSearchParams(location.search)
const canvas = $("#view")
const input = createInput()
const MAX_PIXELS = 3840 * 2160

// Public status for automated checks. state is loading, ready, playing,
// smoke, smoke-done or failed. notes lists fallbacks taken while loading. scale,
// viewWidth, viewHeight and zoom track the active main render target and lens.
// The canvas and HUD keep their own resolution.
const status = window.nightShift = {
    state: "loading", adapter: "", error: "", notes: [], won: false, frames: 0,
    scale: 1, viewWidth: 0, viewHeight: 0, zoom: 1
}

class PlayerError extends Error {
    constructor(title, detail) {
        super(detail)
        this.title = title
    }
}

let runtime = null
let stopped = false

function fail(title, detail) {
    if (stopped) return
    stopped = true
    status.state = "failed"
    status.error = title + ". " + detail
    try { runtime?._stopGame() } catch { /* The runtime may already have aborted. */ }
    if (document.pointerLockElement) document.exitPointerLock()
    $("#failure h2").textContent = title
    $("#failure p").textContent = detail
    document.body.dataset.state = "failed"
    console.error(status.error)
}

function progress(text) {
    const match = /\((\d+(?:\.\d+)?)\/(\d+(?:\.\d+)?)\)/.exec(text ?? "")
    $("#progress").textContent = match
        ? "Loading station " + Math.round(100 * Number(match[1]) / Math.max(1, Number(match[2]))) + " %"
        : text || "Starting"
}

async function openDevice() {
    if (!window.isSecureContext)
        throw new PlayerError("WebGPU needs a secure page", "Open the game from http://127.0.0.1 or an https address.")
    if (!navigator.gpu)
        throw new PlayerError("WebGPU is unavailable", "Use a current desktop Chrome or Edge, or enable WebGPU in the browser settings.")
    const adapter = await navigator.gpu.requestAdapter({powerPreference: "high-performance"})
    if (!adapter)
        throw new PlayerError("No graphics adapter", "Enable hardware acceleration in the browser settings and update the graphics driver.")
    const info = adapter.info ?? {}
    const requiredFeatures = adapter.features.has("texture-compression-bc") ? ["texture-compression-bc"] : []
    const device = await adapter.requestDevice({label: "Night Shift", requiredFeatures})
    device.lost.then(lost => {
        if (lost.reason !== "destroyed")
            fail("Graphics device lost", (lost.message || "The driver reset the GPU") + ". Reload to rebuild the station.")
    })
    device.addEventListener("uncapturederror", event =>
        fail("Graphics error", event.error?.message || "The GPU rejected a command"))
    const name = [info.vendor, info.architecture].filter(Boolean).join(" ") || "Unknown adapter"
    const notes = []
    if (info.isFallbackAdapter) notes.push("software adapter, expect a low frame rate")
    if (!requiredFeatures.length) notes.push("no BC textures")
    $("#driver").textContent = "WebGPU · " + name + (notes.length ? " · " + notes.join(" · ") : "")
    return {device, limit: device.limits.maxTextureDimension2D}
}

// Classic script with a global Module, as in the engine studio. The device
// must be installed before the runtime starts.
function loadRuntime(device) {
    return new Promise((resolve, reject) => {
        const log = []
        window.Module = {
            preinitializedWebGPUDevice: device,
            print: line => console.log(line),
            printErr: line => {
                console.error(line)
                log.push(line)
                if (log.length > 8) log.shift()
            },
            setStatus: progress,
            onRuntimeInitialized: () => resolve(window.Module),
            onAbort: what => reject(new PlayerError("The game stopped while loading",
                String(what ?? "") + (log.length ? " " + log.at(-1) : "")))
        }
        const script = document.createElement("script")
        script.src = new URL("game.js", import.meta.url).href
        script.onerror = () => reject(new PlayerError("Missing game.js",
            "Rebuild the WebGPU target and serve the whole player folder."))
        document.head.append(script)
    })
}

const message = pointer => pointer ? runtime.UTF8ToString(pointer) : ""

// Match the drawing buffer to the displayed size in device pixels, bounded by
// the device limit and a 4K pixel budget.
let limit = 8192, observed = null
function measure() {
    const box = canvas.getBoundingClientRect()
    const ratio = Math.min(window.devicePixelRatio || 1, 2)
    return observed ?? [box.width * ratio, box.height * ratio]
}
function fitCanvas() {
    let [width, height] = measure()
    const scale = Math.min(1, Math.sqrt(MAX_PIXELS / Math.max(1, width * height)))
    width = Math.max(16, Math.min(limit, Math.round(width * scale)))
    height = Math.max(16, Math.min(limit, Math.round(height * scale)))
    if (canvas.width !== width || canvas.height !== height) {
        canvas.width = width
        canvas.height = height
    }
}
new ResizeObserver(([entry]) => {
    const device = entry.devicePixelContentBoxSize?.[0]
    const css = entry.contentBoxSize?.[0]
    const ratio = Math.min(window.devicePixelRatio || 1, 2)
    if (device && (window.devicePixelRatio || 1) <= 2) observed = [device.inlineSize, device.blockSize]
    else if (css) observed = [css.inlineSize * ratio, css.blockSize * ratio]
}).observe(canvas)

// Pointer lock with drag as the fallback. ?drag disables lock entirely.
const allowLock = !params.has("drag") && "requestPointerLock" in canvas
let dragging = false
async function lockPointer() {
    if (!allowLock || document.pointerLockElement === canvas) return
    try {
        await canvas.requestPointerLock({unadjustedMovement: true})
    } catch {
        try {
            await canvas.requestPointerLock()
        } catch {
            $("#hint").textContent = "Pointer lock unavailable. Drag to look"
        }
    }
}
function updateHint() {
    const locked = document.pointerLockElement === canvas
    document.body.classList.toggle("locked", locked)
    $("#hint").textContent = status.won ? "Shift complete. Press R for another"
        : locked ? "Esc releases the mouse" : allowLock ? "Click to look · or drag" : "Drag to look"
}
document.addEventListener("pointerlockchange", () => {
    if (document.pointerLockElement !== canvas) input.release()
    updateHint()
})
canvas.addEventListener("pointerdown", event => {
    canvas.focus({preventScroll: true})
    if (document.pointerLockElement === canvas) return
    dragging = true
    try { canvas.setPointerCapture(event.pointerId) } catch { /* Movement still arrives over the canvas. */ }
    if (event.button === 0) lockPointer()
})
const endDrag = () => { dragging = false }
canvas.addEventListener("pointerup", endDrag)
canvas.addEventListener("pointercancel", endDrag)
canvas.addEventListener("lostpointercapture", endDrag)
canvas.addEventListener("pointermove", event => {
    if (document.pointerLockElement === canvas || dragging) input.look(event.movementX, event.movementY)
})
canvas.addEventListener("contextmenu", event => event.preventDefault())

window.addEventListener("keydown", event => {
    if (event.ctrlKey || event.metaKey || event.altKey) return
    const locked = document.pointerLockElement === canvas
    if (!locked && event.target instanceof Element && event.target.closest("input,select,textarea,button,summary,a"))
        return
    if (input.keyDown(event.code, event.repeat)) event.preventDefault()
})
window.addEventListener("keyup", event => { if (input.keyUp(event.code)) event.preventDefault() })
window.addEventListener("blur", () => input.release())
document.addEventListener("visibilitychange", () => { if (document.hidden) input.release() })
$("#reload").addEventListener("click", () => location.reload())
$("#start").addEventListener("click", () => {
    if (stopped || !runtime) return
    document.body.dataset.state = status.state = "playing"
    canvas.focus({preventScroll: true})
    lockPointer()
})

function setWon(won) {
    if (won === status.won) return
    status.won = won
    document.body.classList.toggle("won", won)
    updateHint()
}

const formatFactor = value => Number(value.toFixed(3)) + "×"
let canvasWidth = 0, canvasHeight = 0
function syncView() {
    const scale = runtime._gameRenderScale(), zoom = runtime._gameZoom()
    const viewWidth = runtime._gameViewWidth(), viewHeight = runtime._gameViewHeight()
    if (viewWidth === status.viewWidth && viewHeight === status.viewHeight &&
        scale === status.scale && zoom === status.zoom &&
        canvasWidth === canvas.width && canvasHeight === canvas.height) return
    Object.assign(status, {scale, zoom, viewWidth, viewHeight})
    canvasWidth = canvas.width
    canvasHeight = canvas.height
    const lens = zoom > 1.01 ? " · zoom " + formatFactor(zoom) : ""
    $("#render").textContent = viewWidth && viewHeight
        ? "Main " + viewWidth + "×" + viewHeight + " · canvas " + canvasWidth + "×" + canvasHeight
            + " · scale " + formatFactor(scale) + lens
        : ""
}

let last = 0, rateStart = 0, rateFrames = 0, cpu = 0
function frame(now) {
    if (stopped) return
    const dt = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0
    last = now
    fitCanvas()
    // Behind the start panel the station renders with time held at zero.
    const playing = status.state === "playing"
    const taken = input.take(dt)
    const step = playing ? taken : {forward: 0, right: 0, up: 0, yaw: 0, pitch: 0, buttons: 0}
    const start = performance.now()
    const code = runtime._stepGame(playing ? dt : 0, canvas.width, canvas.height,
        step.forward, step.right, step.up, step.yaw, step.pitch, step.buttons)
    const end = performance.now()
    if (code < 0) return fail("Rendering stopped", message(runtime._gameFailure()) || "Unknown failure")
    syncView()
    setWon(code === 1)
    status.frames++
    cpu += end - start
    rateFrames++
    if (end - rateStart >= 1000) {
        const fps = 1000 * rateFrames / (end - rateStart)
        $("#rate").textContent = Math.round(fps) + " fps · " + (cpu / rateFrames).toFixed(1) + " ms"
        rateStart = end
        rateFrames = 0
        cpu = 0
    }
    requestAnimationFrame(frame)
}

// ?smoke=N plays the same scripted frames as game.exe --smoke N at the current
// canvas size, then publishes the result on window.nightShift. smokeGame fails
// the last frame when a run of 180 or more has not cleared the shift.
function smoke(total) {
    let index = 0, cpuTotal = 0, won = false
    const width = canvas.width, height = canvas.height
    const tick = () => {
        if (stopped) return
        const start = performance.now()
        const code = runtime._smokeGame(index, total, width, height)
        cpuTotal += performance.now() - start
        if (code < 0) return fail("Smoke run failed", message(runtime._gameFailure()) || "Unknown failure")
        syncView()
        won = code === 1
        setWon(won)
        status.frames = ++index
        if (index < total) return requestAnimationFrame(tick)
        status.smoke = {frames: total, width, height, won, meanCpuMs: cpuTotal / total}
        status.state = "smoke-done"
        $("#rate").textContent = "Smoke " + total + " frames · " + (cpuTotal / total).toFixed(1) + " ms"
        console.log("Smoke", JSON.stringify(status.smoke))
    }
    requestAnimationFrame(tick)
}

async function boot() {
    const smokeFrames = params.has("smoke") ? Number(params.get("smoke") || 120) : 0
    if (params.has("smoke") && !(Number.isInteger(smokeFrames) && smokeFrames >= 1 && smokeFrames <= 100000))
        throw new PlayerError("Invalid smoke count", "Use ?smoke=N with N from 1 to 100000.")
    const scale = params.has("scale") ? Number(params.get("scale")) : 1 // Empty reads as 0 and text as NaN.
    if (!(scale >= 0.25 && scale <= 2))
        throw new PlayerError("Invalid render scale", "Use ?scale=S with S from 0.25 to 2, for example ?scale=0.75.")
    status.scale = scale
    const opened = await openDevice()
    limit = Math.min(8192, opened.limit)
    runtime = await loadRuntime(opened.device)
    if (stopped) return
    fitCanvas()
    if (runtime._startGame(canvas.width, canvas.height, scale) < 0)
        throw new PlayerError("The station failed to load", message(runtime._gameFailure()))
    syncView()
    status.adapter = message(runtime._gameAdapter())
    status.notes = message(runtime._gameNotes()).split("\n").filter(Boolean)
    for (const note of status.notes) console.warn("Night Shift warning. " + note)
    $("#progress").textContent = ""
    updateHint()
    if (smokeFrames) {
        document.body.dataset.state = status.state = "smoke"
        return smoke(smokeFrames)
    }
    // ?play skips the start panel. Pointer lock still needs a click.
    document.body.dataset.state = status.state = params.has("play") ? "playing" : "ready"
    requestAnimationFrame(now => {
        last = rateStart = now
        frame(now)
    })
}

boot().catch(error => {
    if (error instanceof PlayerError) fail(error.title, error.message)
    else fail("Unexpected failure", error?.message || String(error))
})
