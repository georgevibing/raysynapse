// This file is part of the FidelityFX SDK.
//
// Copyright (C) 2026 Advanced Micro Devices, Inc.
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

// Resource callbacks replacing AMD callbacks_hlsl.h:343–1009.
// Live bindings are fixed by fsr31.hpp; texture loads outside the logical view
// return zero, as D3D texture loads do. No sampler touches R32/depth inputs.
#define FSR31_JOIN_(a,b) a##b
#define FSR31_JOIN(a,b) FSR31_JOIN_(a,b)
#define FSR31_SRV(n) : register(FSR31_JOIN(t,n),space1)
#define FSR31_UAV(n) : register(FSR31_JOIN(u,n),space2)
#define FSR31_BUFFER_SRV(n) : register(FSR31_JOIN(t,n),space2)
// On Vulkan and in a browser all of them are in one group: textures from 3 on, stores and buffers from 12 on.
#define FSR31_TEXTURE(n) [[vk::binding(n+3,0)]]
#define FSR31_STORE(n) [[vk::binding(n+12,0)]]
#define FSR31_STORE_0 12
#define FSR31_STORE_1 13
#define FSR31_STORE_2 14
#define FSR31_STORE_3 15

// Slang 2026.24's WGSL emitter substitutes rgba32float for r8/r16f/rg16f
// (E31105). Its documented target intrinsics preserve these tier1 formats
// without changing stores or patching generated code. Keep the binding token
// shared with fsr31.hpp; the generated-WGSL contract test checks every format.
// Local tool docs: user-guide/a1-04-interop.md, "Injecting Preludes".
#if defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN) && !defined(FSR31_WIDE)
#define FSR31_WGSL_TEXT_(...) #__VA_ARGS__
#define FSR31_WGSL_TEXT(...) FSR31_WGSL_TEXT_(__VA_ARGS__)
#define FSR31_DECLARE_NARROW(Name,Binding,Format,Type,Value,Decl) \
void Name##Store(int2 p,Type v) { \
    __requirePrelude(FSR31_WGSL_TEXT(@group(0) @binding(FSR31_JOIN(FSR31_STORE_,Binding)) Decl : texture_storage_2d<Format, write>;)); \
    __intrinsic_asm FSR31_WGSL_TEXT(textureStore(Name, $0, Value)); \
}
#define FSR31_DECLARE_R16(Name,Binding,Decl) FSR31_DECLARE_NARROW(Name,Binding,r16float,float,(vec4<f32>($1,0.0,0.0,0.0)),Decl)
#define FSR31_DECLARE_RG16(Name,Binding,Decl) FSR31_DECLARE_NARROW(Name,Binding,rg16float,float2,(vec4<f32>($1,0.0,0.0)),Decl)
#define FSR31_DECLARE_R8(Name,Binding,Decl) FSR31_DECLARE_NARROW(Name,Binding,r8unorm,float,(vec4<f32>($1,0.0,0.0,0.0)),Decl)
#else
#define FSR31_DECLARE_STORAGE(Name,Binding,Format,Type) \
FSR31_STORE(Binding) [format(Format)] WTexture2D<Type> Name FSR31_UAV(Binding); \
void Name##Store(int2 p,Type v){Name.Store(p,v);}
#define FSR31_DECLARE_R16(Name,Binding,Decl) FSR31_DECLARE_STORAGE(Name,Binding,FSR31_R16_FORMAT,FSR31_SCALAR)
#define FSR31_DECLARE_RG16(Name,Binding,Decl) FSR31_DECLARE_STORAGE(Name,Binding,FSR31_RG16_FORMAT,FSR31_PAIR)
#define FSR31_DECLARE_R8(Name,Binding,Decl) FSR31_DECLARE_STORAGE(Name,Binding,FSR31_R8_FORMAT,FSR31_SCALAR)
#endif


#ifdef FSR31_TEX_COLOR
FSR31_TEXTURE(FSR31_TEX_COLOR) Texture2D<float4> inputColor FSR31_SRV(FSR31_TEX_COLOR);
float3 LoadInputColor(int2 p){return all(p>=0)&&all(p<RenderSize()) ? inputColor.Load(int3(p,0)).rgb : float3(0);}
#ifdef FSR31_LINEAR_SAMPLER
float3 SampleInputColor(float2 uv){return inputColor.SampleLevel(s_LinearClamp,uv,0).rgb;}
#endif
#endif

