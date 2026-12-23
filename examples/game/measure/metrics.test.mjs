// SPDX-License-Identifier: MIT
import {strict as assert} from "node:assert"
import {test} from "node:test"
import {warmup, duration, prefix, budgetMs, nativeSamples, stats, summarize} from "./metrics.mjs"
import {browserLayers, confirmAdapter, passTimes, playerQuery} from "./webgpu.mjs"
import {nativeArgs, nativeEmitterFilter, nativeLayers, parse} from "./run.mjs"

test("the signal filter bypass reaches both Pipeline players and reports its configuration", () => {
    for (const mode of ["check", "time", "probe"]) {
        const args = ["--adapter", "4090", "--mode", mode]
        assert.throws(() => parse([...args, "--no-emitter-filter"]), /--renderer pipeline/)
        args.push("--renderer", "pipeline")
        const count = mode === "check" ? prefix : warmup + duration
        const base = {...parse(args), count}
        const bypass = {...parse([...args, "--no-emitter-filter"]), count}
        const combined = {...parse([...args, "--hard-shadows", "--no-emitter-filter"]), count}
        assert.match(playerQuery(combined), /&hard-shadows(?:&|$)/)
        assert.match(playerQuery(combined), /&no-emitter-filter(?:&|$)/)
        assert(nativeArgs(combined).includes("--hard-shadows"))
        assert(nativeArgs(combined).includes("--no-emitter-filter"))
        assert(!nativeArgs(base).includes("--no-emitter-filter"))
        assert.doesNotMatch(playerQuery(base), /no-emitter-filter/)
        assert.deepEqual(nativeArgs(bypass), [...nativeArgs(base), "--no-emitter-filter"])
        assert.equal(playerQuery(bypass), playerQuery(base) + "&no-emitter-filter")
    }
    assert.equal(nativeEmitterFilter("EmitterFilter 1\r\nRenderer pipeline\r\n"), true)
    assert.equal(nativeEmitterFilter("EmitterFilter 0\n"), false)
    assert.equal(nativeEmitterFilter("Renderer pipeline\n"), undefined)
    assert.throws(() => nativeEmitterFilter("EmitterFilter 1\nEmitterFilter 0"))
})

test("layers require an explicit Pipeline run on both APIs in every measurement mode", () => {
    for (const mode of ["check", "time", "probe"]) {
        const args = ["--adapter", "4090", "--mode", mode]
        for (const renderer of [[], ["--renderer", "both"], ["--renderer", "forward"]])
            assert.throws(() => parse([...args, ...renderer, "--layers"]), /--renderer pipeline/)
        args.push("--renderer", "pipeline", "--keep-split", "--switch-scale")
        const count = mode === "check" ? prefix : warmup + duration
        const base = {...parse(args), count}
        const request = {...parse([...args, "--layers"]), count}
        assert.equal(base.layers, undefined)
        assert.equal(request.layers, true)
        assert(!nativeArgs(base).includes("--layers"))
        assert.doesNotMatch(playerQuery(base), /layers/)
        assert.deepEqual(nativeArgs(request), [...nativeArgs(base), "--layers"])
        assert.equal(playerQuery(request), playerQuery(base) + "&layers")
        assert.equal(nativeArgs(request).includes("--gpu-probe"), mode === "probe")
    }
})

test("the layers result requires unambiguous end-of-run activation", () => {
    assert(nativeLayers("Renderer pipeline\r\nLayers 1\r\nSmoke frames 292 of 292\r\n"))
    for (const stdout of ["", "Layers 0", "Layers 10", "Layers 1\nLayers 0", "Requested Layers 1"])
        assert.equal(nativeLayers(stdout), false)
    assert(browserLayers({layers: true}, 1))
    for (const [status, value] of [[{}, 1], [{layers: false}, 1], [{layers: true}, 0], [{layers: true}, undefined]])
        assert.equal(browserLayers(status, value), false)
})

test("parcel inspection selects the same finish on native and web without changing ordinary runs", () => {
    for (const mode of ["check", "time", "probe"]) {
        const args = ["--adapter", "4090", "--renderer", "pipeline", "--mode", mode, "--exposure", "-1"]
        const count = mode === "check" ? prefix : warmup + duration
        const base = {...parse(args), count}
        assert.equal(base.ticket, undefined)
        assert.doesNotMatch(playerQuery(base), /ticket-run|varnish/)
        assert(!nativeArgs(base).some(arg => arg === "--ticket-run" || arg === "--varnish"))
        for (const ticket of ["matte", "gloss"]) {
            const request = {...parse([...args, "--ticket", ticket]), count}
            assert.equal(request.ticket, ticket)
            assert.deepEqual(nativeArgs(request), [...nativeArgs(base), "--ticket-run",
                ...(ticket === "gloss" ? ["--varnish"] : [])])
            assert.equal(playerQuery(request), playerQuery(base) + "&ticket-run" + (ticket === "gloss" ? "&varnish" : ""))
        }
    }
})

