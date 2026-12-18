import assert from "node:assert/strict";
import {spawnSync} from "node:child_process";
import {mkdirSync, readFileSync} from "node:fs";
import {join, resolve} from "node:path";
import {parseArgs} from "node:util";
import {PNG} from "pngjs";
import {captures, difference, measured, pairedTrials, schedule, slab, timing, verifyState, warm} from "./checks.mjs";
import {fingerprints, json, native, withWeb} from "./players.mjs";

const usage = "node examples/last-coal/review/run.mjs --out FRESH [--api both|native|web] " +
    "[--mode capture|preflight|timing|all] [--held-orbit RADIANS] [--trials 3] " +
    "[--native DIR] [--web DIR] [--headed]";

export function options(args) {
    const {values} = parseArgs({args, options: {
        ...Object.fromEntries(["api", "mode", "native", "web", "out", "trials", "held-orbit"]
            .map(key => [key, {type: "string"}])),
        headed: {type: "boolean"}
    }});
    const {api = "both", mode = "capture", trials = "3", out} = values;
    assert(out && ["native", "web", "both"].includes(api) &&
           ["capture", "preflight", "timing", "all"].includes(mode), usage);
    const held = values["held-orbit"];
    assert(!values.trials || ["timing","all"].includes(mode), "--trials needs timing or all mode");
    assert(held === undefined || (held.trim() && ["capture", "all"].includes(mode)),
        "A held-out orbit requires capture or all mode");
    const plan = schedule(Number(trials));
    return {
        apis: api === "both" ? ["native", "web"] : [api], destination: resolve(out), mode,
        root: {native: resolve(values.native ?? "out/coal-native/player"),
               web: resolve(values.web ?? "out/coal-web/player")},
        headed: values.headed ?? false,
        shots: ["capture", "all"].includes(mode) ? captures(held === undefined ? undefined : Number(held)) : [],
        probes: mode === "capture" ? [] : plan.slice(0,3).map(s => s.input),
        plan: ["timing", "all"].includes(mode) ? plan : []
    };
}

export function pixels(dir, name) {
    return PNG.sync.read(readFileSync(join(dir, name + ".png")));
}

export function comparisons(dir, probe = false) {
    const images = probe ? [["probe-high", "probe-off"], ["probe-high", "probe-linear"]] :
        [["high", "off"], ["high", "linear"], ["still", "gust"], ["lit", "cut"],
         ["hidden", "off"], ["high", "high-repeat"], ["off", "off-repeat"]];
    return images.map(([a,b]) => {
        const metrics = difference(pixels(dir,a), pixels(dir,b));
        const repeat = b.endsWith("-repeat") || a === "hidden";
        return {a, b, metrics, pass: repeat ? metrics.maximum === 0 : metrics.aboveOne > 0};
    });
}

async function batch(config, api, dir, player, output) {
    async function take(input, name, kind) {
        await config.beforeRun?.();
        console.log(api, name, kind, "tick", input.tick);
        const start = performance.now();
        const {info, rows} = await player(input, name, kind);
        const record = {input, kind, info, wallMs: performance.now() - start};
        json(join(dir, name + ".json"), record);
        verifyState(info, input);
        assert.equal(info.capacity,256,"Rebuild with the reference pool");
        assert.equal(info.ordered,true,"Expected ordered particles");
        assert(Number.isInteger(info.triangles) && info.triangles > 0, "Empty scene");
        output.triangles ??= info.triangles;
        output.adapter ??= info.adapter;
        assert.equal(info.triangles, output.triangles, "Geometry changed");
        assert.equal(info.adapter, output.adapter, "Adapter changed");
        if (kind === "trial") return timing(rows, input.mode === 4);
    }
    for (const input of config.shots) {
        await take(input, input.name, "capture");
        if (input.name === "stack") output.stack = slab(pixels(dir, input.name), true);
        if (input.name === "slab") output.slab = slab(pixels(dir, input.name));
    }
    if (config.shots.length) {
        output.comparisons = (config.compare ?? comparisons)(dir);
        json(join(dir, "captures.json"), {slab: output.slab, stack: output.stack, comparisons: output.comparisons});
        output.captureFailures = output.comparisons.filter(c => !c.pass).map(c => [c.a,c.b]);
        if (output.stack?.failedPixels) output.captureFailures.push(["stack"]);
        if (output.slab?.failedPixels) output.captureFailures.push(["slab"]);
        if (output.captureFailures.length) console.error(api, "Capture control failed. See captures.json");
    }
    for (const input of config.probes) await take(input, "probe-" + input.name, "probe");
    if (config.probes.length) {
        output.preflight = (config.compare ?? comparisons)(dir, true);
        json(join(dir, "preflight.json"), output.preflight);
        assert(output.preflight.every(c => c.pass), "Inactive timing control. See preflight.json");
    }
    output.trials = [];
    for (const {variant, trial, input} of config.plan) {
        const name = "trial-" + trial + "-" + variant;
        const stats = await take(input, name, "trial");
        json(join(dir, name + "-stats.json"), stats);
        output.trials.push({variant, trial, ...stats});
        console.log("GPU p95/p99", stats.gpu.p95, stats.gpu.p99, "CPU submission p95/p99",
                    stats.submit.p95, stats.submit.p99, "stalls", stats.stalls.length);
    }
    if (output.trials.length) output.pairs = (config.pair ?? pairedTrials)(output.trials);
}

