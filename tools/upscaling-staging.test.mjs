// SPDX-License-Identifier: MIT
// CPU only: optional group packaging and asynchronous loader, no browser/GPU/network.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import vm from 'node:vm';

const root=resolve(import.meta.dirname,'..');
const notice=readFileSync(join(root,'raysynapse/device/upscaling/NOTICE.txt'),'utf8');
const stems=['clear','prepare-inputs','luma-tile','luma-global','shading-pyramid','shading-change','prepare-reactivity','luma-instability','accumulate'];
const files=Object.fromEntries([...stems.flatMap(name=>['narrow','wide'].map(tier=>`fsr31-${name}-${tier}.wgsl`)),
  'upscale-bridge-vs.wgsl','upscale-finish-ps.wgsl','upscale-finish-linear-ps.wgsl','upscale-compose.wgsl',
  'upscale-snapshot.wgsl','upscale-composite.wgsl','upscale-reactive.wgsl','upscale-reflection-mask.wgsl','upscale-reflection-snapshot.wgsl',
  'upscale-cloud-picture.wgsl','upscale-cloud-mask.wgsl',
  'upscale-camera-scene-ps.wgsl','upscale-camera-blend-scene-ps.wgsl','upscale-camera-baked-cut-depth-ps.wgsl',
  'upscale-camera-material-upscale_behind-scene-ps.wgsl','upscale-camera-blend-material-upscale_behind-scene-ps.wgsl'].map(name=>[name,`// ${name}\n`]));

test('optional shader group preserves every program and complete MIT notice',()=>{
  const output=join(root,'out/upscaling-staging-tests');mkdirSync(output,{recursive:true});
  const folder=mkdtempSync(join(output,'case-'));
  try {
    const list=Object.keys(files).map(name=>join(folder,name));
    for(const [name,text] of Object.entries(files))writeFileSync(join(folder,name),text);
    writeFileSync(join(folder,'list.txt'),list.join('\n')+'\n');
    const run=spawnSync(process.execPath,[join(root,'raysynapse/device/pack-upscaling.mjs'),join(folder,'list.txt'),join(root,'raysynapse/device/upscaling/NOTICE.txt'),join(folder,'shaders.json')],{encoding:'utf8',timeout:20000});
    assert.equal(run.status,0,run.stderr);
    assert.deepEqual(JSON.parse(readFileSync(join(folder,'shaders.json'),'utf8')),{format:1,notice,files});
    for (const name of [Object.keys(files)[0], 'upscale-snapshot.wgsl', 'upscale-composite.wgsl', 'upscale-reactive.wgsl', 'upscale-reflection-mask.wgsl', 'upscale-reflection-snapshot.wgsl', 'upscale-cloud-picture.wgsl', 'upscale-cloud-mask.wgsl']) {
      writeFileSync(join(folder,'list.txt'),list.filter(file=>file!==join(folder,name)).join('\n')+'\n');
      const missing=spawnSync(process.execPath,[join(root,'raysynapse/device/pack-upscaling.mjs'),join(folder,'list.txt'),join(root,'raysynapse/device/upscaling/NOTICE.txt'),join(folder,'shaders.json')],{encoding:'utf8',timeout:20000});
      assert.notEqual(missing.status,0,`incomplete group missing ${name} must fail`);
    }
  }finally{rmSync(folder,{recursive:true,force:true});}
});

