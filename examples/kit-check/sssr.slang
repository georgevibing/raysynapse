// SPDX-License-Identifier: MIT
// FidelityFX SSSR test-host format adapters. No screen tracing here.
#if defined(CUBE)
Texture2D<float4> atlas : register(t0);
SamplerState bilinear : register(s0);
RWTexture2DArray<float4> outputMap : register(u0);
cbuffer Face : register(b0) {
    uint extent;
    float rough;
};

float3 direction(uint face,float2 uv) {
    float2 p=uv*2.-1.;
    if(face==0) return float3(1,-p.y,-p.x);
    if(face==1) return float3(-1,-p.y,p.x);
    if(face==2) return float3(p.x,1,p.y);
    if(face==3) return float3(p.x,-1,-p.y);
    if(face==4) return float3(p.x,-p.y,1);
    return float3(-p.x,-p.y,-1);
}
float3 tile(uint index,float2 uv,float gutter) {
    float2 t=float2(index%4,index/4)+gutter+uv*(1-2*gutter);
    return atlas.SampleLevel(bilinear,t*float2(.25,1./3),0).rgb;
}
[numthreads(8,8,1)]
void cube(uint3 p:SV_DispatchThreadID) {
    if(any(p.xy>=extent)) return;
    uint w,h;
    atlas.GetDimensions(w,h);
    float3 d=direction(p.z,(float2(p.xy)+.5)/float(extent));
    float2 uv=d.xz/dot(abs(d),float3(1.));
    if(d.y<0.) uv=(1-abs(uv.yx))*float2(uv.x<0?-1:1,uv.y<0?-1:1);
    uv=uv*.5+.5;
    float level=rough*9;
    uint a=min(uint(level),8u);
    float3 rgb=lerp(tile(a,uv,4./w),tile(a+1,uv,4./w),level-a);
    outputMap[p]=float4(rgb,1);
}
#elif defined(APPLY)
Texture2D<float4> radiance : register(t0);
#if COUNT == 4
Texture2DMS<float4,4> weight : register(t1);
float4 apply(float4 position:SV_Position,uint sample:SV_SampleIndex):SV_Target {
    float3 response=weight.Load(int2(position.xy),sample).rgb;
#else
Texture2D<float4> weight : register(t1);
float4 apply(float4 position:SV_Position):SV_Target {
    float3 response=weight.Load(int3(int2(position.xy),0)).rgb;
#endif
    float3 reflected=radiance.Load(int3(int2(position.xy),0)).rgb;
    return float4(any(response>0.) ? response*max(reflected,0.) : float3(0.),0.);
}
#else
#if COUNT == 4
Texture2DMS<float4,4> source : register(t0);
Texture2DMS<float4,4> motion : register(t1);
Texture2DMS<float4,4> material : register(t2);
Texture2DMS<float,4> depth : register(t3);
#define FETCH(tex) tex.Load(p.xy,index)
#else
Texture2D<float4> source : register(t0);
Texture2D<float4> motion : register(t1);
Texture2D<float4> material : register(t2);
Texture2D<float> depth : register(t3);
#define FETCH(tex) tex.Load(int3(p.xy,0))
#endif
RWTexture2D<float4> color : register(u0);
RWTexture2D<float4> normals : register(u1);
RWTexture2D<float2> vectors : register(u2);
RWTexture2D<float> z : register(u3);
cbuffer Parameters : register(b0) {
    uint2 viewport;
    float2 jitterDelta;
    float invStorage;
    uint reverse;
};
[numthreads(8,8,1)]
void prepare(uint3 p:SV_DispatchThreadID) {
    if(any(p.xy>=viewport)) return;
#if COUNT == 4
    // Keep motion and surface identity at the closest covered sample.
    uint index=0;
    [unroll] for(uint j=1;j<4;j++) {
        float candidate=depth.Load(p.xy,j);
        float prior=FETCH(depth);
        if(reverse!=0?candidate>prior:candidate<prior) index=j;
    }
#endif
    float4 s=FETCH(material);
    float4 v=FETCH(motion);
    float3 rgb=FETCH(source).rgb*invStorage;
    color[p.xy]=float4(rgb,s.w);
    normals[p.xy]=float4(dot(s.xyz,s.xyz)>0 ? normalize(s.xyz) : float3(0,1,0),0);
    // AMD's history follows raster texels, not the unjittered display.
    vectors[p.xy]=v.z>0 ? v.xy-jitterDelta : float2(0);
    z[p.xy]=FETCH(depth);
}
#endif
