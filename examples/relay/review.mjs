// Hardware checks for Relay. Set RELAY_PLAYWRIGHT to the installed Playwright module.
import { createRequire } from 'node:module';
import { serveRelay } from './serve.mjs';
import { readFileSync, mkdirSync, writeFileSync } from 'node:fs';
import { resolve, join } from 'node:path';
import assert from 'node:assert/strict';
const require = createRequire(import.meta.url);
const {chromium}=require(process.env.RELAY_PLAYWRIGHT || 'playwright');
const {PNG}=require('pngjs');
const [player, folder, mode]=process.argv.slice(2);
assert(player && folder && ['capture','ui','on','off','uncached'].includes(mode),'node review.mjs PLAYER NEW_FOLDER capture|ui|on|off|uncached');
const root=resolve(player), dst=resolve(folder);
mkdirSync(dst);
const probes=readFileSync(new URL('../../raysynapse/sample/benchmark.js',import.meta.url),'utf8')+'\nexport {trackPayload,timingProbe};';
let truncate=false;
const server=serveRelay(root,(path,res)=>{
  if(path==='favicon.ico') res.writeHead(204).end();
  else if(path==='test.html') res.writeHead(200,{'Content-Type':'text/html'}).end('<canvas id="view" width="1672" height="941"></canvas>');
  else if(path==='probes.mjs') res.writeHead(200,{'Content-Type':'text/javascript'}).end(probes);
  else if(truncate && path==='relay.rig') res.end('SKIN0001');
  else return false;
  return true;
});
await new Promise(ok=>server.listen(0,'127.0.0.1',ok));
const host='http://127.0.0.1:'+server.address().port;
const w=1672,h=941;
let browser;
try {
  browser=await chromium.launch({channel:'chromium',headless:true,args:['--disable-background-timer-throttling','--disable-renderer-backgrounding','--force-high-performance-gpu']});
  const page=await browser.newPage({viewport:{width:w,height:h},deviceScaleFactor:1});
  page.setDefaultTimeout(7500);
  const errors=[];
  page.on('pageerror',e=>{errors.push(e.message);console.error(e.message);});
  page.on('console',item=>{if(item.type()==='error') console.error(item.text());});
  if(mode==='ui'){
    await page.goto(host+'/index.html');
    await page.evaluate(()=>window.ready);
    const press=key=>page.keyboard.press(key);
    const wait=async s=>{await page.waitForFunction(t=>document.querySelector('#status-text').textContent.includes(t),s); console.log(s);};
    const shot=async n=>page.screenshot({path:join(dst,n+'.png')});
    await wait('relay.rig / Call');
    await press('r'); await press('j'); await press('j'); await wait('paused');
    await shot('ui');
    await press('c');await wait('Uncached');await press('c');
    await press('Space'); await wait('Reply');
    await press('p');await wait('paused');
    await press('Shift+u');await wait('Reply paused');await shot('kept-ui');
    await press('1');await wait('Low');
    await press('2');await wait('High');
    await press('Backquote'); await wait('Flight');
    await press('Backquote');
    truncate=true;
    await press('u');await wait('Kept relay.rig');await shot('warning');
    truncate=false;
    await press('Tab');await wait('spare.rig / Call');await shot('spare-ui');
    await press('Tab');await wait('relay.rig / Call');
    await page.setViewportSize({width:980,height:600});
    await press('b');await wait('Lamp off');await shot('narrow');
    assert.deepEqual(await page.evaluate(()=>window.errors),[]);
  }else{
    await page.goto(host+'/test.html');
    const device = await page.evaluate(async mode=>{
      const {default:create}=await import('./relay.js');
      const {timingProbe,trackPayload,captureProbe}=await import('./probes.mjs');
      const canvas=document.querySelector('canvas'), a=await navigator.gpu.requestAdapter({powerPreference:'high-performance'});
      if(!a || a.info.isFallbackAdapter!==false) throw Error('Hardware WebGPU required');
      const timed=mode!=='capture';
      const gpu=await a.requestDevice({requiredFeatures:timed?['timestamp-query']:[]});
      const errors=[];
      gpu.addEventListener('uncapturederror',e=>errors.push(e.error.message));
      const m=await create({canvas,preinitializedWebGPUDevice:gpu});
      const capture=captureProbe(gpu,canvas);
      const timing=timed && timingProbe(gpu,false), payload=trackPayload(gpu);
      const status=()=>m.UTF8ToString(m._status());
      function check(ok){if(!ok||errors.length) throw Error(errors.join(' ') || status());}
      const load=window.loadFile=async (i,bad=false,keep=false)=>{
        const file=i?'spare.rig':'relay.rig';
        m.FS.writeFile('/'+file,bad?new TextEncoder().encode('SKIN0001'):new Uint8Array(await (await fetch(file)).arrayBuffer()));
        const start=performance.now();
        check(!!(keep?m._loadRig(i,1):m._load(i))!==bad);
        return performance.now()-start;
      };
      check(m._init(canvas.width,canvas.height));
      await load(0);
      window.keep=()=>m._loadRig(0,1);
      window.hold=(code,down)=>check(m._key(code,down));
      window.look=(dx,dy)=>m._look(dx,dy);
      window.key=code=>{check(m._key(code,1));check(m._key(code,0));};
      if(mode==='off') window.key(66);
      if(mode==='uncached') window.key(67);
      const initial=m._writes();
      window.count=()=>m._writes()-initial;
      window.frame=async(dt=0,copy=false)=>{
        const t=performance.now();
        const ok=m._frame(dt,canvas.width,canvas.height);
        const cpuMs=performance.now()-t;
        check(ok);
        const pixels=copy?capture():null;
        await gpu.queue.onSubmittedWorkDone();
        const wallMs=performance.now()-t;
        const row=timed?{...await timing(),videoBytes:payload(),writes:m._writes(),cpuMs,wallMs}:{};
        check(true);
        return copy?{...await pixels,status:status()}:row;
      };
      const {vendor,architecture,description,isFallbackAdapter}=a.info;
      return {vendor,architecture,description,isFallbackAdapter};
    },mode);
    console.log(device);
    function save(stem,out){
      const data=Buffer.from(out.rgba,'base64');
      assert.equal(data.length,w*h*4);
      writeFileSync(join(dst,stem+'.png'),PNG.sync.write({width:w,height:h,data}));
      console.log(stem,out.status);
    }
    if(mode==='capture'){
      const shot=async (stem,keys=[])=>save(stem,await page.evaluate(keys=>{keys.forEach(window.key);return window.frame(0,true);},keys));
      await shot('start');await shot('pressed',[76,76]);await shot('dark',[66]);
      await page.evaluate(async()=>{window.key(66); await window.loadFile(0,true);});
      await shot('rejected');await shot('low',[49]);await shot('returned',[50]);await page.evaluate(async()=>{window.key(192);window.hold(87,1);await window.frame(.04);window.hold(87,0);});
      await shot('forward');await page.evaluate(()=>window.look(7,3));await shot('flight');
      await shot('orbit',[192]);await shot('transition',[32]);
      for(const take of ['blend','reload']){
        if(take==='reload')await page.evaluate(()=>[82,76,76,32].forEach(window.key));
        for(let i=1;i<=27;i++){
          await page.evaluate(()=>window.frame(1/60));
          if(i===6&&take==='reload'){
            await shot('before-reload');
            console.log('Reload ms',await page.evaluate(()=>window.loadFile(0,false,true)));
          }
          if(i%3===0||i===7)await shot(take+'-'+i);
        }
      }
      await shot('interrupted',[32,32,80]);
      assert.equal(await page.evaluate(()=>window.keep()),0);
      await shot('kept');
      await page.evaluate(()=>window.loadFile(1));await shot('spare');
      await page.evaluate(()=>window.loadFile(0));await shot('restored');
    }else{
      save('proof',await page.evaluate(async()=>{for(let i=0;i<11;++i)await window.frame(1/60); return window.frame(1/60,true);}));
      const writes=await page.evaluate(()=>window.count());
      console.log('12 ticks',writes,'vertex updates');
      assert(writes>0 && (mode==='uncached'?writes===12:writes<12),'Wrong update path');
      if(process.argv[5]!=='--proof'){
      const rows=await page.evaluate(async()=>{
        const rows=[];
        window.key(82);
        for(let i=0;i<420;i++) {
          const row=await window.frame(1/60);
          if(i>=60)rows.push(row);
        }
        return rows;
      });
      writeFileSync(join(dst,'frames.json'), JSON.stringify({device,rows}));
      }
    }
  }
  assert.deepEqual(errors,[]);
}finally{
  await browser?.close();
  server.close();
}
