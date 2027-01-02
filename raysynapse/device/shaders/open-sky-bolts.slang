// Draws a bolt of lightning over the scene with additive blending, after the clouds. The depth test removes what lies
// behind surfaces, and the picture of the clouds attenuates what lies in them or behind rain.
#define SKY_SECOND 1
#include "types.slang"
#include "constants.slang"
#include "open-sky.slang"
#include "open-sky-cloud-over.slang"
#include "open-sky-bolt.slang"
#ifdef WEB
[[vk::binding(1,1)]] SamplerState smooth;
[[vk::binding(2,1)]] Texture2D<uint2> clouds;
[[vk::binding(3,1)]] Texture2D<float4> places;
[[vk::binding(4,1)]] StructuredBuffer<BoltPiece> pieces;
[[vk::binding(5,1)]] ConstantBuffer<CloudOver> over;
#else
SamplerState smooth : register(s1);
Texture2D<uint2> clouds : register(t1);
Texture2D<float4> places : register(t2);
StructuredBuffer<BoltPiece> pieces : register(t3);
ConstantBuffer<CloudOver> over : register(b3);
#endif
BoltCorner vsOpenBolts(uint id:SV_VertexID,uint number:SV_InstanceID) {
    BoltPiece p=pieces[number];
    float4 a=frame.vp.apply(float4(p.from.xyz+sky.eye.xyz,1)), b=frame.vp.apply(float4(p.to.xyz+sky.eye.xyz,1));
    BoltCorner o=boltCorner(p,id,a,b,frame.screen.xy,2.*length(sky.up.xyz)*frame.screen.w);
    // A storm can be beyond the far plane. The bolt is clamped to it, where the sky is.
    o.position.z=clamp(o.position.z,0.,o.position.w);
    return o;
}
struct BoltResult { float4 hdr:SV_Target0; };
BoltResult psOpenBolts(BoltCorner i) {
    float2 uv=(i.position.xy-sky.jitter.xy)*sky.screen.zw;
    float seen=boltSeen(clouds,places,smooth,uv,i.far,i.light.w,over.rays,over.spot.xy);
    BoltResult o;
    o.hdr=float4(min(skyOwn(i.light.rgb)*(boltShape(i.position.xy,i.ends,i.light.w)*seen*sky.clock.w*frame.reserved[1].w),60000.),0);
    return o;
}
