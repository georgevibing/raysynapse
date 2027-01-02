// Quality::openSky: composites the clouds over the view. All programs draw the triangle of vsOpenSky.
//   WHOLE  on the far plane from the picture of the whole sky: mirrored views and small pictures
//   PLANE  on the far plane from the clouds of this view, with their motion
//   NEAR   over surfaces, as far as the clouds lie in front of them
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#include "fog.slang"
#include "open-sky-cloud-over.slang"

#ifdef WEB
[[vk::binding(1,1)]] SamplerState smooth;
#ifdef WHOLE
[[vk::binding(2,1)]] Texture2D<float4> clouds;
#else
[[vk::binding(2,1)]] Texture2D<uint2> clouds;
[[vk::binding(6,1)]] Texture2D<uint2> cloudsNext;
[[vk::binding(7,1)]] Texture2D<float4> placesNext;
#endif
[[vk::binding(3,1)]] Texture2D<float4> places;
[[vk::binding(5,1)]] ConstantBuffer<CloudOver> over;
#else
SamplerState smooth : register(s1);
#ifdef WHOLE
Texture2D<float4> clouds : register(t1);
#else
Texture2D<uint2> clouds : register(t1);
Texture2D<uint2> cloudsNext : register(t4);
Texture2D<float4> placesNext : register(t5);
#endif
Texture2D<float4> places : register(t2);
ConstantBuffer<CloudOver> over : register(b3);
#endif

struct SkyVarying {
    float4 position:SV_Position;
    float3 direction:DIRECTION;
};
// The background is attenuated by alpha in the blend stage.
struct CloudResult {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1;
};
static const float SKY_DEPTH=60000.; // As in open-sky-picture.slang.

