// Quality::openSky: the stars, one small triangle for each. The draw starts with the brightest and adds them to the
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
[[vk::binding(6,1)]] Texture2D<float4> galaxy;
[[vk::binding(7,1)]] Texture2D<float4> highSky;
[[vk::binding(9,1)]] ConstantBuffer<CloudOver> over;
#else
SamplerState smooth : register(s1);
Texture2D<float4> through : register(t1);
Texture2D<float4> galaxy : register(t4);
Texture2D<float4> highSky : register(t5);
ConstantBuffer<CloudOver> over : register(b3);
struct Background { uint reversed; };
ConstantBuffer<Background> background : register(b1);
#endif
struct StarVarying {
    float4 position:SV_Position;
    float3 middle:MIDDLE; // In pixels. z: how far the wings reach.
    float4 light:LIGHT;   // w: share of the light in the wings.
};
float3 screenPlace(float3 d) { // In pixels. z: 1/depth of the unit direction, or negative behind the camera.
    float4 at=frame.vp.apply(float4(d,0));
    return at.w>1e-6 ? float3((at.xy/at.w*float2(.5,-.5)+.5)*frame.screen.xy,1./at.w) : float3(0,0,-1);
}
// At most one shooting star at a time, a line that is bright at its head and ends in a point. The clock counts periods
// of four seconds, and a random value decides whether, where and when one falls in each. `at`: the corner of its
// triangle.
void shoot(uint corner,inout float3 middle,inout float3 light,inout float2 at) {
    float turn=floor(sky.clock.x/4.);
    float4 a=starChance(uint(turn)+7u), b=starChance(uint(turn)+7777u);
    float lasts=.25+.6*b.x, reach=.12+.3*b.w, t=(sky.clock.x-4.*turn-2.*b.y)/lasts; // Seconds, and radians of its whole way.
    if(a.w*900.>sky.nightLook.w || t<=0. || t>=1.) return;
    float3 from=normalize(float3(cos(6.2832*a.x),.25+1.2*a.y,sin(6.2832*a.x)));
    float3 way=cross(normalize(cross(from,float3(cos(6.2832*a.z),-.7,sin(6.2832*a.z)))),from);
    float3 head=screenPlace(normalize(from+way*(reach*t))), tail=screenPlace(normalize(from+way*(reach*max(0.,t-.6))));
    if(head.z<=0. || tail.z<=0.) return;
    float2 along=normalize(head.xy-tail.xy+1e-4), across=float2(-along.y,along.x);
    middle=corner==0u ? tail : head;
    at=middle.xy+(corner==0u ? 0. : corner==1u ? 3. : -3.)*across;
    if(corner!=0u) light=sky.stars[0].w*(.12+.5*b.z*b.z)*smoothstep(0.,.3,t)*(1.-t)*float3(.9,1.,1.03); // As bright stars.
}
// Three vertices for each star. On WebGPU the draw starts at vertex 3 when the depth buffer is reversed.
StarVarying vsOpenStars(uint id:SV_VertexID,uint number:SV_InstanceID) {
#ifdef WEB
    bool reversed=id>=3u;
#else
    bool reversed=background.reversed!=0;
#endif
    uint k=id%3u;
    StarVarying o;
    o.position=float4(2,2,2,1);
    o.middle=0;
    o.light=0;
    // Light over the solid angle of a pixel, which is smaller away from the middle, and over the size of the spot.
    float size=max(.1,sky.starLook.y), reach=2.6, wings=.1*sky.starLook.w;
    float unit=sky.clock.w*frame.reserved[1].w/(4.*length(sky.right.xyz)*length(sky.up.xyz)*frame.screen.z*frame.screen.w*size*size);
    float2 at=0; float3 light=0, middle=float3(0,0,-1);
    bool shoots=sky.nightLook.w>0.;
    if(shoots && number==0u) { // The first of the draw, before all stars.
        shoot(k,middle,light,at);
        if(middle.z<=0.) return o;
        light=skyOwn(light)*unit; wings=0.;
    } else {
        Star s=starPlace(shoots ? number-1u : number);
        middle=screenPlace(s.direction);
        float margin=24.*size;
        if(middle.z<=0. || any(middle.xy<-margin) || any(middle.xy>frame.screen.xy+margin)) return o;
        light=starShine(s,through,galaxy,smooth,max(sky.eye.w,.0005),sky.glow.y);
        if(all(light<=0.)) return o;
        float3 straight=s.direction*middle.z;
        light=skyOwn(light)*(unit*pow(dot(straight,straight),1.5));
        // Up to where the wings fall below visibility.
        reach=clamp(2.*sqrt(max(0.,sqrt(50.*wings*max(light.r,max(light.g,light.b)))-1.)),reach,24.);
        if(any(middle.xy<-reach*size) || any(middle.xy>frame.screen.xy+reach*size)) return o;
        at=middle.xy+size*(reach+.5)*(k==0u ? float2(0,2) : float2(k==1u ? 1.7320508 : -1.7320508,-1));
    }
    o.position=float4(at*frame.screen.zw*float2(2,-2)+float2(-1,1),reversed?0.:1.,1);
    o.middle=float3(middle.xy,reach);
    o.light=float4(light,wings);
    return o;
}
struct StarResult { float4 hdr:SV_Target0; };
StarResult psOpenStars(StarVarying i) {
    StarResult o;
    float left=highSharp(1.-highRead(highSky,smooth,(i.position.xy-sky.jitter.xy)*sky.screen.zw,over.used.xy).a);
    float spot=starSpot((i.position.xy-i.middle.xy)/max(.1,sky.starLook.y),i.light.w,i.middle.z);
    o.hdr=float4(min(i.light.rgb*(left*spot),60000.),0);
    return o;
}
