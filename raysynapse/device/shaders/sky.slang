// Quality::sky: a panorama behind the scene. See docs/sky.md.
// The triangle lies on the far plane and draws where no surface has written depth. It gives the
// background a colour and a motion of its own, so edges, glass, bloom and history treat it as a very distant surface. A
// reversed depth buffer has its far plane at 0.
#include "types.slang"
#include "constants.slang"
#ifdef UPSCALE_ATMOSPHERE
#include "atmosphere.slang"
#endif
#ifdef WEB
[[vk::binding(2,0)]] SamplerState wrap;
#ifdef UPSCALE_ATMOSPHERE
[[vk::binding(11,0)]] Texture2D<float4> atmosphereAtlas;
#else
[[vk::binding(0,1)]] Texture2D<float4> skyPicture;
#endif
#else
SamplerState wrap : register(s0);
#ifdef UPSCALE_ATMOSPHERE
Texture2D<float4> atmosphereAtlas : register(t4,space1);
#else
Texture2D<float4> skyPicture : register(t1);
#endif
// SV_VertexID starts at 0 on Direct3D 12 whatever the first vertex is.
struct Sky { uint reversed; };
ConstantBuffer<Sky> sky : register(b1);
#endif
static const float SKY_PI=3.14159265359;
// Axial depth in metres for depth comparisons. It fits the half-float motion target.
static const float SKY_DEPTH=60000.;

struct SkyVarying {
    float4 position:SV_Position;
    float3 direction:DIRECTION;
};
// A direction d is at x=dot(row0,d)/dot(row3,d), and likewise y. Solve for d. The rows of the projection do not contain
// the position of the camera, so precision does not depend on the distance from the origin.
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
#ifdef UPSCALE_ATMOSPHERE
    // The existing atlas stores unexposed radiance. Match the scene attachment,
    // leaving the common compose pass to undo only its storage scale.
    float3 light=atmosphereSky(atmosphereAtlas,wrap,i.position.xy)*(frame.reserved[1].x*frame.reserved[1].w);
#else
    float width,height,levels;
    skyPicture.GetDimensions(0,width,height,levels);
    // The level for the angle of a pixel. The jump of longitude at the seam is excluded.
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    // Slang 2026.24 raises this entry point to SPIR-V 1.4 for ddx/ddy.
    // Emit the same fragment derivatives directly for Vulkan 1.1.
    float3 dx=spirv_asm { result:$$float3 = OpDPdx $d; };
    float3 dy=spirv_asm { result:$$float3 = OpDPdy $d; };
    float angle=max(length(dx),length(dy));
#else
    float angle=max(length(ddx(d)),length(ddy(d)));
#endif
    float level=max(0.,log2(max(1e-8,angle*height/SKY_PI)));
    float2 uv=float2(.5+atan2(d.z,d.x)/(2.*SKY_PI),acos(clamp(d.y,-1.,1.))/SKY_PI);
    uv.y=clamp(uv.y,.5/height,1.-.5/height);
    float3 light=skyPicture.SampleLevel(wrap,uv,level).rgb*(frame.reserved[0].w*frame.reserved[1].x*frame.reserved[1].w);
#endif
    SkyResult o;
    // The capture for a mirrored view keeps the distance in alpha. See transport.slang.
    o.hdr=float4(min(light,65000.),frame.occlusion.y==-2.?SKY_DEPTH:1.);
    float4 before=frame.previous.apply(float4(d,0));
    float2 motion=projectUV(before)-i.position.xy*frame.screen.zw+frame.jitter.zw;
    o.motion=before.w>1e-6?float4(motion,SKY_DEPTH,SKY_DEPTH):float4(0,0,frame.finishBloom.w>=4.?-1.:0.,SKY_DEPTH);
    return o;
}
