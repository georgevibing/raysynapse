// A full-screen triangle initializes all four samples and gives each a tag.
// In area mode, two more triangles overwrite only the samples inside the square.
struct RasterInfo { float4 screen; };
struct RasterOutput {
    float4 colour : SV_Target0;
    float4 motion : SV_Target1;
};
[[vk::binding(0,0)]] StructuredBuffer<float4> stimulus : register(t0);
[[vk::binding(1,0)]] ConstantBuffer<RasterInfo> raster : register(b0);

struct Source {
    float4 position : SV_Position;
    nointerpolation float intensity : TEXCOORD0;
};

Source vsField(uint vertex : SV_VertexID) {
    Source v;
    v.intensity = 0.f;
    if (vertex < 3u) {
        v.position = float4(vertex == 1u ? 3.f : -1.f, vertex == 2u ? 3.f : -1.f, 0.f, 1.f);
    } else {
        // Input uses pixel centres at integer coordinates. Hardware uses half integers.
        float4 def = stimulus[0];
        uint k = vertex - 3u;
        float2 offset = float2((k == 1u || k >= 4u) ? 1.f : 0.f,
                               (k == 2u || k == 3u || k == 5u) ? 1.f : 0.f);
        float2 corner = def.xy + .5f + (offset - .5f) * def.z;
        v.position = float4(corner / raster.screen.xy * float2(2,-2) + float2(-1,1), 0.f, 1.f);
        v.intensity = def.w;
    }
    return v;
}

RasterOutput psField(Source s, uint lane : SV_SampleIndex) {
    uint index = uint(s.position.y) * uint(raster.screen.x) + uint(s.position.x);
    RasterOutput o;
    o.colour = raster.screen.z == 2.f ? float4(s.intensity.xxx, 1.f) : float4(stimulus[index].rgb, 1.f);
    // Fractional colour alone cannot tell an opaque dimmer from a partially
    // covered emitter. Reproduce the production blend over a zero clear.
    // The sample ID lives outside the coverage/depth lane.
    if (raster.screen.w == 1.f) o.colour.a = stimulus[index].a;
    o.motion = float4(0.f, 0.f, float(lane + 1u), o.colour.a == 1.f ? 1.f : 0.f);
    return o;
}
