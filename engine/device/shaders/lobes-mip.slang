// Opaque scene colour for transmission (Quality::lobes). psCopy writes level 0 from the HDR
// target with the clear colour where nothing was drawn, exactly as the resolve composites it.
// Compile with MULTISAMPLED to average the samples of a 4x target. psMip box-filters each
// further level. One fullscreen triangle per level. Reads stay inside the valid rectangle.
#include "types.slang"
#include "constants.slang"
#ifdef WEB
#ifdef MULTISAMPLED
[[vk::binding(1,0)]] Texture2DMS<float4> source;
[[vk::binding(3,0)]] Texture2DMS<float4> motion;
#else
[[vk::binding(1,0)]] Texture2D<float4> source;
[[vk::binding(3,0)]] Texture2D<float4> motion;
#endif
struct Level { uint4 value; }; // x: last valid texel of the source, 16 bits each.
[[vk::binding(2,0)]] ConstantBuffer<Level> level;
uint2 sourceLimit() { return uint2(level.value.x&0xffffu,level.value.x>>16); }
#else
// The mesh signature: the frame, the material table and the per-draw root constant.
#ifdef MULTISAMPLED
Texture2DMS<float4> source : register(t1);
Texture2DMS<float4> motion : register(t2);
#else
Texture2D<float4> source : register(t1);
Texture2D<float4> motion : register(t2);
#endif
struct Level { uint value; };
ConstantBuffer<Level> level : register(b1);
uint2 sourceLimit() { return uint2(level.value&0xffffu,level.value>>16); }
#endif

float4 vsMip(uint id : SV_VertexID) : SV_Position {
    float2 uv=float2((id<<1)&2,id&2);
    return float4(uv*float2(2,-2)+float2(-1,1),0,1);
}

// The HDR target stores photometric scene units times frame.reserved[1].w (see sceneUnits in
// resolve.slang). Keep the copy in stored units, so the transmitted term adds to it directly.
float3 storedClear() { return frame.clear.rgb*frame.reserved[1].w; }

float4 psCopy(float4 position : SV_Position) : SV_Target0 {
    int2 p=int2(position.xy);
#ifdef MULTISAMPLED
    uint width,height,samples;
    source.GetDimensions(width,height,samples);
    float3 sum=0;
    for(uint k=0;k<samples;++k) {
        float4 c=source.Load(p,int(k));
        if(motion.Load(p,int(k)).w==0) c.rgb+=storedClear()*(1-c.a);
        sum+=c.rgb;
    }
    return float4(sum/float(samples),1);
#else
    float4 c=source.Load(int3(p,0));
    if(motion.Load(int3(p,0)).w==0) c.rgb+=storedClear()*(1-c.a);
    return float4(c.rgb,1);
#endif
}

#ifndef MULTISAMPLED
float4 psMip(float4 position : SV_Position) : SV_Target0 {
    uint2 p=uint2(position.xy), limit=sourceLimit();
    float4 sum=0;
    [unroll] for(uint k=0;k<4;++k)
        sum+=source.Load(int3(min(p*2+uint2(k&1,k>>1),limit),0));
    return sum*.25;
}
#endif
