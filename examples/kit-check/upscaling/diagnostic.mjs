// SPDX-License-Identifier: MIT
// Uses the GPU and downloads no package. See README.md for the two builds.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { extname, isAbsolute, join, relative, resolve, sep } from 'node:path';
import * as checks from './diagnostic-checks.mjs';
import {PREPARATION,preparationWait} from './preparation.mjs';

const root = resolve(import.meta.dirname, '../../..');
const args = process.argv.slice(2), options = { player: 'out/upscaling-diagnostic/player', current: 'out/starter-web/player', base: 'out/base/starter-player', out: 'out/upscaling-1d/browser', part: 'all', effect: '' };
for (let at=0; at<args.length; ++at) {
  const key=args[at].replace(/^--/,'');
  if(!(key in options) || !args[at+1]) throw Error('Usage: diagnostic.mjs [--player folder] [--current folder] [--base folder] [--out folder] [--part all|absent|off|sizes|faults|samples|effects] [--effect name,name]');
  options[key]=args[++at];
}
// Parts do not depend on each other. Run them one at a time, one of them measures. Each works for well under a
// minute; absent also waits until its two starters have built every program.
const part=options.part;delete options.part;
const wantedEffects=options.effect;delete options.effect;
if(!['all','absent','off','sizes','faults','samples','effects'].includes(part)) throw Error('Unknown --part '+part);
const runs=(...names)=>part==='all' || names.includes(part);
const workSeconds=(part==='all'?80:40)+(runs('absent')?PREPARATION.mostMs/1000:0),hardSeconds=workSeconds+6;
for(const key of Object.keys(options)) options[key]=resolve(root,options[key]);
const inside=relative(join(root,'out'),options.out);
assert.ok(!isAbsolute(inside) && inside!=='..' && !inside.startsWith(`..${sep}`),'output must be under out/');
for(const key of ['player','current','base']) for(const name of ['game.js','game.wasm','game.data']) assert.ok(existsSync(join(options[key],name)),`${key}: missing ${name}`);
assert.ok(existsSync(join(options.player,'upscaling-diagnostic.txt')),'--player is not a diagnostic build');
mkdirSync(options.out,{recursive:true});
const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
let server, browserServer, browser;
const errors=[], logs=[], results=[];
const say=(text)=>{logs.push(text);console.log(text);};
const digest=bytes=>createHash('sha256').update(bytes).digest('hex');
function killBrowser() {
  const child=browserServer?.process(),pid=child?.pid;
  if(!pid || child.exitCode!==null || child.signalCode!==null) return;
  if(process.platform==='win32') spawnSync('taskkill.exe',['/pid',String(pid),'/T','/F'],{stdio:'ignore',timeout:2000,windowsHide:true});
  else {try {process.kill(-pid,'SIGKILL');} catch {try{process.kill(pid,'SIGKILL');}catch{/* stopped */}}}
}
function saveEvidence() {
  writeFileSync(join(options.out,`diagnostic${part==='all'?'':'-'+part}.json`),JSON.stringify(results,null,2));
  writeFileSync(join(options.out,`diagnostic${part==='all'?'':'-'+part}.log`),logs.join('\n')+'\n');
}
function stopImmediately(message,code) {
  say(message);killBrowser();server?.closeAllConnections();server?.close();
  try {saveEvidence();} catch(error){console.error('Cannot save diagnostic evidence: '+error.message);}
  process.exit(code);
}
const hard=setTimeout(()=>stopImmediately(`CHECK FAIL: ${hardSeconds}-second diagnostic deadline`,1),hardSeconds*1000);
// Let Playwright's own signal handler see an in-progress launch as well. Once
// launchServer resolves, the fallback below also owns its process group.
for(const [signal,code] of [['SIGINT',130],['SIGTERM',143]])process.once(signal,()=>{
  say(`CHECK FAIL: interrupted by ${signal}`);
  try {saveEvidence();} catch{/* cleanup still owns the browser */}
  setImmediate(()=>stopImmediately(`CHECK FAIL: stopped after ${signal}`,code));
});
let workTimer;
const deadline=new Promise((_,reject)=>{workTimer=setTimeout(()=>reject(Error(`${workSeconds}-second diagnostic work deadline`)),workSeconds*1000);});
const pause=ms=>new Promise(done=>{const timer=setTimeout(done,ms);timer.unref();});