const source=readFileSync(join(root,'raysynapse/device/webgpu/upscale-load.cpp'),'utf8');
function loader(reply) {
  const body=source.match(/EM_JS\(int, raysynapse_upscale_group, \(const char\* path\), \{([\s\S]*?)\n\}\);/)?.[1];
  assert.ok(body,'loader entry point');
  const forgetting=source.match(/EM_JS\(void, raysynapse_upscale_forget, \(const char\* path\), \{([\s\S]*?)\n\}\);/)?.[1];
  assert.ok(forgetting,'retry entry point');
  let fetches=0;const written=new Map(),module={};
  const poll=vm.runInNewContext(`(function(path){${body}\n})`,{Module:module,UTF8ToString:value=>value,
    locateFile:file=>`https://files.invalid/${file}`,fetch:async address=>{++fetches;assert.equal(address,'https://files.invalid/upscaling/shaders.json');return reply;},
    FS:{mkdirTree:()=>{},writeFile:(path,text)=>written.set(path,text)}});
  const forget=vm.runInNewContext(`(function(path){${forgetting}\n})`,{Module:module,UTF8ToString:value=>value});
  return {poll,forget,written,module,fetches:()=>fetches};
}
const tick=()=>new Promise(done=>setImmediate(done));
test('loader fetches once on first use and publishes readiness after all files exist',async()=>{
  const state=loader({ok:true,text:async()=>JSON.stringify({format:1,notice,files})});
  assert.equal(state.fetches(),0,'absent option never calls the loader');
  assert.equal(state.poll('/custom-shaders'),0);
  assert.equal(state.poll('/custom-shaders'),0);
  await tick();
  assert.equal(state.poll('/custom-shaders'),1);
  assert.equal(state.fetches(),1);
  assert.equal(state.written.size,Object.keys(files).length);
  for(const [name,text] of Object.entries(files))assert.equal(state.written.get(`/custom-shaders/${name}`),text);
});
test('loader keeps missing/malformed shader groups failed without partial files or repeated requests',async()=>{
  for(const reply of [{ok:false,status:404},{ok:true,text:async()=>JSON.stringify({format:1,notice:'',files})},
    {ok:true,text:async()=>JSON.stringify({format:1,notice,files:{...files,'../wrong.wgsl':'bad'}})},
    {ok:true,text:async()=>JSON.stringify({format:1,notice,files:Object.fromEntries(Object.entries(files).slice(1))})},
    ...['upscale-snapshot.wgsl','upscale-composite.wgsl','upscale-reactive.wgsl','upscale-reflection-mask.wgsl','upscale-reflection-snapshot.wgsl','upscale-cloud-picture.wgsl','upscale-cloud-mask.wgsl'].map(missing=>
      ({ok:true,text:async()=>JSON.stringify({format:1,notice,files:Object.fromEntries(Object.entries(files).filter(([name])=>name!==missing))})})),
    {ok:true,text:async()=>JSON.stringify({format:1,notice,files:{...files,'fsr31-unknown.wgsl':'bad'}})}]) {
    const state=loader(reply);assert.equal(state.poll('/shaders'),0);await tick();
    assert.equal(state.poll('/shaders'),-1);assert.equal(state.fetches(),1);assert.equal(state.written.size,0);
    assert.ok(state.module.raysynapseUpscaleGroups.get('/shaders').error);
  }
});
test('an edit asks for a failed download again and leaves every other group alone',async()=>{
  const reply={ok:false,status:503},state=loader(reply);
  state.forget('/shaders');
  assert.equal(state.poll('/shaders'),0);
  state.forget('/shaders');assert.equal(state.poll('/shaders'),0);await tick();
  assert.equal(state.poll('/shaders'),-1);assert.equal(state.fetches(),1,'a download that still runs is not started twice');
  Object.assign(reply,{ok:true,text:async()=>JSON.stringify({format:1,notice,files})});
  assert.equal(state.poll('/shaders'),-1,'no retry without an edit');
  state.forget('/shaders');
  assert.equal(state.poll('/shaders'),0);await tick();
  assert.equal(state.poll('/shaders'),1);assert.equal(state.fetches(),2);
  state.forget('/shaders');assert.equal(state.poll('/shaders'),1);assert.equal(state.fetches(),2);
  // The TypeScript package installs the group itself, and this loader cannot fetch it.
  state.module.raysynapseUpscaleGroups.set('/package',{state:-1,error:'404'});
  state.forget('/package');assert.equal(state.poll('/package'),-1);assert.equal(state.fetches(),2);
});
test('a nonphotometric target may stage the core group without camera variants',async()=>{
  const core=Object.fromEntries(Object.entries(files).filter(([name])=>!name.startsWith('upscale-camera-')));
  const state=loader({ok:true,text:async()=>JSON.stringify({format:1,notice,files:core})});
  assert.equal(state.poll('/shaders'),0);await tick();
  assert.equal(state.poll('/shaders'),1);assert.equal(state.written.size,29);
});
