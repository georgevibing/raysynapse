#include "mesh.slang"
#include "display.slang"

struct Uniforms {
    Transform vp;
    float4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    float4 reserved[6];
};
[[vk::binding(0,0)]] ConstantBuffer<Uniforms> frame : register(b0);

Varying vsMain(Input v, uint instanceID: SV_InstanceID) {
#ifdef WEB
    return vertex(v,instanceID,frame.vp);
#else
    return vertex(v,command.id+instanceID,frame.vp);
#endif
}

// A parallel projection keeps clip W independent of position, so the world
// part of its W row is exactly zero. Every pixel then looks along the null
// space of the X and Y rows. Orient that line toward the eye side of the
// receiver. Perspective callers keep the per-pixel eye vector unchanged.
// Mirrored by the CPU reference in tests.cpp. See docs/forward.md.
bool parallelView(Transform m) {return all(float3(m.x.w,m.y.w,m.z.w)==0);}
float3 parallelRow(float3 r) {return unit(r/max(max(abs(r.x),abs(r.y)),max(abs(r.z),1e-30)));}
float3 parallelAxis(Transform m,float3 toEye) {
    float3 axis=cross(parallelRow(float3(m.x.x,m.y.x,m.z.x)),parallelRow(float3(m.x.y,m.y.y,m.z.y)));
    if(!(dot(axis,axis)>1e-12)) return unit(toEye);
    axis=unit(axis);
    return dot(axis,toEye)<0?-axis:axis;
}

// Smooth cone weight. toLight points from the receiver to the source.
float spotFalloff(float3 toLight) {
    float t=saturate((dot(-toLight,frame.reserved[0].xyz)-frame.reserved[1].y)*frame.reserved[1].z);
    return t*t*(3-2*t);
}

float4 psMain(Varying i, bool front:SV_IsFrontFace): SV_Target0 {
    Instance a=instances[i.id];
    Surface s=readSurface(i.uv,i.color,i.normal,i.tangent,front,a);
    float3 toEye=frame.eyeTime.xyz-i.position;
    bool flatView=parallelView(frame.vp);
    float3 v=unit(toEye);
    [branch] if(flatView) v=parallelAxis(frame.vp,toEye);
    float3 light=frame.ambientExposure.rgb*s.ao*s.base.rgb*(1-s.metal)+a.emissive.rgb;
    if(sunReaches(frame.radiance.w,a)) light+=frame.radiance.rgb*litSurface(s,a,v,frame.direction.xyz);
    float3 d=frame.pointPosition.xyz-i.position;
    float3 beam=frame.pointIntensity.rgb;
    [branch] if(frame.reserved[0].w>0) beam*=spotFalloff(unit(d));
    light+=beam*litSurface(s,a,v,unit(d))/max(.001,dot(d,d));
    if(a.detail.w>0) light=s.base.rgb+a.emissive.rgb;
    // Beer-Lambert transmittance along the view ray. Parallel rays start at the eye plane.
    [branch] if(frame.reserved[2].w>0) {
        float path=flatView?max(0.,dot(v,toEye)):length(toEye);
        light=lerp(frame.reserved[2].rgb,light,exp(-frame.reserved[2].w*path));
    }
    return float4(toDisplay(light*frame.ambientExposure.w),s.base.a);
}
