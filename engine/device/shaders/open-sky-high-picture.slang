// Draws the high clouds. See open-sky-high.slang. In every picture alpha says how much they hide of the light behind them,
// so an empty one has none.
//   PICTURE  csHigh        of a view, at a half or a quarter of its size: light at the three wavelengths, exposed. The sky reads it with
//                          highRead().
//   WHOLE    csHighWhole   some rows of the map of the whole sky, see skyUnfold: light in the colours of the scene, exposed
//   SHADOW   csHighShadow  what they leave of the light, into the map of cloud shadow, see cloudPack in fog.slang
#define FOG_PASS 1
#include "open-sky.slang"
#include "types.slang"
#include "fog.slang"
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

// Mirrors gpu::detail::HighWork in cloud-work.hpp.
struct HighWork {
    float4 rows;  // First row of the map in work, texels along its side, the row of the result that it goes to, 1 without low clouds.
    float4 place; // Map of cloud shadow: kilometres to add to x and z of the scene, its width, height of its plane.
    float4 eye;   // Middle of that map in the scene, kilometres. w: exposure of the map of the sky over that of the view.
};
[[vk::binding(10,0)]] ConstantBuffer<HighWork> work : register(b2);

#ifdef PICTURE
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> highOut : register(u0);
[numthreads(8,8,1)]
void csHigh(uint3 id:SV_DispatchThreadID) {
    uint part=max(2u,uint(high.bake.x)); uint2 size=(uint2(sky.screen.xy)+part-1u)/part; // As highPictureSize.
    if(any(id.xy>=size)) return;
    float3 ray=skyRay((id.xy+.5)/size*sky.screen.xy);
    HighSeen s=highSeen(highEye(normalize(ray),2.*length(sky.up.xyz)/size.y));
    highOut.Store(id.xy,float4(min(s.light,60000.),1.-s.left));
}
#endif
#ifdef WHOLE
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> highOut : register(u0);
[numthreads(8,8,1)]
void csHighWhole(uint3 id:SV_DispatchThreadID) {
    float side=work.rows.y; uint2 at=uint2(id.x,id.y+uint(work.rows.x));
    if(any(float2(at)>=side)) return;
    HighSeen s=highSeen(highEye(skyUnfold((at+.5)/side),3.545/side));
    // Without low clouds this is the map itself, whose alpha says what is left.
    highOut.Store(uint2(id.x,id.y+uint(work.rows.z)),float4(min(skyColour(s.light)*work.eye.w,60000.),work.rows.w>0. ? s.left : 1.-s.left));
}
#endif
#ifdef SHADOW
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> shadowOut : register(u0);
[numthreads(8,8,1)]
void csHighShadow(uint3 id:SV_DispatchThreadID) {
    uint n=uint(work.rows.y); uint2 at=uint2(id.x,id.y+uint(work.rows.x));
    if(any(at>=n)) return;
    // Toroidal addressing: the texel holds the nearest place to the camera that maps to it.
    float2 q=(at+.5)/float(n)*work.place.z-work.place.xy;
    q+=work.place.z*round((work.eye.xy-q)/work.place.z);
    uint where=CLOUD_HEADER+at.x+n*at.y;
    float4 low=work.rows.w>0. ? float4(0,0,0,1) : shadeLow(shadowOut[where]);
    shadowOut[where]=cloudPack(low,highShade(q,work.place.w,work.place.z/n));
}
#endif
