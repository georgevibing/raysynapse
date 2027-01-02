// Optional scene-compositor masks. These are inputs to FSR, not changes to it.
#include "upscale-bridge.slang"
#ifdef UPSCALE_SNAPSHOT
[[vk::binding(3,0)]] [format("rgba16f")] WTexture2D<float4> beforeWrite : register(u0);

[numthreads(8,8,1)]
void snapshot(uint3 p:SV_DispatchThreadID) {
    if(all(p.xy<bridge.renderSize))
        beforeWrite.Store(p.xy,float4(composedScene(int2(p.xy)),sceneMotion.Load(int3(p.xy,0)).w));
}
#else
[[vk::binding(3,0)]] Texture2D<float4> beforeRead : register(t2);
float2 composite(float4 position:SV_Position):SV_Target0 {
    int2 p=int2(position.xy);
    float4 before=beforeRead.Load(int3(p,0));
    float3 after=composedScene(p);
    // Compare exposed radiance at a bounded scale. Physical coverage also
    // detects a newly drawn transmissive surface whose colour matches its background.
    float3 difference=abs(after-before.rgb)/max(float3(1),max(abs(after),abs(before.rgb)));
    float changed=max(difference.x,max(difference.y,difference.z));
    float coverage=sceneMotion.Load(int3(p,0)).w!=before.a ? 1. : 0.;
    return float2(min(max(changed,coverage),.9),max(changed,coverage));
}

float2 reactive(float4 position:SV_Position):SV_Target0 {
    return float2(.9,1.);
}
#endif
