#include "raysynapse/device/shaders/particle-curve.slang"

StructuredBuffer<ParticleCurve> inputs : register(t0);
RWStructuredBuffer<float4> outputs : register(u1);

[numthreads(1,1,1)]
void curveSample(uint3 id : SV_DispatchThreadID) {
    ParticleAppearance look = sampleParticleCurve(inputs[id.x], float(id.y)/256., .125);
    uint k = 2u*(id.x*257u+id.y);
    outputs[k] = look.color;
    outputs[k+1] = float4(look.radius, 0., 0., 0.);
}
