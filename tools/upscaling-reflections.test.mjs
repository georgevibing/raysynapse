// SPDX-License-Identifier: MIT
// CPU/compiler checks. Real reflection motion and disocclusion still need player footage.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

const root=resolve(import.meta.dirname,'..');
const shader='engine/device/shaders/upscaling/upscale-reflections.slang';
const read=file=>readFileSync(join(root,file),'utf8');
const folder=join(root,'out/upscaling-reflection-contracts');
const compiler=process.env.SLANGC??join(root,'out/tools/slang-2026.24/bin',process.platform==='win32'?'slangc.exe':'slangc');
const skip=!existsSync(compiler)?'Set SLANGC to the local compiler; nothing is downloaded':false;
const cxx=process.env.CXX??'clang++';
const cpuSkip=skip||(spawnSync(cxx,['--version'],{encoding:'utf8'}).status!==0?'A local C++ compiler is needed for shader CPU execution':false);
function run(command,args){
  const result=spawnSync(command,args,{cwd:root,encoding:'utf8',timeout:50000,maxBuffer:8*1024*1024});
  assert.ifError(result.error);assert.equal(result.status,0,result.stdout+result.stderr);
  assert.doesNotMatch(result.stdout+result.stderr,/\bwarning\b/i);
  return result;
}
function compile(source,name,entry,stage,target='wgsl',flags=[]){
  mkdirSync(folder,{recursive:true});
  const file=join(folder,`${name}.${target}`);
  run(compiler,[source,'-stage',stage,'-entry',entry,'-target',target,'-matrix-layout-column-major','-O2',
    ...(target==='wgsl'?['-DWEB=1']:[]),...flags,'-I','engine','-o',file]);
  return readFileSync(file,'utf8');
}
const slots=code=>[...code.matchAll(/@binding\((\d+)\)\s*@group\((\d+)\)/g)]
  .map(([,b,g])=>`${g}:${b}`).sort();

