#include "dielectric.slang"
#include "scene-query.slang"
[[vk::binding(5,0)]] StructuredBuffer<float4> fieldInputs : register(t3);
[[vk::binding(6,0)]] StructuredBuffer<float4> fieldState : register(t4);
uint fieldInputCount() {return uint(frame.reserved[2].x);}
uint fieldCount() {return uint(frame.reserved[2].y);}
#include "field-data.slang"

struct FieldRay {
    float3 origin, direction;
    float2 pixel;
    float limit; // Euclidean range to first covered sample, in world units.
};
float2 fieldBox(FieldRay ray,float3 lo,float3 hi) {
    float near=0., far=ray.limit;
    [unroll] for(int k=0;k<3;++k) {
        float d=ray.direction[k], o=ray.origin[k];
        if(abs(d)<1.e-8) {
            if(o<lo[k] || o>hi[k]) return 0.;
        } else {
            float a=(lo[k]-o)/d, b=(hi[k]-o)/d;
            near=max(near,min(a,b));
            far=min(far,max(a,b));
        }
    }
    return float2(near,far);
}

#include "field-user.slang"

// Per-sample depth tests, one program call for a homogeneous pixel. At a
// silhouette use the original sample colors and distances independently.
bool resolveField(float2 pixel,inout float3 value) {
    FieldRay ray;
    ray.origin=frame.eyeTime.xyz;
    ray.pixel=pixel;
    float3 a,b,w;
    ray.direction=sceneRay(pixel,a,b,w);
    float forward=max(.00001,dot(ray.direction,w));
    int2 at=int2(pixel);
    float gain=frame.reserved[1].x;
#ifdef FOUR_SAMPLES
    float4 depths=float4(motion.Load(at,0).w,motion.Load(at,1).w,
                         motion.Load(at,2).w,motion.Load(at,3).w);
    if(any(depths!=depths.x)) {
        float3 sum=0.;
        bool changed=false;
        [loop] for(int k=0;k<4;++k) {
            float4 c=sceneColor.Load(at,k);
            float3 original=sceneUnits(c.rgb);
            if(depths[k]==0.) original+=frame.clear.rgb*(1.-c.a);
            ray.limit=depths[k]>0.?depths[k]/forward:1.e8;
            float3 sampleValue=original/gain;
            if(fieldShade(ray,sampleValue)) {
                sum+=max(0.,sampleValue)*gain;
                changed=true;
            } else sum+=original;
        }
        if(changed) value=sum*.25;
        return changed;
    }
#endif
    float depth=sceneDepthAt(at);
    ray.limit=depth>0.?depth/forward:1.e8;
    float3 radiance=value/gain;
    if(!fieldShade(ray,radiance)) return false;
    value=max(0.,radiance)*gain;
    return true;
}
