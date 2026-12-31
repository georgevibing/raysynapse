// SPDX-License-Identifier: MIT
// Pure assertions shared with CPU negative controls; no browser imports.
import assert from 'node:assert/strict';
import {isDeepStrictEqual} from 'node:util';

export function active(row,mode,name) {
  if(mode<=0)return;
  assert.equal(row.state.active,'fsr31',`${name} draws FSR`);
  assert.equal(row.state.sceneSamples,1,`${name} uses one scene sample`);
  assert.equal(row.state.requestedSamples,4,`${name} reports the requested four samples`);
  // Automatic may report an earlier vendor refusal while built-in FSR draws.
  assert.equal(row.state.preparing,false,`${name} finished preparation`);
}
export function steady(row,frame,name) {
  if(frame<8)return;
  assert.equal(row.compilations,0,`${name} steady shader compilation`);
  assert.equal(row.allocations,0,`${name} steady GPU allocation`);
}
export function refused(row,reason,name) {
  assert.equal(row.state.reason,reason,`${name} reports the injected refusal`);
  assert.ok(['temporal','stock','single'].includes(row.state.active)||row.state.heldLastPicture,`${name} retains a picture or draws fallback`);
  assert.ok(row.state.outputWidth>0 && row.state.outputHeight>0,`${name} has a completed picture`);
}
export function absent(current,base) {
  assert.equal(base.pictures.length,40,'base has 40 pictures');
  assert.equal(current.pictures.length,40,'current has 40 pictures');
  assert.ok(base.proof.shaders.length>0 && base.proof.frames.length===40,'base has actual shader/frame observations');
  assert.ok(!current.requests.some(url=>url.includes('/upscaling/')),'absent fetched no optional shader group');
  const flat=({proof,...row})=>({...row,...proof}),differs=Object.keys(flat(base)).filter(key=>!isDeepStrictEqual(flat(base)[key],flat(current)[key]));
  assert.deepEqual(current,base,`Absent option changes ${differs.join(', ')||'what is observed'}`);
}

export function offEquivalent(current,base,frames=40) {
  const name=current.name,limitExtraBytes=1024*1024;
  for(const record of [base,current]) {
    assert.equal(record.pictures?.length,frames,`${record.name} has ${frames} pictures`);
    assert.equal(record.frames?.length,frames,`${record.name} has ${frames} memory observations`);
    assert.ok(record.pictures.every(([frame,hash],index)=>frame===index+1 && typeof hash==='string' && hash.length>0),`${record.name} has consecutive picture hashes`);
  }
  assert.deepEqual(current.pictures,base.pictures,`${name} differs from the absent picture after the same reset`);
  let maximumExtraBytes=-Infinity,maximumBytes=0,absentMaximumBytes=0;
  for(let i=0;i<frames;++i) {
    const row=current.frames[i],ordinary=base.frames[i];
    assert.equal(ordinary.rasterSamples,4,'absent comparison uses four samples');
    assert.equal(row.rasterSamples,4,`${name} restores four raster samples`);
    assert.equal(row.state.sceneSamples,4,`${name} reports four scene samples`);
    assert.equal(row.state.requestedSamples,4,`${name} keeps the requested four samples`);
    assert.equal(row.state.requestedMode,0,`${name} request is off`);
    assert.equal(row.state.preparing,false,`${name} completed its profile restoration`);
    for(const observed of [ordinary,row]) {
      assert.equal(observed.memory?.tracked,true,`${name} uses tracked total GPU memory`);
      assert.ok(Number.isSafeInteger(observed.memory.bytes) && observed.memory.bytes>=0,`${name} has a valid total GPU byte count`);
    }
    const extra=row.memory.bytes-ordinary.memory.bytes;
    assert.ok(extra<=limitExtraBytes,`${name} frame ${i+1} holds ${extra} extra GPU bytes; limit ${limitExtraBytes}`);
    maximumExtraBytes=Math.max(maximumExtraBytes,extra);maximumBytes=Math.max(maximumBytes,row.memory.bytes);
    absentMaximumBytes=Math.max(absentMaximumBytes,ordinary.memory.bytes);
  }
  return {frames,maximumBytes,absentMaximumBytes,maximumExtraBytes,limitExtraBytes};
}

