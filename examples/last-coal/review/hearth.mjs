import assert from "node:assert/strict";
import {join} from "node:path";
import {captures, difference, measured, warm} from "./checks.mjs";
import {options, pixels, review} from "./run.mjs";

const names = ["original", "hearth", "cinema"];
const base = captures().find(s => s.name === "high");
function shot(name, extra = {}) {
    return {...base, name, hearth: name !== "original" && name !== "disabled",
        scatter: name !== "hearth", refraction: name !== "hearth", ...extra};
}

export function hearthOptions(args) {
    const config = options(args);
    const held = config.shots.find(s => s.name === "held");
    const shots = [], pairs = [];
    if (config.shots.length) {
        shots.push(...names.map(name => shot(name)), shot("disabled", {scatter: false, refraction: false}), shot("repeat"),
            shot("no-bend", {refraction: false}), shot("no-scatter", {scatter: false}));
        pairs.push(["cinema", "repeat", true], ["cinema", "no-bend"], ["cinema", "no-scatter"]);
        pairs.push(["disabled", "hearth"]);
        for (const [label, extra] of [
            ["hidden", {mode: 1}],
            ["contact", {camera: {...base.camera, radius: .78, elevation: .21}}],
            ["raised", {tick: 150, camera: {...base.camera, elevation: .54}}],
            ["cut", {tick: 160, cut: 120}],
            ["cool", {tick: 279, cut: 120}],
            ["linear", {highOrder: false}],
            ...[123, 124, 125].map(tick => ["gust-" + tick, {gust: 100, tick}]),
            ...(held ? [["held", held]] : [])
        ]) {
            for (const name of ["original", "cinema"])
                shots.push(shot(name, {...extra, name: label + "-" + name}));
            pairs.push([label + "-original", label + "-cinema", label === "hidden"]);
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
        const controls = [["original", "cinema"], ["hearth", "cinema"], ["original", "hearth"]];
        return [...controls, ...(probe ? [] : pairs)].map(([left, right, same]) => {
            const a = prefix + left, b = prefix + right;
            const metrics = difference(pixels(dir, a), pixels(dir, b));
            return {a, b, metrics, pass: same ? metrics.maximum === 0 : metrics.pixels > 0};
        });
    };
    const pair = records => Array.from(new Set(records.map(r => r.trial)), trial => {
        const set = records.filter(r => r.trial === trial);
        const get = name => set.find(r => r.variant === name);
        assert(set.length === names.length && names.every(get), "Unpaired burn trial");
        const old = get("original");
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
        console.log("node examples/last-coal/review/hearth.mjs --out FRESH [--api native|web|both] " +
            "[--mode capture|preflight|timing|all] [--held-orbit RADIANS] [--trials 3]");
    } else {
        const config = hearthOptions(process.argv.slice(2));
        const result = await review(config);
        console.log(join(config.destination, "summary.json"));
        if (result.checksFailed) process.exitCode = 1;
    }
}
