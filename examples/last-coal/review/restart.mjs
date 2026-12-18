// Compare live restarts with first entry, including previously allocated state.
import assert from "node:assert/strict";
import {createRequire} from "node:module";
import {resolve} from "node:path";
import {PNG} from "pngjs";
import {difference, width, height} from "./checks.mjs";
import {fingerprints, serve} from "./players.mjs";

const require = createRequire(import.meta.url);
const {chromium} = require(process.env.VIEWER_PLAYWRIGHT ?? "@playwright/test");
const root = resolve("out/coal-web/player");
const server = await serve(root, fingerprints("web", root));
let browser;
try {
    browser = await chromium.launch({channel: "chromium", args: [
        "--enable-unsafe-webgpu", "--force-high-performance-gpu", "--use-angle=d3d11"
    ]});
    for (const [slots, dense] of [[0,false], [1,false], [1024,false], [65536,false], [256,true]]) {
        const page = await browser.newPage({viewport: {width, height}});
        const query = "?manual&clean&time&particles=" + slots + (dense ? "&dense" : "");
        await page.goto(server.url + query);
        await page.waitForFunction(() => window.coal || document.querySelector("#error").textContent);
        const info = await page.evaluate(() => {
            if (!window.coal) throw Error(document.querySelector("#error").textContent);
            return window.coal.info();
        });
        assert.equal(info.capacity, slots);
        assert.equal(info.ordered, !dense);
        assert.equal(info.fallback, false);
        const frame = async restarted => {
            const state = await page.evaluate(async reset => {
                const c = window.coal;
                if (reset) {
                    c.set({wind: -1.5, fuel: false, camera: {orbit: 3}});
                    for (let i=0; i<10; i++) c.draw();
                    c.reset();
                }
                for (let i=reset ? 1 : 0; i<100; i++) {
                    c.draw(true, i===0 || i===99);
                    if (i%10===9) await c.wait();
                }
                const times = await c.readTimings();
                return {...c.info(), rows: times?.length, error: document.querySelector("#error").textContent};
            }, restarted);
            assert.equal(state.error, "");
            assert(state.active && state.fuel && state.tick===100);
            if (state.timers) assert.equal(state.rows, 2);
            return PNG.sync.read(await page.screenshot());
        };
        const before = await frame(false);
        const after = await frame(true);
        assert.equal(difference(before, after).maximum, 0, "Restart changed pixels");
        console.log(slots, dense ? "dense" : "ordered", info.vendor, "exact tick 100");
        await page.close();
    }
    // An edge miss during deployment and an interrupted material request
    // should recover once. Permanent failures must expose the recording.
    for (const persistent of [false, true]) {
        const page = await browser.newPage({viewport: {width, height}});
        let shaders = 0, textures = 0;
        await page.route("**/screenVS.wgsl", route => {
            shaders++;
            if (persistent || shaders === 1) return route.fulfill({status: 503, body: ""});
            return route.continue();
        });
        if (!persistent) {
            await page.route("**/coal.bin", route => ++textures === 1
                ? route.abort("connectionreset") : route.continue());
        }
        await page.goto(server.url + "?manual");
        await page.waitForFunction(() => window.coal || document.querySelector("#error").textContent);
        assert.equal(shaders, 2);
        if (persistent) {
            assert.match(await page.locator("#error").textContent(), /Missing shader screenVS/);
            assert(await page.locator("#fallback").isVisible());
            assert(await page.locator("footer").isHidden());
            assert(await page.locator("details").isHidden());
        } else {
            assert.equal(textures, 2);
            assert(await page.evaluate(() => window.coal?.info().active));
            assert(await page.locator("#fallback").isHidden());
        }
        await page.close();
    }
    console.log("Transient requests recovered. Persistent failure offered the recording.");
} finally {
    await browser?.close();
    await server.close();
}
