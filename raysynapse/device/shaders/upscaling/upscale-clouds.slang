// Compare high-cloud drift at the same current ray. Sky rotation, lighting and
// exposure remain those of the current view, so clear sky and horizon stay unmasked.
#include "../open-sky.slang"
#ifdef CLOUD_PICTURE
#define HIGH_READ
[[vk::binding(1,0)]] ConstantBuffer<HighFrame> high : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(4,0)]] SamplerState wrap : register(s1);
[[vk::binding(5,0)]] Texture2D<float4> highAir : register(t0);
[[vk::binding(6,0)]] Texture2D<float4> fibres : register(t1);
[[vk::binding(7,0)]] Texture2D<float4> cells : register(t2);
[[vk::binding(8,0)]] Texture2D<float4> wide : register(t3);
[[vk::binding(9,0)]] Texture2D<float4> optics : register(t4);
[[vk::binding(10,0)]] [format("rgba16f")] WTexture2D<float4> beforeWrite : register(u0);
#include "../open-sky-high.slang"

[numthreads(8,8,1)]
void previousClouds(uint3 id:SV_DispatchThreadID) {
    // Same grid, footprint and half-float store as open-sky-high-picture.slang.
    uint part=max(2u,uint(high.bake.x)); uint2 size=(uint2(sky.screen.xy)+part-1u)/part;
    if(any(id.xy>=size)) return;
    float3 ray=skyRay((id.xy+.5)/size*sky.screen.xy);
    HighSeen s=highSeen(highEye(normalize(ray),2.*length(sky.up.xyz)/size.y));
    beforeWrite.Store(id.xy,float4(min(s.light,60000.),1.-s.left));
}
#else
#include "../open-sky-high.slang"
struct CloudConstants {
    HighFrame previous;
    float4 used;
    uint4 mode;
};
[[vk::binding(1,0)]] ConstantBuffer<CloudConstants> clouds : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(5,0)]] Texture2D<float4> currentHigh : register(t0);
[[vk::binding(6,0)]] Texture2D<float4> beforeRead : register(t1);
[[vk::binding(7,0)]] Texture2D<float4> sceneMotion : register(t2);

float2 cloudMask(float4 position:SV_Position):SV_Target0 {
    // The existing sky draw writes its physical far sentinel to motion.w.
    // Surface pixels keep their material/compositor masks instead.
    if(sceneMotion.Load(int3(int2(position.xy),0)).w<59400.) return 0.;
    float2 uv=(position.xy-sky.jitter.xy)*sky.screen.zw;
    float4 a=highRead(currentHigh,smooth,uv,clouds.used.xy);
    float4 b=highRead(beforeRead,smooth,uv,clouds.used.xy);
    // Scale radiance change by clear-sky brightness so reactivity stays invariant
    // across exposures and lighting while clear sky/horizon remain exactly zero.
    float scale=max(1e-4,skyBehind());
    float3 delta=abs(a.rgb-b.rgb)/max(float3(scale),max(abs(a.rgb),abs(b.rgb)));
    float changed=max(max(delta.x,max(delta.y,delta.z)),abs(a.a-b.a));
    return float2(min(changed,.9),saturate(changed));
}
#endif
