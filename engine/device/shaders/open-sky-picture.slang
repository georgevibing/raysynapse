// Quality::openSky: the sky itself, on the far plane where no surface has written depth. It gives the background a
// colour and a motion of its own, so edges, glass, bloom and history treat it as a surface very far away. A reversed
// depth buffer has its far plane at 0. It shares the depth of sky.slang.
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#include "open-sky-night.slang"
#include "open-sky-high.slang"
#include "open-sky-cloud-over.slang"
#ifdef WEB
[[vk::binding(1,1)]] SamplerState smooth;
[[vk::binding(2,1)]] SamplerState around;
[[vk::binding(3,1)]] Texture2D<float4> through;
[[vk::binding(4,1)]] Texture2D<float4> view;
[[vk::binding(5,1)]] Texture2D<float4> haze;
[[vk::binding(6,1)]] Texture2D<float4> galaxy;
[[vk::binding(7,1)]] Texture2D<float4> highSky; // The high clouds of this view, see csHigh.
[[vk::binding(8,1)]] Texture2D<float4> shafts;  // What low clouds change in the light of the air, see csCloudShafts.
[[vk::binding(9,1)]] ConstantBuffer<CloudOver> over;
#else
SamplerState around : register(s0); // The wrap sampler of the scene. Only the azimuth wraps, see viewPlace.
SamplerState smooth : register(s1);
Texture2D<float4> through : register(t1);
Texture2D<float4> view : register(t2);
Texture2D<float4> haze : register(t3);
Texture2D<float4> galaxy : register(t4);
Texture2D<float4> highSky : register(t5); // The high clouds of this view, see csHigh.
Texture2D<float4> shafts : register(t6);  // What low clouds change in the light of the air, see csCloudShafts.
ConstantBuffer<CloudOver> over : register(b3);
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

struct SkyResult {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1;
};
SkyResult psOpenSky(SkyVarying i) {
    float3 d=normalize(i.direction), dx=ddx(d), dy=ddy(d);
    float pixel=max(1e-6,max(length(dx),length(dy)));
    float h=max(sky.eye.w,.0005);
    float2 uv=(i.position.xy-sky.jitter.xy)*sky.screen.zw;
    float4 veil=highRead(highSky,smooth,uv,over.used.xy);
    // The tables hold light that is exposed already.
    float3 light=skyLight(view,haze,around,d,h);
    float3 discs=sunDisc(through,smooth,d,h,pixel)+moonDisc(through,smooth,d,h,pixel), behind=0;
    [branch] if(max(sky.stars[0].w,max(sky.stars[1].w,sky.stars[2].w))>0.) {
        float3 clear=nightClear(through,smooth,d,h);
        light+=nightAir(clear,d,h)*sky.clock.w;
        if(dot(d,sky.moon.xyz)<cos(sky.moon.w) && skyGround(h,d.y)<=0.) { // Occluded by the moon.
            float3 m=starMap(d); float band;
            behind=milkyWay(galaxy,smooth,clear,m,band);
            [branch] if(sky.optics.z>0.) {
                float3 front=starMap(normalize(float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w)+1e-20));
                discs+=clear*starCarpet(m,front,sqrt(dot(dx,dx)*dot(dy,dy)),band);
            }
        }
    }
    float3 own=0;
    [branch] if(sky.own[0].w>0.) { own=skyOwn(discs*(sky.clock.w*highSharp(1.-veil.a))); discs=0; } // These keep their colour at night.
    light=skyColour(light*(1.-veil.a)+(discs+behind)*(sky.clock.w*highSharp(1.-veil.a))+veil.rgb)+own;
    float2 size; shafts.GetDimensions(size.x,size.y);
    if(size.x>1.) {
        float4 change=shafts.SampleLevel(smooth,clamp(uv*over.used.zw,.5,over.used.zw-.5)/size,0); // Shafts, or the shade on land.
        light=max(0.,light*(1.+change.a)+change.rgb);
    }
    light*=frame.reserved[1].w;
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
