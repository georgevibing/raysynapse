// Opaque scene colour for transmission (Quality::lobes). psCopy writes level 0 from the HDR
// target with the clear colour where nothing was drawn, exactly as the resolve composites it,
// and the view depth from the motion target in alpha (0 where nothing was drawn, the nearest
// sample at 4x). Further levels average it and are read for colour only.
// Compile with MULTISAMPLED to average the samples of a 4x target. psMip box-filters each
// further level, so that a share of the picture is the same place in all of them. One fullscreen
// triangle per level. Reads stay inside the valid rectangle.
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
    float nearest=0;
    for(uint k=0;k<samples;++k) {
        float4 c=source.Load(p,int(k));
        float depth=motion.Load(p,int(k)).w;
        if(depth==0) c.rgb+=storedClear()*(1-c.a);
        else nearest=nearest==0 ? depth : min(nearest,depth);
        sum+=c.rgb;
    }
    return float4(sum/float(samples),nearest);
#else
    float4 c=source.Load(int3(p,0));
    float depth=motion.Load(int3(p,0)).w;
    if(depth==0) c.rgb+=storedClear()*(1-c.a);
    return float4(c.rgb,depth);
#endif
}

// Keep the motion of the same opaque sample as psCopy's depth. While
// drawing glass the current resolve output is free to hold this copy.
float4 psMotion(float4 position : SV_Position) : SV_Target0 {
    int2 p=int2(position.xy);
#ifdef MULTISAMPLED
    uint width,height,samples;
    motion.GetDimensions(width,height,samples);
    float4 nearest=0;
    for(uint k=0;k<samples;++k) {
        float4 v=motion.Load(p,int(k));
        if(v.w>0 && (nearest.w==0 || v.w<nearest.w)) nearest=v;
    }
    return nearest;
#else
    return motion.Load(int3(p,0));
#endif
}
struct OpaqueCopy {
    float4 colour : SV_Target0;
    float4 velocity : SV_Target1;
};
OpaqueCopy psCopyMotion(float4 position : SV_Position) {
    OpaqueCopy result;
    result.colour=psCopy(position);
    result.velocity=psMotion(position);
    return result;
}

#ifndef MULTISAMPLED
float4 psMip(float4 position : SV_Position) : SV_Target0 {
    uint2 p=uint2(position.xy), limit=sourceLimit();
    uint width,height;
    source.GetDimensions(width,height); // Of the whole level, also where the view fills only a part of it.
    uint2 size=uint2(width,height);
    bool2 odd=(size&1)!=0;
    float4 sum=0;
    // Half of an odd size is rounded down, so a texel covers two of the source and its part of the one left over.
    // With two alone, everything would move towards the end of the picture, further with each such level.
    [branch] if(any(odd)) {
        float2 whole=float2(size), rest=float2(size>>1), at=float2(p);
        float2 weight[3]={select(odd,(rest-at)/whole,.5),select(odd,rest/whole,.5),(at+1)/whole};
        uint2 taps=select(odd,uint2(3),uint2(2));
        [loop] for(uint y=0;y<taps.y;++y)
            [loop] for(uint x=0;x<taps.x;++x)
                sum+=weight[x].x*weight[y].y*source.Load(int3(min(p*2+uint2(x,y),limit),0));
        return sum;
    }
    [unroll] for(uint k=0;k<4;++k)
        sum+=source.Load(int3(min(p*2+uint2(k&1,k>>1),limit),0));
    return sum*.25;
}
#endif
