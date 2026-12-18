import assert from "node:assert/strict";
import {spawnSync} from "node:child_process";
import {createHash} from "node:crypto";
import {createReadStream, readFileSync, readdirSync, writeFileSync} from "node:fs";
import {createServer} from "node:http";
import {createRequire} from "node:module";
import {extname, join} from "node:path";
import {pipeline} from "node:stream";
import {width, height, nativeArgs, nativeInfo, nativeRows, timeline, warm, measured} from "./checks.mjs";

export function json(path, data) {
    writeFileSync(path, JSON.stringify(data, null, 2) + "\n", {flag: "wx"});
}

const mime = {
    ".html": "text/html", ".js": "text/javascript", ".mjs": "text/javascript",
    ".mp3": "audio/mpeg", ".bin": "application/octet-stream", ".wgsl": "text/plain", ".wasm": "application/wasm"
};

export function fingerprints(api, root) {
    const files = readdirSync(root, {withFileTypes: true}).filter(d => d.isFile()).map(d => d.name);
    const entries = files.filter(name => name === "coal.bin" || (api === "native" ?
        name === "last-coal.exe" || name.endsWith(".dxil") :
        ["index.html", "player.mjs", "sound.mjs", "last-coal.js", "last-coal.wasm"].includes(name) || name.endsWith(".wgsl")));
    for (const track of ["fire", "embers", "wind", "score"]) entries.push("audio/" + track + ".mp3");
    assert(entries.includes(api === "native" ? "last-coal.exe" : "player.mjs"), "Missing built player in " + root);
    return Object.fromEntries(entries.map(name => [
        name, createHash("sha256").update(readFileSync(join(root, name))).digest("hex")
    ]));
}

// Bind only to loopback and serve only the recorded build files.
export async function serve(root, files) {
    const paths = new Map(Object.keys(files).map(name => ["/" + name, name]));
    const server = createServer((req, res) => {
        const name = paths.get(req.url.split("?")[0]);
        if (req.method !== "GET" || !name || !mime[extname(name)]) return res.writeHead(404).end();
        res.writeHead(200, {
            "Content-Type": mime[extname(name)], "Cache-Control": "no-store",
            "Cross-Origin-Opener-Policy": "same-origin", "Cross-Origin-Embedder-Policy": "require-corp"
        });
        pipeline(createReadStream(join(root, name)), res, () => {});
    });
    await new Promise((ok, fail) => server.once("error", fail).listen(0, "127.0.0.1", ok));
    return {
        url: "http://127.0.0.1:" + server.address().port + "/index.html",
        close: () => new Promise(resolve => {
            server.close(resolve);
            server.closeAllConnections();
        })
    };
}

export function native(root, destination) {
    return (input, name, kind) => {
        const args = nativeArgs(input);
        if (kind !== "trial") args.push("--capture", join(destination, name + ".png"));
        const csv = join(destination, name + ".csv");
        if (kind !== "capture") args.push("--benchmark", csv);
        const result = spawnSync(join(root, "last-coal.exe"), args, {
            windowsHide: true, encoding: "utf8", timeout: 240_000
        });
        writeFileSync(join(destination, name + ".log"), (result.stdout ?? "") + (result.stderr ?? ""),
                      {flag: "wx"});
        if (result.error) throw result.error;
        assert.equal(result.status, 0, "Native player failed. See " + name + ".log");
        const info = nativeInfo(result.stdout);
        assert(/NVIDIA.*4090/i.test(info.adapter), "Expected RTX 4090, got " + info.adapter);
        return {info, rows: kind === "trial" ? nativeRows(readFileSync(csv, "utf8")) : undefined};
    };
}

// Serialized by Playwright. Keep the loop self-contained so tests can
// supply a CPU stand-in without opening a browser or touching the GPU.
export async function replay({input, sequence, kind}, api = window.coal,
                             error = () => document.querySelector("#error").textContent) {
    if (!api) throw Error(error());
    if (kind !== "capture" && !api.info().timers)
        throw Error("WebGPU timestamp queries unavailable");
    api.set(input);
    for (let i = 0; i < sequence.length; ++i) {
        api.set(sequence[i]);
        api.draw(true, kind !== "capture" || i + 1 === sequence.length);
        // Bound queue depth without mapping GPU resources or crossing CDP.
        if (i % 6 === 5) await api.wait();
    }
    await api.wait();
    if (input.recoverOptics) {
        const before = api.info();
        if (kind !== "capture" || !before.scatter || !before.refraction)
            throw Error("Recovery needs both optics in an untimed capture");
        api.set({scatter: false, refraction: false});
        api.draw(false, true);
        await api.wait();
    }
    const rows = kind === "trial" ? await api.readTimings() : undefined;
    if (error() || !api.info().active) throw Error(error() || "Device lost");
    return {info: {...api.info(), recovered: !!input.recoverOptics}, rows};
}

async function webRun(browser, url, destination, input, name, kind) {
    const page = await browser.newPage({viewport: {width, height}, deviceScaleFactor: 1});
    const errors = [];
    page.on("pageerror", e => errors.push(e.message));
    try {
        const timed = kind !== "capture";
        await page.goto(url + "?manual&clean" + (timed ? "&time" : ""));
        await page.waitForFunction(() => window.coal || document.querySelector("#error").textContent,
                                   undefined, {timeout: 30_000});
        const data = await page.evaluate(replay, {input, sequence: timeline(input), kind});
        assert.deepEqual(errors, [], "Web player error. " + errors.join(" "));
        if (kind !== "trial") {
            await page.screenshot({path: join(destination, name + ".png")});
        } else {
            json(join(destination, name + "-raw.json"), data.rows);
            assert.equal(data.rows?.length, warm + measured, "Incomplete browser timestamps");
            data.rows = data.rows.slice(warm);
        }
        assert.equal(data.info.vendor, "nvidia", "Expected an NVIDIA WebGPU adapter");
        assert.equal(data.info.fallback, false, "Fallback WebGPU adapter or unknown fallback status");
        return data;
    } finally {
        await page.close();
    }
}

export function withWeb(root, files, destination, headed, run) {
    return webSession(root, files, destination, headed, (browser, url) =>
        run((input, name, kind) => webRun(browser, url, destination, input, name, kind)));
}

export async function webSession(root, files, destination, headed, run) {
    const require = createRequire(import.meta.url);
    const {chromium} = require(process.env.VIEWER_PLAYWRIGHT ?? "@playwright/test");
    const server = await serve(root, files);
    let browser;
    try {
        browser = await chromium.launch({channel: "chromium", headless: !headed, args: [
            "--enable-unsafe-webgpu", "--use-angle=d3d11", "--force-high-performance-gpu",
            "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
            "--disable-backgrounding-occluded-windows"
        ]});
        const cdp = await browser.newBrowserCDPSession();
        const {gpu} = await cdp.send("SystemInfo.getInfo");
        await cdp.detach();
        json(join(destination, "browser.json"), {version: browser.version(), devices: gpu.devices});
        const active = gpu.devices[0]?.deviceString ?? "";
        assert(/NVIDIA.*4090/i.test(active), "Expected RTX 4090 on Chromium, got " + active);
        await run(browser, server.url);
    } finally {
        try {
            await browser?.close();
        } finally {
            await server.close();
        }
    }
}
