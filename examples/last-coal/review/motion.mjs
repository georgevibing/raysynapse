// Replay the same simulation ticks as the Windows --sequence command.
// Recording measures image differences, never playback speed.
import assert from "node:assert/strict";
import {createHash} from "node:crypto";
import {mkdirSync, readFileSync} from "node:fs";
import {resolve, join} from "node:path";
import {parseArgs} from "node:util";
import {difference, width, height} from "./checks.mjs";
import {fingerprints, json, webSession} from "./players.mjs";
import {pixels} from "./run.mjs";

const usage = "node examples/last-coal/review/motion.mjs --native NATIVE_SEQUENCE --out FRESH [--web PLAYER] [--film]";
const {values} = parseArgs({options: {native: {type:"string"}, out: {type:"string"},
    web: {type:"string"}, film: {type:"boolean"}, help: {type:"boolean"}}});
if (values.help) {
    console.log(usage);
    process.exit(0);
}
assert(values.native && values.out, usage);
const destination = resolve(values.out);
const root = resolve(values.web ?? "out/coal-web/player");
const files = fingerprints("web", root);
const frames = [];
const lead = values.film ? 120 : 0;
const count = values.film ? 540 : 360;
mkdirSync(destination);
json(join(destination, "inputs.json"), {files, width, height, samples: 4, seed: 42, lead, ticks: lead + 2 * count});
await webSession(root, files, destination, false, async (browser, url) => {
    const page = await browser.newPage({viewport: {width, height}, deviceScaleFactor: 1});
    const errors = [];
    page.on("pageerror", e => errors.push(e.message));
    try {
        await page.goto(url + "?manual&clean&hearth&scatter&refraction" + (values.film ? "&film&water" : ""));
        await page.waitForFunction(() => window.coal || document.querySelector("#error").textContent);
        if (lead) await page.evaluate(async lead => {
            for (let t = 1; t <= lead; t++) {
                window.coal.draw(true, false, t);
                if (t % 8 === 0) await window.coal.wait();
            }
        }, lead);
        for (let frame = 1; frame <= count; ++frame) {
            const state = await page.evaluate(async frame => {
                const c = window.coal;
                if (!c) throw Error(document.querySelector("#error").textContent);
                c.draw(true, false, frame * 2 - 1);
                c.draw(true, true, frame * 2);
                await c.wait();
                await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
                return c.info();
            }, frame + lead / 2);
            assert.equal(state.tick, lead + 2 * frame);
            assert.equal(state.fuel, values.film ? frame < 465 : frame <= 293);
            assert.equal(state.water, !!values.film);
            assert.equal(state.samples, 4);
            assert.equal(state.vendor, "nvidia");
            assert.equal(state.fallback, false);
            assert(state.active && state.hearth && state.scatter && state.refraction);
            assert.deepEqual(errors, []);
            const name = "coal-" + frame;
            const png = await page.screenshot({path:join(destination, name + ".png")});
            const data = difference(pixels(values.native, name), pixels(destination, name));
            const sha = bytes => createHash("sha256").update(bytes).digest("hex");
            const web = sha(png);
            assert.notEqual(web, frames.at(-1)?.web, "Repeated browser frame " + frame);
            frames.push({frame, state, data, web, native: sha(readFileSync(join(values.native, name + ".png")))});
            if (frame % 30 === 0) console.log(frame, "frames");
        }
    } finally {
        await page.close();
    }
});
assert.deepEqual(fingerprints("web", root), files, "Player changed during capture");
json(join(destination, "frames.json"), frames);
const worst = frames.reduce((a,b) => a.data.mae > b.data.mae ? a : b);
console.log("Largest frame mean absolute difference", worst.frame, worst.data);
