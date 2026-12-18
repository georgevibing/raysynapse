import assert from "node:assert/strict";

export const width = 1672, height = 941, samples = 4;
export const warm = 60, measured = 360;
export const variants = ["high", "linear", "off"];

function shot(name, tick, variant = "high", overrides = {}) {
    return {
        name, tick, mode: variant === "off" ? 4 : 0, highOrder: variant !== "linear",
        camera: {orbit: 0.48, elevation: 0.255, radius: 1.47},
        exposure: 1, wind: 0, cut: 0, gust: 0, ...overrides
    };
}

export function captures(heldOrbit) {
    const shots = [
        shot("slab", 1, "high", {mode: 2}), shot("stack", 1, "high", {mode: 5}),
        shot("hidden", 100, "high", {mode: 1}), shot("off", 100, "off"), shot("high", 100), shot("high-repeat", 100),
        shot("linear", 100, "linear"), shot("off-repeat", 100, "off"),
        shot("still", 124), shot("gust", 124, "high", {gust: 100}),
        shot("lit", 160), shot("cut", 160, "high", {cut: 120})
    ];
    if (heldOrbit !== undefined) {
        assert(Number.isFinite(heldOrbit), "Supply a finite orbit in radians");
        const camera = {...shots[0].camera, orbit: heldOrbit};
        shots.push(shot("held", 124, "high", {gust: 100, camera}));
    }
    return shots;
}

// Rotate the first variant across trials. No backend runs concurrently.
export function schedule(trials = 3) {
    assert(Number.isInteger(trials) && trials >= 3 && trials <= 30, "Need 3 to 30 trials");
    const plan = [];
    for (let i = 0; i < trials; ++i) {
        for (let j = 0; j < variants.length; ++j) {
            const variant = variants[(i + j) % variants.length];
            plan.push({variant, trial: i + 1, input: shot(variant, warm + measured, variant)});
        }
    }
    return plan;
}

export function nativeArgs(input) {
    const {tick, mode, highOrder, exposure, camera, cut, gust, wind} = input;
    return [
        "--ticks", tick, "--mode", mode, "--exposure", exposure, "--wind", wind,
        "--cut", cut, "--gust", gust, "--orbit", camera.orbit,
        "--elevation", camera.elevation, "--radius", camera.radius,
        ...(highOrder ? [] : ["--linear"]),
        ...("y" in camera ? ["--target-y", camera.y] : []),
        ...(input.water ? ["--water"] : []),
        ...(input.hearth ? ["--hearth"] : []),
        ...(input.scatter ? ["--scatter"] : []),
        ...(input.refraction ? ["--refraction"] : []),
        ...(input.recoverOptics ? ["--recover-optics"] : [])
    ].map(String);
}

// A one-based timeline shared with native.cpp. Compute the gust phase with
// float intermediates to match C++ float arithmetic before the Wasm call.
export function timeline(input) {
    const {tick, cut, gust, wind} = input;
    const f = Math.fround;
    return Array.from({length: tick}, (_, i) => {
        const elapsed = i + 1 - gust;
        const phase = f(f(f(Math.PI) * elapsed) / 48);
        const pulse = gust && elapsed >= 0 && elapsed < 48 ? f(f(1.55) * f(Math.sin(phase))) : 0;
        return {wind: f(f(wind) + pulse), fuel: !cut || i + 1 < cut};
    });
}

export function verifyState(info, expected) {
    assert.equal(info.width, width);
    assert.equal(info.height, height);
    assert.equal(info.samples, samples);
    for (const key of ["mode", "tick", "highOrder", "exposure"]) {
        assert.equal(info[key], expected[key], "Unexpected " + key);
    }
    assert.equal(info.fuel, !expected.cut || expected.tick < expected.cut, "Unexpected fuel state");
    if ("water" in expected) assert.equal(info.water, expected.water && expected.mode === 0, "Unexpected water state");
    if ("hearth" in expected) assert.equal(info.hearth, expected.hearth && expected.mode === 0, "Unexpected hearth state");
    for (const key of ["scatter", "refraction"]) {
        if (key in expected) assert.equal(info[key], expected[key] && expected.mode === 0 && !expected.recoverOptics,
            "Unexpected " + key + " state");
    }
    if (expected.recoverOptics) assert.equal(info.recovered, true, "Missing paused recovery draw");
    for (const [k,v] of Object.entries(expected.camera)) {
        assert(Number.isFinite(info.camera?.[k]) && Math.abs(info.camera[k] - v) < 1e-5,
            "Unexpected camera " + k);
    }
}

export function nativeInfo(log) {
    const fields = /^(.*?)\s*\|\s*(\d+) triangles \| (\d+)x(\d+) (\d+)x MSAA/m.exec(log);
    assert(fields, "Native player did not report geometry, adapter or dimensions");
    const state = /^Review (\{.*\})\r?$/m.exec(log);
    assert(state, "Rebuild native player with Review output");
    const [, adapter, triangles, w, h, count] = fields;
    const info = JSON.parse(state[1]);
    assert.equal(info.samples, Number(count), "MSAA reporting disagrees");
    return {...info, adapter, triangles: +triangles, width: +w, height: +h};
}

