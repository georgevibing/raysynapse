// Capture ordered skin-probe frames from a built web player on hardware WebGPU.
// Writes cpu-<i>.png, gpu-<i>.png, browser.json and adapter-<mode>.json, then
// check the result with: node examples/skin-probe/check.mjs <destination> [--motion]
import assert from "node:assert/strict";
import {existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync} from "node:fs";
import {createServer} from "node:http";
import {createRequire} from "node:module";
import {isAbsolute, join, relative, resolve, sep} from "node:path";

const usage = `Usage: node examples/skin-probe/capture.mjs <player directory> <new output directory> [--motion] [--adapter "4090"] [--headed]
Then:  node examples/skin-probe/check.mjs <new output directory> [--motion]`;
const width = 640, height = 360, frames = 7;
const mime = {".html": "text/html", ".js": "text/javascript", ".wasm": "application/wasm",
              ".data": "application/octet-stream"};

function parse(argv) {
    const out = {positional: [], motion: false, headed: false, adapter: undefined};
    for (let i = 0; i < argv.length; ++i) {
        const a = argv[i];
        if (a === "--motion") out.motion = true;
        else if (a === "--headed") out.headed = true;
        else if (a === "--adapter" && i + 1 < argv.length && argv[i + 1]) out.adapter = argv[++i];
        else if (a.startsWith("--")) throw Error("Unknown option " + a);
        else out.positional.push(a);
    }
    if (out.positional.length !== 2) throw Error("Expected a player directory and an output directory");
    return out;
}

const json = (path, data) => writeFileSync(path, JSON.stringify(data, null, 2) + "\n", {flag: "wx"});

function within(promise, ms, label) {
    let timer;
    return Promise.race([promise, new Promise((_, fail) => {
        timer = setTimeout(() => fail(Error(label + " timed out after " + ms + " ms")), ms);
    })]).finally(() => clearTimeout(timer));
}

// Serve only the allowlisted player files on loopback. Nothing is written to the build.
async function serve(root) {
    const files = new Map(["index.html", "skin-probe.js", "skin-probe.wasm", "skin-probe.data"]
        .filter(name => existsSync(join(root, name)) && statSync(join(root, name)).isFile())
        .map(name => ["/" + name, name]));
    for (const name of ["index.html", "skin-probe.js", "skin-probe.wasm"])
        assert(files.has("/" + name), "Missing " + name + " in " + root);
    const server = createServer((req, res) => {
        const path = req.url.split("?")[0];
        if (req.method === "GET" && path === "/favicon.ico") return res.writeHead(204).end();
        const name = files.get(path);
        if (req.method !== "GET" || !name) return res.writeHead(404).end();
        let body;
        try { body = readFileSync(join(root, name)); } catch { return res.writeHead(404).end(); }
        res.writeHead(200, {"Content-Type": mime[name.slice(name.lastIndexOf("."))],
                            "Content-Length": body.length, "Cache-Control": "no-store"}).end(body);
    });
    await new Promise((ok, fail) => server.once("error", fail).listen(0, "127.0.0.1", ok));
    return {
        url: "http://127.0.0.1:" + server.address().port + "/index.html",
        close: () => new Promise(done => { server.close(done); server.closeAllConnections(); })
    };
}

function pngSize(path) {
    const b = readFileSync(path);
    assert(b.length >= 24 && b.toString("latin1", 12, 16) === "IHDR", "Not a PNG: " + path);
    return [b.readUInt32BE(16), b.readUInt32BE(20)];
}

