#include "upscale-bridge.slang"
[[vk::binding(3,0)]] [format("rgba16f")] WTexture2D<float4> composed : register(u0);

// Existing scene motion.xy is already unjittered current-to-previous UV. The
// original RGBA16F attachment is borrowed directly by FSR, without a second copy.
[numthreads(8,8,1)]
void main(uint3 p:SV_DispatchThreadID) {
    if(all(p.xy<bridge.renderSize)) composed.Store(p.xy,float4(composedScene(int2(p.xy)),1));
}
