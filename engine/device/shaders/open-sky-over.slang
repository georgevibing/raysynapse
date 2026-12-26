// Quality::openSky: lays the clouds over what a view shows already. All of them draw the triangle of vsOpenSky.
//   WHOLE  on the far plane from the picture of the whole sky: the low tier, mirrored views and small pictures
//   PLANE  on the far plane from the clouds of this view, with their motion
//   NEAR   over surfaces, as far as the clouds lie in front of them
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#include "fog.slang"

// Mirrors gpu::detail::CloudOver in cloud-work.hpp.
struct CloudOver {
    float4 depth; // Turns the depth buffer into metres along the axis.
    float4 whole; // xy: exposure of this view over that of the two pictures of the whole sky times their share. z: share of the second.
    float4 moved; // Kilometres that the clouds have moved since the last frame, x and z.
    float4 flash; // Light of lightning in this frame, exposed.
};
#ifdef WEB
[[vk::binding(1,1)]] SamplerState smooth;
[[vk::binding(2,1)]] Texture2D<float4> clouds;
[[vk::binding(3,1)]] Texture2D<float4> places;
[[vk::binding(5,1)]] ConstantBuffer<CloudOver> over;
#else
SamplerState smooth : register(s1);
Texture2D<float4> clouds : register(t1);
Texture2D<float4> places : register(t2);
ConstantBuffer<CloudOver> over : register(b3);
#endif

struct SkyVarying {
    float4 position:SV_Position;
    float3 direction:DIRECTION;
};
// What is there already is dimmed by alpha, which blending takes from here.
struct CloudResult {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1;
};
static const float SKY_DEPTH=60000.; // As in open-sky-picture.slang.

#ifdef WHOLE
CloudResult psCloudsWhole(SkyVarying i) {
    float2 uv=skyFold(normalize(i.direction));
    float4 a=clouds.SampleLevel(smooth,uv,0), b=places.SampleLevel(smooth,uv,0);
    CloudResult o;
    o.hdr=float4(min((a.rgb*over.whole.x+b.rgb*over.whole.y)*frame.reserved[1].w,60000.),lerp(a.a,b.a,over.whole.z));
    o.motion=0; // Not written. They move as the sky does.
    return o;
}
#else
// The clouds between the eye and something `far` kilometres away along the ray: light, and what is left behind them.
float4 cloudsOver(float2 uv,float far) {
    float4 c=clouds.SampleLevel(smooth,uv,0), p=places.SampleLevel(smooth,uv,0);
    c.rgb+=p.z*over.flash.rgb;
    if(far>=1e5 || c.a>=1.) return c;
    // Thinned evenly from the first cloud on, so that the mean place is right.
    float share=saturate(1.02-1.02*exp(-max(0.,far-p.y)/max(.01,p.x-p.y)));
    return float4(c.rgb*share,lerp(1.,c.a,share));
}
// Weather and fog lie in front of the clouds, and they are in the picture already.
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
    float place=c.a<.98 ? places.SampleLevel(smooth,uv,0).x : 1e4;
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
