// Draws a bolt of lightning over the scene with additive blending, after the clouds. The depth test hides what stands
// behind surfaces, and the picture of the clouds what lies in them or behind rain.
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#include "open-sky-bolt.slang"
#ifdef WEB
[[vk::binding(1,1)]] SamplerState smooth;
[[vk::binding(2,1)]] Texture2D<float4> clouds;
[[vk::binding(3,1)]] Texture2D<float4> places;
[[vk::binding(4,1)]] StructuredBuffer<BoltPiece> pieces;
#else
SamplerState smooth : register(s1);
Texture2D<float4> clouds : register(t1);
Texture2D<float4> places : register(t2);
StructuredBuffer<BoltPiece> pieces : register(t3);
#endif
BoltCorner vsOpenBolts(uint id:SV_VertexID,uint number:SV_InstanceID) {
    BoltPiece p=pieces[number];
    float4 a=frame.vp.apply(float4(p.from.xyz+sky.eye.xyz,1)), b=frame.vp.apply(float4(p.to.xyz+sky.eye.xyz,1));
    return boltCorner(p,id,a,b,frame.screen.xy,2.*length(sky.up.xyz)*frame.screen.w);
}
struct BoltResult { float4 hdr:SV_Target0; };
BoltResult psOpenBolts(BoltCorner i) {
    float2 uv=(i.position.xy-sky.jitter.xy)*sky.screen.zw;
    float seen=boltSeen(clouds.SampleLevel(smooth,uv,0),places.SampleLevel(smooth,uv,0),i.far);
    BoltResult o;
    o.hdr=float4(min(skyColour(i.light.rgb)*(boltShape(i.position.xy,i.ends,i.light.w)*seen*sky.clock.w*frame.reserved[1].w),60000.),0);
    return o;
}