// Hooks observe actual WebGPU calls, not the state the implementation reports.
function instrument() {
  const seen=window.proof={draws:0,allocations:0,featureAllocations:0,compilations:0,bytes:0,peak:0,shaders:[],pipelines:[],descriptors:[],frames:[]};
  const sizes=new WeakMap(),scopes=new WeakMap(),shaderKinds=new WeakMap();
  window.pipelineKinds=[];
  const push=GPUDevice.prototype.pushErrorScope,pop=GPUDevice.prototype.popErrorScope;
  GPUDevice.prototype.pushErrorScope=function(filter){const stack=scopes.get(this)||[];stack.push({filter,labels:[]});scopes.set(this,stack);return push.call(this,filter);};
  GPUDevice.prototype.popErrorScope=function(){const scope=scopes.get(this)?.pop(),answer=pop.call(this);
    if(scope?.filter==='out-of-memory' && scope.labels.includes('HDR display target') && seen.injectTargetMemory){
      --seen.injectTargetMemory;++seen.injectedTargetMemory;seen.targetRefusedScopes.push(scope.labels);
      return answer.then(error=>error||new GPUOutOfMemoryError('diagnostic injected target candidate scope refusal'));}
    if(scope?.filter==='out-of-memory' && scope.labels.includes('Camera depth')){
      ++seen.cameraScopes;
      if(seen.injectCameraMemory){--seen.injectCameraMemory;++seen.injectedCameraMemory;seen.cameraRefusedScopes.push(scope.labels);
        return answer.then(error=>error||new GPUOutOfMemoryError('diagnostic injected camera image scope refusal'));}}
    if(scope?.filter==='out-of-memory' && scope.labels.some(label=>label.startsWith('FSR ')) && seen.injectMemory){
      --seen.injectMemory;++seen.injectedMemory;seen.refusedScopes.push(scope.labels);
      return answer.then(error=>error||new GPUOutOfMemoryError('diagnostic injected FSR graph scope refusal'));}
    return answer;};
  seen.injectMemory=seen.injectedMemory=0;seen.refusedScopes=[];seen.refusedImages=[];
  seen.injectTargetMemory=seen.injectedTargetMemory=0;seen.targetRefusedScopes=[];
  seen.injectCameraMemory=seen.injectedCameraMemory=seen.cameraScopes=0;seen.cameraRefusedScopes=[];
  const payload=d=>{
    const size=Array.isArray(d.size)?d.size:[d.size.width,d.size.height,d.size.depthOrArrayLayers];
    const [w,h=1,z=1]=size; let pixels=0;
    for(let i=0;i<(d.mipLevelCount||1);++i) pixels+=Math.max(1,w>>i)*Math.max(1,h>>i)*z;
    // This runner requests uncompressed texture input and checks formats explicitly.
    const known={r8unorm:1,rg8unorm:2,rgba8unorm:4,'rgba8unorm-srgb':4,bgra8unorm:4,'bgra8unorm-srgb':4,
      r16float:2,rg16float:4,rgba16float:8,r32float:4,rg32float:8,rgba32float:16,depth32float:4,depth24plus:4,'depth24plus-stencil8':4,
      r32uint:4,rg32uint:8,rgba16uint:8,rgba32uint:16,rgb9e5ufloat:4};
    if(!(d.format in known)) throw Error('Unaccounted diagnostic texture format '+d.format);
    return pixels*known[d.format]*(d.sampleCount||1);
  };
  for(const [method,Type,bytes] of [['createBuffer',GPUBuffer,d=>d.size],['createTexture',GPUTexture,payload]]) {
    const original=GPUDevice.prototype[method], destroy=Type.prototype.destroy;
    GPUDevice.prototype[method]=function(desc){const feature=/fsr|upscal/i.test(desc.label||'');
      for(const scope of scopes.get(this)||[])scope.labels.push(desc.label||'');
      // A view of an image that the browser refused is an error of its own, so the histories of FSR are really refused.
      if(method==='createTexture' && seen.injectMemory && desc.label?.startsWith('FSR ') && scopes.get(this)?.some(scope=>scope.filter==='out-of-memory')){
        seen.refusedImages.push(desc.label);push.call(this,'validation');
        const bad=original.call(this,{...desc,size:{width:2**30}});void pop.call(this);return bad;}
      const value=original.call(this,desc),size=bytes(desc);sizes.set(value,size);
      seen.bytes+=size;seen.peak=Math.max(seen.peak,seen.bytes);++seen.allocations;if(feature)++seen.featureAllocations;
      seen.descriptors.push([method,JSON.stringify(desc)]);return value;};
    Type.prototype.destroy=function(){if(sizes.has(this)){seen.bytes-=sizes.get(this);sizes.delete(this);}return destroy.call(this);};
  }
  // A WebGPU canvas loses its picture after the task that drew it. Copy it there.
  window.keepPicture=()=>{const source=document.querySelector('canvas'),copy=window.picture||=document.createElement('canvas');
    copy.width=source.width;copy.height=source.height;copy.getContext('2d',{willReadFrequently:true}).drawImage(source,0,0);};
  window.compiling=0; // Programs that the browser still builds in the background. The next ones start when these end.
  window.building=new Map(); // Their names.
  const shader=GPUDevice.prototype.createShaderModule;
  GPUDevice.prototype.createShaderModule=function(desc){++seen.compilations;seen.shaders.push(desc.code);
    const module=shader.call(this,desc);shaderKinds.set(module,/texture_(?:depth_)?multisampled_2d/.test(desc.code));return module;};
  for(const method of ['createRenderPipeline','createRenderPipelineAsync','createComputePipeline','createComputePipelineAsync']) {
    const original=GPUDevice.prototype[method];
    GPUDevice.prototype[method]=function(...args){const desc=args[0];++seen.compilations;seen.pipelines.push(`${method} ${desc.label||''}`);
      window.pipelineKinds.push({method,label:desc.label||'',samples:desc.multisample?.count||1,
        readsMultisampled:!!(shaderKinds.get(desc.fragment?.module)||shaderKinds.get(desc.compute?.module))});
      const made=original.apply(this,args);
      if(made?.finally){++window.compiling;window.building.set(made,desc.label||desc.fragment?.module?.label||desc.compute?.module?.label||'');
        const done=()=>{--window.compiling;window.building.delete(made);};made.then(done,done);}
      return made;};
  }
  for(const Type of [GPURenderPassEncoder,GPURenderBundleEncoder]) for(const method of ['draw','drawIndexed','drawIndirect','drawIndexedIndirect']) {
    const original=Type.prototype[method];Type.prototype[method]=function(...args){++seen.draws;return original.apply(this,args);};
  }
}

