// SPDX-License-Identifier: MIT
// Node 24, no third-party dependency for the native player.
import {strict as assert} from "node:assert"
import {execFileSync, spawnSync} from "node:child_process"
import {createHash} from "node:crypto"
import {createReadStream, existsSync, mkdirSync, readFileSync, readdirSync, writeFileSync} from "node:fs"
import {cpus, platform, release} from "node:os"
import {dirname, join, resolve} from "node:path"
import {parseArgs} from "node:util"
import {gradeFields, parseGrade} from "../input.mjs"
import {warmup, duration, prefix, budgetMs, nativeSamples, summarize} from "./metrics.mjs"
import {browserRun} from "./webgpu.mjs"

const usage = `Night Shift 1080p hardware comparison

node examples/game/measure/run.mjs --adapter "RTX 4090" [options]

  --adapter TEXT      Required substring of the hardware adapter's name
  --keep-split        Require both layouts ready in --renderer pipeline trials
  --layers            Inspect camera coverage with --renderer pipeline
  --local-shadows     Cast spotlight shadows in --renderer pipeline trials
  --compact-shadows   The same with the cheaper soft filter
  --hard-shadows      The same with the cheapest, sharp filter
  --no-emitter-filter Compare the original signal lamp with --renderer pipeline
  --switch-scale      Switch to 0.75 with V, return at 1. Default stays at 1
  --ticket FINISH     Inspect a parcel on the scripted route. Choose matte or gloss
  --limit-50mbps      Simulate a 50 Mbit/s download with --backend web
  --low-power         Prefer the low-power adapter. Still require --adapter to match
  --backend NAME      native, web, both (default)
  --mode NAME         check (default), time, probe
  --renderer NAME     forward, pipeline, both (default)
                      Native probes support pipeline only
  --exposure EV       Pipeline only. -4 to 4 stops
  --temperature T     Pipeline only. -1 to 1
  --contrast C        Pipeline only. 0.5 to 1.8
  --saturation S      Pipeline only. 0 to 2
  --runs N            1 to 6 trials per renderer, alternating order. Default 1
  --native FOLDER     Default out/game/player
  --web FOLDER        Default out/game-web/player
  --channel NAME      Playwright channel. Default chromium
  --out FOLDER        New folder. Default out/game-measure/<UTC stamp>
  --timeout SECONDS   30 to 1800 per player. Default 180
  --strict            Exit 3 on measured budget misses
  --json              Write the summary as JSON on stdout
  --help              Show this text

Use check before timing. A check saves an untimed split image for each
renderer. Timing excludes readback. A probe measures GPU passes separately.
See examples/game/measure/README.md for scope and measurement limits.`

