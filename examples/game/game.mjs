// Night Shift browser host. Owns WebGPU startup, the canvas, input and frame
// pacing. Gameplay and rendering run in game.wasm through stepGame.
import {decodePackage, maxStationBytes} from "./station.mjs"
import {BUTTONS, createInput, gradeFields, gradeURL, parseGrade, sizedCanvas} from "./input.mjs"

const $ = selector => document.querySelector(selector)
const params = new URLSearchParams(location.search)
const inspectLayers = params.has("layers")
const canvas = $("#view")
const input = createInput()
const modeButtons = BUTTONS.freeze | BUTTONS.stats | BUTTONS.fly | BUTTONS.reset

// Public status for automated checks. state is loading, ready, playing,
// smoke, smoke-done or failed. notes lists fallbacks taken while loading. scale,
// effectiveScale, viewWidth, viewHeight and zoom describe the main view.
// quality is the size the page draws at, chosen for this device while you play. simple is
// the lighter look. floor is what the polished floor shows: planar is the live hall, screen
// what is in the picture, off the room bake. shade is the contact shade: high or off.
// smoothing names how edges are smoothed and scene is the drawn size.
// Both scales are relative to its canvas viewport, after fitting the canvas.
// keepSplit is the request. splitReady reports actual reuse after drawing.
// The canvas and HUD keep their own resolution.
const status = window.nightShift = {
    state: "loading", adapter: "", error: "", notes: [], won: false, frames: 0,
    scale: 1, effectiveScale: 1, varnish: false, viewWidth: 0, viewHeight: 0, zoom: 1, frozen: false, stats: false,
    keepSplit: false, splitReady: false, layers: false, emitterFilter: false, quality: null
}

class PlayerError extends Error {
    constructor(title, detail) {
        super(detail)
        this.title = title
    }
}

let runtime = null
let kit = null // game.js. It also carries pace.mjs of Tidal Relay and the starter's support.js.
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
    const adapter = await navigator.gpu.requestAdapter({powerPreference: params.has("low-power") ? "low-power" : "high-performance"})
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
    return {device, info, limits: adapter.limits, limit: device.limits.maxTextureDimension2D}
}

// Emscripten's asynchronous .data fetch can leave a run dependency pending
// forever after a network error. Own the request and its failure screen here.
async function downloadStation() {
    const controller = new AbortController()
    let timer
    const resetTimeout = () => {
        clearTimeout(timer)
        timer = setTimeout(() => controller.abort(), 30_000)
    }
    try {
        resetTimeout()
        progress("Downloading game.data")
        const response = await fetch(new URL("game.data", import.meta.url), {signal: controller.signal})
        if (!response.ok) throw new Error("HTTP " + response.status)
        if (!response.body) throw new Error("Empty response")
        // Content-Length describes the encoded size for compressed responses.
        const total = response.headers.has("Content-Encoding") ? 0 : Number(response.headers.get("Content-Length"))
        let loaded = 0
        const meter = new TransformStream({
            transform(chunk, stream) {
                resetTimeout()
                loaded += chunk.byteLength
                if (loaded > maxStationBytes) throw new RangeError("Station exceeds the web player limit")
                progress(total ? `(${loaded}/${total})` : `Loading station ${(loaded / 1048576).toFixed(1)} MiB`)
                stream.enqueue(chunk)
            }
        })
        const data = await new Response(response.body.pipeThrough(meter)).arrayBuffer()
        if (!data.byteLength) throw new Error("Empty response")
        return data
    } catch (error) {
        const reason = controller.signal.aborted ? "No download progress for 30 seconds" : error.message
        throw new PlayerError("Cannot load game.data", reason + ". Check the connection and reload.")
    } finally {
        clearTimeout(timer)
    }
}

async function loadRuntime(device) {
    let station = await downloadStation()
    progress("Unpacking station")
    try {
        station = await decodePackage(station)
    } catch (error) {
        throw new PlayerError("Cannot unpack game.data", error.message + ". Reload to download a fresh copy.")
    }
    if (stopped) return
    // A slow runtime can still finish. Offer a fresh navigation without
    // starting a second instance or cancelling the pending download.
    const retry = $("#retry")
    let stage = "Loading the player"
    progress(stage)
    const timer = setTimeout(() => {
        if (stopped) return
        retry.hidden = false
        progress(stage + " is taking longer than usual. Wait or reload to try again.")
    }, 30_000)
    try {
        kit ??= await import("./game.js").catch(() => {
            throw new PlayerError("Missing game.js", "Rebuild the WebGPU target and serve the whole player folder.")
        })
        stage = "Starting the game"
        if (retry.hidden) progress(stage)
        const log = []
        return await new Promise((resolve, reject) => kit.default({
            canvas, preinitializedWebGPUDevice: device,
            getPreloadedPackage(_name, size) {
                const data = station
                station = null
                if (data.byteLength !== size)
                    reject(new PlayerError("Incomplete game.data", "Reload to download matching player files."))
                return data
            },
            print: line => console.log(line),
            printErr: line => {
                console.error(line)
                log.push(line)
                if (log.length > 8) log.shift()
            },
            setStatus: text => { if (text && retry.hidden) progress(text) },
            onAbort: what => reject(new PlayerError("The game stopped while loading",
                String(what ?? "") + (log.length ? " " + log.at(-1) : "")))
        }).then(resolve, reject))
    } finally {
        clearTimeout(timer)
        station = null
    }
}

