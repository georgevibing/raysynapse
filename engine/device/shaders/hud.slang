// Screen-space quads composited after display mapping, before presentation.
// Straight alpha in display (sRGB encoded) units. The record layout matches
// engine::gpu::HudQuad in hud.hpp. Six vertices per instance, no vertex buffer.
#include "display.slang"

struct HudQuad {
    float4 rect;  // pixels: x, y, width, height from the top left
    float4 uv;    // u, v, du, dv
    float4 color; // straight RGBA multiplier
    uint4 info;   // x: mode bits, y: source key
};
struct HudFrame {
    float2 inverseSize;
    uint base; // D3D12 batch offset. WebGPU passes it as the first instance.
    uint reserved;
};

[[vk::binding(0,0)]] ConstantBuffer<HudFrame> hud : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<HudQuad> quads : register(t0);
[[vk::binding(2,0)]] SamplerState linearClamp : register(s0);
[[vk::binding(0,1)]] Texture2D<float4> source : register(t1);

struct HudVarying {
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation float4 color : TEXCOORD1;
    nointerpolation uint mode : TEXCOORD2;
};

HudVarying vsHud(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID) {
    HudQuad q = quads[hud.base + instanceID];
    // Corners 0, 1, 2, 2, 1, 3 packed two bits each.
    uint corner = (0xDA4u >> (2u * vertexID)) & 3u;
    float2 t = float2(float(corner & 1u), float(corner >> 1u));
    float2 pixel = q.rect.xy + t * q.rect.zw;
    HudVarying o;
    o.clip = float4(pixel * hud.inverseSize * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = q.uv.xy + t * q.uv.zw;
    o.color = q.color;
    o.mode = q.info.x;
    return o;
}

float4 psHud(HudVarying i) : SV_Target0 {
    // Explicit level keeps sampling legal in non-uniform control flow on WGSL.
    float4 texel = source.SampleLevel(linearClamp, i.uv, 0);
    if ((i.mode & 2u) != 0u)
        texel.rgb = linearToSrgb(texel.rgb); // sRGB view decoded the stored bytes
    if ((i.mode & 4u) != 0u)
        texel.a = 1; // render target feeds are opaque
    if ((i.mode & 8u) != 0u)
        texel = float4(1, 1, 1, texel.r); // glyph coverage
    if ((i.mode & 1u) == 0u)
        texel = float4(1, 1, 1, 1);
#ifdef WEB
    return saturate(i.color * texel);
#else
    float4 shown = saturate(i.color * texel);
    // An scRGB window takes linear light. Paper white is the scale's value. The branch is uniform
    // and an SDR window never takes it (reserved is 0), so its pixels are those of before.
    if (hud.reserved != 0u)
        shown.rgb = float3(srgbDecode(shown.r), srgbDecode(shown.g), srgbDecode(shown.b)) * asfloat(hud.reserved);
    return shown;
#endif
}