#ifdef WHOLE
CloudResult psCloudsWhole(SkyVarying i) {
    float2 uv=skyFold(normalize(i.direction));
    float4 a=clouds.SampleLevel(smooth,uv,0), b=places.SampleLevel(smooth,uv,0);
    a.rgb*=over.whole.x; b.rgb*=over.whole.y;
    float open=skyBehind();
    a=lerp(a,b,evenShare(a.g+a.a*open,b.g+b.a*open,over.whole.z));
    CloudResult o;
    o.hdr=float4(min(a.rgb*frame.reserved[1].w,60000.),a.a);
    o.motion=0; // Not written. The motion of the sky stays.
    return o;
}
#else
#include "open-sky-cloud-rays.slang"
// The clouds between the eye and a surface `far` kilometres away along the ray: light and transmittance. falls:
// extinction per kilometre of the rain around the eye.
float4 cloudsOver(Texture2D<uint2> clouds,Texture2D<float4> places,float2 uv,float far,float falls) {
    float ends; float4 c=cloudMix(clouds,uv,over.rays.xy,over.rays.zw,far>RAY_LAND && far<1e5 ? 1. : 0.,ends), p=places.SampleLevel(smooth,uv+over.spot.xy,0);
    // A flash adds light in front of the surface: p.w is its light per kilometre from the first cloud or rain on.
    float3 flash=(far>=1e5 ? p.z : min(p.z,max(0.,far-p.y)*p.w))*over.flash.rgb;
    if(far>=1e5 || c.a>=1.) return float4(c.rgb+flash,c.a);
    // Extinction is uniform from the first cloud on, which keeps the mean place. A ray that ended at the land needs no
    // correction.
    float thin=saturate(1.02-1.02*exp(-max(0.,far-p.y)/max(.01,p.x-p.y))), share=lerp(thin,1.,ends);
    // Near surfaces: rays continue into the clouds or end slightly behind the surface, and neither gives the
    // transmittance of the rain in front of it. Rain is uniform that close to the eye, so it is computed from its
    // extinction.
    if(far<RAY_LAND && falls>0.) {
        float own=1.-exp(-falls*far);
        share=max(lerp(thin,saturate(.5*(far-p.y)/max(.01,p.x-p.y)),ends),own/max(own,1.-c.a));
    }
    return float4(c.rgb*share+flash,lerp(1.,c.a,share));
}
float4 cloudsOver(float2 uv,float far) {
    float4 c=cloudsOver(clouds,places,uv,far,over.spot.z);
    [branch] if(over.spot.w>0.) {
        float4 next=cloudsOver(cloudsNext,placesNext,uv,far,over.moved.z); float open=skyBehind();
        c=lerp(c,next,evenShare(c.g+c.a*open,next.g+next.a*open,over.spot.w));
    }
    return c;
}
// Weather and fog in front of the clouds are in the picture already.
float4 cloudsBehindFog(float4 c,float2 pixel,float depth) {
    [branch] if((fogVolume[0].x&33u)!=0u) {
        float4 near=airNear(pixel,depth);
        c.rgb=c.rgb*near.a+near.rgb*(1.-c.a);
    }
    return float4(min(c.rgb*frame.reserved[1].w,60000.),c.a);
}
#ifdef PLANE
CloudResult psCloudsPlane(SkyVarying i) {
    float2 uv=(i.position.xy-sky.jitter.xy)*sky.screen.zw;
    float4 c=cloudsOver(uv,1e6);
    float place=1e4;
    [branch] if(c.a<.98) { uv+=over.spot.xy; place=over.spot.w>.5 ? placesNext.SampleLevel(smooth,uv,0).x : places.SampleLevel(smooth,uv,0).x; }
    CloudResult o;
    o.hdr=cloudsBehindFog(c,i.position.xy,3.4e38);
    float3 d=normalize(i.direction);
    float4 before=frame.previous.apply(float4(sky.eye.xyz+1000.*(place*d-float3(over.moved.x,0,over.moved.y)),1));
    float2 motion=projectUV(before)-i.position.xy*frame.screen.zw+frame.jitter.zw;
    o.motion=sky.forward.w>0. ? float4(0,0,SKY_DEPTH,SKY_DEPTH)
        : before.w>1e-6 ? float4(motion,SKY_DEPTH,SKY_DEPTH) : float4(0,0,frame.finishBloom.w>=4.?-1.:0.,SKY_DEPTH);
    return o;
}
#endif
#ifdef NEAR
#ifdef WEB
#define DEPTH_AT [[vk::binding(4,1)]]
#else
#define DEPTH_AT
#endif
#ifdef DEPTH_SAMPLES
DEPTH_AT Texture2DMS<float,4> sceneDepth : register(t3);
#else
DEPTH_AT Texture2D<float> sceneDepth : register(t3);
#endif
float axial(float z) {
    if(z==(over.depth.x>.5*over.depth.z ? 1. : 0.)) return 1e6; // Empty. See metres() in open-sky-cloud-march.slang.
    float d=(over.depth.y-z*over.depth.w)/(z*over.depth.z-over.depth.x);
    return d>0. && d<1e6 ? d : 1e6;
}
CloudResult psCloudsNear(SkyVarying i) {
    int2 at=int2(i.position.xy);
#ifdef DEPTH_SAMPLES
    // The nearest sample stands for the surface. The others see the sky, which the other draw covers.
    float depth=1e6;
    [unroll] for(int k=0;k<4;++k) depth=min(depth,axial(sceneDepth.Load(at,k)));
#else
    float depth=axial(sceneDepth.Load(int3(at,0)));
#endif
    float3 d=normalize(i.direction);
    float stretch=1./max(1e-3,dot(d,sky.forward.xyz));
    float4 c=cloudsOver((i.position.xy-sky.jitter.xy)*sky.screen.zw,.001*depth*stretch);
    if(c.a>=1.) discard;
    CloudResult o;
    o.hdr=cloudsBehindFog(c,i.position.xy,depth);
    o.motion=0; // Not written. The surface keeps its own.
    return o;
}
#endif
#endif