#ifdef FSR31_TEX_MOTION
FSR31_TEXTURE(FSR31_TEX_MOTION) Texture2D<float4> inputMotion FSR31_SRV(FSR31_TEX_MOTION);
float2 LoadInputMotionVector(int2 p){return all(p>=0)&&all(p<RenderSize()) ? inputMotion.Load(int3(p,0)).xy * MotionVectorScale() : float2(0);}
#endif

#ifdef FSR31_TEX_DEPTH
FSR31_TEXTURE(FSR31_TEX_DEPTH) Texture2D<float> inputDepth FSR31_SRV(FSR31_TEX_DEPTH);
float LoadInputDepth(int2 p){return all(p>=0)&&all(p<RenderSize()) ? inputDepth.Load(int3(p,0)) : float(0);}
#endif

#ifdef FSR31_TEX_CURRENT_LUMA
FSR31_TEXTURE(FSR31_TEX_CURRENT_LUMA) Texture2D<float4> currentLuma FSR31_SRV(FSR31_TEX_CURRENT_LUMA);
float LoadCurrentLuma(int2 p){return all(p>=0)&&all(p<RenderSize()) ? currentLuma.Load(int3(p,0)).x : float(0);}
#ifdef FSR31_LINEAR_SAMPLER
float SampleCurrentLuma(float2 uv){return currentLuma.SampleLevel(s_LinearClamp,uv,0).x;}
#endif
#endif

#ifdef FSR31_TEX_PREVIOUS_LUMA
FSR31_TEXTURE(FSR31_TEX_PREVIOUS_LUMA) Texture2D<float4> previousLuma FSR31_SRV(FSR31_TEX_PREVIOUS_LUMA);
float LoadPreviousLuma(int2 p){return all(p>=0)&&all(p<PreviousFrameRenderSize()) ? previousLuma.Load(int3(p,0)).x : float(0);}
#ifdef FSR31_LINEAR_SAMPLER
float SamplePreviousLuma(float2 uv){return previousLuma.SampleLevel(s_LinearClamp,uv,0).x;}
#endif
#endif

#ifdef FSR31_TEX_FARTHEST_DEPTH
FSR31_TEXTURE(FSR31_TEX_FARTHEST_DEPTH) Texture2D<float4> farthestDepth FSR31_SRV(FSR31_TEX_FARTHEST_DEPTH);
float LoadFarthestDepth(int2 p){return all(p>=0)&&all(p<RenderSize()) ? farthestDepth.Load(int3(p,0)).x : float(0);}
#ifdef FSR31_LINEAR_SAMPLER
float SampleFarthestDepth(float2 uv){return farthestDepth.SampleLevel(s_LinearClamp,uv,0).x;}
#endif
int2 GetFarthestDepthResourceDimensions(){return RenderSize();}
#endif

#ifdef FSR31_TEX_FARTHEST_MIP1
FSR31_TEXTURE(FSR31_TEX_FARTHEST_MIP1) Texture2D<float4> farthestMip1 FSR31_SRV(FSR31_TEX_FARTHEST_MIP1);
float LoadFarthestDepthMip1(int2 p){return all(p>=0)&&all(p<MipExtent(2)) ? farthestMip1.Load(int3(p,0)).x : float(0);}
#ifdef FSR31_LINEAR_SAMPLER
float SampleFarthestDepthMip1(float2 uv){return farthestMip1.SampleLevel(s_LinearClamp,uv,0).x;}
#endif
int2 GetFarthestDepthMip1ResourceDimensions(){return MipExtent(2);}
#endif

#ifdef FSR31_TEX_DILATED_MOTION
FSR31_TEXTURE(FSR31_TEX_DILATED_MOTION) Texture2D<float4> dilatedMotion FSR31_SRV(FSR31_TEX_DILATED_MOTION);
float2 LoadDilatedMotionVector(int2 p){return all(p>=0)&&all(p<RenderSize()) ? dilatedMotion.Load(int3(p,0)).xy : float2(0);}
#ifdef FSR31_LINEAR_SAMPLER
float2 SampleDilatedMotionVector(float2 uv){return dilatedMotion.SampleLevel(s_LinearClamp,uv,0).xy;}
#endif
#endif

