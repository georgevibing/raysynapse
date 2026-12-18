import assert from "node:assert/strict";
import test from "node:test";
import {nativeArgs, verifyState, width, height, samples} from "./checks.mjs";
import {waterOptions} from "./water.mjs";
import {hearthOptions} from "./hearth.mjs";

test("the grain burn is explicit and ignored in diagnostic mode", () => {
    const {shots} = hearthOptions(["--out", "demo", "--held-orbit", "2.94"]);
    assert.equal(new Set(shots.map(s => s.name)).size, shots.length);
    assert.equal(shots.find(s => s.name === "held-cinema").camera.orbit, 2.94);
    for (const s of shots) {
        assert.equal(nativeArgs(s).includes("--hearth"), s.hearth);
        const info = {...s, width, height, samples, fuel: !s.cut, hearth: s.hearth && !s.mode,
            scatter: s.scatter && !s.mode, refraction: s.refraction && !s.mode};
        verifyState(info, s);
        assert.throws(() => verifyState({...info, hearth: !info.hearth}, s));
    }
});

test("compare the same angles and rotate the measured burn variants", () => {
    const {shots, plan, probes, pair} = hearthOptions(["--out", "demo", "--mode", "timing"]);
    assert.equal(shots.length, 0);
    assert.equal(probes.length, 3);
    assert.equal(plan.length, 9);
    for (const probe of probes) {
        const trials = plan.filter(s => s.variant === probe.name);
        assert.equal(trials.length, 3);
        for (const trial of trials) assert.deepEqual(trial.input, probe);
    }
    assert.equal(new Set([plan[0], plan[3], plan[6]].map(p => p.variant)).size, 3);
    const timings = plan.map(({variant, trial}) => ({variant, trial, gpu: {p95: 2}, submit: {p95: 1}}));
    assert.equal(pair(timings).length, 3);
    const candidate = timings.find(t => t.variant === "cinema");
    candidate.gpu.p95 += 4.01;
    assert.equal(pair(timings)[0].deltas[1].withinBudget, false);
    candidate.gpu.p95 -= .02;
    candidate.submit.p95 += .501;
    assert.equal(pair(timings)[0].deltas[1].withinBudget, false);
    assert.throws(() => pair(timings.slice(1)), /Unpaired/);
});


test("water A/B keeps the same shore camera and step count", () => {
    const {shots, plan, probes, pair} = waterOptions(["--out", "demo", "--mode", "all", "--shore", "--held-orbit", "1.18"]);
    assert.equal(shots.find(s => s.name === "held-pool").camera.orbit, 1.18);
    assert.equal(new Set(shots.map(s => s.name)).size, shots.length);
    for (const s of shots) {
        const args = nativeArgs(s);
        assert.equal(args.includes("--water"), s.water);
        assert.equal(args[args.indexOf("--target-y") + 1], "0.025");
        const info = {...s, width, height, samples, fuel: !s.cut, hearth: !s.mode, water: s.water && !s.mode,
            scatter: !s.mode, refraction: !s.mode};
        verifyState(info, s);
        assert.throws(() => verifyState({...info, water: !info.water}, s));
    }
    assert.equal(probes.length, 2);
    assert.deepEqual(plan.map(t => t.variant), ["reference","pool","pool","reference","reference","pool"]);
    for (const trial of plan) assert.deepEqual(trial.input, probes.find(s => s.name === trial.variant));
    const timings = plan.map(({variant, trial}) => ({variant, trial, gpu: {p95: 2}, submit: {p95: 1}}));
    assert(pair(timings).every(p => p.deltas[0].withinBudget));
    timings[1].gpu.p95 += 4.01;
    assert.equal(pair(timings)[0].deltas[0].withinBudget, false);
    assert.throws(() => pair(timings.slice(1)), /Unpaired/);
});