const message = pointer => pointer ? runtime.UTF8ToString(pointer) : ""

// Match the drawing buffer to the displayed size in device pixels, bounded by
// the device limit and a 4K pixel budget.
let limit = 8192, observed = null
// The page draws fewer pixels when frames come late and stretches them over the same area.
// The third step also takes the lighter look of Game::simplify, which costs several times less.
const SIMPLE_STEP = 2
const EARLY = 6 // Milliseconds. A graphics card done by then has room for the full look.
const REASONS = {
    slow: "frames came late",
    room: "the graphics card has room",
    limited: "fewer pixels did not help, so something else sets the pace"
}
let pace = null, steps = [], full = 0, reason = "full size", simple = false
const lightest = () => Math.min(SIMPLE_STEP, steps.length - 1)
// A small window may have a single size. The lighter look is a step of its own there.
function setSteps(pixels) {
    steps = kit.ladder(full = pixels)
    if (steps.length === 1) steps.push(steps[0])
}
function measure() {
    const box = canvas.getBoundingClientRect()
    const ratio = Math.min(window.devicePixelRatio || 1, 2)
    return observed ?? [box.width * ratio, box.height * ratio]
}
function fitCanvas() {
    const size = sizedCanvas(...measure(), limit), pixels = size[0] * size[1]
    if (pace && Math.abs(pixels - full) > full * .02) {
        setSteps(pixels)
        pace.resize(steps)
    }
    const share = pace ? Math.min(1, Math.sqrt(steps[pace.step] / pixels)) : 1
    const [width, height] = size.map(side => Math.max(16, Math.round(side * share)))
    if (canvas.width !== width || canvas.height !== height) {
        canvas.width = width
        canvas.height = height
    }
    if (pace && runtime) {
        const light = pace.step >= lightest()
        if (light !== simple) runtime._gameSimplify(Number(simple = light))
    }
    status.quality = {mode: pace ? "auto" : "fixed", step: pace?.step ?? 0, steps: pace ? steps.length : 1,
        scale: +share.toFixed(3), width, height, reason, simple, floor: "off", shade: "off", smoothing: "off",
        scene: [0, 0]}
    showTechniques()
}
// What draws right now: the floor, how edges are smoothed and the size of the scene behind it.
function showTechniques() {
    if (!runtime) return
    status.quality.floor = message(runtime._gameFloor())
    status.quality.shade = message(runtime._gameShade())
    status.quality.smoothing = message(runtime._gameSmoothing())
    status.quality.scene = [runtime._gameSceneSize(0), runtime._gameSceneSize(1)]
}
// Automatic resolution, by the rules of the starter. The first step is a guess for this device.
function startPace({info, limits}) {
    const touch = matchMedia("(pointer: coarse)").matches
    const {tier} = kit.startTier({fallback: info.isFallbackAdapter, limits, cores: navigator.hardwareConcurrency,
        memory: navigator.deviceMemory, touch})
    const shared = /^(apple|intel|qualcomm|arm|img)/.test(info.vendor ?? "") // These share memory with the processor.
    const budget = tier === "high" ? shared ? kit.TIERS.medium.pixels : Infinity : kit.TIERS[tier].pixels
    const [width, height] = sizedCanvas(...measure(), limit)
    setSteps(width * height)
    // Start light unless the device looks fast. Climbing back takes a few smooth seconds.
    const first = budget === Infinity ? 0 : Math.max(lightest(), kit.firstStep(steps, budget))
    pace = kit.pacer({tuner: kit.tuner, steps, step: first})
    reason = "first guess for this device"
}
let queue = null, waiting = false, wait = 0, waits = []
function keepPace(interval) {
    const change = pace.frame(interval, wait)
    if (wait > 0 && waits.push(wait) > 60) waits.shift()
    wait = 0
    if (change?.reason === "room" && change.step === lightest() - 1) {
        // The full look costs several times as much, which the pixel counts do not say. Stay
        // on the lighter one unless the graphics card is done early.
        const usual = [...waits].sort((a, b) => a - b)[waits.length >> 1] ?? 0
        if (usual > EARLY) pace = kit.pacer({tuner: kit.tuner, steps, step: change.step + 1})
        else reason = REASONS.room
    } else if (change) reason = REASONS[change.reason]
    if (waiting) return
    waiting = true
    const sent = performance.now()
    queue.onSubmittedWorkDone().then(() => { wait = performance.now() - sent; waiting = false }, () => {})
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
    const hint = status.frozen ? "Frozen · P to resume"
        : status.won ? "Shift complete. Press R for another"
        : locked ? "Esc releases the mouse" : allowLock ? "Click to look · or drag" : "Drag to look"
    $("#hint").textContent = inspectLayers ? (status.layers ? "Layers on" : "Layers off") + " · I to toggle · " + hint : hint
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
    if (event.code === "KeyJ" && !locked && event.target instanceof Element && $("#grade").contains(event.target)) {
        if (!event.repeat && grade) $("#compare").click()
        event.preventDefault()
        return
    }
    if (!locked && event.target instanceof Element && event.target.closest("input,select,textarea,button,summary,a"))
        return
    if (input.keyDown(event.code, event.repeat)) event.preventDefault()
})
window.addEventListener("keyup", event => { if (input.keyUp(event.code)) event.preventDefault() })
window.addEventListener("blur", () => input.release())
document.addEventListener("visibilitychange", () => {
    pace?.pause()
    if (document.hidden) input.release()
})
for (const button of [$("#reload"), $("#retry")])
    button.addEventListener("click", () => location.reload())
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
// Keep grade changes out of the frame loop and out of keyboard movement.
let grade = null
function syncGrade() {
    const enabled = status.gradeEnabled = Boolean(runtime._gameGradeEnabled())
    status.grade = grade && [...grade]
    $("#compare").disabled = !grade
    $("#compare").textContent = enabled ? "View original" : grade ? "View edit" : "Original"
    $("#share").href = gradeURL(location.href, enabled ? grade : null)
    $("#flags").textContent = enabled
        ? "--pipeline " + gradeFields.map(([key], i) => "--" + key + " " + grade[i]).join(" ") : "--pipeline"
}

