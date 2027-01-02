#include "raysynapse/device/shaders/medium.slang"
#include "raysynapse/device/shaders/dielectric.slang"

[[vk::binding(0,0)]] StructuredBuffer<float4> inputs : register(t0);
[[vk::binding(1,0)]] RWStructuredBuffer<float4> results : register(u1);

[numthreads(1,1,1)]
void measureMedium(uint3 id : SV_DispatchThreadID) {
    float4 a=inputs[id.x];
    if(a.w<0.) {
        float3 p=float3(a.xy,1.25);
        float3 n=normalize(float3(2.,-2.,1.));
        float3 q=reflectPoint(p,n,a.z);
        results[id.x*2]=float4(dielectricReflectance(a.y,a.x),q);
        results[id.x*2+1]=float4(reflectPoint(q,-n,-a.z),
                                reflectPoint(p,float3(0.,1.,0.),a.z).y);
        return;
    }
    float3 src=singleScatter(float3(2.,4.,1.),a.x,2.,.5,a.y,a.z);
    float2 shift=refractiveStep(float2(.0002,-.0001),a.w,6.,.25);
    RefractedRay ray;
    ray.position=float3(0.);
    ray.direction=float3(0.,0.,1.);
    ray=advanceRay(ray,float3(a.y,.1,a.z),.27);
    float3 indirect=indirectIncident(float3(2.,4.,1.),.81,a.x,a.w,2.0943951);
    results[id.x*2+1]=float4(indirect.y,ray.direction.xy,ray.position.z);
    results[id.x*2]=float4(src.y,shift,refractionWeight(2.,2.+.03*a.w,.125));
}