test("parcel inspection rejects unknown, empty, missing or repeated finishes", () => {
    for (const args of [["glossy"], [""], [], ["matte", "--ticket", "gloss"]])
        assert.throws(() => parse(["--adapter", "4090", "--ticket", ...args]), /--ticket/)
})

test("the same Pipeline grade reaches both players for check, time and probe", () => {
    for (const mode of ["check", "time", "probe"]) {
        const args = ["--adapter", "4090", "--renderer", "pipeline", "--mode", mode, "--switch-scale", "--keep-split"]
        const count = mode === "check" ? prefix : warmup + duration
        const base = {...parse(args), count}
        const request = {...parse([...args, "--exposure", "-.5", "--temperature=-1", "--saturation", "2"]), count}
        assert.equal(base.grade, undefined)
        assert.deepEqual(request.grade, {exposure: -.5, temperature: -1, contrast: 1.13, saturation: 2})
        const query = "?measure=switch&smoke=" + count + "&pipeline&keep-split"
        assert.equal(playerQuery(base), query)
        assert.equal(playerQuery(request), query + "&exposure=-0.5&temperature=-1&contrast=1.13&saturation=2")
        assert.deepEqual(nativeArgs(request), [...nativeArgs(base), "--exposure", "-0.5", "--temperature", "-1",
            "--contrast", "1.13", "--saturation", "2"])
        assert.equal(nativeArgs(request).includes("--gpu-probe"), mode === "probe")
    }
})

test("local shadows reach both players only when requested with Pipeline", () => {
    const args = ["--adapter", "4090", "--renderer", "pipeline"]
    const base = {...parse(args), count: prefix}, request = {...parse([...args, "--local-shadows"]), count: prefix}
    assert.equal(base.localShadows, undefined)
    assert.doesNotMatch(playerQuery(base), /local-shadows/)
    assert.equal(playerQuery(request), playerQuery(base) + "&local-shadows")
    assert.deepEqual(nativeArgs(request), [...nativeArgs(base), "--local-shadows"])
    for (const name of ["compact-shadows", "hard-shadows"]) {
        const other = {...parse([...args, "--" + name]), count: prefix}
        assert.equal(playerQuery(other), playerQuery(base) + "&" + name)
        assert.deepEqual(nativeArgs(other), [...nativeArgs(base), "--" + name])
        assert.throws(() => parse([...args, "--local-shadows", "--" + name]), /Choose one/)
    }
    for (const renderer of ["both", "forward"])
        assert.throws(() => parse(["--adapter", "4090", "--renderer", renderer, "--local-shadows"]), /--renderer pipeline/)
})

test("a grade requires Pipeline and a single bounded decimal per control", () => {
    for (const renderer of ["both", "forward"])
        assert.throws(() => parse(["--adapter", "4090", "--renderer", renderer, "--contrast", "1"]), /--renderer pipeline/)
    for (const args of [["--contrast", "1.2x"], ["--temperature", "NaN"], ["--saturation", "2.01"],
        ["--exposure", "-4.1"], ["--temperature", "0", "--temperature", "1"]])
        assert.throws(() => parse(["--adapter", "4090", "--renderer", "pipeline", ...args]), /needs one value/)
})

function route() {
    return Array.from({length: warmup + duration}, (_, i) => {
        const tick = i < warmup ? i : i - warmup
        return [100 + 16 * i, i < warmup ? 10 : 2, tick >= 90 && tick < 126 ? 960 : 1920, 1080,
            Number(i !== warmup - 1 && tick >= 170)]
    })
}

test("changing resolution with the camera checks both extents in warmup and play", () => {
    const rows = route()
    for (const start of [0, warmup]) {
        for (let tick = 90; tick < 126; tick++) rows[start + tick].splice(2, 2, 720, 810)
    }
    assert.throws(() => summarize(rows, "time"), /Main view/)
    assert.deepEqual(summarize(rows.slice(0, prefix), "check", true).view, [720, 810])
    summarize(rows, "time", true)
    rows[warmup + 126][3] = 810
    assert.throws(() => summarize(rows, "time", true), /height/)
})

