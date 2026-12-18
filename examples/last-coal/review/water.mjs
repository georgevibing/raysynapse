import assert from "node:assert/strict";
import {join} from "node:path";
import {captures, difference, measured, warm} from "./checks.mjs";
import {options, pixels, review} from "./run.mjs";

const names = ["reference", "pool"];
const shore = {orbit: .45, elevation: .12, radius: 2.16, y: .025};

export function waterOptions(args) {
    const config = options(args.filter(a => a !== "--shore"));
    const base = captures().find(s => s.name === "high");
    const camera = args.includes("--shore") ? shore : base.camera;
    const shot = (name, extra = {}) => ({...base, camera, hearth: true, scatter: true,
        refraction: true, water: name === "pool", ...extra, name});
    const held = config.shots.find(s => s.name === "held");
    const shots = [], pairs = [];
    if (config.shots.length) {
        shots.push(shot("reference"), shot("pool"), shot("repeat", {water: true}));
        pairs.push(["pool", "repeat", true]);
        for (const [label, extra] of [
            ["hidden", {mode: 1}],
            ["cut", {tick: 160, cut: 120}],
            ...[123, 124, 125].map(tick => ["gust-" + tick, {gust: 100, tick}]),
            ...(held ? [["held", {tick: held.tick, camera: {...camera, orbit: held.camera.orbit}, gust: held.gust}]] : [])
        ]) {
            for (const name of names)
                shots.push(shot(label + "-" + name, {...extra, water: name === "pool"}));
            pairs.push([label + "-reference", label + "-pool", label === "hidden"]);
        }
    }
    const probes = config.probes.length ? names.map(name => shot(name, {tick: warm + measured})) : [];
    const plan = [];
    for (const trial of new Set(config.plan.map(t => t.trial))) {
        const offset = (trial - 1) % probes.length;
        for (const input of [...probes.slice(offset), ...probes.slice(0, offset)])
            plan.push({variant: input.name, trial, input});
    }
    const compare = (dir, probe = false) => {
        const prefix = probe ? "probe-" : "";
        const controls = [["reference", "pool"]];
        return [...controls, ...(probe ? [] : pairs)].map(([left, right, same]) => {
            const a = prefix + left, b = prefix + right;
            const metrics = difference(pixels(dir, a), pixels(dir, b));
            return {a, b, metrics, pass: same ? metrics.maximum === 0 : metrics.aboveOne > 1000};
        });
    };
    const pair = records => Array.from(new Set(records.map(r => r.trial)), trial => {
        const set = records.filter(r => r.trial === trial);
        const get = name => set.find(r => r.variant === name);
        assert(set.length === names.length && names.every(get), "Unpaired water trial");
        const old = get("reference");
        return {trial, deltas: names.slice(1).map(variant => {
            const value = get(variant);
            const gpuP95 = value.gpu.p95 - old.gpu.p95;
            const submitP95 = value.submit.p95 - old.submit.p95;
            return {variant, gpuP95, submitP95, withinBudget: gpuP95 <= 4 && submitP95 <= .5};
        })};
    });
    return {...config, shots, probes, plan, compare, pair};
}

if (import.meta.main) {
    if (process.argv.includes("--help")) {
        console.log("node examples/last-coal/review/water.mjs --out FRESH [--api native|web|both] " +
            "[--mode capture|preflight|timing|all] [--held-orbit RADIANS] [--trials 3] [--shore]");
    } else {
        const config = waterOptions(process.argv.slice(2));
        const result = await review(config);
        console.log(join(config.destination, "summary.json"));
        if (result.checksFailed) process.exitCode = 1;
    }
}