const string = {type: "string"}, flag = {type: "boolean"}
export function parse(args = process.argv.slice(2)) {
    const fields = Object.fromEntries(gradeFields.map(([key]) => [key, {...string, multiple: true}]))
    // parseArgs treats a separate negative number as another flag.
    const tokens = []
    for (let i = 0; i < args.length; i++) {
        const key = args[i]
        if (key.startsWith("--") && Object.hasOwn(fields, key.slice(2)) && /^-[.\d]/.test(args[i + 1]))
            tokens.push(key + "=" + args[++i])
        else tokens.push(key)
    }
    const {values: v} = parseArgs({args: tokens, options: {
        ...fields,
        help: {...flag, short: "h"}, json: flag, strict: flag, "low-power": flag, "switch-scale": flag, "keep-split": flag, "local-shadows": flag, "compact-shadows": flag, "hard-shadows": flag, "limit-50mbps": flag,
        adapter: string, backend: string, mode: string, renderer: string, runs: string, ticket: {...string, multiple: true},
        native: string, web: string, channel: string, out: string, timeout: string, layers: flag, "no-emitter-filter": flag
    }})
    if (v.help) return
    assert(v.adapter?.trim(), "Use --adapter with a hardware adapter name, e.g. --adapter 4090")
    const backend = v.backend ?? "both", mode = v.mode ?? "check", renderer = v.renderer ?? "both"
    assert(["both", "native", "web"].includes(backend), "Use --backend native, web or both")
    if (v["limit-50mbps"]) assert.equal(backend, "web", "Use --limit-50mbps with --backend web")
    assert(["check", "time", "probe"].includes(mode), "Use --mode check, time or probe")
    assert(["both", "pipeline", "forward"].includes(renderer), "Use --renderer forward, pipeline or both")
    const ticket = v.ticket?.[0]
    if (v.ticket) assert(v.ticket.length === 1 && ["matte", "gloss"].includes(ticket), "Use --ticket matte or gloss once")
    const params = new URLSearchParams()
    for (const key of Object.keys(fields)) for (const value of v[key] ?? []) params.append(key, value)
    const values = parseGrade(params)
    if (values) assert.equal(renderer, "pipeline", "Use grade controls with --renderer pipeline")
    const grade = values ? Object.fromEntries(gradeFields.map(([key], i) => [key, values[i] || 0])) : undefined
    if (v["keep-split"]) assert.equal(renderer, "pipeline", "Use --keep-split with --renderer pipeline")
    if (v.layers) assert.equal(renderer, "pipeline", "Use --layers with --renderer pipeline")
    const filters = ["local", "compact", "hard"].filter(name => v[name + "-shadows"])
    assert(filters.length < 2, "Choose one of --local-shadows, --compact-shadows and --hard-shadows")
    if (filters.length) assert.equal(renderer, "pipeline", "Use shadow options with --renderer pipeline")
    if (v["no-emitter-filter"]) assert.equal(renderer, "pipeline", "Use --no-emitter-filter with --renderer pipeline")
    if (backend !== "web" && mode === "probe" && renderer === "forward")
        throw Error("Forward GPU probes require --backend web")
    assert(/^[1-6]$/.test(v.runs ?? "1"), "Use --runs 1 to 6")
    assert(/^\d{2,4}$/.test(v.timeout ?? "180") && !(Number(v.timeout) < 30 || Number(v.timeout) > 1800),
        "Use --timeout 30 to 1800")
    assert(v.out !== "" && v.native !== "" && v.web !== "", "Supply nonempty folder names")
    const channel = v.channel ?? "chromium"
    assert(/^[a-z][a-z-]{0,31}$/.test(channel), "Use a Playwright channel such as chromium")
    const out = resolve(v.out ?? join("out", "game-measure", new Date().toISOString().replaceAll(":", "-")))
    return {
        backend, renderer, mode, grade, ticket, channel, out, timeout: Number(v.timeout ?? 180) * 1000, runs: Number(v.runs ?? 1),
        native: resolve(v.native ?? "out/game/player"), web: resolve(v.web ?? "out/game-web/player"),
        limit50: Boolean(v["limit-50mbps"]), keepSplit: Boolean(v["keep-split"]), localShadows: filters[0], layers: v.layers,
        noEmitterFilter: v["no-emitter-filter"],
        switchScale: Boolean(v["switch-scale"]), lowPower: Boolean(v["low-power"]), adapter: v.adapter.trim(), json: v.json, strict: v.strict
    }
}

// Players built before December 2026 are called game.exe. They stay usable as a baseline.
export function nativeProgram(root) {
    return existsSync(join(root, "night-shift.exe")) ? "night-shift.exe" : "game.exe"
}

async function inventory(root, native) {
    // Limit the server to known staged content. Fingerprint again after the
    // batch to catch a player rebuilt in place during comparison.
    const files = {}
    async function add(name) {
        const hash = createHash("sha256")
        let bytes = 0
        for await (const chunk of createReadStream(join(root, name))) { hash.update(chunk); bytes += chunk.length }
        assert(bytes > 0, "Empty player file " + name)
        files[name] = {bytes, sha256: hash.digest("hex")}
    }
    const names = native ? [nativeProgram(root), "night-line.pack"] :
        ["index.html", "game.mjs", "input.mjs", "station.mjs", "game.js", "game.wasm", "game.data"]
    for (const name of names) await add(name)
    if (native) {
        for (const name of readdirSync(root).filter(n => n.toLowerCase().endsWith(".dll"))) await add(name)
        for (const item of readdirSync(join(root, "shaders"), {withFileTypes: true, recursive: true}))
            if (item.isFile()) await add(join(item.parentPath.slice(root.length + 1), item.name))
    }
    return files
}

export function nativeArgs({renderer, count, mode, png, lowPower, switchScale, keepSplit, localShadows, grade, ticket, layers, noEmitterFilter}) {
    const args = ["--" + renderer, "--size", "1920x1080", "--no-vsync", "--scale", "1",
        switchScale ? "--measure-switch" : "--measure", "--smoke", String(count)]
    if (keepSplit) args.push("--keep-split")
    if (localShadows) args.push("--" + localShadows + "-shadows")
    if (lowPower) args.push("--low-power")
    if (png) args.push("--capture", png)
    if (mode === "probe") args.push("--gpu-probe")
    if (grade) for (const [key, value] of Object.entries(grade)) args.push("--" + key, String(value))
    if (ticket) args.push("--ticket-run")
    if (ticket === "gloss") args.push("--varnish")
    if (layers) args.push("--layers")
    if (noEmitterFilter) args.push("--no-emitter-filter")
    return args
}

