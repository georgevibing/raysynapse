// Quality::openSky: the stars, one small square for each. The draw starts with the brightest and adds them to the
// picture of the sky on the far plane, where no surface has written depth. See starAt in open-sky-night.slang.
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#include "open-sky-night.slang"
#include "open-sky-high.slang"
#include "open-sky-cloud-over.slang"
#ifdef WEB
[[vk::binding(1,1)]] SamplerState smooth;
[[vk::binding(3,1)]] Texture2D<float4> through;
[[vk::binding(7,1)]] Texture2D<float4> highSky;
[[vk::binding(9,1)]] ConstantBuffer<CloudOver> over;
#else
SamplerState smooth : register(s1);
Texture2D<float4> through : register(t1);
Texture2D<float4> highSky : register(t5);
ConstantBuffer<CloudOver> over : register(b3);
struct Background { uint reversed; };
ConstantBuffer<Background> background : register(b1);
#endif
struct StarVarying {
    float4 position:SV_Position;
    float2 middle:MIDDLE; // In pixels.
    nointerpolation float3 light:LIGHT;
};
// Six vertices for each star. On WebGPU the draw starts at vertex 6 when the depth buffer is reversed.
StarVarying vsOpenStars(uint id:SV_VertexID,uint number:SV_InstanceID) {
#ifdef WEB
    bool reversed=id>=6u;
#else
    bool reversed=background.reversed!=0;
#endif
    StarVarying o;
    o.position=float4(2,2,2,1);
    o.middle=0;
    o.light=0;
    Star s=starAt(number,through,smooth,max(sky.eye.w,.0005));
    float4 at=frame.vp.apply(float4(s.direction,0));
    if(all(s.light<=0.) || at.w<=1e-6) return o;
    float2 middle=(at.xy/at.w*float2(.5,-.5)+.5)*frame.screen.xy;
    if(any(middle<-STAR_SIZE) || any(middle>frame.screen.xy+STAR_SIZE)) return o;
    uint k=id%6u;
    float2 corner=float2(k==1u||k==2u||k==4u ? 1. : -1.,k==2u||k==4u||k==5u ? 1. : -1.);
    o.position=float4((round(middle)+corner*STAR_SIZE)*frame.screen.zw*float2(2,-2)+float2(-1,1),reversed?0.:1.,1);
    o.middle=middle;
    // Illuminance over the solid angle of a pixel at this place, which is smaller away from the middle.
    float3 straight=s.direction/at.w;
    float area=4.*length(sky.right.xyz)*length(sky.up.xyz)*frame.screen.z*frame.screen.w/pow(dot(straight,straight),1.5);
    o.light=skyColour(s.light/area)*sky.clock.w*frame.reserved[1].w;
    return o;
}
struct StarResult { float4 hdr:SV_Target0; };
StarResult psOpenStars(StarVarying i) {
    StarResult o;
    float left=highSharp(1.-highRead(highSky,smooth,(i.position.xy-sky.jitter.xy)*sky.screen.zw,over.used.xy).a);
    o.hdr=float4(min(i.light*(left*starSpot(i.position.xy-i.middle)),60000.),0);
    return o;
}
