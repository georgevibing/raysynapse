// SPDX-License-Identifier: MIT
// CPU-only protocol, archive and mocked submission checks. No browser or GPU.
import assert from 'node:assert/strict';
import test from 'node:test';
import { mkdirSync, mkdtempSync, readFileSync } from 'node:fs';
import { resolve, join } from 'node:path';
import { inflateRawSync } from 'node:zlib';
import { createContext, runInContext } from 'node:vm';
import { captureContract as contract, capturedFrame, stockReference, CaptureZip, crc32, sha256 } from '../examples/kit-check/upscaling/record-renderer-codec.mjs';
import { installRecorder } from '../examples/kit-check/upscaling/record-renderer-hooks.mjs';
import { recorded } from '../examples/kit-check/upscaling/compare.mjs';

const colorBytes=640*360*8, depthBytes=960*540*4, motionBytes=960*540*8, maskBytes=960*540*2;
const maskStart=196+colorBytes+depthBytes+motionBytes;
function packet() {
  const bytes=Buffer.alloc(contract.packetBytes);
  const ints=(at,values)=>values.forEach((value,i)=>bytes.writeInt32LE(value,at+4*i));
  const floats=(at,values)=>values.forEach((value,i)=>bytes.writeFloatLE(value,at+4*i));
  for(const at of [0,8,32])ints(at,[640,360]);
  for(const at of [16,24,40,160])ints(at,[960,540]);
  floats(48,[80/(80-.05),-80*.05/(80-.05),1,360/640]);
  floats(64,[-.25,.25,0,0,1,1,2/3,2/3,0,0,1,18,0,1,1,0,1,1,1,1/3,-1/3]);
  bytes.writeUInt32LE(1,152);bytes.writeFloatLE(1,192);
  bytes[maskStart+maskBytes-2]=127;bytes[maskStart+maskBytes-1]=211;
  return bytes;
}

test('actual constants and complete physical planes become unchanged recorded-v1 input',()=>{
  const source=packet(),first=capturedFrame(source,1),decoded=recorded(first.input);
  assert.equal(first.input.length,contract.inputBytes);assert.equal(first.output.length,contract.outputBytes);
  assert.deepEqual(first.input.subarray(0,8),Buffer.from([82,83,85,80,73,78,0,1]));
  assert.deepEqual(first.input.subarray(92),source.subarray(196,maskStart+maskBytes));
  assert.deepEqual(first.output,source.subarray(maskStart+maskBytes));
  assert.deepEqual(first.constants,source.subarray(0,192));
  assert.equal(first.input.at(-2),127);assert.equal(first.input.at(-1),211);
  assert.equal(decoded.width,960);assert.equal(decoded.height,540);
  assert.equal(first.metadata.reset,true);assert.deepEqual(first.metadata.previousJitter,[0,0]);
  source.writeFloatLE(-.25,72);source.writeFloatLE(.25,76);
  source.writeFloatLE(.375,64);source.writeFloatLE(-.375,68);source.writeFloatLE(1,124);source.writeUInt32LE(0,152);
  const second=capturedFrame(source,2,first.constants);
  assert.equal(second.input.readUInt32LE(88),1);assert.equal(second.metadata.reset,false);
  assert.deepEqual(second.metadata.previousJitter,first.metadata.jitter);
  assert.equal(contract.rawMinimumBytes,40*(contract.inputBytes+contract.outputBytes+contract.referenceBytes));
  assert.ok(contract.rawMinimumBytes>contract.archiveLimit);
});

test('the recorder rejects unrepresentable constants, hidden history and malformed planes',()=>{
  const source=packet();
  assert.throws(()=>capturedFrame(source.subarray(1),1),/packet length/);
  for(const [at,value,pattern] of [[0,641,/render/],[108,17,/phase count/],[80,2,/motion scale/],
    [124,1,/provider age/],[116,2,/first exposure/],[72,.25,/jitter chain/],[48,NaN,/constant/],
    [196+colorBytes,2,/device depth/]]) {
    const saved=Buffer.from(source.subarray(at,at+4));
    if(at===0)source.writeInt32LE(value,at);else source.writeFloatLE(value,at);
    assert.throws(()=>capturedFrame(source,1),pattern);saved.copy(source,at);
  }
  source.writeUInt32LE(0,152);assert.throws(()=>capturedFrame(source,1),/reset/);source.writeUInt32LE(1,152);
  source.writeUInt16LE(0x7e00,196);assert.throws(()=>capturedFrame(source,1),/finite half/);source.writeUInt16LE(0,196);
  source.writeUInt16LE(0x7c00,maskStart+maskBytes);assert.throws(()=>capturedFrame(source,1),/finite result/);
});

