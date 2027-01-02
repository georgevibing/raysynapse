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

// Private mirror of device/upscaling/fsr31.hpp. FP32, HDR, low-resolution UV
// motion, no jitter in motion, no LUT, no waves and no RCAS.
#ifndef RAYSYNAPSE_FSR31_INTERFACE
#define RAYSYNAPSE_FSR31_INTERFACE
#define FFX_GPU 1
#define FFX_HLSL 1
#define FFX_HALF 0
#define FFX_SPD_NO_WAVE_OPERATIONS 1
#define FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT 1
#define FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS 1
#define FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS 0
#define FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING 0
#define FFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE 2
#define FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE 0
#define FFX_STATIC static
#define FFX_UNROLL [unroll]
#define FFX_GROUPSHARED groupshared
#define FFX_GROUP_MEMORY_BARRIER GroupMemoryBarrierWithGroupSync()
#define FFX_PARAMETER_IN in
#define FFX_PARAMETER_OUT out
#define FFX_PARAMETER_INOUT inout
#define FFX_FALSE false
#define FFX_EQUAL(a,b) ((a)==(b))
#define FFX_NOT_EQUAL(a,b) ((a)!=(b))
#define FFX_LESS_THAN(a,b) ((a)<(b))
#define FFX_BROADCAST_FLOAT32X2(a) float2(a,a)
#define FfxFloat32 float
#define FfxFloat32x2 float2
#define FfxFloat32x3 float3
#define FfxFloat32x4 float4
#define FfxInt32 int
#define FfxInt32x2 int2
#define FfxInt32x3 int3
#define FfxInt32x4 int4
#define FfxUInt32 uint
#define FfxUInt32x2 uint2
#define FfxUInt32x3 uint3
#define FfxUInt32x4 uint4
#define FfxBoolean bool
#define FfxTexCoordI2 int2
#define FFX_MIN16_F float
#define FFX_MIN16_F2 float2
#define FFX_MIN16_F3 float3
#define FFX_MIN16_F4 float4
#define FFX_MIN16_I int
#define FFX_MIN16_I2 int2
#define ffxMin min
#define ffxMax max
#define ffxLerp lerp
#define ffxSaturate saturate
#define ffxPow pow
#define ffxFract frac

struct Fsr31Constants {
    int2 renderSize; int2 previousRenderSize;
    int2 upscaleSize; int2 previousUpscaleSize;
    int2 maxRenderSize; int2 maxUpscaleSize;
    float4 deviceToViewDepth;
    float2 jitter; float2 previousJitter;
    float2 motionVectorScale; float2 downscaleFactor;
    float2 motionVectorJitterCancellation; float tanHalfFov; float jitterPhaseCount;
    float deltaTime; float deltaPreExposure; float viewSpaceToMeters; float frameIndex;
    float velocityFactor; float reactivenessScale; float shadingChangeScale; float accumulationAddedPerFrame;
    float minDisocclusionAccumulation; uint invertedDepth; uint reset; uint padding0;
    int2 sceneAttachmentSize; int2 padding1;
    float4 padding2;
};
[[vk::binding(0,0)]] ConstantBuffer<Fsr31Constants> fsr : register(b0,space0);
#ifdef FSR31_LINEAR_SAMPLER
[[vk::binding(1,0)]] SamplerState s_LinearClamp : register(s0,space0);
#endif
#ifdef FSR31_REDUCTION
struct Fsr31ReductionConstants {
    uint mipCount; uint numWorkGroups; uint2 workGroupOffset;
    uint2 renderSize; uint2 padding;
};
[[vk::binding(2,0)]] ConstantBuffer<Fsr31ReductionConstants> reduction : register(b1,space0);
uint MipCount(){return reduction.mipCount;}
uint NumWorkGroups(){return reduction.numWorkGroups;}
uint2 WorkGroupOffset(){return reduction.workGroupOffset;}
#endif

int2 RenderSize(){return fsr.renderSize;}
int2 PreviousFrameRenderSize(){return fsr.previousRenderSize;}
int2 UpscaleSize(){return fsr.upscaleSize;}
int2 PreviousFrameUpscaleSize(){return fsr.previousUpscaleSize;}
int2 MaxRenderSize(){return fsr.maxRenderSize;}
int2 MaxUpscaleSize(){return fsr.maxUpscaleSize;}
float4 DeviceToViewSpaceTransformFactors(){return fsr.deviceToViewDepth;}
float2 Jitter(){return fsr.jitter;}
float2 PreviousFrameJitter(){return fsr.previousJitter;}
float2 MotionVectorScale(){return fsr.motionVectorScale;}
float2 DownscaleFactor(){return fsr.downscaleFactor;}
float2 MotionVectorJitterCancellation(){return fsr.motionVectorJitterCancellation;}
float TanHalfFoV(){return fsr.tanHalfFov;}
float JitterSequenceLength(){return fsr.jitterPhaseCount;}
float DeltaTime(){return fsr.deltaTime;}
float DeltaPreExposure(){return fsr.deltaPreExposure;}
float ViewSpaceToMetersFactor(){return fsr.viewSpaceToMeters;}
float FrameIndex(){return fsr.frameIndex;}
float VelocityFactor(){return fsr.velocityFactor;}
float AccumulationAddedPerFrame(){return fsr.accumulationAddedPerFrame;}
float MinDisocclusionAccumulation(){return fsr.minDisocclusionAccumulation;}
bool InvertedDepth(){return fsr.invertedDepth!=0;}
bool InRender(int2 p){return all(p>=0)&&all(p<RenderSize());}
bool InOutput(int2 p){return all(p>=0)&&all(p<UpscaleSize());}
int2 MipExtent(uint divisor){return max(int2(1,1),RenderSize()/int(divisor));}

// AMD api/internal/gpu/ffx_core_gpu_common.h:2733 and core_hlsl.h:431–446.
// Bit addressing is retained; there is no subgroup operation here.
uint2 ffxRemapForWaveReduction(uint a) {
    return uint2((((a>>2)&7)&~1u)|(a&1),(((a>>3)&7)&~3u)|((a>>1)&3));
}

// Widen only the unsupported storage formats. All useful lanes still round at
// the same 16-bit float / 8-bit UNORM store as AMD callbacks_hlsl.h:530–687.
#ifdef FSR31_WIDE
#define FSR31_SCALAR float4
#define FSR31_PAIR float4
#define FSR31_R16_FORMAT "rgba16f"
#define FSR31_RG16_FORMAT "rgba16f"
#define FSR31_R8_FORMAT "rgba8"
#define FSR31_SCALAR_VALUE(v) float4(v,0,0,0)
#define FSR31_PAIR_VALUE(v) float4(v,0,0)
#else
#define FSR31_SCALAR float
#define FSR31_PAIR float2
#define FSR31_R16_FORMAT "r16f"
#define FSR31_RG16_FORMAT "rg16f"
#define FSR31_R8_FORMAT "r8"
#define FSR31_SCALAR_VALUE(v) (v)
#define FSR31_PAIR_VALUE(v) (v)
#endif
#endif
