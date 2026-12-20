// SPDX-License-Identifier: MIT
// node examples/meridian/replay.mjs <generated game> <new output> windows|web [frames]
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import assert from 'node:assert/strict';

const [folder, output, target, total='7200'] = process.argv.slice(2);
assert(target === 'windows' || target === 'web');
const web = target === 'web', frames = Number(total);
const player = resolve(folder, 'out', target, 'player');
mkdirSync(output);
let server, browser, url;
async function start() {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise(resolve => {
    const s = createServer().listen(0, '127.0.0.1', () => {
      const p = s.address().port;
      s.close(() => resolve(p));
    });
  });
  server = spawn(process.execPath,[join(import.meta.dirname,'../../website/serve.mjs'),String(port),player]);
  url = 'http://127.0.0.1:' + port;
  browser = await chromium.launch({ channel:'chromium', args:['--enable-unsafe-webgpu','--force-high-performance-gpu',
    '--disable-frame-rate-limit','--disable-gpu-vsync',...(process.platform==='win32'?['--use-angle=d3d11']:[])] });
}
async function bench(tier,width,height,debug) {
  const name=tier+'-'+width+(debug?'-debug':'');
  const save=(ext,s)=>writeFileSync(join(output,name+'.'+ext),s);
  let lines, device, timing;
  if (!web) {
    const result=spawnSync(join(player,'playtest.exe'),['--smoke',total,'--quality',tier,'--size',width+'x'+height,
      ...(debug?['--debug']:[])],{encoding:'utf8',timeout:600000,maxBuffer:16000000,windowsHide:true});
    save('log',result.stdout+'\n'+result.stderr);
    assert.equal(result.status,0,String(result.error)+' '+result.stderr.slice(-300));
    lines=result.stdout.split(/\r?\n/);
    device=lines.find(s=>s.includes('RTX 4090'));
    assert(device && !/D3D12 (ERROR|WARNING)|CORRUPTION/i.test(result.stderr+result.stdout));
  } else {
    const page=await browser.newPage({viewport:{width,height},deviceScaleFactor:1});
    lines=[];
    const errors=[];
    await page.addInitScript(()=>{
      const old=navigator.gpu.requestAdapter.bind(navigator.gpu);
      navigator.gpu.requestAdapter=async opt=>{
        const adapter=await old(opt);
        if (!adapter) return adapter;
        const {vendor,architecture,description}=adapter.info;
        window.gpuName=vendor+' '+architecture+' '+description;
        const get=adapter.requestDevice.bind(adapter);
        adapter.requestDevice=async desc=>{
          const dev=await get(desc);
          dev.addEventListener('uncapturederror',e=>console.error(e.error.message));
          return dev;
        };
        return adapter;
      };
    });
    page.on('console',m=>{ lines.push(m.text()); if(m.type()==='error')errors.push(m.text()); });
    page.on('pageerror',e=>errors.push(String(e)));
    try {
      await page.goto(url+'/?smoke='+frames+'&quality='+tier);
      await page.waitForFunction(()=>['done','failed'].includes(window.game?.state),null,{timeout:600000});
      const result=await page.evaluate(()=>[window.gpuName,game.state,game.error,game.timing]);
      [device,,,timing]=result;
      assert.equal(result[1],'done',result[2]);
      assert.match(device,/nvidia lovelace|RTX 4090/i);
      assert.deepEqual(errors.slice(0,4),[]);
    } finally {save('log',lines.join('\n')); await page.close();}
  }
  const rows=lines.filter(x=>x.startsWith('meridian ')).map(x=>x.split(' ').slice(1).map(Number));
  assert.equal(rows.length,frames);
  rows.forEach((r,i)=>{
    assert.equal(r[0],i);
    assert(r.every(Number.isFinite));
    assert.equal(r[10],rows[0][10]);
  });
  if(frames===7200) {
    assert.equal(rows[1579][6],0);
    assert.equal(rows[1580][6],1);
    assert(rows[3500][5]<-22 && rows.at(-1)[5]>16);
  }
  const samples=rows.slice(60).map(r=>r[3]).sort((a,b)=>a-b);
  const j={name,device,frames,actual:rows[0].slice(1,3),bytes:rows[0][10],first:rows[0][3],
    median:samples[samples.length>>1],p99:samples[Math.floor(.99*samples.length)],worst:samples.at(-1),timing};
  console.log(JSON.stringify(j));save('json',JSON.stringify(j,null,2));
}
try {
  if (web) await start();
  for (const tier of ['high','medium','low']) {
    for(const [w,h] of [[1672,941],[1920,1080]]) await bench(tier,w,h,false);
    if(!web)await bench(tier,1672,941,true);
  }
} finally { await browser?.close();server?.kill(); }