function setupGrade() {
    const custom = gradeFields.some(([key]) => params.has(key))
    if (status.renderer !== "pipeline") {
        if (custom) status.notes.push("Colour controls require ?pipeline. Using the original look.")
        return
    }
    const panel = $("#grade")
    const knobs = gradeFields.map(([, title, low, high, initial], index) => {
        const label = document.createElement("label")
        const slider = document.createElement("input")
        const value = document.createElement("output")
        Object.assign(slider, {type: "range", min: low, max: high, step: "any", value: initial})
        slider.setAttribute("aria-label", title)
        label.append(title, slider, value)
        $("#sliders").append(label)
        const update = () => {
            const next = grade ? [...grade] : gradeFields.map(field => field[4])
            next[index] = Number(Number(slider.value).toFixed(2))
            apply(next)
        }
        slider.addEventListener("input", update)
        return {slider, value, initial}
    })
    function apply(values) {
        if (values && !runtime._gameSetGrade(...values)) return
        if (!values && runtime._gameGradeEnabled()) runtime._gameToggleGrade()
        if (values) {
            grade = values
            $("#grade-error").textContent = ""
        }
        knobs.forEach(({slider, value, initial}, i) => {
            const current = grade ? grade[i] : initial
            slider.value = String(current)
            value.value = String(current)
        })
        syncGrade()
    }
    $("#compare").addEventListener("click", () => {
        runtime._gameToggleGrade()
        syncGrade()
    })
    try {
        apply(parseGrade(params))
    } catch (error) {
        status.notes.push(error.message + ". Using the original look.")
        $("#grade-error").textContent = status.notes.at(-1)
        apply(null)
    }
    panel.hidden = false
}