export function initialOn(programs) {
  assert.ok(Array.isArray(programs) && programs.length>0,'initial-on observes actual pipeline creation');
  for(const program of programs) {
    assert.equal(program.samples,1,`initial-on compiled a four-sample pipeline: ${program.label}`);
    assert.equal(program.readsMultisampled,false,`initial-on compiled a multisample reader: ${program.label}`);
  }
}

export function targetSettled(row,mode,side) {
  for(const [name,state] of [['window',row.state],['target',row.target]]) {
    assert.ok(state,`${name} state exists`);
    assert.equal(state.requestedMode,mode,`${name} keeps its request`);
    assert.equal(state.preparing,false,`${name} completed target/profile preparation`);
    assert.equal(state.heldLastPicture,false,`${name} resumed drawing`);
    assert.equal(state.sceneSamples,mode===0?4:1,`${name} uses the requested active profile`);
    assert.equal(state.requestedSamples,4,`${name} keeps the four-sample game setting`);
    if(mode)assert.equal(state.active,'fsr31',`${name} draws FSR after the target edit`);
  }
  assert.equal(row.rasterSamples,mode===0?4:1,'window raster profile follows the requests');
  assert.equal(row.target.outputWidth,side,'target replacement width');
  assert.equal(row.target.outputHeight,side,'target replacement height');
}

export function retainedPicture(row,previous) {
  assert.ok(previous && typeof previous.picture==='string','a prior completed window picture exists');
  assert.equal(row.picture,previous.picture,'pending target/profile edit retains the whole last window picture');
  assert.equal(row.state.historyFrames,previous.state.historyFrames,'pending edit does not advance window history');
  if(row.target && previous.target)
    assert.ok(row.target.historyFrames<=previous.target.historyFrames,'pending edit does not advance target history');
}

export function skippedTarget(row,previous) {
  assert.ok(previous && typeof previous.targetPicture==='string','a prior completed target picture exists');
  assert.equal(row.targetPicture,previous.targetPicture,'skipped target retains its actual displayed picture');
  assert.equal(row.target.historyFrames,previous.target.historyFrames,'skipped target history does not advance');
}

export function fsrAllocationRefusal(injection) {
  assert.equal(injection.count,1,'one FSR graph allocation scope was refused');
  assert.equal(injection.scopes.length,1,'one refused scope was observed');
  const labels=injection.scopes[0];
  assert.ok(labels.length>0 && labels.every(label=>typeof label==='string'),'refused allocations have recorded labels');
  assert.ok(labels.some(label=>label.startsWith('FSR ')),'the refused scope owns FSR graph resources');
  assert.ok(labels.every(label=>label.startsWith('FSR ')),'raster, target and stock allocations did not consume the FSR fault');
}

export function targetAllocationRefusal(injection) {
  assert.equal(injection.count,1,'one target candidate allocation scope was refused');
  assert.equal(injection.scopes.length,1,'one refused target scope was observed');
  const labels=injection.scopes[0];
  assert.ok(labels.every(label=>typeof label==='string'),'refused target allocations have recorded labels');
  assert.ok(labels.includes('HDR display target'),'the refused scope owns the replacement display target');
  assert.ok(!labels.some(label=>label.startsWith('FSR ')),'FSR allocations did not consume the target fault');
}

export function cameraAllocationRefusal(injection) {
  assert.equal(injection.count,1,'one camera allocation scope was refused');
  assert.equal(injection.scopes.length,1,'one refused camera scope was observed');
  const labels=injection.scopes[0];
  assert.ok(labels.includes('Camera depth'),'the refused scope owns the camera images');
  assert.ok(!labels.some(label=>label.startsWith('FSR ')),'FSR allocations did not consume the camera fault');
}
// A refusal stands in later frames, keeps the picture and asks for nothing.
export function restingRefusal(row,refusal,before) {
  assert.equal(row.state.reason,'memoryRefused','the refusal stands');
  assert.equal(row.state.preparing,false,'a refusal is not a preparation');
  assert.equal(row.state.heldLastPicture,true,'a refused camera keeps the last picture');
  assert.equal(row.picture,before.picture,'the last picture is whole');
  assert.equal(row.scopes,refusal.scopes,'a refused camera asks for no images in later frames');
}

