// SPDX-License-Identifier: MIT
// CPU-only negative controls for deferred target/profile assertions.
import assert from 'node:assert/strict';
import test from 'node:test';
import { absent, targetSettled, retainedPicture, skippedTarget, fsrAllocationRefusal, targetAllocationRefusal, cameraAllocationRefusal, restingRefusal } from './diagnostic-checks.mjs';

const state=(mode=2)=>({requestedMode:mode,active:mode?'fsr31':'off',sceneSamples:mode?1:4,requestedSamples:4,
  preparing:false,heldLastPicture:false,outputWidth:320,outputHeight:320,historyFrames:5});
const frame=(mode=2)=>({state:state(mode),target:state(mode),rasterSamples:mode?1:4,picture:'window',targetPicture:'target'});

test('the absent option names what it changes',()=>{
  const starter=()=>({pictures:Array.from({length:40},(_,i)=>[i+1,'picture']),requests:['/game.js'],
    proof:{shaders:['a'],pipelines:['p'],draws:80,frames:Array(40).fill({draws:2,bytes:9})}});
  absent(starter(),starter());
  const changed=starter();changed.pictures[39]=[40,'other'];changed.proof.draws=81;
  assert.throws(()=>absent(changed,starter()),/changes pictures, draws/);
  const texts=starter();texts.proof.shaders=['b'];
  assert.throws(()=>absent(texts,starter()),/changes shaders/);
  const fetches=starter();fetches.requests.push('/upscaling/shaders.json');
  assert.throws(()=>absent(fetches,fetches),/no optional shader group/);
});

test('target/profile completion requires both views, correct size and settled off state',()=>{
  targetSettled(frame(),2,320);targetSettled(frame(0),0,320);
  for(const [which,patch] of [['state',{preparing:true}],['target',{preparing:true}],['target',{heldLastPicture:true}],
    ['target',{outputWidth:384}],['target',{requestedMode:0}],['target',{active:'temporal'}],['state',{sceneSamples:4}]]) {
    const row=frame();Object.assign(row[which],patch);assert.throws(()=>targetSettled(row,2,320));
  }
  const off=frame(0);off.target.preparing=true;assert.throws(()=>targetSettled(off,0,320),/completed/);
});

test('a pending transaction must keep the actual full picture and cannot advance history',()=>{
  const prior=frame(),held=frame();held.state.heldLastPicture=true;retainedPicture(held,prior);
  held.target.historyFrames=0;retainedPicture(held,prior); // A new logical target invalidates its history.
  for(const change of [row=>row.picture='changed',row=>++row.state.historyFrames,row=>++row.target.historyFrames]) {
    const row=frame();change(row);assert.throws(()=>retainedPicture(row,prior));
  }
  assert.throws(()=>retainedPicture(frame(),null),/prior completed/);
});

test('a skipped target retains its inset pixels and last completed history count',()=>{
  const prior=frame();skippedTarget(frame(),prior);
  const picture=frame();picture.targetPicture='changed';assert.throws(()=>skippedTarget(picture,prior),/displayed picture/);
  const history=frame();++history.target.historyFrames;assert.throws(()=>skippedTarget(history,prior),/history/);
  assert.throws(()=>skippedTarget(frame(),null),/prior completed/);
});

test('the memory fault belongs to FSR graph allocations rather than target or raster work',()=>{
  fsrAllocationRefusal({count:1,scopes:[['FSR frameInfo 0','FSR constants']]});
  for(const injection of [{count:0,scopes:[]},{count:2,scopes:[['FSR constants'],['FSR constants']]},
    {count:1,scopes:[['Camera depth']]},{count:1,scopes:[['Upscale composed color']]},
    {count:1,scopes:[['FSR constants','Target display']]},{count:1,scopes:[[]]}])
    assert.throws(()=>fsrAllocationRefusal(injection));
});

test('the camera fault names its images, and a standing refusal asks for nothing',()=>{
  cameraAllocationRefusal({count:1,scopes:[['Camera depth','Camera color']]});
  for(const injection of [{count:0,scopes:[]},{count:1,scopes:[['Camera color']]},{count:1,scopes:[['Camera depth','FSR constants']]}])
    assert.throws(()=>cameraAllocationRefusal(injection));
  const before={picture:'last'},refusal={scopes:3};
  const row=(patch={},own={})=>({state:{reason:'memoryRefused',preparing:false,heldLastPicture:true,...patch},picture:'last',scopes:3,...own});
  restingRefusal(row(),refusal,before);
  for(const bad of [row({reason:'none'}),row({preparing:true}),row({heldLastPicture:false}),row({},{picture:'new'}),row({},{scopes:4})])
    assert.throws(()=>restingRefusal(bad,refusal,before));
});

test('the target fault identifies its replacement display image independently of the FSR fault',()=>{
  targetAllocationRefusal({count:1,scopes:[['HDR display target','Camera depth','Camera color']]});
  for(const injection of [{count:0,scopes:[]},{count:2,scopes:[['HDR display target']]},
    {count:1,scopes:[['FSR frameInfo 0','FSR constants']]},{count:1,scopes:[['Camera depth']]},
    {count:1,scopes:[['HDR display target','FSR constants']]},{count:1,scopes:[[]]}])
    assert.throws(()=>targetAllocationRefusal(injection));
});