async function openPage(kind,wide=false,limited=false) {
  const page=await browser.newPage({viewport:{width:1920,height:1080},deviceScaleFactor:1});
  page.setDefaultTimeout((workSeconds-5)*1000);
  const requests=[];
  page.on('request',request=>requests.push(new URL(request.url()).pathname.replace(`/${kind}/`,'/')));
  page.on('pageerror',error=>errors.push(`${kind}: ${error.message}`));
  await page.route('**/*',route=>new URL(route.request().url()).origin===origin ? route.continue():route.abort());
  await page.goto(`${origin}/${kind}/`);
  await page.evaluate(instrument);
  const adapter=await page.evaluate(async({kind,wide,limited})=>{
    const adapter=await navigator.gpu?.requestAdapter({powerPreference:'high-performance'});
    if(!adapter) throw Error('No WebGPU adapter');
    if(adapter.info?.isFallbackAdapter) throw Error('Hardware proof cannot use a software adapter');
    const offered=adapter.features.has('texture-formats-tier1');
    const features=['timestamp-query',...(!wide && kind==='player' && offered ? ['texture-formats-tier1']:[])].filter(f=>adapter.features.has(f));
    const device=await adapter.requestDevice({requiredFeatures:features,requiredLimits:{maxBufferSize:Math.min(adapter.limits.maxBufferSize,2**30),maxStorageBufferBindingSize:Math.min(adapter.limits.maxStorageBufferBindingSize,2**30)}});
    // WebGPU never grants less than its default of 128 MiB. Report a smaller limit instead: the renderer
    // reads it from the device, exactly as it would on an adapter that has no more.
    if(limited){
      const real=device.limits,seen={};
      for(const name in real)if(typeof real[name]==='number')seen[name]=real[name];
      Object.defineProperty(device,'limits',{value:{...seen,maxStorageBufferBindingSize:4*1024*1024}});
    }
    window.device=device;window.gpuErrors=[];
    device.addEventListener('uncapturederror',event=>window.gpuErrors.push(event.error.message));
    device.lost.then(info=>{if(info.reason!=='destroyed')window.gpuErrors.push('Device lost: '+info.message);});
    const {default:create}=await import('./game.js');
    const data=await fetch('./game.data').then(reply=>{if(!reply.ok)throw Error('Missing game.data');return reply.arrayBuffer();});
    window.runtime=await create({canvas:document.querySelector('canvas'),preinitializedWebGPUDevice:device,getPreloadedPackage:()=>data,
      printErr:text=>{if(text)window.gpuErrors.push(text);}});
    return {adapter:adapter.info?.description || `${adapter.info?.vendor} / ${adapter.info?.architecture}`,offered,enabled:device.features.has('texture-formats-tier1'),maxStorageBufferBindingSize:device.limits.maxStorageBufferBindingSize};
  },{kind,wide,limited});
  say(`ADAPTER ${JSON.stringify(adapter)} Chromium ${browser.version()} case=${kind}${wide?'-wide':''}`);
  return {page,requests,adapter};
}
async function capture(page,name,frame,save=true,region=null) {
  const image=await page.evaluate(async({save,region})=>{
    let copy=window.picture;
    if(region){const crop=document.createElement('canvas');crop.width=region[2];crop.height=region[3];
      crop.getContext('2d').drawImage(copy,...region,0,0,crop.width,crop.height);copy=crop;}
    const rgba=copy.getContext('2d').getImageData(0,0,copy.width,copy.height).data;
    if(!rgba.some((value,index)=>index%4!==3 && value!==0))throw Error('Diagnostic picture is black');
    const hash=await crypto.subtle.digest('SHA-256',rgba);
    return {png:save?copy.toDataURL('image/png').split(',')[1]:null,hash:Array.from(new Uint8Array(hash),n=>n.toString(16).padStart(2,'0')).join('')};
  },{save,region});
  if(save)writeFileSync(join(options.out,`${name}-${String(frame).padStart(4,'0')}.png`),Buffer.from(image.png,'base64'));
  return image.hash;
}
async function starter(kind) {
  const {page,requests}=await openPage(kind);
  try {
    await page.evaluate(async()=>{
      const m=window.runtime,low=JSON.parse(m.UTF8ToString(m._qualitySteps())).findIndex(step=>step.preset==='low');
      if(!m._startGame(1920,1080,low,1,1))throw Error(m.UTF8ToString(m._gameFailure()));
      while(m._preparingGame())await new Promise(done=>setTimeout(done,4));
    });
    const pictures=[];
    for(let frame=1;frame<=40;++frame) {
      await page.evaluate(async()=>{const m=window.runtime;
        if(!m._stepScriptGame(1/60,1920,1080,0,0,.002,0,1,0))throw Error(m.UTF8ToString(m._gameFailure()));
        window.keepPicture();
        await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,0));
        window.proof.frames.push({draws:window.proof.draws,bytes:window.proof.bytes});});
      pictures.push([frame,await capture(page,`${kind}-absent`,frame,[1,8,40].includes(frame))]);
    }
    const proof=await page.evaluate(()=>({proof:window.proof,errors:window.gpuErrors,state:JSON.parse(window.runtime.UTF8ToString(window.runtime._stateGame()))}));
    assert.deepEqual(proof.errors,[],`${kind} graphics errors`);
    say(`PREPARED ${kind} in ${Math.round(await prepared(page))} ms after 40 frames`);
    const settled=await page.evaluate(()=>window.proof);
    Object.assign(proof.proof,{compilations:settled.compilations,pipelines:settled.pipelines.sort(),shaders:settled.shaders});
    proof.proof.shaders=proof.proof.shaders.map(digest).sort();
    return {pictures,requests:requests.filter(url=>url!==`/${kind}/`).sort(),proof:proof.proof};
  } finally {await page.close();}
}
// Programs compile in the background over any number of frames. Count them once 30 frames in a row
// asked for none and waited for none; the numbers of the 40 frames stay as they were.
async function prepared(page) {
  const wait=preparationWait();let waited;
  while((waited=wait(await page.evaluate(async()=>{const m=window.runtime,known=window.proof.compilations;let quiet=!window.compiling;
    for(let frame=0;frame<30;++frame){
      if(!m._stepScriptGame(0,1920,1080,0,0,0,0,1,0))throw Error(m.UTF8ToString(m._gameFailure()));
      await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,2));
      quiet&&=window.proof.compilations===known&&!window.compiling;
    }
    return {now:performance.now(),asked:window.proof.compilations,open:[...window.building.values()],quiet};})))===undefined);
  return waited;
}
async function diagnostic(wide=false,only=null,faults=!wide) {
  const {page,requests,adapter}=await openPage('player',wide);
  const modes=wide?[['forced-wide',2]]:[['stock-one-sample',-2],['absent',-1],['off',0],['native',1],['quality',2],['off-after-quality',0],['balanced',3],['performance',4],['ultraPerformance',5]].filter(([name])=>!only || only.includes(name));
  try {
    for(const [name,mode] of modes) {
      const programs=await page.evaluate(async(mode)=>{const m=window.runtime;
        const before={shaderModules:window.proof.shaders.length,pipelines:window.proof.pipelines.length};
        if(!m._diagnosticBegin(mode))throw Error(m.UTF8ToString(m._diagnosticError()));
        // A browser with an empty cache compiles for several seconds, however many frames that is.
        let quiet=0,known=window.proof.compilations;const began=performance.now();
        for(let warm=0;performance.now()-began<20000;++warm){
          if(!m._diagnosticFrame(0,1920,1080,warm===0?1:0))throw Error(m.UTF8ToString(m._diagnosticError()));
          await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,4));
          const state=JSON.parse(m.UTF8ToString(m._diagnosticReport())).state;
          const ready=!m._diagnosticCompiling() && !window.compiling && !state.preparing && (mode<=0 || state.active==='fsr31');
          quiet=ready && window.proof.compilations===known ? quiet+1 : 0;known=window.proof.compilations;
          if(quiet===30){
            const total={shaderModules:window.proof.shaders.length,pipelines:window.proof.pipelines.length};
            const programs={quietFrames:quiet,warmupFrames:warm+1,total,
              created:{shaderModules:total.shaderModules-before.shaderModules,pipelines:total.pipelines-before.pipelines},
              pipelines:window.proof.pipelines.slice(before.pipelines).sort(),kinds:window.pipelineKinds.slice(before.pipelines)};
            if(!m._diagnosticMeasure())throw Error(m.UTF8ToString(m._diagnosticError()));
            return programs;
          }
          if(!state.preparing && mode>0 && state.active!=='fsr31' && state.reason!=='none' && state.reason!=='notPrepared')throw Error('FSR refused: '+JSON.stringify(state));
        }
        throw Error('Programs did not finish 30 quiet preparation frames within 20 seconds');
      },mode);
      if(wide)checks.initialOn(programs.kinds);
      say(`PROGRAMS ${name} ${JSON.stringify(programs)}`);
      const frames=[],pictures=[],compareOff=name==='absent' || mode===0;
      for(let frame=1;frame<=40;++frame) {
        const save=[1,8,40].includes(frame);
        const row=await page.evaluate(async({frame,keepPicture})=>{const m=window.runtime, before={allocations:window.proof.allocations,featureAllocations:window.proof.featureAllocations,compilations:window.proof.compilations};
          if(!m._diagnosticFrame(frame,1920,1080,frame===1?1:0))throw Error(m.UTF8ToString(m._diagnosticError()));
          if(keepPicture)window.keepPicture();
          await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,0));
          return {...JSON.parse(m.UTF8ToString(m._diagnosticReport())),allocations:window.proof.allocations-before.allocations,featureAllocations:window.proof.featureAllocations-before.featureAllocations,compilations:window.proof.compilations-before.compilations};
        },{frame,keepPicture:compareOff || save});
        frames.push(row);
        checks.steady(row,frame,name);checks.active(row,mode,name);
        if(mode===-2)assert.equal(row.rasterSamples,1,'stock timing baseline draws one sample');
        if(compareOff || save)pictures.push([frame,await capture(page,name,frame,save)]);
        if(save)say(`FRAME ${name} ${frame} ${JSON.stringify(row)}`);
      }
      if(wide)assert.equal(frames.at(-1).state.formatTier,2,'forced wide was used');
      if(mode<0)assert.ok(!requests.some(url=>url.includes('/upscaling/')),'absent fetched no optional shader group');
      // PassTimer collects the previous submission at the next draw. One drain
      // draw closes frame40; its own results are not collected into this trace.
      const trace=await page.evaluate(async()=>{const m=window.runtime;
        if(!m._diagnosticFrame(40,1920,1080,0))throw Error(m.UTF8ToString(m._diagnosticError()));
        await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,0));
        return JSON.parse(m.UTF8ToString(m._diagnosticTrace()));});
      writeFileSync(join(options.out,`${name}-trace.json`),JSON.stringify(trace));
      const sceneGpu=checks.sceneTiming(trace,name);
      const record={name,adapter,frames,pictures,programs,sceneGpu};results.push(record);
      if(mode===0) {
        const comparison=checks.offEquivalent(record,results.find(row=>row.name==='absent'));
        writeFileSync(join(options.out,`${name}-comparison.json`),JSON.stringify(comparison,null,2));
        say(`CHECK PASS: ${name} matches all40 absent pictures and total GPU memory stays within1MiB ${JSON.stringify(comparison)}`);
      }
    }
    if(faults){await targetEdits(page);await vulnerable(page);await memoryRefusal(page);}
    assert.deepEqual(await page.evaluate(()=>window.gpuErrors),[],'diagnostic graphics errors');
    await page.evaluate(()=>window.runtime._diagnosticEnd());
  } finally {await page.close();}
}
// Every effect three times: four samples without the option, today's reconstruction and FSR, both from Quality's size.
// Reflection pictures also show the first frame, a cut, resize and exposure step.
async function effects() {
  const {page}=await openPage('player');
  try {
    const all=await page.evaluate(()=>JSON.parse(window.runtime.UTF8ToString(window.runtime._diagnosticEffects())));
    const names=wantedEffects?wantedEffects.split(','):all.map(scene=>scene.name);
    for(const name of names) {
      const index=all.findIndex(scene=>scene.name===name);assert.ok(index>=0,`no effect scene ${name}: ${all.map(scene=>scene.name)}`);
      const reflection=['screen-reflections','planar-mirrors','virtual-mirrors'].includes(name);
      const captures=reflection?[1,8,17,21,24,25,28,40]:[8,24,40];
      const rows={};
      for(const [kind,mode,technique] of [['samples',-1,0],['temporal',2,4],['fsr',2,3]]) {
        const row=rows[kind]=await page.evaluate(async({index,mode,technique,kind,reflection,captures})=>{const m=window.runtime;
          const need=ok=>{if(!ok)throw Error(m.UTF8ToString(m._diagnosticError()));};
          const read=()=>JSON.parse(m.UTF8ToString(m._diagnosticReport()));
          need(m._diagnosticEffect(index,technique));need(m._diagnosticBegin(mode));
          // Large camera programs can take seconds on their first use, so wait by the clock.
          const since=performance.now();let quiet=0,known=-1,warm=0;
          for(;performance.now()-since<60000&&quiet<12;++warm){
            // Hold the authored clock at its first sample while resources arrive.
            need(m._diagnosticFrame(1,1920,1080,warm===0?1:0));
            await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,2));
            const settled=read().ready&&!m._diagnosticCompiling()&&!window.compiling&&!read().state.preparing&&window.proof.compilations===known;
            quiet=settled?quiet+1:0;known=window.proof.compilations;
          }
          const waited=Math.round(performance.now()-since);
          if(quiet<12)throw Error('Effect did not become ready within 60 seconds: '+JSON.stringify(read()));
          if(kind==='samples')window.sheets={};let held=0,resizeWaits=0;const frames=[];
          for(let frame=1;frame<=40;++frame){
            const width=reflection&&frame>=21?1600:1920,height=reflection&&frame>=21?900:1080;
            need(m._diagnosticFrame(frame,width,height,frame===1?1:0));
            // A resized view can wait for its replacement images. Keep the same
            // logical frame and record that wait separately from steady play.
            if(reflection&&frame===21) {
              for(;(read().state.heldLastPicture||read().state.preparing)&&resizeWaits<400;++resizeWaits) {
                await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,2));
                need(m._diagnosticFrame(frame,width,height,0));
              }
            }
            const report=read();if(report.state.heldLastPicture)++held;
            if(!report.ready)throw Error('Effect stopped being ready at frame '+frame+': '+JSON.stringify(report));
            if(reflection)frames.push({frame,width,height,state:report.state,rasterSamples:report.rasterSamples,
              reflection:report.reflection,exposureGain:report.exposureGain});
            if(captures.includes(frame)){
              const sheet=window.sheets[frame]||=Object.assign(document.createElement('canvas'),{width:3*width,height});
              sheet.getContext('2d').drawImage(document.querySelector('canvas'),{samples:0,temporal:width,fsr:2*width}[kind],0,width,height);
            }
            await window.device.queue.onSubmittedWorkDone();
          }
          return {...read(),warm,waited,held,resizeWaits,...(reflection?{frames}:{})};
        },{index,mode,technique,kind,reflection,captures});
        say(`EFFECT ${name} ${kind} ${JSON.stringify({active:row.state.active,reason:row.state.reason,detail:row.state.detail,width:row.state.width,height:row.state.height,warm:row.warm,waited:row.waited,held:row.held,resizeWaits:row.resizeWaits,cloudsComing:row.cloudsComing,bytes:row.memory.bytes})}`);
      }
      for(const frame of captures) {
        const url=await page.evaluate(frame=>window.sheets[frame].toDataURL('image/png'),frame);
        writeFileSync(join(options.out,`effect-${name}-${String(frame).padStart(2,'0')}.png`),Buffer.from(url.split(',')[1],'base64'));
      }
      results.push({name,...rows});
      const drawn=rows.fsr.state,fallback=all[index].fallback;
      assert.deepEqual(await page.evaluate(()=>window.gpuErrors),[],`${name}: graphics errors`);
      assert.equal(rows.fsr.held,0,`${name}: a frame was not drawn after everything was ready`);
      if(fallback){assert.notEqual(drawn.active,'fsr31',`${name} names a fallback that it does not need`);assert.equal(drawn.reason,fallback,`${name} names its reason`);}
      else assert.equal(drawn.active,'fsr31',`${name}: FSR does not draw it: ${drawn.reason} ${drawn.detail}`);
      if(reflection)for(const [kind,row] of Object.entries(rows)) {
        assert.equal(row.held,0,`${name} ${kind}: a frame was not drawn`);
        assert.ok(row.resizeWaits<400,`${name} ${kind}: resized view did not settle`);
        for(const sample of row.frames) {
          const label=`${name} ${kind} frame ${sample.frame}`,active=sample.reflection;
          assert.ok(active,`${label}: reflection state is missing`);
          assert.equal(active.technique,name==='screen-reflections'?'screen':'planar',`${label}: reflection tier`);
          assert.equal(active.plane,name==='screen-reflections'?4294967295:0,`${label}: mirror plane`);
          assert.ok(active.draws>0&&active.triangles>0,`${label}: no reflecting surface drew`);
          if(name!=='virtual-mirrors')assert.equal(active.movingMirror,false,`${label}: ordinary reflection changed tier`);
          else if(sample.rasterSamples===1&&!sample.state.reset&&sample.state.historyFrames>1)
            assert.equal(active.movingMirror,true,`${label}: moving mirror was not selected`);
          assert.equal(sample.exposureGain,sample.frame>=25&&sample.frame<33?.5:1,`${label}: manual exposure gain`);
          if(kind==='fsr') {
            assert.equal(sample.state.active,'fsr31',`${label}: FSR does not draw it`);
            assert.equal(sample.state.outputWidth,sample.width,`${label}: resized width`);
            assert.equal(sample.state.outputHeight,sample.height,`${label}: resized height`);
            if([1,17,21,25,33].includes(sample.frame))assert.equal(sample.state.reset,true,`${label}: history did not reset`);
          }
        }
      }
      say(`CHECK PASS: effect ${name}`);
    }
    await page.evaluate(()=>window.runtime._diagnosticEnd());
  } finally {await page.close();}
}
async function targetEdits(page) {
  const record={name:'targets-created-off-and-edited',frames:[],phases:[]};results.push(record);
  await page.evaluate(()=>{const m=window.runtime;m._diagnosticEnd();
    if(!m._diagnosticBegin(0)||!m._diagnosticTarget(320,0,1))throw Error(m.UTF8ToString(m._diagnosticError()));});
  let previous=null;
  const draw=async(label,flags=0)=>{
    const row=await page.evaluate(async({label,flags})=>{const m=window.runtime;
      if(!m._diagnosticFrame(70,1920,1080,flags))throw Error(m.UTF8ToString(m._diagnosticError()));
      window.keepPicture();await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,4));
      return {label,...JSON.parse(m.UTF8ToString(m._diagnosticReport()))};
    },{label,flags});
    if(row.state.outputWidth>0)row.picture=await capture(page,'target-edits',record.frames.length+1,false);
    if(row.target.outputWidth>0)row.targetPicture=await capture(page,'target-inset',record.frames.length+1,false,[24,24,256,256]);
    record.frames.push(row);
    if(row.state.heldLastPicture && previous?.picture)checks.retainedPicture(row,previous);
    previous=row;return row;
  };
  const settle=async(label,mode,side)=>{
    let quiet=0,row;
    for(let n=0;n<60;++n) {
      row=await draw(label);
      const ready=[row.state,row.target].every(state=>!state.preparing && !state.heldLastPicture &&
        state.outputWidth>0 && state.requestedMode===mode && state.sceneSamples===(mode===0?4:1) && (mode===0 || state.active==='fsr31'));
      quiet=ready?quiet+1:0;if(quiet===2)break;
    }
    assert.equal(quiet,2,`${label} completes within sixty polls`);checks.targetSettled(row,mode,side);
    const phase={label,frame:record.frames.length,state:row.state,target:row.target,memory:row.memory,
      picture:row.picture,targetPicture:row.targetPicture};record.phases.push(phase);
    await capture(page,label,record.frames.length);say(`TARGET ${JSON.stringify(phase)}`);return row;
  };
  const modes=async mode=>page.evaluate(mode=>{const m=window.runtime;
    if(!m._diagnosticMode(mode)||!m._diagnosticTargetMode(mode))throw Error(m.UTF8ToString(m._diagnosticError()));},mode);
  const replace=async(side,mode)=>page.evaluate(({side,mode})=>{const m=window.runtime;
    if(!m._diagnosticTarget(side,mode,1))throw Error(m.UTF8ToString(m._diagnosticError()));},{side,mode});
  await settle('target-created-off',0,320);
  const beforeRefusal=previous;
  await page.evaluate(()=>{window.proof.injectTargetMemory=1;});
  await replace(300,0);
  let refusal;
  for(let n=0;n<60;++n) {
    const row=await draw('target-allocation-refused');
    if(row.state.reason==='memoryRefused' && !row.state.preparing){refusal=row;break;}
  }
  const targetInjection=await page.evaluate(()=>({count:window.proof.injectedTargetMemory,scopes:window.proof.targetRefusedScopes}));
  record.refusal={injection:targetInjection,before:beforeRefusal,refused:refusal};
  checks.targetAllocationRefusal(targetInjection);
  assert.ok(refusal,'target candidate reports its terminal allocation refusal');
  assert.equal(refusal.state.heldLastPicture,true,'refused target candidate keeps the last window picture');
  checks.retainedPicture(refusal,beforeRefusal);
  await capture(page,'target-memory-refused',record.frames.length);
  say(`TARGET REFUSAL ${JSON.stringify(record.refusal)}`);
  await replace(320,0);
  record.refusal.recovery=await settle('target-recovered-off',0,320);
  assert.notEqual(record.refusal.recovery.state.reason,'memoryRefused','explicit target edit clears the old refusal');
  await modes(2);await settle('target-enabled-after-creation',2,320);
  const beforeProfileSkip=previous;await modes(0);
  let restored=false;
  for(let n=0;n<60;++n) {
    const row=await draw('target-skipped-through-off-switch',2);checks.skippedTarget(row,beforeProfileSkip);
    if(!row.state.preparing && !row.state.heldLastPicture && row.rasterSamples===4){restored=true;break;}
  }
  assert.ok(restored,'four-sample profile restores while its target is skipped');
  await capture(page,'target-skipped-through-off-switch',record.frames.length);
  await settle('target-disabled-after-quality',0,320);
  const beforeOffSkip=previous,offSkip=await draw('target-skipped-off',2);checks.skippedTarget(offSkip,beforeOffSkip);
  await replace(384,0);await settle('target-replaced-off',0,384);
  await modes(2);await settle('target-replacement-enabled',2,384);
  await replace(352,2);await settle('target-replaced-on',2,352);
  const beforeSkip=previous,skipped=await draw('target-skipped-quality',2);checks.skippedTarget(skipped,beforeSkip);
  const resumed=await draw('target-resumed-quality');assert.equal(resumed.target.reset,true,'resumed target restarts its own history');
  checks.targetSettled(resumed,2,352);await capture(page,'target-resumed-quality',record.frames.length);
}