#ifdef FSR31_TEX_DILATED_DEPTH
FSR31_TEXTURE(FSR31_TEX_DILATED_DEPTH) Texture2D<float> dilatedDepth FSR31_SRV(FSR31_TEX_DILATED_DEPTH);
float LoadDilatedDepth(int2 p){return all(p>=0)&&all(p<RenderSize()) ? dilatedDepth.Load(int3(p,0)) : float(0);}
#endif

#ifdef FSR31_TEX_ACCUMULATION
FSR31_TEXTURE(FSR31_TEX_ACCUMULATION) Texture2D<float4> accumulation FSR31_SRV(FSR31_TEX_ACCUMULATION);
#ifdef FSR31_LINEAR_SAMPLER
float SampleAccumulation(float2 uv){return accumulation.SampleLevel(s_LinearClamp,uv,0).x;}
#endif
#endif

#ifdef FSR31_TEX_SHADING_CHANGE
FSR31_TEXTURE(FSR31_TEX_SHADING_CHANGE) Texture2D<float4> shadingChange FSR31_SRV(FSR31_TEX_SHADING_CHANGE);
float LoadShadingChange(int2 p){return all(p>=0)&&all(p<MipExtent(2)) ? shadingChange.Load(int3(p,0)).x * fsr.shadingChangeScale : float(0);}
#ifdef FSR31_LINEAR_SAMPLER
float SampleShadingChange(float2 uv){return shadingChange.SampleLevel(s_LinearClamp,uv,0).x * fsr.shadingChangeScale;}
#endif
#endif

#ifdef FSR31_TEX_LUMA_HISTORY
FSR31_TEXTURE(FSR31_TEX_LUMA_HISTORY) Texture2D<float4> lumaHistory FSR31_SRV(FSR31_TEX_LUMA_HISTORY);
float4 LoadLumaHistory(int2 p){return all(p>=0)&&all(p<RenderSize()) ? lumaHistory.Load(int3(p,0)) : float4(0);}
#ifdef FSR31_LINEAR_SAMPLER
float4 SampleLumaHistory(float2 uv){return lumaHistory.SampleLevel(s_LinearClamp,uv,0);}
#endif
#endif

#ifdef FSR31_TEX_COLOR_HISTORY
FSR31_TEXTURE(FSR31_TEX_COLOR_HISTORY) Texture2D<float4> colorHistory FSR31_SRV(FSR31_TEX_COLOR_HISTORY);
float4 LoadHistory(int2 p){return all(p>=0)&&all(p<UpscaleSize()) ? colorHistory.Load(int3(p,0)) : float4(0);}
#ifdef FSR31_LINEAR_SAMPLER
float4 SampleHistory(float2 uv){return colorHistory.SampleLevel(s_LinearClamp,uv,0);}
#endif
#endif

#ifdef FSR31_TEX_INSTABILITY
FSR31_TEXTURE(FSR31_TEX_INSTABILITY) Texture2D<float4> instability FSR31_SRV(FSR31_TEX_INSTABILITY);
#ifdef FSR31_LINEAR_SAMPLER
float SampleLumaInstability(float2 uv){return instability.SampleLevel(s_LinearClamp,uv,0).x;}
#endif
#endif

#ifdef FSR31_TEX_DILATED_REACTIVE
FSR31_TEXTURE(FSR31_TEX_DILATED_REACTIVE) Texture2D<float4> dilatedReactive FSR31_SRV(FSR31_TEX_DILATED_REACTIVE);
#ifdef FSR31_LINEAR_SAMPLER
float4 SampleDilatedReactiveMasks(float2 uv){return dilatedReactive.SampleLevel(s_LinearClamp,uv,0);}
#endif
#endif

#ifdef FSR31_TEX_EXPOSURE
FSR31_TEXTURE(FSR31_TEX_EXPOSURE) Texture2D<float> inputExposure FSR31_SRV(FSR31_TEX_EXPOSURE);
float Exposure(){float e=inputExposure.Load(int3(0,0,0));return e==0.0f?1.0f:e;}
#endif

