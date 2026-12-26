// Quality::openSky: the sky itself, on the far plane where no surface has written depth. It gives the background a
// colour and a motion of its own, so edges, glass, bloom and history treat it as a surface very far away. A reversed
// depth buffer has its far plane at 0. It shares the depth of sky.slang.
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#ifdef WEB
[[vk::binding(1,1)]] SamplerState smooth;
[[vk::binding(2,1)]] SamplerState around;
[[vk::binding(3,1)]] Texture2D<float4> through;
[[vk::binding(4,1)]] Texture2D<float4> view;
[[vk::binding(5,1)]] Texture2D<float4> haze;
#else
SamplerState around : register(s0); // The wrap sampler of the scene repeats both ways. No row of the tables needs it.
SamplerState smooth : register(s1);
Texture2D<float4> through : register(t1);
Texture2D<float4> view : register(t2);
Texture2D<float4> haze : register(t3);
// SV_VertexID starts at 0 on Direct3D 12 whatever the first vertex is.
struct Background { uint reversed; };
ConstantBuffer<Background> background : register(b1);
#endif
// Axial depth in metres for what compares surfaces, as in sky.slang.
static const float SKY_DEPTH=60000.;

struct SkyVarying {
    float4 position:SV_Position;
    float3 direction:DIRECTION;
};
// Any view has its own matrix here, also the mirrored one of a reflecting plane. Solve x=dot(row0,d)/dot(row3,d) and
// likewise y for d, as sky.slang does. All rays of a parallel view go along its depth.
SkyVarying vsOpenSky(uint id:SV_VertexID) {
#ifdef WEB
    bool reversed=id>=3u; // The draw starts at vertex 3.
#else
    bool reversed=background.reversed!=0;
#endif
    uint k=id%3u;
    float2 ndc=float2((k<<1)&2,k&2)*float2(2,-2)+float2(-1,1);
    float3 a=float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x);
    float3 b=float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y);
    float3 c=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
    float3 z=float3(frame.vp.x.z,frame.vp.y.z,frame.vp.z.z);
    SkyVarying o;
    o.position=float4(ndc,reversed?0.:1.,1);
    if(all(c==0.)) o.direction=reversed ? -z : z;
    else o.direction=(cross(b,c)*ndc.x+cross(c,a)*ndc.y+cross(a,b))*sign(dot(a,cross(b,c)));
    return o;
}

// The disc of the sun. It never gets smaller than a pixel. It gets fainter instead, so it does not flicker.
float3 sunDisc(float3 d,float h,float pixel) {
    float radius=max(sky.sun.w,.75*pixel);
    float angle=2.*asin(min(1.,.5*length(d-sky.sun.xyz))); // Exact for small angles, where a cosine is not.
    float edge=saturate((radius-angle)/max(.12*radius,.5*pixel));
    if(edge<=0.) return 0;
    float r=saturate(angle/radius);
    float limb=1.-.6*(1.-sqrt(max(0.,1.-r*r))); // Its edge is darker than its middle. The mean over the disc is .8.
    float3 bright=sky.sunLight.rgb*(sky.sunLight.w*limb*edge/(.8*SKY_PI*radius*radius));
    float low=skyHorizon(h);
    return bright*skyThrough(through,smooth,h,max(d.y,low+1e-4))*smoothstep(-.5*pixel,.5*pixel,d.y-low);
}

struct SkyResult {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1;
};
SkyResult psOpenSky(SkyVarying i) {
    float3 d=normalize(i.direction);
    float pixel=max(1e-6,max(length(ddx(d)),length(ddy(d))));
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01);
    // The tables hold light that is exposed already.
    float2 uv=viewPlace(d,h);
    float3 light=view.SampleLevel(around,uv,0).rgb
        +haze.SampleLevel(around,uv,0).rgb*phaseHaze(dot(d,sky.sun.xyz),sky.hazeLoss.w)
        +sunDisc(d,h,pixel)*sky.clock.w;
    light=max(0.,skyColour(light))*frame.reserved[1].w;
    SkyResult o;
    // The capture for a mirrored view keeps the distance in alpha. See transport.slang.
    o.hdr=float4(min(light,60000.),frame.occlusion.y==-2.?SKY_DEPTH:1.);
    float4 before=frame.previous.apply(float4(d,0));
    float2 motion=projectUV(before)-i.position.xy*frame.screen.zw+frame.jitter.zw;
    bool parallel=frame.vp.x.w==0. && frame.vp.y.w==0. && frame.vp.z.w==0.;
    o.motion=parallel ? float4(0,0,SKY_DEPTH,SKY_DEPTH)
        : before.w>1e-6 ? float4(motion,SKY_DEPTH,SKY_DEPTH) : float4(0,0,frame.finishBloom.w>=4.?-1.:0.,SKY_DEPTH);
    return o;
}
