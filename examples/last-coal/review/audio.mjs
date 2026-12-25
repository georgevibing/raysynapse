// Exercise the live controls and the real MP3 decoder with browser output muted.
import assert from "node:assert/strict";
import {createRequire} from "node:module";
import {resolve} from "node:path";
import {fingerprints, serve} from "./players.mjs";

// Playwright serializes this function into the page before the player starts.
// The analyser is a parallel tap. The mixer still feeds the speakers.
function observeAudio() {
    const contexts = [], meters = [];
    window.AudioContext = new Proxy(AudioContext, {
        construct(target, args) {
            const context = Reflect.construct(target, args);
            contexts.push(context);
            return context;
        }
    });
    window.AudioWorkletNode = new Proxy(AudioWorkletNode, {
        construct(target, args) {
            const node = Reflect.construct(target, args);
            const meter = new AnalyserNode(node.context, {fftSize: 8192});
            node.connect(meter);
            meters.push(meter);
            return node;
        }
    });
    window.mix = () => {
        const samples = new Float32Array(8192);
        meters.at(-1)?.getFloatTimeDomainData(samples);
        const state = window.inspectSound?.() ?? {};
        return {
            states: contexts.map(context => context.state),
            rms: Math.sqrt(samples.reduce((sum, x) => sum + x*x, 0) / samples.length),
            files: state.files, failed: state.failed, problems: state.problems,
            levels: Object.fromEntries((state.voices ?? []).filter(voice => voice.heard).map(voice => [voice.sound, voice.db]))
        };
    };
}

const require = createRequire(import.meta.url);
const {chromium} = require(process.env.VIEWER_PLAYWRIGHT ?? "@playwright/test");
const root = resolve("out/coal-web/player");
const server = await serve(root, fingerprints("web", root));
let browser;
try {
    browser = await chromium.launch({channel: process.env.VIEWER_CHANNEL ?? "chrome", args: [
        "--mute-audio", "--enable-unsafe-webgpu", "--force-high-performance-gpu",
        "--use-angle=" + (process.platform === "win32" ? "d3d11" : "metal")
    ]});
    const page = await browser.newPage({reducedMotion: "no-preference"});
    const errors = [], requests = [];
    page.on("pageerror", error => errors.push(error.message));
    await page.addInitScript(observeAudio);
    // Test the recording handoff without downloading the remote video.
    await page.route("**/*.mp4", route => route.abort());
    let failures = 0;
    await page.route("**/*.mp3", route => {
        const name = new URL(route.request().url()).pathname;
        requests.push(name);
        if (name === "/audio/score.mp3" && failures < 2) {
            failures++;
            return route.fulfill({status: 503, body: ""});
        }
        return route.continue();
    });
    const sound = page.locator("#sound");
    const mode = async (value, label) => {
        assert.equal(await sound.getAttribute("data-mode"), String(value));
        assert.equal((await sound.locator("span").textContent()).trim(), label);
    };
    const mix = () => page.evaluate(() => window.mix());
    const playing = () => page.waitForFunction(() => {
        const {states, rms, levels} = window.mix();
        return states.at(-1) === "running" && rms > .005 && levels.score > -40 && levels.fire > -40;
    });
    const silent = () => page.waitForFunction(() => window.mix().rms === 0);
    await page.goto(server.url);
    await page.waitForFunction(() => document.querySelector("output").value.includes("Live") ||
        document.querySelector("#error").textContent);
    assert.equal(await page.locator("#error").textContent(), "");
    await mode(0, "Sound off");
    assert.deepEqual(requests, []);
    assert.deepEqual((await mix()).states, []);

    await sound.click();
    await sound.getByText("Retry sound").waitFor();
    await mode(0, "Retry sound");
    assert.equal(requests.filter(path => path === "/audio/score.mp3").length, 2);
    assert.deepEqual((await mix()).states, ["closed"]);
    assert.equal(await page.locator("#error").textContent(), "");

    requests.length = 0;
    await sound.click();
    await playing();
    await mode(1, "Fire + music");
    const first = await mix();
    assert.deepEqual([first.files, first.failed, first.problems], [4, 0, []]);
    assert.deepEqual(first.states, ["closed", "running"]);
    assert.deepEqual(requests.slice().sort(), ["embers", "fire", "score", "wind"].map(x => "/audio/" + x + ".mp3"));

    await page.locator("input[type=range]").press("End");
    await page.waitForFunction(calm => window.mix().levels.wind > calm + 6, first.levels.wind);
    await page.locator("#pause").click();
    await silent();
    await page.locator("#pause").click();
    await playing();
    await page.keyboard.press("r");
    await page.waitForFunction(calm => window.mix().levels.wind < calm + 3, first.levels.wind);
    await playing();
    assert.equal(Object.keys((await mix()).levels).length, 4, "Restart plays each track once");

    await page.keyboard.press("m");
    await mode(2, "Fire only");
    await page.waitForFunction(() => {
        const {levels, rms} = window.mix();
        return !(levels.score > -60) && levels.fire > -40 && levels.embers > -50 && rms > .002;
    });
    await sound.click();
    await mode(0, "Sound off");
    await silent();
    await page.keyboard.press("m");
    await playing();
    await mode(1, "Fire + music");
    assert.equal(requests.length, 4, "Controls downloaded the loops again");

    await page.locator("summary").click();
    await page.locator("#watch").click();
    await page.locator("video").waitFor();
    await page.waitForFunction(() => window.mix().states.join() === "closed,closed");
    assert.deepEqual(errors, []);
    console.log("Live audio passed lazy load, retry, wind, pause, restart, modes and recording handoff.");
    console.log("Levels in decibels", first.levels, "RMS", first.rms);
} finally {
    await browser?.close();
    await server.close();
}