export function nativeEmitterFilter(stdout) {
    const records = stdout.match(/^EmitterFilter .*$/gm)
    if (!records) return undefined // Older baseline.
    assert(records.length === 1 && /^EmitterFilter [01]$/.test(records[0]), "Invalid EmitterFilter report")
    return records[0] === "EmitterFilter 1"
}

export function nativeLayers(stdout) {
    const records = stdout.match(/^Layers .*$/gm)
    return records?.length === 1 && records[0] === "Layers 1"
}

function nativeRun(root, options) {
    const {renderer, timeout, adapter, grade} = options
    const args = nativeArgs(options)
    const {status, stdout, stderr, error} = spawnSync(join(root, nativeProgram(root)), args, {
        encoding: "utf8", windowsHide: true, timeout, maxBuffer: 2 ** 22
    })
    if (error) throw error
    if (status !== 0) throw Error(stderr.trim() || "Native player exited with code " + status)
    const name = /^Adapter (.+)$/m.exec(stdout)?.[1]?.trim()
    const active = /^Renderer (.+)$/m.exec(stdout)?.[1]?.trim()
    assert(name && name.toLowerCase().includes(adapter.toLowerCase()) &&
        !/basic render|software|\bwarp\b/i.test(name), "Expected hardware " + adapter + ", saw " + name)
    assert.equal(active, renderer, "Unexpected native renderer")
    const layouts = /^Layouts (\d+)$/m.exec(stdout)
    const kept = /^KeepSplit ([01]) ([01]) (-?\d+) (-?\d+) (-?\d+)$/m.exec(stdout)
    const targets = kept && {requested: kept[1] === "1", ready: kept[2] === "1", bytes: kept.slice(3).map(Number)}
    const shadowPages = options.localShadows ? Number(/^LocalShadows (\d+)$/m.exec(stdout)?.[1] ?? 0) : undefined
    const gradeEnabled = grade ? /^GradeEnabled 1$/m.test(stdout) : undefined
    const ticketSurface = options.ticket ? /^TicketSurface (matte|gloss)$/m.exec(stdout)?.[1] ?? null : undefined
    const layersEnabled = options.layers ? nativeLayers(stdout) : undefined
    return {card: {name}, targets, shadowPages, gradeEnabled, ticketSurface, layersEnabled, layouts: layouts ? Number(layouts[1]) : null,
        emitterFilter: renderer === "pipeline" ? nativeEmitterFilter(stdout) : undefined,
        samples: nativeSamples(stdout), notes: stderr.split(/\r?\n/).filter(Boolean)}
}

function printSummary(trial) {
    const {id, summary, startupBodyBytes} = trial
    const {windows, startupSubmitMs: start, misses} = summary
    if (!windows) return id + "  " + trial.capture + "  " + trial.card.name
    const metrics = Object.entries(windows.all).filter(([, m]) => m?.p95 != null)
    const timings = metrics.map(([label, m]) => label + " " + m.p95.toFixed(2) + "/" + m.p99.toFixed(2))
    const bytes = startupBodyBytes ? " · " + startupBodyBytes + " B" : ""
    return id + "  " + trial.card.name + "  first submit " + start.toFixed(1) + " ms" + bytes +
        "\n  p95/p99 ms   " + timings.join("   ") + (misses.length ? "\n  misses   " + misses.join(", ") : "")
}

function revision() {
    try {
        const git = (...args) => execFileSync("git", args, {encoding: "utf8", windowsHide: true, stdio: "pipe"}).trim()
        return {head: git("rev-parse", "HEAD"), dirty: !!git("status", "--porcelain")}
    } catch { return null }
}