async function vulnerable(page) {
  const rows=[];
  await page.evaluate(()=>{if(!window.runtime._diagnosticTarget(320,2,0))throw Error(window.runtime.UTF8ToString(window.runtime._diagnosticError()));});
  for(let frame=1;frame<=40;++frame) {
    const row=await page.evaluate(async(frame)=>{const m=window.runtime;
      const check=result=>{if(!result)throw Error(m.UTF8ToString(m._diagnosticError()));};
      if((frame-1)%5===0)check(m._diagnosticMode(1+Math.floor((frame-1)/5)%5));
      if(frame===21)check(m._diagnosticTarget(384,2,0));
      const width=frame>=11&&frame<=15?1600:1920,height=frame>=11&&frame<=15?900:1080;
      const canvas=document.querySelector('canvas');canvas.width=width;canvas.height=height;
      const flags=(frame===9?1:0)|(frame===24?2:0)|(frame===30?4:0)|(frame===32?8:0)|(frame===34?16:0);
      check(m._diagnosticFrame(frame,width,height,flags));
      await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,0));
      return {frame,flags,...JSON.parse(m.UTF8ToString(m._diagnosticReport()))};
    },frame);
    rows.push(row);say(`EDIT ${JSON.stringify(row)}`);
    assert.ok(row.state.outputWidth>0,'edit retains a completed picture');
    assert.equal(row.target.requestedMode,2,'target keeps its independent Quality request');
    if(frame===9 && row.state.active==='fsr31')assert.equal(row.state.reset,true,'cut resets window history');
    if(frame===24)assert.equal(row.target.historyFrames,rows.at(-2).target.historyFrames,'skipped target history does not advance');
    if(frame===25 && row.target.active==='fsr31')assert.equal(row.target.reset,true,'resumed target restarts history');
    if(frame===30)assert.equal(row.state.reason,'samplingUnsupported');
    if(frame===32)assert.equal(row.state.reason,'jitterDisabled');
    if(frame===34)assert.equal(row.state.reason,'projectionUnsupported');
  }
  assert.equal(rows.at(-1).state.active,'fsr31','window recovers after edits');
  assert.equal(rows.at(-1).target.active,'fsr31','replacement target recovers');
  results.push({name:'resize-cut-modes-target-skip',frames:rows});
}

