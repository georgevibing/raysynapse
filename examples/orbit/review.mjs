// SPDX-License-Identifier: MIT
// Hardware check. Run from the repository root with Node 24.
import {strict as assert} from "node:assert"
import {once} from "node:events"
import {createReadStream, mkdirSync, readdirSync, writeFileSync} from "node:fs"
import {createServer} from "node:http"
import {createRequire} from "node:module"
import {extname, join, resolve} from "node:path"
import {parseArgs} from "node:util"
import {confirmAdapter, observe} from "../game/measure/webgpu.mjs"

const {values} = parseArgs({options:{
    help:{type:"boolean"}, adapter:{type:"string"}, out:{type:"string"},
    player:{type:"string", default:"out/orbit-web/player"}
}})
if (values.help || !values.adapter || !values.out) {
    console.error("node examples/orbit/review.mjs --adapter 4090 --out out/reef-check [--player folder]")
    process.exit(values.help ? 0 : 2)
}
const root = resolve(values.player), out = resolve(values.out)
const files = readdirSync(root, {withFileTypes:true}).filter(x => x.isFile()).map(x => x.name)
assert(files.includes("orbit.wasm") && files.includes("orbit.data"), "Build the page with make orbit-web")
const types = {".html":"text/html",".wasm":"application/wasm",".js":"text/javascript",".mjs":"text/javascript"}
const server = createServer((req, res) => {
    const file = new URL(req.url, "http://127.0.0.1").pathname.slice(1) || "index.html"
    if (!files.includes(file) || req.method !== "GET") return res.writeHead(404).end()
    res.writeHead(200, {"Content-Type":types[extname(file)] || "application/octet-stream"})
    createReadStream(join(root, file)).on("error", () => res.destroy()).pipe(res)
})
const require = createRequire(import.meta.url)
const {chromium} = require(process.env.PLAYWRIGHT_PATH || "playwright")
mkdirSync(resolve(out, ".."), {recursive:true})
mkdirSync(out)
let browser
const errors = []
try {
    server.listen(0, "127.0.0.1")
    await once(server, "listening")
    const url = "http://127.0.0.1:" + server.address().port + "/"
    browser = await chromium.launch({channel:"chromium", args:[
        "--enable-unsafe-webgpu", "--force-high-performance-gpu", "--disable-background-timer-throttling",
        ...(process.platform === "win32" ? ["--use-angle=d3d11"] : [])
    ]})
    const cdp = await browser.newBrowserCDPSession()
    const page = await browser.newPage({viewport:{width:1280, height:720}})
    page.on("pageerror", e => errors.push(e.message))
    page.on("console", m => { if (m.type() === "error") errors.push(m.text()) })
    await page.addInitScript(observe, {probe:false, check:false})
    const report = {browser:browser.version()}
    async function route(options, done, name) {
        await page.goto(url + options)
        await page.waitForFunction(ok => [ok, "failed"].includes(window.tidalRelay?.state), done, {timeout:60000})
        const [status, info] = await page.evaluate(() => [window.tidalRelay, window.measureShift.info])
        assert.equal(status.state, done, status.error)
        report[name] = {status, card:confirmAdapter((await cdp.send("SystemInfo.getInfo")).gpu, info, values.adapter)}
        await page.screenshot({path:join(out, name + ".png")})
        return status
    }
    const {game} = await route("?smoke=560", "smoke-done", "reef")
    assert(game.rescued > 0 && game.spawned > 100 && game.orthographic)
    assert(game.streamAdds > game.streamCapacity && game.streamReplacements && game.streamRemoves && game.streamMapBatches)
    assert(game.streamPeakBytes <= game.streamBudget)
    assert.equal(game.flex, 0)
    assert.equal(game.samples, 4)
    const {game: crossing} = await route("?flex&msaa1&smoke=900", "smoke-done", "crossing")
    assert.equal(crossing.flex, 1, "The reference fins must accept both projected marks")
    assert.equal(crossing.samples, 1)
    assert(crossing.totalRescued > 0 && crossing.streamReplacements && crossing.streamMapBatches)
    assert(crossing.streamPeakBytes <= crossing.streamBudget)
    const {soak} = await route("?soak=4", "soak-done", "soak")
    assert(soak.game.streamReplacements && soak.game.streamMapBatches)
    await route("?flex&msaa4", "playing", "launch")
    const until = fn => page.waitForFunction(fn, null, {timeout:8000})
    await page.keyboard.press("Enter")
    await until(() => window.tidalRelay.game.phase === "play")
    await page.keyboard.press("Backquote")
    await until(() => window.tidalRelay.game.flying)
    await page.setViewportSize({width:720,height:920})
    await page.keyboard.down("KeyW")
    const f = await page.evaluate(() => window.tidalRelay.frames)
    await page.waitForFunction(n => window.tidalRelay.frames >= n + 15, f)
    await page.keyboard.up("KeyW")
    await page.screenshot({path:join(out,"fly.png")})
    await page.keyboard.press("Backquote")
    await until(() => !window.tidalRelay.game.flying && window.tidalRelay.game.orthographic)
    await page.keyboard.press("KeyR")
    await until(() => window.tidalRelay.game.tide === 1)
    await page.screenshot({path:join(out,"resume.png")})
    await page.close()
    // Isolate the intentional 404 from the normal gameplay error checks.
    const recovery = await browser.newPage({viewport:{width:1280, height:720}})
    const result = report.recovery = {requests:0}
    recovery.on("pageerror", e => errors.push(e.message))
    recovery.on("request", request => {
        if (request.url() === url + "orbit.data") ++result.requests
    })
    await recovery.route(url + "orbit.data", route => route.fulfill({status:404}), {times:1})
    await recovery.goto(url)
    await recovery.waitForFunction(() => window.tidalRelay?.state === "failed")
    result.error = await recovery.evaluate(() => window.tidalRelay.error)
    assert.match(result.error, /orbit\.data.*404/)
    const reload = recovery.locator("#failure #reload")
    assert(await reload.isVisible(), "A missing package must offer Reload")
    await recovery.screenshot({path:join(out, "missing-orbit-data.png")})
    await Promise.all([recovery.waitForEvent("domcontentloaded"), reload.click()])
    await recovery.waitForFunction(() => window.tidalRelay?.state === "failed" ||
        (window.tidalRelay?.state === "playing" && window.tidalRelay.frames > 0))
    const player = await recovery.evaluate(() => window.tidalRelay)
    assert.equal(player.state, "playing", player.error)
    assert.equal(result.requests, 2, "Expected exactly one package request per launch")
    result.ok = true
    assert.deepEqual(errors, [])
    writeFileSync(join(out,"report.json"), JSON.stringify(report,null,2))
    console.log(report.reef.card.name, report.browser, game.spawned, "spawns,", game.streamReplacements, "replacements. Free flight, resize and restart OK.")
} finally {
    if (errors.length) console.error(errors.slice(0,4))
    await browser?.close()
    server.close()
}
