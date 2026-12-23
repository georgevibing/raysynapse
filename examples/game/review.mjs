// Night Shift WebGPU player check. Serves a built player on loopback, runs the
// scripted smoke page and then the interactive page in headless Chromium on the
// real GPU. Writes screenshots and report.json to a new folder. See review.md.
import {createReadStream, mkdirSync, realpathSync, statSync, writeFileSync} from "node:fs"
import {createServer} from "node:http"
import {createRequire} from "node:module"
import {dirname, extname, isAbsolute, join, resolve, sep} from "node:path"
import {pipeline} from "node:stream"
import {setTimeout as delay} from "node:timers/promises"
import {parseArgs} from "node:util"
import {BUTTONS, EDGE_KEYS} from "./input.mjs"

const DEFAULT_PLAYER = "out/game-web/player"
const REQUIRED_FILES = ["index.html", "game.mjs", "input.mjs", "station.mjs", "game.js", "game.wasm", "game.data"]
const NARROW = {width: 390, height: 844}
const WIN_FRAMES = 180     // Matches smokeWinFrames in main.cpp. Longer runs must win too.
const SETTLE_FRAMES = 12   // Frames drawn after each input before moving on.
const TIMED_FRAMES = 120   // Interactive frames in the timing sample.
const SMOKE_FRAME_MS = 100 // Extra smoke allowance per frame, a 10 fps floor.
const CLEANUP_MS = 10_000
const MAX_CONSOLE = 40
const SOFTWARE = /swiftshader|llvmpipe|lavapipe|basic render|software/i
const GPU_MESSAGE = /validation error|\[Invalid |device (?:is|was) lost|While (?:encoding|validating|calling) /
// Chromium prints this for every high-performance adapter request on Windows.
const KNOWN_NOTICE = /powerPreference[^.]*ignored/i
// PCI vendor IDs for the vendor names that WebGPU reports.
const VENDOR_IDS = {nvidia: 0x10de, amd: 0x1002, intel: 0x8086}

const LIMITATIONS = [
    "Screenshots are checked for blank output only. Nothing compares them with a reference image",
    "CPU step time includes command submission. It is not GPU time",
    "Control checks prove that each key reached the game and frames kept rendering, not that its effect looks right",
    `The scripted win comes from the game's autopilot at a fixed time step, not from browser keys. Runs under ${WIN_FRAMES} frames do not require it`,
    "The interactive stage checks controls and does not play to a win",
    "Pointer lock, mouse look, touch, audio and other browsers are not covered",
    "The result applies to the recorded adapter, driver and browser version only"
]

const USAGE = `Night Shift WebGPU player check

Usage
  node examples/game/review.mjs [PLAYER_FOLDER] [options]

  PLAYER_FOLDER defaults to ${DEFAULT_PLAYER}

Options
  --out FOLDER       New folder for screenshots and report.json
                     Default out/game-review/<UTC time>
  --smoke N          Scripted frames, 1 to 100000. Default ${WIN_FRAMES}
                     From ${WIN_FRAMES} on the shift must be won
  --pipeline         Require the photometric Pipeline on both routes
  --keep-split       Request both layouts from the first scripted frame with --pipeline
  --smoke-scale S    Scripted render scale, 0.25 to 2. Default 1. Interactive starts at 1
  --size WxH         Browser viewport, 640x360 to 3840x2160. Default 1280x720
  --timeout SECONDS  Limit for each load and each step, 5 to 1800. Default 120
                     The smoke run gets another 0.1 s per frame
  --channel NAME     Playwright browser channel. Default chromium
  --json             Print the report as JSON on stdout, progress on stderr
  --help             Show this text

Environment
  PLAYWRIGHT_PATH    Absolute path to an installed playwright package folder
                     Without it, playwright is resolved from this checkout

Exit status is 0 when every check passed, 1 for a failed check or setup and
2 for invalid arguments.`

class UsageError extends Error {}
class SetupError extends Error {}
class CheckError extends Error {}
class LimitError extends Error {}
// A failure that a page event already added to the report.
class RecordedError extends Error {}

const clip = value => String(value ?? "").replace(/\s+/g, " ").trim().slice(0, 600)
const round = value => Number.isFinite(value) ? Math.round(value * 100) / 100 : null

function check(condition, detail) {
    if (!condition) throw new CheckError(detail)
}

// ---------- options and setup ----------

function wholeNumber(text, name, min, max) {
    const value = /^\d{1,6}$/.test(text) ? Number(text) : NaN
    if (!(value >= min && value <= max))
        throw new UsageError(`Use ${name} with a whole number from ${min} to ${max}. Received ${text || "nothing"}`)
    return value
}

function readOptions(argv) {
    let parsed
    try {
        parsed = parseArgs({args: argv, allowPositionals: true, options: {
            out: {type: "string"}, smoke: {type: "string", default: String(WIN_FRAMES)},
            pipeline: {type: "boolean", default: false}, "keep-split": {type: "boolean", default: false},
            "smoke-scale": {type: "string", default: "1"},
            size: {type: "string", default: "1280x720"}, timeout: {type: "string", default: "120"},
            channel: {type: "string", default: "chromium"}, json: {type: "boolean", default: false},
            help: {type: "boolean", short: "h", default: false}
        }})
    } catch (error) {
        throw new UsageError(error.message)
    }
    const {values, positionals} = parsed
    if (values.help) return {help: true}
    if (values["keep-split"] && !values.pipeline) throw new UsageError("Use --keep-split with --pipeline")
    if (positionals.length > 1) throw new UsageError("Pass one player folder. Received " + positionals.join(" "))
    const size = /^(\d{1,4})x(\d{1,4})$/i.exec(values.size)
    if (!size) throw new UsageError("Use --size WIDTHxHEIGHT, for example 1280x720")
    if (!/^[a-z][a-z-]{0,31}$/.test(values.channel))
        throw new UsageError("Use a Playwright channel such as chromium, chrome or msedge")
    const smokeScale = Number(values["smoke-scale"])
    if (!(smokeScale >= 0.25 && smokeScale <= 2))
        throw new UsageError(`Use --smoke-scale with a number from 0.25 to 2. Received ${values["smoke-scale"] || "nothing"}`)
    if (values.out === "") throw new UsageError("Use --out with a folder name")
    return {
        pipeline: values.pipeline, keepSplit: values["keep-split"],
        player: positionals[0] ?? DEFAULT_PLAYER,
        out: values.out ?? join("out", "game-review", new Date().toISOString().replace(/\D/g, "").slice(0, 17)),
        smokeScale,
        smoke: wholeNumber(values.smoke, "--smoke", 1, 100000),
        viewport: {
            width: wholeNumber(size[1], "--size width", 640, 3840),
            height: wholeNumber(size[2], "--size height", 360, 2160)
        },
        limit: 1000 * wholeNumber(values.timeout, "--timeout", 5, 1800),
        channel: values.channel,
        json: values.json
    }
}

function openPlayer(folder) {
    const isFile = path => {
        try { return statSync(path).isFile() } catch { return false }
    }
    const missing = REQUIRED_FILES.filter(name => !isFile(resolve(folder, name)))
    if (missing.length)
        throw new SetupError(`The player folder ${folder} is missing ${missing.join(", ")}. Build it with make game-web`)
    return realpathSync(resolve(folder))
}

function loadChromium() {
    const require = createRequire(import.meta.url)
    const custom = process.env.PLAYWRIGHT_PATH
    if (custom && !isAbsolute(custom))
        throw new SetupError("PLAYWRIGHT_PATH must be an absolute path to an installed playwright package folder")
    const names = custom ? [custom] : ["playwright", "@playwright/test"]
    for (const name of names) {
        let library
        try {
            library = require(name)
        } catch (error) {
            if (!custom && error.code === "MODULE_NOT_FOUND") continue
            throw new SetupError(`Cannot load Playwright from ${name}. ${error.message}`)
        }
        const chromium = library.chromium ?? library.default?.chromium
        if (chromium) return chromium
        throw new SetupError(`${name} does not export chromium. Point PLAYWRIGHT_PATH at the playwright package folder`)
    }
    throw new SetupError("Playwright is not installed here. Set PLAYWRIGHT_PATH to the absolute path of a playwright package folder")
}

function createFolder(folder) {
    const path = resolve(folder)
    try {
        mkdirSync(dirname(path), {recursive: true})
        mkdirSync(path)
    } catch (error) {
        throw new SetupError(error.code === "EEXIST"
            ? `${folder} already exists. Choose a new --out folder so old evidence is kept`
            : `Cannot create ${folder}. ${error.message}`)
    }
    return path
}

const MIME = {
    ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".mjs": "text/javascript",
    ".wasm": "application/wasm", ".json": "application/json", ".wgsl": "text/plain; charset=utf-8"
}

// Bind to loopback on a free port and serve regular files inside the player
// folder. Resolved paths keep links from escaping it.
async function serve(root) {
    const server = createServer((request, response) => {
        try {
            if (request.method !== "GET" && request.method !== "HEAD") return response.writeHead(405).end()
            let path = decodeURIComponent(new URL(request.url, "http://127.0.0.1").pathname)
            if (path.endsWith("/")) path += "index.html"
            const file = realpathSync(resolve(root, "." + path))
            const stat = statSync(file)
            if (!file.startsWith(root.endsWith(sep) ? root : root + sep) || !stat.isFile())
                return response.writeHead(404).end()
            response.writeHead(200, {
                "Content-Type": MIME[extname(file).toLowerCase()] ?? "application/octet-stream",
                "Content-Length": stat.size, "Cache-Control": "no-store"
            })
            if (request.method === "HEAD") return response.end()
            pipeline(createReadStream(file), response, () => {})
        } catch {
            if (response.headersSent) response.destroy()
            else response.writeHead(404).end()
        }
    })
    await new Promise((ok, fail) => server.once("error", fail).listen(0, "127.0.0.1", ok))
    return {
        origin: "http://127.0.0.1:" + server.address().port,
        close: () => new Promise(done => {
            server.close(done)
            server.closeAllConnections()
        })
    }
}

// Reject when the work exceeds its limit or, if given, when tripped rejects.
function bounded(work, ms, label, tripped) {
    let timer
    const late = new Promise((_, reject) => {
        timer = setTimeout(() => reject(new LimitError(`${label} took longer than ${round(ms / 1000)} s`)), ms)
    })
    return Promise.race(tripped ? [work, late, tripped] : [work, late]).finally(() => clearTimeout(timer))
}

// ---------- functions serialized into the page ----------

// Runs before any page script. Reports adapter details, every WebGPU error,
// device loss and the player's own failure screen.
function instrument() {
    const send = (kind, detail) => {
        try { window.reportPlayer({kind, detail})?.catch?.(() => {}) } catch { /* The page is closing. */ }
    }
    const devices = []
    window.reviewDevices = devices
    new MutationObserver(() => {
        if (document.body?.dataset.state === "failed")
            send("player", window.nightShift?.error || "The player showed its failure screen")
    }).observe(document, {subtree: true, attributes: true, attributeFilter: ["data-state"]})
    if (typeof GPUAdapter === "undefined" || typeof GPUDevice === "undefined") return

    const describe = error => (error?.constructor?.name ?? "GPUError") + " " + (error?.message ?? "without a message")
    const requestDevice = GPUAdapter.prototype.requestDevice
    GPUAdapter.prototype.requestDevice = async function (...args) {
        const info = this.info ?? {}
        send("adapter", {
            vendor: info.vendor ?? "", architecture: info.architecture ?? "", device: info.device ?? "",
            description: info.description ?? "",
            fallback: info.isFallbackAdapter ?? this.isFallbackAdapter ?? null,
            bcTextures: this.features.has("texture-compression-bc")
        })
        const device = await requestDevice.apply(this, args)
        device.addEventListener("uncapturederror", event => send("gpu", describe(event.error)))
        device.lost.then(lost => {
            if (lost.reason !== "destroyed") send("gpu", "Device lost. " + (lost.message || "No reason given"))
        })
        devices.push(device)
        return device
    }
    const popErrorScope = GPUDevice.prototype.popErrorScope
    GPUDevice.prototype.popErrorScope = function () {
        const result = popErrorScope.call(this)
        result.then(error => { if (error) send("gpu", describe(error)) }, () => {})
        return result
    }
}

// Wraps the exported step function that game.mjs calls once per frame. Records
// what the game received, so control checks do not depend on HUD text.
function observeSteps(buttons) {
    const module = window.Module
    const original = module?._stepGame
    if (typeof original !== "function") return false
    const seen = window.reviewSteps = {
        frames: 0, width: 0, height: 0, presses: {}, pressedAt: {}, moving: 0, still: 0,
        cpu: [], intervals: [], last: 0
    }
    for (const name of Object.keys(buttons)) seen.presses[name] = seen.pressedAt[name] = 0
    module._stepGame = function (dt, width, height, forward, right, up, yaw, pitch, pressed) {
        const start = performance.now()
        const code = original.call(module, dt, width, height, forward, right, up, yaw, pitch, pressed)
        if (seen.cpu.length < 100000) {
            seen.cpu.push(performance.now() - start)
            if (seen.last) seen.intervals.push(start - seen.last)
        }
        seen.last = start
        seen.frames++
        seen.width = width
        seen.height = height
        const all = forward > 0 && up > 0 && yaw > 0, none = !forward && !right && !up && !yaw && !pitch
        seen.moving = all ? seen.moving + 1 : 0
        seen.still = none ? seen.still + 1 : 0
        for (const [name, bit] of Object.entries(buttons)) {
            if (!(pressed & bit)) continue
            seen.presses[name]++
            seen.pressedAt[name] = seen.frames
        }
        return code
    }
    return true
}

// Let submitted work finish so late validation errors arrive, then present.
async function flushFrames() {
    await Promise.all((window.reviewDevices ?? []).map(device => device.queue.onSubmittedWorkDone()))
    await new Promise(done => requestAnimationFrame(() => requestAnimationFrame(() => done())))
}

// Decoded in a separate empty page, so no image package is needed.
async function measureImage(base64) {
    const bytes = Uint8Array.from(atob(base64), value => value.charCodeAt(0))
    const bitmap = await createImageBitmap(new Blob([bytes], {type: "image/png"}))
    const {width, height} = bitmap
    const context = new OffscreenCanvas(width, height).getContext("2d", {willReadFrequently: true})
    context.drawImage(bitmap, 0, 0)
    const {data} = context.getImageData(0, 0, width, height)
    const counts = new Map()
    let darkest = 255, brightest = 0
    for (let i = 0; i < data.length; i += 4) {
        const color = data[i] << 16 | data[i + 1] << 8 | data[i + 2]
        counts.set(color, (counts.get(color) ?? 0) + 1)
        const light = Math.max(data[i], data[i + 1], data[i + 2])
        if (light < darkest) darkest = light
        if (light > brightest) brightest = light
    }
    let most = 0
    for (const count of counts.values()) if (count > most) most = count
    const dominant = most / Math.max(1, width * height)
    return {
        width, height, colors: counts.size, dominant: Math.round(dominant * 10000) / 10000, darkest, brightest,
        blank: counts.size < 64 || dominant >= 0.98 || brightest - darkest < 8
    }
}

// ---------- stages ----------

function summarize(samples) {
    const sorted = samples.filter(Number.isFinite).sort((a, b) => a - b)
    if (!sorted.length) return null
    const at = fraction => round(sorted[Math.min(sorted.length - 1, Math.floor(fraction * sorted.length))])
    return {
        samples: sorted.length, mean: round(sorted.reduce((sum, value) => sum + value, 0) / sorted.length),
        median: at(0.5), p95: at(0.95), max: round(sorted.at(-1))
    }
}

// Opens one isolated page, runs the body and records every failure. Page events
// interrupt the body at once, so a GPU error never waits for a timeout.
async function runStage(env, name, query, body) {
    const {browser, judge, origin, options, folder, report, log} = env
    const stage = {name, ok: false, durationMs: 0, adapter: null, images: []}
    report.stages.push(stage)
    log("Running " + name)
    const started = performance.now()
    const failures = []
    let active = true, trip
    const tripped = new Promise((_, reject) => { trip = reject })
    tripped.catch(() => {})
    const record = (kind, detail) => {
        if (!active) return
        const text = clip(detail)
        if (failures.length < 20 && !failures.some(item => item.kind === kind && item.detail === text))
            failures.push({stage: name, kind, detail: text})
        trip(new RecordedError(text))
    }
    const guard = (work, label, ms = options.limit) => bounded(work, ms, label, tripped)

    let context, page
    const shoot = async label => {
        const file = `${name}-${label}.png`
        await page.screenshot({path: join(folder, file), timeout: options.limit})
        return file
    }
    const tools = {
        stage, guard,
        get page() { return page },
        evaluate: (work, argument) => guard(page.evaluate(work, argument), "Page evaluation"),
        wait: (test, argument, label, ms) =>
            guard(page.waitForFunction(test, argument, {timeout: 0}), label, ms),
        async settle() {
            await guard(page.evaluate(flushFrames), "GPU completion")
            await guard(delay(100), "GPU error delivery")
        },
        // Save the page as evidence and judge the canvas alone, without overlays.
        async inspect(label) {
            await tools.settle()
            const file = await guard(shoot(label), "Screenshot")
            const view = await guard(page.screenshot({
                style: "body>:not(#view){visibility:hidden!important}", timeout: options.limit
            }), "Canvas screenshot")
            const image = await guard(judge.evaluate(measureImage, view.toString("base64")), "Image check")
            stage.images.push({label, file, ...image})
            check(!image.blank, `The ${label} frame is blank. ${image.colors} colors with `
                + `${round(100 * image.dominant)} % of pixels in one color. See ${file}`)
        }
    }

    try {
        context = await guard(browser.newContext({viewport: options.viewport, deviceScaleFactor: 1}), "Browser context")
        await context.exposeBinding("reportPlayer", (_, message) => {
            if (message?.kind === "adapter") {
                stage.adapter = message.detail
                const {vendor, architecture, device, description, fallback} = message.detail
                const label = [vendor, architecture, device, description].filter(Boolean).join(" ")
                if (fallback !== false)
                    record("fallback", fallback ? "The browser chose a fallback adapter " + label
                        : "The browser does not report whether the adapter is a fallback")
                else if (SOFTWARE.test(label)) record("fallback", "The browser chose a software adapter " + label)
            } else record(message?.kind ?? "page", message?.detail)
        })
        await context.addInitScript(instrument)
        page = await guard(context.newPage(), "New page")
        page.on("pageerror", error => record("pageerror", error?.message ?? error))
        page.on("crash", () => record("crash", "The browser page crashed"))
        page.on("response", response => {
            if (response.status() >= 400)
                record("request", `${response.status()} for ${new URL(response.url()).pathname}`)
        })
        page.on("requestfailed", request =>
            record("request", `${new URL(request.url()).pathname} failed. ${request.failure()?.errorText ?? ""}`))
        page.on("console", message => {
            const type = message.type(), text = clip(message.text())
            if (type !== "error" && type !== "warning") return
            if (active && report.console.length < MAX_CONSOLE)
                report.console.push({stage: name, type, known: KNOWN_NOTICE.test(text), text})
            if (GPU_MESSAGE.test(text)) record("gpu", text)
        })
        const params = new URLSearchParams(query)
        if (options.pipeline) params.set("pipeline", "1")
        await guard(page.goto(`${origin}/?${params}`, {timeout: 0}), "Page load")
        await body(tools)
        stage.renderer = await guard(page.evaluate(() => window.nightShift.renderer), "Active renderer")
        check(stage.renderer === (options.pipeline ? "pipeline" : "forward"), "Unexpected renderer or fallback")
        await tools.settle()
        check(stage.adapter, "The player never requested a WebGPU device")
    } catch (error) {
        const late = error instanceof LimitError || error?.name === "TimeoutError"
        if (!(error instanceof RecordedError))
            record(late ? "timeout" : error instanceof CheckError ? "check" : "automation", error?.message ?? error)
    }

    if (failures.length && page) {
        await delay(250) // Collect errors that arrive with the first one.
        try {
            stage.page = await bounded(page.evaluate(() => {
                const {state, error, adapter, notes, frames, won, smoke} = window.nightShift ?? {}
                return {state, error, adapter, notes, frames, won, smoke, steps: window.reviewSteps?.frames}
            }), CLEANUP_MS, "Failure state")
        } catch (error) {
            stage.pageError = clip(error.message)
        }
        try {
            stage.failureImage = await bounded(shoot("failure"), CLEANUP_MS, "Failure screenshot")
        } catch (error) {
            stage.failureImageError = clip(error.message)
        }
    }
    active = false
    try {
        if (context) await bounded(context.close(), CLEANUP_MS, "Page cleanup")
    } catch (error) {
        failures.push({stage: name, kind: "cleanup", detail: clip(error.message)})
    }
    stage.device = matchDevice(stage.adapter, report.gpu.devices)
    stage.durationMs = Math.round(performance.now() - started)
    stage.ok = !failures.length
    report.failures.push(...failures)
    log(`${stage.ok ? "Passed" : "Failed"} ${name} in ${round(stage.durationMs / 1000)} s`)
}

const near = (a, b) => Math.abs(a - b) <= 1

// WebGPU names only a vendor and architecture. Find the CDP entry with the
// device name and driver, or null when the vendor does not identify one GPU.
function matchDevice(adapter, devices) {
    const id = VENDOR_IDS[adapter?.vendor?.toLowerCase()]
    const matches = id ? devices.filter(device => device.vendorId === id) : []
    return matches.length === 1 ? matches[0] : null
}

// The player lists content it had to do without. Checked after the screenshots
// so a failed run still has them.
function checkNotes(notes) {
    check(Array.isArray(notes), "window.nightShift.notes is missing. Rebuild the player from this checkout")
    check(!notes.length, "The station loaded with fallbacks. " + notes.join(". "))
}

function scripted({smoke: frames, smokeScale, viewport, limit, keepSplit}) {
    return async ({stage, wait, evaluate, inspect}) => {
        const start = performance.now()
        await wait(() => ["smoke", "smoke-done"].includes(window.nightShift?.state), undefined, "Loading the smoke page")
        stage.loadMs = Math.round(performance.now() - start)
        await wait(() => window.nightShift.state === "smoke-done", undefined, "The smoke run",
            limit + frames * SMOKE_FRAME_MS)
        const status = await evaluate(() => JSON.parse(JSON.stringify(window.nightShift)))
        stage.engineAdapter = status.adapter
        stage.result = status.smoke
        stage.keepSplit = {requested: status.keepSplit, ready: status.splitReady}
        if (keepSplit) check(status.keepSplit, "The scripted run lost the request to keep both layouts")
        if (keepSplit && viewport.width <= 1280 && viewport.height <= 720)
            check(status.splitReady, "The small scripted run did not retain both layouts")
        stage.notes = status.notes
        stage.win = {required: frames >= WIN_FRAMES, smokeWon: status.smoke?.won ?? null, statusWon: status.won ?? null}
        check(status.frames === frames && status.smoke?.frames === frames,
            `The smoke run drew ${status.frames} of ${frames} frames`)
        check(near(status.smoke.width, viewport.width) && near(status.smoke.height, viewport.height),
            `The smoke canvas is ${status.smoke.width}x${status.smoke.height} in a ${viewport.width}x${viewport.height} view`)
        // scripted() in main.cpp toggles split on zero-based frames 90 and 126.
        // Our maximum viewport at 2x fits the target budget including the feed.
        const split = frames > 90 && frames <= 126
        const width = split ? Math.floor(status.smoke.width / 2) : status.smoke.width
        const scale = Math.fround(smokeScale)
        const expectedWidth = Math.round(width * scale)
        const expectedHeight = Math.round(status.smoke.height * scale)
        const {viewWidth, viewHeight} = status
        stage.view = {scale: status.scale, viewWidth, viewHeight}
        check(status.scale === scale && viewWidth === expectedWidth && viewHeight === expectedHeight,
            `Expected a ${expectedWidth}x${expectedHeight} main target at ${smokeScale}x. Got ${JSON.stringify(stage.view)}`)
        check(Number.isFinite(status.smoke.meanCpuMs), "The smoke run reported no CPU time")
        await inspect("final")
        // The player fails such a run itself. Checking both public fields also
        // catches an older build that has no win rule.
        check(!stage.win.required || (stage.win.smokeWon === true && stage.win.statusWon === true),
            `No win after ${frames} frames. smoke.won is ${stage.win.smokeWon} and won is ${stage.win.statusWon}`)
        checkNotes(stage.notes)
    }
}

function interactive({viewport, pipeline}) {
    const codes = Object.fromEntries(Object.entries(EDGE_KEYS).map(([code, name]) => [name, code]))
    return async ({stage, page, guard, wait, evaluate, inspect}) => {
        stage.controls = []
        const start = performance.now()
        await wait(() => window.nightShift?.state === "ready", undefined, "Loading the interactive page")
        stage.loadMs = Math.round(performance.now() - start)
        stage.engineAdapter = await evaluate(() => window.nightShift.adapter)
        check(await evaluate(observeSteps, BUTTONS), "Module._stepGame is missing. The player and this check disagree on the contract")

        await guard(page.click("#start", {timeout: 0}), "Pressing Start shift")
        await wait(() => window.nightShift.state === "playing", undefined, "Starting the shift")
        await evaluate(() => Object.assign(window.reviewSteps, {cpu: [], intervals: [], last: 0}))
        await wait(count => window.reviewSteps.intervals.length >= count, TIMED_FRAMES, "The timing sample")
        const {cpu, intervals} = await evaluate(() => ({
            cpu: window.reviewSteps.cpu, intervals: window.reviewSteps.intervals
        }))
        stage.timings = {cpuStepMs: summarize(cpu), frameIntervalMs: summarize(intervals)}
        await inspect("start")

        const press = async name => {
            const before = await evaluate(key => window.reviewSteps.presses[key], name)
            await guard(page.keyboard.press(codes[name]), "Pressing " + codes[name])
            await wait(([key, count, frames]) => {
                const seen = window.reviewSteps
                return seen.presses[key] > count && seen.frames - seen.pressedAt[key] >= frames
            }, [name, before, SETTLE_FRAMES], `The ${name} key ${codes[name]}`)
            stage.controls.push({name, code: codes[name]})
        }
        // Read the submitted view, not just the input bits. Keep the key
        // in hand while zooming and changing the resolution of both views.
        stage.views = []
        const view = async (label, scale, zoom, split = false) => {
            const state = await evaluate(() => {
                const {scale, zoom, viewWidth, viewHeight} = window.nightShift
                const {width, height} = window.reviewSteps
                return {width, height, scale, zoom, viewWidth, viewHeight}
            })
            stage.views.push({label, ...state})
            const width = split ? Math.floor(state.width / 2) : state.width
            check(state.scale === scale && state.zoom === zoom &&
                state.viewWidth === Math.round(width * scale) && state.viewHeight === Math.round(state.height * scale),
                "Wrong lens or main target at " + label + ". Got " + JSON.stringify(state))
        }
        await view("start", 1, 1)
        await press("interact")
        await press("flashlight")
        await guard(page.keyboard.down("KeyZ"), "Holding zoom")
        await wait(() => window.nightShift.zoom === 2, undefined, "Zoom in")
        stage.controls.push({name: "zoom", code: "KeyZ"})
        await press("scaleLow")
        await view("low", 0.75, 2)
        await inspect("low")
        await press("scaleHigh")
        await view("high", 1.5, 2)
        await inspect("high")
        await press("split")
        await view("highSplit", 1.5, 2, true)
        await guard(page.keyboard.up("KeyZ"), "Releasing zoom")
        await wait(() => window.nightShift.zoom === 1, undefined, "Zoom out")
        await press("scaleNative")
        await view("split", 1, 1, true)
        await inspect("split")
        // Query the completed CPU camera reports. A target that was hidden or
        // a counter switched off must never expose an old value.
        const counters = async () => evaluate(() => ({
            enabled: window.nightShift.stats, frozen: window.nightShift.frozen,
            views: [0, 1, 2].map(view => [0, 1, 2, 3].map(metric => window.Module._gameCounter(view, metric))),
            size: [window.nightShift.viewWidth, window.nightShift.viewHeight, window.reviewSteps.width]
        }))
        await press("stats")
        await press("freeze")
        stage.splitCounts = await counters()
        const {enabled, frozen, views, size} = stage.splitCounts
        check(enabled && frozen && views.every(row => row.every(x => Number.isSafeInteger(x) && x > 0)),
            "Missing split camera counts or paused mode")
        // The Pipeline draws an image larger than the view, 1.5 times per side up to 1080p.
        const larger = [views[0][0] / (size[0] * size[1]), views[2][0] / ((size[2] - size[0]) * size[1])]
        const expected = pipeline ? Math.min(2.25, 5.52e6 / (size[2] * size[1])) : 1
        check(views[1][0] === 320 * 240 && larger.every(x => Math.abs(x / expected - 1) < .01), "Wrong camera target areas")
        await inspect("frozen")
        await press("fly")
        await press("split")
        const single = await counters()
        check(!single.frozen && single.views[2].every(n => n === -1), "Stale split stats on return")
        await press("stats")
        const disabled = await counters()
        check(!disabled.enabled && disabled.views.flat().every(n => n === -1), "Counts survived G")
        await press("scaleLow")
        await press("scaleReset")
        await view("restored", 1, 1)
        // Weather starts off and survives a reset, so switch it off again here.
        await press("weather")
        await inspect("weather")
        await press("weather")

        // Fly forward, up and right, release everything, then return.
        await press("fly")
        const held = ["KeyW", "Space", "ArrowRight"]
        for (const code of held) await guard(page.keyboard.down(code), "Holding " + code)
        await wait(frames => window.reviewSteps.moving >= frames, SETTLE_FRAMES, "Held flight keys")
        for (const code of held) await guard(page.keyboard.up(code), "Releasing " + code)
        await wait(frames => window.reviewSteps.still >= frames, 2, "Released flight keys")
        stage.controls.push({name: "flight", code: held.join(" ")})
        await press("fly")
        await press("portrait")
        await inspect("clerk")
        await press("portrait")
        await press("spawn")
        await press("remove")
        await press("reset")
        await inspect("controls")

        const resize = async (size, tolerance = 0) => {
            await guard(page.setViewportSize(size), "Changing the viewport")
            await wait(({width, height, tolerance}) => {
                const seen = window.reviewSteps
                return Math.abs(seen.width - width) <= tolerance && Math.abs(seen.height - height) <= tolerance
            }, {...size, tolerance}, `Resizing to ${size.width}x${size.height}`)
            const from = await evaluate(() => window.reviewSteps.frames)
            await wait(([first, frames]) => window.reviewSteps.frames - first >= frames,
                [from, SETTLE_FRAMES], "Drawing after the resize")
        }
        if (pipeline) {
            // Both layouts fit at 1×. Check the real target sizes, including
            // the extra pixel in the right camera after an odd resize.
            stage.targets = []
            const targets = async (label, keep, split) => {
                const sample = await evaluate(() => ({
                    requested: window.nightShift.keepSplit, ready: window.nightShift.splitReady,
                    bytes: [0, 1, 2].map(i => window.Module._gameTargetBytes(i)),
                    layouts: window.Module._gameLayoutChanges()
                }))
                const {enabled, size: [main, h, w], views} = await counters()
                stage.targets.push({label, width: w, height: h, ...sample})
                // An image has 1.5 times the view's width and height at these sizes. The base images
                // take 40 bytes per pixel. Reflections, the mirror and the smoothing history add up
                // to 140 more, as far as they fit.
                const image = 2.25 * w * h, [used, spare, total] = sample.bytes
                const plausible = (bytes, pixels) => bytes >= 40 * pixels && bytes <= 190 * pixels
                check(sample.layouts > 0 && sample.requested === keep && sample.ready === keep &&
                    plausible(used, image + 320 * 240) && (keep ? plausible(spare, image) : spare === 0) &&
                    total === used + spare,
                    "Wrong layout or target bytes at " + label + ". Got " + JSON.stringify(sample))
                const area = (seen, width) => Math.abs(seen / (2.25 * width * h) - 1) < .01
                check(enabled && main === (split ? Math.floor(w / 2) : w) && area(views[0][0], main) &&
                    views[1][0] === 320 * 240 && (split ? area(views[2][0], w - main) : views[2][0] === -1),
                    "Wrong active camera areas at " + label)
                return sample.layouts
            }
            await resize({width: 1280, height: 720})
            const initial = await evaluate(() => window.nightShift.keepSplit)
            await press("stats")
            if (!initial) await press("keep")
            const layouts = await targets("ready", true, false)
            await press("split")
            check(await targets("switch", true, true) === layouts, "Opening a retained split rebuilt the layout")
            await inspect("kept")
            await press("keep")
            await targets("released", false, true)
            await resize({width: 1279, height: 719})
            await targets("odd", false, true)
            await press("keep")
            const odd = await targets("recovered", true, true)
            await press("split")
            check(await targets("return", true, false) === odd, "Returning to the main view rebuilt the layout")
            if (!initial) await press("keep")
            await press("stats")
        } else {
            await press("keep")
            check(await evaluate(() => !window.nightShift.keepSplit && !window.nightShift.splitReady &&
                [0, 1, 2].every(i => window.Module._gameTargetBytes(i) === -1)), "Forward reported Pipeline targets")
        }
        if (pipeline) {
            check(await evaluate(() => !window.nightShift.gradeEnabled && !window.Module._gameGradeEnabled()),
                "A fresh shift should start with the authored look")
            await guard(page.keyboard.press("KeyH"), "Opening Controls to grade")
            await guard(page.locator("#sliders input").first().fill("-0.5"), "Setting exposure")
            await wait(() => window.nightShift.gradeEnabled && window.Module._gameGradeEnabled() &&
                new URL(document.querySelector("#share").href).searchParams.get("exposure") === "-0.5",
                undefined, "Exposure edit and share link")
            await guard(page.keyboard.press("KeyH"), "Closing Controls")
            await wait(() => document.activeElement === document.querySelector("#view"), undefined, "Canvas focus")
            await inspect("graded")
            for (const enabled of [false, true, false]) {
                await press("grade")
                check(await evaluate(active => window.nightShift.gradeEnabled === active &&
                    Boolean(window.Module._gameGradeEnabled()) === active, enabled), "J did not switch the grade")
            }
        }
        stage.resizes = []
        for (const [label, size] of [["narrow", NARROW], ["restored", viewport]]) {
            await resize(size, 1)
            await view(label, 1, 1)
            stage.resizes.push({label, ...size})
            await inspect(label)
        }
        const status = await evaluate(() => ({
            state: window.nightShift.state, won: window.nightShift.won, frames: window.nightShift.frames,
            notes: window.nightShift.notes
        }))
        const {notes, ...result} = status
        stage.result = result
        stage.notes = notes
        check(status.state === "playing", "The player left the playing state and is now " + status.state)
        checkNotes(notes)
    }
}

// Run after timing on a separate page. Expected network and player errors
// here must never weaken the ordinary stages' console and response checks.
async function checkReload({browser, origin, folder, options, report, log}) {
    log("Checking recovery after a missing game.data")
    const result = report.recovery = {ok: false, requests: 0}
    const page = await bounded(browser.newPage({viewport: options.viewport}), options.limit, "Recovery page")
    try {
        page.setDefaultTimeout(options.limit)
        const errors = []
        page.on("pageerror", error => errors.push(error.message))
        page.on("request", request => {
            if (request.url() === origin + "/game.data") ++result.requests
        })
        await page.route(origin + "/game.data", route => route.fulfill({status: 404}), {times: 1})
        await page.goto(origin + (options.pipeline ? "/?pipeline" : "/"))
        await page.waitForFunction(() => window.nightShift?.state === "failed")
        result.error = await page.evaluate(() => window.nightShift.error)
        check(/game\.data.*404/.test(result.error), "Wrong package error. " + result.error)
        const reload = page.locator("#failure #reload")
        check(await reload.isVisible(), "The missing station needs a visible Reload button")
        result.image = "missing-game-data.png"
        await page.screenshot({path: join(folder, result.image)})
        await Promise.all([page.waitForEvent("domcontentloaded"), reload.click()])
        await page.waitForFunction(() => window.nightShift?.state === "failed" ||
            (window.nightShift?.state === "ready" && window.nightShift.frames > 0))
        const player = await page.evaluate(() => window.nightShift)
        check(player.state === "ready", "Station reload failed. " + player.error)
        check(result.requests === 2, "Expected exactly one package request per launch, saw " + result.requests)
        check(!errors.length, "Uncaught errors during reload. " + errors.join(". "))
        result.ok = true
    } finally {
        await bounded(page.close(), CLEANUP_MS, "Recovery page cleanup")
    }
}

// Keep network and WebGPU work real. Advance only the page clock, on a fresh
// page after the timed stages. A slow response must still be allowed to finish.
async function checkSlowStart({browser, origin, folder, options, report, log}, file, reload) {
    log("Checking slow " + file + (reload ? " with keyboard reload" : " with late completion"))
    const result = {file, reload, ok: false, requests: 0}
    report.slowStart ??= []
    report.slowStart.push(result)
    const page = await bounded(browser.newPage({viewport: options.viewport}), options.limit, "Slow start")
    const held = Promise.withResolvers()
    try {
        page.setDefaultTimeout(options.limit)
        const errors = []
        page.on("pageerror", error => errors.push(error.message))
        page.on("request", request => {
            if (request.url() === origin + "/game.data") ++result.requests
        })
        await page.clock.install()
        const url = origin + "/" + file
        await page.route(url, async route => {
            await held.promise
            // A reload can cancel the old navigation before release.
            await route.continue().catch(() => {})
        }, {times: 1})
        await Promise.all([
            page.waitForRequest(url),
            page.goto(origin + (options.pipeline ? "/?pipeline" : "/"), {waitUntil: "domcontentloaded"})
        ])
        const retry = page.locator("#retry")
        check(!await retry.isVisible(), "Unexpected early retry for " + file)
        await page.clock.fastForward(31_000)
        await retry.waitFor({state: "visible"})
        result.image = "slow-" + file + ".png"
        if (reload) await page.setViewportSize({width: 390, height: 360})
        for (let i = 0; i < 5 && !await retry.evaluate(el => el === document.activeElement); ++i)
            await page.keyboard.press("Tab")
        check(await retry.evaluate(el => el === document.activeElement), "Retry must be keyboard accessible")
        await page.screenshot({path: join(folder, result.image)})
        if (reload) {
            const panel = await page.locator("#intro .panel").boundingBox()
            const help = await page.locator("#help summary").boundingBox()
            check(panel && help && panel.y + panel.height <= help.y, "Controls overlap the narrow retry panel")
        }
        if (reload)
            await Promise.all([page.waitForEvent("domcontentloaded"), page.keyboard.press("Enter")])
        held.resolve()
        await page.waitForFunction(() => window.nightShift?.state === "failed" ||
            (window.nightShift?.state === "ready" && window.nightShift.frames > 0))
        const player = await page.evaluate(() => window.nightShift)
        check(player.state === "ready", file + " did not recover. " + player.error)
        check(!await retry.isVisible() && await page.locator("#start").isVisible(), "Wrong controls after recovery")
        if (!reload) check(await page.evaluate(() => document.activeElement?.id === "start"), "Lost retry focus")
        check(result.requests === (reload ? 2 : 1), "Unexpected station requests after slow " + file)
        check(!errors.length, "Uncaught errors during slow start. " + errors.join(". "))
        result.ok = true
    } finally {
        held.resolve()
        await bounded(page.close(), CLEANUP_MS, "Slow start cleanup")
    }
}

async function review(chromium, root, folder, options, report, log) {
    const server = await serve(root)
    let browser
    try {
        browser = await chromium.launch({
            channel: options.channel, headless: true, timeout: options.limit,
            args: [
                "--enable-unsafe-webgpu", "--force-high-performance-gpu", "--disable-background-timer-throttling",
                "--disable-renderer-backgrounding", "--disable-backgrounding-occluded-windows",
                ...(process.platform === "win32" ? ["--use-angle=d3d11"] : [])
            ]
        })
        report.browser = {channel: options.channel, version: browser.version()}
        const cdp = await bounded(browser.newBrowserCDPSession(), options.limit, "CDP session")
        const {gpu} = await bounded(cdp.send("SystemInfo.getInfo"), options.limit, "CDP GPU info")
        await bounded(cdp.detach(), options.limit, "CDP detach")
        // Device entries stay as the browser sent them. The player's own adapter
        // string has no device name or driver version.
        const {glVendor = null, glRenderer = null, glVersion = null} = gpu.auxAttributes ?? {}
        report.gpu = {
            devices: gpu.devices ?? [], glVendor, glRenderer, glVersion,
            webgpu: gpu.featureStatus?.webgpu ?? null
        }
        const judge = await bounded(browser.newPage(), options.limit, "Image page")
        const env = {browser, judge, origin: server.origin, options, folder, report, log}
        const query = new URLSearchParams({smoke: options.smoke, scale: options.smokeScale})
        if (options.keepSplit) query.set("keep-split", "1")
        await runStage(env, "scripted", query.toString(), scripted(options))
        // ?drag keeps pointer lock out of a run that has no visible window.
        await runStage(env, "interactive", "drag", interactive(options))
        try {
            await checkReload(env)
            await checkSlowStart(env, "game.js", false)
            await checkSlowStart(env, "game.wasm", true)
        } catch (error) {
            report.failures.push({stage: "recovery", kind: "check", detail: clip(error.message)})
        }
    } finally {
        try {
            if (browser) await bounded(browser.close(), CLEANUP_MS, "Browser cleanup")
        } catch (error) {
            report.failures.push({stage: "cleanup", kind: "cleanup", detail: clip(error.message)})
        } finally {
            await server.close()
        }
    }
}

// ---------- report ----------

function describeDevice({deviceString, vendorString, vendorId, deviceId, driverVendor, driverVersion}) {
    const hex = value => "0x" + Number(value ?? 0).toString(16).padStart(4, "0")
    const driver = [driverVendor, driverVersion].filter(Boolean).join(" ")
    return `${deviceString || vendorString || "Unnamed device"} (${hex(vendorId)} ${hex(deviceId)}), `
        + (driver ? "driver " + driver : "driver not reported")
}

function describeWin({required, smokeWon, statusWon}) {
    const won = smokeWon === true && statusWon === true
    if (required) return won ? "Shift won as required" : "Shift not won, but a win is required"
    return `Shift ${won ? "won" : "not won"}. Runs under ${WIN_FRAMES} frames do not require it`
}

function formatReport(report, shown) {
    const lines = ["", report.ok ? "PASS Night Shift WebGPU player" : "FAIL Night Shift WebGPU player"]
    if (report.browser) lines.push(`Browser    ${report.browser.channel} ${report.browser.version}`)
    for (const device of report.gpu?.devices ?? []) lines.push("CDP GPU    " + describeDevice(device))
    if (report.gpu && !report.gpu.devices.length) lines.push("CDP GPU    The browser listed no devices")
    for (const stage of report.stages) {
        const adapter = stage.adapter
            ? [stage.adapter.vendor, stage.adapter.architecture, stage.adapter.description].filter(Boolean).join(" ") || "unnamed"
            : "none"
        lines.push("", `${stage.ok ? "pass" : "fail"} ${stage.name} in ${round(stage.durationMs / 1000)} s on WebGPU adapter ${adapter}`)
        if (stage.name === "scripted" && stage.result)
            lines.push(`  ${stage.result.frames} frames at ${stage.result.width}x${stage.result.height}, mean CPU step ${round(stage.result.meanCpuMs)} ms`)
        if (stage.win) lines.push("  " + describeWin(stage.win))
        if (stage.timings?.cpuStepMs && stage.timings.frameIntervalMs)
            lines.push(`  CPU step median ${stage.timings.cpuStepMs.median} ms, p95 ${stage.timings.cpuStepMs.p95} ms`,
                `  Frame interval median ${stage.timings.frameIntervalMs.median} ms, p95 ${stage.timings.frameIntervalMs.p95} ms`)
        if (stage.controls?.length) lines.push("  Controls " + stage.controls.map(item => item.name).join(", "))
        for (const image of stage.images) lines.push(`  ${image.file} ${image.blank ? "blank" : image.colors + " colors"}`)
        if (stage.failureImage) lines.push("  " + stage.failureImage)
        if (stage.failureImageError) lines.push("  No failure screenshot. " + stage.failureImageError)
    }
    if (report.recovery)
        lines.push(`${report.recovery.ok ? "pass" : "fail"} game.data 404 and Reload (${report.recovery.requests} requests)`)
    for (const slow of report.slowStart ?? [])
        lines.push(`${slow.ok ? "pass" : "fail"} slow ${slow.file} and ${slow.reload ? "keyboard reload" : "late completion"}`)
    if (report.failures.length)
        lines.push("", "Failures", ...report.failures.map(item => `  ${item.stage} ${item.kind}. ${item.detail}`))
    const unexpected = report.console.filter(item => !item.known)
    if (unexpected.length)
        lines.push("", "Browser warnings and errors", ...unexpected.map(item => `  ${item.stage} ${item.type}. ${item.text}`))
    lines.push("", "Limitations", ...LIMITATIONS.map(text => "  " + text))
    if (shown) lines.push("", "Report " + shown)
    return lines.join("\n")
}

async function main(argv) {
    let options
    try {
        options = readOptions(argv)
    } catch (error) {
        if (!(error instanceof UsageError)) throw error
        if (argv.includes("--json"))
            console.log(JSON.stringify({ok: false, failures: [{stage: "arguments", kind: "usage", detail: error.message}]}, null, 2))
        else console.error(error.message + "\nRun node examples/game/review.mjs --help for options.")
        return 2
    }
    if (options.help) {
        console.log(USAGE)
        return 0
    }
    const log = options.json ? text => console.error(text) : text => console.log(text)
    const started = performance.now()
    const report = {
        version: 2, ok: false, startedAt: new Date().toISOString(), durationMs: 0,
        player: options.player, smokeFrames: options.smoke, smokeScale: options.smokeScale,
        viewport: options.viewport, limitMs: options.limit,
        platform: process.platform, node: process.versions.node, browser: null, gpu: null,
        stages: [], failures: [], console: [], limitations: LIMITATIONS
    }
    let folder
    try {
        const root = openPlayer(options.player)
        const chromium = loadChromium()
        folder = createFolder(options.out)
        await review(chromium, root, folder, options, report, log)
    } catch (error) {
        const kind = error instanceof LimitError ? "timeout" : error instanceof SetupError ? "setup" : "automation"
        report.failures.push({stage: "setup", kind, detail: clip(error?.message ?? error)})
    }
    report.durationMs = Math.round(performance.now() - started)
    report.ok = !report.failures.length && report.stages.length === 2 && report.stages.every(stage => stage.ok)
    let shown = ""
    if (folder) {
        try {
            writeFileSync(join(folder, "report.json"), JSON.stringify(report, null, 2) + "\n", {flag: "wx"})
            shown = join(options.out, "report.json")
        } catch (error) {
            report.ok = false
            report.failures.push({stage: "report", kind: "write", detail: clip(error.message)})
        }
    }
    console.log(options.json ? JSON.stringify(report, null, 2) : formatReport(report, shown))
    return report.ok ? 0 : 1
}

let code = 1
try {
    code = await main(process.argv.slice(2))
} catch (error) {
    console.error(error)
}
process.exitCode = code
// A wedged browser must not keep the command alive after the report.
setTimeout(() => process.exit(code), 2000).unref()