async function faultFrame(page,frame) {
  return page.evaluate(async frame=>{const m=window.runtime;
    if(!m._diagnosticFrame(frame,1920,1080,0))throw Error(m.UTF8ToString(m._diagnosticError()));
    window.keepPicture();
    await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,4));
    return {frame,...JSON.parse(m.UTF8ToString(m._diagnosticReport()))};
  },frame);
}
// Draws until a frame shows what is asked, for at most this number of frames in a row without a program
// open. A page may still have to build the programs behind the answer.
async function within(page,first,frames,done,what) {
  const wait=preparationWait();let known,row;
  for(let n=0,idle=0;idle<frames;++n){
    if(done(row=await faultFrame(page,first+Math.min(n,frames-1))))return row;
    const seen=await page.evaluate(()=>({now:performance.now(),asked:window.proof.compilations,open:[...window.building.values()]}));
    idle=seen.open.length||seen.asked!==known?0:idle+1;known=seen.asked;wait({...seen,quiet:idle>0});
  }
  throw Error(`${what}: ${JSON.stringify(row.state)}`);
}
async function recoverFsr(page,first) {
  await page.evaluate(()=>{const m=window.runtime;
    if(!m._diagnosticFsrMode(0))throw Error(m.UTF8ToString(m._diagnosticError()));});
  await faultFrame(page,first);
  await page.evaluate(()=>{const m=window.runtime;
    if(!m._diagnosticFsrMode(2))throw Error(m.UTF8ToString(m._diagnosticError()));});
  const row=await within(page,first+1,60,row=>!row.state.preparing && row.state.active==='fsr31','FSR recovers after the refused request');
  checks.active(row,2,'fault recovery');return row;
}
async function memoryRefusal(page) {
  await page.evaluate(()=>{const m=window.runtime;
    if(!m._diagnosticTarget(0,0,0))throw Error(m.UTF8ToString(m._diagnosticError()));});
  const removal={name:'target-removal-before-memory-refusal',frames:[]};results.push(removal);
  let quiet=0;
  for(let n=0;n<60;++n) {
    const row=await faultFrame(page,80);removal.frames.push(row);
    quiet=!row.state.preparing && !row.state.heldLastPicture && row.state.active==='fsr31' && row.rasterSamples===1 ? quiet+1 : 0;
    if(quiet===2)break;
  }
  assert.equal(quiet,2,'target removal settles before the FSR graph fault is armed');
  await page.evaluate(()=>{const m=window.runtime;
    window.proof.injectMemory=1;
    if(!m._diagnosticFsrMode(1))throw Error(m.UTF8ToString(m._diagnosticError()));});
  let refusal;
  for(let n=0;n<40;++n){const row=await faultFrame(page,100+n);
    if(row.state.reason==='memoryRefused'){refusal=row;break;}}
  assert.ok(refusal,'injected FSR allocation refusal was observed');
  const injection=await page.evaluate(()=>({count:window.proof.injectedMemory,scopes:window.proof.refusedScopes,images:window.proof.refusedImages}));
  checks.fsrAllocationRefusal(injection);
  assert.ok(injection.images.length>1,'the histories of FSR were refused');
  checks.refused(refusal,'memoryRefused','forced memory refusal');
  assert.match(refusal.state.detail,/no memory for its histories/,'the refusal names what has no memory');
  assert.deepEqual(await page.evaluate(()=>window.gpuErrors),[],'views of refused histories leave no graphics error');
  await capture(page,'memory-refused',refusal.frame);
  const recovery=await recoverFsr(page,150);
  await capture(page,'memory-recovered',recovery.frame);
  const ordinary=results.find(row=>row.name==='quality')?.frames.at(-1),settling=[];
  const record={name:'memory-refusal-and-recovery',injection,transient:recovery,settling,frames:[refusal,recovery]};
  results.push(record);
  for(let n=1;n<=8;++n) {
    const row=await faultFrame(page,recovery.frame+n);settling.push(row);record.frames.push(row);
    if(checks.settledRecovery(settling,ordinary))break;
  }
  const budget=checks.recoveryBudget(settling,ordinary);record.budget=budget;
  await capture(page,'memory-settled',settling.at(-1).frame);
  say(`REFUSAL memory ${JSON.stringify({refusal,transient:recovery,settled:settling.at(-1),budget})}`);
}
// The change from four scene samples to one is refused. Off and the same mode between two frames is another try.
async function samplesRefusal() {
  const {page,adapter}=await openPage('player');
  try {
    await page.evaluate(()=>{const m=window.runtime;if(!m._diagnosticBegin(0))throw Error(m.UTF8ToString(m._diagnosticError()));});
    const record={name:'samples-refusal-and-recovery',adapter,frames:[]};results.push(record);
    const draw=async frame=>{const row=await faultFrame(page,frame);record.frames.push(row);
      row.scopes=await page.evaluate(()=>window.proof.cameraScopes);row.picture=await capture(page,'samples',frame,false);return row;};
    const until=async(first,done,what)=>{let row;
      for(let n=0;n<120;++n)if(done(row=await draw(first)))return row;
      throw Error(`${what}: ${JSON.stringify(row.state)}`);};
    const before=await until(1,row=>!row.state.preparing && !row.state.heldLastPicture && row.state.outputWidth>0 && row.rasterSamples===4,'four samples without upscaling');
    await page.evaluate(()=>{const m=window.runtime;window.proof.injectCameraMemory=1;
      if(!m._diagnosticFsrMode(2))throw Error(m.UTF8ToString(m._diagnosticError()));});
    const refusal=await until(2,row=>row.state.reason==='memoryRefused' && !row.state.preparing,'the refusal is reported');
    checks.cameraAllocationRefusal(await page.evaluate(()=>({count:window.proof.injectedCameraMemory,scopes:window.proof.cameraRefusedScopes})));
    for(let n=0;n<4;++n)checks.restingRefusal(await draw(2),refusal,before);
    await page.evaluate(()=>{const m=window.runtime;
      if(!m._diagnosticFsrMode(0)||!m._diagnosticFsrMode(2))throw Error(m.UTF8ToString(m._diagnosticError()));});
    const recovery=await until(3,row=>!row.state.preparing && row.state.active==='fsr31','Off and the same mode in one frame asks again');
    checks.active(recovery,2,'recovery of the samples');assert.equal(recovery.rasterSamples,1,'the camera draws one sample');
    assert.equal(recovery.scopes,refusal.scopes+1,'one more set of camera images was asked for');
    assert.deepEqual(await page.evaluate(()=>window.gpuErrors),[],'graphics errors');
    say(`REFUSAL samples ${JSON.stringify({adapter,before:before.state,refusal:refusal.state,recovery:recovery.state})}`);
    await page.evaluate(()=>window.runtime._diagnosticEnd());
  } finally {await page.close();}
}
async function limitsRefusal() {
  const {page,adapter}=await openPage('player',false,true);
  try {
    assert.equal(adapter.maxStorageBufferBindingSize,4*1024*1024,'device reports the lower buffer limit');
    await page.evaluate(()=>{const m=window.runtime;
      if(!m._diagnosticBegin(1)||!m._diagnosticFsrMode(1))throw Error(m.UTF8ToString(m._diagnosticError()));});
    const refusal=await within(page,0,80,row=>!row.state.preparing && row.state.reason==='limits' && row.state.outputWidth,
      'native FSR exceeds the reported 4 MiB buffer binding limit');
    checks.refused(refusal,'limits','forced device limit');
    assert.match(refusal.state.detail,/maxStorageBufferBindingSize/,'detail names the binding limit');
    assert.match(refusal.state.detail,/4194304/,'detail reports the enabled four MiB');
    assert.match(refusal.state.detail,/8294400/,'detail reports the native-size requirement');
    assert.doesNotMatch(refusal.state.detail,/budget/i,'a limit refusal is not a budget refusal');
    await capture(page,'limits-refused',refusal.frame);
    const recovery=await recoverFsr(page,100);
    assert.equal(recovery.state.detail,'','successful explicit FSR recovery clears the old limit detail');
    await capture(page,'limits-recovered',recovery.frame);
    say(`REFUSAL limits ${JSON.stringify({adapter,refusal,recovery})}`);
    results.push({name:'limits-refusal-and-recovery',adapter,frames:[refusal,recovery]});
    assert.deepEqual(await page.evaluate(()=>window.gpuErrors),[],'limited-device graphics errors');
    await page.evaluate(()=>window.runtime._diagnosticEnd());
  } finally {await page.close();}
}

