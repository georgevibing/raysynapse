// RaySynapse scene bridge. FSR's internal history alpha is never a scene depth.
#include "../types.slang"
#include "../constants.slang"

struct BridgeConstants {
    uint2 renderSize, outputSize;
    uint fromFsr, photometric;
    uint2 padding;
};
[[vk::binding(1,0)]] Texture2D<float4> sceneColor : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> sceneMotion : register(t1);
[[vk::binding(4,0)]] ConstantBuffer<BridgeConstants> bridge : register(b1);

float3 composedScene(int2 p) {
    p=clamp(p,int2(0),int2(bridge.renderSize)-1);
    float4 color=sceneColor.Load(int3(p,0));
    // configurePhotometry stores exposed light times a power-of-two attachment
    // scale. Clear is already exposed. Remove only that attachment scale.
    if(bridge.photometric!=0u) color.rgb/=frame.reserved[1].w;
    if(sceneMotion.Load(int3(p,0)).w==0.) color.rgb+=frame.clear.rgb*(1.-color.a);
    return color.rgb;
}