function syncView(buttons = 0) {
    if (buttons & BUTTONS.grade && grade) syncGrade()
    if (inspectLayers && (buttons & BUTTONS.layers)) {
        status.layers = Boolean(runtime._gameLayers())
        updateHint()
    }
    const scale = runtime._gameRenderScale(), zoom = runtime._gameZoom()
    const viewWidth = runtime._gameViewWidth(), viewHeight = runtime._gameViewHeight()
    const layout = viewWidth !== status.viewWidth || viewHeight !== status.viewHeight ||
        scale !== status.scale || canvasWidth !== canvas.width || canvasHeight !== canvas.height
    // K can change the allocation without changing the displayed view.
    // Leave steady frames and lens-only updates free of extra WASM reads.
    if (viewWidth && status.renderer === "pipeline" && (layout || (buttons & (BUTTONS.keep | BUTTONS.reset)))) {
        status.keepSplit = Boolean(runtime._gameKeepSplit())
        status.splitReady = status.keepSplit && Boolean(runtime._gameSplitReady())
        $("#keep").textContent = !status.keepSplit ? "Keep both camera layouts ready. Uses extra memory"
            : status.splitReady ? "Both layouts ready. Press K to free idle targets"
                : "Requested. The spare layout is unavailable"
    }
    if (!layout && zoom === status.zoom) return
    // The main viewport may be half the canvas. Ask the same code as the desktop title.
    const effectiveScale = layout ? runtime._gameEffectiveScale() : status.effectiveScale
    const cap = effectiveScale === scale ? "" : " (effective " + formatFactor(effectiveScale) + ")"
    Object.assign(status, {scale, effectiveScale, zoom, viewWidth, viewHeight})
    canvasWidth = canvas.width
    canvasHeight = canvas.height
    const lens = zoom > 1.01 ? " · zoom " + formatFactor(zoom) : ""
    $("#render").textContent = viewWidth && viewHeight
        ? "Main " + viewWidth + "×" + viewHeight + " · canvas " + canvasWidth + "×" + canvasHeight
            + " · scale " + formatFactor(scale) + cap + lens
        : ""
}

