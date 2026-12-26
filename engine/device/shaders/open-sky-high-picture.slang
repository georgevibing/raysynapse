// The high clouds of a view, at half its size: light at the three wavelengths, exposed, and what is left of the light
// behind them. The sky reads it with highRead(). See open-sky-high.slang.
#include "open-sky.slang"
#include "types.slang"
#define HIGH_READ
[[vk::binding(1,0)]] ConstantBuffer<HighFrame> high : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(4,0)]] SamplerState wrap : register(s1);
[[vk::binding(5,0)]] Texture2D<float4> highAir : register(t0);
[[vk::binding(6,0)]] Texture2D<float4> fibres : register(t1);
[[vk::binding(7,0)]] Texture2D<float4> cells : register(t2);
[[vk::binding(8,0)]] Texture2D<float4> wide : register(t3);
[[vk::binding(9,0)]] Texture2D<float4> optics : register(t4);
#include "open-sky-high.slang"
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> highOut : register(u0);
[numthreads(8,8,1)]
void csHigh(uint3 id:SV_DispatchThreadID) {
    uint2 size; highOut.GetDimensions(size.x,size.y);
    if(any(id.xy>=size)) return;
    float3 ray=skyRay((id.xy+.5)/size*sky.screen.xy);
    HighSeen s=highSeen(highEye(normalize(ray),2.*length(sky.up.xyz)/size.y));
    highOut.Store(id.xy,float4(min(s.light,60000.),s.left));
}
