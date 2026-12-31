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

#pragma once

// Private CPU/shader contract for the FSR 3.1.6 FP32 port. No vendor API types.
// AMD SDK 2.4.0, 7539ae8b: fsr3/internal/ffx_fsr3upscaler_private.h:48–84.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace engine::gpu::upscaling::fsr31 {

inline constexpr std::string_view version="3.1.6"; // Reported to the game.
// AMD internal/ffx_fsr3upscaler.cpp:1059–1065, not a zero clear.
inline constexpr std::array<float,4> resetFrameInfo{-1,1,0,0};

// Exactly mirrored by fsr31-interface.slang. Units: pixels, UV motion, seconds;
// deviceToViewDepth reconstructs engine world units, viewSpaceToMeters converts
// those to metres for AMD's internal thresholds. Input colour already has
// current pre-exposure applied. Exposure is a
// separate 1x1 input (normally 1); deltaPreExposure=currentGain/previousGain.
struct alignas(16) Constants {
    std::array<std::int32_t,2> renderSize{},previousRenderSize{};
    std::array<std::int32_t,2> upscaleSize{},previousUpscaleSize{};
    std::array<std::int32_t,2> maxRenderSize{},maxUpscaleSize{};
    std::array<float,4> deviceToViewDepth{};
    std::array<float,2> jitter{},previousJitter{};
    std::array<float,2> motionVectorScale{1,1},downscaleFactor{};
    std::array<float,2> motionVectorJitterCancellation{};
    float tanHalfFov{},jitterPhaseCount{8}; // Horizontal half-FOV tangent (AMD cpp:957-960).
    float deltaTime{},deltaPreExposure{1},viewSpaceToMeters{1},frameIndex{};
    float velocityFactor{1},reactivenessScale{1},shadingChangeScale{1},accumulationAddedPerFrame{1.0f/3};
    float minDisocclusionAccumulation{-1.0f/3};
    std::uint32_t invertedDepth{},reset{},padding0{};
    std::array<std::int32_t,2> sceneAttachmentSize{},padding1{};
    std::array<float,4> startInfo{}; // padding2 in the shader. After a reset a copy takes the first frameInfo from here.
};
static_assert(sizeof(Constants)==192 && offsetof(Constants,sceneAttachmentSize)==160);

struct alignas(16) ReductionConstants {
    std::uint32_t mipCount{},numWorkGroups{};
    std::array<std::uint32_t,2> workGroupOffset{},renderSize{},padding{};
};
static_assert(sizeof(ReductionConstants)==32);

// Physical allocations, with logical previous/new aliases used by bindings.
// Previous/new pairs commit parity only after successful queue submission.
// FarthestDepth and instability alias one texture in non-overlapping passes.
// ShadingMip0/1/2 are views of ONE three-level texture; shadingPyramid samples
// that whole chain. Result may be supplied by the caller. Color/motion/depth/
// masks/exposure are borrowed inputs; only optional default exposure is owned.
enum class Resource : std::uint8_t {
    color, motion, depth, masks, exposure,
    previousAccumulation, newAccumulation, previousLuma, currentLuma,
    farthestDepth, instability, shadingChange, locks, previousColorHistory,
    newColorHistory, shadingPyramid, shadingMip0, shadingMip1, shadingMip2,
    lumaSummary, farthestDepthMip1, previousLumaHistory, newLumaHistory,
    dilatedReactive, dilatedDepth, dilatedMotion, reconstructedDepth, frameInfo,
    result
};
enum class Format : std::uint8_t {
    r8Unorm,rg8Unorm,rgba8Unorm,r16Float,rg16Float,rgba16Float,r32Float,depth32Float,
    u32,float4
};
enum class ExtentKind : std::uint8_t {render,output,half,quarter,eighth,sixtyFourth,one,lockWords,renderWords};
struct ResourceInfo {Resource resource; std::string_view name; Format narrow,wide; ExtentKind extent; unsigned copies;};
inline constexpr ResourceInfo resourceInfos[]{
    {Resource::previousAccumulation,"FSR accumulation",Format::r8Unorm,Format::rgba8Unorm,ExtentKind::render,2},
    {Resource::previousLuma,"FSR luma",Format::r16Float,Format::rgba16Float,ExtentKind::render,2},
    {Resource::farthestDepth,"FSR farthest-depth/instability",Format::r16Float,Format::rgba16Float,ExtentKind::render,1},
    {Resource::shadingChange,"FSR shading-change",Format::r8Unorm,Format::rgba8Unorm,ExtentKind::half,1},
    {Resource::locks,"FSR locks",Format::u32,Format::u32,ExtentKind::lockWords,1},
    {Resource::previousColorHistory,"FSR color-history",Format::rgba16Float,Format::rgba16Float,ExtentKind::output,2},
    {Resource::shadingMip0,"FSR shading-pyramid-0",Format::rg16Float,Format::rgba16Float,ExtentKind::half,1},
    {Resource::shadingMip1,"FSR shading-pyramid-1",Format::rg16Float,Format::rgba16Float,ExtentKind::quarter,1},
    {Resource::shadingMip2,"FSR shading-pyramid-2",Format::rg16Float,Format::rgba16Float,ExtentKind::eighth,1},
    {Resource::lumaSummary,"FSR luma-summary",Format::rg16Float,Format::rgba16Float,ExtentKind::sixtyFourth,1},
    {Resource::farthestDepthMip1,"FSR farthest-depth-mip1",Format::r16Float,Format::rgba16Float,ExtentKind::half,1},
    {Resource::previousLumaHistory,"FSR luma-history",Format::rgba16Float,Format::rgba16Float,ExtentKind::render,2},
    {Resource::dilatedReactive,"FSR dilated-reactive",Format::rgba8Unorm,Format::rgba8Unorm,ExtentKind::render,1},
    {Resource::dilatedDepth,"FSR dilated-depth",Format::r32Float,Format::r32Float,ExtentKind::render,1},
    {Resource::dilatedMotion,"FSR dilated-motion",Format::rg16Float,Format::rgba16Float,ExtentKind::render,1},
    {Resource::reconstructedDepth,"FSR reconstructed-depth",Format::u32,Format::u32,ExtentKind::renderWords,1},
    {Resource::frameInfo,"FSR frame-info",Format::float4,Format::float4,ExtentKind::one,1},
    {Resource::result,"FSR result",Format::rgba16Float,Format::rgba16Float,ExtentKind::output,1}
};

