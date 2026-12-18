// Serve the player locally before running. The output folder must be new.
import {createRequire} from "node:module";
import assert from "node:assert/strict";
import {mkdirSync,readFileSync} from "node:fs";
import {join} from "node:path";
const {chromium}=createRequire(import.meta.url)(process.env.VIEWER_PLAYWRIGHT??"@playwright/test");
const [url,dir,flag]=process.argv.slice(2);
assert(url&&dir,"node examples/particle-lab/review.mjs URL NEW_FOLDER [--gpu]");
const hardware=flag==="--gpu";
mkdirSync(dir);
const browser=await chromium.launch({channel:"chromium",args:hardware?
  ["--enable-unsafe-webgpu","--use-angle=d3d11","--force-high-performance-gpu"]:["--disable-gpu","--disable-features=WebGPU"]});
try {
  if(hardware){
    const cdp=await browser.newBrowserCDPSession();
    const device=(await cdp.send("SystemInfo.getInfo")).gpu.devices[0];
    console.log(device.deviceString,browser.version());
    assert.match(device.deviceString,/NVIDIA.*4090/i);
    await cdp.detach();
  }
  const page=await browser.newPage({viewport:{width:1366,height:850},reducedMotion:"reduce"});
  const errors=[];
  page.on("pageerror",e=>{errors.push(e.message);console.error(e.message);});
  page.on("console",m=>{if(m.type()==="error") console.error(m.text());});
  page.setDefaultTimeout(7500);
  await page.goto(url);
  const has=(id,contains)=>page.waitForFunction(([key,value])=>
    document.getElementById(key).textContent.includes(value),[id,contains]);
  const settle=()=>page.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(()=>done()))));
  const shot=async(name)=>{await settle();await page.screenshot({path:join(dir,name+".png")});};
  const pixels=()=>page.locator("#cpu").evaluate(async el=>{
    const data=el.getContext("2d").getImageData(0,0,el.width,el.height).data;
    if(!data.some(v=>v>0)) throw Error("Particle preview was cleared");
    const bytes=await crypto.subtle.digest("SHA-256",data);
    return Array.from(new Uint8Array(bytes)).join("-");
  });
  await has("status","Paused");
  await has("time","2.00 s");
  console.log(await page.textContent("#stats"));
  assert.match(await page.textContent("#stats"),/^[1-9]\d* live · [1-9]\d* hits/);
  const image=await pixels();
  await shot("desktop");
  assert.equal(await pixels(),image,"First frame must survive the initial resize notification");
  await page.selectOption("#recipe","rain");
  await shot("rain");
  assert.notEqual(await pixels(),image);
  assert.match(await page.textContent("#stats"),/[1-9]\d* hits/);
  await page.selectOption("#recipe","point");
  await settle();
  assert.equal(await pixels(),image,"Changing recipe must reset source history");
  const download=page.waitForEvent("download");
  await page.click("#save");
  const path=await (await download).path();
  const recipe=readFileSync(path);
  const upload=data=>page.setInputFiles("#file",{name:"setup.json",mimeType:"application/json",buffer:data});
  await upload(Buffer.from("{}"));
  await has("message","Import failed");
  assert.equal(await pixels(),image);
  await page.click("#step");
  await has("time","2.02");
  assert.notEqual(await pixels(),image);
  await page.click("#contact");
  await has("stats","· 0 hits");
  assert.notEqual(await pixels(),image);
  await upload(recipe);
  await settle();
  assert.equal(await pixels(),image,"JSON replay must match");
  await page.focus("#mid");
  await page.keyboard.press("Home");
  await settle();
  assert.notEqual(await pixels(),image);
  await page.click("#reset");
  await page.focus("#view");
  await page.keyboard.press("Backquote");
  await has("hint","WASD");
  await page.keyboard.press("Backquote");
  await has("hint","Drag");
  await page.click("#restart");
  await has("stats","0 live");
  await page.click("#play");
  await has("status","Live");
  await page.waitForTimeout(500);
  await page.click("#play");
  await has("status","Paused");
  await page.click("#reset");
  await has("time","2.00");
  await page.reload();
  await has("time","2.00");
  await page.setViewportSize({width:390,height:844});
  await shot("mobile");
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.setViewportSize({width:1366,height:850});
  if(!hardware) await page.addInitScript(()=>Object.defineProperty(navigator,"gpu",{value:undefined}));
  if(!hardware){await page.reload();await has("time","2.00");}
  await page.selectOption("#backend","gpu");
  if(hardware){
    await has("stats","GPU sorted");
    await shot("gpu");
    await page.selectOption("#recipe","rain");
    await shot("gpu-rain");
    await page.selectOption("#recipe","point");
    await settle();
    assert(await page.isDisabled("#trail"));
    await page.click("#step");
    await has("time","2.02");
    await page.selectOption("#backend","cpu");
    await has("stats","live");
    assert.equal(await pixels(),image,"CPU must recover after GPU");
  }else{
    await has("message","Using CPU");
    assert.equal(await page.inputValue("#backend"),"cpu");
  }
  assert.deepEqual(errors,[]);
  console.log("Recipe, replay, keyboard, mobile, backend and recovery passed.");
} finally { await browser.close(); }
