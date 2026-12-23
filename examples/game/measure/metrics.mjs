// SPDX-License-Identifier: MIT
// Every frame uses [start ms, CPU ms, main width, height, won]. Probes append
// [light ms, scene ms, resolve ms, GPU ms, sampled local video bytes or null].
import {strict as assert} from "node:assert"

export const warmup = 192
export const duration = 720
export const prefix = warmup + 100 // The counter camera is visible at this tick.
export const budgetMs = {setup: 1.17, light: 3, scene: 9, resolve: 3.5, gpu: 16.67}
const ranges = {
    all: [0, duration], counter: [0, 90], split: [90, 126], dust: [126, 160],
    lever: [160, 180], portrait: [180, 282], turn: [282, 343], departure: [343, duration]
}

export function counterVisible(index) {
    const tick = index >= warmup ? index - warmup : index
    return tick >= 90 && tick < 126
}

export function stats(values) {
    const sorted = values.toSorted((a, b) => a - b)
    const n = sorted.length
    const rank = q => sorted[Math.ceil(n * q) - 1]
    return {
        frames: n, mean: values.reduce((a, b) => a + b, 0) / n,
        p50: rank(.5), p95: rank(.95), p99: rank(.99), max: sorted.at(-1),
        overBudget: sorted.filter(x => x > budgetMs.gpu).length,
        over33: values.flatMap((ms, tick) => ms > 33 ? [{tick, ms}] : [])
    }
}

export function nativeSamples(stdout) {
    return stdout.split(/\r?\n/).filter(line => line.startsWith("Sample "))
        .map(line => line.trim().split(/\s+/).slice(1).map(Number))
}

// End-to-end intervals attribute waits before submission to the incoming frame.
// The last warmup completion supplies the left edge of the first interval.
export function summarize(rows, mode, switchScale = false) {
    assert.equal(rows?.length, mode === "check" ? prefix : warmup + duration, "Unexpected frame count")
    const probe = mode === "probe"
    const cpu = [], wall = [], gpu = [], light = [], scene = [], resolve = [], setup = []
    let videoBytes = null
    for (let i = 0; i < rows.length; i++) {
        const row = rows[i]
        assert.equal(row.length, probe ? 10 : 5, "Wrong sample layout at " + i)
        const [start, elapsed, width, height, won, l, s, r, total, bytes] = row
        assert(row.every((x,j) => (j === 9 && x === null) || (Number.isFinite(x) && x >= 0)),
            "Invalid measurement at " + i)
        const tick = i >= warmup ? i - warmup : i
        const split = counterVisible(i)
        const scale = split && switchScale ? .75 : 1
        assert.equal(width, (split ? 960 : 1920) * scale, "Main view mismatch at " + i)
        assert.equal(height, 1080 * scale, "Main view height at " + i)
        assert([0, 1].includes(won))
        if (tick >= 179 && i !== warmup - 1) assert.equal(won, 1, "Shift did not clear by tick " + i)
        if (tick === 0 || i === warmup - 1) assert.equal(won, 0, "Shift did not restart")
        const prior = rows[i - 1]
        if (prior) assert(start + 1e-5 >= prior[0] + prior[1], "Overlapping samples at " + i)
        if (probe) {
            assert(total + 1e-5 >= l + s + r, "Pass subtotal exceeds GPU time at " + i)
            // DXGI reports process-local segment usage. Zero signals an
            // unsupported reading and cannot establish allocation coverage.
            if (bytes > 0) videoBytes = Math.max(videoBytes ?? 0, bytes)
        }
        if (i < warmup) continue
        cpu.push(elapsed)
        wall.push(start + elapsed - prior[0] - prior[1])
        if (probe) {
            gpu.push(total)
            light.push(l)
            scene.push(s)
            resolve.push(r)
            setup.push(Math.max(0, total - l - s - r))
        }
    }
    // A check includes screenshots. Never report check timings as a trial.
    if (mode === "check") return {lastFrame: rows.length - 1, view: rows.at(-1).slice(2, 4)}
    const series = probe ? {setup, light, scene, resolve, gpu} : {cpu, wall}
    if (probe) assert(gpu.some(x => x > 0), "All timestamp queries returned zero")
    const windows = {}
    for (const [name, [begin, end]] of Object.entries(ranges)) {
        const section = windows[name] = {begin, end}
        for (const [metric, values] of Object.entries(series)) {
            const item = section[metric] = stats(values.slice(begin, end))
            item.worstTick = begin + values.slice(begin, end).indexOf(item.max)
            for (const stall of item.over33) stall.tick += begin
        }
    }
    const {all} = windows
    const misses = []
    if (probe) {
        for (const [stage, limit] of Object.entries(budgetMs))
            if (all[stage].p95 > limit) misses.push(stage + " p95")
        if (all.gpu.p99 >= 20) misses.push("gpu p99")
    } else {
        if (all.cpu.p95 > 4 || all.cpu.p99 > 8) misses.push("CPU submission")
        if (all.wall.p95 > budgetMs.gpu || all.wall.p99 >= 20) misses.push("wall pacing")
    }
    return {
        startupSubmitMs: rows[0][0] + rows[0][1],
        warmup: {frames: warmup, lastEndMs: rows[warmup - 1][0] + rows[warmup - 1][1]},
        windows, misses, peakLocalVideoBytes: videoBytes
    }
}