test('reflection helpers compile for both backends with the existing bridge layouts', {skip,timeout:210000},()=>{
  for(const [name,entry,stage,flags] of [['mask','reflectionMask','fragment',[]],
    ['snapshot','reflectionSnapshot','fragment',[]]]){
    const wgsl=compile(shader,name,entry,stage,'wgsl',flags);
    const hlsl=compile(shader,name,entry,stage,'hlsl',flags);
    assert.deepEqual(slots(wgsl),name==='mask'?['0:0','0:1','0:2','0:3','0:4']:['0:1']);
    assert.match(hlsl,/register\(t0\)/);
    if(name==='mask'){
      assert.match(wgsl,/@binding\(3\)[^\n]*texture_2d<f32>/);
      assert.match(wgsl,/@location\(0\) output_\d+ : vec2<f32>/);
      assert.doesNotMatch(wgsl,/textureStore|texture_storage/);
      assert.match(hlsl,/register\(t1\)/);assert.match(hlsl,/register\(t2\)/);
      assert.match(hlsl,/register\(b0\)/);assert.match(hlsl,/register\(b1\)/);
    }else{
      assert.match(wgsl,/@fragment\s+fn reflectionSnapshot/);
      assert.match(wgsl,/@location\(0\) output_\d+ : vec4<f32>/);
      assert.match(wgsl,/reflectionLight_\d+\(\(textureLoad\(\(sceneColor_\d+\)/);
      assert.doesNotMatch(wgsl,/textureStore|texture_storage|reflectionBefore/);
      assert.doesNotMatch(hlsl,/register\((?:t[12]|u0|b[01])\)/);
    }
    assert.doesNotMatch(wgsl,/textureSample|sampler|maskView|reactiveCoverage/);
  }
});

test('sharp feedback is exposed RGB with physical depth; receivers and virtual cameras retain distinct motion',()=>{
  assert.match(read('engine/device/shaders/upscaling/upscale-bridge.slang'),/color\.rgb\/=frame\.reserved\[1\]\.w/);
  assert.match(read('engine/device/shaders/upscaling/algorithm-accumulate.slang'),/data\.fHistoryColor \/= Exposure\(\);[\s\S]*StoreUpscaledOutput\(iPxHrPos, data\.fHistoryColor\)/);
  assert.match(read('engine/device/shaders/upscaling/fsr31-callbacks.slang'),/outResult\.Store\(p,float4\(color,axialDepth\)\)/);
  assert.match(read('engine/device/reflections.hpp'),/c\.eye = \{source\.eye, source\.gain > 0 \? 1 \/ source\.gain : 0\}/);
  assert.match(read('engine/device/shaders/reflections.slang'),/sum\.rgb\/sum\.a\*reflection\.eye\.w/);
  const camera=read('engine/device/shaders/transport-output.slang');
  const glass=camera.indexOf('if(traceGlass) {'),guard=camera.indexOf('if(frame.spare[0].y<=0. || frame.occlusion.y==-2.) {');
  const virtual=camera.indexOf('// Virtual colour already carries its own positive axial depth.');
  assert.ok(glass>0&&glass<guard&&guard<virtual);
  assert.match(camera.slice(glass,guard),/o\.motion=opaqueMotion/);
  assert.match(camera.slice(virtual),/o\.motion\.z=0\.;\s+o\.motion\.w=-o\.motion\.w/);
});

// Supply images to Slang's CPU implementation; all reactivity arithmetic is
// compiled from the renderer source, including negative-control variants.
function probe(variant='good'){
  mkdirSync(folder,{recursive:true});
  const stem=variant==='good'?'probe':`negative-${variant}`;let include=join(root,shader);
  if(variant!=='good'){
    include=join(folder,`${stem}-shader.slang`);
    let source=read(shader).replace('#include "upscale-bridge.slang"',`#include "${join(root,'engine/device/shaders/upscaling/upscale-bridge.slang').replaceAll('\\','/')}"`);
    if(variant==='no-motion'){
      assert.match(source,/motion\.xy-frame\.jitter\.zw/);
      source=source.replace('motion.xy-frame.jitter.zw','-frame.jitter.zw');
    } else if(variant==='one-texel'){
      const around='for(int j=-1;j<=1;j++) [unroll] for(int i=-1;i<=1;i++)';
      assert.ok(source.includes(around));
      source=source.replace(around,'for(int j=0;j<=0;j++) [unroll] for(int i=0;i<=0;i++)');
    }
    writeFileSync(include,source);
  }
  const source=join(folder,`${stem}.slang`);
  writeFileSync(source,`#include "${include.replaceAll('\\','/')}"
RWStructuredBuffer<float2> probeResult;
StructuredBuffer<float> probeFootprint;
[numthreads(1,1,1)] void probe(uint3 id:SV_DispatchThreadID) {
    probeResult[0]=reflectionResponse(float2(3.5,3.5),sceneMotion.Load(int3(3,3,0)),probeFootprint[0]);
}
`);
  const cpp=compile(source,stem,'probe','compute','cpp');
  const symbol=name=>{const found=cpp.match(new RegExp(`\\b${name}_\\d+\\b`));assert.ok(found,name);return found[0];};
  const host=join(folder,`${stem}-host.cpp`);
  writeFileSync(host,`#include "${stem}.cpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
using V4=Vector<float,4>; using V2=Vector<float,2>;
struct Image final:ITexture {
    V4 value[49]{};
    TextureDimensions GetDimensions(int=-1) override {TextureDimensions d{};d.width=d.height=7;d.numberOfLevels=1;return d;}
    void Load(const int32_t* p,void* out,size_t bytes) override {
        if(p[0]<0||p[0]>=7||p[1]<0||p[1]>=7||p[2]||bytes!=sizeof(V4)) std::abort();
        std::memcpy(out,&value[7*p[1]+p[0]],bytes);
    }
    void Sample(SamplerState,const float*,void*,size_t) override {std::abort();}
    void SampleLevel(SamplerState,const float*,float,void*,size_t) override {std::abort();}
};
int main(){
    ${symbol('Constants')} frame{};${symbol('BridgeConstants')} bridge{};${symbol('GlobalParams')} globals{};
    Image reflected,motion,before;V2 output{};float footprint=0;
    bridge.${symbol('renderSize')}=Vector<uint32_t,2>(7,7);
    globals.${symbol('frame')}=&frame;globals.${symbol('bridge')}=&bridge;
    globals.${symbol('sceneColor')}.texture=&reflected;globals.${symbol('sceneMotion')}.texture=&motion;
    globals.${symbol('reflectionBefore')}.texture=&before;globals.${symbol('probeResult')}={&output,1};
    globals.${symbol('probeFootprint')}={&footprint,1};
    ComputeThreadVaryingInput thread{};
    V4& motionHere=motion.value[7*3+3];
    const auto all=[](Image& image,V4 value){for(auto& texel:image.value) texel=value;};
    const auto reset=[&]{all(reflected,V4(8,4,2,1));all(before,V4(8,4,2,4));all(motion,V4(0,0,4,4));frame.${symbol('jitter')}=V4(0);frame.${symbol('reserved')}[1]=V4(0);footprint=0;};
    // The left half of the picture before, up to the column edge, reflected something bright.
    const auto bright=[&](int edge){for(int y=0;y<7;y++) for(int x=0;x<7;x++) before.value[7*y+x]=x<edge?V4(8,4,2,4):V4(0,0,0,4);};
    // reflectDither() of reflections.slang: which texels find something in one frame.
    const auto pattern=[](int x,int y,float number,float share){
        const float a=x+.5f+5.588238f*number,b=y+.5f+5.588238f*number,c=.06711056f*a+.00583715f*b,d=52.9829189f*(c-std::floor(c));
        return d-std::floor(d)<share;};
    const auto check=[&](const char* name,float reactive,float composition){
        probe_Thread(&thread,nullptr,&globals);
        if(std::abs(output.x-reactive)>.00001f||std::abs(output.y-composition)>.00001f){
            std::fprintf(stderr,"%s: %g,%g expected %g,%g\\n",name,output.x,output.y,reactive,composition);std::exit(1);}
    };
    constexpr float FULL=.998046875f;
    reset();check("stationary reflection",0,0);
    for(auto& texel:before.value) texel.x+=8.f/1024;check("half precision is not movement",0,0);
    reset();frame.${symbol('reserved')}[1]=V4(1024,0,0,16);check("physical radiance ignores exposure and attachment scale",0,0);
    for(float share:{.3f,.5f,.7f}) for(int number=0;number<64;number++){
        reset();for(int y=0;y<7;y++) for(int x=0;x<7;x++){
            reflected.value[7*y+x]=pattern(x,y,float(number+1),share)?V4(8,4,2,1):V4(.8f,.4f,.2f,1);
            before.value[7*y+x]=pattern(x,y,float(number),share)?V4(8,4,2,4):V4(.8f,.4f,.2f,4);}
        check("the step pattern of the trace is not movement",0,0);
    }
    reset();all(before,V4(0,0,0,4));check("reflected object moves against receiver",.9f,FULL);
    reset();all(reflected,V4(0,0,0,1));bright(2);check("a reflection beside this one stays away",0,0);
    motionHere.x=-3.f/7;check("reflection follows receiver motion",.9f,FULL);
    motionHere.x=0;frame.${symbol('jitter')}.z=3.f/7;check("snapshot reprojection removes jitter",.9f,FULL);
    reset();all(reflected,V4(8,4,2,-2.5f));all(before,V4(4,2,1,4));check("transmitting planar confidence",0,0);
    all(reflected,V4(4,2,1,4.5f));check("opaque planar contact confidence",0,0);
    reset();for(auto& texel:before.value) texel.w=4.04f;check("mild depth rounding stays stationary",0,0);
    reset();for(int y=0;y<7;y++) for(int x=0;x<7;x++) if(x<3) before.value[7*y+x]=V4(0,0,0,10);
    check("light of another receiver does not count",0,0);
    footprint=8.f;check("silhouette slope cannot leak across depths",0,0);
    reset();all(before,V4(0,0,0,10));check("a receiver that was hidden is left to the depth test",0,0);
    reset();motionHere.x=1;check("a receiver from outside is left to the depth test",0,0);
    reset();all(reflected,V4(0));all(before,V4(0));all(motion,V4(0));check("empty sky has no reflection mask",0,0);
    reset();all(reflected,V4(0));all(before,V4(0,0,0,4));check("matte surface stays quiet",0,0);
    reset();all(reflected,V4(1e-4f,0,0,1));all(before,V4(1.5e-4f,0,0,4));check("sub-visible dark noise stays quiet",0,0);
    reset();frame.${symbol('reserved')}[1].x=100.f;all(reflected,V4(.002f,.002f,.002f,1));all(before,V4(0,0,0,4));
    check("dim reflection reacts in a dark exposed view",.9f,FULL);
    reset();all(reflected,V4(0));check("a lost reflection changes its receiver",.9f,FULL);
    return 0;
}
`);
  const binary=join(folder,`${stem}-host${process.platform==='win32'?'.exe':''}`);
  run(cxx,['-std=c++17','-O1',host,'-o',binary]);
  return spawnSync(binary,[],{encoding:'utf8',timeout:10000});
}
test('actual mask follows receiver-relative reflected change, depth, exposure and empty inputs',{skip:cpuSkip,timeout:210000},()=>{
  const good=probe('good');assert.ifError(good.error);assert.equal(good.status,0,good.stdout+good.stderr);
  const noMotion=probe('no-motion');assert.ifError(noMotion.error);assert.equal(noMotion.status,1);
  assert.match(noMotion.stderr,/reflection follows receiver motion/);
  const texel=probe('one-texel');assert.ifError(texel.error);assert.equal(texel.status,1);
  assert.match(texel.stderr,/the step pattern of the trace is not movement/);
});

test('webgpu reflection views own all rebound handles and track profile and glass edits',()=>{
  const reflect=read('engine/device/webgpu/reflections.hpp');
  const transport=read('engine/device/webgpu/transport.cpp');
  const shared=read('engine/device/transport.cpp');
  assert.doesNotMatch(reflect,/BindGroupEntry\s*,\s*12|traceInputs/, 'no raw non-owning BindGroupEntry handles stored across frames');
  // The trace is bound to the pictures that are lent for this frame. New ones fill its tables again.
  assert.match(reflect,/void history\(const wgpu::TextureView& upscaled\) \{\s*trace\.release\(\);\s*upscaleHistory = upscaled;/);
  assert.match(transport,/fsr \? upPart->resultView\(\) : past\.texture \? past\.view : noReflection\.view/);
  assert.match(transport,/const auto& past = images\.history\[1 - images\.write\];/);
  assert.match(transport,/wgpu::Texture inputColor, inputReflection;/);
  assert.match(transport,/view\.inputReflection\.Get\(\) != images\.reflected\(\)\.Get\(\)/);
  assert.match(transport,/images\.history = std::move\(pending\.history\);\s*if \(images\.reflect\) \{\s*images\.reflect->history\(\{\}\);/);
  assert.match(transport,/images\.colour->travel = \{\}; images\.colour->glassSeen = \{\};/);
  assert.match(transport,/upscaleHistory\.Get\(\) != view\.part->resultView\(\)\.Get\(\)\) \{\s*images\.reflect->history\(view\.part->resultView\(\)\);/);
  assert.match(transport,/temporalMirror = mirrorFrame && plan\.history;/);
  assert.match(read('engine/device/effect-plan.cpp'),/history = q\.temporalScale != TemporalScale::off \|\| \(q\.photometric && q\.upscale\.has_value\(\)\);/);
  assert.match(shared,/input\.compositeSnapshot = [^;]*\|\| activeViews\.screenReflections \|\| upscaleClouds;/);
  assert.match(shared,/input\.spatialNeedsDepth = [^;]*activeViews\.screenReflections/);
  assert.match(shared,/packet\.upscalePrepared && packet\.upscale\.active == UpscaleActive::fsr31 &&[\s\S]*scene\.x <= mirrorCap\.x && scene\.y <= mirrorCap\.y/);
});
