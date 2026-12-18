#include "engine/device/shaders/medium.slang"

StructuredBuffer<float4> inputs : register(t0);
RWStructuredBuffer<float4> results : register(u1);

[numthreads(1,1,1)]
void measureMedium(uint3 id : SV_DispatchThreadID) {
    float4 a=inputs[id.x];
    float3 src=singleScatter(float3(2.,4.,1.),a.x,2.,.5,a.y,a.z);
    float2 shift=refractiveStep(float2(.0002,-.0001),a.w,6.,.25);
    results[id.x]=float4(src.y,shift,refractionWeight(2.,2.+.03*a.w,.125));
}