test('sharp stock history converts half RGB directly without display or exposure scaling',()=>{
  const half=Buffer.alloc(contract.outputBytes);[0x3800,0x3c00,0x4000,0x7e00].forEach((value,i)=>half.writeUInt16LE(value,i*2));
  const rgb=stockReference(half);assert.equal(rgb.length,contract.referenceBytes);
  assert.deepEqual([0,4,8].map(at=>rgb.readFloatLE(at)),[.5,1,2]);
  assert.throws(()=>stockReference(half.subarray(1)),/length/);
  half.writeUInt16LE(0x7c00,0);assert.throws(()=>stockReference(half),/reference RGB/);
});

test('the bounded ZIP is standard deflate with exact names, CRCs, offsets and a strict size cap',async()=>{
  const root=resolve('out/upscaling-1d1');mkdirSync(root,{recursive:true});
  const folder=mkdtempSync(join(root,'record-renderer-cpu-')),path=join(folder,'capture.zip');
  const zip=new CaptureZip(path),files=new Map([
    ['renderer-turn-still/0001.rsup',Buffer.from('recorded input')],
    ['renderer-turn-still/0040.constants.bin',Buffer.from([0,1,2,255])],['capture.json',Buffer.from('{"complete":true}')],
  ]);
  try {
    for(const [name,data] of files)await zip.add(name,data);
    await assert.rejects(zip.add('capture.json',Buffer.alloc(0)),/duplicate/);
    for(const name of ['../capture.json','renderer-turn-still/0000.rsup','renderer-turn-still/0041.rsup'])
      await assert.rejects(zip.add(name,Buffer.alloc(0)),/entry name/);
    const size=zip.finish(),bytes=readFileSync(path);assert.equal(size,bytes.length);
    const end=bytes.length-22;assert.equal(bytes.readUInt32LE(end),0x06054b50);assert.equal(bytes.readUInt16LE(end+10),files.size);
    let central=bytes.readUInt32LE(end+16);
    for(const entry of zip.entries) {
      assert.equal(bytes.readUInt32LE(central),0x02014b50);assert.equal(bytes.readUInt32LE(central+42),entry.offset);
      const local=entry.offset,nameBytes=bytes.readUInt16LE(local+26),start=local+30+nameBytes;
      assert.equal(bytes.readUInt32LE(local),0x04034b50);assert.equal(bytes.readUInt16LE(local+8),8);
      assert.equal(bytes.subarray(local+30,start).toString(),entry.name);
      const data=inflateRawSync(bytes.subarray(start,start+entry.compressedBytes));
      assert.deepEqual(data,files.get(entry.name));assert.equal(crc32(data),bytes.readUInt32LE(local+14));assert.equal(sha256(data),entry.sha256);
      central+=46+bytes.readUInt16LE(central+28);
    }
    assert.equal(central,end);assert.equal(crc32(Buffer.from('123456789')),0xcbf43926);
  } finally {zip.close();}
  const limitedPath=join(folder,'bounded.partial.zip'),limited=new CaptureZip(limitedPath,40);
  try {await assert.rejects(limited.add('capture.json',Buffer.from('bounded')),/strict byte limit/);}
  finally {limited.close();}
  assert.ok(readFileSync(limitedPath).length<40);
});

function mockRecorder(mode) {
  const requests=[],context=createContext({TextEncoder,Uint8Array,ArrayBuffer,Promise,crypto:{subtle:{digest:async()=>new Uint8Array(32).buffer}},
    fetch:async(url,{body})=>{requests.push({url,body:Buffer.from(body)});return {ok:true,text:async()=>''};}});
  runInContext(`
    class GPUBuffer { constructor(desc){this.data=new ArrayBuffer(desc.size);} async mapAsync(){} getMappedRange(){return this.data;} unmap(){} destroy(){} }
    class GPUTexture { constructor(desc){Object.assign(this,desc);[this.width,this.height]=desc.size;this.depthOrArrayLayers=1;this.sampleCount=desc.sampleCount??1;this.data=new Uint8Array(this.width*this.height*({rgba16float:8,depth32float:4,rg8unorm:2,r32float:4}[desc.format]));} createView(){return {};} }
    class GPUQueue { writeBuffer(){} submit(commands){for(const command of commands)for(const run of command.operations)run();} async onSubmittedWorkDone(){} }
    class GPUComputePassEncoder {setPipeline(){} setBindGroup(){} dispatchWorkgroups(){} end(){}}
    class GPURenderPassEncoder {end(){}}
    class GPUCommandEncoder {constructor(){this.operations=[];} beginComputePass(){return new GPUComputePassEncoder();} beginRenderPass(){return new GPURenderPassEncoder();} finish(){return {operations:this.operations};}
      copyTextureToBuffer({texture},{buffer,offset,bytesPerRow},{width,height}){this.operations.push(()=>{const bpp=texture.data.length/(width*height),data=new Uint8Array(buffer.data);for(let y=0;y<height;y++)data.set(texture.data.subarray(y*width*bpp,(y+1)*width*bpp),offset+y*bytesPerRow);});}}
    class GPUDevice {constructor(){this.queue=new GPUQueue();} createTexture(desc){return new GPUTexture(desc);} createBuffer(desc){return new GPUBuffer(desc);} createBindGroup(){return {};} createShaderModule(){return {};} createComputePipeline(){return {};} async createComputePipelineAsync(){return {};} createRenderPipeline(){return {};} async createRenderPipelineAsync(){return {};} createCommandEncoder(){return new GPUCommandEncoder();}}
    const GPUTextureUsage={COPY_SRC:1},GPUBufferUsage={COPY_DST:2,MAP_READ:4},GPUMapMode={READ:1};
    const window=globalThis;
  `,context);
  runInContext(`(${installRecorder.toString()})(${JSON.stringify(mode)});window.device=new GPUDevice();`,context);
  return {context,requests,run:code=>runInContext(code,context)};
}