let last = 0, rateStart = 0, rateFrames = 0, cpu = 0
function frame(now) {
    if (stopped) return
    const interval = last ? Math.max(0, now - last) : 0
    const dt = Math.min(0.1, interval / 1000)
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
    // Read back the accepted modes only on edges that can change them.
    // Per-camera counters stay in the game's HUD.
    if (step.buttons & modeButtons) {
        const frozen = Boolean(runtime._gameFrozen())
        const stats = Boolean(runtime._gameStats())
        if (status.stats !== stats) {
            status.stats = stats
            document.body.classList.toggle("counting", stats)
        }
        if (status.frozen !== frozen) {
            status.frozen = frozen
            updateHint()
        }
    }
    syncView(step.buttons)
    setWon(code === 1)
    if (pace && interval) keepPace(interval)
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

// ?smoke=N plays the same scripted frames as night-shift.exe --smoke N at the current
// canvas size, then publishes the result on window.nightShift. smokeGame fails
// the last frame when a run of 180 or more has not cleared the shift. ?measure
// restarts on tick 191 and repeats the scripted shift from tick 192.
function smoke(total, measuring) {
    const switchScale = params.get("measure") === "switch"
    let index = 0, cpuTotal = 0, won = false
    const width = canvas.width, height = canvas.height
    // Collect only on request, and publish once to avoid traffic during a run.
    const samples = measuring ? new Array(total) : undefined
    const tick = () => {
        if (stopped) return
        const start = performance.now()
        const code = runtime._smokeGame(index, total, width, height, Number(measuring), Number(switchScale))
        const elapsed = performance.now() - start
        cpuTotal += elapsed
        if (code < 0) return fail("Smoke run failed", message(runtime._gameFailure()) || "Unknown failure")
        syncView()
        won = code === 1
        if (samples) samples[index] = [start, elapsed, status.viewWidth, status.viewHeight, Number(won)]
        setWon(won)
        status.frames = ++index
        if (index < total) return requestAnimationFrame(tick)
        showTechniques()
        status.smoke = {frames: total, width, height, won, meanCpuMs: cpuTotal / total}
        status.state = "smoke-done"
        $("#rate").textContent = "Smoke " + total + " frames · " + (cpuTotal / total).toFixed(1) + " ms"
        console.log("Smoke", JSON.stringify(status.smoke))
        if (samples) Object.assign(status.smoke, {samples, layouts: runtime._gameLayoutChanges()})
    }
    requestAnimationFrame(tick)
}

async function boot() {
    const measuring = params.has("measure")
    const smokeFrames = params.has("smoke") ? Number(params.get("smoke") || 120) : measuring ? 912 : 0
    if (params.has("smoke") && !(Number.isInteger(smokeFrames) && smokeFrames >= 1 && smokeFrames <= 100000))
        throw new PlayerError("Invalid smoke count", "Use ?smoke=N with N from 1 to 100000.")
    if (measuring && smokeFrames > 912)
        throw new PlayerError("Invalid measurement length", "Use up to 912 frames with ?measure.")
    const scale = params.has("scale") ? Number(params.get("scale")) : 1 // Empty reads as 0 and text as NaN.
    if (!(scale >= 0.25 && scale <= 2))
        throw new PlayerError("Invalid render scale", "Use ?scale=S with S from 0.25 to 2, for example ?scale=0.75.")
    const pipeline = params.has("pipeline"), probes = !params.has("no-probes"), lens = params.has("lens")
    const shadows = ["hard", "compact", "local"].find(name => params.has(name + "-shadows")), localShadows = Boolean(shadows)
    if (pipeline && params.has("forward"))
        throw new PlayerError("Conflicting renderers", "Choose ?pipeline or ?forward.")
    if (!pipeline && inspectLayers)
        throw new PlayerError("Pipeline required", "Use ?pipeline&layers to inspect camera coverage.")
    if (!pipeline && (!probes || lens || localShadows))
        throw new PlayerError("Pipeline required", "Use ?pipeline&lens, ?pipeline&local-shadows or ?pipeline&no-probes.")
    status.renderer = pipeline ? "pipeline" : "forward"
    status.probes = pipeline && probes
    status.lens = lens
    status.localShadows = localShadows
    status.shadowFilter = shadows === "local" ? "soft" : shadows
    if (params.has("ticket-run") && !smokeFrames)
        throw new PlayerError("Scripted parcel requires a smoke run", "Use ?varnish to play or add &smoke=60.")
    status.varnish = params.has("varnish")
    const reflect = pipeline && !params.has("no-mirror")
    // ?simple keeps the lighter look at full size, to see what a slow device draws.
    if (params.has("simple") && !pipeline)
        throw new PlayerError("Pipeline required", "Use ?pipeline&simple to draw the lighter look.")
    simple = params.has("simple")
    if (params.has("no-mirror") && !pipeline)
        throw new PlayerError("Pipeline required", "Use ?pipeline&no-mirror to reflect the room bake in the floor.")
    const flags = Number(pipeline) | Number(!probes) << 1 | Number(lens) << 2
        | Number(params.has("lines")) << 3 | Number(status.varnish) << 4 | Number(params.has("ticket-run")) << 5
        | Number(inspectLayers) << 6
        | Number(localShadows) << 7 | Number(shadows === "compact") << 8 | Number(shadows === "hard") << 9
        | Number(params.has("no-emitter-filter")) << 10 | Number(!reflect) << 11 | Number(simple) << 12
    status.scale = scale
    const opened = await openDevice()
    limit = Math.min(8192, opened.limit)
    queue = opened.device.queue
    const loaded = await loadRuntime(opened.device)
    if (stopped) return
    // ?scale=1 keeps the full size. Scripted runs always draw at the size of the window.
    if (!smokeFrames && !params.has("scale") && !simple) startPace(opened)
    else if (params.has("scale") || simple) reason = "set in the address"
    fitCanvas()
    window.Module = runtime = loaded // Automated checks read counters from it.
    if (runtime._startGame(canvas.width, canvas.height, scale, flags) < 0)
        throw new PlayerError("The station failed to load", message(runtime._gameFailure()))
    status.emitterFilter = pipeline && Boolean(runtime._gameEmitterFilter())
    if (inspectLayers) {
        status.layers = Boolean(runtime._gameLayers())
        $("#layers").hidden = false
    }
    if (pipeline && params.has("keep-split")) runtime._setKeepSplit(1)
    if (!pipeline) $("#keep").textContent = "Unavailable in forward. Open with ?pipeline"
    syncView()
    status.adapter = message(runtime._gameAdapter())
    status.notes = message(runtime._gameNotes()).split("\n").filter(Boolean)
    if (!pipeline && params.has("keep-split"))
        status.notes.push("Ignoring keep-split in forward. Use ?pipeline&keep-split.")
    setupGrade()
    for (const note of status.notes) console.warn("Night Shift warning. " + note)
    $("#progress").textContent = ""
    updateHint()
    if (smokeFrames) {
        document.body.dataset.state = status.state = "smoke"
        return smoke(smokeFrames, measuring)
    }
    // ?play skips the start panel. Pointer lock still needs a click.
    const focusStart = document.activeElement === $("#retry")
    $("#retry").hidden = true
    document.body.dataset.state = status.state = params.has("play") ? "playing" : "ready"
    if (focusStart && status.state === "ready") $("#start").focus()
    requestAnimationFrame(now => {
        last = rateStart = now
        frame(now)
    })
}

boot().catch(error => {
    if (error instanceof PlayerError) fail(error.title, error.message)
    else fail("Unexpected failure", error?.message || String(error))
})
