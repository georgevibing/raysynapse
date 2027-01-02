// Each instance covers the same pixel. The nearest instance must win.
#include "raysynapse/device/shaders/particle-curve.slang"
struct Record { float4 positionAge, velocityLife, priorSize, style; };
StructuredBuffer<Record> slots : register(t0);
StructuredBuffer<uint2> order : register(t1);
ConstantBuffer<ParticleCurve> curve : register(b2);
struct Output {
    float4 position : SV_Position;
    float4 value : COLOR0;
};
Output probeVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    Output result;
    result.position = float4(vertex == 1 ? 3. : -1., vertex == 2 ? 3. : -1., 0., 1.);
    Record p = slots[order[instance].y];
    ParticleAppearance look = sampleParticleCurve(curve, p.positionAge.w/p.velocityLife.w, p.priorSize.w);
    result.value = p.style*look.color;
    result.value.b *= look.radius;
    return result;
}
float4 probePS(Output input) : SV_Target {
    return input.value;
}
