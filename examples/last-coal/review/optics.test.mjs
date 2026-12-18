import assert from "node:assert/strict";
import test from "node:test";
import {height, nativeArgs, timeline, verifyState, width} from "./checks.mjs";
import {replay} from "./players.mjs";
import {opticsOptions, pair} from "./optics.mjs";

test("plume pairs isolate a raised view across 24 gust ticks", () => {
    const plan = opticsOptions(["--out","demo","--plume"]);
    assert.equal(plan.shots.length,48);
    for(let i=0;i<48;i+=2){
        const [off,on]=plan.shots.slice(i,i+2);
        assert.equal(off.tick,116+i/2);
        assert.equal(off.camera.elevation,.54);
        assert.equal(off.refraction,false);
        assert.equal(off.scatter,false);
        assert.equal(on.name,"refraction-"+off.tick);
        assert.deepEqual(on,{...off,name:on.name,refraction:true});
    }
    assert.throws(()=>opticsOptions(["--out","demo","--plume","--mode","timing"]));
    assert.throws(()=>opticsOptions(["--out","demo","--plume","--held-orbit","2"]));
});

test("native and web probes select the same optical flags and diagnostic controls", () => {
    const config = opticsOptions(["--out", "demo", "--held-orbit", "1.2"]);
    assert.equal(config.plan.length, 0);
    assert.equal(config.shots.find(s => s.name === "held-both").camera.orbit, 1.2);
    for (const s of config.shots) {
        const args = nativeArgs(s);
        assert.equal(args.includes("--scatter"), s.scatter);
        assert.equal(args.includes("--refraction"), s.refraction);
        assert.equal(args.includes("--recover-optics"), !!s.recoverOptics);
        const active = s.mode === 0 && !s.recoverOptics;
        const info = {...s, width, height, samples: 4, fuel: true, recovered: !!s.recoverOptics,
            scatter: s.scatter && active, refraction: s.refraction && active};
        verifyState(info, s);
        assert.throws(() => verifyState({...info, scatter: !info.scatter}, s));
        assert.throws(() => verifyState({...info, refraction: !info.refraction}, s));
    }
    assert.throws(() => opticsOptions(["--out", "demo", "--reference"]));
    assert.throws(() => opticsOptions(["--out", "demo", "--reference", "old", "--mode", "timing"]));
});

test("camera and tick are fixed while recovery redraws both optics off", async () => {
    const input = opticsOptions(["--out", "demo"]).shots.find(s => s.recoverOptics);
    const state = {tick: 0, active: true};
    const frames = [];
    const api = {
        set: ({scatter, refraction}) => {
            if (scatter !== undefined) state.scatter = scatter;
            if (refraction !== undefined) state.refraction = refraction;
        },
        draw(advance, show) {
            if (advance) state.tick++;
            if (show) frames.push({...state});
        },
        info: () => state,
        wait: async () => {}
    };
    const result = await replay({input, sequence: timeline(input), kind: "capture"}, api, () => "");
    assert.equal(result.info.recovered, true);
    assert.deepEqual(frames.map(f => [f.tick, f.scatter, f.refraction]),
        [[100, true, true], [100, false, false]]);
});

test("timing probes exercise all switches and alternate four full workloads", () => {
    const {plan, probes, shots} = opticsOptions(["--out", "demo", "--mode", "timing"]);
    assert.equal(shots.length, 0);
    assert.equal(probes.length, 4);
    assert.equal(plan.length, 12);
    assert.deepEqual(plan.slice(0, 4).map(t => t.variant), ["baseline", "scatter", "refraction", "both"]);
    assert.deepEqual(plan.slice(4, 8).map(t => t.variant), ["both", "refraction", "scatter", "baseline"]);
    const records = plan.map(({trial, input, variant}) => {
        assert.equal(input.tick, 420);
        assert.deepEqual(input, probes.find(p => p.name === variant));
        const n = trial * 10 + Number(input.scatter) + 2 * Number(input.refraction);
        return {trial, variant, gpu: {p95: n, p99: n + 1}, submit: {p95: n / 2, p99: n}};
    });
    for (const row of pair(records)) assert.deepEqual(row.deltas.map(d => d.gpuP95), [1, 2, 3]);
    assert.throws(() => pair(records.slice(1)), /Unpaired optics/);
});