export function settledRecovery(rows,ordinary) {
  assert.ok(Number.isSafeInteger(ordinary?.state?.gpuBytes) && ordinary.state.gpuBytes>0,'ordinary Quality has accounted GPU bytes');
  assert.ok(rows.length>=1 && rows.length<=8,'recovery observes at most eight extra frames');
  const expected=ordinary.state.gpuBytes;
  for(const row of rows) {
    active(row,2,'settled memory recovery');
    assert.ok(Number.isSafeInteger(row.state.gpuBytes) && row.state.gpuBytes>0,'recovery has accounted GPU bytes');
    for(const field of ['width','height','outputWidth','outputHeight','formatTier'])
      assert.equal(row.state[field],ordinary.state[field],`recovery preserves ordinary Quality ${field}`);
  }
  return rows.length>=2 && rows.slice(-2).every(row=>row.state.gpuBytes===expected);
}
export function recoveryBudget(rows,ordinary) {
  assert.ok(settledRecovery(rows,ordinary),'Quality GPU memory did not return to its ordinary value on two consecutive frames within eight extra frames');
  return {extraFrames:rows.length,ordinaryBytes:ordinary.state.gpuBytes,settledBytes:rows.at(-1).state.gpuBytes};
}

// Profiler traces hold individual GPU pass durations in microseconds. The
// ordinary summary is an average and cannot supply a median of frame costs.
export function sceneTiming(trace,name) {
  assert.ok(Array.isArray(trace?.traceEvents),`${name} has a profiler trace`);
  const passes=trace.traceEvents.filter(row=>row.ph==='X' && row.tid===0 && row.name==='Opaque and transparent');
  assert.equal(passes.length,40,`${name} has one measured scene pass for each of the 40 frames`);
  const milliseconds=passes.map(row=>{
    assert.ok(Number.isFinite(row.dur) && row.dur>=0,`${name} has a finite GPU duration`);
    return row.dur/1000;
  });
  const sorted=[...milliseconds].sort((a,b)=>a-b),medianMs=(sorted[19]+sorted[20])/2;
  assert.ok(medianMs>0,`${name} has a positive GPU scene median`);
  return {pass:'Opaque and transparent',samples:40,medianMs,milliseconds};
}

export function sceneTable(records) {
  const base=records.find(row=>row.name==='stock-one-sample');
  assert.ok(Number.isFinite(base?.sceneGpu?.medianMs) && base.sceneGpu.medianMs>0,'one-sample stock GPU baseline is measured');
  const limits={native:{gate:1.25,target:1.10},quality:{gate:.75,target:.60}};
  return records.filter(row=>row.sceneGpu).map(row=>{
    assert.ok(Number.isFinite(row.sceneGpu.medianMs) && row.sceneGpu.medianMs>0,`${row.name} GPU median is measured`);
    const ratio=row.sceneGpu.medianMs/base.sceneGpu.medianMs,rule=limits[row.name];
    return {mode:row.name,sceneGpuMedianMs:row.sceneGpu.medianMs,ratio,gate:rule?.gate??null,target:rule?.target??null,
      gatePassed:rule ? ratio<=rule.gate : null,targetMet:rule ? ratio<=rule.target : null,
      shaderModules:row.programs?.created.shaderModules??null,pipelines:row.programs?.created.pipelines??null};
  });
}
export function sceneBudget(table) {
  for(const [name,limit] of [['native',1.25],['quality',.75]]) {
    const row=table.find(row=>row.mode===name);
    assert.ok(Number.isFinite(row?.ratio),`${name} GPU scene ratio is measured`);
    assert.ok(row.ratio<=limit,`${name} GPU scene cost ${row.ratio.toFixed(3)}x exceeds ${limit.toFixed(2)}x one-sample stock`);
  }
}