// AMD callbacks_hlsl.h:370–413: one RG8_UNORM scene-sized image replaces two
// R8 images. R-space integer coordinates remain unchanged. ClampUv receives
// the true D allocation extent, so normalized T&C sampling stays inside R.
#ifdef FSR31_TEX_MASKS
FSR31_TEXTURE(FSR31_TEX_MASKS) Texture2D<float4> inputMasks FSR31_SRV(FSR31_TEX_MASKS);
float LoadReactiveMask(int2 p){return InRender(p)?inputMasks.Load(int3(p,0)).r*fsr.reactivenessScale:0.0f;}
float LoadTransparencyAndCompositionMask(int2 p){return InRender(p)?inputMasks.Load(int3(p,0)).g:0.0f;}
int2 GetReactiveMaskResourceDimensions(){return fsr.sceneAttachmentSize;}
int2 GetTransparencyAndCompositionMaskResourceDimensions(){return fsr.sceneAttachmentSize;}
float SampleReactiveMask(float2 uv){return inputMasks.SampleLevel(s_LinearClamp,uv,0).r*fsr.reactivenessScale;}
float SampleTransparencyAndCompositionMask(float2 uv){return inputMasks.SampleLevel(s_LinearClamp,uv,0).g;}
#endif

#ifdef FSR31_TEX_SHADING_PYRAMID
FSR31_TEXTURE(FSR31_TEX_SHADING_PYRAMID) Texture2D<float4> shadingPyramid FSR31_SRV(FSR31_TEX_SHADING_PYRAMID);
int2 GetSPDMipDimensions(uint level){return MipExtent(2u<<level);}
float2 SampleSPDMipLevel(float2 uv,uint level){return shadingPyramid.SampleLevel(s_LinearClamp,uv,level).xy;}
#endif
#ifdef FSR31_TEX_LUMA_SUMMARY
FSR31_TEXTURE(FSR31_TEX_LUMA_SUMMARY) Texture2D<float4> lumaSummary FSR31_SRV(FSR31_TEX_LUMA_SUMMARY);
// AMD callbacks_hlsl.h:931–955: global SPD reads beyond floor-sized mip5
// return zero. Unlike SpdLoadSourceImage, this must never clamp to the edge.
float2 LoadLumaSummary(int2 p){return all(p>=0)&&all(p<MipExtent(64))?lumaSummary.Load(int3(p,0)).xy:float2(0,0);}
#endif

#ifdef FSR31_OUT_DILATED_MOTION
FSR31_DECLARE_RG16(outDilatedMotion,FSR31_OUT_DILATED_MOTION,var outDilatedMotion)
void StoreDilatedMotionVector(int2 p,float2 v){if(all(p>=0)&&all(p<RenderSize())) outDilatedMotionStore(p,FSR31_PAIR_VALUE(v));}
#endif

#ifdef FSR31_OUT_DILATED_DEPTH
FSR31_STORE(FSR31_OUT_DILATED_DEPTH) [format("r32f")] WTexture2D<float> outDilatedDepth FSR31_UAV(FSR31_OUT_DILATED_DEPTH);
void StoreDilatedDepth(int2 p,float v){if(all(p>=0)&&all(p<RenderSize())) outDilatedDepth.Store(p,v);}
#endif

#ifdef FSR31_OUT_FARTHEST_DEPTH
FSR31_DECLARE_R16(outFarthestDepth,FSR31_OUT_FARTHEST_DEPTH,var outFarthestDepth)
void StoreFarthestDepth(int2 p,float v){if(all(p>=0)&&all(p<RenderSize())) outFarthestDepthStore(p,FSR31_SCALAR_VALUE(v));}
#endif

#ifdef FSR31_OUT_CURRENT_LUMA
FSR31_DECLARE_R16(outCurrentLuma,FSR31_OUT_CURRENT_LUMA,var outCurrentLuma)
void StoreCurrentLuma(int2 p,float v){if(all(p>=0)&&all(p<RenderSize())) outCurrentLumaStore(p,FSR31_SCALAR_VALUE(v));}
#endif

#ifdef FSR31_OUT_FARTHEST_MIP1
FSR31_DECLARE_R16(outFarthestMip1,FSR31_OUT_FARTHEST_MIP1,var outFarthestMip1)
void StoreFarthestDepthMip1(int2 p,float v){if(all(p>=0)&&all(p<MipExtent(2))) outFarthestMip1Store(p,FSR31_SCALAR_VALUE(v));}
#endif

#ifdef FSR31_OUT_ACCUMULATION
FSR31_DECLARE_R8(outAccumulation,FSR31_OUT_ACCUMULATION,var outAccumulation)
void StoreAccumulation(int2 p,float v){if(all(p>=0)&&all(p<RenderSize())) outAccumulationStore(p,FSR31_SCALAR_VALUE(v));}
#endif

