#include "raysynapse/device/shaders/particle-curve.slang"

struct Record { float4 positionAge, velocityLife, priorSize, style; };
struct View {
    float4 eye, right, up, forward;
    ParticleCurve curve;
};
[[vk::binding(0,0)]] StructuredBuffer<Record> pool : register(t0);
[[vk::binding(1,0)]] StructuredBuffer<uint2> indices : register(t1);
[[vk::binding(2,0)]] ConstantBuffer<View> camera : register(b2);
struct Sprite {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : TEXCOORD1;
};

Sprite labVertex(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    const float2 corners[6] = {float2(-1,-1),float2(-1,1),float2(1,1),
                               float2(1,1),float2(1,-1),float2(-1,-1)};
    Record p = pool[indices[instance].y];
    ParticleAppearance look = sampleParticleCurve(camera.curve,
        saturate(p.positionAge.w/p.velocityLife.w), p.priorSize.w);
    Sprite result;
    result.uv = corners[vertex];
    float3 d = p.positionAge.xyz-camera.eye.xyz;
    float z = dot(d,camera.forward.xyz);
    float2 xy = float2(dot(d,camera.right.xyz),dot(d,camera.up.xyz))+result.uv*(look.radius*7.);
    result.position = float4(xy*float2(camera.right.w,camera.up.w),z-.05,z);
    result.color = look.color;
    return result;
}
