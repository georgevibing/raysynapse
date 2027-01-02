// Screen-space quads composited after display mapping, before presentation.
// Colours are straight alpha in display (sRGB encoded) units and leave premultiplied, so that one blend
// state both covers and adds light. The record layout matches raysynapse::gpu::HudQuad in hud.hpp.
// Six vertices per instance, no vertex buffer.
#include "display.slang"

struct HudQuad {
    float4 rect;  // pixels: x, y, width, height from the top left
    float4 uv;    // u, v, du, dv
    float4 color; // straight RGBA multiplier
    uint2 info;   // x: mode bits, y: source key
    float add;    // 0 covers, 1 adds
    float turn;   // radians clockwise about the middle
    float4 bounds; // shaped quads: left, top, right, bottom of the clip in pixels
    float sweep;  // part of a circle that shows, clockwise from the top
    float corner; // radius in pixels
    uint2 reserved;
};
struct HudFrame {
    float2 inverseSize;
    uint base;    // The first quad of the draw on Direct3D 12. Elsewhere it is the first instance, and this is zero.
    float white;  // Paper white of an scRGB window, which takes linear light. Otherwise zero.
    uint mode;    // As the bits of a quad, for all quads with this source.
    uint spare0, spare1, spare2;
};

[[vk::binding(0,0)]] ConstantBuffer<HudFrame> hud : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<HudQuad> quads : register(t0);
[[vk::binding(2,0)]] SamplerState linearClamp : register(s0);
[[vk::binding(3,0)]] Texture2D<float4> source : register(t1);

static const uint shapedQuad = 16u;

struct HudVarying {
    float4 clip : SV_Position;
    float2 uv : TEXCOORD0;
    float2 local : TEXCOORD1; // Shaped quads: pixels from the middle, before the turn.
    nointerpolation float4 color : TEXCOORD2;
    nointerpolation float4 shape : TEXCOORD3; // half size, corner, sweep
    nointerpolation float4 bounds : TEXCOORD4;
    nointerpolation float4 area : TEXCOORD5; // the UV rectangle
    nointerpolation float add : TEXCOORD6;
    nointerpolation uint mode : TEXCOORD7;
};

HudVarying vsHud(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID) {
    HudQuad q = quads[hud.base + instanceID];
    // Corners 0, 1, 2, 2, 1, 3 packed two bits each.
    uint corner = (0xDA4u >> (2u * vertexID)) & 3u;
    float2 t = float2(float(corner & 1u), float(corner >> 1u));
    float2 pixel = q.rect.xy + t * q.rect.zw;
    HudVarying o;
    o.uv = q.uv.xy + t * q.uv.zw;
    o.local = float2(0, 0);
    if ((q.info.x & shapedQuad) != 0u) {
        // One more pixel on each side for the antialiased edge.
        o.local = (t - .5) * (q.rect.zw + 2);
        o.uv = q.uv.xy + (o.local / q.rect.zw + .5) * q.uv.zw;
        float s = sin(q.turn), c = cos(q.turn);
        pixel = q.rect.xy + q.rect.zw * .5 + float2(o.local.x * c - o.local.y * s, o.local.x * s + o.local.y * c);
    }
    o.clip = float4(pixel * hud.inverseSize * float2(2, -2) + float2(-1, 1), 0, 1);
    o.color = q.color;
    o.shape = float4(q.rect.zw * .5, q.corner, q.sweep);
    o.bounds = q.bounds;
    o.area = q.uv;
    o.add = q.add;
    o.mode = q.info.x;
    return o;
}

// Coverage of a pixel by a shaped quad.
float hudShape(float2 p, float4 shape, float4 bounds, float2 pixel) {
    if (any(pixel < bounds.xy) || any(pixel >= bounds.zw))
        return 0;
    // The overlap with the box along each side. A shape thinner than a pixel fades and does not break up. Computed as a
    // difference from 1, because an alpha slightly below 1 would show an HDR scene.
    float2 a = abs(p);
    float2 side = saturate(1 - max(a + .5 - shape.xy, float2(0, 0)) - max(.5 - shape.xy - a, float2(0, 0)));
    float radius = min(shape.z, min(shape.x, shape.y));
    float2 q = a - shape.xy + radius;
    float outside = length(max(q, float2(0, 0))) + min(max(q.x, q.y), 0.0) - radius;
    float covered = min(side.x * side.y, saturate(.5 - outside));
    if (shape.w < 1) {
        // Angle from the top in turns, 0 to 1, and from there the distance along the circle to the nearer end.
        float away = length(p);
        float along = away > 0 ? atan2(p.x, -p.y) / 6.28318530718 : 0;
        along = along < 0 ? along + 1 : along;
        float inside = along <= shape.w ? min(along, shape.w - along) : -min(along - shape.w, 1 - along);
        covered *= saturate(.5 + inside * 6.28318530718 * away);
    }
    return covered;
}

float4 psHud(HudVarying i) : SV_Target0 {
    // Taken before the first branch: WGSL allows derivatives only in uniform control flow. With them a
    // texture that is drawn small reads its smaller levels.
    float2 across = ddx(i.uv), down = ddy(i.uv);
    float2 uv = i.uv;
    float covered = 1;
    if ((i.mode & shapedQuad) != 0u) {
        covered = hudShape(i.local, i.shape, i.bounds, i.clip.xy);
        // The extra pixel around the shape repeats the edge and never shows a neighbour in the atlas.
        uv = i.area.xy + clamp(i.local / (2 * i.shape.xy) + .5, float2(0, 0), float2(1, 1)) * i.area.zw;
    }
    float4 texel = source.SampleGrad(linearClamp, uv, across, down);
    if ((hud.mode & 2u) != 0u)
        texel.rgb = linearToSrgb(texel.rgb); // sRGB view decoded the stored bytes
    if ((i.mode & 4u) != 0u)
        texel.a = 1; // render target feeds are opaque
    if ((i.mode & 8u) != 0u)
        texel = float4(1, 1, 1, texel.r); // glyph coverage
    if ((i.mode & 1u) == 0u)
        texel = float4(1, 1, 1, 1);
    float4 shown = saturate(i.color * texel);
#if !defined(WEB) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    // An scRGB window takes linear light. Paper white is the scale's value. The branch is uniform and an SDR window
    // never takes it.
    if (hud.white != 0)
        shown.rgb = float3(srgbDecode(shown.r), srgbDecode(shown.g), srgbDecode(shown.b)) * hud.white;
#endif
    float alpha = shown.a * covered;
    return float4(shown.rgb * alpha, alpha * (1 - i.add));
}
