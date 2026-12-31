// SPDX-License-Identifier: MIT
// Installed only in the review recorder's page, before its WebGPU device exists.
// It copies actual bound inputs and the sharp result; no renderer shader changes.
export function installRecorder(mode) {
  if(!['fsr','reference'].includes(mode))throw Error('Recorder mode');
  const require=(condition,message)=>{if(!condition)throw Error('Recorder: '+message);};
  const views=new WeakMap(),groups=new WeakMap(),buffers=new WeakMap(),pipelines=new WeakMap(),passes=new WeakMap(),encoders=new WeakMap(),commands=new WeakMap();
  const state={armed:false,frame:0,pending:null,captures:0,compilations:0,programs:[],sources:[],readback:null,readbackBytes:0};
  const hash=async text=>Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',new TextEncoder().encode(text))),v=>v.toString(16).padStart(2,'0')).join('');
  const createTexture=GPUDevice.prototype.createTexture;
  GPUDevice.prototype.createTexture=function(desc){
    const readable=(desc.sampleCount??1)===1 && ['rgba16float','depth32float','rg8unorm','r32float'].includes(desc.format);
    return createTexture.call(this,readable?{...desc,usage:desc.usage|GPUTextureUsage.COPY_SRC}:desc);
  };
  const createView=GPUTexture.prototype.createView;
  GPUTexture.prototype.createView=function(desc={}){const view=createView.call(this,desc);views.set(view,{texture:this,desc});return view;};
  const createBuffer=GPUDevice.prototype.createBuffer;
  GPUDevice.prototype.createBuffer=function(desc){const buffer=createBuffer.call(this,desc);
    if(desc.label==='FSR constants'){require(desc.size===192,'FSR constant size changed');buffers.set(buffer,new Uint8Array(192));}
    return buffer;};
  const writeBuffer=GPUQueue.prototype.writeBuffer;
  GPUQueue.prototype.writeBuffer=function(buffer,offset,data,dataOffset=0,size){
    const result=writeBuffer.call(this,buffer,offset,data,dataOffset,size),target=buffers.get(buffer);
    if(target){const view=ArrayBuffer.isView(data),unit=view?(data.BYTES_PER_ELEMENT??1):1;
      const length=(size??(data.byteLength/unit-dataOffset))*unit;
      require(Number.isInteger(offset) && offset>=0 && offset+length<=192,'constant write range');
      target.set(new Uint8Array(view?data.buffer:data,(view?data.byteOffset:0)+dataOffset*unit,length),offset);}
    return result;
  };
  const createGroup=GPUDevice.prototype.createBindGroup;
  GPUDevice.prototype.createBindGroup=function(desc){const group=createGroup.call(this,desc);groups.set(group,new Map(desc.entries.map(entry=>[entry.binding,entry.resource])));return group;};
  const createShader=GPUDevice.prototype.createShaderModule;
  GPUDevice.prototype.createShaderModule=function(desc){++state.compilations;state.sources.push(hash(desc.code).then(sha256=>({label:desc.label??'',sha256,bytes:new TextEncoder().encode(desc.code).length})));return createShader.call(this,desc);};
  for(const name of ['createComputePipeline','createComputePipelineAsync','createRenderPipeline','createRenderPipelineAsync']){
    const original=GPUDevice.prototype[name];
    GPUDevice.prototype[name]=function(desc){++state.compilations;const record={method:name,label:desc.label??'',samples:desc.vertex?(desc.multisample?.count??1):null};state.programs.push(record);
      const result=original.call(this,desc);if(name.endsWith('Async'))return result.then(value=>{pipelines.set(value,record);return value;});pipelines.set(result,record);return result;};
  }
  const texture=(group,binding,name)=>{const entry=groups.get(group)?.get(binding),view=views.get(entry);
    require(view && (view.desc.baseMipLevel??0)===0 && (view.desc.baseArrayLayer??0)===0,`${name} has a known base texture view`);return view.texture;};
  const constants=group=>{const entry=groups.get(group)?.get(0),bytes=buffers.get(entry?.buffer);
    require(bytes && (entry.offset??0)===0 && (entry.size??192)===192,'bound FSR constants');return bytes.slice();};
  const layout=(name,image,width,height,format,bpp)=>{
    require(image && image.width===width && image.height===height && image.depthOrArrayLayers===1 && image.sampleCount===1 && image.format===format,`${name} size/format/samples`);
    return {name,image,width,height,format,bpp,row:Math.ceil(width*bpp/256)*256};};
  function copy(encoder,list,constantBytes=null) {
    require(state.armed && !state.pending,'one submitted capture per requested frame');
    let bytes=0;for(const plane of list){plane.offset=bytes;bytes+=plane.row*plane.height;}
    require(bytes<=16*1024*1024,'readback exceeds16MiB');
    if(!state.readback){state.readback=window.device.createBuffer({label:'Renderer recording readback',size:bytes,usage:GPUBufferUsage.COPY_DST|GPUBufferUsage.MAP_READ});state.readbackBytes=bytes;}
    require(state.readbackBytes===bytes,'readback extent changed');
    for(const plane of list)encoder.copyTextureToBuffer({texture:plane.image,aspect:plane.format==='depth32float'?'depth-only':'all'},
      {buffer:state.readback,offset:plane.offset,bytesPerRow:plane.row,rowsPerImage:plane.height},{width:plane.width,height:plane.height,depthOrArrayLayers:1});
    state.pending={frame:state.frame,list,constants:constantBytes,encoder,submitted:false};++state.captures;
  }
  const finishEncoder=GPUCommandEncoder.prototype.finish,submit=GPUQueue.prototype.submit;
  GPUCommandEncoder.prototype.finish=function(...args){const command=finishEncoder.apply(this,args);
    if(state.pending?.encoder===this)commands.set(command,state.pending);return command;};
  GPUQueue.prototype.submit=function(commandBuffers){const list=Array.from(commandBuffers),result=submit.call(this,list);
    for(const command of list){const pending=commands.get(command);if(pending)pending.submitted=true;}return result;};
  const beginCompute=GPUCommandEncoder.prototype.beginComputePass;
  GPUCommandEncoder.prototype.beginComputePass=function(desc={}){const pass=beginCompute.call(this,desc);passes.set(pass,{encoder:this,label:desc.label??'',groups:[],pipeline:null});return pass;};
  const setPipeline=GPUComputePassEncoder.prototype.setPipeline,setGroup=GPUComputePassEncoder.prototype.setBindGroup,dispatch=GPUComputePassEncoder.prototype.dispatchWorkgroups,end=GPUComputePassEncoder.prototype.end;
  GPUComputePassEncoder.prototype.setPipeline=function(value){const pass=passes.get(this);if(pass)pass.pipeline=pipelines.get(value);return setPipeline.call(this,value);};
  GPUComputePassEncoder.prototype.setBindGroup=function(index,value,...rest){const pass=passes.get(this);if(pass){pass.groups[index]=value;
      if(pass.label.startsWith('fsr31-'))require(!rest[0] || rest[0].length===0,'unexpected dynamic FSR offsets');}return setGroup.call(this,index,value,...rest);};
  GPUComputePassEncoder.prototype.dispatchWorkgroups=function(...args){
    const pass=passes.get(this);
    if(state.armed && mode==='fsr' && pass?.label.startsWith('fsr31-')){
      require(pass.pipeline?.label.startsWith(pass.label+'-'),'FSR program identity');
      let frame=encoders.get(pass.encoder);if(!frame){frame={};encoders.set(pass.encoder,frame);}
      if(pass.label==='fsr31-prepare-inputs'){
        require(!frame.color,'one FSR view per frame');frame.constants=constants(pass.groups[0]);
        frame.color=texture(pass.groups[0],3,'color');frame.motion=texture(pass.groups[0],4,'motion');frame.depth=texture(pass.groups[0],5,'depth');
      } else if(pass.label==='fsr31-prepare-reactivity'){
        frame.masks=texture(pass.groups[0],5,'masks');frame.exposure=texture(pass.groups[0],9,'exposure');
      } else if(pass.label==='fsr31-accumulate'){
        require(frame.color && frame.masks && frame.exposure && !frame.result,'all FSR inputs and one accumulate dispatch were observed');
        const now=constants(pass.groups[0]);require(frame.constants.every((v,i)=>v===now[i]),'FSR constants changed between passes');
        require(texture(pass.groups[0],3,'accumulate exposure')===frame.exposure && texture(pass.groups[0],10,'accumulate color')===frame.color && texture(pass.groups[0],11,'accumulate depth')===frame.depth,'FSR input identity changed');
        frame.result=texture(pass.groups[0],13,'result');pass.capture=frame;
      }
    }
    return dispatch.apply(this,args);
  };
  GPUComputePassEncoder.prototype.end=function(){const pass=passes.get(this),result=end.call(this);
    if(pass?.capture){const f=pass.capture;copy(pass.encoder,[layout('exposure',f.exposure,1,1,'r32float',4),layout('color',f.color,640,360,'rgba16float',8),
      layout('depth',f.depth,960,540,'depth32float',4),layout('motion',f.motion,960,540,'rgba16float',8),layout('masks',f.masks,960,540,'rg8unorm',2),
      layout('result',f.result,960,540,'rgba16float',8)],f.constants);}
    return result;};
  const beginRender=GPUCommandEncoder.prototype.beginRenderPass,renderEnd=GPURenderPassEncoder.prototype.end;
  GPUCommandEncoder.prototype.beginRenderPass=function(desc){const pass=beginRender.call(this,desc);
    if(state.armed && mode==='reference' && desc.label==='Temporal resolve'){
      require(desc.colorAttachments.length===2,'stock resolve attachment count');
      const view=views.get(desc.colorAttachments[1]?.view);require(view,'stock sharp history view');
      passes.set(pass,{encoder:this,reference:view.texture});}
    return pass;};
  GPURenderPassEncoder.prototype.end=function(){const pass=passes.get(this),result=renderEnd.call(this);
    if(pass?.reference)copy(pass.encoder,[layout('reference',pass.reference,960,540,'rgba16float',8)]);return result;};
  window.rendererRecorder={
    begin(frame){require(Number.isInteger(frame) && frame>=1 && frame<=40 && !state.pending,'recording frame');state.frame=frame;state.armed=true;},
    pause(){require(!state.pending,'pending frame cannot be discarded');state.armed=false;},
    pending(){return !!state.pending;},
    compilations(){return state.compilations;},
    async collect(){
      const pending=state.pending;require(pending?.submitted,'the captured encoder was not submitted');
      await window.device.queue.onSubmittedWorkDone();await state.readback.mapAsync(GPUMapMode.READ);
      let packet;
      try {const mapped=new Uint8Array(state.readback.getMappedRange()),size=(pending.constants?192:0)+pending.list.reduce((sum,p)=>sum+p.width*p.height*p.bpp,0);
        packet=new Uint8Array(size);let at=0;if(pending.constants){packet.set(pending.constants);at=192;}
        for(const plane of pending.list)for(let y=0;y<plane.height;++y){const row=plane.width*plane.bpp;packet.set(mapped.subarray(plane.offset+y*plane.row,plane.offset+y*plane.row+row),at);at+=row;}
      } finally {state.readback.unmap();}
      const response=await fetch(`/capture/${mode}/${String(pending.frame).padStart(4,'0')}`,{method:'POST',body:packet});
      require(response.ok,await response.text());state.pending=null;state.armed=false;
      return {frame:pending.frame,bytes:packet.length,readbackBytes:state.readbackBytes};
    },
    async summary(){return {mode,captures:state.captures,readbackBytes:state.readbackBytes,programs:state.programs,sources:await Promise.all(state.sources)};},
    close(){state.readback?.destroy();state.readback=null;state.pending=null;state.armed=false;},
  };
}
