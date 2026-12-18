import assert from "node:assert/strict";
import {test} from "node:test";
import {readFileSync} from "node:fs";
import {join} from "node:path";
import {PNG} from "pngjs";
import {captures, difference, height, measured, nativeArgs, nativeInfo, nativeRows, pairedTrials, schedule,
        slab, slabCodes, timeline, timing, verifyState, width} from "./checks.mjs";
import {replay, serve} from "./players.mjs";
import {options} from "./run.mjs";
import {compareMesh} from "./mesh.mjs";

function triangle() {
    return {
        vertices: new Float32Array([
            0,0,0, 0,1,0, 0,0, .7,.6,.5,2,
            0,0,1, 0,1,0, 0,1, .7,.6,.5,2,
            1,0,0, 0,1,0, 1,0, .7,.6,.5,2
        ]),
        indices: new Uint32Array([0,1,2])
    };
}

test("mesh check tolerates small roundoff and reports the first shifted vertex", () => {
    const a = triangle(), b = triangle();
    b.vertices[13] += .00009;
    assert(compareMesh(a,b).pass);
    b.vertices[13] += .00002;
    const result = compareMesh(a,b);
    assert.equal(result.pass,false);
    assert.equal(result.movedVertices,1);
    assert.equal(result.firstMoved.id,1);
    assert(Math.abs(result.maxPositionMm - .11) < 1e-6);
});

test("mesh check verifies topology, normals, UVs, colors and materials", () => {
    const a = triangle(), b = triangle();
    b.indices.reverse();
    assert.equal(compareMesh(a,b).indexMismatches,2);
    assert(!compareMesh(a,b).pass);
    for (const [channel, delta] of [[3,.01],[7,.0002],[10,.0002],[11,1]]) {
        const c = triangle();
        c.vertices[24 + channel] += delta;
        assert(!compareMesh(a,c).pass);
    }
});

test("mesh check rejects malformed data before reporting a pass", () => {
    const a = triangle(), b = triangle();
    assert.throws(() => compareMesh(a,{...b, vertices:b.vertices.slice(12)}), /Vertex count/);
    assert.throws(() => compareMesh(a,{...b, indices:b.indices.slice(1)}), /Index count/);
    b.indices[0] = 3;
    assert.throws(() => compareMesh(a,b), /Out-of-range index/);
    b.indices[0] = 0;
    b.vertices[28] = 0;
    assert.throws(() => compareMesh(a,b), /Invalid normal/);
    b.vertices[28] = NaN;
    assert.throws(() => compareMesh(a,b), /Non-finite/);
});

function plate() {
    const image = new PNG({width,height});
    for (let y = 0; y < height; ++y) {
        const first = 4*y*width;
        image.data.fill(Buffer.from([153,102,64,255]), first, first + 2*width);
        image.data.fill(Buffer.from([83,51,27,255]), first + 2*width, first + 4*width);
    }
    return image;
}

test("slab checks both limits on every pixel to one UNORM code", () => {
    assert.deepEqual(slabCodes(0), [153,102,64]);
    assert.deepEqual(slabCodes(2), [83,51,27]);
    const image = plate();
    image.data[0]++;
    image.data[2*width]--;
    assert.equal(slab(image).failedPixels, 0);
    image.data[image.data.length-2] -= 2;
    assert.deepEqual(slab(image), {
        expected:[[153,102,64],[83,51,27]], maximum:2, failedPixels:1
    });
});

test("the foreground filter transmits the blocker and stops the rear emitter", () => {
    const image = plate();
    const [left,right] = [[93,62,39,255],[6,14,25,255]];
    for (let y=0;y<height;y++) {
        const first=4*y*width;
        image.data.fill(Buffer.from(left),first,first+2*width);
        image.data.fill(Buffer.from(right),first+2*width,first+4*width);
    }
    assert.equal(slab(image,true).maximum,0);
    image.data[2*width] = left[0];
    assert.equal(slab(image,true).failedPixels,1);
});

test("comparison uses decoded RGB, reports spatial error and rejects a different resolution", () => {
    const a = plate();
    const b = PNG.sync.read(PNG.sync.write(a, {filterType: 1}));
    assert.equal(difference(a,b).maximum, 0);
    b.data[4*(width*20+33)+1] -= 5;
    const d = difference(a,b);
    assert.equal(d.maximum, 5);
    assert.equal(d.aboveOne, 1);
    assert.equal(d.p99, 0);
    assert.deepEqual(d.worst, {x:33,y:20});
    assert.equal(d.mae, 5/(3*width*height));
    assert.equal(d.rmse, Math.sqrt(25/(3*width*height)));
    assert.throws(() => difference(a, {...b, height: 10}), /height/);
});

test("identical inputs across APIs, one-based gust, cutoff and optional unseen angle", () => {
    const shots = captures();
    const find = name => shots.find(x => x.name === name);
    assert(!find("held"));
    assert.equal(find("off").mode,4);
    assert.equal(find("hidden").mode,1);
    assert.deepEqual(nativeArgs(find("high")), nativeArgs(find("high-repeat")));
    assert.deepEqual(nativeArgs(find("off")), nativeArgs(find("off-repeat")));
    assert(nativeArgs(find("linear")).includes("--linear"));
    assert.equal(timeline(find("cut")).filter(s => s.fuel).length,119);
    const pulse = timeline({...find("gust"),tick: 160});
    assert.equal(pulse[99].wind,0);
    assert(Math.abs(pulse[123].wind-1.55)<1e-6);
    assert.equal(pulse[147].wind,0);
    assert.equal(captures(-1.25).at(-1).camera.orbit, -1.25);
    assert.throws(() => captures(NaN));
});

