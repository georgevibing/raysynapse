// Quality::sky: a panorama behind the scene. See docs/sky.md.
// The triangle lies on the far plane and draws where no surface has written depth. It gives the
// background a colour and a motion of its own, so edges, glass, bloom and history treat it as a
// surface very far away. A reversed depth buffer has its far plane at 0.
#include "types.slang"
#include "constants.slang"
#ifdef WEB
[[vk::binding(2,0)]] SamplerState wrap;
[[vk::binding(0,1)]] Texture2D<float4> skyPicture;
#else
SamplerState wrap : register(s0);
Texture2D<float4> skyPicture : register(t1);
// SV_VertexID starts at 0 on Direct3D 12 whatever the first vertex is.
struct Sky { uint reversed; };
ConstantBuffer<Sky> sky : register(b1);
#endif
static const float SKY_PI=3.14159265359;
// Axial depth in metres for what compares surfaces. It fits the half-float motion target.
static const float SKY_DEPTH=60000.;

struct SkyVarying {
    float4 position:SV_Position;
    float3 direction:DIRECTION;
};
// A direction d lands at x=dot(row0,d)/dot(row3,d), and likewise y. Solve for d. The rows of the
// projection leave the position of the camera out, so nothing is lost far from the origin.
SkyVarying vsSky(uint id:SV_VertexID) {
#ifdef WEB
    bool reversed=id>=3u; // The draw starts at vertex 3.
#else
    bool reversed=sky.reversed!=0;
#endif
    uint k=id%3u;
    float2 ndc=float2((k<<1)&2,k&2)*float2(2,-2)+float2(-1,1);
    float3 a=float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x);
    float3 b=float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y);
    float3 c=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
    SkyVarying o;
    o.position=float4(ndc,reversed?0.:1.,1);
    // Cramer's rule without the division by a positive determinant's size. Its sign matters in a
    // mirrored view.
    o.direction=(cross(b,c)*ndc.x+cross(c,a)*ndc.y+cross(a,b))*sign(dot(a,cross(b,c)));
    return o;
}
struct SkyResult {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1;
};
SkyResult psSky(SkyVarying i) {
    float3 d=normalize(i.direction);
    float width,height,levels;
    skyPicture.GetDimensions(0,width,height,levels);
    // One level for the angle a pixel covers. The step of longitude at the seam plays no part.
    float angle=max(length(ddx(d)),length(ddy(d)));
    float level=max(0.,log2(max(1e-8,angle*height/SKY_PI)));
    float2 uv=float2(.5+atan2(d.z,d.x)/(2.*SKY_PI),acos(clamp(d.y,-1.,1.))/SKY_PI);
    uv.y=clamp(uv.y,.5/height,1.-.5/height);
    float3 light=skyPicture.SampleLevel(wrap,uv,level).rgb*(frame.reserved[0].w*frame.reserved[1].x*frame.reserved[1].w);
    SkyResult o;
    // The capture for a mirrored view keeps the distance in alpha. See transport.slang.
    o.hdr=float4(min(light,65000.),frame.occlusion.y==-2.?SKY_DEPTH:1.);
    float4 before=frame.previous.apply(float4(d,0));
    float2 motion=projectUV(before)-i.position.xy*frame.screen.zw+frame.jitter.zw;
    o.motion=before.w>1e-6?float4(motion,SKY_DEPTH,SKY_DEPTH):float4(0,0,frame.finishBloom.w>=4.?-1.:0.,SKY_DEPTH);
    return o;
}