let origin;
try {
  await Promise.race([deadline,(async()=>{
    const folders={player:options.player,current:options.current,base:options.base};
    server=createServer((request,response)=>{
      try {
        const path=decodeURIComponent(new URL(request.url,'http://127.0.0.1').pathname),match=path.match(/^\/(player|current|base)\/(.*)$/);
        if(!match)return response.writeHead(404).end();
        if(!match[2])return response.writeHead(200,{'content-type':'text/html'}).end('<!doctype html><meta charset="utf-8"><title>Upscaling diagnostic</title><style>body{margin:0}canvas{width:1920px;height:1080px}</style><canvas id="view" width="1920" height="1080"></canvas>');
        const file=resolve(folders[match[1]],match[2]),rel=relative(folders[match[1]],file);
        if(isAbsolute(rel)||rel==='..'||rel.startsWith(`..${sep}`))return response.writeHead(403).end();
        const bytes=readFileSync(file),type={'.js':'text/javascript','.wasm':'application/wasm','.json':'application/json','.txt':'text/plain'}[extname(file)]||'application/octet-stream';
        response.writeHead(200,{'content-type':type,'content-length':bytes.length,'cache-control':'no-store'}).end(bytes);
      }catch{response.writeHead(404).end();}
    });
    await new Promise((done,reject)=>{server.once('error',reject);server.listen(0,'127.0.0.1',done);});
    origin=`http://127.0.0.1:${server.address().port}`;
    browserServer=await chromium.launchServer({headless:true,channel:'chromium',timeout:20000,args:['--enable-unsafe-webgpu','--enable-gpu','--ignore-gpu-blocklist','--force-high-performance-gpu','--disable-background-networking',...(process.platform==='darwin'?['--use-angle=metal']:process.platform==='win32'?['--use-angle=d3d11']:[])]});
    browser=await chromium.connect(browserServer.wsEndpoint(),{timeout:10000});
    if(runs('absent')) {
    const base=await starter('base'),current=await starter('current');
    writeFileSync(join(options.out,'absent.json'),JSON.stringify({base,current},null,2));
    checks.absent(current,base);
    say('CHECK PASS: absent matches a98f8249 preserved starter for all40 pictures, shader texts/fetches, allocations, per-frame memory and draw calls');
    }
    if(part==='all') await diagnostic();
    if(part==='off') await diagnostic(false,['stock-one-sample','absent','off','native','quality','off-after-quality'],false);
    if(part==='sizes') await diagnostic(false,['balanced','performance','ultraPerformance'],false);
    if(part==='faults') await diagnostic(false,['quality'],true);
    if(runs('sizes')) await diagnostic(true);
    if(part==='effects') await effects(); // Not in all: every scene takes a few seconds.
    if(runs('off')) {
    const table=checks.sceneTable(results);
    writeFileSync(join(options.out,'scene-timing.json'),JSON.stringify({baseline:'stock-one-sample',measuredFrames:40,table},null,2));
    say('SCENE GPU MEDIANS | mode | ms | stock ratio | gate | target (report only) | new shader modules | new pipelines');
    for(const row of table)say(`SCENE GPU | ${row.mode} | ${row.sceneGpuMedianMs.toFixed(3)} | ${row.ratio.toFixed(3)}x | ${row.gate===null?'-':`${row.gate}x ${row.gatePassed?'PASS':'FAIL'}`} | ${row.target===null?'-':`${row.target}x ${row.targetMet?'met':'miss'}`} | ${row.shaderModules} | ${row.pipelines}`);
    checks.sceneBudget(table);
    }
    if(runs('absent')) await limitsRefusal();
    if(runs('samples')) await samplesRefusal();
    assert.deepEqual(errors,[],'browser errors');
    say('CHECK PASS: D1 functional diagnostic; this is not AMD image qualification');
  })()]);
}catch(error){say(`CHECK FAIL: ${error.message}`);process.exitCode=1;}
finally {
  clearTimeout(workTimer);server?.closeAllConnections();
  await Promise.race([Promise.allSettled([browser?.close(),browserServer?.close(),server&&new Promise(done=>server.close(done))]),pause(3500)]);
  if(browserServer?.process()?.exitCode===null && browserServer.process()?.signalCode===null){
    await Promise.race([browserServer.kill().catch(()=>{}),pause(1000)]);
    killBrowser();
  }
  server?.closeAllConnections();clearTimeout(hard);
  saveEvidence();
}