async function run(options) {
    const {out, mode, runs, renderer, backend, json} = options
    const count = mode === "check" ? prefix : warmup + duration
    const report = {
        status: "running", started: new Date().toISOString(), revision: revision(),
        host: {platform: platform(), release: release(), cpu: cpus()[0]?.model, node: process.version},
        settings: {mode, runs, renderer, backend, grade: options.grade, ticket: options.ticket, layers: options.layers,
            noEmitterFilter: options.noEmitterFilter,
            downloadMbit: options.limit50 ? 50 : null,
            keepSplit: options.keepSplit, localShadows: options.localShadows, switchScale: options.switchScale, lowPower: options.lowPower, adapter: options.adapter, channel: options.channel,
            resolution: [1920, 1080], renderScale: 1, smokeFrames: count, warmup, fixedStepSeconds: 1/60, budgetMs},
        players: {}, trials: []
    }
    mkdirSync(dirname(out), {recursive: true})
    mkdirSync(out)
    const save = () => writeFileSync(join(out, "report.json"), JSON.stringify(report, null, 2) + "\n")
    save()
    try {
        for (const api of backend === "both" ? ["native", "web"] : [backend]) {
            const native = api === "native", root = options[api]
            const files = report.players[api] = await inventory(root, native)
            const paths = renderer !== "both" ? [renderer] :
                native && mode === "probe" ? ["pipeline"] : ["forward", "pipeline"]
            for (let trial = 1; trial <= runs; trial++) {
                const controls = new Set()
                for (const path of trial % 2 ? paths : paths.toReversed()) {
                    const id = [api, path, trial].join("-")
                    const capture = mode === "check" ? id + ".png" : null
                    const png = capture ? join(out, capture) : null
                    const args = {...options, count, renderer: path, png}
                    report.active = id
                    save()
                    const raw = native ? nativeRun(root, args) : await browserRun(root, files, args)
                    writeFileSync(join(out, id + ".json"), JSON.stringify(raw) + "\n")
                    if (options.grade) assert.equal(raw.gradeEnabled, true, "Grade inactive or unreported for " + id)
                    if (options.layers) assert.equal(raw.layersEnabled, true, "Layers inactive or unreported for " + id)
                    if (options.localShadows) assert(raw.shadowPages > 0, "Local shadows inactive or unreported for " + id)
                    if (options.noEmitterFilter || raw.emitterFilter !== undefined)
                        assert.equal(raw.emitterFilter, !options.noEmitterFilter, "Signal filter setting mismatch for " + id)
                    if (options.ticket) assert.equal(raw.ticketSurface, options.ticket,
                        id + " requested " + options.ticket + " ticket, saw " + (raw.ticketSurface ?? "no ticket surface"))
                    if (options.keepSplit) {
                        const t = raw.targets
                        assert(t?.requested && t.ready && t.bytes[0] > 0 && t.bytes[1] > 0 &&
                            t.bytes[0] + t.bytes[1] === t.bytes[2], "Missing active and spare targets for " + id)
                        assert.equal(raw.layouts, options.switchScale ? 2 : 1, "Unexpected target rebuild for " + id)
                    }
                    const summary = summarize(raw.samples, mode, options.switchScale)
                    const item = {id, api, renderer: path, trial, card: raw.card, browser: raw.browser, gradeEnabled: raw.gradeEnabled,
                        ticketSurface: raw.ticketSurface, layersEnabled: raw.layersEnabled, targets: raw.targets, layouts: raw.layouts, shadowPages: raw.shadowPages,
                        emitterFilter: raw.emitterFilter,
                        notes: raw.notes, startupBodyBytes: raw.startupBodyBytes, summary}
                    if (png) {
                        const bytes = readFileSync(png)
                        assert.equal(bytes.readUInt32BE(16), 1920)
                        assert.equal(bytes.readUInt32BE(20), 1080)
                        item.capture = capture
                        item.sha256 = createHash("sha256").update(bytes).digest("hex")
                        assert(!controls.has(item.sha256), "Forward and Pipeline captured identical split images")
                        controls.add(item.sha256)
                    }
                    report.trials.push(item)
                    if (!json) console.log(printSummary(item))
                    delete report.active
                    save()
                }
            }
            assert.deepEqual(await inventory(root, native), files, "Player changed during measurement")
        }
        report.status = report.trials.some(t => t.summary.misses?.length) ? "miss" : "complete"
        if (options.strict && report.status === "miss") process.exitCode = 3
    } catch (e) {
        report.status = "failed"
        report.failure = e.message
        throw e
    } finally {
        save()
        if (json) console.log(JSON.stringify(report))
        console.error("Report " + join(out, "report.json"))
    }
}

if (import.meta.main) try {
    const options = parse()
    if (options) await run(options)
    else console.log(usage)
} catch (error) {
    console.error(error.message)
    process.exitCode = 1
}