test('capture requires the exact encoder submission and strips padded physical mask rows',async()=>{
  const mock=mockRecorder('fsr'),source=packet();mock.context.constantBytes=new Uint8Array(source.subarray(0,192));
  mock.run(`
    const image=(width,height,format)=>device.createTexture({size:[width,height],format,usage:0});
    const color=image(640,360,'rgba16float'),depth=image(960,540,'depth32float'),motion=image(960,540,'rgba16float'),masks=image(960,540,'rg8unorm'),result=image(960,540,'rgba16float'),exposure=image(1,1,'r32float');
    new DataView(exposure.data.buffer).setFloat32(0,1,true);masks.data[masks.data.length-2]=127;masks.data[masks.data.length-1]=211;
    const constants=device.createBuffer({label:'FSR constants',size:192});device.queue.writeBuffer(constants,0,constantBytes);
    const group=entries=>device.createBindGroup({entries:entries.map(([binding,resource])=>({binding,resource}))});
    const uniform=[0,{buffer:constants}],prepare=group([uniform,[3,color.createView()],[4,motion.createView()],[5,depth.createView()]]),reactivity=group([uniform,[5,masks.createView()],[9,exposure.createView()]]),accumulate=group([uniform,[3,exposure.createView()],[10,color.createView()],[11,depth.createView()],[13,result.createView()]]);
    const encoder=device.createCommandEncoder();rendererRecorder.begin(1);
    for(const [label,inputs] of [['fsr31-prepare-inputs',prepare],['fsr31-prepare-reactivity',reactivity],['fsr31-accumulate',accumulate]]){
      const pass=encoder.beginComputePass({label});pass.setPipeline(device.createComputePipeline({label:label+'-wide'}));pass.setBindGroup(0,inputs);pass.dispatchWorkgroups(1);pass.end();
    }
  `);
  await assert.rejects(mock.run('rendererRecorder.collect()'),/not submitted/);
  mock.run('const command=encoder.finish();');
  await assert.rejects(mock.run('rendererRecorder.collect()'),/not submitted/);
  mock.run('device.queue.submit([device.createCommandEncoder().finish()]);');
  await assert.rejects(mock.run('rendererRecorder.collect()'),/not submitted/);
  mock.run('device.queue.submit([command]);');const summary=await mock.run('rendererRecorder.collect()');
  assert.equal(summary.bytes,contract.packetBytes);assert.equal(summary.readbackBytes,13317376);
  assert.equal(mock.requests.length,1);assert.equal(mock.requests[0].url,'/capture/fsr/0001');
  assert.deepEqual(mock.requests[0].body,source);capturedFrame(mock.requests[0].body,1);
  assert.equal(mock.run('rendererRecorder.pending()'),false);mock.run('rendererRecorder.close();');
});

test('stock capture reads sharp history attachment rather than the displayed attachment',async()=>{
  const mock=mockRecorder('reference');mock.run(`
    const display=device.createTexture({size:[960,540],format:'rgba16float',usage:0}),sharp=device.createTexture({size:[960,540],format:'rgba16float',usage:0});
    display.data[0]=23;sharp.data[0]=91;
    const encoder=device.createCommandEncoder();rendererRecorder.begin(1);
    encoder.beginRenderPass({label:'Temporal resolve',colorAttachments:[{view:display.createView()},{view:sharp.createView()}]}).end();
    device.queue.submit([encoder.finish()]);
  `);
  await mock.run('rendererRecorder.collect()');assert.equal(mock.requests[0].body.length,contract.outputBytes);
  assert.equal(mock.requests[0].body[0],91);assert.equal(mock.requests[0].url,'/capture/reference/0001');mock.run('rendererRecorder.close();');
});
