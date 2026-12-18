// Exercise the live controls and the real MP3 decoder with browser output muted.
import assert from "node:assert/strict";
import {createRequire} from "node:module";
import {resolve} from "node:path";
import {fingerprints, serve} from "./players.mjs";

// Playwright serializes this function into the page before the player starts.
// The analyser is a parallel tap. The original bus still feeds the destination.
function observeAudio() {
    const contexts = [], sources = [], gains = new WeakMap();
    let bus, meter;
    window.AudioContext = new Proxy(AudioContext, {
        construct(target, args) {
            const context = Reflect.construct(target, args);
            contexts.push(context);
            return context;
        }
    });
    const connect = AudioNode.prototype.connect;
    AudioNode.prototype.connect = function (target, ...args) {
        const result = connect.call(this, target, ...args);
        if (target === this.context.destination) {
            bus = this;
            meter = this.context.createAnalyser();
            connect.call(bus, meter);
        }
        if (this instanceof AudioBufferSourceNode) gains.set(this, target.gain);
        return result;
    };
    const start = AudioBufferSourceNode.prototype.start;
    AudioBufferSourceNode.prototype.start = function (...args) {
        start.apply(this, args);
        const [when = 0, offset = 0] = args;
        const layer = {source: this, when, offset, ended: false};
        sources.push(layer);
        this.addEventListener("ended", () => { layer.ended = true; });
    };
    window.mix = () => {
        const samples = new Float32Array(meter?.fftSize ?? 0);
        meter?.getFloatTimeDomainData(samples);
        const live = sources.filter(layer => !layer.ended);
        return {
            states: contexts.map(context => context.state),
            bus: bus?.gain.value,
            rms: meter ? Math.sqrt(samples.reduce((sum, x) => sum + x*x, 0) / samples.length) : 0,
            count: sources.length,
            cuedTogether: live.every(layer => layer.when === live[0].when && layer.offset === 0),
            loops: live.map(({source}) => [source.buffer.duration, source.buffer.sampleRate,
                source.buffer.numberOfChannels, source.loop]).sort(([a], [b]) => a - b),
            gains: Object.fromEntries(live.map(({source}) => [source.buffer.duration, gains.get(source).value]))
        };
    };
}

const require = createRequire(import.meta.url);
const {chromium} = require(process.env.VIEWER_PLAYWRIGHT ?? "@playwright/test");
const root = resolve("out/coal-web/player");
const server = await serve(root, fingerprints("web", root));
let browser;
try {
    browser = await chromium.launch({channel: "chrome", args: [
        "--mute-audio", "--enable-unsafe-webgpu", "--force-high-performance-gpu", "--use-angle=d3d11"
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
    const playing = () => page.waitForFunction(() => {
        const {states, rms, gains} = window.mix();
        return states.at(-1) === "running" && rms > .001 && gains[52] > .1 && gains[32] > .01;
    });
    const silent = () => page.waitForFunction(() => {
        const {states, bus} = window.mix();
        return states.at(-1) === "suspended" && bus < .02;
    });
    const loops = [23, 29, 32, 52].map(seconds => [seconds, 48000, 2, true]);
    await page.goto(server.url);
    await page.waitForFunction(() => document.querySelector("output").value.includes("Live") ||
        document.querySelector("#error").textContent);
    assert.equal(await page.locator("#error").textContent(), "");
    await mode(0, "Sound off");
    assert.deepEqual(requests, []);
    assert.deepEqual(await page.evaluate(() => window.mix().states), []);

    await sound.click();
    await sound.getByText("Retry sound").waitFor();
    await mode(0, "Retry sound");
    assert.equal(requests.filter(path => path === "/audio/score.mp3").length, 2);
    assert.deepEqual(await page.evaluate(() => window.mix().states), ["closed"]);
    assert.equal(await page.locator("#error").textContent(), "");

    requests.length = 0;
    await sound.click();
    await playing();
    await mode(1, "Fire + music");
    const first = await page.evaluate(() => window.mix());
    assert.deepEqual(first.loops, loops);
    assert(first.cuedTogether);
    assert.deepEqual(first.states, ["closed", "running"]);
    assert.deepEqual(requests.slice().sort(), ["embers", "fire", "score", "wind"].map(x => "/audio/" + x + ".mp3"));

    await page.locator("input[type=range]").press("End");
    await page.waitForFunction(() => window.mix().gains[29] > .35);
    await page.locator("#pause").click();
    await silent();
    await page.locator("#pause").click();
    await playing();
    assert.equal(await page.evaluate(() => window.mix().count), 4, "Resume restarted the loops");
    await page.keyboard.press("r");
    await page.waitForFunction(() => {
        const {count, loops, gains} = window.mix();
        return count === 8 && loops.length === 4 && gains[29] < .12;
    });
    await playing();
    const restarted = await page.evaluate(() => window.mix());
    assert.deepEqual(restarted.loops, loops);
    assert(restarted.cuedTogether);

    await page.keyboard.press("m");
    await mode(2, "Fire only");
    await page.waitForFunction(() => {
        const {gains, rms} = window.mix();
        return gains[52] < .0001 && gains[32] > .01 && gains[23] > .01 && rms > .001;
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
    assert.deepEqual(await page.evaluate(() => window.mix().states), ["closed", "closed"]);
    assert.deepEqual(errors, []);
    console.log("Live audio passed lazy load, retry, wind, pause, restart, modes and recording handoff.");
    console.log("Initial stereo loops (seconds, Hz, channels, loop)", first.loops, "bus RMS", first.rms);
} finally {
    await browser?.close();
    await server.close();
}
