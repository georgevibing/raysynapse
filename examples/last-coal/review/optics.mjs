import assert from "node:assert/strict";
import {createHash} from "node:crypto";
import {readFileSync} from "node:fs";
import {basename, join, resolve} from "node:path";
import {captures, difference, measured, verifyState, warm} from "./checks.mjs";
import {options, pixels, review} from "./run.mjs";

const usage = "node examples/last-coal/review/optics.mjs --out FRESH [--api both|native|web] " +
    "[--mode capture|preflight|timing|all] [--plume] [--reference DIR] [--held-orbit RADIANS] " +
    "[--trials 3] [--native DIR] [--web DIR] [--headed]";
const variants = ["baseline", "scatter", "refraction", "both"];
const high = captures().find(s => s.name === "high");
const gustTicks = [123, 124, 125];

function shot(variant, changes = {}) {
    return {...high, name: variant, scatter: variant === "both" || variant === "scatter",
        refraction: variant === "both" || variant === "refraction", ...changes};
}

function capturePlan(held) {
    const shots = variants.map(v => shot(v));
    shots.push(shot("both", {name: "recovery", recoverOptics: true}));
    for (const v of ["baseline", "both"]) {
        shots.push(shot(v, {name: "hidden-" + v, mode: 1}));
        shots.push(shot(v, {name: "raised-" + v, tick: 150, camera: {...high.camera, elevation: .54}}));
        for (const tick of gustTicks)
            shots.push(shot(v, {name: "gust-" + v + "-" + tick, gust: 100, tick}));
        if (held) shots.push(shot(v, {...held, name: "held-" + v}));
    }
    return shots;
}

function compare(dir, probe, held, reference) {
    const results = [];
    const pair = (a, b, same = false) => {
        const metrics = difference(pixels(dir, a), pixels(dir, b));
        results.push({a, b, metrics, pass: same ? metrics.maximum === 0 : metrics.aboveOne > 0});
    };
    const prefix = probe ? "probe-" : "";
    // Both switches must have an effect independently and with the other on.
    for (const single of ["scatter", "refraction"]) {
        pair(prefix + "baseline", prefix + single);
        pair(prefix + single, prefix + "both");
    }
    if (probe) return results;
    pair("baseline", "recovery", true);
    pair("hidden-baseline", "hidden-both", true);
    pair("raised-baseline", "raised-both");
    for (const tick of gustTicks) {
        pair("gust-baseline-" + tick, "gust-both-" + tick);
        if (tick !== gustTicks[0]) {
            for (const v of ["baseline", "both"])
                pair("gust-" + v + "-" + (tick - 1), "gust-" + v + "-" + tick);
        }
    }
    if (held) pair("held-baseline", "held-both");
    if (reference) {
        const folder = join(reference, basename(dir));
        const {input, info} = JSON.parse(readFileSync(join(folder, "high.json"), "utf8"));
        assert.deepEqual(input, high, "Expected the original high capture recipe");
        verifyState(info, high);
        const sha256 = createHash("sha256").update(readFileSync(join(folder, "high.png"))).digest("hex");
        const metrics = difference(pixels(dir, "baseline"), pixels(folder, "high"));
        results.push({a: "baseline", b: "previous/high", sha256, metrics, pass: metrics.maximum === 0});
    }
    return results;
}

export function pair(records) {
    return Array.from(new Set(records.map(r => r.trial)), trial => {
        const set = records.filter(r => r.trial === trial);
        const get = name => set.find(r => r.variant === name);
        assert(set.length === variants.length && variants.every(get), "Unpaired optics trial");
        const off = get("baseline");
        const deltas = variants.slice(1).map(variant => {
            const on = get(variant);
            return {variant, gpuP95: on.gpu.p95 - off.gpu.p95, gpuP99: on.gpu.p99 - off.gpu.p99,
                submitP95: on.submit.p95 - off.submit.p95, submitP99: on.submit.p99 - off.submit.p99};
        });
        return {trial, deltas};
    });
}

// Repeat only the displaced background comparison. No scattering or
// camera changes. Keep this sequence out of timed trials.
function plume(config) {
    assert.equal(config.mode, "capture", "--plume requires capture mode");
    const shots = [];
    const pairs = [];
    for (let tick = 116; tick < 140; ++tick) {
        const name = key => key + "-" + tick;
        for (const key of ["baseline", "refraction"])
            shots.push(shot(key, {name:name(key), tick, gust:100,
                camera:{...high.camera, elevation:.54}}));
        pairs.push([name("baseline"), name("refraction")]);
    }
    const compare = dir => pairs.map(([a,b]) => {
        const metrics = difference(pixels(dir,a), pixels(dir,b));
        return {a,b,metrics,pass:metrics.aboveOne>0};
    });
    return {...config,shots,compare};
}

export function opticsOptions(args) {
    const rest = [...args];
    const motion = rest.indexOf("--plume");
    if (motion >= 0) {
        assert(!rest.includes("--reference") && !rest.includes("--held-orbit"),
            "The plume camera and tick range are fixed");
        rest.splice(motion,1);
        return plume(options(rest));
    }
    let reference;
    const index = rest.indexOf("--reference");
    if (index >= 0) {
        const [, folder] = rest.splice(index, 2);
        assert(folder?.trim() && !folder.startsWith("--"), "--reference needs a prior review directory");
        reference = resolve(folder);
    }
    const config = options(rest);
    assert(!reference || config.shots.length, "--reference requires capture or all mode");
    const held = config.shots.find(s => s.name === "held");
    const shots = config.shots.length ? capturePlan(held) : [];
    const probes = config.probes.length ? variants.map(v => shot(v, {tick: warm + measured})) : [];
    const plan = [];
    for (const trial of new Set(config.plan.map(t => t.trial))) {
        for (const input of trial % 2 ? probes : [...probes].reverse())
            plan.push({variant: input.name, trial, input});
    }
    return {...config, shots, probes, plan, compare: (dir, probe) => compare(dir, probe, held, reference), pair};
}

if (import.meta.main) {
    if (process.argv.includes("--help")) console.log(usage);
    else {
        const config = opticsOptions(process.argv.slice(2));
        const report = await review(config);
        console.log(join(config.destination, "summary.json"));
        if (report.checksFailed) process.exitCode = 1;
    }
}