async function capture(browser, url, destination, mode, motion) {
    const page = await browser.newPage({viewport: {width: 800, height: 600}, deviceScaleFactor: 1});
    page.setDefaultTimeout(60_000);
    const errors = [];
    page.on("pageerror", e => errors.push("Page: " + e.message));
    page.on("crash", () => errors.push("Page crashed"));
    page.on("console", m => {
        // Unrelated browser warnings, such as ignored power preferences, are not failures.
        if (m.type() === "error" || (m.type() === "warning" && /validation|device.*lost|\binvalid\b/i.test(m.text())))
            errors.push("Console: " + m.text());
    });
    const check = async () => {
        const reported = await within(page.evaluate(() => window.errors), 10_000, mode + " error check");
        const all = [...errors, ...reported];
        assert.deepEqual(all, [], mode + " page error. " + all.join("; "));
    };
    try {
        const query = mode === "cpu" ? (motion ? "?cpu&motion" : "?cpu") : (motion ? "?motion" : "");
        await page.goto(url + query, {waitUntil: "load", timeout: 30_000});
        const info = await within(page.evaluate(() => window.ready), 60_000, mode + " startup");
        await check();
        assert.equal(info?.mode, mode, "Page reported mode " + info?.mode);
        assert.equal(info.isFallbackAdapter, false, "Hardware WebGPU required, got fallback or unknown adapter");
        json(join(destination, "adapter-" + mode + ".json"), {query, ...info});
        for (let i = 0; i < frames; ++i) {
            await within(page.evaluate(i => window.skinProbe.draw(i), i), 30_000, mode + " frame " + i);
            await check();
            const path = join(destination, mode + "-" + i + ".png");
            await page.locator("#probe").screenshot({path, animations: "disabled", timeout: 30_000});
            const [w, h] = pngSize(path);
            assert(w === width && h === height, path + " is " + w + "x" + h + ", expected " + width + "x" + height);
        }
        await check();
        return info;
    } finally {
        await page.close().catch(() => {});
    }
}

async function main() {
    const options = parse(process.argv.slice(2));
    const root = resolve(options.positional[0]);
    const destination = resolve(options.positional[1]);
    assert(existsSync(root) && statSync(root).isDirectory(), "Player directory not found: " + root);
    const inside = relative(root, destination);
    assert(inside.split(sep)[0] === ".." || isAbsolute(inside), "Output must be outside the player directory");
    mkdirSync(destination, {recursive: true});
    assert.equal(readdirSync(destination).length, 0, "Destination is not empty: " + destination);

    const {chromium} = createRequire(import.meta.url)(process.env.VIEWER_PLAYWRIGHT ?? "@playwright/test");
    const server = await serve(root);
    let browser;
    try {
        browser = await chromium.launch({channel: "chromium", headless: !options.headed, timeout: 60_000, args: [
            "--enable-unsafe-webgpu", "--use-angle=d3d11", "--force-high-performance-gpu",
            "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
            "--disable-backgrounding-occluded-windows"
        ]});
        const cdp = await browser.newBrowserCDPSession();
        const {gpu} = await within(cdp.send("SystemInfo.getInfo"), 30_000, "SystemInfo.getInfo");
        await cdp.detach();
        const active = gpu.devices.find(d => d.active) ?? gpu.devices[0];
        json(join(destination, "browser.json"), {
            version: browser.version(), motion: options.motion, adapterFilter: options.adapter ?? null,
            active: active ?? null, devices: gpu.devices
        });
        const name = active?.deviceString ?? "";
        if (options.adapter)
            assert(name.toLowerCase().includes(options.adapter.toLowerCase()),
                   "Active GPU \"" + name + "\" does not match --adapter \"" + options.adapter + "\"");
        for (const mode of ["cpu", "gpu"]) {
            const info = await capture(browser, server.url, destination, mode, options.motion);
            console.log(mode + ": " + [info.vendor, info.architecture, info.description].filter(Boolean).join(" "));
        }
    } finally {
        try {
            await browser?.close();
        } finally {
            await server.close();
        }
    }
    console.log("Captured " + frames + " CPU and GPU frames in " + destination);
    console.log("Check: node examples/skin-probe/check.mjs " + JSON.stringify(destination) +
                (options.motion ? " --motion" : ""));
}

main().catch(error => {
    console.error(error?.message ?? error);
    if (/Expected a player|Unknown option/.test(error?.message ?? "")) console.error(usage);
    else console.error("Artifacts, if any, were kept for review.");
    process.exitCode = 1;
});