function size(image) {
    assert.equal(image.width, width, "Unexpected capture width");
    assert.equal(image.height, height, "Unexpected capture height");
    assert.equal(image.data.length, width * height * 4);
}

// Linear UNORM. The slab branch bypasses the display transform.
export function slabCodes(sigma) {
    const transmission = Math.exp(-sigma * 0.5);
    const integral = sigma === 0 ? 0.5 : -Math.expm1(-sigma * 0.5) / sigma;
    return [0.8, 0.4, 0.1].map(q => Math.round(255 * (q * integral + 0.2 * transmission)));
}

export function slab(image, stacked = false) {
    size(image);
    const filtered = rgb => rgb.map(x => Math.round(255*Math.exp(-.5)*x));
    const expected = stacked ? [filtered([.6,.4,.25]), filtered([.04,.09,.16])] : [slabCodes(0), slabCodes(2)];
    let maximum = 0, failedPixels = 0;
    for (let i = 0; i < width * height; ++i) {
        const codes = expected[Number(i % width >= width / 2)];
        let error = 0;
        for (let k = 0; k < 3; ++k)
            error = Math.max(error, Math.abs(image.data[i * 4 + k] - codes[k]));
        if (error > 1) ++failedPixels;
        maximum = Math.max(maximum, error);
    }
    return {expected, maximum, failedPixels};
}

// Compare decoded SDR values. Encoding, metadata and row filters may differ.
export function difference(a, b) {
    size(a);
    size(b);
    let absolute = 0, squared = 0, pixels = 0, aboveOne = 0, maximum = 0, worst = null;
    const histogram = new Uint32Array(256);
    for (let i = 0; i < width * height; ++i) {
        let local = 0;
        for (let k = 0; k < 3; ++k) {
            const j = 4 * i + k;
            const d = Math.abs(a.data[j] - b.data[j]);
            local = Math.max(local, d);
            absolute += d;
            squared += d * d;
            ++histogram[d];
        }
        if (local > maximum) {
            maximum = local;
            worst = {x: i % width, y: Math.floor(i / width)};
        }
        if (local > 0) ++pixels;
        if (local > 1) ++aboveOne;
    }
    const n = width * height * 3;
    let p99 = 0, count = histogram[0];
    while (count < Math.ceil(n * 0.99)) count += histogram[++p99];
    return {maximum, worst, p99, mae: absolute/n, rmse: Math.sqrt(squared/n), pixels, aboveOne};
}

export function nativeRows(csv) {
    const [header,...lines] = csv.trim().split(/\r?\n/);
    assert.equal(header, "simulation_ms,opaque_ms,volume_ms,submit_ms");
    return lines.map(line => {
        const data = line.split(",");
        assert(data.length === 4 && data.every(x => x.trim().length), "Invalid native row");
        const [simulation, opaque, volume, submit] = data.map(Number);
        assert(opaque >= 0 && volume >= 0, "Invalid native stage");
        return [simulation, opaque + volume, simulation + opaque + volume, submit];
    });
}

function stats(values) {
    const sorted = [...values].sort((a,b) => a-b);
    const rank = q => sorted[Math.ceil(sorted.length * q) - 1];
    return {p50: rank(.50), p95: rank(.95), p99: rank(.99), max: sorted.at(-1)};
}

export function timing(rows, disabled = false) {
    assert.equal(rows?.length, measured, "Incomplete measured trial");
    const stalls = [];
    for (const [i,row] of rows.entries()) {
        assert(row.length === 4 && row.every(v => Number.isFinite(v) && v >= 0),
            "Invalid or missing timestamp");
        const [simulation, display, gpu, submit] = row;
        assert(gpu > 0 && gpu + .001 >= simulation + display, "Inconsistent timestamp intervals");
        if (gpu > 33 || submit > 33) stalls.push({tick: warm + i + 1, gpu, submit});
    }
    const [simulation, display, gpu, submit] = [0,1,2,3].map(k => stats(rows.map(row => row[k])));
    assert((disabled || simulation.max) && display.max && submit.max, "Missing pass or CPU timestamps");
    return {simulation, display, gpu, submit, stalls,
        timesWithinLimits: gpu.p95 <= 16.67 && gpu.p99 < 20 && submit.p95 <= 4 && submit.p99 <= 8};
}

// Keep every paired difference. A faster trial cannot erase a failing one.
export function pairedTrials(records) {
    const trials = new Set(records.map(x => x.trial));
    return [...trials].map(trial => {
        const group = records.filter(x => x.trial === trial);
        const get = name => group.find(x => x.variant === name);
        assert(group.length === variants.length && variants.every(get), "Unpaired timing trial");
        const high = get("high");
        const delta = other => ({
            gpuP95: high.gpu.p95 - other.gpu.p95,
            gpuP99: high.gpu.p99 - other.gpu.p99,
            submitP95: high.submit.p95 - other.submit.p95,
            submitP99: high.submit.p99 - other.submit.p99
        });
        return {trial, highMinusOff: delta(get("off")), highMinusLinear: delta(get("linear"))};
    });
}