#ifdef FSR31_OUT_SHADING_CHANGE
FSR31_DECLARE_R8(outShadingChange,FSR31_OUT_SHADING_CHANGE,var outShadingChange)
void StoreShadingChange(int2 p,float v){if(all(p>=0)&&all(p<MipExtent(2))) outShadingChangeStore(p,FSR31_SCALAR_VALUE(v));}
#endif

#ifdef FSR31_OUT_LUMA_HISTORY
FSR31_STORE(FSR31_OUT_LUMA_HISTORY) [format("rgba16f")] WTexture2D<float4> outLumaHistory FSR31_UAV(FSR31_OUT_LUMA_HISTORY);
void StoreLumaHistory(int2 p,float4 v){if(all(p>=0)&&all(p<RenderSize())) outLumaHistory.Store(p,v);}
#endif

#ifdef FSR31_OUT_COLOR_HISTORY
FSR31_STORE(FSR31_OUT_COLOR_HISTORY) [format("rgba16f")] WTexture2D<float4> outColorHistory FSR31_UAV(FSR31_OUT_COLOR_HISTORY);
void StoreInternalColorAndWeight(int2 p,float4 v){if(all(p>=0)&&all(p<UpscaleSize())) outColorHistory.Store(p,v);}
#endif

#ifdef FSR31_OUT_INSTABILITY
FSR31_DECLARE_R16(outInstability,FSR31_OUT_INSTABILITY,var outInstability)
void StoreLumaInstability(int2 p,float v){if(all(p>=0)&&all(p<RenderSize())) outInstabilityStore(p,FSR31_SCALAR_VALUE(v));}
#endif

#ifdef FSR31_OUT_DILATED_REACTIVE
FSR31_STORE(FSR31_OUT_DILATED_REACTIVE) [format("rgba8")] WTexture2D<float4> outDilatedReactive FSR31_UAV(FSR31_OUT_DILATED_REACTIVE);
void StoreDilatedReactiveMasks(int2 p,float4 v){if(all(p>=0)&&all(p<RenderSize())) outDilatedReactive.Store(p,v);}
#endif

#ifdef FSR31_OUT_RESULT
FSR31_STORE(FSR31_OUT_RESULT) [format("rgba16f")] WTexture2D<float4> outResult FSR31_UAV(FSR31_OUT_RESULT);
// AMD callbacks_hlsl.h:517–519 writes result alpha=1; RaySynapse reuses only
// this otherwise-unused alpha for axial depth in engine world units. The FSR
// internal depth uses ViewSpaceToMetersFactor; the existing thin/reflection
// consumers require the original engine units, so this bridge does not.
// Internal history alpha
// remains AMD lock lifetime. Stable output-grid nearest source, no dilation.
// Jitter is the inverse of common.h:296–301's LR-to-HR position mapping.
void StoreUpscaledOutput(int2 p,float3 color) {
    if(!InOutput(p)) return;
    int2 q=clamp(int2(floor((float2(p)+0.5f)*float2(RenderSize())/float2(UpscaleSize())+Jitter())),int2(0,0),RenderSize()-1);
    float d=LoadInputDepth(q);
    float axialDepth=0.0f;
    if(d!=(InvertedDepth()?0.0f:1.0f)) {
        float z=fsr.deviceToViewDepth.y/(d-fsr.deviceToViewDepth.x);
        axialDepth=isfinite(z)?clamp(z,0.0f,65504.0f):65504.0f;
    }
    outResult.Store(p,float4(color,axialDepth));
}
#endif