enum class BindingKind : std::uint8_t {sampled,storageTexture,readBuffer,writeBuffer,atomicBuffer};
// `number` is that of Vulkan and a browser, where all bindings are in one group. `place` and `space` are the register on Direct3D 12.
struct Binding { Resource resource; unsigned number,place,space; BindingKind kind; bool filterable{}; };
constexpr Binding t(Resource r,unsigned n,bool filtered=true){return {r,3+n,n,1,BindingKind::sampled,filtered};}
constexpr Binding u(Resource r,unsigned n){return {r,12+n,n,2,BindingKind::storageTexture};}
constexpr Binding b(Resource r,unsigned n,BindingKind kind){return {r,12+n,n,2,kind};}
using enum Resource;
using enum BindingKind;
inline constexpr Binding clearBindings[]{b(reconstructedDepth,0,atomicBuffer),b(locks,1,atomicBuffer)};
inline constexpr Binding prepareInputsBindings[]{t(color,0,false),t(motion,1,false),t(depth,2,false),u(dilatedMotion,0),u(dilatedDepth,1),u(farthestDepth,2),u(currentLuma,3),b(reconstructedDepth,4,atomicBuffer)};
inline constexpr Binding lumaTileBindings[]{t(currentLuma,0,false),t(farthestDepth,1,false),u(farthestDepthMip1,0),u(lumaSummary,1),b(frameInfo,2,writeBuffer)};
inline constexpr Binding lumaGlobalBindings[]{t(lumaSummary,0,false),b(frameInfo,0,writeBuffer)};
inline constexpr Binding shadingPyramidBindings[]{t(currentLuma,0,false),t(previousLuma,1,false),t(dilatedMotion,2,false),t(exposure,3,false),u(shadingMip0,0),u(shadingMip1,1),u(shadingMip2,2)};
inline constexpr Binding shadingChangeBindings[]{t(shadingPyramid,0),u(shadingChange,0)};
inline constexpr Binding prepareReactivityBindings[]{t(dilatedMotion,0),t(dilatedDepth,1,false),t(masks,2),t(previousAccumulation,3),t(shadingChange,4),t(currentLuma,5),t(exposure,6,false),u(dilatedReactive,0),u(newAccumulation,1),b(reconstructedDepth,2,readBuffer),b(locks,3,atomicBuffer)};
inline constexpr Binding lumaInstabilityBindings[]{t(exposure,0,false),t(dilatedReactive,1),t(dilatedMotion,2),t(previousLumaHistory,3),t(farthestDepthMip1,4),t(currentLuma,5),u(newLumaHistory,0),u(instability,1)};
inline constexpr Binding accumulateBindings[]{t(exposure,0,false),t(dilatedReactive,1),t(dilatedMotion,2),t(previousColorHistory,3),t(farthestDepthMip1,4),t(instability,6),t(color,7),t(depth,8,false),u(newColorHistory,0),u(result,1),b(locks,2,readBuffer)};

enum class Pass : std::uint8_t {clear,prepareInputs,lumaTile,lumaGlobal,shadingPyramid,shadingChange,prepareReactivity,lumaInstability,accumulate};
struct PassInfo {
    Pass pass;
    std::string_view shaderStem; // Append -narrow/-wide.wgsl; source is stem.slang.
    std::span<const Binding> bindings;
    std::array<unsigned,3> workgroup;
    bool linearSampler,reductionConstants;
};
// Number 0 is Constants, 1 the filtering/clamp sampler only if used and
// 2 ReductionConstants only when marked. Every entry point is main.
inline constexpr PassInfo passes[]{
    {Pass::clear,"fsr31-clear",clearBindings,{256,1,1},false,false},
    {Pass::prepareInputs,"fsr31-prepare-inputs",prepareInputsBindings,{8,8,1},false,false},
    {Pass::lumaTile,"fsr31-luma-tile",lumaTileBindings,{256,1,1},false,true},
    {Pass::lumaGlobal,"fsr31-luma-global",lumaGlobalBindings,{256,1,1},false,true},
    {Pass::shadingPyramid,"fsr31-shading-pyramid",shadingPyramidBindings,{256,1,1},false,true},
    {Pass::shadingChange,"fsr31-shading-change",shadingChangeBindings,{8,8,1},true,false},
    {Pass::prepareReactivity,"fsr31-prepare-reactivity",prepareReactivityBindings,{8,8,1},true,false},
    {Pass::lumaInstability,"fsr31-luma-instability",lumaInstabilityBindings,{8,8,1},true,false},
    {Pass::accumulate,"fsr31-accumulate",accumulateBindings,{8,8,1},true,false}
};
inline constexpr const PassInfo& info(Pass pass){return passes[static_cast<unsigned>(pass)];}

} // namespace engine::gpu::upscaling::fsr31
