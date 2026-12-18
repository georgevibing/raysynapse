// Feed the production resolve with a real four-sample texture. The RGB stimulus
// is identical in each lane. The auxiliary attachment tags the four samples.
struct RasterInfo { float4 screen; };
struct RasterOutput {
    float4 colour : SV_Target0;
    float4 motion : SV_Target1;
};
[[vk::binding(0,0)]] StructuredBuffer<float4> stimulus : register(t0);
[[vk::binding(1,0)]] ConstantBuffer<RasterInfo> raster : register(b0);

float4 vsField(uint vertex : SV_VertexID) : SV_Position {
    return float4(vertex == 1u ? 3.f : -1.f, vertex == 2u ? 3.f : -1.f, 0.f, 1.f);
}
RasterOutput psField(float4 position : SV_Position, uint lane : SV_SampleIndex) {
    uint index = uint(position.y) * uint(raster.screen.x) + uint(position.x);
    RasterOutput o;
    o.colour = float4(stimulus[index].rgb, 1.f);
    o.motion = float4(0.f, 0.f, 0.f, float(lane + 1u));
    return o;
}