test("nearest ranks, original stall times and exact frame budget", () => {
    const s = stats(Array.from({length: 100}, (_, i) => 100 - i))
    assert.deepEqual([s.mean, s.p50, s.p95, s.p99, s.max], [50.5, 50, 95, 99, 100])
    assert.equal(s.over33.length, 67)
    assert.equal(stats([16.67, 16.68]).overBudget, 1)
    assert.equal(budgetMs.setup + budgetMs.light + budgetMs.scene + budgetMs.resolve, budgetMs.gpu)
})

test("aligned elapsed time includes exactly 720 end-to-end intervals", () => {
    const rows = route()
    const {startupSubmitMs, windows: {all, split}, misses} = summarize(rows, "time")
    assert.equal(startupSubmitMs, 110)
    assert.equal(all.cpu.frames, 720)
    assert.equal(all.cpu.mean, 2)
    assert.equal(split.wall.frames, 36)
    assert.equal(all.wall.mean * 720, 16 * 720 - 8)
    assert.deepEqual(misses, [])
    for (let i = warmup + 100; i < rows.length; i++) rows[i][0] += 60
    const late = summarize(rows, "time")
    assert.deepEqual(late.windows.split.wall.over33, [{tick: 100, ms: 76}])
    assert.equal(late.windows.all.wall.worstTick, 100)
})

test("the shorter image check excludes timing results", () => {
    const rows = route().slice(0, prefix)
    assert.deepEqual(summarize(rows, "check"), {lastFrame: 291, view: [960, 1080]})
    assert.throws(() => summarize(rows, "time"), /frame count/)
})

test("invalid inputs, missing restart, missing win and wrong split fail closed", () => {
    for (const [tick, column, value] of [[0, 0, NaN], [8, 0, 0], [1, 1, -1], [190, 4, 0],
        [191, 4, 1], [192, 4, 1], [282, 2, 1920], [318, 2, 960], [400, 4, 0]]) {
        const rows = route()
        rows[tick][column] = value
        assert.throws(() => summarize(rows, "time"))
    }
})

test("native sample lines, serialized GPU totals and pass misses", () => {
    const data = route().map(row => "Sample " + row.join(" ") + " 3.1 8 3.5 15 112233").join("\r\n")
    const rows = nativeSamples("Renderer pipeline\n" + data + "\nSmoke frames 912\n")
    const s = summarize(rows, "probe")
    assert.equal(s.peakLocalVideoBytes, 112233)
    assert.equal(summarize(rows.map(row => row.with(9, 0)), "probe").peakLocalVideoBytes, null)
    assert.equal(s.windows.all.light.p95, 3.1)
    assert.deepEqual(s.misses, ["light p95"])
    assert.equal(s.windows.all.wall, undefined)
    rows[1][8] = 4
    assert.throws(() => summarize(rows, "probe"), /subtotal/)
})

test("count every graphics view, reject a missing target and include the HUD", () => {
    const view = [["Reflective shadow map", .5], ["Opaque and transparent", 2], ["Temporal resolve", .25]]
    const passes = [...view, ...view, ["HUD", .5], ["Cull", .25]]
    assert.deepEqual(passTimes(passes, "pipeline", false), [1, 4, 1, 6.25, null])
    // Two of three frames keep the monitor's last picture and have one view less.
    assert.deepEqual(passTimes(passes.slice(3), "pipeline", false), [.5, 2, .75, 3.5, null])
    assert.deepEqual(passTimes(passes, "pipeline", true), [1, 4, 1, 6.25, null])
    assert.throws(() => passTimes(passes.slice(3), "pipeline", true), /passes/)
    assert.throws(() => passTimes(passes.slice(1), "pipeline", false), /passes/)
    assert.throws(() => passTimes([...view, ...passes], "pipeline", false), /passes/)
    assert.throws(() => passTimes(passes, "forward", false), /passes/)
    const forward = [["Display target", 1], ["Display target", 3], ["HUD", .25]]
    assert.deepEqual(passTimes(forward, "forward", false), [0, 4, .25, 4.25, null])
})

test("match the actual adapter, reject software and ambiguous results", () => {
    const info = {vendor: "nvidia", isFallbackAdapter: false}
    const gpu = {devices: [{vendorId: 0x10de, deviceString: "RTX 4090"}], featureStatus: {webgpu: "enabled"}}
    assert.equal(confirmAdapter(gpu, info, "4090").name, "RTX 4090")
    assert.throws(() => confirmAdapter(gpu, info, "3060"))
    assert.throws(() => confirmAdapter(gpu, {...info, isFallbackAdapter: true}, "4090"))
    gpu.devices.push({vendorId: 0x10de, deviceString: "RTX 3060"})
    assert.throws(() => confirmAdapter(gpu, info, "4090"))
})