// AMD callbacks_hlsl.h:718–725: texture atomics become a linear u32 buffer.
// Positive device-depth float bits preserve ordering. Depth convention selects
// min/max. Each shader usage is separated by an encoder pass/barrier.
#ifdef FSR31_RW_RECONSTRUCTED_DEPTH
FSR31_STORE(FSR31_RW_RECONSTRUCTED_DEPTH) RWStructuredBuffer<Atomic<uint>> reconstructedDepth FSR31_UAV(FSR31_RW_RECONSTRUCTED_DEPTH);
void StoreReconstructedDepth(int2 p,float depth) {
    if(!InRender(p))return;
    uint i=uint(p.y*RenderSize().x+p.x);
    if(InvertedDepth())reconstructedDepth[i].max(asuint(depth));
    else reconstructedDepth[i].min(asuint(depth));
}
#endif
#ifdef FSR31_READ_RECONSTRUCTED_DEPTH
FSR31_STORE(FSR31_READ_RECONSTRUCTED_DEPTH) StructuredBuffer<uint> reconstructedDepthRead FSR31_BUFFER_SRV(FSR31_READ_RECONSTRUCTED_DEPTH);
float LoadReconstructedPrevDepth(int2 p){return InRender(p)?asfloat(reconstructedDepthRead[p.y*RenderSize().x+p.x]):0.0f;}
#endif
#ifdef FSR31_RW_LOCKS
FSR31_STORE(FSR31_RW_LOCKS) RWStructuredBuffer<Atomic<uint>> locks FSR31_UAV(FSR31_RW_LOCKS);
// AMD callbacks_hlsl.h:693–703. Four independent UNORM8 pixels per word.
// HR mapping is injective for supported ratios>=1; words clear before scatter.
void StoreNewLocks(int2 p,float value) {
    if(!InOutput(p))return;
    uint i=uint(p.y*UpscaleSize().x+p.x);
    // D3D11.3 spec 3.2.3.6 FLOAT->UNORM ideal conversion is add .5,
    // then truncate. Avoid WGSL/HLSL round tie differences; hardware UNORM
    // conversion tolerance still belongs in the later per-pass comparison.
    // https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm
    uint byte=uint(saturate(value)*255.0f+0.5f);
    locks[i>>2].or(byte<<(8*(i&3)));
}
#endif
#ifdef FSR31_READ_LOCKS
FSR31_STORE(FSR31_READ_LOCKS) StructuredBuffer<uint> locksRead FSR31_BUFFER_SRV(FSR31_READ_LOCKS);
float LoadRwNewLocks(int2 p){uint i=uint(p.y*UpscaleSize().x+p.x);return float((locksRead[i>>2]>>(8*(i&3)))&255u)/255.0f;}
#endif
#ifdef FSR31_RW_FRAME_INFO
FSR31_STORE(FSR31_RW_FRAME_INFO) RWStructuredBuffer<float4> frameInfo FSR31_UAV(FSR31_RW_FRAME_INFO);
float4 LoadFrameInfo(){return frameInfo[0];}
void StoreFrameInfo(float4 v){frameInfo[0]=v;}
#endif
#ifdef FSR31_READ_FRAME_INFO
#define FSR3UPSCALER_BIND_SRV_FRAME_INFO 1
FSR31_STORE(FSR31_READ_FRAME_INFO) StructuredBuffer<float4> frameInfoRead FSR31_BUFFER_SRV(FSR31_READ_FRAME_INFO);
float4 FrameInfo(){return frameInfoRead[0];}
#endif

#ifdef FSR31_OUT_LUMA_SUMMARY
FSR31_DECLARE_RG16(outLumaSummary,FSR31_OUT_LUMA_SUMMARY,var outLumaSummary)
// AMD luma_pyramid.h:78–83: mip5 is the only half-rounding handoff to global SPD.
void StorePyramid(int2 p,float2 v,uint level){if(level==5&&all(p>=0)&&all(p<MipExtent(64)))outLumaSummaryStore(p,FSR31_PAIR_VALUE(v));}
#endif
#ifdef FSR31_OUT_SHADING_MIP0
FSR31_DECLARE_RG16(outShadingMip0,FSR31_OUT_SHADING_MIP0,var outShadingMip0)
FSR31_DECLARE_RG16(outShadingMip1,FSR31_OUT_SHADING_MIP1,var outShadingMip1)
FSR31_DECLARE_RG16(outShadingMip2,FSR31_OUT_SHADING_MIP2,var outShadingMip2)
// AMD shading_change.h:23–40 reads only these levels. Values used for further
// reduction stay in FP32 LDS; storage half rounding is not fed back.
void StorePyramid(int2 p,float2 v,uint level){
    if(any(p<0)||any(p>=MipExtent(2u<<level)))return;
    if(level==0)outShadingMip0Store(p,FSR31_PAIR_VALUE(v));
    else if(level==1)outShadingMip1Store(p,FSR31_PAIR_VALUE(v));
    else if(level==2)outShadingMip2Store(p,FSR31_PAIR_VALUE(v));
}
#endif
