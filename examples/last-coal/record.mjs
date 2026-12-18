// Record the same 60 Hz controls through either player. A fresh directory
// protects previous takes. Keep all readbacks outside timing runs.
import {mkdirSync, writeFileSync} from "node:fs"
import {join, resolve} from "node:path"
import {spawnSync} from "node:child_process"
import {createRequire} from "node:module"
import {fingerprints, serve} from "./review/players.mjs"

const [api, folder] = process.argv.slice(2)
if (!["web","native"].includes(api) || !folder) {
    throw Error("Use node examples/last-coal/record.mjs native|web out/NAME")
}
const target = resolve(folder)
const root = resolve("out/coal-" + api + "/player")
const files = fingerprints(api,root)
if (api === "native") {
    const result = spawnSync(join(root,"last-coal.exe"),["--sequence",target], {stdio:"inherit"})
    if (result.error) throw result.error
    if (result.status !== 0) throw Error("Recording failed")
} else {
    const {chromium} = createRequire(import.meta.url)(process.env.VIEWER_PLAYWRIGHT || "@playwright/test")
    mkdirSync(target)
    const server = await serve(root,files)
    let browser
    try {
        browser = await chromium.launch({channel:"chromium",args:["--force-high-performance-gpu"]})
        const page = await browser.newPage({viewport:{width:1672,height:941},deviceScaleFactor:1})
        await page.goto(server.url+"?manual&clean")
        await page.waitForFunction(()=>window.coal||document.querySelector("#error").textContent)
        for(let i=1;i<=360;i++) {
            await page.evaluate(async frame => {
                if(!window.coal || !coal.info().active) throw Error(document.querySelector("#error").textContent)
                coal.draw(true,false,frame*2-1)
                coal.draw(true,true,frame*2)
                await coal.wait()
            },i)
            await page.screenshot({path:join(target,"coal-"+i+".png")})
        }
    } finally {
        await browser?.close()
        await server.close()
    }
}
writeFileSync(join(target,"take.json"), JSON.stringify({api,files,frames:360,fps:30,width:1672,height:941},null,2)+"\n",{flag:"wx"})