test("native metadata rejects a changed mode, tick, sample count or camera", () => {
    const high = captures().find(s => s.name === "high");
    const state = {samples:4, tick:100, mode:0, highOrder:true, camera:high.camera, exposure:1, fuel:true};
    const log = "NVIDIA GeForce RTX 4090 | 229124 triangles | 1672x941 4x MSAA\r\nReview " +
        JSON.stringify(state) + "\r\n";
    const info = nativeInfo(log);
    verifyState(info,high);
    assert.equal(info.triangles,229124);
    for (const change of [{mode:1},{tick:99},{samples:1},{camera:{...high.camera,orbit:1}}])
        assert.throws(() => verifyState({...info,...change},high));
    assert.throws(() => nativeInfo("Adapter only"));
    assert.throws(() => nativeInfo(log.replace("4x MSAA","1x MSAA")));
});

test("rotated trial order, no abbreviated qualification", () => {
    const plan = schedule(3);
    assert.deepEqual(plan.map(t => t.variant), [
        "high","linear","off", "linear","off","high", "off","high","linear"
    ]);
    assert(plan.every(t => t.input.tick===420));
    assert.throws(() => schedule(2));
    assert.throws(() => schedule(3.1));
    assert.throws(() => options(["--api","web"]));
    assert.throws(() => options(["--out","demo","--mode","timing","--held-orbit","2"]));
    assert.equal(options(["--out","demo","--mode","all"]).plan.length,9);
    assert.deepEqual(options(["--out","demo","--api","native"]).apis,["native"]);
});

test("native times are summed per row before percentiles", () => {
    const header = "simulation_ms,opaque_ms,volume_ms,submit_ms\r\n";
    const rows = nativeRows(header+"1,2,4,0.5\r\n".repeat(measured));
    const stats = timing(rows);
    assert.equal(stats.gpu.p95,7);
    const empty = Array.from({length:measured}, () => [0,2,2,1]);
    assert.throws(() => timing(empty));
    assert(timing(empty,true).timesWithinLimits);
    assert.equal(stats.display.p95,6);
    assert.equal(stats.submit.p99,.5);
    assert.equal(stats.timesWithinLimits,true);
    assert.throws(() => nativeRows(header+"1,2,,5"));
    assert.throws(() => timing(nativeRows(header+"1,2,X,0.5\n".repeat(measured))));
    assert.throws(() => timing(rows.slice(1)));
    assert.throws(() => timing(Array.from({length:measured}, () => [1,1,1,1])));
    assert.throws(() => timing(Array.from({length:measured}, () => [1,1,2])));
});

test("worst-percentile and stall limits use exact boundary semantics", () => {
    const rows = Array.from({length:measured}, () => [1,15,16.67,4]);
    for(let i=0;i<4;i++) rows[i]=[1,16,19.999,8];
    assert(timing(rows).timesWithinLimits);
    for(let i=0;i<4;i++) rows[i][2]=20;
    assert.equal(timing(rows).timesWithinLimits,false);
    rows[0][2]=34;
    rows[1][3]=35;
    assert.deepEqual(timing(rows).stalls,[{tick:61,gpu:34,submit:8},{tick:62,gpu:20,submit:35}]);
});

test("paired deltas are within-trial differences even when order rotates", () => {
    const records = schedule().map(({trial,variant}) => {
        const n = trial * 5 + {high: 3, linear: 2, off: 1}[variant];
        return {trial,variant,gpu:{p95:n,p99:n+1},submit:{p95:n/2,p99:n}};
    });
    const deltas = pairedTrials(records);
    assert.equal(deltas.length, 3);
    assert(deltas.every(x => x.highMinusOff.gpuP95 === 2 &&
                            x.highMinusLinear.submitP95 === .5));
    assert.throws(() => pairedTrials(records.slice(1)), /Unpaired/);
});

test("ephemeral loopback server serves only selected files and closes", async () => {
    const dir=import.meta.dirname;
    const server=await serve(dir, {"checks.mjs":"unused"});
    try {
        const r=await fetch(new URL("checks.mjs?manual",server.url));
        assert.equal(r.status,200);
        assert.equal(r.headers.get("cross-origin-embedder-policy"),"require-corp");
        assert.equal(await r.text(), readFileSync(join(dir,"checks.mjs"),"utf8"));
        assert.equal((await fetch(new URL("run.mjs",server.url))).status,404);
        assert.equal((await fetch(new URL("checks.mjs",server.url),{method:"POST"})).status,404);
    } finally {
        await server.close();
    }
    await assert.rejects(fetch(server.url));
});

test("browser maps timestamps once after all draws, never for a probe or capture", async () => {
    const input = schedule()[0].input;
    for (const kind of ["trial","capture","probe"]) {
        let draws = 0, visible = 0, completed = 0, maps = 0;
        const api = {
            set() {},
            draw(advance, show) {
                assert.equal(advance, true);
                ++draws;
                if (show) ++visible;
            },
            wait: async () => {completed = draws;},
            info: () => ({tick: draws, timers:true, active:true}),
            readTimings: async () => {
                ++maps;
                assert.equal(completed,420);
                return Array(completed).fill([1,2,3,.1]);
            }
        };
        const result = await replay({input,kind,sequence:timeline(input)},api,() => "");
        assert.equal(result.info.tick,420);
        assert.equal(visible,kind==="capture" ? 1 : 420);
        assert.equal(maps,kind==="trial" ? 1 : 0);
    }
    const missing = {info: () => ({timers:false})};
    await assert.rejects(replay({kind:"trial"},missing), /timestamp queries/);
});