function query(command, args) {
    const result = spawnSync(command, args, {encoding: "utf8", windowsHide: true, timeout: 10_000});
    return result.status === 0 ? result.stdout.trim() : null;
}

export async function review(config) {
    const {mode, apis, destination, root, headed, plan, shots, probes} = config;
    const files = Object.fromEntries(apis.map(api => [api, fingerprints(api, root[api])]));
    mkdirSync(destination);
    json(join(destination, "inputs.json"), {
        mode, apis, files, warm, measured, plan, shots, probes, headed,
        start: new Date().toISOString(), node: process.version,
        revision: query("git", ["rev-parse", "HEAD"]),
        driver: query("nvidia-smi", ["--query-gpu=name,driver_version", "--format=csv,noheader"])
    });
    const report = {mode, results: {}, crossApi: {}, requiresReview: [
        "Inspect spatial differences, motion, pacing and every stall above 33 ms.",
        "Verify memory payload, source provenance and other hosts separately."
    ]};
    let failed = false;
    for (const api of apis) {
        const dir = join(destination, api);
        mkdirSync(dir);
        const output = report.results[api] = {};
        const run = player => batch(config, api, dir, player, output);
        try {
            await config.beforeRun?.();
            if (api === "native") await run(native(root.native, dir));
            else await withWeb(root.web, files.web, dir, headed, run);
            assert.deepEqual(fingerprints(api, root[api]), files[api], "Player changed during review");
            if (output.captureFailures?.length || output.trials.some(t => !t.timesWithinLimits)) failed = true;
            if (output.pairs?.some(p => p.deltas?.some(d => d.withinBudget === false))) {
                console.error(api, "Incremental timing limit missed. See summary.json.");
                failed = true;
            }
        } catch (e) {
            output.error = e.message;
            console.error(api, e.message);
            failed = true;
        }
    }
    if (apis.length === 2) {
        const {native, web} = report.results;
        if (native.triangles && web.triangles && native.triangles !== web.triangles) {
            report.error = "Native and WebGPU geometry counts differ";
            failed = true;
        }
        // A missing timestamp feature or a later failed trial must not
        // prevent review of capture pairs that were already completed.
        const names = [];
        if (native.comparisons && web.comparisons) names.push(...shots.map(s => s.name));
        if (native.preflight && web.preflight) names.push(...probes.map(s => "probe-" + s.name));
        for (const name of names) {
            const [a,b] = apis.map(api => pixels(join(destination, api), name));
            report.crossApi[name] = difference(a,b);
        }
    }
    report.checksFailed = failed;
    json(join(destination, "summary.json"), report);
    return report;
}

if (import.meta.main) {
    if (process.argv.includes("--help")) console.log(usage);
    else {
        const config = options(process.argv.slice(2));
        const report = await review(config);
        console.log(join(config.destination, "summary.json"));
        if (report.checksFailed) process.exitCode = 1;
    }
}
