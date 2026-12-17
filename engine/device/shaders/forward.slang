#include "mesh.slang"
#include "display.slang"

struct Uniforms {
    Transform vp;
    float4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    float4 reserved[6];
};
[[vk::binding(0,0)]] ConstantBuffer<Uniforms> frame : register(b0);

Varying vsMain(Input v, uint instanceID: SV_InstanceID) {
    return vertex(v,instanceID,frame.vp);
}

float4 psMain(Varying i, bool front:SV_IsFrontFace): SV_Target0 {
    Instance a=instances[i.id];
    Surface s=readSurface(i.uv,i.color,i.normal,i.tangent,front,a);
    float3 v=unit(frame.eyeTime.xyz-i.position);
    float3 light=frame.ambientExposure.rgb*s.ao*s.base.rgb*(1-s.metal)+a.emissive.rgb;
    light+=frame.radiance.rgb*litSurface(s,a,v,frame.direction.xyz);
    float3 d=frame.pointPosition.xyz-i.position;
    light+=frame.pointIntensity.rgb*litSurface(s,a,v,unit(d))/max(.001,dot(d,d));
    if(a.detail.w>0) light=s.base.rgb+a.emissive.rgb;
    return float4(toDisplay(light*frame.ambientExposure.w),s.base.a);
}
